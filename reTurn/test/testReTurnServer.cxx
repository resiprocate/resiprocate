#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#include <asio.hpp>
#ifdef USE_SSL
#include <asio/ssl.hpp>
#include <openssl/ssl.h>
#endif

#include <rutil/Log.hxx>

#include "../ChannelManager.hxx"
#include "../ReTurnConfig.hxx"
#include "../RequestHandler.hxx"
#include "../TcpServer.hxx"
#include "../TurnAllocation.hxx"
#include "../TurnAllocationKey.hxx"
#include "../TurnManager.hxx"
#include "../UdpServer.hxx"
#include "../client/ErrorCode.hxx"
#include "../client/TurnAsyncSocketHandler.hxx"
#include "../client/TurnAsyncTcpSocket.hxx"
#include "../client/TurnAsyncUdpSocket.hxx"
#include "../client/TurnTcpSocket.hxx"
#include "../client/TurnUdpSocket.hxx"
#ifdef USE_SSL
#include "../TlsServer.hxx"
#include "../client/TurnAsyncTlsSocket.hxx"
#include "../client/TurnTlsSocket.hxx"
#include "TlsTestSupport.hxx"
#endif

using namespace reTurn;
using namespace std;

// reTurnServer end to end: its UDP, TCP and TLS servers, RequestHandler and TurnManager run in
// this process, configured from a config file as reTurnServer's main() does, and the sync
// (TurnUdpSocket, TurnTcpSocket, TurnTlsSocket) and async (TurnAsync*Socket) clients do STUN
// binds and TURN allocations with it over each transport, relaying data both ways between the
// client and UDP peers through each allocation.  Over TLS it also checks the server
// certificate's name is checked, that a client that never handshakes is disconnected
// (TlsHandshakeTimeout), and that OpenSSLCTXSetOptions reaches the server's TLS context.

#ifndef USE_SSL
// The checks TlsTestSupport.hxx provides with SSL
namespace TlsTestSupport
{
inline int& failures() { static int count = 0; return count; }
inline void check(const char* what, bool cond)
{
   std::cerr << (cond ? "ok   " : "FAIL ") << what << std::endl;
   if (!cond) ++failures();
}
}
#endif
using namespace TlsTestSupport;

static const char* const caFile = "testReTurnServer_ca.pem";
static const char* const certFile = "testReTurnServer_server.pem";
static const char* const keyFile = "testReTurnServer_server.key";
static const char* const usersFile = "testReTurnServer_users.txt";
static const char* const defaultConfig = "testReTurnServer_default.config";
static const char* const noTls12Config = "testReTurnServer_notls12.config";
// The servers' ports are below the ephemeral ranges (Windows and macOS 49152-, Linux 32768-), so
// no client's connection can be on one of them, open or in TIME_WAIT, when a server binds it; and
// above the ports testRelayPortInUse looks through (20000-29999)
static const unsigned short turnPort = 31478;      // UDP and TCP
static const unsigned short tlsPort = 31349;
static const unsigned short noTls12TurnPort = 31480;
static const unsigned short noTls12TlsPort = 31351;
static const char* const idleConfig = "testReTurnServer_idle.config";
static const unsigned short idleTurnPort = 31482;
static const unsigned short idleTlsPort = 31353;
static const char* const relayPortsConfig = "testReTurnServer_relayports.config";
static const unsigned short relayPortsTurnPort = 31486;
static const unsigned short relayPortsTlsPort = 31357;
static const char* const limitsConfig = "testReTurnServer_limits.config";
static const unsigned short limitsTurnPort = 31484;
static const unsigned short limitsTlsPort = 31355;
static const char* const noLocalPeersConfig = "testReTurnServer_nolocalpeers.config";
static const unsigned short noLocalPeersTurnPort = 31488;
static const unsigned short noLocalPeersTlsPort = 31359;
static const asio::ip::address localhost = asio::ip::make_address("127.0.0.1");

// A local TCP port that's free now, for a client asked to use a given port.  (Not a fixed one: a
// connection from it in an earlier run may still be in TIME_WAIT.)
static unsigned short
freeTcpPort()
{
   asio::io_context io;
   asio::ip::tcp::acceptor acceptor(io, asio::ip::tcp::endpoint(localhost, 0));
   return acceptor.local_endpoint().port();
}

// reTurnServer's UDP, TCP and TLS servers and what's behind them, configured from configFile
class InProcessServer
{
public:
   InProcessServer(const char* configFile)
   {
      char program[] = "testReTurnServer";
      char* argv[] = { program, nullptr };
      mConfig.parseConfig(1, argv, configFile);
      mTurnManager.reset(new TurnManager(*mIo, mConfig));
      mRequestHandler.reset(new RequestHandler(*mTurnManager));
      mUdpServer = std::make_shared<UdpServer>(*mIo, *mRequestHandler, mConfig.mTurnAddress, mConfig.mTurnPort);
      mTcpServer = std::make_shared<TcpServer>(*mIo, *mRequestHandler, mConfig.mTurnAddress, mConfig.mTurnPort);
      mUdpServer->start();
      mTcpServer->start();
#ifdef USE_SSL
      mTlsServer = std::make_shared<TlsServer>(*mIo, *mRequestHandler, mConfig.mTurnAddress, mConfig.mTlsTurnPort);
      mTlsServer->start();
#endif
      mThread = std::thread([this]() { mIo->run(); });
   }

   // As reTurnServer's main(): the io_context goes before the TurnManager and RequestHandler, as
   // its pending handlers keep servers, connections and allocations alive, which use them
   ~InProcessServer()
   {
      mIo->stop();
      mThread.join();
      mUdpServer.reset();
      mTcpServer.reset();
#ifdef USE_SSL
      mTlsServer.reset();
#endif
      mIo.reset();
   }

   // Whether the allocation of the UDP client on clientPort has a permission for address, looked
   // at on the server's thread
   bool hasPermission(unsigned short clientPort, const asio::ip::address& address)
   {
      std::promise<bool> result;
      asio::post(*mIo, [&]()
      {
         TurnAllocation* allocation = mUdpServer->getTurnAllocationManager().findTurnAllocation(
            TurnAllocationKey(StunTuple(StunTuple::UDP, mConfig.mTurnAddress, mConfig.mTurnPort), StunTuple(StunTuple::UDP, localhost, clientPort)));
         result.set_value(allocation && allocation->existsPermission(address));
      });
      return result.get_future().get();
   }

private:
   ReTurnConfig mConfig;
   std::unique_ptr<asio::io_context> mIo{new asio::io_context};
   std::unique_ptr<TurnManager> mTurnManager;
   std::unique_ptr<RequestHandler> mRequestHandler;
   std::shared_ptr<UdpServer> mUdpServer;
   std::shared_ptr<TcpServer> mTcpServer;
#ifdef USE_SSL
   std::shared_ptr<TlsServer> mTlsServer;
#endif
   std::thread mThread;
};

// The peers are on 127.0.0.1, so local peers are allowed unless allowLocalPeers is false
static bool
writeConfig(const char* file, unsigned short port, unsigned short tlsPort, const char* extra, bool allowLocalPeers = true)
{
   std::ofstream config(file);
   config << "TurnAddress = 127.0.0.1\n"
          << "AllowLocalPeers = " << (allowLocalPeers ? "true" : "false") << "\n"
          << "TurnPort = " << port << "\n"
          << "TlsTurnPort = " << tlsPort << "\n"
          << "AuthenticationRealm = reTurn\n"
          << "UserDatabaseFile = " << usersFile << "\n"
          << "TlsServerCertificateFilename = " << certFile << "\n"
          << "TlsServerPrivateKeyFilename = " << keyFile << "\n"
          << "TlsTempDhFilename = " << RETURN_TEST_DH_FILE << "\n"
          << "TlsPrivateKeyPassword =\n"
          << "TlsHandshakeTimeout = 1\n"
          << extra;
   return (bool)config;
}

// A peer on the far side of a relay: a UDP socket on 127.0.0.1
class Peer
{
public:
   Peer() : mSocket(mIo, asio::ip::udp::endpoint(localhost, 0))
   {
      mSocket.non_blocking(true);
   }

   unsigned short port() const { return mSocket.local_endpoint().port(); }

   // What arrives within timeout, and where it came from; empty if nothing does
   std::string receive(asio::ip::udp::endpoint& from, std::chrono::milliseconds timeout = std::chrono::seconds(2))
   {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      char buffer[1500];
      for (;;)
      {
         asio::error_code ec;
         const size_t size = mSocket.receive_from(asio::buffer(buffer), from, 0, ec);
         if (!ec)
         {
            return std::string(buffer, size);
         }
         if (ec != asio::error::would_block || std::chrono::steady_clock::now() >= deadline)
         {
            return std::string();
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
   }

   void sendTo(const std::string& data, const asio::ip::udp::endpoint& to)
   {
      mSocket.send_to(asio::buffer(data), to);
   }

private:
   asio::io_context mIo;
   asio::ip::udp::socket mSocket;
};

// The payloads aren't a multiple of 4 bytes long, so ChannelData isn't on a 4 byte boundary
static const std::string toPeerA = "to peer A";
static const std::string fromPeerA = "from peer A";
static const std::string toPeerB = "to peer B";
static const std::string fromPeerB = "from peer B";
// Sent by a peer straight to a UDP client with an allocation, not through the server.  Its first
// byte (0x31) is neither STUN (0-3) nor TURN ChannelData (64-127).
static const std::string directPayload = "1 not through the server";

// Whether the sync client receives data from the peer on peerPort
static bool
syncReceives(TurnSocket& client, const std::string& expected, unsigned short peerPort)
{
   char buffer[1500];
   unsigned int size = sizeof(buffer);
   asio::ip::address address;
   unsigned short port = 0;
   return !client.receive(buffer, size, 2000, &address, &port) &&
          std::string(buffer, size) == expected && address == localhost && port == peerPort;
}

// Data relayed both ways through the sync client's allocation: over a channel to peer A
// (setActiveDestination binds it, which also gives 127.0.0.1 permission), and in Send and Data
// indications to peer B, which has no channel
static void
testSyncRelay(const std::string& what, TurnSocket& client, bool udp)
{
   Peer peerA;
   Peer peerB;
   const asio::ip::udp::endpoint relay(client.getRelayTuple().getAddress(), client.getRelayTuple().getPort());
   asio::ip::udp::endpoint from;

   check((what + "a channel is bound to peer A").c_str(), !client.setActiveDestination(localhost, peerA.port()));
   check((what + "sends to peer A, over the channel").c_str(), !client.send(toPeerA.data(), (unsigned int)toPeerA.size()));
   check((what + "peer A gets the data, from the relay address").c_str(), peerA.receive(from) == toPeerA && from == relay);
   if (udp)
   {
      // Skipped by the client, which then gets what the server relays.  (The reflexive address is
      // the client's own, as all is on 127.0.0.1.)
      peerA.sendTo(directPayload, asio::ip::udp::endpoint(client.getReflexiveTuple().getAddress(), client.getReflexiveTuple().getPort()));
   }
   peerA.sendTo(fromPeerA, relay);
   check((what + "peer A's answer is relayed to the client, over the channel").c_str(), syncReceives(client, fromPeerA, peerA.port()));

   check((what + "sends to peer B, in a Send indication").c_str(),
         !client.sendTo(localhost, peerB.port(), toPeerB.data(), (unsigned int)toPeerB.size()));
   check((what + "peer B gets the data, from the relay address").c_str(), peerB.receive(from) == toPeerB && from == relay);
   peerB.sendTo(fromPeerB, relay);
   check((what + "peer B's answer is relayed to the client, in a Data indication").c_str(), syncReceives(client, fromPeerB, peerB.port()));

   // Peers' data that arrives while the client waits for a response - here, it arrives just
   // before the refresh is sent - is kept for receive()
   peerA.sendTo(fromPeerA, relay);
   peerB.sendTo(fromPeerB, relay);
   std::this_thread::sleep_for(std::chrono::milliseconds(100));
   check((what + "a refresh succeeds, with peers' data arriving while it waits").c_str(), !client.refreshAllocation());
   check((what + "the peers' data is then received, from the channel and a Data indication").c_str(),
         syncReceives(client, fromPeerA, peerA.port()) && syncReceives(client, fromPeerB, peerB.port()));
}

// The clients start their channel numbers at a random one, which must be in the range the server
// accepts
static void
testChannelNumbers()
{
   bool inRange = true;
   for (int i = 0; i < 1000 && inRange; ++i)
   {
      ChannelManager channelManager;
      const RemotePeer* remotePeer = channelManager.createChannelBinding(StunTuple(StunTuple::UDP, localhost, 1));
      inRange = remotePeer->getChannel() >= MIN_CHANNEL_NUM && remotePeer->getChannel() <= MAX_CHANNEL_NUM;
   }
   check("channel numbers: the first is always in range", inRange);
}

// A STUN bind and a TURN allocation (of a UDP relay, as reflow asks for), with data relayed
// through it, with the sync client
static void
testSyncClient(const std::string& name, TurnSocket& client, const char* host, unsigned short port)
{
   std::string what = "sync " + name + ": ";
   client.setUsernameAndPassword("test", "1234");
   check((what + "connects").c_str(), !client.connect(host, port));
   check((what + "STUN bind").c_str(), !client.bindRequest());
   check((what + "the reflexive address is the client's").c_str(), client.getReflexiveTuple().getAddress() == localhost);
   check((what + "TURN allocation, with long-term credentials").c_str(),
         !client.createAllocation(TurnSocket::UnspecifiedLifetime, TurnSocket::UnspecifiedBandwidth,
                                  StunMessage::PropsNone, TurnSocket::UnspecifiedToken, StunTuple::UDP));
   check((what + "a relay address is allocated").c_str(),
         client.getRelayTuple().getAddress() == localhost && client.getRelayTuple().getPort() != 0);
   testSyncRelay(what, client, name == "UDP");
   check((what + "the allocation is refreshed").c_str(), !client.refreshAllocation());
   check((what + "the allocation is released").c_str(), !client.destroyAllocation());
}

// Collects what the async client reports, and moves it on: bind, allocate, relay data to and
// from peer A then peer B, refresh, release.  The client and the peers run on the test's thread:
// the callbacks are called from io.run_for(), and poll() gives the peers their turn.
class AsyncHandler : public TurnAsyncSocketHandler
{
public:
   std::shared_ptr<TurnAsyncSocket> mSocket;
   // 1 success, -1 failure
   std::atomic<int> mConnected{0};
   std::atomic<int> mBound{0};
   std::atomic<int> mAllocated{0};
   std::atomic<int> mToPeerA{0};
   std::atomic<int> mFromPeerA{0};
   std::atomic<int> mToPeerB{0};
   std::atomic<int> mFromPeerB{0};
   // UDP: peer A also sends straight to the client, not through the server - which the client,
   // having an allocation, mustn't pass on
   bool mSendDirect = false;
   std::atomic<bool> mDirectPassedOn{false};
   std::atomic<int> mRefreshed{0};
   std::atomic<int> mReleased{0};
   StunTuple mReflexive;
   StunTuple mRelay;
   Peer mPeerA;
   Peer mPeerB;

   // All done, or something failed
   bool finished() const
   {
      return mConnected < 0 || mBound < 0 || mAllocated < 0 || mToPeerA < 0 || mFromPeerA < 0 ||
             mToPeerB < 0 || mFromPeerB < 0 || mRefreshed < 0 || mReleased != 0;
   }

   // Each peer answers what the client sends it through the relay
   void poll()
   {
      pollPeer(mPeerA, mToPeerA, toPeerA, fromPeerA);
      pollPeer(mPeerB, mToPeerB, toPeerB, fromPeerB);
   }

   void onConnectSuccess(unsigned int, const asio::ip::address&, unsigned short) override
   {
      mConnected = 1;
      mSocket->bindRequest();
   }
   void onConnectFailure(unsigned int, const asio::error_code&) override { mConnected = -1; }
   void onSharedSecretSuccess(unsigned int, const char*, unsigned int, const char*, unsigned int) override {}
   void onSharedSecretFailure(unsigned int, const asio::error_code&) override {}
   void onBindSuccess(unsigned int, const StunTuple& reflexiveTuple, const StunTuple&) override
   {
      mReflexive = reflexiveTuple;
      mBound = 1;
      mSocket->createAllocation(TurnAsyncSocket::UnspecifiedLifetime, TurnAsyncSocket::UnspecifiedBandwidth,
                                StunMessage::PropsNone, TurnAsyncSocket::UnspecifiedToken, StunTuple::UDP);
   }
   void onBindFailure(unsigned int, const asio::error_code&, const StunTuple&) override { mBound = -1; }
   void onAllocationSuccess(unsigned int, const StunTuple&, const StunTuple& relayTuple, unsigned int, unsigned int, uint64_t) override
   {
      mRelay = relayTuple;
      mAllocated = 1;
      // Binds a channel to peer A, which also gives 127.0.0.1 permission
      if (mSendDirect)
      {
         // The reflexive address is the client's own, as all is on 127.0.0.1
         mPeerA.sendTo(directPayload, asio::ip::udp::endpoint(mReflexive.getAddress(), mReflexive.getPort()));
      }
      mSocket->setActiveDestination(localhost, mPeerA.port());
   }
   void onAllocationFailure(unsigned int, const asio::error_code&) override { mAllocated = -1; }
   // A refresh reports the lifetime granted; releasing the allocation is a refresh to 0
   void onRefreshSuccess(unsigned int, unsigned int lifetimeSecs) override
   {
      if (lifetimeSecs > 0)
      {
         mRefreshed = 1;
         mSocket->destroyAllocation();
      }
      else
      {
         mReleased = 1;
      }
   }
   void onRefreshFailure(unsigned int, const asio::error_code&) override
   {
      if (mRefreshed == 1) mReleased = -1; else mRefreshed = -1;
   }
   // Over UDP this goes in a Send indication, as the channel bind isn't answered yet; over TCP
   // and TLS the channel is used straight away
   void onSetActiveDestinationSuccess(unsigned int) override { mSocket->send(toPeerA.data(), toPeerA.size()); }
   void onSetActiveDestinationFailure(unsigned int, const asio::error_code&) override { mToPeerA = -1; }
   void onClearActiveDestinationSuccess(unsigned int) override {}
   void onClearActiveDestinationFailure(unsigned int, const asio::error_code&) override {}
   void onChannelBindRequestSent(unsigned int, unsigned short) override {}
   void onChannelBindSuccess(unsigned int, unsigned short) override {}
   // Peer A's channel is bound first, then peer B's
   void onChannelBindFailure(unsigned int, const asio::error_code&) override { (mToPeerA == 0 ? mToPeerA : mToPeerB) = -1; }
   // A peer's answer, relayed by the server: from peer A, send to peer B (sendTo binds it a
   // channel too); from peer B, refresh the allocation
   void onReceiveSuccess(unsigned int, const asio::ip::address& address, unsigned short port, const std::shared_ptr<DataBuffer>& data) override
   {
      const std::string received(data->data(), data->size());
      if (received == directPayload)
      {
         mDirectPassedOn = true;
         return;
      }
      if (address == localhost && port == mPeerA.port() && mFromPeerA == 0)
      {
         mFromPeerA = received == fromPeerA ? 1 : -1;
         mSocket->sendTo(localhost, mPeerB.port(), toPeerB.data(), toPeerB.size());
      }
      else if (address == localhost && port == mPeerB.port() && mFromPeerB == 0)
      {
         mFromPeerB = received == fromPeerB ? 1 : -1;
         mSocket->refreshAllocation(600);
      }
   }
   void onReceiveFailure(unsigned int, const asio::error_code&) override {}
   void onSendSuccess(unsigned int) override {}
   void onSendFailure(unsigned int, const asio::error_code&) override {}
   void onIncomingBindRequestProcessed(unsigned int, const StunTuple&) override {}

private:
   // When the client's data reaches peer from the relay address, the peer answers
   void pollPeer(Peer& peer, std::atomic<int>& reached, const std::string& expected, const std::string& answer)
   {
      asio::ip::udp::endpoint from;
      const std::string received = reached == 0 ? peer.receive(from, std::chrono::milliseconds(0)) : std::string();
      if (!received.empty())
      {
         const asio::ip::udp::endpoint relay(mRelay.getAddress(), mRelay.getPort());
         reached = received == expected && from == relay ? 1 : -1;
         peer.sendTo(answer, relay);
      }
   }
};

typedef std::function<std::shared_ptr<TurnAsyncSocket>(asio::io_context&, AsyncHandler&)> AsyncSocketFactory;

// Runs an async client, made by makeSocket(io, handler), from connecting until handler has
// finished.  The socket is used through TurnAsyncSocket, as reflow's Flow does (the TCP and TLS
// ones also inherit connect() and close() from their AsyncSocketBase).
static void
runAsyncClient(AsyncHandler& handler, const char* host, unsigned short port, const char* password,
               const AsyncSocketFactory& makeSocket)
{
   asio::io_context io;
   std::shared_ptr<TurnAsyncSocket> socket = makeSocket(io, handler);
   handler.mSocket = socket;
   socket->setUsernameAndPassword("test", password);
   socket->connect(host, port);

   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
   while (!handler.finished() && std::chrono::steady_clock::now() < deadline)
   {
      io.run_for(std::chrono::milliseconds(10));
      handler.poll();
   }

   socket->disableTurnAsyncHandler();
   socket->close();
   handler.mSocket.reset();
   socket.reset();
   io.run_for(std::chrono::milliseconds(100));
}

// A STUN bind and a TURN allocation (of a UDP relay, as reflow asks for), with data relayed
// through it, refreshed and released, with the async client
static void
testAsyncClient(const std::string& name, const char* host, unsigned short port, const AsyncSocketFactory& makeSocket)
{
   std::string what = "async " + name + ": ";
   AsyncHandler handler;
   handler.mSendDirect = name == "UDP";
   runAsyncClient(handler, host, port, "1234", makeSocket);
   check((what + "connects").c_str(), handler.mConnected == 1);
   check((what + "STUN bind").c_str(), handler.mBound == 1 && handler.mReflexive.getAddress() == localhost);
   check((what + "TURN allocation, with long-term credentials").c_str(),
         handler.mAllocated == 1 && handler.mRelay.getAddress() == localhost && handler.mRelay.getPort() != 0);
   check((what + "peer A gets data from the client, from the relay address").c_str(), handler.mToPeerA == 1);
   check((what + "peer A's answer is relayed to the client").c_str(), handler.mFromPeerA == 1);
   check((what + "peer B gets data from the client, from the relay address").c_str(), handler.mToPeerB == 1);
   check((what + "peer B's answer is relayed to the client").c_str(), handler.mFromPeerB == 1);
   if (handler.mSendDirect)
   {
      check((what + "with an allocation, data sent straight to the client, not through the server, isn't passed on").c_str(),
            !handler.mDirectPassedOn);
   }
   check((what + "the allocation is refreshed").c_str(), handler.mRefreshed == 1);
   check((what + "the allocation is released").c_str(), handler.mReleased == 1);
}

// With the wrong password: the STUN bind needs no credentials, the allocation is refused
static void
testAsyncWrongPassword(const std::string& name, const char* host, unsigned short port, const AsyncSocketFactory& makeSocket)
{
   std::string what = "async " + name + ", wrong password: ";
   AsyncHandler handler;
   runAsyncClient(handler, host, port, "wrong", makeSocket);
   check((what + "connects and binds").c_str(), handler.mConnected == 1 && handler.mBound == 1);
   check((what + "the allocation is refused").c_str(), handler.mAllocated == -1);
}

// Collects what an async client used as a plain socket - no allocation - passes on
class BareHandler : public TurnAsyncSocketHandler
{
public:
   std::atomic<bool> mConnected{false};
   std::mutex mMutex;
   std::vector<std::string> mReceived;

   void onConnectSuccess(unsigned int, const asio::ip::address&, unsigned short) override { mConnected = true; }
   void onConnectFailure(unsigned int, const asio::error_code&) override {}
   void onSharedSecretSuccess(unsigned int, const char*, unsigned int, const char*, unsigned int) override {}
   void onSharedSecretFailure(unsigned int, const asio::error_code&) override {}
   void onBindSuccess(unsigned int, const StunTuple&, const StunTuple&) override {}
   void onBindFailure(unsigned int, const asio::error_code&, const StunTuple&) override {}
   void onAllocationSuccess(unsigned int, const StunTuple&, const StunTuple&, unsigned int, unsigned int, uint64_t) override {}
   void onAllocationFailure(unsigned int, const asio::error_code&) override {}
   void onRefreshSuccess(unsigned int, unsigned int) override {}
   void onRefreshFailure(unsigned int, const asio::error_code&) override {}
   void onSetActiveDestinationSuccess(unsigned int) override {}
   void onSetActiveDestinationFailure(unsigned int, const asio::error_code&) override {}
   void onClearActiveDestinationSuccess(unsigned int) override {}
   void onClearActiveDestinationFailure(unsigned int, const asio::error_code&) override {}
   void onChannelBindRequestSent(unsigned int, unsigned short) override {}
   void onChannelBindSuccess(unsigned int, unsigned short) override {}
   void onChannelBindFailure(unsigned int, const asio::error_code&) override {}
   void onReceiveSuccess(unsigned int, const asio::ip::address&, unsigned short, const std::shared_ptr<DataBuffer>& data) override
   {
      std::lock_guard<std::mutex> lock(mMutex);
      mReceived.push_back(std::string(data->data(), data->size()));
   }
   void onReceiveFailure(unsigned int, const asio::error_code&) override {}
   void onSendSuccess(unsigned int) override {}
   void onSendFailure(unsigned int, const asio::error_code&) override {}
   void onIncomingBindRequestProcessed(unsigned int, const StunTuple&) override {}
};

// An async client without an allocation is a plain socket (as reflow's flows use it without TURN):
// whatever a peer sends it is passed on as it is - by its first byte (RFC 7983), something that
// isn't valid STUN (0-3), DTLS (20-63), what would be TURN ChannelData with an allocation
// (64-127), RTP (128-191), and the rest
static void
testAsyncPlainSocket()
{
   asio::io_context io;
   BareHandler handler;
   Peer peer;
   std::shared_ptr<TurnAsyncSocket> socket(std::make_shared<TurnAsyncUdpSocket>(io, &handler, localhost, 0));
   socket->connect("127.0.0.1", peer.port());
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
   while (!handler.mConnected && std::chrono::steady_clock::now() < deadline)
   {
      io.run_for(std::chrono::milliseconds(10));
   }

   // The peer learns the client's address from what it sends
   const std::string hello = "hello";
   socket->send(hello.data(), hello.size());
   asio::ip::udp::endpoint client;
   std::string received;
   for (int i = 0; i < 200 && received.empty(); ++i)
   {
      io.run_for(std::chrono::milliseconds(10));
      received = peer.receive(client, std::chrono::milliseconds(0));
   }
   check("async plain socket: sends to the peer as it is, without TURN framing", received == hello);

   std::vector<std::string> sent;
   for (unsigned char firstByte : { 0x00, 0x02, 0x10, 0x16, 0x3F, 0x40, 0x7F, 0x80, 0xBF, 0xC0, 0xFF })
   {
      sent.push_back(std::string(1, (char)firstByte) + " plain socket data");
      peer.sendTo(sent.back(), client);
   }
   for (int i = 0; i < 300; ++i)
   {
      io.run_for(std::chrono::milliseconds(10));
      std::lock_guard<std::mutex> lock(handler.mMutex);
      if (handler.mReceived.size() >= sent.size()) break;
   }
   {
      std::lock_guard<std::mutex> lock(handler.mMutex);
      check("async plain socket: whatever the peer sends is passed on as it is, whatever its first byte",
            handler.mReceived == sent);
   }

   socket->disableTurnAsyncHandler();
   socket->close();
   socket.reset();
   io.run_for(std::chrono::milliseconds(100));
}

static void
testUdpAndTcp()
{
   cerr << "-- UDP" << endl;
   testAsyncPlainSocket();
   {
      TurnUdpSocket client(localhost, 0);
      testSyncClient("UDP", client, "127.0.0.1", turnPort);
   }
   AsyncSocketFactory asyncUdp = [](asio::io_context& io, AsyncHandler& handler)
   {
      return std::shared_ptr<TurnAsyncSocket>(std::make_shared<TurnAsyncUdpSocket>(io, &handler, localhost, 0));
   };
   testAsyncClient("UDP", "127.0.0.1", turnPort, asyncUdp);
   testAsyncWrongPassword("UDP", "127.0.0.1", turnPort, asyncUdp);

   cerr << "-- TCP" << endl;
   {
      TurnTcpSocket client(localhost, 0);
      testSyncClient("TCP", client, "127.0.0.1", turnPort);
   }
   AsyncSocketFactory asyncTcp = [](asio::io_context& io, AsyncHandler& handler)
   {
      return std::shared_ptr<TurnAsyncSocket>(std::make_shared<TurnAsyncTcpSocket>(io, &handler, localhost, 0));
   };
   testAsyncClient("TCP", "127.0.0.1", turnPort, asyncTcp);
   testAsyncWrongPassword("TCP", "127.0.0.1", turnPort, asyncTcp);
   {
      TurnTcpSocket client(localhost, 0);
      client.setUsernameAndPassword("test", "wrong");
      check("sync TCP, wrong password: connects", !client.connect("127.0.0.1", turnPort));
      check("sync TCP, wrong password: the allocation is refused",
            (bool)client.createAllocation(TurnSocket::UnspecifiedLifetime, TurnSocket::UnspecifiedBandwidth,
                                          StunMessage::PropsNone, TurnSocket::UnspecifiedToken, StunTuple::UDP));
   }
   {
      // The reflexive address is where the server sees the client's connection come from
      const unsigned short clientTcpPort = freeTcpPort();
      TurnTcpSocket client(localhost, clientTcpPort);
      check("sync TCP: connects from the local port asked for",
            !client.connect("127.0.0.1", turnPort) && !client.bindRequest() &&
            client.getReflexiveTuple().getPort() == clientTcpPort);
   }
   {
      const unsigned short clientTcpPort = freeTcpPort();
      AsyncHandler handler;
      runAsyncClient(handler, "127.0.0.1", turnPort, "1234", [clientTcpPort](asio::io_context& io, AsyncHandler& handler)
      {
         return std::shared_ptr<TurnAsyncSocket>(std::make_shared<TurnAsyncTcpSocket>(io, &handler, localhost, clientTcpPort));
      });
      check("async TCP: connects from the local port asked for",
            handler.mBound == 1 && handler.mReflexive.getPort() == clientTcpPort);
   }
}

#ifdef USE_SSL

static void
testTls()
{
   cerr << "-- TLS" << endl;
   {
      // Checking the server certificate is for the name connected to
      TurnTlsSocket client(true, localhost, 0, caFile);
      testSyncClient("TLS", client, "localhost", tlsPort);
   }
   {
      TurnTlsSocket client(true, localhost, 0, caFile);
      check("sync TLS: connecting to 127.0.0.1 fails - the certificate is only for localhost",
            (bool)client.connect("127.0.0.1", tlsPort));
      // As connect() does for the next address a name resolves to, after a failed handshake
      check("sync TLS: after a failed handshake, connecting again works",
            !client.connect("localhost", tlsPort) && !client.bindRequest());
   }
   {
      const unsigned short clientTlsPort = freeTcpPort();
      TurnTlsSocket client(true, localhost, clientTlsPort, caFile);
      check("sync TLS: connects from the local port asked for",
            !client.connect("localhost", tlsPort) && !client.bindRequest() &&
            client.getReflexiveTuple().getPort() == clientTlsPort);
   }

   asio::ssl::context sslContext(asio::ssl::context::tls_client);
   sslContext.set_verify_mode(asio::ssl::context::verify_peer | asio::ssl::context::verify_fail_if_no_peer_cert);
   sslContext.load_verify_file(caFile);
   AsyncSocketFactory asyncTls = [&sslContext](asio::io_context& io, AsyncHandler& handler)
   {
      // Checking the server certificate is for the name connected to
      return std::shared_ptr<TurnAsyncSocket>(std::make_shared<TurnAsyncTlsSocket>(io, sslContext, true, &handler, localhost, 0));
   };
   testAsyncClient("TLS", "localhost", tlsPort, asyncTls);
   testAsyncWrongPassword("TLS", "localhost", tlsPort, asyncTls);
   {
      AsyncHandler handler;
      runAsyncClient(handler, "127.0.0.1", tlsPort, "1234", asyncTls);
      check("async TLS: connecting to 127.0.0.1 fails - the certificate is only for localhost", handler.mConnected == -1);
   }
   {
      const unsigned short clientTlsPort = freeTcpPort();
      AsyncHandler handler;
      runAsyncClient(handler, "localhost", tlsPort, "1234", [&sslContext, clientTlsPort](asio::io_context& io, AsyncHandler& handler)
      {
         return std::shared_ptr<TurnAsyncSocket>(std::make_shared<TurnAsyncTlsSocket>(io, sslContext, true, &handler, localhost, clientTlsPort));
      });
      check("async TLS: connects from the local port asked for",
            handler.mBound == 1 && handler.mReflexive.getPort() == clientTlsPort);
   }

   cerr << "-- TLS: a client that never handshakes" << endl;
   {
      asio::io_context io;
      asio::ip::tcp::socket socket(io);
      socket.connect(asio::ip::tcp::endpoint(localhost, tlsPort));
      const auto start = std::chrono::steady_clock::now();
      char buffer[16];
      asio::error_code ec;
      socket.read_some(asio::buffer(buffer), ec);  // returns when the server closes the connection
      const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      check("TLS timeout: the server closes the connection", (bool)ec);
      check("TLS timeout: after TlsHandshakeTimeout (1 second)", seconds > 0.8 && seconds < 4);
   }
}

// Whether a client limited to maxVersion completes a TLS handshake with the server on port
static bool
handshakes(unsigned short port, int maxVersion)
{
   asio::io_context io;
   asio::ssl::context context(asio::ssl::context::tls_client);
   SSL_CTX_set_max_proto_version(context.native_handle(), maxVersion);
   asio::ssl::stream<asio::ip::tcp::socket> stream(io, context);
   asio::error_code ec;
   stream.lowest_layer().connect(asio::ip::tcp::endpoint(localhost, port), ec);
   if (!ec)
   {
      stream.handshake(asio::ssl::stream_base::client, ec);
   }
   return !ec;
}

static bool
writeCertificates()
{
   EVP_PKEY* caKey = makeKey();
   X509* caCert = caKey ? makeCert(caKey, "testReTurnServer CA", nullptr, nullptr, nullptr) : nullptr;
   EVP_PKEY* serverKey = makeKey();
   X509* serverCert = serverKey && caCert ? makeCert(serverKey, "localhost", "DNS:localhost", caCert, caKey) : nullptr;
   bool ok = serverCert && writePem(caFile, caCert, nullptr) &&
             writePem(certFile, serverCert, nullptr) && writePem(keyFile, nullptr, serverKey);
   X509_free(serverCert);
   EVP_PKEY_free(serverKey);
   X509_free(caCert);
   EVP_PKEY_free(caKey);
   return ok;
}

#endif // USE_SSL

// Seconds until the server closes socket (anything it sends is read and ignored), or -1 if it's
// still open after maxSeconds
static double
secondsUntilClosed(asio::ip::tcp::socket& socket, double maxSeconds)
{
   socket.non_blocking(true);
   const auto start = std::chrono::steady_clock::now();
   for (;;)
   {
      char buffer[1024];
      asio::error_code ec;
      socket.read_some(asio::buffer(buffer), ec);
      const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
      if (ec && ec != asio::error::would_block)
      {
         return seconds;
      }
      if (seconds > maxSeconds)
      {
         return -1;
      }
      if (ec)
      {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }
}

#ifdef USE_SSL
// A TLS connection to the server on port, once its handshake is done (the server's certificate
// isn't checked): ec is the outcome
struct TlsClientConnection
{
   TlsClientConnection(asio::io_context& io, unsigned short port) :
      context(asio::ssl::context::tls_client),
      stream(io, context)
   {
      stream.lowest_layer().connect(asio::ip::tcp::endpoint(localhost, port), ec);
      if (!ec)
      {
         stream.handshake(asio::ssl::stream_base::client, ec);
      }
   }
   asio::ssl::context context;
   asio::ssl::stream<asio::ip::tcp::socket> stream;
   asio::error_code ec;
};
#endif

// TcpConnectionIdleTimeout (1 second here): a TCP or TLS connection that receives nothing while it
// carries no allocation is closed
static void
testIdleTimeout()
{
   cerr << "-- TcpConnectionIdleTimeout" << endl;
   asio::io_context io;
   {
      asio::ip::tcp::socket socket(io);
      socket.connect(asio::ip::tcp::endpoint(localhost, idleTurnPort));
      const double seconds = secondsUntilClosed(socket, 4);
      check("idle: a TCP connection that sends nothing is closed after the timeout", seconds > 0.8 && seconds < 3);
   }
#ifdef USE_SSL
   {
      TlsClientConnection tls(io, idleTlsPort);
      check("idle: a TLS connection completes its handshake", !tls.ec);
      const double seconds = secondsUntilClosed(tls.stream.next_layer(), 4);
      check("idle: a TLS connection that sends nothing after its handshake is closed after the timeout", seconds > 0.8 && seconds < 3);
   }
#endif
   {
      TurnTcpSocket client(localhost, 0);
      client.setUsernameAndPassword("test", "1234");
      check("idle: STUN bind", !client.connect("127.0.0.1", idleTurnPort) && !client.bindRequest());
      std::this_thread::sleep_for(std::chrono::seconds(2));
      check("idle: a connection gone quiet since a STUN bind is closed", (bool)client.bindRequest());
   }
   {
      TurnTcpSocket client(localhost, 0);
      client.setUsernameAndPassword("test", "1234");
      check("idle: TURN allocation",
            !client.connect("127.0.0.1", idleTurnPort) &&
            !client.createAllocation(TurnSocket::UnspecifiedLifetime, TurnSocket::UnspecifiedBandwidth,
                                     StunMessage::PropsNone, TurnSocket::UnspecifiedToken, StunTuple::UDP));
      std::this_thread::sleep_for(std::chrono::seconds(2));
      check("idle: a quiet connection carrying an allocation is kept open", !client.refreshAllocation());
      check("idle: the allocation is released", !client.destroyAllocation());
      std::this_thread::sleep_for(std::chrono::seconds(2));
      check("idle: once its allocation is gone, the quiet connection is closed", (bool)client.bindRequest());
   }
}

// Connects client to the server on port and allocates (a UDP relay), as user test
static asio::error_code
allocateOn(TurnSocket& client, unsigned short port)
{
   client.setUsernameAndPassword("test", "1234");
   asio::error_code ec = client.connect("127.0.0.1", port);
   if (!ec)
   {
      ec = client.createAllocation(TurnSocket::UnspecifiedLifetime, TurnSocket::UnspecifiedBandwidth,
                                   StunMessage::PropsNone, TurnSocket::UnspecifiedToken, StunTuple::UDP);
   }
   return ec;
}

// MaxTcpConnectionsPerIp (4 here), counting TCP and TLS connections together, and
// MaxAllocationsPerUser (2 here), counting allocations over all transports
static void
testLimits()
{
   cerr << "-- MaxTcpConnectionsPerIp" << endl;
   {
      asio::io_context io;
      asio::ip::tcp::socket tcp1(io);
      asio::ip::tcp::socket tcp2(io);
      tcp1.connect(asio::ip::tcp::endpoint(localhost, limitsTurnPort));
      tcp2.connect(asio::ip::tcp::endpoint(localhost, limitsTurnPort));
#ifdef USE_SSL
      TlsClientConnection tls1(io, limitsTlsPort);
      TlsClientConnection tls2(io, limitsTlsPort);
      check("connections: TLS connections are accepted alongside TCP ones, up to the limit", !tls1.ec && !tls2.ec);
#else
      asio::ip::tcp::socket tcp3(io);
      asio::ip::tcp::socket tcp4(io);
      tcp3.connect(asio::ip::tcp::endpoint(localhost, limitsTurnPort));
      tcp4.connect(asio::ip::tcp::endpoint(localhost, limitsTurnPort));
#endif
      check("connections: up to the limit, they stay open", secondsUntilClosed(tcp1, 0.3) < 0);

      asio::ip::tcp::socket overTcp(io);
      overTcp.connect(asio::ip::tcp::endpoint(localhost, limitsTurnPort));
      const double tcpSeconds = secondsUntilClosed(overTcp, 2);
      check("connections: one more TCP connection is closed at once", tcpSeconds >= 0 && tcpSeconds < 0.5);
#ifdef USE_SSL
      asio::ip::tcp::socket overTls(io);
      overTls.connect(asio::ip::tcp::endpoint(localhost, limitsTlsPort));
      const double tlsSeconds = secondsUntilClosed(overTls, 2);
      check("connections: so is one more TLS connection - the limit counts both", tlsSeconds >= 0 && tlsSeconds < 0.5);
#endif

      tcp2.close();
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      asio::ip::tcp::socket again(io);
      again.connect(asio::ip::tcp::endpoint(localhost, limitsTurnPort));
      check("connections: once one is closed, a new one is accepted", secondsUntilClosed(again, 0.3) < 0);
   }

   cerr << "-- MaxAllocationsPerUser" << endl;
   {
      auto allocate = [](TurnSocket& client) { return allocateOn(client, limitsTurnPort); };
      TurnUdpSocket first(localhost, 0);
      TurnUdpSocket second(localhost, 0);
      TurnUdpSocket third(localhost, 0);
      TurnTcpSocket overTcp(localhost, 0);
      check("allocations: a user's allocations are accepted up to the limit", !allocate(first) && !allocate(second));
      check("allocations: one more is refused with 486 (Allocation Quota Reached)", allocate(third).value() == 486);
      check("allocations: over TCP too - the limit counts all transports", allocate(overTcp).value() == 486);
      check("allocations: once one is released, another is accepted",
            !first.destroyAllocation() &&
            !third.createAllocation(TurnSocket::UnspecifiedLifetime, TurnSocket::UnspecifiedBandwidth,
                                    StunMessage::PropsNone, TurnSocket::UnspecifiedToken, StunTuple::UDP));
   }
}

// Allocates over UDP and over TCP, leaving the allocations - and the TCP connection - for the
// server to have when it's stopped
static void
testStopWithAllocations(std::unique_ptr<TurnUdpSocket>& udp, std::unique_ptr<TurnTcpSocket>& tcp)
{
   cerr << "-- stopping the server with allocations" << endl;
   udp.reset(new TurnUdpSocket(localhost, 0));
   tcp.reset(new TurnTcpSocket(localhost, 0));
   check("stop: allocations over UDP and TCP", !allocateOn(*udp, limitsTurnPort) && !allocateOn(*tcp, limitsTurnPort));
}

// A UDP socket bound to 127.0.0.1:port, plainly - as another program's might be - or, with reuse,
// setting SO_REUSEADDR as a socket that means to share a port, or take it over, would
static void
bindUdp(asio::ip::udp::socket& socket, unsigned short port, asio::error_code& ec, bool reuse = false)
{
   socket.open(asio::ip::udp::v4(), ec);
   if (!ec && reuse)
   {
      socket.set_option(asio::ip::udp::socket::reuse_address(true), ec);
   }
   if (!ec)
   {
      socket.bind(asio::ip::udp::endpoint(localhost, port), ec);
   }
}

// A relay port that can't be bound (here, as another socket holds it) is skipped for the next
// one; once every port in the range has been tried, the allocation is refused with 508.  Relay
// sockets neither share a port nor (on Windows) bind over one another socket has, and another
// socket can't bind over theirs.
static void
testRelayPortInUse()
{
   cerr << "-- relay ports that can't be bound" << endl;
   // Hold an even port P, with P + 1 free: the server's relay ports are just P and P + 1.  They're
   // below the ephemeral ranges (Windows 49152-, Linux 32768-), so the OS doesn't give P + 1 to the
   // test's clients meanwhile.
   asio::io_context io;
   std::unique_ptr<asio::ip::udp::socket> holder;
   unsigned short held = 0;
   for (unsigned short port = 20000; port < 30000 && held == 0; port += 2)
   {
      std::unique_ptr<asio::ip::udp::socket> socket(new asio::ip::udp::socket(io));
      asio::error_code ec;
      bindUdp(*socket, port, ec);
      if (!ec)
      {
         asio::ip::udp::socket next(io);
         bindUdp(next, port + 1, ec);
         if (!ec)
         {
            held = port;
            holder = std::move(socket);
         }
      }
   }
   check("relay ports: an even port is held, with the next one free", held != 0);
   if (held == 0)
   {
      return;
   }

   const std::string range = "AllocationPortRangeMin = " + std::to_string(held) + "\nAllocationPortRangeMax = " + std::to_string(held + 1) + "\n";
   check("relay ports: config written", writeConfig(relayPortsConfig, relayPortsTurnPort, relayPortsTlsPort, range.c_str()));
   InProcessServer server(relayPortsConfig);
   TurnUdpSocket first(localhost, 0);
   check("relay ports: the held port is skipped, and the next one relays",
         !allocateOn(first, relayPortsTurnPort) && first.getRelayTuple().getPort() == held + 1);
   {
      asio::ip::udp::socket intruder(io);
      asio::error_code ec;
      bindUdp(intruder, held + 1, ec, true);
      check("relay ports: another socket can't bind over the relay's port, even setting SO_REUSEADDR", (bool)ec);
   }
   TurnUdpSocket second(localhost, 0);
   check("relay ports: with every port in the range tried, an allocation is refused with 508 (Insufficient Port Capacity)",
         allocateOn(second, relayPortsTurnPort).value() == 508);
   first.destroyAllocation();
}

// Sends request from client's socket to the server on port, and returns the error code of the
// response: 0 for a success response, -1 for none.  With a key, the request carries user test's
// credentials, with the realm and nonce from the server's last error response.
static int
rawRequest(Peer& client, unsigned short port, StunMessage& request, const resip::Data& key, resip::Data& realm, resip::Data& nonce)
{
   if (!key.empty())
   {
      request.mHasMessageIntegrity = true;
      request.mHmacKey = key;
      request.setUsername("test");
      request.setRealm(realm.c_str());
      request.setNonce(nonce.c_str());
   }
   char buffer[1500];
   const unsigned int size = request.stunEncodeMessage(buffer, sizeof(buffer));
   client.sendTo(std::string(buffer, size), asio::ip::udp::endpoint(localhost, port));
   asio::ip::udp::endpoint from;
   std::string received = client.receive(from);
   if (received.empty())
   {
      return -1;
   }
   StunMessage response(StunTuple(StunTuple::UDP, localhost, client.port()), StunTuple(StunTuple::UDP, localhost, port),
                        &received[0], (unsigned int)received.size());
   if (!response.isValid())
   {
      return -1;
   }
   if (response.mHasRealm)
   {
      realm = *response.mRealm;
   }
   if (response.mHasNonce)
   {
      nonce = *response.mNonce;
   }
   return response.mHasErrorCode ? response.mErrorCode.errorClass * 100 + response.mErrorCode.number : 0;
}

// This host's address on its route to outside (a TEST-NET address, to which nothing is sent), or
// the unspecified address if it has no such route
static asio::ip::address
ownAddressTowards(const char* outside)
{
   asio::io_context io;
   asio::ip::udp::socket socket(io);
   const asio::ip::udp::endpoint to(asio::ip::make_address(outside), 9);
   asio::error_code ec;
   socket.open(to.protocol(), ec);
   if (!ec)
   {
      socket.connect(to, ec);
   }
   asio::ip::address address;
   if (!ec)
   {
      address = socket.local_endpoint(ec).address();
   }
   return ec || address.is_loopback() ? asio::ip::address() : address;
}

// PeerAddressList, which AllowedPeerAddresses and DeniedPeerAddresses are read into, and how
// they're read
static void
testPeerAddressList()
{
   cerr << "-- peer address lists" << endl;
   const auto in = [](std::initializer_list<const char*> entries, const char* address)
   {
      PeerAddressList list;
      for (const char* entry : entries)
      {
         list.add(entry);
      }
      return list.contains(asio::ip::make_address(address));
   };
   const auto refused = [](const char* entry)
   {
      try
      {
         PeerAddressList().add(entry);
         return false;
      }
      catch (const std::invalid_argument&)
      {
         return true;
      }
   };
   check("peer address list: an address in an IPv4 range", in({ "10.0.0.0/8" }, "10.255.1.2"));
   check("peer address list: an address outside it", !in({ "10.0.0.0/8" }, "11.0.0.1"));
   check("peer address list: a single IPv4 address", in({ "192.0.2.5" }, "192.0.2.5") && !in({ "192.0.2.5" }, "192.0.2.6"));
   check("peer address list: a range given with host bits", in({ "192.0.2.77/24" }, "192.0.2.1"));
   check("peer address list: /0", in({ "0.0.0.0/0" }, "203.0.113.9"));
   check("peer address list: an address in an IPv6 range", in({ "fc00::/7" }, "fd12::1"));
   check("peer address list: a single IPv6 address", in({ "2001:db8::5" }, "2001:db8::5") && !in({ "2001:db8::5" }, "2001:db8::6"));
   check("peer address list: an IPv4 address isn't in an IPv6 range", !in({ "::/0" }, "192.0.2.1"));
   check("peer address list: nor an IPv6 address in an IPv4 range", !in({ "0.0.0.0/0" }, "2001:db8::1"));
   check("peer address list: several ranges", in({ "10.0.0.0/8", "fc00::/7", "192.0.2.0/24" }, "192.0.2.200"));
   for (const char* entry : { "", "10.0.0.0/", "10.0.0.0/33", "fc00::/129", "10.0.0.0/8x", "10.0.0.0/-1", "10.0.0/8", "10/8", "10.0.0", "0x0a.0.0.1", "localhost", "10.0.0.0/0008" })
   {
      check((std::string("peer address list: \"") + entry + "\" is refused").c_str(), refused(entry));
   }

   const ReTurnConfig defaults;
   check("peer address lists: empty unless configured",
         defaults.mDeniedPeerAddresses.empty() && defaults.mAllowedPeerAddresses.empty() && !defaults.mAllowLocalPeers);

   // The shipped reTurnServer.config refuses the ranges never to relay to, and local peers
   {
      ReTurnConfig shipped;
      char program[] = "testReTurnServer";
      char configFile[] = RETURN_TEST_SHIPPED_CONFIG;
      // With a path, so it isn't taken as relative to the config file's directory
      std::string usersOption = std::string("--UserDatabaseFile=./") + usersFile;
      char* argv[] = { program, configFile, &usersOption[0], nullptr };
      bool parsed = false;
      try
      {
         shipped.parseConfig(3, argv, configFile);
         parsed = true;
      }
      catch (const std::exception& e)
      {
         cerr << "     (" << e.what() << ")" << endl;
      }
      check("peer address lists: the shipped reTurnServer.config is read", parsed);
      check("peer address lists: the shipped reTurnServer.config refuses multicast, reserved and link-local peers",
            parsed &&
            shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("224.0.0.1")) &&
            shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("255.255.255.255")) &&
            shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("169.254.169.254")) &&
            shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("ff02::1")) &&
            shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("fe80::1")) &&
            !shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("192.0.2.1")) &&
            !shipped.mDeniedPeerAddresses.contains(asio::ip::make_address("10.0.0.1")));
      check("peer address lists: and local peers, and allows no exceptions",
            parsed && !shipped.mAllowLocalPeers && shipped.mAllowedPeerAddresses.empty());
   }

   // A bad entry in the config file stops the server starting
   const char* const badConfig = "testReTurnServer_badpeers.config";
   for (const char* setting : { "DeniedPeerAddresses = 10.0.0.0/8, 10.0.0.0/33\n", "AllowedPeerAddresses = not-an-address\n" })
   {
      bool threw = false;
      if (writeConfig(badConfig, turnPort, tlsPort, setting))
      {
         ReTurnConfig config;
         char program[] = "testReTurnServer";
         char* argv[] = { program, nullptr };
         try
         {
            config.parseConfig(1, argv, badConfig);
         }
         catch (const std::invalid_argument&)
         {
            threw = true;
         }
      }
      check((std::string("peer address lists: a bad entry in the config file is refused: ") + setting).c_str(), threw);
   }
   remove(badConfig);
}

// RequestHandler::toComparableAddress, which the peer address checks compare by
static void
testComparableAddress()
{
   cerr << "-- addresses compared as peers" << endl;
   const auto comparable = [](const char* address) { return RequestHandler::toComparableAddress(asio::ip::make_address(address)).to_string(); };
   check("comparable address: IPv4 as is", comparable("192.0.2.1") == "192.0.2.1");
   check("comparable address: IPv4-mapped as IPv4", comparable("::ffff:192.0.2.1") == "192.0.2.1");
   check("comparable address: IPv4-compatible as IPv4", comparable("::192.0.2.1") == "192.0.2.1");
   check("comparable address: NAT64 well-known prefix as IPv4", comparable("64:ff9b::192.0.2.1") == "192.0.2.1");
   check("comparable address: :: in 0.0.0.0/8", comparable("::") == "0.0.0.0");
   check("comparable address: ::1 in 0.0.0.0/8", comparable("::1") == "0.0.0.1");
   check("comparable address: other IPv6 as is", comparable("2001:db8::1") == "2001:db8::1");
   check("comparable address: a NAT64 network-specific prefix as is", comparable("64:ff9b:1::c000:201") == "64:ff9b:1::c000:201");
   check("comparable address: IPv6 without its scope id", comparable("fe80::1%1") == "fe80::1");
}

// Without AllowLocalPeers, a client can't relay to the server's own host: a channel or
// permission for a loopback or unspecified peer address, or one of the host's own, in any of its
// IPv6 forms, is refused with 403 (Forbidden), and installs no permission
static void
testLocalPeers()
{
   cerr << "-- local peers, without AllowLocalPeers" << endl;
   InProcessServer server(noLocalPeersConfig);
   Peer peer;
   TurnUdpSocket client(localhost, 0);
   check("local peers: allocation", !allocateOn(client, noLocalPeersTurnPort));
   for (const char* address : { "127.0.0.1", "127.1.2.3", "0.0.0.0", "::1", "::", "::ffff:127.0.0.1", "::ffff:0.0.0.0",
                                "::127.0.0.1", "64:ff9b::127.0.0.1", "64:ff9b::0.0.0.0" })
   {
      check((std::string("local peers: a channel to ") + address + " is refused with 403").c_str(),
            client.setActiveDestination(asio::ip::make_address(address), peer.port()).value() == 403);
   }
   // The refused channel isn't kept: it's refused again, rather than found, and there's no active
   // destination to send to
   check("local peers: a channel to 127.0.0.1 is refused again",
         client.setActiveDestination(localhost, peer.port()).value() == 403);
   check("local peers: nothing to send to after a refused channel",
         client.send(toPeerA.data(), (unsigned int)toPeerA.size()).value() == reTurn::NoActiveDestination);

   const asio::ip::address ownV4 = ownAddressTowards("192.0.2.1");
   if (ownV4.is_unspecified())
   {
      cerr << "     (no route to outside over IPv4: not checking this host's own IPv4 address)" << endl;
   }
   else
   {
      const std::string own = ownV4.to_string();
      for (const std::string& address : { own, "::ffff:" + own, "64:ff9b::" + own })
      {
         check(("local peers: a channel to this host's own address, " + address + ", is refused with 403").c_str(),
               client.setActiveDestination(asio::ip::make_address(address), peer.port()).value() == 403);
      }
   }
#if !defined(WIN32) || defined(USE_IPV6)
   // (Only listed on Windows with USE_IPV6)
   const asio::ip::address ownV6 = ownAddressTowards("2001:db8::1");
   if (ownV6.is_unspecified() || ownV6.to_v6().is_link_local())
   {
      cerr << "     (no route to outside over IPv6: not checking this host's own IPv6 address)" << endl;
   }
   else
   {
      check(("local peers: a channel to this host's own address, " + ownV6.to_string() + ", is refused with 403").c_str(),
            client.setActiveDestination(ownV6, peer.port()).value() == 403);
   }
#endif

   check("local peers: a public peer address is still allowed",
         !client.setActiveDestination(asio::ip::make_address("192.0.2.1"), 9));
   check("local peers: and one in the NAT64 well-known prefix",
         !client.setActiveDestination(asio::ip::make_address("64:ff9b::192.0.2.1"), 9));

   // The server has the shipped config's DeniedPeerAddresses and 198.51.100.0/24, and
   // AllowedPeerAddresses = 198.51.100.7, 127.0.0.2, 224.0.0.7 (see main)
   for (const char* address : { "224.0.0.1", "239.255.255.250", "255.255.255.255", "240.0.0.1", "169.254.169.254",
                                "ff02::1", "fe80::1", "::ffff:224.0.0.1", "64:ff9b::169.254.169.254" })
   {
      check((std::string("peer address lists: a channel to ") + address + ", in the shipped config's denied ranges, is refused with 403").c_str(),
            client.setActiveDestination(asio::ip::make_address(address), 9).value() == 403);
   }
   for (const char* address : { "198.51.100.1", "198.51.100.255", "::ffff:198.51.100.1", "64:ff9b::198.51.100.1" })
   {
      check((std::string("peer address lists: a channel to ") + address + ", in the added denied range, is refused with 403").c_str(),
            client.setActiveDestination(asio::ip::make_address(address), 9).value() == 403);
   }
   check("peer address lists: a channel to 198.51.100.7, in DeniedPeerAddresses and AllowedPeerAddresses, is allowed",
         !client.setActiveDestination(asio::ip::make_address("198.51.100.7"), 9));
   check("peer address lists: and to ::ffff:198.51.100.7",
         !client.setActiveDestination(asio::ip::make_address("::ffff:198.51.100.7"), 9));
   check("peer address lists: a channel to 224.0.0.7, denied but in AllowedPeerAddresses, is allowed",
         !client.setActiveDestination(asio::ip::make_address("224.0.0.7"), 9));
   check("peer address lists: a channel to 127.0.0.2, local but in AllowedPeerAddresses, is allowed",
         !client.setActiveDestination(asio::ip::make_address("127.0.0.2"), peer.port()));
   check("peer address lists: while 127.0.0.3 is still refused",
         client.setActiveDestination(asio::ip::make_address("127.0.0.3"), peer.port()).value() == 403);
   check("peer address lists: and 198.51.101.1, outside the denied range, is allowed",
         !client.setActiveDestination(asio::ip::make_address("198.51.101.1"), 9));
   client.destroyAllocation();

   // CreatePermission, which the clients don't send, from an allocation made by hand
   Peer rawClient;
   resip::Data key;
   resip::Data realm;
   resip::Data nonce;
   const auto allocate = [&]()
   {
      StunMessage request;
      request.createHeader(StunMessage::StunClassRequest, StunMessage::TurnAllocateMethod);
      request.mHasTurnRequestedTransport = true;
      request.mTurnRequestedTransport = StunMessage::RequestedTransportUdp;
      return rawRequest(rawClient, noLocalPeersTurnPort, request, key, realm, nonce);
   };
   const auto createPermission = [&](std::initializer_list<const char*> addresses)
   {
      StunMessage request;
      request.createHeader(StunMessage::StunClassRequest, StunMessage::TurnCreatePermissionMethod);
      for (const char* address : addresses)
      {
         StunMessage::setStunAtrAddressFromTuple(request.mTurnXorPeerAddress[request.mCntTurnXorPeerAddress++],
                                                 StunTuple(StunTuple::UDP, asio::ip::make_address(address), peer.port()));
      }
      return rawRequest(rawClient, noLocalPeersTurnPort, request, key, realm, nonce);
   };
   const asio::ip::address publicPeer = asio::ip::make_address("192.0.2.1");
   check("local peers, by hand: an allocation is challenged", allocate() == 401);
   StunMessage().calculateHmacKey(key, "test", realm, "1234");
   check("local peers, by hand: allocation", allocate() == 0);
   check("local peers, by hand: a permission for 127.0.0.1 is refused with 403", createPermission({ "127.0.0.1" }) == 403);
   check("local peers, by hand: and not installed", !server.hasPermission(rawClient.port(), localhost));
   check("local peers, by hand: and for ::ffff:127.0.0.1", createPermission({ "::ffff:127.0.0.1" }) == 403);
   check("local peers, by hand: and for 64:ff9b::127.0.0.1", createPermission({ "64:ff9b::127.0.0.1" }) == 403);
   // All or nothing: the public address before the refused one gets no permission either
   check("local peers, by hand: and for a public address and 0.0.0.0 together", createPermission({ "192.0.2.1", "0.0.0.0" }) == 403);
   check("local peers, by hand: and the public address isn't installed", !server.hasPermission(rawClient.port(), publicPeer));
   check("local peers, by hand: a permission for a public address is still given", createPermission({ "192.0.2.1" }) == 0);
   check("local peers, by hand: and installed", server.hasPermission(rawClient.port(), publicPeer));
}

// A TCP proxy between one client and the server on serverPort, recording what each sends
class TcpRecorder
{
public:
   explicit TcpRecorder(unsigned short serverPort) :
      mAcceptor(mIo, asio::ip::tcp::endpoint(localhost, 0)),
      mClient(mIo),
      mServer(mIo)
   {
      mThread = std::thread([this, serverPort]()
      {
         asio::error_code ec;
         mAcceptor.accept(mClient, ec);
         if (!ec)
         {
            mServer.connect(asio::ip::tcp::endpoint(localhost, serverPort), ec);
         }
         if (!ec)
         {
            std::thread toServer([this]() { pump(mClient, mServer, mFromClient); });
            pump(mServer, mClient, mFromServer);
            toServer.join();
         }
      });
   }

   ~TcpRecorder()
   {
      asio::error_code ec;
      mAcceptor.close(ec);  // in case no client came
      waitUntilClosed();
   }

   unsigned short port() const { return mAcceptor.local_endpoint().port(); }

   // Once the client has closed its connection
   void waitUntilClosed()
   {
      if (mThread.joinable())
      {
         mThread.join();
      }
   }

   std::string fromClient() { std::lock_guard<std::mutex> lock(mMutex); return mFromClient; }
   std::string fromServer() { std::lock_guard<std::mutex> lock(mMutex); return mFromServer; }

private:
   void pump(asio::ip::tcp::socket& from, asio::ip::tcp::socket& to, std::string& record)
   {
      char buffer[4096];
      for (;;)
      {
         asio::error_code ec;
         const size_t size = from.read_some(asio::buffer(buffer), ec);
         if (ec)
         {
            to.shutdown(asio::ip::tcp::socket::shutdown_send, ec);
            return;
         }
         {
            std::lock_guard<std::mutex> lock(mMutex);
            record.append(buffer, size);
         }
         asio::write(to, asio::buffer(buffer, size), ec);
         if (ec)
         {
            return;
         }
      }
   }

   asio::io_context mIo;
   asio::ip::tcp::acceptor mAcceptor;
   asio::ip::tcp::socket mClient;
   asio::ip::tcp::socket mServer;
   std::mutex mMutex;
   std::string mFromClient;
   std::string mFromServer;
   std::thread mThread;
};

// Whether a TURN over TCP stream is whole messages framed as RFC 5766 11.5 / RFC 8656 12.5 have
// it: STUN, 20 bytes and its length, and ChannelData, 4 bytes and its length padded to a multiple
// of 4.  channelData is set to the number of ChannelData messages.
static bool
parsesAsTurnFraming(const std::string& stream, int& channelData)
{
   channelData = 0;
   size_t pos = 0;
   while (pos + 4 <= stream.size())
   {
      const unsigned char firstByte = (unsigned char)stream[pos];
      const size_t length = (unsigned char)stream[pos + 2] << 8 | (unsigned char)stream[pos + 3];
      size_t messageSize;
      if (firstByte <= 3)
      {
         messageSize = 20 + length;
      }
      else if ((firstByte & 0xC0) == 0x40)
      {
         messageSize = 4 + length + (4 - length % 4) % 4;
         ++channelData;
      }
      else
      {
         return false;
      }
      pos += messageSize;
   }
   return pos == stream.size();
}

// Over TCP, ChannelData is padded to a multiple of 4 bytes - by the client and by the server - so
// messages after one whose length isn't stay aligned
static void
testChannelDataPadding()
{
   cerr << "-- ChannelData over TCP is padded" << endl;
   TcpRecorder recorder(turnPort);
   {
      TurnTcpSocket client(localhost, 0);
      check("padding: allocation, through the recorder", !allocateOn(client, recorder.port()));
      const asio::ip::udp::endpoint relay(client.getRelayTuple().getAddress(), client.getRelayTuple().getPort());
      Peer peer;
      check("padding: a channel is bound to the peer", !client.setActiveDestination(localhost, peer.port()));
      asio::ip::udp::endpoint from;
      bool sent = true;
      bool answered = true;
      // Lengths of each remainder modulo 4
      for (const std::string& payload : { std::string("a"), std::string("ab"), std::string("abc"), std::string("abcd"), std::string("abcde") })
      {
         sent = sent && !client.send(payload.data(), (unsigned int)payload.size()) && peer.receive(from) == payload;
         peer.sendTo(payload + "!", relay);
         answered = answered && syncReceives(client, payload + "!", peer.port());
      }
      check("padding: the client's data reaches the peer as it was sent", sent);
      check("padding: the peer's data reaches the client as it was sent", answered);
      check("padding: and STUN after it still works (the allocation is released)", !client.destroyAllocation());
   }
   recorder.waitUntilClosed();
   int fromClient = 0;
   int fromServer = 0;
   check("padding: what the client sent is RFC framing, ChannelData padded",
         parsesAsTurnFraming(recorder.fromClient(), fromClient) && fromClient == 5);
   check("padding: what the server sent is RFC framing, ChannelData padded",
         parsesAsTurnFraming(recorder.fromServer(), fromServer) && fromServer == 5);
}

// Answers the first thing the client sends on stream (its bind request) with header and then at
// least as much as it announces, and reads until the client closes the connection
template <typename Stream>
static void
answerWithOversizedFrame(Stream& stream, const std::string& header)
{
   char buffer[1024];
   asio::error_code ec;
   stream.read_some(asio::buffer(buffer), ec);  // the bind request
   asio::write(stream, asio::buffer(header + std::string(0x10000 + 16, 'x')), ec);
   while (!ec)
   {
      stream.read_some(asio::buffer(buffer), ec);
   }
}

// A client from makeClient connects to host, to a server on a thread that passes the connection
// to serve, which answers its bind with a message longer than the client's read buffer (8192
// bytes): the bind fails with FrameError rather than reading past the end of the buffer, and the
// client closes the connection rather than leaving the rest of the message to be read as framing
static void
checkOversizedFrame(const std::string& what, const std::function<TurnTcpSocket*()>& makeClient, const char* host,
                    const std::function<void(asio::ip::tcp::socket&)>& serve)
{
   asio::io_context io;
   asio::ip::tcp::acceptor acceptor(io, asio::ip::tcp::endpoint(localhost, 0));
   asio::ip::tcp::socket socket(io);
   std::atomic<bool> closed{false};
   acceptor.async_accept(socket, [&socket, &serve, &closed](const asio::error_code& ec)
   {
      if (!ec)
      {
         serve(socket);
         closed = true;
      }
   });
   std::thread server([&io]() { io.run(); });
   {
      // On the heap: a write past it shows as such under ASan, rather than overwriting this stack
      std::unique_ptr<TurnTcpSocket> client(makeClient());
      check(("oversized " + what + ": connects").c_str(), !client->connect(host, acceptor.local_endpoint().port()));
      check(("oversized " + what + ": refused with FrameError").c_str(),
            client->bindRequest() == asio::error_code(reTurn::FrameError, asio::error::misc_category));
      check(("oversized " + what + ": and no longer connected").c_str(),
            client->bindRequest() == asio::error_code(reTurn::NotConnected, asio::error::misc_category));
      const auto start = std::chrono::steady_clock::now();
      while (!closed && std::chrono::steady_clock::now() - start < std::chrono::seconds(5))
      {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      check(("oversized " + what + ": the client closes the connection").c_str(), closed);
   }
   // On the server's thread, so a pending accept (the client didn't connect) is cancelled and the
   // thread ends
   asio::post(io, [&acceptor]() { asio::error_code ignored; acceptor.close(ignored); });
   server.join();
}

static void
testOversizedFrame()
{
   cerr << "-- a message too long for the sync TCP and TLS clients" << endl;
#ifdef USE_SSL
   asio::ssl::context context(asio::ssl::context::tls_server);
   context.use_certificate_chain_file(certFile);
   context.use_private_key_file(keyFile, asio::ssl::context::pem);
#endif
   // A STUN Binding success response announcing 0xFFE0 bytes of attributes, and ChannelData
   // announcing 0xFFFF bytes of data
   for (const std::string& header : { std::string("\x01\x01\xFF\xE0", 4), std::string("\x40\x00\xFF\xFF", 4) })
   {
      const std::string what = header[0] == 0x01 ? "STUN" : "ChannelData";
      checkOversizedFrame("TCP " + what, []() { return new TurnTcpSocket(localhost, 0); }, "127.0.0.1",
                          [&header](asio::ip::tcp::socket& socket) { answerWithOversizedFrame(socket, header); });
#ifdef USE_SSL
      // TurnTlsSocket reads with TurnTcpSocket's handleReadHeader, and closes its own socket
      checkOversizedFrame("TLS " + what, []() { return new TurnTlsSocket(true, localhost, 0, caFile); }, "localhost",
                          [&context, &header](asio::ip::tcp::socket& socket)
      {
         asio::ssl::stream<asio::ip::tcp::socket&> stream(socket, context);
         asio::error_code ec;
         stream.handshake(asio::ssl::stream_base::server, ec);
         if (!ec)
         {
            answerWithOversizedFrame(stream, header);
         }
      });
#endif
   }
}

// The server closes a TCP or TLS connection on a message longer than its receive buffer (4096
// bytes) - also one whose length, with the rest of a 20-byte STUN header added, no longer fits in
// 16 bits, which once wrapped to a few bytes, read as a short message, leaving the rest of the
// stream to be read as framing
static void
testServerOversizedFrame()
{
   cerr << "-- a message too long for the server" << endl;
   // STUN Binding requests announcing 0xFFEF and 0xFFFF bytes of attributes: 0xFFFF + 16 once wrapped to 15
   for (const std::string& header : { std::string("\x00\x01\xFF\xEF", 4), std::string("\x00\x01\xFF\xFF", 4) })
   {
      const std::string what = header[3] == '\xEF' ? "0xFFEF" : "0xFFFF";
      asio::io_context io;
      {
         asio::ip::tcp::socket socket(io);
         socket.connect(asio::ip::tcp::endpoint(localhost, turnPort));
         asio::write(socket, asio::buffer(header));
         const double seconds = secondsUntilClosed(socket, 2);
         check(("server: a TCP message of length " + what + " closes the connection").c_str(), seconds >= 0 && seconds < 1);
      }
#ifdef USE_SSL
      {
         TlsClientConnection tls(io, tlsPort);
         asio::error_code ec = tls.ec;
         if (!ec)
         {
            asio::write(tls.stream, asio::buffer(header), ec);
         }
         const double seconds = ec ? -1 : secondsUntilClosed(tls.stream.next_layer(), 2);
         check(("server: a TLS message of length " + what + " closes the connection").c_str(), seconds >= 0 && seconds < 1);
      }
#endif
   }
}

// Runs test with a server configured from configFile
static void
runWithServer(const char* configFile, const std::function<void()>& test)
{
   InProcessServer server(configFile);
   try
   {
      test();
   }
   catch (const std::exception& e)
   {
      // Caught while the server is still running (see InProcessServer)
      check((std::string("the tests ran without an exception: ") + e.what()).c_str(), false);
   }
}

int
main(int argc, char** argv)
{
   // Run with a log level (eg. testReTurnServer INFO) to see reTurn's logging
   resip::Log::initialize(resip::Log::Cout, argc > 1 ? resip::Log::toLevel(resip::Data(argv[1])) : resip::Log::None, "testReTurnServer");

   bool ready = true;
#ifdef USE_SSL
   ready = writeCertificates();
#endif
   {
      std::ofstream users(usersFile);
      users << "test:1234:reTurn:authorized\n";
      ready = ready && (bool)users;
   }
   ready = ready &&
           writeConfig(defaultConfig, turnPort, tlsPort, "") &&
           writeConfig(noTls12Config, noTls12TurnPort, noTls12TlsPort,
                       "OpenSSLCTXSetOptions = SSL_OP_NO_SSLv2, SSL_OP_NO_SSLv3, SSL_OP_NO_COMPRESSION, SSL_OP_NO_TLSv1_2\n") &&
           writeConfig(idleConfig, idleTurnPort, idleTlsPort,
                       "TcpConnectionIdleTimeout = 1\n") &&
           writeConfig(limitsConfig, limitsTurnPort, limitsTlsPort,
                       "TcpConnectionIdleTimeout = 0\nMaxTcpConnectionsPerIp = 4\nMaxAllocationsPerUser = 2\n") &&
           writeConfig(noLocalPeersConfig, noLocalPeersTurnPort, noLocalPeersTlsPort,
                       // The shipped config's denied ranges, and one more; separated by commas or spaces
                       "DeniedPeerAddresses = 224.0.0.0/4, 240.0.0.0/4, 169.254.0.0/16, ff00::/8, fe80::/10, 198.51.100.0/24\n"
                       "AllowedPeerAddresses = 198.51.100.7, 127.0.0.2 224.0.0.7\n", false);
   check("certificates, users and config files written", ready);

   if (ready)
   {
      try
      {
         InProcessServer server(defaultConfig);
         try
         {
            testChannelNumbers();
            testUdpAndTcp();
            testChannelDataPadding();
            testOversizedFrame();
            testServerOversizedFrame();
#ifdef USE_SSL
            testTls();

            cerr << "-- OpenSSLCTXSetOptions" << endl;
            check("options: by default, a TLS 1.2 client is accepted", handshakes(tlsPort, TLS1_2_VERSION));
            InProcessServer noTls12(noTls12Config);
            check("options: with SSL_OP_NO_TLSv1_2, a TLS 1.2 client is refused", !handshakes(noTls12TlsPort, TLS1_2_VERSION));
            check("options: with SSL_OP_NO_TLSv1_2, a TLS 1.3 client is accepted", handshakes(noTls12TlsPort, TLS1_3_VERSION));
#endif
            runWithServer(idleConfig, testIdleTimeout);
            runWithServer(limitsConfig, testLimits);
            testRelayPortInUse();
            testPeerAddressList();
            testComparableAddress();
            testLocalPeers();
            {
               // The clients outlive the server
               std::unique_ptr<TurnUdpSocket> udpClient;
               std::unique_ptr<TurnTcpSocket> tcpClient;
               runWithServer(limitsConfig, [&udpClient, &tcpClient]() { testStopWithAllocations(udpClient, tcpClient); });
               check("stop: the server stops, with its allocations, without crashing", true);
            }
         }
         catch (const std::exception& e)
         {
            check((std::string("the tests ran without an exception: ") + e.what()).c_str(), false);
         }
      }
      catch (const std::exception& e)
      {
         check((std::string("the server could be run: ") + e.what()).c_str(), false);
      }
   }

   for (const char* file : { caFile, certFile, keyFile, usersFile, defaultConfig, noTls12Config, idleConfig, limitsConfig, relayPortsConfig, noLocalPeersConfig })
   {
      remove(file);
   }

   cerr << (failures() == 0 ? "\nall checks passed\n" : "\nFAILURES\n");
   return failures() == 0 ? 0 : -1;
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
 */
