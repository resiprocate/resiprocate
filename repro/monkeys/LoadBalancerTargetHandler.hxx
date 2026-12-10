#if !defined(REPRO_LOADBALANCERTARGETHANDLER_HXX)
#define REPRO_LOADBALANCERTARGETHANDLER_HXX

#include <atomic>
#include <map>
#include <memory>
#include <random>
#include <regex>
#include <set>
#include <vector>

#include "repro/Processor.hxx"
#include "resip/stack/MethodTypes.hxx"
#include "rutil/Data.hxx"
#include "rutil/KeyValueStore.hxx"
#include "rutil/Mutex.hxx"

namespace resip
{
class NameAddr;
}

namespace repro
{
class ProxyConfig;
class RequestContext;
class Target;

/*
  A baboon that spreads requests over the registrations of an AOR, and moves on to another one when
  a registration fails: for a pool of servers, such as SIPREC recording servers (SRS), that all
  register under one AOR.

  It takes a request when its method is in LoadBalancerMethods (default: INVITE), and either:
  - its Request-URI matches LoadBalancerRequestUriFilter: then all of its targets are load balanced;
    or
  - at least one of its targets is a registration whose Contact carries one of the feature tags in
    LoadBalancerContactFeatures (for example +sip.srs, RFC 7866): then only those targets are load
    balanced, and the others, which match neither, are dropped, with a warning, and never tried.
    That way a stray registration on the AOR of a pool (made with the pool's credentials, say) does
    not get its requests.
  Other requests (to a PBX user's phones, say) are left to the rest of the chain, which forks them
  as usual.

  It then tries the targets one at a time (serially), in an order set by LoadBalancerPolicy:
  - WeightedRandom (default): a random pick weighted by q-value, so registrations with a higher q get
    more requests (all at q=1.0, or with no q, is a plain random order).  Registrations with q=0 are
    tried only after all the others.
  - RoundRobin: each request to the AOR starts one registration further along than the last one did.

  When a target answers with a final response:
  - a code in LoadBalancerFailoverCodes (default 408,430,480,486,500-599) means that server could
    not take the request (full, draining, or failed), so the next target is tried;
  - any other 3xx-5xx code would be the same on every server (488, 403, ...), so the targets not yet
    tried are dropped and the best response goes back to the caller;
  - a 2xx is handled by repro as usual, and a 6xx ends the search (ResponseContext drops the targets
    not yet tried, RFC 3261 16.7 step 5).
  LoadBalancerMaxAttempts (default 0: all of them) caps how many targets a request is tried on.

  A target that sends no response at all within LoadBalancerNoResponseTimeoutMs (default 2000; 0
  turns this off) may be frozen: its connection still looks alive, so repro would otherwise wait
  for Timer B (32s), or until the flow is found dead.  For an INVITE any provisional response,
  100 Trying included, counts; other methods have to send their final response in that time.  When
  the timer fires, the next target is tried, but the silent one is not cancelled: it may only be
  slow.  If another target answers 2xx, repro cancels the silent one as usual (the stack holds its
  CANCEL until it sends a provisional response, RFC 3261 9.1).  If the other targets fail, the
  best response is only sent once the silent target has ended (it answers, or its transaction
  times out), so a slow target that does answer still gets the call.

  Demotion: a node that answers with a failover code, or sends no response in time, is demoted for
  LoadBalancerDemotionMs (default 10000; 0 turns this off), or for the response's Retry-After
  (capped at LoadBalancerMaxDemotionMs, default 60000).  Each proxy keeps its own table, by the
  node's +sip.instance (or its Contact URI).  While demoted, a node is tried after every other node,
  q=0 ones included, so new requests go to nodes that may have room; it is never skipped, so it is
  still tried when no other node takes the request.  Demoted nodes that answered (busy, failed) are
  tried before those that did not (silent: they may be dead), each oldest demotion first: the node
  that was turned down longest ago is the likeliest to have room again.  Only a response from the
  node counts as an answer; a 408 the stack makes up (Timer B) counts as no response.  A demotion ends
  early when the node shows it is working again: for a node that did not respond, any response; for
  one that failed (408, 5xx, ...), a 2xx to a request that arrived after it was demoted.  A 486 is
  never ended early: a node that was full and then took one more request has probably just filled
  again.

  This baboon must come first in the target chain: while it has targets to try it skips the rest of
  the chain, so that no other baboon starts them.
*/
class LoadBalancerTargetHandler : public Processor
{
   public:
      enum Policy
      {
         WeightedRandom,
         RoundRobin
      };

      explicit LoadBalancerTargetHandler(ProxyConfig& config);
      virtual ~LoadBalancerTargetHandler();

      virtual processor_action_t process(RequestContext& rc);

      // For tests: 0 tries all the targets
      void setMaxAttempts(unsigned int maxAttempts) { mMaxAttempts = maxAttempts; }
      // For tests: 0 turns the no-response timer off
      void setNoResponseTimeoutMs(unsigned int timeoutMs) { mNoResponseTimeoutMs = timeoutMs; }
      // For tests: forgets every demotion
      void clearDemotions();

      // The order to try targets in, as indexes into weights: a random pick weighted by each weight,
      // then the targets with a weight of 0 (or less) in random order.
      static std::vector<size_t> weightedRandomOrder(const std::vector<int>& weights, std::mt19937& random);
      // 0..count-1, starting at position % count
      static std::vector<size_t> roundRobinOrder(size_t count, uint64_t position);
      // order (indexes into demotedSince) with the demoted entries moved to the end: first those demoted
      // for an answer (busy, failed), then those demoted for not responding (silent), each oldest
      // demotion first; the others keep their order.  demotedSince is 0 for an entry that is not demoted.
      static std::vector<size_t> demotedLast(const std::vector<size_t>& order, const std::vector<uint64_t>& demotedSince,
                                             const std::vector<bool>& silent);
      // Parses a list of response codes and ranges (such as "408,430,500-599") into codes.  Returns
      // false (and leaves out what it could not parse) if part of it is not valid.
      static bool parseCodeList(const resip::Data& list, std::set<int>& codes);
      // Parses LoadBalancerPolicy; returns false, and sets WeightedRandom, if the name is not known
      static bool parsePolicy(const resip::Data& name, Policy& policy);

   private:
      // Whether this baboon takes the request; if it does, the targets it will not try are dropped
      bool takeRequest(RequestContext& rc);
      bool hasContactFeature(const resip::NameAddr& contact) const;
      void orderTargets(RequestContext& rc, std::vector<resip::Data>& order);
      // Drops the targets of order not yet tried, and forwards the best response if nothing is left
      void stopTrying(RequestContext& rc, const std::vector<resip::Data>& order);
      // Starts the no-response timer for a target just started
      void startNoResponseTimer(RequestContext& rc, const resip::Data& tid);
      // Whether the next target may be started without waiting for this active one: its
      // no-response timer has fired, and it has not responded since
      bool givenUpOn(RequestContext& rc, const resip::Data& tid) const;

      enum DemotionReason
      {
         NoResponse,
         Busy,    // 486
         Failed   // any other failover code
      };
      struct Demotion
      {
         uint64_t mSince;  // ms (Timer::getTimeMs)
         uint64_t mUntil;
         DemotionReason mReason;
      };
      // The key of the demotion table for a target: its +sip.instance, or its Contact URI
      static resip::Data nodeKey(const Target& target);
      // retryAfterSecs: from the response, or 0
      void demote(const Target& target, DemotionReason reason, uint32_t retryAfterSecs);
      // Ends the target's demotion early if this response shows the node is working again
      void noteResponse(RequestContext& rc, const Target& target, int code);

      static resip::KeyValueStore::Key mCheckedKey;  // set once the request has been looked at
      static resip::KeyValueStore::Key mTargetsKey;  // the targets this baboon tries, in order (tids)
      static resip::KeyValueStore::Key mSilentKey;   // the targets whose no-response timer fired (tids)
      static resip::KeyValueStore::Key mTakenKey;    // when this baboon took the request (ms), or 0

      std::vector<resip::Data> mContactFeatures;
      std::set<resip::MethodTypes> mMethods;
      resip::Data mRequestUriFilterData;
      std::unique_ptr<std::regex> mRequestUriFilter;
      Policy mPolicy;
      std::set<int> mFailoverCodes;
      std::atomic<unsigned int> mMaxAttempts;  // set by tests from another thread
      std::atomic<unsigned int> mNoResponseTimeoutMs;  // likewise
      unsigned int mDemotionMs;
      unsigned int mMaxDemotionMs;

      // Shared by every request: processors run on the Proxy's thread, but are guarded in case
      resip::Mutex mMutex;
      std::mt19937 mRandom;
      std::map<resip::Data, uint64_t> mRoundRobinPositions;  // by AOR
      std::map<resip::Data, Demotion> mDemotions;  // by nodeKey; expired ones are pruned as requests are ordered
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
