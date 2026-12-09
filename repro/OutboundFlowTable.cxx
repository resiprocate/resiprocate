#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include "repro/OutboundFlowTable.hxx"
#include "resip/dum/ContactInstanceRecord.hxx"
#include "resip/dum/RegistrationPersistenceManager.hxx"
#include "rutil/ConstantTimeEquals.hxx"
#include "rutil/Lock.hxx"
#include "rutil/Logger.hxx"
#include "rutil/ResipAssert.h"
#include "rutil/stun/Stun.hxx"  // computeHmac (HMAC-SHA1)
#include "rutil/Timer.hxx"

#define RESIPROCATE_SUBSYSTEM resip::Subsystem::REPRO

using namespace resip;
using namespace repro;

OutboundFlowTable::OutboundFlowTable(RegistrationPersistenceManager* regDb, uint64_t closedFlowMemoryMs) :
   mRegDb(regDb),
   mSequence(0),
   mClosedFlowMemoryMs(closedFlowMemoryMs)
{
}

Data
OutboundFlowTable::instanceHash(const Data& instance)
{
   return instance.md5(Data::BINARY).substr(0, 8);
}

OutboundBinding
OutboundFlowTable::makeBinding(const Uri& aor, const Data& instance, uint32_t regId)
{
   OutboundBinding binding;
   binding.mAor = aorKey(aor);
   binding.mInstanceHash = instanceHash(instance);
   binding.mRegId = regId;
   return binding;
}

// Binding token: "b~" + URL-safe base64 of
//    version (1 byte) | reg-id (4, network order) | instance hash (8) | AOR (as aorKey makes it) |
//    HMAC-SHA1 (20)
// "~" never appears in a flow token (base64), so the prefix tells the two apart.
static const Data BindingTokenPrefix("b~");
static const unsigned char BindingTokenVersion = 1;
static const size_t BindingTokenHeaderSize = 1 + 4 + 8;  // up to the AOR
static const size_t BindingTokenHmacSize = 20;

static Data
bindingTokenHmac(const char* data, size_t size, const Data& key)
{
   char hmac[BindingTokenHmacSize];
   computeHmac(hmac, data, (int)size, key.data(), (int)key.size());
   return Data(hmac, (Data::size_type)BindingTokenHmacSize);
}

Data
OutboundFlowTable::makeBindingToken(const OutboundBinding& binding, const Data& key)
{
   resip_assert(binding.mInstanceHash.size() == 8);
   Data raw((Data::size_type)(BindingTokenHeaderSize + binding.mAor.size() + BindingTokenHmacSize), Data::Preallocate);
   raw += (char)BindingTokenVersion;
   const uint32_t regId = binding.mRegId;
   raw += (char)((regId >> 24) & 0xFF);
   raw += (char)((regId >> 16) & 0xFF);
   raw += (char)((regId >> 8) & 0xFF);
   raw += (char)(regId & 0xFF);
   raw += binding.mInstanceHash;
   raw += binding.mAor;
   raw += bindingTokenHmac(raw.data(), raw.size(), key);
   return BindingTokenPrefix + raw.base64encode(true /* URL safe */);
}

bool
OutboundFlowTable::isBindingToken(const Data& user)
{
   return user.prefix(BindingTokenPrefix);
}

bool
OutboundFlowTable::parseBindingToken(const Data& user, const Data& key, OutboundBinding& binding)
{
   if(!isBindingToken(user))
   {
      return false;
   }
   const Data raw = user.substr(BindingTokenPrefix.size()).base64decode();
   if(raw.size() <= BindingTokenHeaderSize + BindingTokenHmacSize ||  // need at least one AOR byte
      (unsigned char)raw[0] != BindingTokenVersion)
   {
      return false;
   }
   const size_t signedSize = raw.size() - BindingTokenHmacSize;
   const Data expected = bindingTokenHmac(raw.data(), signedSize, key);
   if(!constantTimeEquals(expected.data(), raw.data() + signedSize, BindingTokenHmacSize))
   {
      return false;
   }
   const unsigned char* p = reinterpret_cast<const unsigned char*>(raw.data());
   binding.mRegId = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 8) | (uint32_t)p[4];
   binding.mInstanceHash = raw.substr(5, 8);
   binding.mAor = raw.substr(BindingTokenHeaderSize, signedSize - BindingTokenHeaderSize);
   return true;
}

Data
OutboundFlowTable::aorKey(const Uri& aor)
{
   // No scheme or port: the registrar and the location server each drop a default port that depends on
   // the transport the request arrived over, so the same AOR can be written with or without one.  The
   // instance is part of the key too, so this cannot mix up two UAs.
   return aor.getAorNoPort();
}

bool
OutboundFlowTable::sameFlow(const Tuple& a, const Tuple& b)
{
   // The flow key is not part of Tuple::operator==
   return a.getFlowKey() == b.getFlowKey() && a == b;
}

bool
OutboundFlowTable::addRegistration(const Uri& aor, const ContactInstanceRecord& rec)
{
   if(!rec.mUseFlowRouting ||
      !rec.mReceivedFrom.onlyUseExistingConnection ||  // not RFC 5626 outbound (a flow token hack)
      rec.mReceivedFrom.getFlowKey() == 0 ||
      rec.mInstance.empty() ||
      rec.mRegId == 0 ||
      rec.mSyncContact)
   {
      return false;
   }

   const Key key(aorKey(aor), instanceHash(rec.mInstance));
   Lock lock(mMutex);
   pruneClosedFlows(Timer::getTimeMs());
   if(isClosedFlow(rec.mReceivedFrom))
   {
      InfoLog(<< "Outbound flow table: not adding " << key.first << " (instance " << rec.mInstance << ", reg-id "
              << rec.mRegId << ") over " << rec.mReceivedFrom << ": its connection has already closed");
      return false;
   }
   const uint64_t sequence = ++mSequence;
   std::vector<Entry>& entries = mEntries[key];
   for(std::vector<Entry>::iterator e = entries.begin(); e != entries.end(); ++e)
   {
      if(e->mRegId == rec.mRegId && sameFlow(e->mFlow, rec.mReceivedFrom))
      {
         e->mSequence = sequence;
         DebugLog(<< "Outbound flow table: " << key.first << " (instance " << rec.mInstance << ", reg-id "
                  << rec.mRegId << ") registered again over " << rec.mReceivedFrom);
         return true;
      }
   }
   Entry entry;
   entry.mFlow = rec.mReceivedFrom;
   entry.mRegId = rec.mRegId;
   entry.mSequence = sequence;
   entry.mAor = aor;
   entries.push_back(entry);
   InfoLog(<< "Outbound flow table: " << key.first << " (instance " << rec.mInstance << ", reg-id "
           << rec.mRegId << ") registered over " << rec.mReceivedFrom << " (" << entries.size()
           << " flow(s) for this instance)");
   return true;
}

size_t
OutboundFlowTable::removeFlow(const Tuple& flow)
{
   std::map<Data, Uri> aors;  // of the entries removed, for the registration database
   const size_t removed = removeEntries(flow, aors);

   // Without the table's lock: DUM calls the Registrar (which adds to the table) with the AOR's
   // record locked, so taking a record lock while holding ours could deadlock
   if(!mRegDb)
   {
      return removed;
   }
   for(std::map<Data, Uri>::const_iterator a = aors.begin(); a != aors.end(); ++a)
   {
      const Uri& aor = a->second;
      mRegDb->lockRecord(aor);
      ContactList contacts;
      mRegDb->getContacts(aor, contacts);
      for(ContactList::const_iterator c = contacts.begin(); c != contacts.end(); ++c)
      {
         // Only contacts registered with RFC 5626 outbound over exactly this flow.  Other contacts have an
         // address that can be reached by opening a new connection, so they are left to expire.  A client
         // that already re-registered over a new flow has a different flow key, so it is not touched.
         if(c->mRegId != 0 && c->mReceivedFrom.onlyUseExistingConnection && sameFlow(c->mReceivedFrom, flow))
         {
            InfoLog(<< "Flow terminated, removing outbound contact aor=" << aor << " contact=" << c->mContact
                    << " flow=" << flow);
            mRegDb->removeContact(aor, *c);
         }
      }
      mRegDb->unlockRecord(aor);
   }
   return removed;
}

size_t
OutboundFlowTable::removeEntries(const Tuple& flow, std::map<Data, Uri>& aors)
{
   size_t removed = 0;
   Lock lock(mMutex);
   const uint64_t now = Timer::getTimeMs();
   pruneClosedFlows(now);
   if(mClosedFlowMemoryMs > 0)
   {
      ClosedFlow closed;
      closed.mFlow = flow;
      closed.mExpires = now + mClosedFlowMemoryMs;
      mClosedFlowOrder.push_back(mClosedFlows.insert(std::make_pair(flow.getFlowKey(), closed)));
   }
   for(EntryMap::iterator it = mEntries.begin(); it != mEntries.end(); )
   {
      std::vector<Entry>& entries = it->second;
      for(std::vector<Entry>::iterator e = entries.begin(); e != entries.end(); )
      {
         if(sameFlow(e->mFlow, flow))
         {
            InfoLog(<< "Outbound flow table: " << it->first.first << " (reg-id " << e->mRegId
                    << ") no longer has flow " << flow << ": its connection closed");
            aors[e->mAor.toString()] = e->mAor;
            e = entries.erase(e);
            ++removed;
         }
         else
         {
            ++e;
         }
      }
      if(entries.empty())
      {
         mEntries.erase(it++);
      }
      else
      {
         ++it;
      }
   }
   return removed;
}

bool
OutboundFlowTable::findFlow(const OutboundBinding& binding,
                            const Tuple* exclude,
                            Tuple& flow,
                            uint32_t& flowRegId) const
{
   const Key key(binding.mAor, binding.mInstanceHash);
   const uint32_t regId = binding.mRegId;
   Lock lock(mMutex);
   EntryMap::const_iterator it = mEntries.find(key);
   if(it == mEntries.end())
   {
      return false;
   }
   const Entry* best = 0;
   for(std::vector<Entry>::const_iterator e = it->second.begin(); e != it->second.end(); ++e)
   {
      if(exclude && sameFlow(e->mFlow, *exclude))
      {
         continue;
      }
      const bool sameRegId = e->mRegId == regId;
      const bool bestSameRegId = best && best->mRegId == regId;
      if(!best ||
         (sameRegId && !bestSameRegId) ||
         (sameRegId == bestSameRegId && e->mSequence > best->mSequence))
      {
         best = &*e;
      }
   }
   if(!best)
   {
      return false;
   }
   flow = best->mFlow;
   flowRegId = best->mRegId;
   return true;
}

void
OutboundFlowTable::pruneClosedFlows(uint64_t now)
{
   while(!mClosedFlowOrder.empty() && mClosedFlowOrder.front()->second.mExpires <= now)
   {
      mClosedFlows.erase(mClosedFlowOrder.front());
      mClosedFlowOrder.pop_front();
   }
}

bool
OutboundFlowTable::isClosedFlow(const Tuple& flow) const
{
   std::pair<ClosedFlowMap::const_iterator, ClosedFlowMap::const_iterator> range =
      mClosedFlows.equal_range(flow.getFlowKey());
   for(ClosedFlowMap::const_iterator it = range.first; it != range.second; ++it)
   {
      if(sameFlow(it->second.mFlow, flow))
      {
         return true;
      }
   }
   return false;
}

size_t
OutboundFlowTable::size() const
{
   Lock lock(mMutex);
   size_t count = 0;
   for(EntryMap::const_iterator it = mEntries.begin(); it != mEntries.end(); ++it)
   {
      count += it->second.size();
   }
   return count;
}

/* ====================================================================

 Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
 All rights reserved.

 Redistribution and use in source and binary forms, with or without
 modification, are permitted provided that the following conditions are
 met:

 1. Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.

 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

 3. Neither the name of SIP Spectrum nor the names of its contributors
    may be used to endorse or promote products derived from this
    software without specific prior written permission.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

 ==================================================================== */
