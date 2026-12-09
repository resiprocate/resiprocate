#ifndef RRDecorator_Include_Guard
#define RRDecorator_Include_Guard

#include "resip/stack/MessageDecorator.hxx"
#include "resip/stack/Tuple.hxx"
#include "resip/stack/NameAddr.hxx"

namespace repro
{
class Proxy;

class RRDecorator : public resip::MessageDecorator
{
   public:
      RRDecorator(const Proxy& proxy,
                  const resip::Tuple& receivedTransportTuple,
                  const resip::NameAddr &receivedTransportRecordRoute,
                  bool alreadySingleRecordRouted,
                  bool hasInboundFlowToken,
                  bool forceRecordRouteEnabled,
                  bool doPath=false,
                  bool isOriginalSenderBehindNAT=false,
                  const resip::Data& outboundBindingToken=resip::Data::Empty);
      virtual ~RRDecorator();

/////////////////// Must implement unless abstract ///

      virtual void decorateMessage(resip::SipMessage &msg, 
                                    const resip::Tuple &source,
                                    const resip::Tuple &destination,
                                    const resip::Data& sigcompId) ;
      virtual void rollbackMessage(resip::SipMessage& msg) ;
      virtual MessageDecorator* clone() const ;

   private:
      void singleRecordRoute(resip::SipMessage &msg, 
                                    const resip::Tuple &source,
                                    const resip::Tuple &destination,
                                    const resip::Data& sigcompId);
      void doubleRecordRoute(resip::SipMessage &msg, 
                                    const resip::Tuple &source,
                                    const resip::Tuple &destination,
                                    const resip::Data& sigcompId);
      bool isTransportSwitch(const resip::Tuple& sendingFrom);
      bool outboundFlowTokenNeeded(resip::SipMessage &msg, 
                                    const resip::Tuple &source,
                                    const resip::Tuple &destination,
                                    const resip::Data& sigcompId);
      const Proxy& mProxy;
      int mAddedRecordRoute;
      bool mAlreadySingleRecordRouted;
      bool mHasInboundFlowToken;
      bool mForceRecordRouteEnabled;
      bool mDoPath;
      const bool mIsOriginalSenderBehindNAT;
      resip::Tuple mReceivedTransportTuple;
      resip::NameAddr mReceivedTransportRecordRoute;
      // Record-Route user part naming the target's RFC 5626 binding (see
      // OutboundFlowTable::makeBindingToken); used instead of a flow token when sending to the target
      // over its outbound flow
      resip::Data mOutboundBindingToken;

      //disabled
      RRDecorator();
}; // class RRDecorator

} // namespace resip

#endif // include guard


/* ====================================================================

 Copyright (c) 2026, SIP Spectrum, Inc. http://www.sipspectrum.com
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
