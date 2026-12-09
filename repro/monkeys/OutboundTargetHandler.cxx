#include "repro/monkeys/OutboundTargetHandler.hxx"

#include "rutil/Logger.hxx"
#include "resip/stack/InteropHelper.hxx"
#include "resip/stack/SipMessage.hxx"
#include "repro/OutboundTarget.hxx"
#include "repro/ResponseContext.hxx"
#include "repro/RequestContext.hxx"
#include "repro/Proxy.hxx"
#include "repro/Target.hxx"

#include <utility>

#define RESIPROCATE_SUBSYSTEM resip::Subsystem::REPRO

namespace repro
{

OutboundTargetHandler::OutboundTargetHandler(resip::RegistrationPersistenceManager& store) : 
   Processor("OutboundTargetHandler"),
   mRegStore(store)
{
}

OutboundTargetHandler::~OutboundTargetHandler()
{
}

Processor::processor_action_t 
OutboundTargetHandler::process(RequestContext & rc)
{
   resip::Message* msg = rc.getCurrentEvent();
   ResponseContext& rsp = rc.getResponseContext();
   if(!msg)
   {
      return Processor::Continue;
   }

   // !bwc! Check to see whether we need to move on to another reg-id
   resip::SipMessage* sip = dynamic_cast<resip::SipMessage*>(msg);
   if(sip && sip->isResponse() && sip->header(resip::h_StatusLine).responseCode() > 299)
   {
      const resip::Data& tid=sip->getTransactionId();
      DebugLog(<<"Looking for tid " << tid);
      Target* target = rsp.getTarget(tid);
      resip_assert(target);
      const int flowDeadCode = resip::InteropHelper::getOutboundVersion() >= 5 ? 430 : 410;
      const int responseCode = sip->header(resip::h_StatusLine).responseCode();
      OutboundTarget* ot = dynamic_cast<OutboundTarget*>(target);
      if(ot)
      {
         // Note: Locally generated 408 timeouts are ignored here to prevent premature registration teardown.
         // We only remove contacts on hard transport failures (503 or flowDeadCode), ensuring that 
         // transient network or app-layer lag doesn't wipe our registration database
         // while the RFC 5626 Flow is still physically established.
         if(responseCode == flowDeadCode ||  // Remote or locally(stack) generate 430
            (!sip->isFromWire() && responseCode == 503))  // Locally (stack) generated 503
         {
            // Flow is dead remove contact from Location Database
            resip::Uri inputUri(ot->getAor());

            //!RjS! This doesn't look exception safe - need guards
            mRegStore.lockRecord(inputUri);
            DebugLog(<< "Removing contact registration due to flow dead response code=" << responseCode <<", aor=" << inputUri << ", contact=" << ot->rec().mContact);
            mRegStore.removeContact(inputUri,ot->rec());
            mRegStore.unlockRecord(inputUri);

            std::unique_ptr<Target> newTarget(ot->nextInstance());
            // Try next reg-id.  Started here: this response is eaten (SkipAllChains), so the target
            // processors that would start a candidate do not run for it.
            if(newTarget && rsp.addTarget(std::move(newTarget), true /* beginImmediately */))
            {
               return Processor::SkipAllChains;
            }
         }
      }
      else if(responseCode == flowDeadCode &&
              !sip->isFromWire() &&  // our own flow failed, not one beyond the next hop
              rc.isTopRouteBindingSet() &&
              target->rec().mUseFlowRouting &&
              target->rec().mReceivedFrom.onlyUseExistingConnection)
      {
         // An in-dialog request routed by the binding token in our Record-Route, whose flow failed
         // before the Registrar removed it.  As RFC 5626 section 7 has a proxy replace a branch that
         // failed with 430 by another flow to the same instance, try the binding's other flows.
         std::unique_ptr<Target> newTarget(makeCurrentFlowTarget(rc, *target));
         // checkDuplicates: a second failure finds the same binding, so a request is re-routed once
         if(newTarget && rsp.addTarget(std::move(newTarget), true /* beginImmediately */, true /* checkDuplicates */))
         {
            return Processor::SkipAllChains;
         }
      }
   }

   return Processor::Continue;
}

Target*
OutboundTargetHandler::makeCurrentFlowTarget(RequestContext& rc, const Target& failed)
{
   // The flow has failed, so exclude it whether or not the Registrar has removed it from the table yet.
   const resip::SipMessage& request = rc.getOriginalRequest();
   const OutboundBinding& binding = rc.getTopRouteBinding();
   const resip::Tuple& failedFlow = failed.rec().mReceivedFrom;
   resip::Tuple flow;
   uint32_t flowRegId = 0;
   if(!rc.getProxy().getOutboundFlowTable().findFlow(binding, &failedFlow, flow, flowRegId))
   {
      InfoLog(<< "Flow " << failedFlow << " for in-dialog " << request.methodStr() << " to " << failed.uri()
              << " failed, and its binding (aor=" << binding.mAor << ") has no other flow");
      return 0;
   }
   InfoLog(<< "Flow " << failedFlow << " for in-dialog " << request.methodStr() << " to " << failed.uri()
           << " failed: re-routing it over " << flow << " (aor=" << binding.mAor << ", reg-id=" << flowRegId << ")");
   // Keep the Request-URI (the UA's Contact in this dialog); only the flow changes.  An instance
   // and reg-id make duplicate detection tell this target apart from the failed one, and stop a
   // second failure from re-trying a flow that was already tried.  The table has only the
   // instance's hash, which identifies it as well here: nothing else reads a plain Target's instance.
   Target* target = new Target(failed.uri());
   target->rec().mInstance = binding.mInstanceHash.hex();
   target->rec().mRegId = flowRegId;
   target->rec().mReceivedFrom = flow;
   target->rec().mReceivedFrom.onlyUseExistingConnection = true;
   target->rec().mUseFlowRouting = true;
   return target;
}

}

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2000 Vovida Networks, Inc.  All rights reserved.
 * 
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 * 
 * 3. The names "VOCAL", "Vovida Open Communication Application Library",
 *    and "Vovida Open Communication Application Library (VOCAL)" must
 *    not be used to endorse or promote products derived from this
 *    software without prior written permission. For written
 *    permission, please contact vocal@vovida.org.
 *
 * 4. Products derived from this software may not be called "VOCAL", nor
 *    may "VOCAL" appear in their name, without prior written
 *    permission of Vovida Networks, Inc.
 * 
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESSED OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, TITLE AND
 * NON-INFRINGEMENT ARE DISCLAIMED.  IN NO EVENT SHALL VOVIDA
 * NETWORKS, INC. OR ITS CONTRIBUTORS BE LIABLE FOR ANY DIRECT DAMAGES
 * IN EXCESS OF $1,000, NOR FOR ANY INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
 * USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
 * DAMAGE.
 * 
 * ====================================================================
 */
