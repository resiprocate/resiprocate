// Tests for the HTTP server behind the web admin pages: reading a request with a form in its body,
// and refusing a request that a web browser sent on behalf of another web site.

#include "repro/HttpBase.hxx"
#include "repro/HttpConnection.hxx"
#include "resip/stack/Tuple.hxx"
#include "rutil/Data.hxx"
#include "rutil/Socket.hxx"

#include <iostream>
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

struct Request
{
   Data mMethod;
   Data mUri;
   Data mUser;
   Data mPassword;
};

class TestServer : public HttpBase
{
public:
   explicit TestServer(int port) : HttpBase(port, V4, "test", "127.0.0.1") {}

   // Handles whatever arrives until nothing has happened for a while
   void run()
   {
      while(true)
      {
         FdSet fdset;
         buildFdSet(fdset);
         if(fdset.selectMilliSeconds(100) <= 0)
         {
            return;
         }
         process(fdset);
      }
   }

   std::vector<Request> mRequests;

protected:
   void buildPage(const Data& method, const Data& uri, int pageNumber, const Data& user, const Data& password) override
   {
      Request request = { method, uri, user, password };
      mRequests.push_back(request);
      setPage("page", pageNumber);
   }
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

// Sends the pieces one after the other and returns the status line of the answer, or Data::Empty if
// there is none
Data
exchange(TestServer& server, int port, const std::vector<Data>& pieces)
{
   server.mRequests.clear();

   Socket s = ::socket(PF_INET, SOCK_STREAM, 0);
   Tuple tuple("127.0.0.1", port, V4, TCP);
   CHECK(::connect(s, &tuple.getMutableSockaddr(), tuple.length()) == 0);
   for(size_t i = 0; i < pieces.size(); i++)
   {
      CHECK(::send(s, pieces[i].data(), (int)pieces[i].size(), 0) == (int)pieces[i].size());
      server.run();
   }

   makeSocketNonBlocking(s);
   char buf[64];
   const int ret = (int)::recv(s, buf, sizeof(buf), 0);
   closeSocket(s);
   if(ret <= 0)
   {
      return Data::Empty;
   }
   const Data answer(buf, ret);
   return answer.substr(0, answer.find("\r\n"));
}

Data
exchange(TestServer& server, int port, const Data& request)
{
   return exchange(server, port, std::vector<Data>(1, request));
}

void
testGetHeader()
{
   const Data headers("GET /a?Host: HTTP/1.1\r\nhost:proxy.example.com:5080 \r\nX-Host: other\r\nEmpty:\r\nOrigin: \thttp://a\r\n\r\n");
   CHECK(HttpConnection::getHeader(headers, "Host") == "proxy.example.com:5080");
   CHECK(HttpConnection::getHeader(headers, "ORIGIN") == "http://a");
   CHECK(HttpConnection::getHeader(headers, "Empty").empty());
   CHECK(HttpConnection::getHeader(headers, "Referer").empty());
   CHECK(HttpConnection::getHeader("GET / HTTP/1.0\r\n\r\n", "Host").empty());
}

void
testIsCrossSite()
{
   const Data start("POST /acls.html HTTP/1.1\r\nHost: proxy.example.com:5080\r\n");
   const Data end("\r\n");

   // Not a browser
   CHECK(!HttpConnection::isCrossSite(start + end));

   CHECK(!HttpConnection::isCrossSite(start + "Origin: http://proxy.example.com:5080\r\n" + end));
   CHECK(!HttpConnection::isCrossSite(start + "Origin: http://PROXY.example.com:5080\r\n" + end));
   CHECK(HttpConnection::isCrossSite(start + "Origin: http://www.example.com\r\n" + end));
   CHECK(HttpConnection::isCrossSite(start + "Origin: http://proxy.example.com\r\n" + end));
   CHECK(HttpConnection::isCrossSite(start + "Origin: http://proxy.example.com:50800\r\n" + end));
   CHECK(HttpConnection::isCrossSite(start + "Origin: null\r\n" + end));

   // Sec-Fetch-Site decides if it is there: a reverse proxy may have changed Host
   CHECK(!HttpConnection::isCrossSite(start + "Sec-Fetch-Site: same-origin\r\nOrigin: https://admin.example.com\r\n" + end));
   CHECK(!HttpConnection::isCrossSite(start + "Sec-Fetch-Site: none\r\n" + end));
   CHECK(HttpConnection::isCrossSite(start + "Sec-Fetch-Site: same-site\r\n" + end));
   CHECK(HttpConnection::isCrossSite(start + "Sec-Fetch-Site: cross-site\r\n" + end));
}

void
testRequests(TestServer& server, int port)
{
   CHECK(exchange(server, port, "GET /acls.html HTTP/1.1\r\nAuthorization: Basic YWRtaW46cHc=\r\n\r\n") == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);
   CHECK(server.mRequests[0].mMethod == "GET");
   CHECK(server.mRequests[0].mUri == "/acls.html");
   CHECK(server.mRequests[0].mUser == "admin");
   CHECK(server.mRequests[0].mPassword == "pw");

   const Data form("Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 13\r\n\r\n");
   CHECK(exchange(server, port, "POST /acls.html HTTP/1.1\r\n" + form + "a=1&b=%26%3d+") == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);
   CHECK(server.mRequests[0].mMethod == "POST");
   CHECK(server.mRequests[0].mUri == "/acls.html?a=1&b=%26%3d+");

   CHECK(exchange(server, port, "POST /acls.html?c=2 HTTP/1.1\r\n" + form + "a=1&b=%26%3d+") == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);
   CHECK(server.mRequests[0].mUri == "/acls.html?c=2&a=1&b=%26%3d+");

   // The request arrives in pieces
   std::vector<Data> pieces;
   pieces.push_back("POST /acls.html HTTP/1.1\r\nHost: a\r");
   pieces.push_back("\n" + form);
   pieces.push_back("a=1&b=");
   CHECK(exchange(server, port, pieces).empty());
   CHECK(server.mRequests.empty());
   pieces.push_back("%26%3d+");
   CHECK(exchange(server, port, pieces) == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);
   CHECK(server.mRequests[0].mUri == "/acls.html?a=1&b=%26%3d+");

   // Not a form
   CHECK(exchange(server, port, "POST /acls.html HTTP/1.1\r\nContent-Type: text/plain\r\nContent-Length: 3\r\n\r\na=1") == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);
   CHECK(server.mRequests[0].mUri == "/acls.html");

   CHECK(exchange(server, port, "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n") == "HTTP/1.0 501 Not Implemented");
   CHECK(server.mRequests.empty());
   CHECK(exchange(server, port, "POST / HTTP/1.1\r\nContent-Length: 100000000\r\n\r\n") == "HTTP/1.0 413 Content Too Large");
   CHECK(server.mRequests.empty());
}

void
testCrossSiteRequests(TestServer& server, int port)
{
   const Data host("Host: proxy.example.com:5080\r\n");
   const Data other("Origin: http://www.example.com\r\n\r\n");

   CHECK(exchange(server, port, "POST /restart.html HTTP/1.1\r\n" + host + other) == "HTTP/1.0 403 Forbidden");
   CHECK(server.mRequests.empty());
   CHECK(exchange(server, port, "DELETE /api/v1/dnscache HTTP/1.1\r\n" + host + other) == "HTTP/1.0 403 Forbidden");
   CHECK(server.mRequests.empty());
   CHECK(exchange(server, port, "POST /restart.html HTTP/1.1\r\n" + host + "Origin: http://proxy.example.com:5080\r\n\r\n") == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);

   // Following a link to a page is fine, WebAdmin doesn't change anything for a GET
   CHECK(exchange(server, port, "GET /acls.html HTTP/1.1\r\n" + host + "Sec-Fetch-Site: cross-site\r\n\r\n") == "HTTP/1.0 200 OK");
   CHECK(server.mRequests.size() == 1);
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

   testGetHeader();
   testIsCrossSite();
   testRequests(server, port);
   testCrossSiteRequests(server, port);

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
