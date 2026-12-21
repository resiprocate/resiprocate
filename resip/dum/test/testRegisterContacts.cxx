// Regression test for the Contacts of a REGISTER that carries several bindings,
// and for applying the UserProfile's Service-Route when a GRUU is in use.
//
// The registrar is a bare SipStack, so every REGISTER can be checked as it
// arrives on the wire. Contacts with no host must be filled in by the stack
// however many of them there are.

#include "resip/stack/Helper.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/dum/ClientRegistration.hxx"
#include "resip/dum/DialogUsageManager.hxx"
#include "resip/dum/MasterProfile.hxx"
#include "resip/dum/RegistrationHandler.hxx"
#include "resip/dum/UserProfile.hxx"
#include "rutil/Inserter.hxx"
#include "rutil/Log.hxx"
#include "rutil/Logger.hxx"

#include <memory>

#define RESIPROCATE_SUBSYSTEM Subsystem::TEST

using namespace resip;
using namespace std;

class TestRegistrationHandler : public ClientRegistrationHandler
{
   public:
      ClientRegistrationHandle handle;
      int successes = 0;
      bool removed = false;

      virtual void onSuccess(ClientRegistrationHandle h, const SipMessage&)
      {
         handle = h;
         ++successes;
      }

      virtual void onRemoved(ClientRegistrationHandle, const SipMessage&)
      {
         removed = true;
      }

      virtual int onRequestRetry(ClientRegistrationHandle, int, const SipMessage&)
      {
         assert(false);
         return -1;
      }

      virtual void onFailure(ClientRegistrationHandle, const SipMessage&)
      {
         assert(false);
      }
};

static const int ClientPort = 27310;
static const int RegistrarPort = 27311;

// Returns the next REGISTER to reach the registrar.
static std::unique_ptr<SipMessage>
receiveRegister(SipStack& client, DialogUsageManager& dum, SipStack& registrar)
{
   for (int i = 0; i < 100; i++)
   {
      client.process(20);
      while (dum.process());
      registrar.process(20);
      std::unique_ptr<SipMessage> msg(registrar.receive());
      if (msg)
      {
         assert(msg->isRequest() && msg->method() == REGISTER);
         return msg;
      }
   }
   assert(false);
   return nullptr;
}

static void
answer(SipStack& client, DialogUsageManager& dum, SipStack& registrar, const SipMessage& request)
{
   SipMessage response;
   Helper::makeResponse(response, request, 200);
   response.remove(h_Contacts);
   const NameAddr& first = request.header(h_Contacts).front();
   if (!first.exists(p_expires) || first.param(p_expires) != 0)
   {
      response.header(h_Contacts) = request.header(h_Contacts);
   }
   response.header(h_Expires).value() = 3600;
   registrar.send(response);
   for (int i = 0; i < 10; i++)
   {
      registrar.process(20);
      client.process(20);
      while (dum.process());
   }
}

static void
checkContacts(const SipMessage& msg, size_t expected)
{
   cout << "Contacts: " << Inserter(msg.header(h_Contacts)) << endl;
   assert(msg.header(h_Contacts).size() == expected);
   for (const auto& contact : msg.header(h_Contacts))
   {
      assert(!contact.uri().host().empty());
      assert(contact.uri().port() == ClientPort);
   }
}

static void
testRegistrationContacts()
{
   SipStack registrar;
   registrar.addTransport(UDP, RegistrarPort);

   SipStack client;
   DialogUsageManager dum(client);
   client.addTransport(UDP, ClientPort);

   auto profile = std::make_shared<MasterProfile>();
   profile->setDefaultFrom(NameAddr("sip:alice@127.0.0.1:27311"));
   dum.setMasterProfile(profile);

   TestRegistrationHandler handler;
   dum.setClientRegistrationHandler(&handler);

   dum.send(dum.makeRegistration(NameAddr("sip:alice@127.0.0.1:27311")));
   auto request = receiveRegister(client, dum, registrar);
   checkContacts(*request, 1);
   answer(client, dum, registrar, *request);
   assert(handler.successes == 1);

   NameAddr second("<sip:bob@0.0.0.0>");
   second.uri().host() = Data::Empty;
   handler.handle->addBinding(second);
   request = receiveRegister(client, dum, registrar);
   checkContacts(*request, 2);
   answer(client, dum, registrar, *request);

   handler.handle->requestRefresh();
   request = receiveRegister(client, dum, registrar);
   checkContacts(*request, 2);
   answer(client, dum, registrar, *request);

   handler.handle->removeMyBindings();
   request = receiveRegister(client, dum, registrar);
   checkContacts(*request, 2);
   answer(client, dum, registrar, *request);
   assert(handler.removed);
}

static void
testServiceRouteWithGruu()
{
   SipStack stack;
   DialogUsageManager dum(stack);

   auto master = std::make_shared<MasterProfile>();
   master->setDefaultFrom(NameAddr("sip:alice@example.com"));
   dum.setMasterProfile(master);

   const NameAddr target("sip:bob@example.com");
   NameAddrs serviceRoute;
   serviceRoute.push_back(NameAddr("<sip:proxy.example.com;lr>"));

   auto check = [&](const std::shared_ptr<UserProfile>& profile, const Data& contactHost)
   {
      profile->setServiceRoute(serviceRoute);
      auto msg = dum.makeOutOfDialogRequest(target, profile, OPTIONS);
      assert(msg->header(h_Contacts).front().uri().host() == contactHost);
      assert(msg->exists(h_Routes) && msg->header(h_Routes).size() == 1);
      assert(msg->header(h_Routes).front().uri().host() == "proxy.example.com");
   };

   auto plain = std::make_shared<UserProfile>(master);
   check(plain, Data::Empty);

   auto publicGruu = std::make_shared<UserProfile>(master);
   publicGruu->setPublicGruu(Uri("sip:alice@pub.example.com;gr=abc"));
   check(publicGruu, "pub.example.com");

   auto tempGruu = plain->getAnonymousUserProfile();
   tempGruu->setTempGruu(Uri("sip:x1@temp.example.com;gr"));
   check(tempGruu, "temp.example.com");
}

int
main(int argc, char* argv[])
{
   Log::initialize(Log::Cout, resip::Log::Info, argv[0]);

   testRegistrationContacts();
   testServiceRouteWithGruu();

   cout << "!!!!!!!!!!!!!!!!!! Successful !!!!!!!!!! " << endl;
   return 0;
}


/* ====================================================================
 *
 * Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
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
 */
