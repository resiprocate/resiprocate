// Tests for the RFC 5626 binding tokens in OutboundFlowTable: makeBindingToken / parseBindingToken
// round trip, rejection of tampered, foreign-key and malformed tokens, telling them apart from
// flow tokens, and finding a token's flow in a table filled in from registrations.

#include "repro/OutboundFlowTable.hxx"
#include "resip/dum/ContactInstanceRecord.hxx"
#include "resip/stack/NameAddr.hxx"
#include "resip/stack/Tuple.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/Data.hxx"
#include "rutil/stun/Stun.hxx"

#include <iostream>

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

const Uri kAor("sip:jason@example.com");
const Data kInstance("<urn:uuid:00000000-0000-1000-8000-AABBCCDDEEFF>");
const Data kOtherInstance("<urn:uuid:00000000-0000-1000-8000-112233445566>");
const Data kKey("test-flow-token-secret");
const Data::size_type kHeaderSize = 1 + 4 + 8;  // version, reg-id, instance hash
const Data::size_type kHmacSize = 20;

Data
tokenFor(const Uri& aor, const Data& instance, uint32_t regId)
{
   return OutboundFlowTable::makeBindingToken(OutboundFlowTable::makeBinding(aor, instance, regId), kKey);
}

// A registration over an outbound flow, as the Registrar sees it
ContactInstanceRecord
makeRecord(const Data& instance, uint32_t regId, int port, FlowKey flowKey)
{
   ContactInstanceRecord rec;
   rec.mContact = NameAddr(Uri(Data("sip:jason@127.0.0.1:") + Data(port) + ";transport=tcp;ob"));
   rec.mReceivedFrom = Tuple("127.0.0.1", port, TCP);
   rec.mReceivedFrom.mFlowKey = flowKey;
   rec.mReceivedFrom.onlyUseExistingConnection = true;
   rec.mUseFlowRouting = true;
   rec.mInstance = instance;
   rec.mRegId = regId;
   return rec;
}

// A token built by hand: lets the tests sign a token whose contents makeBindingToken would
// never produce
Data
signedToken(const Data& raw)
{
   char hmac[kHmacSize];
   computeHmac(hmac, raw.data(), (int)raw.size(), kKey.data(), (int)kKey.size());
   return Data("b~") + (raw + Data(hmac, (Data::size_type)sizeof(hmac))).base64encode(true);
}

Data
reEncode(const Data& raw)
{
   return Data("b~") + raw.base64encode(true);
}

void
testRoundTrip()
{
   const Data token = tokenFor(kAor, kInstance, 2);

   CHECK(token.prefix("b~"));
   CHECK(OutboundFlowTable::isBindingToken(token));
   // URL safe, so it needs no escaping in a Record-Route user part
   CHECK(token.find("+") == Data::npos);
   CHECK(token.find("/") == Data::npos);
   CHECK(token.find("=") == Data::npos);

   OutboundBinding binding;
   CHECK(OutboundFlowTable::parseBindingToken(token, kKey, binding));
   CHECK(binding.mRegId == 2);
   CHECK(binding.mInstanceHash == OutboundFlowTable::instanceHash(kInstance));
   CHECK(binding.mInstanceHash == kInstance.md5(Data::BINARY).substr(0, 8));
   // The AOR is carried as the table keys it: no scheme or port
   CHECK(binding.mAor == "jason@example.com");
   CHECK(token.substr(2).base64decode().size() == kHeaderSize + binding.mAor.size() + kHmacSize);
   CHECK(tokenFor(Uri("sip:jason@example.com:5060"), kInstance, 2) == token);

   // Every reg-id byte survives
   CHECK(OutboundFlowTable::parseBindingToken(tokenFor(kAor, kInstance, 0xFEDCBA98), kKey, binding));
   CHECK(binding.mRegId == 0xFEDCBA98);

   // A long AOR
   const Uri longAor(Data("sip:") + Data(std::string(300, 'a')) + "@example.com");
   CHECK(OutboundFlowTable::parseBindingToken(tokenFor(longAor, kInstance, 1), kKey, binding));
   CHECK(binding.mAor == Data(std::string(300, 'a')) + "@example.com");

   // The instance is hashed, not carried: the token doesn't reveal it
   CHECK(token.substr(2).base64decode().find(kInstance) == Data::npos);
}

void
testRejected()
{
   const Data token = tokenFor(kAor, kInstance, 1);
   const Data raw = token.substr(2).base64decode();
   OutboundBinding binding;

   // Tampering anywhere: the version, reg-id, instance hash, AOR or HMAC
   const Data::size_type positions[] = { 0, 1, 4, 5, kHeaderSize - 1, kHeaderSize,
                                         raw.size() - kHmacSize - 1, raw.size() - kHmacSize, raw.size() - 1 };
   for(Data::size_type p : positions)
   {
      Data tampered(raw);
      tampered[p] = (char)(tampered[p] ^ 0x01);
      CHECK(!OutboundFlowTable::parseBindingToken(reEncode(tampered), kKey, binding));
   }

   // Truncated, or with bytes added
   CHECK(!OutboundFlowTable::parseBindingToken(reEncode(raw.substr(0, raw.size() - 1)), kKey, binding));
   CHECK(!OutboundFlowTable::parseBindingToken(reEncode(raw + "x"), kKey, binding));
   CHECK(!OutboundFlowTable::parseBindingToken("b~", kKey, binding));
   CHECK(!OutboundFlowTable::parseBindingToken("b~!!!!", kKey, binding));

   // Signed with another key (another proxy's FlowTokenSecret, or a random one before a restart)
   CHECK(!OutboundFlowTable::parseBindingToken(token, "another-secret", binding));
   CHECK(OutboundFlowTable::parseBindingToken(token, kKey, binding));

   // Correctly signed, but an unknown version, or no AOR
   const Data unsigned_(raw.substr(0, raw.size() - kHmacSize));
   Data otherVersion(unsigned_);
   otherVersion[0] = 2;
   CHECK(!OutboundFlowTable::parseBindingToken(signedToken(otherVersion), kKey, binding));
   CHECK(!OutboundFlowTable::parseBindingToken(signedToken(unsigned_.substr(0, kHeaderSize)), kKey, binding));
   CHECK(OutboundFlowTable::parseBindingToken(signedToken(unsigned_), kKey, binding));  // the control
}

void
testFlowTokensAreNotBindingTokens()
{
   OutboundBinding binding;
   for(int port = 1; port < 65536; port += 997)
   {
      Tuple flow("192.168.1.10", port, TCP);
      flow.mFlowKey = port * 31;
      flow.onlyUseExistingConnection = true;
      Data binaryFlowToken;
      Tuple::writeBinaryToken(flow, binaryFlowToken, kKey);
      const Data flowToken = binaryFlowToken.base64encode();
      CHECK(!OutboundFlowTable::isBindingToken(flowToken));
      CHECK(!OutboundFlowTable::parseBindingToken(flowToken, kKey, binding));
   }
   CHECK(!OutboundFlowTable::isBindingToken(Data::Empty));
   CHECK(!OutboundFlowTable::isBindingToken("jason"));
}

// Looks up a token's binding in table the way RequestContext does.  Returns the port of the flow
// found, or 0 if none.
int
findPort(const OutboundFlowTable& table, const Data& token, const Tuple* exclude = 0)
{
   OutboundBinding binding;
   CHECK(OutboundFlowTable::parseBindingToken(token, kKey, binding));
   Tuple flow;
   uint32_t flowRegId = 0;
   if(!table.findFlow(binding, exclude, flow, flowRegId))
   {
      return 0;
   }
   return flow.getPort();
}

void
testTokenFindsTableFlow()
{
   // The token's AOR and instance hash must name the same table entry as the registration: the
   // Registrar records it under the To URI, ResponseContext names it by the OutboundTarget's AOR
   const ContactInstanceRecord reg1 = makeRecord(kInstance, 1, 1001, 11);
   const Data token = tokenFor(kAor, kInstance, 1);

   OutboundFlowTable table(nullptr);
   CHECK(findPort(table, token) == 0);  // not registered
   CHECK(table.addRegistration(kAor, reg1));
   CHECK(findPort(table, token) == 1001);

   // The UA re-registers over a new flow (say its connection broke): the dialog follows it
   CHECK(table.removeFlow(reg1.mReceivedFrom) == 1);
   CHECK(table.addRegistration(kAor, makeRecord(kInstance, 1, 1002, 12)));
   CHECK(findPort(table, token) == 1002);

   // Another instance of the same AOR is never used
   OutboundFlowTable others(nullptr);
   CHECK(others.addRegistration(kAor, makeRecord(kOtherInstance, 1, 1003, 13)));
   CHECK(findPort(others, token) == 0);

   // A port in the registered AOR (as the To URI may have) names the same binding
   OutboundFlowTable withPort(nullptr);
   CHECK(withPort.addRegistration(Uri("sip:jason@example.com:5060"), reg1));
   CHECK(findPort(withPort, token) == 1001);

   // A failed flow is excluded
   Tuple failed("127.0.0.1", 1002, TCP);
   failed.mFlowKey = 12;
   CHECK(findPort(table, token, &failed) == 0);
}

}

int main()
{
   testRoundTrip();
   testRejected();
   testFlowTokensAreNotBindingTokens();
   testTokenFindsTableFlow();

   if(gFailures)
   {
      std::cerr << gFailures << " check(s) failed" << std::endl;
      return 1;
   }
   std::cerr << "All OK" << std::endl;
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
 */
