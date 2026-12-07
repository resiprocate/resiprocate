#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

#ifndef WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "resip/stack/SendData.hxx"
#include "resip/stack/TcpTransport.hxx"
#include "resip/stack/TransactionMessage.hxx"
#include "rutil/Fifo.hxx"
#include "rutil/Socket.hxx"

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

// Every socket the transport configures passes through the user's hook, and the
// ToS byte is already on it by then. Recording the descriptor here is what lets
// the test read the value the socket actually holds.
static vector<Socket> configured;

static void
recordSocket(Socket fd, int, const char*, int)
{
   configured.push_back(fd);
}

// The class rather than the whole byte. Once a connection negotiates ECN, the
// kernel sets an ECN bit in the byte each time it sends data, and a later
// setsockopt keeps it: a connection the transport opened and wrote on can read
// back 162 where 160 was written. The class is what the transport controls.
static int
readDscp(Socket fd)
{
   return getSocketDscp(fd, V4);
}

// Whether every socket in {sockets} carries class {dscp}, naming each one that
// does not.
static bool
allCarry(const vector<Socket>& sockets, int dscp)
{
   bool all = !sockets.empty();
   for (size_t i = 0; i < sockets.size(); ++i)
   {
      const int carried = readDscp(sockets[i]);
      if (carried != dscp)
      {
         all = false;
         cerr << "     fd " << sockets[i] << " carries DSCP " << carried
              << ", expected " << dscp << endl;
      }
   }
   return all;
}

static Socket
connectTo(int port)
{
   Socket client = ::socket(AF_INET, SOCK_STREAM, 0);
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_port = htons(port);
   ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

   if (::connect(client, (sockaddr *)&addr, sizeof(addr)) != 0)
   {
      closeSocket(client);
      return INVALID_SOCKET;
   }

   return client;
}

static Socket
listenOn(int& port)
{
   Socket peer = ::socket(AF_INET, SOCK_STREAM, 0);
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_port = 0;
   ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

   if (::bind(peer, (sockaddr *)&addr, sizeof(addr)) != 0 || ::listen(peer, 4) != 0)
   {
      closeSocket(peer);
      return INVALID_SOCKET;
   }

   socklen_t len = sizeof(addr);
   ::getsockname(peer, (sockaddr *)&addr, &len);
   port = ntohs(addr.sin_port);

   return peer;
}

static void
pump(TcpTransport& transport)
{
   for (int i = 0; i < 40; ++i)
   {
      FdSet fdset;
      transport.buildFdSet(fdset);
      fdset.selectMilliSeconds(10);
      transport.process(fdset);
   }
}

int
main()
{
   const size_t CONNECTIONS = 3;

   Fifo<TransactionMessage> fifo;
   // Port 0: the transport throws on a clash, and nothing here would catch it.
   TcpTransport transport(fifo, 0, V4, Data("127.0.0.1"), &recordSocket);
   const int port = transport.port();

   vector<Socket> clients;
   for (size_t i = 0; i < CONNECTIONS; ++i)
   {
      Socket client = connectTo(port);
      check(client != INVALID_SOCKET, "opened a client connection");
      if (client != INVALID_SOCKET)
      {
         clients.push_back(client);
      }
   }

   pump(transport);
   check(configured.size() >= CONNECTIONS,
         "the transport configured the listener and every accepted connection");

   // What the refresh has to reach: sockets that already existed when the value
   // changed, not only the listener.
   configured.clear();
   transport.setDscp(40);
   pump(transport);

   check(configured.size() >= CONNECTIONS + 1,
         "the refresh reached the listener and each established connection");

   check(allCarry(configured, 40), "every socket the refresh touched holds the new class");

   // Clearing travels the same path, or a dialog established earlier keeps its
   // old marking for the life of the connection.
   configured.clear();
   transport.setDscp(-1);
   pump(transport);

   check(allCarry(configured, 0), "clearing the value writes 0 back to those same sockets");

   int peerPort = 0;
   Socket peer = listenOn(peerPort);
   check(peer != INVALID_SOCKET, "opened a peer for the transport to dial");

   transport.setDscp(40);
   pump(transport);

   configured.clear();
   Tuple destination(Data("127.0.0.1"), peerPort, V4, TCP);
   transport.send(transport.makeSendData(destination, Data("OPTIONS sip:x SIP/2.0\r\n\r\n"),
                                         Data("tid-outgoing")));
   pump(transport);

   check(!configured.empty(), "the transport configured the connection it opened");

   check(allCarry(configured, 40), "a connection the transport opens carries the class");

   configured.clear();
   transport.setDscp(24);
   pump(transport);

   check(allCarry(configured, 24), "the refresh reaches a connection the transport opened");

   closeSocket(peer);
   for (size_t i = 0; i < clients.size(); ++i)
   {
      closeSocket(clients[i]);
   }

   cerr << (failures == 0 ? "PASS" : "FAILED") << endl;

   return failures == 0 ? 0 : 1;
}


/* ====================================================================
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