// Unit tests for who may register an address of record:
//  - a REGISTER writes the bindings of the address of record in its To header, so
//    ServerAuthManager, TlsPeerAuthManager and WsCookieAuthManager must all refuse one whose
//    To header names another user, even if the From header is the authenticated user
//    (RFC 3261 section 10.3 step 4)
//  - users can still register themselves, and other requests may be sent to anyone

#include "resip/stack/Cookie.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/stack/WsCookieContext.hxx"
#include "resip/dum/DialogUsageManager.hxx"
#include "resip/dum/MasterProfile.hxx"
#include "resip/dum/ServerAuthManager.hxx"
#include "resip/dum/TlsPeerAuthManager.hxx"
#include "resip/dum/TlsPeerIdentityInfoMessage.hxx"
#include "resip/dum/UserAuthInfo.hxx"
#include "resip/dum/WsCookieAuthManager.hxx"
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
static const Data alice("alice@example.invalid");
static const Data bob("bob@example.invalid");

static unique_ptr<SipMessage>
makeRequest(const Data& method, const Data& from, const Data& to)
{
   static int count = 0;
   const Data id(++count);
   const Data text(method + " sip:" + myDomain + " SIP/2.0\r\n"
                   "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=z9hG4bK-registerauth" + id + "\r\n"
                   "Max-Forwards: 70\r\n"
                   "To: <sip:" + to + ">\r\n"
                   "From: <sip:" + from + ">;tag=registerauth\r\n"
                   "Call-ID: registerauth" + id + "@127.0.0.1\r\n"
                   "CSeq: 1 " + method + "\r\n"
                   "Contact: <sip:127.0.0.1:5060>\r\n"
                   "Proxy-Authorization: Digest username=\"alice\",realm=\"" + myDomain + "\","
                   "nonce=\"1\",uri=\"sip:" + myDomain + "\",response=\"1\"\r\n"
                   "Content-Length: 0\r\n"
                   "\r\n");
   unique_ptr<SipMessage> msg(SipMessage::make(text, true /* isExternal */));
   if (!msg)
   {
      cerr << "Could not frame:" << endl << text << endl;
      exit(1);
   }
   return msg;
}

class DigestManager : public ServerAuthManager
{
   public:
      DigestManager(DialogUsageManager& dum) : ServerAuthManager(dum, dum.dumIncomingTarget()) {}

      // The outcome once the password of the given user has been verified
      bool accepts(unique_ptr<SipMessage> msg, const Data& user)
      {
         const Data tid(msg->getTransactionId());
         CHECK(handle(msg.release()) == RequestedCredentials);
         UserAuthInfo info(user, myDomain, UserAuthInfo::DigestAccepted, tid);
         return unique_ptr<SipMessage>(handleUserAuthInfo(&info)) != nullptr;
      }

   protected:
      void requestCredential(const Data&, const Data&, const SipMessage&, const Auth&, const Data&) override {}
};

// An application can still let its users register each other
class PermissiveDigestManager : public DigestManager
{
   public:
      using DigestManager::DigestManager;

   protected:
      bool authorizedForThisIdentity(const Data&, const Data&, Uri&) override { return true; }
};

class CertificateManager : public TlsPeerAuthManager
{
   public:
      CertificateManager(DialogUsageManager& dum) : TlsPeerAuthManager(dum, dum.dumIncomingTarget(), set<Data>()) {}

      Result check(unique_ptr<SipMessage> msg, const Data& peerName)
      {
         msg->setSource(Tuple("127.0.0.1", 5061, V4, TLS));
         msg->setTlsPeerNames(list<Data>(1, peerName));
         return handle(msg.get());
      }
};

// Looks identities up asynchronously, as repro does in its database
class LookupManager : public TlsPeerAuthManager
{
   public:
      LookupManager(DialogUsageManager& dum) : TlsPeerAuthManager(dum, dum.dumIncomingTarget(), set<Data>()) {}

      // Returns how many lookups were made, and whether the request got through
      pair<int, bool> check(unique_ptr<SipMessage> msg, const set<Data>& permitted)
      {
         msg->setSource(Tuple("127.0.0.1", 5061, V4, TLS));
         msg->setTlsPeerNames(list<Data>(1, "device-1"));
         int lookups = 0;
         ProcessingResult result = process(msg.release());
         while (result == EventTaken)
         {
            ++lookups;
            CHECK(mLookup != nullptr);
            mLookup->authorized() = false;
            for (const Data& identity : mLookup->identities())
            {
               mLookup->authorized() |= permitted.count(identity) > 0;
            }
            unique_ptr<TlsPeerIdentityInfoMessage> answer(std::move(mLookup));
            result = process(answer.get());
            if (result == EventTaken)
            {
               answer.release();
            }
         }
         CHECK(mLookup == nullptr);
         return make_pair(lookups, result == FeatureDoneAndEventDone);
      }

   protected:
      AsyncBool asyncLookup(TlsPeerIdentityInfoMessage* info) override
      {
         mLookup.reset(info);
         return Async;
      }

   private:
      unique_ptr<TlsPeerIdentityInfoMessage> mLookup;
};

class CookieManager : public WsCookieAuthManager
{
   public:
      CookieManager(DialogUsageManager& dum) : WsCookieAuthManager(dum, dum.dumIncomingTarget()) {}

      Result check(unique_ptr<SipMessage> msg, const Data& from, const Data& dest)
      {
         msg->setReceivedTransportTuple(Tuple("127.0.0.1", 5062, V4, WS));
         const time_t now = time(nullptr);
         const Data info("1:" + Data((uint64_t)now) + ":" + Data((uint64_t)now + 3600) + ":" + from + ":" + dest);
         CookieList cookies;
         cookies.push_back(Cookie("WSSessionInfo", info.urlEncoded()));
         cookies.push_back(Cookie("WSSessionExtra", "unused"));
         cookies.push_back(Cookie("WSSessionMAC", "unused"));
         msg->setWsCookieContext(make_shared<WsCookieContext>(cookies, "WSSessionInfo", "WSSessionExtra",
                                                              "WSSessionMAC", Uri("/")));
         return handle(msg.get());
      }
};

static void
testDigest(DialogUsageManager& dum)
{
   DigestManager manager(dum);
   CHECK(manager.accepts(makeRequest("REGISTER", alice, alice), "alice"));
   CHECK(manager.accepts(makeRequest("REGISTER", alice, alice), alice));
   CHECK(!manager.accepts(makeRequest("REGISTER", alice, bob), "alice"));
   CHECK(!manager.accepts(makeRequest("REGISTER", alice, bob), alice));
   CHECK(!manager.accepts(makeRequest("REGISTER", bob, alice), "alice"));
   CHECK(manager.accepts(makeRequest("MESSAGE", alice, bob), "alice"));

   PermissiveDigestManager permissive(dum);
   CHECK(permissive.accepts(makeRequest("REGISTER", alice, bob), "alice"));
}

static void
testCertificate(DialogUsageManager& dum)
{
   CertificateManager manager(dum);
   CHECK(manager.check(makeRequest("REGISTER", alice, alice), alice) == TlsPeerAuthManager::Authorized);
   CHECK(manager.check(makeRequest("REGISTER", alice, bob), alice) == TlsPeerAuthManager::Rejected);
   CHECK(manager.check(makeRequest("REGISTER", "alice@elsewhere.invalid", bob), "elsewhere.invalid") ==
         TlsPeerAuthManager::Rejected);
   CHECK(manager.check(makeRequest("MESSAGE", alice, bob), alice) == TlsPeerAuthManager::Authorized);

   // The From header is still checked
   CHECK(manager.check(makeRequest("REGISTER", bob, alice), alice) == TlsPeerAuthManager::Rejected);

   // A certificate for the whole domain covers all of its users
   CHECK(manager.check(makeRequest("REGISTER", alice, bob), myDomain) == TlsPeerAuthManager::Authorized);
}

static void
testCertificateLookup(DialogUsageManager& dum)
{
   LookupManager manager(dum);
   const set<Data> justAlice{alice};
   const set<Data> both{alice, bob};
   CHECK(manager.check(makeRequest("REGISTER", alice, alice), justAlice) == make_pair(1, true));
   CHECK(manager.check(makeRequest("REGISTER", alice, bob), justAlice) == make_pair(2, false));
   CHECK(manager.check(makeRequest("REGISTER", bob, alice), justAlice) == make_pair(1, false));
   CHECK(manager.check(makeRequest("REGISTER", alice, bob), both) == make_pair(2, true));
   CHECK(manager.check(makeRequest("MESSAGE", alice, bob), justAlice) == make_pair(1, true));
}

static void
testCookie(DialogUsageManager& dum)
{
   CookieManager manager(dum);
   CHECK(manager.check(makeRequest("REGISTER", alice, alice), alice, "*@*") == WsCookieAuthManager::Authorized);
   CHECK(manager.check(makeRequest("REGISTER", alice, alice), alice, bob) == WsCookieAuthManager::Authorized);
   CHECK(manager.check(makeRequest("REGISTER", alice, bob), alice, "*@*") == WsCookieAuthManager::Rejected);
   CHECK(manager.check(makeRequest("REGISTER", alice, bob), alice, bob) == WsCookieAuthManager::Rejected);
   CHECK(manager.check(makeRequest("MESSAGE", alice, bob), alice, "*@*") == WsCookieAuthManager::Authorized);
}

int
main(int argc, char* argv[])
{
   Log::initialize(Log::Cout, argc > 1 ? Log::toLevel(argv[1]) : Log::Warning, argv[0]);

   SipStack stack;
   DialogUsageManager dum(stack);
   dum.setMasterProfile(make_shared<MasterProfile>());
   dum.addDomain(myDomain);

   testDigest(dum);
   testCertificate(dum);
   testCertificateLookup(dum);
   testCookie(dum);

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
