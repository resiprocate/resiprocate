#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <cstdio>
#include <iostream>

#ifdef WIN32

// Windows has no SIGPIPE
int
main(int, char**)
{
   std::cerr << "testNoSigpipe: skipped, Windows has no SIGPIPE" << std::endl;
   return 0;
}

#else

#include <cerrno>
#include <csignal>
#include <cstring>
#include <memory>
#include <string>

#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "resip/stack/SipMessage.hxx"
#include "resip/stack/TcpTransport.hxx"
#include "resip/stack/TransactionMessage.hxx"
#include "resip/stack/Transport.hxx"
#include "rutil/Data.hxx"
#include "rutil/Fifo.hxx"
#include "rutil/Log.hxx"
#include "rutil/Socket.hxx"
#include "rutil/Timer.hxx"

#ifdef USE_SSL
#include <openssl/err.h>
#include <openssl/ssl.h>

#include "resip/stack/ssl/Security.hxx"
#include "resip/stack/ssl/TlsTransport.hxx"

#include "TlsTestSupport.hxx"
#endif

#include "testPortOffset.hxx"

using namespace resip;
using namespace std;

// A process that doesn't ignore SIGPIPE (an application that uses the stack
// as a library usually doesn't) must not be killed when the stack writes to a
// TCP or TLS connection the peer has closed.  Each case runs in a child
// process with SIGPIPE at its default action and the parent checks how the
// child ended.  The peer is made of raw sockets and raw OpenSSL; "reset" is
// SO_LINGER {1, 0} followed by close(), which sends a RST.
//
//  A  TLS: the stack accepted the connection, the peer resets it.  The stack
//     sends a close_notify when it deletes the connection
//  B  TLS: the stack opened the connection, the peer resets it
//  C  TLS: the stack writes a request to the connection the peer has reset
//  D  TCP: the stack writes a request to the connection the peer has reset
//  E  TCP: the peer closes the connection and the stack keeps writing to it
//     (the Linux kernel raises SIGPIPE on the first write after a RST that
//     follows a FIN, but not on the first write after a plain RST)

static int failures = 0;

static void
check(const char* what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

// ----- the parent: one child process per case

typedef int (*CaseFunc)();

static void
runCase(const char* name, CaseFunc func)
{
   cerr << "-- " << name << endl;
   cerr.flush();
   const pid_t pid = fork();
   if (pid < 0)
   {
      check("fork", false);
      return;
   }
   if (pid == 0)
   {
      // CI shells may start with SIGPIPE ignored or blocked
      signal(SIGPIPE, SIG_DFL);
      sigset_t set;
      sigemptyset(&set);
      sigaddset(&set, SIGPIPE);
      sigprocmask(SIG_UNBLOCK, &set, nullptr);
      struct rlimit noCore = { 0, 0 };
      setrlimit(RLIMIT_CORE, &noCore);
      failures = 0;  // the parent's count is not the child's
      alarm(60);  // a hang is a failure, not a stuck test
      const int rc = func();
      cerr.flush();
      _exit(rc);
   }

   int status = 0;
   if (waitpid(pid, &status, 0) != pid)
   {
      check("waitpid", false);
      return;
   }
   const string base = string(name);
   if (WIFSIGNALED(status))
   {
      const int sig = WTERMSIG(status);
      if (sig == SIGPIPE)
      {
         cerr << "     killed by SIGPIPE" << endl;
      }
      else
      {
         cerr << "     killed by signal " << sig << " (" << strsignal(sig) << ")" << endl;
      }
      check((base + ": not killed by SIGPIPE").c_str(), sig != SIGPIPE);
      check((base + ": checks passed (exit 0)").c_str(), false);
   }
   else
   {
      check((base + ": not killed by SIGPIPE").c_str(), true);
      if (WIFEXITED(status) && WEXITSTATUS(status) != 0)
      {
         cerr << "     exit status " << WEXITSTATUS(status) << endl;
      }
      check((base + ": checks passed (exit 0)").c_str(), WIFEXITED(status) && WEXITSTATUS(status) == 0);
   }
}

// ----- the children

static const uint64_t kCaseMs = 2000;

static int
childResult()
{
   return failures == 0 ? 0 : (failures > 100 ? 100 : failures);
}

static Data
makeOptions(const char* transport, int clientPort, int serverPort)
{
   static int counter = 0;
   Data d;
   d += "OPTIONS sip:server@127.0.0.1:";
   d += Data(serverPort);
   d += " SIP/2.0\r\nVia: SIP/2.0/";
   d += transport;
   d += " 127.0.0.1:";
   d += Data(clientPort);
   d += ";branch=z9hG4bK-nosigpipe-";
   d += Data(++counter);
   d += "\r\nMax-Forwards: 70\r\nTo: <sip:server@127.0.0.1>\r\nFrom: <sip:client@127.0.0.1>;tag=1\r\n"
        "Call-ID: nosigpipe-";
   d += Data(counter);
   d += "@127.0.0.1\r\nCSeq: 1 OPTIONS\r\nContent-Length: 0\r\n\r\n";
   return d;
}

static void
setNonBlocking(int fd)
{
   fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

static int
rawListen(int port)
{
   const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
   int on = 1;
   setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_port = htons((unsigned short)port);
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   if (::bind(fd, (sockaddr*)&addr, sizeof(addr)) != 0 || ::listen(fd, 8) != 0)
   {
      cerr << "     can't listen on " << port << ": " << strerror(errno) << endl;
      ::close(fd);
      return -1;
   }
   setNonBlocking(fd);
   return fd;
}

static int
rawConnect(int port)
{
   const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_port = htons((unsigned short)port);
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   if (::connect(fd, (sockaddr*)&addr, sizeof(addr)) != 0)
   {
      cerr << "     can't connect to " << port << ": " << strerror(errno) << endl;
      ::close(fd);
      return -1;
   }
   setNonBlocking(fd);
   return fd;
}

// The peer resets the connection: close() with a zero linger time sends a RST
static void
resetAndClose(int fd)
{
   struct linger lin;
   lin.l_onoff = 1;
   lin.l_linger = 0;
   setsockopt(fd, SOL_SOCKET, SO_LINGER, &lin, sizeof(lin));
   ::close(fd);
}

// One round of the stack's event loop.  With readsOff the stack only gets to
// write: its read set is cleared, as if it were busy with something else
static void
step(Transport& transport, bool readsOff = false)
{
   FdSet fdset;
   transport.buildFdSet(fdset);
   fdset.selectMilliSeconds(10);
   if (readsOff)
   {
      FD_ZERO(&fdset.read);
   }
   transport.process(fdset);
}

static void
runFor(Transport& transport, uint64_t ms)
{
   const uint64_t deadline = Timer::getTimeMs() + ms;
   while (Timer::getTimeMs() < deadline)
   {
      step(transport);
   }
}

// Runs the transport until a SIP message is in its fifo
static bool
waitForRequest(Transport& transport, Fifo<TransactionMessage>& fifo)
{
   const uint64_t deadline = Timer::getTimeMs() + 5000;
   while (Timer::getTimeMs() < deadline)
   {
      step(transport);
      while (fifo.messageAvailable())
      {
         unique_ptr<TransactionMessage> msg(fifo.getNext());
         if (dynamic_cast<SipMessage*>(msg.get()))
         {
            return true;
         }
      }
   }
   return false;
}

#ifndef USE_SSL
struct ssl_st;
struct ssl_ctx_st;
typedef ssl_st SSL;
typedef ssl_ctx_st SSL_CTX;
#endif

#ifdef USE_SSL
static bool
wantsMore(SSL* ssl, int ret)
{
   const int err = SSL_get_error(ssl, ret);
   return err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE;
}

#endif

// Drives the stack's client, accepts its connection, completes the handshake
// and reads the request.  A plain TCP server when ctx is null
static bool
rawServerReadRequest(Transport& client, int& listenFd, int& fd, SSL_CTX* ctx, SSL*& ssl)
{
   bool handshaken = ctx == nullptr;
   const uint64_t deadline = Timer::getTimeMs() + 5000;
   while (Timer::getTimeMs() < deadline)
   {
      step(client);
      if (fd < 0)
      {
         fd = ::accept(listenFd, nullptr, nullptr);
         if (fd < 0) continue;
         setNonBlocking(fd);
#ifdef USE_SSL
         if (ctx)
         {
            ssl = SSL_new(ctx);
            SSL_set_fd(ssl, fd);
            SSL_set_accept_state(ssl);
         }
#endif
      }
#ifdef USE_SSL
      if (!handshaken)
      {
         const int ret = SSL_accept(ssl);
         if (ret == 1)
         {
            handshaken = true;
         }
         else if (!wantsMore(ssl, ret))
         {
            cerr << "     SSL_accept failed" << endl;
            return false;
         }
      }
#endif
      if (handshaken)
      {
         char buf[4096];
#ifdef USE_SSL
         const int n = ctx ? SSL_read(ssl, buf, sizeof(buf)) : (int)::read(fd, buf, sizeof(buf));
#else
         const int n = (int)::read(fd, buf, sizeof(buf));
#endif
         if (n > 0) return true;
      }
   }
   cerr << "     the raw server didn't get the request" << endl;
   return false;
}

#ifdef USE_SSL

static EVP_PKEY* gCaKey = nullptr;
static X509* gCaCert = nullptr;
static EVP_PKEY* gServerKey = nullptr;   // the stack's server, sigpipe.test
static EVP_PKEY* gClientKey = nullptr;   // the stack's client, client.test
static EVP_PKEY* gRawKey = nullptr;      // the raw TLS server, raw.test
static X509* gRawCert = nullptr;
static Data gCaPem;

static const char* const serverCertFile = "testNoSigpipe_server_cert.pem";
static const char* const serverKeyFile = "testNoSigpipe_server_key.pem";
static const char* const clientCertFile = "testNoSigpipe_client_cert.pem";
static const char* const clientKeyFile = "testNoSigpipe_client_key.pem";

// A raw OpenSSL client connects to the stack's TLS server, which is driven
// meanwhile
static bool
rawTlsClientConnect(Transport& server, int port, int& fd, SSL_CTX* ctx, SSL*& ssl)
{
   fd = rawConnect(port);
   if (fd < 0) return false;
   ssl = SSL_new(ctx);
   SSL_set_fd(ssl, fd);
   SSL_set_connect_state(ssl);
   const uint64_t deadline = Timer::getTimeMs() + 5000;
   while (Timer::getTimeMs() < deadline)
   {
      step(server);
      const int ret = SSL_connect(ssl);
      if (ret == 1) return true;
      if (!wantsMore(ssl, ret))
      {
         cerr << "     SSL_connect failed" << endl;
         return false;
      }
   }
   cerr << "     SSL_connect timed out" << endl;
   return false;
}

static bool
rawTlsWrite(SSL* ssl, const Data& data)
{
   const uint64_t deadline = Timer::getTimeMs() + 2000;
   while (Timer::getTimeMs() < deadline)
   {
      const int ret = SSL_write(ssl, data.data(), (int)data.size());
      if (ret == (int)data.size()) return true;
      if (!wantsMore(ssl, ret)) return false;
   }
   return false;
}

static int
caseA()
{
   Security security;
   security.addRootCertPEM(gCaPem);
   Fifo<TransactionMessage> fifo;
   const int port = resipTestPort(5301);
   TlsTransport server(fifo, port, V4, "127.0.0.1", security, "sigpipe.test",
                       SecurityTypes::DynamicTLS, nullptr, Compression::Disabled, 0,
                       SecurityTypes::None, false, serverCertFile, serverKeyFile);

   SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
   SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);
   int fd = -1;
   SSL* ssl = nullptr;
   bool ok = rawTlsClientConnect(server, port, fd, ctx, ssl);
   check("handshake with the stack's server", ok);
   if (ok)
   {
      ok = rawTlsWrite(ssl, makeOptions("TLS", 5302, port));
      check("request written", ok);
      check("the server received the request (its connection is up)", ok && waitForRequest(server, fifo));
   }
   // No close_notify: just the RST
   SSL_free(ssl);
   if (fd >= 0) resetAndClose(fd);

   // The server reads the reset, deletes the connection, and sends a
   // close_notify on a socket whose peer is gone
   runFor(server, kCaseMs);

   int fd2 = -1;
   SSL* ssl2 = nullptr;
   ok = rawTlsClientConnect(server, port, fd2, ctx, ssl2);
   check("the server still accepts a connection", ok);
   if (ok)
   {
      ok = rawTlsWrite(ssl2, makeOptions("TLS", 5303, port));
      check("the server receives a request on the new connection", ok && waitForRequest(server, fifo));
   }
   SSL_free(ssl2);
   if (fd2 >= 0) ::close(fd2);
   SSL_CTX_free(ctx);
   return childResult();
}

// A raw TLS server the stack's client connects to
struct RawTlsServer
{
   int listenFd = -1;
   int fd = -1;
   SSL_CTX* ctx = nullptr;
   SSL* ssl = nullptr;
};

static bool
rawTlsServerStart(RawTlsServer& s, int port)
{
   s.ctx = SSL_CTX_new(TLS_server_method());
   if (SSL_CTX_use_certificate(s.ctx, gRawCert) != 1 || SSL_CTX_use_PrivateKey(s.ctx, gRawKey) != 1)
   {
      return false;
   }
   s.listenFd = rawListen(port);
   return s.listenFd >= 0;
}

static void
rawTlsServerStop(RawTlsServer& s)
{
   if (s.ssl) SSL_free(s.ssl);
   if (s.fd >= 0) ::close(s.fd);
   if (s.listenFd >= 0) ::close(s.listenFd);
   if (s.ctx) SSL_CTX_free(s.ctx);
}

static unique_ptr<TlsTransport>
makeTlsClient(Security& security, Fifo<TransactionMessage>& fifo, int port)
{
   return unique_ptr<TlsTransport>(new TlsTransport(fifo, port, V4, "127.0.0.1", security, "client.test",
                                                    SecurityTypes::DynamicTLS, nullptr, Compression::Disabled, 0,
                                                    SecurityTypes::None, false, clientCertFile, clientKeyFile));
}

// B: the stack opens a TLS connection and the peer resets it; C: the same,
// and the stack writes after the reset
static int
caseBorC(bool writeAfterReset)
{
   Security security;
   security.addRootCertPEM(gCaPem);
   Fifo<TransactionMessage> fifo;
   const int firstPort = writeAfterReset ? 5306 : 5304;
   const int clientPort = resipTestPort(firstPort);
   const int rawPort = resipTestPort(firstPort + 1);
   unique_ptr<TlsTransport> client = makeTlsClient(security, fifo, clientPort);

   RawTlsServer raw;
   const bool started = rawTlsServerStart(raw, rawPort);
   check("raw TLS server started", started);
   if (started)
   {
      const Tuple dest("127.0.0.1", rawPort, V4, TLS, "raw.test");
      client->send(client->makeSendData(dest, makeOptions("TLS", clientPort, rawPort), "tid1"));
      const bool read = rawServerReadRequest(*client, raw.listenFd, raw.fd, raw.ctx, raw.ssl);
      check("the raw server read the request", read);
      if (read)
      {
         SSL_free(raw.ssl);
         raw.ssl = nullptr;
         resetAndClose(raw.fd);
         raw.fd = -1;
         if (writeAfterReset)
         {
            // The request is queued before the stack notices the reset (a
            // round without reads), so the next round finds a connection
            // with data to write and a reset to read, and the write list
            // comes before the read list
            client->send(client->makeSendData(dest, makeOptions("TLS", clientPort, rawPort), "tid2"));
            step(*client, true);
         }
         runFor(*client, kCaseMs);
      }
   }
   rawTlsServerStop(raw);
   return childResult();
}

static int
caseB()
{
   return caseBorC(false);
}

static int
caseC()
{
   return caseBorC(true);
}

#endif // USE_SSL

// A raw TCP server the stack's client connects to.  resets: RST when it is
// done with the connection, otherwise an orderly close.
// D: the peer resets the connection; E: the peer closes it in order
static int
caseTcp(bool resets)
{
   Fifo<TransactionMessage> fifo;
   const int firstPort = resets ? 5308 : 5310;
   const int clientPort = resipTestPort(firstPort);
   const int rawPort = resipTestPort(firstPort + 1);
   TcpTransport client(fifo, clientPort, V4, "127.0.0.1");

   int listenFd = rawListen(rawPort);
   check("raw TCP server started", listenFd >= 0);
   if (listenFd >= 0)
   {
      const Tuple dest("127.0.0.1", rawPort, V4, TCP);
      client.send(client.makeSendData(dest, makeOptions("TCP", clientPort, rawPort), "tid1"));
      int fd = -1;
      SSL_CTX* noCtx = nullptr;
      SSL* noSsl = nullptr;
      const bool read = rawServerReadRequest(client, listenFd, fd, noCtx, noSsl);
      check("the raw server read the request", read);
      if (read)
      {
         if (resets)
         {
            resetAndClose(fd);
            // Queued before the stack notices the reset: see case C
            client.send(client.makeSendData(dest, makeOptions("TCP", clientPort, rawPort), "tid2"));
            step(client, true);
            runFor(client, kCaseMs);
         }
         else
         {
            // An orderly close: the first write after it goes through and
            // is answered with a RST, the second one finds the connection
            // broken.  The stack's reads are off, or it would read the end
            // of the stream and delete the connection first
            ::close(fd);
            client.send(client.makeSendData(dest, makeOptions("TCP", clientPort, rawPort), "tid2"));
            for (int i = 0; i < 3; ++i)
            {
               step(client, true);
            }
            client.send(client.makeSendData(dest, makeOptions("TCP", clientPort, rawPort), "tid3"));
            for (int i = 0; i < 3; ++i)
            {
               step(client, true);
            }
            runFor(client, 500);
         }
      }
      ::close(listenFd);
   }
   return childResult();
}

static int
caseD()
{
   return caseTcp(true);
}

static int
caseE()
{
   return caseTcp(false);
}

int
main(int, char**)
{
   Log::initialize(Log::Cout, Log::None, "testNoSigpipe");

#ifdef USE_SSL
   gCaKey = TlsTest::makeKey();
   gCaCert = gCaKey ? TlsTest::makeCert(gCaKey, "testNoSigpipe CA", nullptr, nullptr, nullptr) : nullptr;
   gServerKey = TlsTest::makeKey();
   gClientKey = TlsTest::makeKey();
   gRawKey = TlsTest::makeKey();
   X509* serverCert = gCaCert && gServerKey ? TlsTest::makeCert(gServerKey, "sigpipe.test", "DNS:sigpipe.test", gCaCert, gCaKey) : nullptr;
   X509* clientCert = gCaCert && gClientKey ? TlsTest::makeCert(gClientKey, "client.test", "DNS:client.test", gCaCert, gCaKey) : nullptr;
   gRawCert = gCaCert && gRawKey ? TlsTest::makeCert(gRawKey, "raw.test", "DNS:raw.test", gCaCert, gCaKey) : nullptr;
   const bool haveCerts = serverCert && clientCert && gRawCert &&
                          TlsTest::writeCertFile(serverCertFile, serverCert) && TlsTest::writeKeyFile(serverKeyFile, gServerKey) &&
                          TlsTest::writeCertFile(clientCertFile, clientCert) && TlsTest::writeKeyFile(clientKeyFile, gClientKey);
   check("test certificates could be created", haveCerts);
   if (haveCerts)
   {
      gCaPem = TlsTest::toPem(gCaCert);
      runCase("A (TLS, the stack accepted the connection, the peer resets it)", caseA);
      runCase("B (TLS, the stack opened the connection, the peer resets it)", caseB);
      runCase("C (TLS, the stack writes after the peer reset the connection)", caseC);
   }
   X509_free(serverCert);
   X509_free(clientCert);
   remove(serverCertFile);
   remove(serverKeyFile);
   remove(clientCertFile);
   remove(clientKeyFile);
#else
   cerr << "-- no TLS support: only the TCP cases run" << endl;
#endif
   runCase("D (TCP, the stack writes after the peer reset the connection)", caseD);
   runCase("E (TCP, the peer closed the connection and the stack keeps writing)", caseE);

   cerr << (failures == 0 ? "\nall checks passed\n" : "\nFAILURES\n");
   return failures == 0 ? 0 : -1;
}

#endif // WIN32

/* ====================================================================
 *
 * Copyright (c) 2026 alienpenguin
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
