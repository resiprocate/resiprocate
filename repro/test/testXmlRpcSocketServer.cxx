// Tests for XmlRpcSocketServer, the listener of the CommandServer and the RegSyncServer: messages
// from one of our clients reach the handler, and a connection that does not start with an XML tag
// is closed without looking at the rest of the data.

#include "repro/XmlRpcServerBase.hxx"
#include "resip/stack/Tuple.hxx"
#include "rutil/Data.hxx"
#include "rutil/Socket.hxx"

#include <iostream>
#include <memory>
#include <vector>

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

const Data kShutdown("<Shutdown>\r\n  <Request>\r\n  </Request>\r\n</Shutdown>\r\n");

class TestServer : public XmlRpcHandler
{
public:
   explicit TestServer(int port) :
      XmlRpcHandler(std::make_shared<XmlRpcSocketServer>(*this, port, V4, "127.0.0.1"))
   {
   }

   void handleRequest(unsigned int connectionId, unsigned int requestId, const Data& request) override
   {
      mRequests.push_back(request);
   }

   // Handles whatever arrives until nothing has happened for a while
   void run()
   {
      while(true)
      {
         FdSet fdset;
         buildFdSet(fdset);
         if(fdset.selectMilliSeconds(200) <= 0)
         {
            return;
         }
         process(fdset);
      }
   }

   std::vector<Data> mRequests;
};

int
unusedPort()
{
   Tuple tuple("127.0.0.1", 0, V4, TCP);
   Socket s = ::socket(PF_INET, SOCK_STREAM, 0);
   socklen_t len = tuple.length();
   int port = 0;
   if(::bind(s, &tuple.getMutableSockaddr(), tuple.length()) == 0 &&
      ::getsockname(s, &tuple.getMutableSockaddr(), &len) == 0)
   {
      port = tuple.getPort();
   }
   closeSocket(s);
   return port;
}

class Client
{
public:
   explicit Client(int port) :
      mSocket(::socket(PF_INET, SOCK_STREAM, 0))
   {
      Tuple tuple("127.0.0.1", port, V4, TCP);
      CHECK(::connect(mSocket, &tuple.getMutableSockaddr(), tuple.length()) == 0);
      makeSocketNonBlocking(mSocket);
   }

   ~Client()
   {
      closeSocket(mSocket);
   }

   void send(const Data& data)
   {
      CHECK(::send(mSocket, data.data(), (int)data.size(), 0) == (int)data.size());
   }

   // The server never answers in these tests, so there is only something to read once it has closed
   // the connection
   bool isClosed()
   {
      char c;
      const int ret = (int)::recv(mSocket, &c, 1, 0);
      const int e = getErrno();
      return ret == 0 || (ret < 0 && e != EAGAIN && e != EWOULDBLOCK);
   }

private:
   Socket mSocket;
};

void
testMessages(TestServer& server, int port)
{
   server.mRequests.clear();
   Client client(port);

   client.send(kShutdown);
   server.run();
   CHECK(server.mRequests.size() == 1);
   CHECK(server.mRequests.back().find("<Shutdown>") != Data::npos);

   // RegSyncClient sends this as a keepalive
   client.send("\r\n\r\n");
   client.send(kShutdown + kShutdown);
   server.run();
   CHECK(server.mRequests.size() == 3);
   CHECK(!client.isClosed());
}

void
testMessageInPieces(TestServer& server, int port)
{
   server.mRequests.clear();
   Client client(port);

   client.send("\r\n");
   server.run();
   CHECK(!client.isClosed());
   client.send("<");
   server.run();
   CHECK(!client.isClosed());
   client.send(kShutdown.substr(1));
   server.run();
   CHECK(server.mRequests.size() == 1);
   CHECK(!client.isClosed());
}

void
testOtherProtocol(TestServer& server, int port, const Data& start)
{
   server.mRequests.clear();

   {
      Client client(port);
      client.send(start + "<a></a>" + kShutdown);
      server.run();
      CHECK(server.mRequests.empty());
      CHECK(client.isClosed());
   }

   // The XML comes in a later packet
   {
      Client client(port);
      client.send(start);
      server.run();
      CHECK(server.mRequests.empty());
      CHECK(client.isClosed());
   }
}

}

int
main(int argc, char** argv)
{
   initNetwork();

   const int port = unusedPort();
   TestServer server(port);
   if(!server.isSane())
   {
      std::cerr << "Could not listen on port " << port << std::endl;
      return 1;
   }

   testMessages(server, port);
   testMessageInPieces(server, port);
   testOtherProtocol(server, port, "POST / HTTP/1.1\r\n"
                                   "Host: 127.0.0.1:5081\r\n"
                                   "Origin: http://www.example.com\r\n"
                                   "Content-Type: text/plain\r\n"
                                   "Content-Length: 64\r\n\r\n");
   testOtherProtocol(server, port, "\r\nGET /?q=1 HTTP/1.1\r\n\r\n");

   if(gFailures != 0)
   {
      std::cerr << gFailures << " check(s) failed" << std::endl;
      return 1;
   }
   std::cerr << "All OK" << std::endl;
   return 0;
}

/* ====================================================================
 *
 * Copyright (c) 2026, Ievgen Bondarenko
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
