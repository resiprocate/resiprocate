// Tests for repro::OutboundFlowTable: which REGISTER contacts it records, which flow findFlow picks
// (same reg-id first, then the most recently registered over), excluding a failed flow, forgetting
// flows whose connection closed (and not adding them back), removing the contacts registered over a
// closed flow from the registration database, and how AORs and instances are matched.

#include "repro/OutboundFlowTable.hxx"
#include "resip/dum/ContactInstanceRecord.hxx"
#include "resip/dum/InMemoryRegistrationDatabase.hxx"
#include "resip/stack/NameAddr.hxx"
#include "resip/stack/Tuple.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/Data.hxx"
#include "rutil/Timer.hxx"

#include <chrono>
#include <iostream>
#include <thread>

using namespace resip;
using namespace repro;

namespace
{

int gFailures = 0;

#define CHECK(cond) \
   do { \
      if(!(cond)) \
      { \
         gFailures++; \
         std::cerr << __FILE__ << ":" << __LINE__ << ": check failed: " #cond << std::endl; \
      } \
   } while(0)

const Uri kAor("sip:srs@example.com");
const Data kInstance("<urn:uuid:00000000-0000-1000-8000-AABBCCDDEEFF>");
const Data kOtherInstance("<urn:uuid:00000000-0000-1000-8000-112233445566>");

Tuple
flowOf(int port, FlowKey flowKey)
{
   Tuple flow("127.0.0.1", port, TCP);
   flow.mFlowKey = flowKey;
   flow.onlyUseExistingConnection = true;
   return flow;
}

// A contact as ServerRegistration builds it for an RFC 5626 outbound REGISTER from a directly
// connected UA, received over flowOf(port, flowKey)
ContactInstanceRecord
makeRecord(const Data& instance, uint32_t regId, int port, FlowKey flowKey)
{
   ContactInstanceRecord rec;
   rec.mContact = NameAddr(Uri(Data("sip:srs@10.0.0.1:5071;transport=tcp;ob")));
   rec.mRegExpires = Timer::getTimeSecs() + 3600;
   rec.mLastUpdated = Timer::getTimeSecs();
   rec.mReceivedFrom = flowOf(port, flowKey);
   rec.mUseFlowRouting = true;
   rec.mInstance = instance;
   rec.mRegId = regId;
   return rec;
}

// The port of the flow findFlow picks for kAor's instance (0 if none), and the reg-id it was found with
int
findPort(const OutboundFlowTable& table, const Data& instance, uint32_t regId,
         const Tuple* exclude = 0, uint32_t* foundRegId = 0, const Uri& aor = kAor)
{
   Tuple flow;
   uint32_t flowRegId = 0;
   if(!table.findFlow(OutboundFlowTable::makeBinding(aor, instance, regId), exclude, flow, flowRegId))
   {
      return 0;
   }
   CHECK(flow.onlyUseExistingConnection);
   if(foundRegId)
   {
      *foundRegId = flowRegId;
   }
   return flow.getPort();
}

void
testInstanceHash()
{
   const Data hash = OutboundFlowTable::instanceHash(kInstance);
   CHECK(hash.size() == 8);
   CHECK(hash == kInstance.md5(Data::BINARY).substr(0, 8));
   CHECK(hash != OutboundFlowTable::instanceHash(kOtherInstance));
}

void
testOnlyOutboundFlowsAreRecorded()
{
   OutboundFlowTable table(nullptr);

   ContactInstanceRecord rec = makeRecord(kInstance, 1, 6001, 11);
   rec.mUseFlowRouting = false;  // not routed by flow at all
   CHECK(!table.addRegistration(kAor, rec));

   rec = makeRecord(kInstance, 1, 6001, 11);
   rec.mReceivedFrom.onlyUseExistingConnection = false;  // flow token hack, not RFC 5626 outbound
   CHECK(!table.addRegistration(kAor, rec));

   rec = makeRecord(kInstance, 1, 6001, 0);  // no connection (eg: UDP)
   CHECK(!table.addRegistration(kAor, rec));

   rec = makeRecord(Data::Empty, 1, 6001, 11);  // no +sip.instance
   CHECK(!table.addRegistration(kAor, rec));

   rec = makeRecord(kInstance, 0, 6001, 11);  // no reg-id
   CHECK(!table.addRegistration(kAor, rec));

   rec = makeRecord(kInstance, 1, 6001, 11);
   rec.mSyncContact = true;  // from another proxy: its flow is not to us
   CHECK(!table.addRegistration(kAor, rec));

   CHECK(table.size() == 0);
   CHECK(findPort(table, kInstance, 1) == 0);

   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.size() == 1);
   CHECK(findPort(table, kInstance, 1) == 6001);
}

void
testUnregistrationIsRecorded()
{
   // A contact being removed (expires=0) still names the flow the un-registration arrived over
   OutboundFlowTable table(nullptr);
   ContactInstanceRecord rec = makeRecord(kInstance, 1, 6001, 11);
   rec.mRegExpires = Timer::getTimeSecs();
   CHECK(table.addRegistration(kAor, rec));
   CHECK(findPort(table, kInstance, 1) == 6001);
}

void
testChoiceOfFlow()
{
   OutboundFlowTable table(nullptr);
   uint32_t regId = 0;

   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 2, 6002, 12)));
   CHECK(table.size() == 2);

   // The binding's own reg-id first, even if another reg-id registered more recently
   CHECK(findPort(table, kInstance, 1, 0, &regId) == 6001);
   CHECK(regId == 1);
   CHECK(findPort(table, kInstance, 2, 0, &regId) == 6002);
   CHECK(regId == 2);
   // No flow with the binding's reg-id: the most recently registered over
   CHECK(findPort(table, kInstance, 3, 0, &regId) == 6002);
   CHECK(regId == 2);

   // A refresh over a flow already known does not add an entry, but makes it the most recent
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.size() == 2);
   CHECK(findPort(table, kInstance, 3, 0, &regId) == 6001);
   CHECK(regId == 1);

   // The same reg-id registered again over a new connection: the new flow is used, and the old one is
   // kept until its connection closes
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6003, 13)));
   CHECK(table.size() == 3);
   CHECK(findPort(table, kInstance, 1) == 6003);
   CHECK(findPort(table, kInstance, 2) == 6002);

   // ... and registering over the old flow again makes it the newest again
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.size() == 3);
   CHECK(findPort(table, kInstance, 1) == 6001);
}

void
testExclude()
{
   OutboundFlowTable table(nullptr);
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6002, 12)));

   const Tuple newest = flowOf(6002, 12);
   CHECK(findPort(table, kInstance, 1) == 6002);
   CHECK(findPort(table, kInstance, 1, &newest) == 6001);

   // Only the excluded flow: none
   OutboundFlowTable single(nullptr);
   CHECK(single.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   const Tuple only = flowOf(6001, 11);
   CHECK(findPort(single, kInstance, 1, &only) == 0);

   // The same address over another connection (another flow key) is a different flow
   const Tuple sameAddressOtherConnection = flowOf(6001, 99);
   CHECK(findPort(single, kInstance, 1, &sameAddressOtherConnection) == 6001);
}

void
testRemoveFlow()
{
   OutboundFlowTable table(nullptr);
   const Uri otherAor("sip:derek@example.com");
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 2, 6001, 11)));       // two reg-ids, one flow
   CHECK(table.addRegistration(otherAor, makeRecord(kInstance, 1, 6001, 11)));  // another AOR, same flow
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6002, 12)));
   CHECK(table.addRegistration(kAor, makeRecord(kOtherInstance, 1, 6003, 13)));
   CHECK(table.size() == 5);

   // Same address, but another connection: nothing to remove
   CHECK(table.removeFlow(flowOf(6001, 99)) == 0);
   CHECK(table.size() == 5);

   // Every entry on the closed flow goes, whatever its AOR, instance or reg-id
   CHECK(table.removeFlow(flowOf(6001, 11)) == 3);
   CHECK(table.size() == 2);
   CHECK(findPort(table, kInstance, 1) == 6002);
   CHECK(findPort(table, kInstance, 2) == 6002);
   CHECK(findPort(table, kInstance, 1, 0, 0, otherAor) == 0);
   CHECK(findPort(table, kOtherInstance, 1) == 6003);

   CHECK(table.removeFlow(flowOf(6002, 12)) == 1);
   CHECK(findPort(table, kInstance, 1) == 0);
   CHECK(table.removeFlow(flowOf(6003, 13)) == 1);
   CHECK(table.size() == 0);
   CHECK(table.removeFlow(flowOf(6003, 13)) == 0);
}

void
testDrainAfterReRegister()
{
   // The case the table exists for: a UA's dialog was set up over one flow, the flow failed and the UA
   // registered again over a new one, then the UA un-registered (it is draining) and keeps its dialogs.
   // An in-dialog request must still reach it, over the flow it un-registered over.
   OutboundFlowTable table(nullptr);
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));  // the dialog's flow
   CHECK(table.removeFlow(flowOf(6001, 11)) == 1);                          // ... fails
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6002, 12)));  // registers again
   ContactInstanceRecord unregister = makeRecord(kInstance, 1, 6002, 12);
   unregister.mRegExpires = Timer::getTimeSecs();
   CHECK(table.addRegistration(kAor, unregister));                         // un-registers
   CHECK(findPort(table, kInstance, 1) == 6002);
}

void
testClosedFlowIsNotAddedBack()
{
   // The Registrar can accept a REGISTER after its connection has closed (authentication is
   // asynchronous), so the Proxy's removeFlow can come first.  The flow must not be added back.
   OutboundFlowTable table(nullptr, 200 /* ms */);
   CHECK(table.removeFlow(flowOf(6001, 11)) == 0);  // closed before the REGISTER was accepted
   CHECK(!table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.size() == 0);
   CHECK(findPort(table, kInstance, 1) == 0);

   // Another connection that happens to get the same socket (flow key), or the same address over
   // another socket, is a different flow
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6002, 11)));
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 12)));
   CHECK(table.size() == 2);

   // Once the closed flow is forgotten, a new connection with the same flow key and address is added
   std::this_thread::sleep_for(std::chrono::milliseconds(400));
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
   CHECK(table.size() == 3);

   // With no memory of closed flows, a flow can be added straight after its connection closed
   OutboundFlowTable noMemory(nullptr, 0);
   CHECK(noMemory.removeFlow(flowOf(6001, 11)) == 0);
   CHECK(noMemory.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));
}

bool
hasContact(const ContactList& contacts, const NameAddr& contact, uint32_t regId)
{
   for(ContactList::const_iterator c = contacts.begin(); c != contacts.end(); ++c)
   {
      if(c->mContact.uri() == contact.uri() && c->mRegId == regId)
      {
         return true;
      }
   }
   return false;
}

void
testRemoveFlowRemovesDeadContacts()
{
   // RFC 5626 section 7: when a flow's connection closes, the registrar invalidates the bindings that use it
   InMemoryRegistrationDatabase db;
   OutboundFlowTable table(&db);
   const Uri otherAor("sip:derek@example.com");
   const Uri dbOnlyAor("sip:alice@example.com");

   const ContactInstanceRecord overClosed = makeRecord(kInstance, 1, 6001, 11);
   const ContactInstanceRecord overOther = makeRecord(kInstance, 2, 6002, 12);  // same UA, another flow
   ContactInstanceRecord notOutbound = makeRecord(Data::Empty, 0, 6001, 11);   // same connection, no outbound
   notOutbound.mContact = NameAddr(Uri(Data("sip:srs@10.0.0.2:5060;transport=tcp")));
   notOutbound.mReceivedFrom.onlyUseExistingConnection = false;
   notOutbound.mUseFlowRouting = false;
   const ContactInstanceRecord otherAorOverClosed = makeRecord(kOtherInstance, 1, 6001, 11);
   const ContactInstanceRecord dbOnly = makeRecord(kInstance, 1, 6001, 11);

   ContactList contacts;
   contacts.push_back(overClosed);
   contacts.push_back(overOther);
   contacts.push_back(notOutbound);
   db.addAor(kAor, contacts);
   db.addAor(otherAor, ContactList(1, otherAorOverClosed));
   db.addAor(dbOnlyAor, ContactList(1, dbOnly));  // not registered through the table

   CHECK(table.addRegistration(kAor, overClosed));
   CHECK(table.addRegistration(kAor, overOther));
   CHECK(!table.addRegistration(kAor, notOutbound));
   CHECK(table.addRegistration(otherAor, otherAorOverClosed));

   CHECK(table.removeFlow(flowOf(6001, 11)) == 2);

   // The outbound contact over the closed flow is gone, from every AOR the table had it under
   db.getContacts(kAor, contacts);
   CHECK(contacts.size() == 2);
   CHECK(!hasContact(contacts, overClosed.mContact, 1));
   CHECK(hasContact(contacts, overOther.mContact, 2));       // its other flow is still up
   CHECK(hasContact(contacts, notOutbound.mContact, 0));     // reachable by a new connection: left to expire
   db.getContacts(otherAor, contacts);
   CHECK(contacts.empty());
   // The table only looks at the AORs it has entries for
   db.getContacts(dbOnlyAor, contacts);
   CHECK(contacts.size() == 1);

   // A flow the table has no entries on leaves the database alone
   CHECK(table.removeFlow(flowOf(6003, 13)) == 0);
   db.getContacts(kAor, contacts);
   CHECK(contacts.size() == 2);
}

void
testKeys()
{
   OutboundFlowTable table(nullptr);
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 6001, 11)));

   // Another instance, or another AOR: not found
   CHECK(findPort(table, kOtherInstance, 1) == 0);
   CHECK(findPort(table, kInstance, 1, 0, 0, Uri("sip:derek@example.com")) == 0);
   CHECK(findPort(table, kInstance, 1, 0, 0, Uri("sip:srs@example.org")) == 0);

   // The registrar and location server drop a default port depending on the transport, so the AOR is
   // matched without scheme or port
   CHECK(findPort(table, kInstance, 1, 0, 0, Uri("sip:srs@example.com:5060")) == 6001);
   CHECK(findPort(table, kInstance, 1, 0, 0, Uri("sips:srs@example.com")) == 6001);
   CHECK(findPort(table, kInstance, 1, 0, 0, Uri("sip:srs@example.com;transport=tcp")) == 6001);
}

}

int main()
{
   testInstanceHash();
   testOnlyOutboundFlowsAreRecorded();
   testUnregistrationIsRecorded();
   testChoiceOfFlow();
   testExclude();
   testRemoveFlow();
   testDrainAfterReRegister();
   testClosedFlowIsNotAddedBack();
   testRemoveFlowRemovesDeadContacts();
   testKeys();

   if(gFailures)
   {
      std::cerr << gFailures << " check(s) failed" << std::endl;
      return 1;
   }
   std::cerr << "All OK" << std::endl;
   return 0;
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
