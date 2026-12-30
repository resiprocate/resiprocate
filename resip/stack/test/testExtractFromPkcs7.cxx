#include <iostream>
#include <memory>

#include "resip/stack/Helper.hxx"
#include "resip/stack/PlainContents.hxx"
#include "resip/stack/SecurityAttributes.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/ssl/Security.hxx"
#include "resip/stack/test/TestSupport.hxx"
#include "rutil/DataStream.hxx"
#include "rutil/Log.hxx"

using namespace std;
using namespace resip;

static int failures = 0;

static void
check(bool condition, const char* what)
{
   cerr << (condition ? "ok   " : "FAIL ") << what << endl;
   if (!condition)
   {
      ++failures;
   }
}

static const Data signedType("multipart/signed;boundary=outer;protocol=\"a/b\";micalg=sha1");

static Data
makeSignedBody(const Data& firstPart)
{
   return "--outer\r\n" + firstPart + "\r\n"
          "--outer\r\n"
          "Content-Type: text/plain\r\n"
          "\r\n"
          "not a signature\r\n"
          "--outer--\r\n";
}

static unique_ptr<SipMessage>
makeMessage(const Data& contentType, const Data& body)
{
   Data txt;
   {
      DataStream ds(txt);
      ds << "PUBLISH sip:user@example.com SIP/2.0\r\n"
         << "Via: SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK1\r\n"
         << "Max-Forwards: 70\r\n"
         << "From: <sip:user@example.com>;tag=1\r\n"
         << "To: <sip:user@example.com>\r\n"
         << "Call-ID: 1\r\n"
         << "CSeq: 1 PUBLISH\r\n"
         << "Event: presence\r\n"
         << "Content-Type: " << contentType << "\r\n"
         << "Content-Length: " << body.size() << "\r\n"
         << "\r\n"
         << body;
   }
   return unique_ptr<SipMessage>(TestSupport::makeMessage(txt));
}

static unique_ptr<SipMessage>
makeSigned(const Data& firstPart)
{
   return makeMessage(signedType, makeSignedBody(firstPart));
}

int
main()
{
   Log::initialize(Log::Cout, Log::None, "testExtractFromPkcs7");

   Security security;

   const Data undecodable("Content-Type: application/pkcs7-mime\r\n"
                          "\r\n"
                          "garbage");
   {
      const unique_ptr<SipMessage> msg = makeSigned(undecodable);
      const Helper::ContentsSecAttrs extracted = Helper::extractFromPkcs7(*msg, security);
      check(!extracted.mContents, "a signed part that cannot be decoded gives no contents");
   }

   {
      const unique_ptr<SipMessage> msg = makeSigned("Content-Type: multipart/mixed;boundary=inner\r\n"
                                                    "\r\n"
                                                    "--inner\r\n" + undecodable + "\r\n"
                                                    "--inner--");
      const Helper::ContentsSecAttrs extracted = Helper::extractFromPkcs7(*msg, security);
      check(!extracted.mContents, "a signed multipart with nothing to extract gives no contents");
   }

   {
      unique_ptr<SipMessage> msg = makeSigned("Content-Type: text/plain\r\n"
                                              "\r\n"
                                              "hello");
      const Helper::ContentsSecAttrs extracted = Helper::extractFromPkcs7(*msg, security);
      msg.reset();  // the contents must not depend on the message
      const PlainContents* plain = dynamic_cast<const PlainContents*>(extracted.mContents.get());
      check(plain && plain->text() == "hello", "a signed text part is extracted");
      check(extracted.mAttributes->getSignatureStatus() == SignatureIsBad,
            "a signature of an unknown type is reported as bad");
   }

   {
      const unique_ptr<SipMessage> msg = makeMessage("multipart/mixed;boundary=mixed",
                                                     "--mixed\r\n"
                                                     "Content-Type: " + signedType + "\r\n"
                                                     "\r\n" + makeSignedBody(undecodable) +
                                                     "--mixed\r\n"
                                                     "Content-Type: text/plain\r\n"
                                                     "\r\n"
                                                     "hello\r\n"
                                                     "--mixed--\r\n");
      const Helper::ContentsSecAttrs extracted = Helper::extractFromPkcs7(*msg, security);
      const PlainContents* plain = dynamic_cast<const PlainContents*>(extracted.mContents.get());
      check(plain && plain->text() == "hello", "an unsigned part after a signed one is extracted");
      check(extracted.mAttributes->getSignatureStatus() == SignatureNone,
            "an unsigned part does not get the signature status of another part");
   }

   cerr << (failures ? "FAILED" : "all ok") << endl;
   return failures == 0 ? 0 : 1;
}
