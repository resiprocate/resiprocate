#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include "repro/monkeys/LoadBalancerTargetHandler.hxx"

#include <algorithm>

#include "repro/ProcessorMessage.hxx"
#include "repro/Proxy.hxx"
#include "repro/ProxyConfig.hxx"
#include "repro/RequestContext.hxx"
#include "repro/ResponseContext.hxx"
#include "repro/Target.hxx"
#include "resip/stack/ExtensionParameter.hxx"
#include "resip/stack/SipMessage.hxx"
#include "rutil/ConfigParse.hxx"
#include "rutil/Lock.hxx"
#include "rutil/Logger.hxx"
#include "rutil/ParseBuffer.hxx"
#include "rutil/ParseException.hxx"
#include "rutil/Timer.hxx"

#define RESIPROCATE_SUBSYSTEM resip::Subsystem::REPRO

using namespace resip;

namespace repro
{

KeyValueStore::Key LoadBalancerTargetHandler::mCheckedKey = Proxy::allocateRequestKeyValueStoreKey();
KeyValueStore::Key LoadBalancerTargetHandler::mTargetsKey = Proxy::allocateRequestKeyValueStoreKey();
KeyValueStore::Key LoadBalancerTargetHandler::mSilentKey = Proxy::allocateRequestKeyValueStoreKey();
KeyValueStore::Key LoadBalancerTargetHandler::mTakenKey = Proxy::allocateRequestKeyValueStoreKey();

namespace
{

// Posted when a target has had LoadBalancerNoResponseTimeoutMs to respond; comes back to this
// baboon through the target chain
class NoResponseTimeout : public ProcessorMessage
{
   public:
      NoResponseTimeout(const Processor& proc, const Data& requestTid, TransactionUser* tu, const Data& targetTid,
                        unsigned int timeoutMs) :
         ProcessorMessage(proc, requestTid, tu),
         mTargetTid(targetTid),
         mTimeoutMs(timeoutMs)
      {
      }

      virtual Message* clone() const { return new NoResponseTimeout(*this); }
      virtual EncodeStream& encode(EncodeStream& strm) const
      {
         return strm << "LoadBalancer NoResponseTimeout(tid=" << mTid << ", target=" << mTargetTid << ")";
      }
      virtual EncodeStream& encodeBrief(EncodeStream& strm) const { return encode(strm); }

      const Data mTargetTid;
      const unsigned int mTimeoutMs;
};

// A response code (100-699), or a range of them (such as 500-599), added to codes
bool
parseCodeRange(const Data& item, std::set<int>& codes)
{
   try
   {
      ParseBuffer pb(item);
      const int first = pb.integer();
      int last = first;
      if(!pb.eof())
      {
         pb.skipChar('-');
         last = pb.integer();
      }
      if(!pb.eof() || first < 100 || last > 699 || last < first)
      {
         return false;
      }
      for(int code = first; code <= last; ++code)
      {
         codes.insert(code);
      }
      return true;
   }
   catch(ParseException&)
   {
      return false;
   }
}

}

LoadBalancerTargetHandler::LoadBalancerTargetHandler(ProxyConfig& config) :
   Processor("LoadBalancerTargetHandler"),
   mRequestUriFilterData(config.getConfigData("LoadBalancerRequestUriFilter", "")),
   mPolicy(WeightedRandom),
   mMaxAttempts(static_cast<unsigned int>(config.getConfigUnsignedLong("LoadBalancerMaxAttempts", 0))),
   mNoResponseTimeoutMs(static_cast<unsigned int>(config.getConfigUnsignedLong("LoadBalancerNoResponseTimeoutMs", 2000))),
   mDemotionMs(static_cast<unsigned int>(config.getConfigUnsignedLong("LoadBalancerDemotionMs", 10000))),
   mMaxDemotionMs(static_cast<unsigned int>(config.getConfigUnsignedLong("LoadBalancerMaxDemotionMs", 60000))),
   mRandom(std::random_device()())
{
   config.getConfigValue("LoadBalancerContactFeatures", mContactFeatures);

   std::vector<Data> methods;
   config.getConfigValue("LoadBalancerMethods", methods);
   if(methods.empty())
   {
      methods.push_back("INVITE");
   }
   for(std::vector<Data>::const_iterator m = methods.begin(); m != methods.end(); ++m)
   {
      const MethodTypes method = getMethodType(*m);
      if(method == UNKNOWN)
      {
         ErrLog(<< "LoadBalancerMethods: ignoring unknown method " << *m);
      }
      else
      {
         mMethods.insert(method);
      }
   }

   const Data policy = config.getConfigData("LoadBalancerPolicy", "WeightedRandom", true);
   if(!parsePolicy(policy, mPolicy))
   {
      ErrLog(<< "LoadBalancerPolicy: unknown policy " << policy << ", using WeightedRandom");
   }

   const Data codes = config.getConfigData("LoadBalancerFailoverCodes", "408,430,480,486,500-599", true);
   if(!parseCodeList(codes, mFailoverCodes))
   {
      ErrLog(<< "LoadBalancerFailoverCodes: could not parse all of " << codes);
   }

   if(!mRequestUriFilterData.empty())
   {
      // As GeoProximityRequestUriFilter: ECMAScript syntax, closest to the PCRE once used
      try
      {
         mRequestUriFilter.reset(new std::regex(mRequestUriFilterData.c_str(),
                                                std::regex_constants::ECMAScript | std::regex_constants::nosubs));
      }
      catch(std::regex_error&)
      {
         ErrLog(<< "LoadBalancerRequestUriFilter has an invalid expression: " << mRequestUriFilterData
                << ": it will match no Request-URI");
      }
   }

   InfoLog(<< "LoadBalancerTargetHandler: contact features=" << config.getConfigData("LoadBalancerContactFeatures", "")
           << ", request URI filter=" << mRequestUriFilterData
           << ", methods=" << config.getConfigData("LoadBalancerMethods", "INVITE", true)
           << ", policy=" << (mPolicy == RoundRobin ? "RoundRobin" : "WeightedRandom")
           << ", failover codes=" << codes << ", max attempts=" << mMaxAttempts.load()
           << ", no response timeout=" << mNoResponseTimeoutMs.load() << "ms"
           << ", demotion=" << mDemotionMs << "ms (max " << mMaxDemotionMs << "ms)");
}

LoadBalancerTargetHandler::~LoadBalancerTargetHandler()
{
}

void
LoadBalancerTargetHandler::clearDemotions()
{
   Lock lock(mMutex);
   mDemotions.clear();
}

Data
LoadBalancerTargetHandler::nodeKey(const Target& target)
{
   // The instance stays the same when the node registers again over a new connection
   const Data& instance = target.rec().mInstance;
   return instance.empty() ? Data::from(target.rec().mContact.uri()) : instance;
}

void
LoadBalancerTargetHandler::demote(const Target& target, DemotionReason reason, uint32_t retryAfterSecs)
{
   if(mDemotionMs == 0)
   {
      return;
   }
   uint64_t durationMs = mDemotionMs;
   if(retryAfterSecs > 0)
   {
      durationMs = std::min<uint64_t>(static_cast<uint64_t>(retryAfterSecs) * 1000, mMaxDemotionMs);
   }
   const uint64_t now = Timer::getTimeMs();
   {
      Lock lock(mMutex);
      Demotion& demotion = mDemotions[nodeKey(target)];
      demotion.mSince = now;  // a node demoted again goes to the back of the demoted ones
      demotion.mUntil = now + durationMs;
      demotion.mReason = reason;
   }
   InfoLog(<< "LoadBalancer: demoting " << target.uri() << " for " << durationMs << "ms ("
           << (reason == NoResponse ? "no response" : (reason == Busy ? "busy" : "failed")) << ")");
}

void
LoadBalancerTargetHandler::noteResponse(RequestContext& rc, const Target& target, int code)
{
   const uint64_t taken = static_cast<const KeyValueStore&>(rc.getKeyValueStore()).getUInt64Value(mTakenKey);
   Lock lock(mMutex);
   std::map<Data, Demotion>::iterator d = mDemotions.find(nodeKey(target));
   if(d == mDemotions.end())
   {
      return;
   }
   bool working = false;
   if(d->second.mReason == NoResponse)
   {
      working = true;  // it answers again, whatever it says (a failover code demotes it again)
   }
   else if(d->second.mReason == Failed)
   {
      // Only a request that arrived after the demotion tells something new: a 2xx to an older one may
      // have been on its way already
      working = code >= 200 && code < 300 && taken >= d->second.mSince;
   }
   if(working)
   {
      InfoLog(<< "LoadBalancer: " << target.uri() << " answered " << code << ": no longer demoted");
      mDemotions.erase(d);
   }
}

Processor::processor_action_t
LoadBalancerTargetHandler::process(RequestContext& rc)
{
   KeyValueStore& store = rc.getKeyValueStore();
   if(!store.getBoolValue(mCheckedKey))
   {
      // First run: the request processors are done, and nothing has been started yet
      store.setBoolValue(mCheckedKey, true);
      if(!takeRequest(rc))
      {
         return Processor::Continue;
      }
      store.setUInt64Value(mTakenKey, Timer::getTimeMs());
      std::vector<Data> order;
      orderTargets(rc, order);
      store.setDataListValue(mTargetsKey, order);
   }
   ResponseContext& rsp = rc.getResponseContext();

   // Every response from a node of a request we took tells about the node, even once we are done
   // with the request (a silent node that answers late, say)
   SipMessage* sip = dynamic_cast<SipMessage*>(rc.getCurrentEvent());
   if(sip && sip->isResponse() && static_cast<const KeyValueStore&>(store).getUInt64Value(mTakenKey) != 0)
   {
      const Target* target = rsp.getTarget(rsp.mCurrentResponseTid);
      if(target)
      {
         const int code = sip->header(h_StatusLine).responseCode();
         // The stack makes up some responses itself: a 408 when the node never answered (Timer B), a
         // 430 or 503 when the connection failed.  They say nothing about the node working again.
         const bool fromNode = sip->isFromWire();
         if(fromNode)
         {
            noteResponse(rc, *target, code);
         }
         if(code >= 300 && code < 600 && mFailoverCodes.count(code))
         {
            DemotionReason reason = Failed;
            if(code == 486)
            {
               reason = Busy;
            }
            else if(code == 408 && !fromNode)
            {
               reason = NoResponse;
            }
            demote(*target, reason,
                   sip->exists(h_RetryAfter) ? static_cast<uint32_t>(sip->header(h_RetryAfter).value()) : 0);
         }
      }
   }

   // Our own timer: the other baboons must not act on it, so it always ends the chain here
   const NoResponseTimeout* timeout = dynamic_cast<const NoResponseTimeout*>(rc.getCurrentEvent());
   const processor_action_t done = timeout ? Processor::SkipAllChains : Processor::Continue;

   // A copy: stopTrying clears the stored list
   const std::vector<Data> order = static_cast<const KeyValueStore&>(store).getDataListValue(mTargetsKey);
   if(order.empty())
   {
      return done;  // not ours, or done with
   }

   if(timeout)
   {
      const Data& tid = timeout->mTargetTid;
      if(!rsp.isActive(tid) || rsp.hasReceivedProvisional(tid))
      {
         return Processor::SkipAllChains;  // it has responded
      }
      const Target* target = rsp.getTarget(tid);
      InfoLog(<< "LoadBalancer: no response from " << (target ? Data::from(target->uri()) : tid) << " to "
              << rc.getOriginalRequest().brief() << " in " << timeout->mTimeoutMs
              << "ms: trying the next target, but still waiting for this one");
      store.getDataListValue(mSilentKey).push_back(tid);
      if(target)
      {
         demote(*target, NoResponse, 0);
      }
   }

   if(sip && sip->isResponse())
   {
      const int code = sip->header(h_StatusLine).responseCode();
      // A 2xx ends the search in ResponseContext, which also cancels the other targets
      if(code >= 300)
      {
         // The response's own Via has been removed by now, so its transaction id is the request's
         const Target* target = rsp.getTarget(rsp.mCurrentResponseTid);
         const Data uri = target ? Data::from(target->uri()) : rsp.mCurrentResponseTid;
         if(code < 600 && mFailoverCodes.count(code))
         {
            InfoLog(<< "LoadBalancer: " << uri << " answered " << code << " to "
                    << rc.getOriginalRequest().brief() << ", a failover code");
         }
         else
         {
            // Every server would give the same answer (488, 403, ...).  For a 6xx ResponseContext has
            // already dropped the targets not yet tried, so there is nothing left to stop.
            InfoLog(<< "LoadBalancer: " << uri << " answered " << code << " to "
                    << rc.getOriginalRequest().brief() << ", not a failover code: not trying the other targets");
            stopTrying(rc, order);
            return Processor::Continue;
         }
      }
   }

   // Wait for the targets still running, unless their no-response timer has fired
   for(std::vector<Data>::const_iterator tid = order.begin(); tid != order.end(); ++tid)
   {
      if(rsp.isActive(*tid) && !givenUpOn(rc, *tid))
      {
         return Processor::SkipAllChains;
      }
   }

   size_t tried = 0;
   for(std::vector<Data>::const_iterator tid = order.begin(); tid != order.end(); ++tid)
   {
      if(!rsp.isCandidate(*tid))
      {
         ++tried;
      }
   }
   const unsigned int maxAttempts = mMaxAttempts;
   if(maxAttempts > 0 && tried >= maxAttempts && tried < order.size())
   {
      InfoLog(<< "LoadBalancer: " << rc.getOriginalRequest().brief() << " has been tried on " << tried
              << " targets (LoadBalancerMaxAttempts): not trying the other " << (order.size() - tried));
      stopTrying(rc, order);
      return done;
   }

   size_t position = 0;
   for(std::vector<Data>::const_iterator tid = order.begin(); tid != order.end(); ++tid)
   {
      ++position;
      // A target may fail to start (a duplicate, or a send error): then try the next one
      if(rsp.isCandidate(*tid) && rsp.beginClientTransaction(*tid))
      {
         const Target* target = rsp.getTarget(*tid);
         InfoLog(<< "LoadBalancer: trying target " << position << " of " << order.size() << " for "
                 << rc.getOriginalRequest().brief() << ": " << (target ? Data::from(target->uri()) : *tid));
         startNoResponseTimer(rc, *tid);
         return Processor::SkipAllChains;
      }
   }

   // All tried: ResponseContext forwards the best response when the last one ends, which includes
   // any silent target still running
   InfoLog(<< "LoadBalancer: all " << order.size() << " targets for " << rc.getOriginalRequest().brief()
           << " have been tried" << (rsp.hasActiveTransactions() ? "; waiting for the ones that have not responded" : ""));
   store.setDataListValue(mTargetsKey, std::vector<Data>());
   return done;
}

void
LoadBalancerTargetHandler::startNoResponseTimer(RequestContext& rc, const Data& tid)
{
   const unsigned int timeoutMs = mNoResponseTimeoutMs;
   if(timeoutMs == 0)
   {
      return;
   }
   Proxy& proxy = rc.getProxy();
   proxy.postMS(std::unique_ptr<ApplicationMessage>(
                   new NoResponseTimeout(*this, rc.getTransactionId(), &proxy, tid, timeoutMs)),
                timeoutMs);
}

bool
LoadBalancerTargetHandler::givenUpOn(RequestContext& rc, const Data& tid) const
{
   if(rc.getResponseContext().hasReceivedProvisional(tid))
   {
      return false;  // it was only slow, and may yet answer: wait for it as for any other
   }
   const std::vector<Data>& silent = static_cast<const KeyValueStore&>(rc.getKeyValueStore()).getDataListValue(mSilentKey);
   return std::find(silent.begin(), silent.end(), tid) != silent.end();
}

bool
LoadBalancerTargetHandler::takeRequest(RequestContext& rc)
{
   const SipMessage& request = rc.getOriginalRequest();
   if(mMethods.find(request.method()) == mMethods.end())
   {
      return false;
   }

   ResponseContext& rsp = rc.getResponseContext();
   const ResponseContext::TransactionMap& candidates = rsp.getCandidateTransactionMap();
   if(candidates.empty() || rsp.hasActiveTransactions())
   {
      return false;
   }

   if(mRequestUriFilter &&
      std::regex_search(Data::from(request.header(h_RequestLine).uri()).c_str(), *mRequestUriFilter))
   {
      return true;  // all of its targets
   }

   // Only the targets with one of the feature tags, if there are any
   std::vector<Data> others;
   bool tagged = false;
   for(ResponseContext::TransactionMap::const_iterator c = candidates.begin(); c != candidates.end(); ++c)
   {
      if(hasContactFeature(c->second->rec().mContact))
      {
         tagged = true;
      }
      else
      {
         others.push_back(c->first);
      }
   }
   if(!tagged)
   {
      return false;
   }
   for(std::vector<Data>::const_iterator tid = others.begin(); tid != others.end(); ++tid)
   {
      const Target* target = rsp.getTarget(*tid);
      WarningLog(<< "LoadBalancer: not trying " << (target ? Data::from(target->rec().mContact) : *tid)
                 << " for " << request.brief()
                 << ": it has none of the load balanced contact features, but other targets of "
                 << request.header(h_RequestLine).uri().getAor() << " do");
      rsp.cancelClientTransaction(*tid);  // a Candidate is just terminated
   }
   return true;
}

bool
LoadBalancerTargetHandler::hasContactFeature(const NameAddr& contact) const
{
   for(std::vector<Data>::const_iterator f = mContactFeatures.begin(); f != mContactFeatures.end(); ++f)
   {
      if(contact.exists(ExtensionParameter(*f)))
      {
         return true;
      }
   }
   return false;
}

void
LoadBalancerTargetHandler::orderTargets(RequestContext& rc, std::vector<Data>& order)
{
   ResponseContext& rsp = rc.getResponseContext();

   // Take every target out of the queues, so that no other baboon starts one
   std::vector<Target*> targets;
   std::list<std::list<Data> >& queues = rsp.mTransactionQueueCollection;
   for(std::list<std::list<Data> >::const_iterator q = queues.begin(); q != queues.end(); ++q)
   {
      for(std::list<Data>::const_iterator tid = q->begin(); tid != q->end(); ++tid)
      {
         Target* target = rsp.getTarget(*tid);
         if(target && rsp.isCandidate(*tid))
         {
            targets.push_back(target);
         }
      }
   }
   queues.clear();

   std::vector<size_t> indexes;
   if(mPolicy == RoundRobin)
   {
      // A stable order, so that "one further along" means the same targets from request to request
      std::sort(targets.begin(), targets.end(),
                [](const Target* a, const Target* b) { return Data::from(a->uri()) < Data::from(b->uri()); });
      const Data aor = rc.getOriginalRequest().header(h_RequestLine).uri().getAor();
      uint64_t position;
      {
         Lock lock(mMutex);
         position = mRoundRobinPositions[aor]++;
      }
      indexes = roundRobinOrder(targets.size(), position);
   }
   else
   {
      std::vector<int> weights;
      for(std::vector<Target*>::const_iterator t = targets.begin(); t != targets.end(); ++t)
      {
         weights.push_back((*t)->getPriority());  // q-value x 1000
      }
      Lock lock(mMutex);
      indexes = weightedRandomOrder(weights, mRandom);
   }

   // Demoted nodes last: busy or failed ones, then silent ones, each oldest demotion first
   std::vector<uint64_t> demotedSince(targets.size(), 0);
   std::vector<bool> silent(targets.size(), false);
   {
      const uint64_t now = Timer::getTimeMs();
      Lock lock(mMutex);
      for(std::map<Data, Demotion>::iterator d = mDemotions.begin(); d != mDemotions.end();)
      {
         if(d->second.mUntil <= now)
         {
            mDemotions.erase(d++);
         }
         else
         {
            ++d;
         }
      }
      for(size_t i = 0; i < targets.size(); ++i)
      {
         std::map<Data, Demotion>::const_iterator d = mDemotions.find(nodeKey(*targets[i]));
         if(d != mDemotions.end())
         {
            demotedSince[i] = d->second.mSince;
            silent[i] = d->second.mReason == NoResponse;
         }
      }
   }
   indexes = demotedLast(indexes, demotedSince, silent);

   Data list;
   for(std::vector<size_t>::const_iterator i = indexes.begin(); i != indexes.end(); ++i)
   {
      order.push_back(targets[*i]->tid());
      list += (list.empty() ? "" : ", ");
      list += Data::from(targets[*i]->uri());
      if(demotedSince[*i] != 0)
      {
         list += silent[*i] ? " (demoted, silent)" : " (demoted)";
      }
   }
   InfoLog(<< "LoadBalancer: " << rc.getOriginalRequest().brief() << ": " << order.size()
           << " targets, to be tried in this order: " << list);
}

void
LoadBalancerTargetHandler::stopTrying(RequestContext& rc, const std::vector<Data>& order)
{
   ResponseContext& rsp = rc.getResponseContext();
   for(std::vector<Data>::const_iterator tid = order.begin(); tid != order.end(); ++tid)
   {
      if(rsp.isCandidate(*tid))
      {
         rsp.cancelClientTransaction(*tid);  // a Candidate is just terminated
      }
   }
   rc.getKeyValueStore().setDataListValue(mTargetsKey, std::vector<Data>());
   // The response that ended the search was not forwarded, since targets were still waiting then
   rsp.forwardBestResponseIfDone();
}

std::vector<size_t>
LoadBalancerTargetHandler::weightedRandomOrder(const std::vector<int>& weights, std::mt19937& random)
{
   std::vector<size_t> order;
   std::vector<size_t> weighted;
   std::vector<size_t> unweighted;
   for(size_t i = 0; i < weights.size(); ++i)
   {
      (weights[i] > 0 ? weighted : unweighted).push_back(i);
   }

   while(!weighted.empty())
   {
      uint64_t total = 0;
      for(std::vector<size_t>::const_iterator i = weighted.begin(); i != weighted.end(); ++i)
      {
         total += static_cast<uint64_t>(weights[*i]);
      }
      uint64_t pick = std::uniform_int_distribution<uint64_t>(0, total - 1)(random);
      std::vector<size_t>::iterator chosen = weighted.begin();
      while(pick >= static_cast<uint64_t>(weights[*chosen]))
      {
         pick -= static_cast<uint64_t>(weights[*chosen]);
         ++chosen;
      }
      order.push_back(*chosen);
      weighted.erase(chosen);
   }

   std::shuffle(unweighted.begin(), unweighted.end(), random);
   order.insert(order.end(), unweighted.begin(), unweighted.end());
   return order;
}

std::vector<size_t>
LoadBalancerTargetHandler::demotedLast(const std::vector<size_t>& order, const std::vector<uint64_t>& demotedSince,
                                       const std::vector<bool>& silent)
{
   std::vector<size_t> result;
   std::vector<size_t> demoted;
   for(std::vector<size_t>::const_iterator i = order.begin(); i != order.end(); ++i)
   {
      (demotedSince[*i] != 0 ? demoted : result).push_back(*i);
   }
   // A node that answered "busy" is full now; one that did not answer may be dead, so it comes last.
   // Otherwise a busy node, demoted again on every 486, would always be newer than a frozen one.
   std::stable_sort(demoted.begin(), demoted.end(),
                    [&demotedSince, &silent](size_t a, size_t b)
                    {
                       if(silent[a] != silent[b])
                       {
                          return !silent[a];
                       }
                       return demotedSince[a] < demotedSince[b];
                    });
   result.insert(result.end(), demoted.begin(), demoted.end());
   return result;
}

std::vector<size_t>
LoadBalancerTargetHandler::roundRobinOrder(size_t count, uint64_t position)
{
   std::vector<size_t> order;
   for(size_t i = 0; i < count; ++i)
   {
      order.push_back(static_cast<size_t>((position + i) % count));
   }
   return order;
}

bool
LoadBalancerTargetHandler::parseCodeList(const Data& list, std::set<int>& codes)
{
   bool ok = true;
   codes.clear();
   std::vector<Data> items;
   ConfigParse::splitList(list, items);
   for(std::vector<Data>::const_iterator item = items.begin(); item != items.end(); ++item)
   {
      if(!parseCodeRange(*item, codes))
      {
         ok = false;
      }
   }
   return ok;
}

bool
LoadBalancerTargetHandler::parsePolicy(const Data& name, Policy& policy)
{
   if(isEqualNoCase(name, "RoundRobin"))
   {
      policy = RoundRobin;
      return true;
   }
   policy = WeightedRandom;
   return isEqualNoCase(name, "WeightedRandom");
}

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
