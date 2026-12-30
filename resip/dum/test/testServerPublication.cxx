#include "resip/stack/PlainContents.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/stack/Uri.hxx"
#include "resip/dum/DialogUsageManager.hxx"
#include "resip/dum/DumShutdownHandler.hxx"
#include "resip/dum/InMemorySyncPubDb.hxx"
#include "resip/dum/MasterProfile.hxx"
#include "resip/dum/PublicationHandler.hxx"
#include "resip/dum/ServerPublication.hxx"
#include "rutil/BaseException.hxx"
#include "rutil/DataStream.hxx"
#include "rutil/Log.hxx"
#include "rutil/Random.hxx"
#include "rutil/Timer.hxx"

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <memory>

using namespace resip;

namespace
{

const int ClientPort = 17310;
const int ServerPort = 17311;
const uint64_t WaitMs = 10000;

const char* OverflowExpires = "99999999999";
const char* StoredEtag = "stored";

const char* PlainHeaders = "Content-Type: text/plain\r\n";

// With "handling=optional" the DUM does not check the Content-Type.
const char* MultipartHeaders = "Content-Disposition: render;handling=optional\r\n"
                               "Content-Type: multipart/mixed;boundary=outer\r\n";

const char* NestedMalformedBody = "--outer\r\n"
                                  "Content-Type: multipart/mixed;boundary=inner\r\n"
                                  "\r\n"
                                  "no inner boundary\r\n"
                                  "--outer--\r\n";

void
check(bool condition, const Data& what)
{
   if (!condition)
   {
      std::cerr << "FAILED: " << what << std::endl;
      exit(1);
   }
}

class TestException : public BaseException
{
   public:
      TestException(const Data& file, int line) : BaseException("test", file, line) {}
      const char* name() const noexcept override { return "TestException"; }
};

class TestPublicationHandler : public ServerPublicationHandler
{
   public:
      bool mThrowAfterReject = false;
      bool mThrowAfterAccept = false;

      void onInitial(ServerPublicationHandle h, const Data&, const SipMessage&, const Contents*,
                     const SecurityAttributes*, uint32_t) override
      {
         if (mThrowAfterReject)
         {
            h->send(h->reject(403));
            throw TestException(__FILE__, __LINE__);
         }
         h->send(h->accept(200));
         if (mThrowAfterAccept)
         {
            throw TestException(__FILE__, __LINE__);
         }
      }

      void onRefresh(ServerPublicationHandle h, const Data&, const SipMessage&, const Contents*,
                     const SecurityAttributes*, uint32_t) override
      {
         h->send(h->accept(200));
      }

      void onUpdate(ServerPublicationHandle h, const Data&, const SipMessage&, const Contents*,
                    const SecurityAttributes*, uint32_t) override
      {
         h->send(h->accept(200));
      }

      void onExpired(ServerPublicationHandle, const Data&) override {}
      void onRemoved(ServerPublicationHandle, const Data&, const SipMessage&, uint32_t) override {}
};

class ThrowingPubDb : public InMemorySyncPubDb
{
   public:
      bool removeDocument(const Data&, const Data&, const Data&, uint64_t, bool) override
      {
         throw TestException(__FILE__, __LINE__);
      }
};

class TestShutdownHandler : public DumShutdownHandler
{
   public:
      bool mIsDone = false;

      void onDumCanBeDeleted() override { mIsDone = true; }
};

class PublicationTest
{
   public:
      PublicationTest() : mDum(mServerStack)
      {
         mClientStack.addTransport(UDP, ClientPort, V4, StunDisabled, "127.0.0.1");
         mServerStack.addTransport(UDP, ServerPort, V4, StunDisabled, "127.0.0.1");

         auto profile = std::make_shared<MasterProfile>();
         profile->addSupportedMethod(PUBLISH);
         profile->addSupportedMimeType(PUBLISH, PlainContents::getStaticType());
         mDum.setMasterProfile(profile);
         mDum.addServerPublicationHandler("presence", &mHandler);
      }

      /// Sends a PUBLISH and returns its final response.
      std::unique_ptr<SipMessage> publish(const Data& expires, const Data& contentHeaders,
                                          const Data& body, const Data& etag = Data::Empty)
      {
         const Data id = Random::getCryptoRandomHex(8);
         Data text;
         {
            DataStream ds(text);
            ds << "PUBLISH sip:user@127.0.0.1:" << ServerPort << " SIP/2.0\r\n"
               << "Via: SIP/2.0/UDP 127.0.0.1:" << ClientPort << ";branch=z9hG4bK" << id << "\r\n"
               << "Max-Forwards: 70\r\n"
               << "From: <sip:user@127.0.0.1>;tag=" << id << "\r\n"
               << "To: <sip:user@127.0.0.1>\r\n"
               << "Call-ID: " << id << "\r\n"
               << "CSeq: 1 PUBLISH\r\n"
               << "Event: presence\r\n"
               << "Expires: " << expires << "\r\n";
            if (!etag.empty())
            {
               ds << "SIP-If-Match: " << etag << "\r\n";
            }
            ds << contentHeaders << "Content-Length: " << body.size() << "\r\n\r\n" << body;
         }
         std::unique_ptr<SipMessage> request(SipMessage::make(text));
         check(request != nullptr, "the test request is parsed");
         mClientStack.send(*request);

         std::unique_ptr<SipMessage> response;
         processUntil([&]()
         {
            std::unique_ptr<SipMessage> msg(mClientStack.receive());
            if (msg && msg->isResponse() && msg->header(h_StatusLine).statusCode() >= 200)
            {
               response = std::move(msg);
            }
            return response != nullptr;
         });
         check(response != nullptr, "a final response is received");
         return response;
      }

      void expectBadRequest(const Data& what, const Data& expires, const Data& contentHeaders,
                            const Data& body, const Data& etag = Data::Empty)
      {
         const auto response = publish(expires, contentHeaders, body, etag);
         check(response->header(h_StatusLine).statusCode() == 400, what + ": 400");
         check(response->header(h_StatusLine).reason() == "Bad Request", what + ": default reason");
      }

      void run()
      {
         expectBadRequest("Expires overflow", OverflowExpires, PlainHeaders, "body");
         expectBadRequest("malformed body", "60", MultipartHeaders, "no outer boundary");
         // Only a nested body is unpacked after the publication is stored.
         expectBadRequest("malformed nested body", "60", MultipartHeaders, NestedMalformedBody);

         mHandler.mThrowAfterReject = true;
         check(publish("60", PlainHeaders, "body")->header(h_StatusLine).statusCode() == 403,
               "a publication deleted by its handler is not used after an exception");
         mHandler.mThrowAfterReject = false;

         mHandler.mThrowAfterAccept = true;
         const auto accepted = publish("60", PlainHeaders, "body");
         check(accepted->header(h_StatusLine).statusCode() == 200,
               "200 is sent when the handler throws after it accepts");
         const Data etag = accepted->header(h_SIPETag).value();

         expectBadRequest("refresh with Expires overflow", OverflowExpires, Data::Empty, Data::Empty, etag);
         check(publish("60", Data::Empty, Data::Empty, etag)->header(h_StatusLine).statusCode() == 200,
               "the publication is kept after the exception and the malformed refresh");

         mDum.setPublicationPersistenceManager(&mPubDb);
         // The DUM creates a publication for an entity-tag that only the database knows.
         // The shutdown below shows that it is removed.
         const Uri target(Data("sip:user@127.0.0.1:") + Data(ServerPort));
         const PlainContents storedBody("body");
         mPubDb.addUpdateDocument(PublicationPersistenceManager::PubDocument("presence", target.getAor(), StoredEtag,
                                                                              Timer::getTimeSecs() + 60, &storedBody,
                                                                              nullptr));
         expectBadRequest("refresh of a stored publication with Expires overflow", OverflowExpires, Data::Empty,
                          Data::Empty, StoredEtag);

         check(publish("0", Data::Empty, Data::Empty, etag)->header(h_StatusLine).statusCode() == 200,
               "the publication is removed, also when the cleanup after the 200 throws");

         // The DUM shuts down only when it holds no publication.
         TestShutdownHandler shutdownHandler;
         mDum.shutdown(&shutdownHandler);
         processUntil([&]() { return shutdownHandler.mIsDone; });
         check(shutdownHandler.mIsDone, "no publication is left");
      }

   private:
      void processUntil(const std::function<bool()>& isDone)
      {
         const uint64_t deadline = Timer::getTimeMs() + WaitMs;
         while (!isDone() && Timer::getTimeMs() < deadline)
         {
            mClientStack.process(5);
            mServerStack.process(5);
            while (mDum.process())
            {
            }
         }
      }

      SipStack mClientStack;
      SipStack mServerStack;
      TestPublicationHandler mHandler;
      ThrowingPubDb mPubDb;
      DialogUsageManager mDum;
};

}

int
main(int argc, char** argv)
{
   Log::initialize(Log::Cout, Log::Info, argv[0]);
   initNetwork();

   PublicationTest().run();

   std::cout << "PASSED" << std::endl;
   return 0;
}
