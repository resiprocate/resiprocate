#if !defined(REPRO_RADIUSSERVERAUTHMANAGER_HXX)
#define REPRO_RADIUSSERVERAUTHMANAGER_HXX

#include <map>
#include <vector>

#if defined(__has_include)
#  if __has_include("rutil/ResipBuildConfig.h")
#    include "rutil/ResipBuildConfig.h"
#  endif
#endif

#include "rutil/AsyncBool.hxx"
#include "resip/stack/Auth.hxx"
#include "resip/stack/Message.hxx"
#include "resip/stack/Helper.hxx"
#include "resip/dum/UserProfile.hxx"
#include "resip/dum/RADIUSServerAuthManager.hxx"
#include "resip/stack/Dispatcher.hxx"

#ifdef USE_RADIUS_CLIENT

namespace resip
{
class Profile;
class DialogUsageManager;
}

namespace repro
{
class AclStore;

class ReproRADIUSServerAuthManager: public resip::RADIUSServerAuthManager
{
   public:
      ReproRADIUSServerAuthManager(resip::DialogUsageManager& dum,
                             AclStore& aclDb,
                             resip::Helper::ChallengeQop challengeQop,
                             bool rejectBadNonces,
                             const resip::Data& configurationFile,
                             bool challengeThirdParties,
                             const resip::Data& staticRealm,
                             const std::vector<resip::DigestType>& challengeDigestTypes = std::vector<resip::DigestType>());

      // useAuthInt true offers qop="auth,auth-int", false offers no qop
      ReproRADIUSServerAuthManager(resip::DialogUsageManager& dum,
                             AclStore& aclDb,
                             bool useAuthInt,
                             bool rejectBadNonces,
                             const resip::Data& configurationFile,
                             bool challengeThirdParties,
                             const resip::Data& staticRealm,
                             const std::vector<resip::DigestType>& challengeDigestTypes = std::vector<resip::DigestType>());

      ~ReproRADIUSServerAuthManager();

   protected:
      virtual bool useAuthInt() const;
      virtual resip::Helper::ChallengeQop challengeQop() const;
      virtual bool rejectBadNonces() const;
      virtual resip::AsyncBool requiresChallenge(const resip::SipMessage& msg);

   private:
      AclStore&  mAclDb;
      resip::Helper::ChallengeQop mChallengeQop;
      bool mRejectBadNonces;
};

 
}

#endif

#endif

/* ====================================================================
 *
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright 2013 Daniel Pocock http://danielpocock.com
 * All rights reserved.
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
 * 3. Neither the name of the author(s) nor the names of any contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR(S) AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR(S) OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 * ====================================================================
 *
 *
 */

