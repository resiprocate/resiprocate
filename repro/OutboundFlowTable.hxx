#if !defined(REPRO_OUTBOUNDFLOWTABLE_HXX)
#define REPRO_OUTBOUNDFLOWTABLE_HXX

#include <cstdint>
#include <deque>
#include <map>
#include <utility>
#include <vector>

#include "resip/stack/Tuple.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/Data.hxx"
#include "rutil/Mutex.hxx"

namespace resip
{
class ContactInstanceRecord;
class RegistrationPersistenceManager;
}

namespace repro
{

/** An RFC 5626 registration binding, as a binding token names it (see OutboundFlowTable::makeBindingToken):
    an AOR, a UA instance registered under it, and the reg-id of one of that instance's flows. */
struct OutboundBinding
{
   OutboundBinding() : mRegId(0) {}
   resip::Data mAor;           // the AOR, as the table keys it (no scheme or port; see makeBinding)
   resip::Data mInstanceHash;  // see OutboundFlowTable::instanceHash
   uint32_t mRegId;            // the reg-id of the flow the dialog was set up over
};

/** The RFC 5626 outbound flows to this proxy that each registered UA instance has sent a REGISTER
    over, for routing in-dialog requests by binding token (see makeBindingToken).

    The Registrar adds an entry for each contact of every REGISTER it accepts that arrived over a
    direct outbound flow - un-registrations included: a UA sends those over its current flow, and may
    keep its dialogs (eg: while it drains).  An entry is only removed when its connection closes
    (removeFlow, which the Proxy calls for every connection the stack closes), so the table holds
    every live outbound flow, whether or not the registration over it has since been refreshed,
    replaced by one over another flow, removed or expired.  Contacts copied from other proxies by
    registration sync never pass through the Registrar, so their flows (which are not to this proxy)
    are never added.

    When a flow's connection closes, removeFlow also removes from the registration database the
    RFC 5626 outbound contacts registered over it, as RFC 5626 section 7 requires of a registrar
    ("invalidate all the bindings that use that flow"), instead of leaving them registered until
    they expire or a request to one fails with a 430.  Only the AORs the table has an entry on that
    flow for are looked at.

    The Registrar may accept a REGISTER after its connection has closed (authentication is
    asynchronous), so the table remembers closed flows for a while and does not add them back.

    Thread safe: the Registrar adds from the DUM thread, and the Proxy reads and removes from its own. */
class OutboundFlowTable
{
   public:
      /** regDb (not owned) is the registrar's registration database, from which removeFlow removes
          the outbound contacts registered over a closed flow; nullptr to leave the database alone.
          closedFlowMemoryMs: how long a closed flow is remembered, so that a REGISTER accepted after
          its connection closed does not add it back. */
      explicit OutboundFlowTable(resip::RegistrationPersistenceManager* regDb, uint64_t closedFlowMemoryMs = 60000);

      /// Binary MD5 of a +sip.instance value, first 8 bytes: how binding tokens name an instance.
      static resip::Data instanceHash(const resip::Data& instance);

      /// The binding for instance's reg-id registered under aor
      static OutboundBinding makeBinding(const resip::Uri& aor, const resip::Data& instance, uint32_t regId);

      /** RFC 5626 binding tokens.  When a proxy record-routes a request to a UA over its outbound
          flow, the Record-Route user part names the UA's registration binding rather than the flow
          itself, so any proxy that shares the key (FlowTokenSecret), and that the UA is registered
          with, can route the dialog's later requests: each one goes over the UA's current flow on
          that proxy, found by findFlow.  A dialog's route set never changes, so a token naming the
          flow would pin the dialog to one connection on one proxy.
          The table keeps the last flow a UA registered or un-registered over, so a UA that
          un-registers and keeps its dialogs (RFC 3261 does not tie them together) can still be
          reached while that connection stays up.  A request whose binding has no flow on the proxy
          gets a 481.
          makeBindingToken returns the Record-Route user part for binding, signed (HMAC-SHA1) with
          key (Proxy::FlowTokenSalt).  The instance is hashed, so the token does not reveal it. */
      static resip::Data makeBindingToken(const OutboundBinding& binding, const resip::Data& key);
      /// Returns true if user (a Route user part) is a binding token, valid or not.
      static bool isBindingToken(const resip::Data& user);
      /** Decodes and checks a binding token.  Returns false if it is not one, or is not valid
          (tampered with, or signed with another key). */
      static bool parseBindingToken(const resip::Data& user, const resip::Data& key, OutboundBinding& binding);

      /** Records that a REGISTER for aor arrived over rec.mReceivedFrom, if rec is an RFC 5626
          outbound contact with a direct flow to this proxy, as ServerRegistration builds it
          (mUseFlowRouting, onlyUseExistingConnection, a flow key, an instance and a reg-id), and
          that flow's connection has not closed.  Returns false, and does nothing, otherwise. */
      bool addRegistration(const resip::Uri& aor, const resip::ContactInstanceRecord& rec);

      /** The flow's connection has closed: forgets every entry on it, removes the outbound contacts
          registered over it from the registration database (for the AORs of those entries), and
          remembers the flow for a while so that it is not added again.  Returns how many entries
          there were.  Do not call with the database's record lock held. */
      size_t removeFlow(const resip::Tuple& flow);

      /** Finds a live flow for binding's instance: the flow most recently registered over with the
          binding's reg-id if there is one, otherwise the flow most recently registered over with any
          reg-id.  exclude, if given, is skipped (a flow that has failed).  Returns false if there is
          none. */
      bool findFlow(const OutboundBinding& binding,
                    const resip::Tuple* exclude,
                    resip::Tuple& flow,
                    uint32_t& flowRegId) const;

      /// Number of entries (one per instance, reg-id and flow)
      size_t size() const;

   private:
      struct Entry
      {
         resip::Tuple mFlow;
         uint32_t mRegId;
         uint64_t mSequence;  // when it was last registered over (higher is more recent)
         resip::Uri mAor;     // the AOR as registered (the registration database's key)
      };
      typedef std::pair<resip::Data, resip::Data> Key;  // AOR (see aorKey), instance hash
      typedef std::map<Key, std::vector<Entry> > EntryMap;

      // A closed flow, remembered until mExpires (ms).  Indexed by flow key: socket numbers are
      // reused, so a flow is only the same one if its address matches too (see sameFlow).
      struct ClosedFlow
      {
         resip::Tuple mFlow;
         uint64_t mExpires;
      };
      typedef std::multimap<resip::FlowKey, ClosedFlow> ClosedFlowMap;

      static resip::Data aorKey(const resip::Uri& aor);
      static bool sameFlow(const resip::Tuple& a, const resip::Tuple& b);
      // The table part of removeFlow: removes the flow's entries and adds their AORs to aors
      size_t removeEntries(const resip::Tuple& flow, std::map<resip::Data, resip::Uri>& aors);
      // Forgets closed flows whose time is up.  Call with mMutex held.
      void pruneClosedFlows(uint64_t now);
      // True if flow closed recently.  Call with mMutex held.
      bool isClosedFlow(const resip::Tuple& flow) const;

      resip::RegistrationPersistenceManager* mRegDb;  // not owned; may be null
      mutable resip::Mutex mMutex;
      EntryMap mEntries;
      uint64_t mSequence;
      const uint64_t mClosedFlowMemoryMs;
      ClosedFlowMap mClosedFlows;
      std::deque<ClosedFlowMap::iterator> mClosedFlowOrder;  // oldest first

      // disabled
      OutboundFlowTable(const OutboundFlowTable&);
      OutboundFlowTable& operator=(const OutboundFlowTable&);
};

}

#endif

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
