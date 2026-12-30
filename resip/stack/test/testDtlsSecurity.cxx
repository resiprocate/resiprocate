#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <cstdio>
#include <iostream>
#include <memory>

#ifdef USE_DTLS

#include "resip/stack/Helper.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/stack/ssl/DtlsTransport.hxx"
#include "resip/stack/ssl/Security.hxx"
#include "rutil/Data.hxx"
#include "rutil/Log.hxx"
#include "rutil/Socket.hxx"

#include "TlsTestSupport.hxx"
#include "testPortOffset.hxx"

using namespace resip;
using namespace std;
using namespace TlsTest;

static int failures = 0;

static void
check(const char* what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

static const char* const serverCertFile = "testDtlsSecurity_server_cert.pem";
static const char* const serverKeyFile = "testDtlsSecurity_server_key.pem";

static void
testServerName(Security& security)
{
   const int serverPort = resipTestPort(5311);
   Fifo<TransactionMessage> serverFifo;
   DtlsTransport server(serverFifo, serverPort, V4, "127.0.0.1", security, "a.test", nullptr,
                        Compression::Disabled, serverCertFile, serverKeyFile);

   int clientPort = resipTestPort(5312);
   auto send = [&](DtlsTransport& client, Fifo<TransactionMessage>& clientFifo, const char* targetDomain)
   {
      const Tuple dest("127.0.0.1", serverPort, V4, DTLS, targetDomain);
      client.send(client.makeSendData(dest, makeRequest(targetDomain, clientPort, serverPort, DTLS), "tid"));
      return receive(client, clientFifo, server, serverFifo) != nullptr;
   };

   {
      cerr << "-- the server's certificate has the target domain" << endl;
      Fifo<TransactionMessage> clientFifo;
      DtlsTransport client(clientFifo, clientPort, V4, "127.0.0.1", security, Data::Empty);
      check("request is received", send(client, clientFifo, "a.test"));
      check("second request is received", send(client, clientFifo, "A.test"));
      check("request for another domain the certificate has is received", send(client, clientFifo, "b.test"));
      check("request for a domain the certificate doesn't have isn't sent", !send(client, clientFifo, "c.test"));
      check("the connection still works for the first domain", send(client, clientFifo, "a.test"));
   }
   ++clientPort;
   {
      cerr << "-- the server's certificate doesn't have the target domain" << endl;
      Fifo<TransactionMessage> clientFifo;
      DtlsTransport client(clientFifo, clientPort, V4, "127.0.0.1", security, Data::Empty);
      check("request isn't sent", !send(client, clientFifo, "c.test"));
      check("request for a domain the certificate has is received", send(client, clientFifo, "a.test"));
   }
}

// Runs client and server (each with the event loop a stack normally has) until the server has
// received a request, or for forMs. Whatever arrives at rawSocket is appended to rawReceived.
static std::unique_ptr<SipMessage>
receiveRequest(SipStack& client, SipStack& server, Socket rawSocket, Data& rawReceived, unsigned int forMs)
{
   const uint64_t deadline = Timer::getTimeMs() + forMs;
   while (Timer::getTimeMs() < deadline)
   {
      client.process(5);
      server.process(5);
      char buffer[4096];
      const int count = (int)recv(rawSocket, buffer, sizeof(buffer), 0);
      if (count > 0)
      {
         rawReceived.append(buffer, count);
      }
      delete client.receiveAny();
      std::unique_ptr<Message> msg(server.receiveAny());
      SipMessage* request = dynamic_cast<SipMessage*>(msg.get());
      if (request && request->isRequest())
      {
         msg.release();
         return std::unique_ptr<SipMessage>(request);
      }
   }
   return nullptr;
}

static std::unique_ptr<SipMessage>
makeMessageRequest(const Data& target)
{
   NameAddr from("sip:alice@client.test");
   std::unique_ptr<SipMessage> request(Helper::makeRequest(NameAddr(target), from, from, MESSAGE));
   request->header(h_Subject).value() = "readable";
   return request;
}

// SipStack uses a poll group, or select where there is no epoll. In both cases DTLS has to be
// what goes over the network
static void
testStack(X509* caCert)
{
   cerr << "-- transports of a SipStack" << endl;
   const int serverPort = resipTestPort(5321);
   const int clientPort = resipTestPort(5322);
   const int rawPort = resipTestPort(5323);

   Security* serverSecurity = new Security;
   serverSecurity->addRootCertPEM(toPem(caCert));
   SipStack server(serverSecurity);
   server.addTransport(DTLS, serverPort, V4, StunDisabled, "127.0.0.1", "127.0.0.1", Data::Empty,
                       SecurityTypes::DynamicTLS, 0, serverCertFile, serverKeyFile);
   Security* clientSecurity = new Security;
   clientSecurity->addRootCertPEM(toPem(caCert));
   SipStack client(clientSecurity);
   client.addTransport(DTLS, clientPort, V4, StunDisabled, "127.0.0.1");

   // Not a DTLS peer, it only shows us what the client sends
   const Socket rawSocket = ::socket(AF_INET, SOCK_DGRAM, 0);
   const Tuple rawAddress("127.0.0.1", rawPort, V4, UDP);
   check("socket could be bound", ::bind(rawSocket, &rawAddress.getSockaddr(), rawAddress.length()) == 0);
   makeSocketNonBlocking(rawSocket);

   Data rawReceived;
   client.send(*makeMessageRequest("sip:bob@127.0.0.1:" + Data(rawPort) + ";transport=dtls"));
   receiveRequest(client, server, rawSocket, rawReceived, 300);
   check("a peer that doesn't answer gets a DTLS handshake message",
         rawReceived.size() > 13 && rawReceived[0] == 22 && rawReceived[13] == 1);
   check("and not the request", rawReceived.find("readable") == Data::npos);

   client.send(*makeMessageRequest("sip:bob@127.0.0.1:" + Data(serverPort) + ";transport=dtls"));
   std::unique_ptr<SipMessage> request = receiveRequest(client, server, rawSocket, rawReceived, 5000);
   check("a request to another peer isn't held up by it", request != nullptr);
   if (request)
   {
      check("the request came over DTLS", request->getSource().getType() == DTLS);
      std::unique_ptr<SipMessage> response(Helper::makeResponse(*request, 200));
      server.send(*response);
      bool received = false;
      const uint64_t deadline = Timer::getTimeMs() + 5000;
      while (!received && Timer::getTimeMs() < deadline)
      {
         server.process(5);
         client.process(5);
         std::unique_ptr<Message> msg(client.receiveAny());
         SipMessage* sip = dynamic_cast<SipMessage*>(msg.get());
         received = sip && sip->isResponse() && sip->header(h_StatusLine).responseCode() == 200;
      }
      check("the response is received", received);
   }

   // Plain SIP over UDP
   const Data plain = makeRequest("127.0.0.1", rawPort, serverPort, DTLS);
   const Tuple serverAddress("127.0.0.1", serverPort, V4, UDP);
   ::sendto(rawSocket, plain.data(), (int)plain.size(), 0, &serverAddress.getSockaddr(), serverAddress.length());
   check("a request that isn't encrypted isn't received",
         receiveRequest(client, server, rawSocket, rawReceived, 300) == nullptr);
   closeSocket(rawSocket);

   client.shutdown();
   server.shutdown();
}

int
main(int argc, char**)
{
#ifdef WIN32
   initNetwork();
#endif
   Log::initialize(Log::Cout, argc > 1 ? Log::Debug : Log::None, "testDtlsSecurity");

   EVP_PKEY* caKey = makeKey();
   EVP_PKEY* serverKey = makeKey();
   X509* caCert = caKey ? makeCert(caKey, "testDtlsSecurity CA", nullptr, nullptr, nullptr) : nullptr;
   X509* serverCert = caCert && serverKey ?
      makeCert(serverKey, "a.test", "DNS:a.test, DNS:b.test, IP:127.0.0.1", caCert, caKey) : nullptr;
   const bool haveCerts = serverCert && writeCertFile(serverCertFile, serverCert) &&
                          writeKeyFile(serverKeyFile, serverKey);
   check("test certificates could be created", haveCerts);
   if (haveCerts)
   {
      Security security;
      security.addRootCertPEM(toPem(caCert));
      testServerName(security);
      testStack(caCert);
   }
   X509_free(serverCert);
   X509_free(caCert);
   EVP_PKEY_free(serverKey);
   EVP_PKEY_free(caKey);
   remove(serverCertFile);
   remove(serverKeyFile);

   cerr << (failures == 0 ? "\nall checks passed\n" : "\nFAILURES\n");
   return failures == 0 ? 0 : -1;
}

#else // USE_DTLS

int
main(int, char**)
{
   return 0;
}

#endif // USE_DTLS
