#ifndef TURNALLOCATIONMANAGER_HXX
#define TURNALLOCATIONMANAGER_HXX

#if defined(__has_include)
#  if __has_include("rutil/ResipBuildConfig.h")
#    include "rutil/ResipBuildConfig.h"
#  endif
#endif

#include <map>
#include <asio.hpp>
#ifdef USE_SSL
#include <asio/ssl.hpp>
#endif
#include "TurnAllocationKey.hxx"
#include "ReTurnConfig.hxx"
#include "StunTuple.hxx"

namespace reTurn {

class TurnAllocation;

class TurnAllocationManager
{
public:
   explicit TurnAllocationManager();
   ~TurnAllocationManager();

   void addTurnAllocation(TurnAllocation* turnAllocation);
   void removeTurnAllocation(const TurnAllocationKey& turnAllocationKey);

   TurnAllocation* findTurnAllocation(const TurnAllocationKey& turnAllocationKey);
   TurnAllocation* findTurnAllocation(const StunTuple& requestedTuple);

   void allocationExpired(const asio::error_code& e, const TurnAllocationKey& turnAllocationKey);

   bool empty() const { return mTurnAllocationMap.empty(); }

private:
   typedef std::map<TurnAllocationKey, TurnAllocation*> TurnAllocationMap;  // .slg. consider using hash table
   TurnAllocationMap mTurnAllocationMap;
};

} 

#endif


/* ====================================================================

 Copyright (c) 2008-2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 Copyright (c) 2007-2008, Plantronics, Inc.
 All rights reserved.

 Redistribution and use in source and binary forms, with or without
 modification, are permitted provided that the following conditions are 
 met:

 1. Redistributions of source code must retain the above copyright 
    notice, this list of conditions and the following disclaimer. 

 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution. 

 3. Neither the name of Plantronics nor the names of its contributors 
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

