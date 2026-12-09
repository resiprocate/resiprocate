// Unit tests for ServerAuthManager's third party challenge exemption:
//  - with challengeThirdParties on, a request is challenged whatever domain it claims to come from
//  - with challengeThirdParties off, a request from a domain this stack does not serve is not
//    challenged
//  - a REGISTER is challenged whenever the address of record in its To header is one of ours,
//    whatever the From header says (RFC 3261 section 10.2), otherwise a foreign From would be
//    enough to write another subscriber's bindings without authenticating
//  - a REGISTER whose To header does not parse is challenged too, since we cannot tell whose
//    bindings it would write
//
// requiresChallenge is called directly, as ServerAuthManager::handle does for a request that
// carries no credentials of ours.

#include "resip/stack/SipMessage.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/dum/DialogUsageManager.hxx"
#include "resip/dum/MasterProfile.hxx"
#include "resip/dum/ServerAuthManager.hxx"
#include "rutil/AsyncBool.hxx"
#include "rutil/Data.hxx"
#include "rutil/Log.hxx"
#include "rutil/Logger.hxx"

#include <iostream>
#include <memory>

#define RESIPROCATE_SUBSYSTEM Subsystem::TEST

using namespace resip;
using namespace std;

static int failures = 0;

#define CHECK(cond)                                                                    \
   do                                                                                  \
   {                                                                                   \
      if (!(cond))                                                                     \
      {                                                                                \
         cerr << "FAILED: " << #cond << " at " << __FILE__ << ":" << __LINE__ << endl; \
         ++failures;                                                                   \
      }                                                                                \
   } while (false)

static const Data myDomain("example.invalid");
static const Data otherDomain("elsewhere.invalid");

// Exposes requiresChallenge, which ServerAuthManager only calls on itself.
class TestServerAuthManager : public ServerAuthManager
{
   public:
      TestServerAuthManager(DialogUsageManager& dum, bool challengeThirdParties)
         : ServerAuthManager(dum, dum.dumIncomingTarget(), challengeThirdParties)
      {
      }

      AsyncBool challengeRequired(const SipMessage& msg) { return requiresChallenge(msg); }

   protected:
      void requestCredential(const Data& user,
                             const Data& realm,
                             const SipMessage& msg,
                             const Auth& auth,
                             const Data& transactionToken) override
      {
      }
};

// A DialogUsageManager serving myDomain only, which is all requiresChallenge looks at.
class Registrar
{
   public:
      Registrar() : mDum(mStack)
      {
         mDum.setMasterProfile(std::make_shared<MasterProfile>());
         mDum.addDomain(myDomain);
      }

      DialogUsageManager& dum() { return mDum; }

   private:
      SipStack mStack;
      DialogUsageManager mDum;
};

static unique_ptr<SipMessage>
makeRequest(const Data& method, const Data& fromAor, const Data& toAor)
{
   // A REGISTER is addressed to the registrar's domain, anything else to the party in the To header
   const Data requestUri(method == "REGISTER" ? "sip:" + myDomain : "sip:" + toAor);
   const Data text(method + " " + requestUri + " SIP/2.0\r\n"
                   "Via: SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK-serverauthtest\r\n"
                   "Max-Forwards: 70\r\n"
                   "To: <sip:" + toAor + ">\r\n"
                   "From: <sip:" + fromAor + ">;tag=serverauthtest\r\n"
                   "Call-ID: serverauthtest@127.0.0.1\r\n"
                   "CSeq: 1 " + method + "\r\n"
                   "Contact: <sip:127.0.0.1:5060>\r\n"
                   "Content-Length: 0\r\n"
                   "\r\n");
   unique_ptr<SipMessage> msg(SipMessage::make(text, true /* isExternal */));
   if (!msg)
   {
      cerr << "Could not parse:" << endl << text << endl;
      exit(1);
   }
   return msg;
}

// A REGISTER whose To header holds a URI with a non-numeric port, so the angle brackets stay
// balanced and MsgHeaderScanner frames the message, but Uri::parse fails at ParseBuffer::uInt32
// ("Expected a digit") and isWellFormed is false. Nothing here depends on USE_IPV6.
static unique_ptr<SipMessage>
makeRegisterWithMalformedTo(const Data& fromAor, const Data& toAor)
{
   const Data text("REGISTER sip:" + myDomain + " SIP/2.0\r\n"
                   "Via: SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK-serverauthtest\r\n"
                   "Max-Forwards: 70\r\n"
                   "To: <sip:" + toAor + ":notaport>\r\n"
                   "From: <sip:" + fromAor + ">;tag=serverauthtest\r\n"
                   "Call-ID: serverauthtest@127.0.0.1\r\n"
                   "CSeq: 1 REGISTER\r\n"
                   "Contact: <sip:127.0.0.1:5060>\r\n"
                   "Content-Length: 0\r\n"
                   "\r\n");
   unique_ptr<SipMessage> msg(SipMessage::make(text, true /* isExternal */));
   if (!msg)
   {
      cerr << "Could not frame:" << endl << text << endl;
      exit(1);
   }
   CHECK(!msg->header(h_To).isWellFormed());
   return msg;
}

static void
testEverythingChallengedByDefault(DialogUsageManager& dum)
{
   TestServerAuthManager manager(dum, true /* challengeThirdParties */);

   CHECK(manager.challengeRequired(*makeRequest("INVITE", "alice@" + otherDomain, "bob@" + myDomain)) == True);
   CHECK(manager.challengeRequired(*makeRequest("REGISTER", "alice@" + otherDomain, "bob@" + myDomain)) == True);
}

static void
testThirdPartyExemption(DialogUsageManager& dum)
{
   TestServerAuthManager manager(dum, false /* challengeThirdParties */);

   // We have no credentials for a user of a domain we do not serve, so there is nothing to
   // challenge an INVITE of theirs against.
   CHECK(manager.challengeRequired(*makeRequest("INVITE", "alice@" + otherDomain, "bob@" + myDomain)) == False);
   CHECK(manager.challengeRequired(*makeRequest("INVITE", "alice@" + myDomain, "bob@" + myDomain)) == True);
}

static void
testRegisterForLocalAorIsChallenged(DialogUsageManager& dum)
{
   TestServerAuthManager manager(dum, false /* challengeThirdParties */);

   // The bindings written are bob's, so a foreign From does not exempt the REGISTER.
   CHECK(manager.challengeRequired(*makeRequest("REGISTER", "alice@" + otherDomain, "bob@" + myDomain)) == True);
   CHECK(manager.challengeRequired(*makeRequest("REGISTER", "alice@" + myDomain, "bob@" + myDomain)) == True);

   // Neither header names a domain we serve, so there are no credentials to challenge against.
   CHECK(manager.challengeRequired(*makeRequest("REGISTER", "alice@" + otherDomain, "bob@" + otherDomain)) == False);

   // The From header is still enough on its own.
   CHECK(manager.challengeRequired(*makeRequest("REGISTER", "alice@" + myDomain, "bob@" + otherDomain)) == True);

   // A To header we cannot read is no basis for an exemption, so fail closed rather than fall
   // back to the From header.
   CHECK(manager.challengeRequired(*makeRegisterWithMalformedTo("alice@" + otherDomain, "bob@" + otherDomain)) == True);
}

int
main(int argc, char* argv[])
{
   Log::initialize(Log::Cout, argc > 1 ? Log::toLevel(argv[1]) : Log::Warning, argv[0]);

   Registrar registrar;
   testEverythingChallengedByDefault(registrar.dum());
   testThirdPartyExemption(registrar.dum());
   testRegisterForLocalAorIsChallenged(registrar.dum());

   if (failures)
   {
      cerr << failures << " check(s) FAILED" << endl;
      return 1;
   }
   cerr << "All OK" << endl;
   return 0;
}

/* ====================================================================
 * The Vovida Software License, Version 1.0
 *
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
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
 * IN EXCESS OF $1,000 NOR FOR ANY INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
 * DAMAGE.
 *
 * ====================================================================
 */
