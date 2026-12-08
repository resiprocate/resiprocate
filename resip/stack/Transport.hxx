#if !defined(RESIP_TRANSPORT_HXX)
#define RESIP_TRANSPORT_HXX

#include "rutil/BaseException.hxx"
#include "rutil/Data.hxx"
#include "rutil/FdSetIOObserver.hxx"
#include "rutil/ProducerFifoBuffer.hxx"
#include "resip/stack/TransportFailure.hxx"
#include "resip/stack/TcpConnectState.hxx"
#include "resip/stack/Tuple.hxx"
#include "resip/stack/NameAddr.hxx"
#include "resip/stack/Compression.hxx"
#include "resip/stack/SendData.hxx"

#include <list>
#include <memory>
#include <utility>

#include <atomic>

namespace resip
{

class TransactionMessage;
class SipMessage;
class Connection;
class Compression;
class FdPollGrp;

/**
 * TransportFlags is bit-mask that can be set when creating a transport.
 * All flags default to "off" to preserve "traditional" resip behavior.
 * Not all Transports support all flags. All options are experimental.
 * The flags are:
 * NOBIND:
 *    On transports that support it (TCP/TLS), do not bind a listening
 *    socket; thus no in-bound connections are possible. This can conserve
 *    ports and avoid port conflicts in pure-outbound (NAT'd) cases.
 * RXALL:
 *    When receiving from socket, read all possible messages before
 *    returning to event loop. This allows higher thruput. Without this flag,
 *    only one message is read at a time, which is slower over-all, but
 *    is more "even" and balanced.
 * TXALL:
 *    When transmitting to a socket, write all possible messages before
 *    returning to event loop. This allows higher thruput but burstier.
 * TXNOW:
 *    When a message to transmit is posted to Transport's transmit queue
 *    immediately try sending it. This should have less latency
 *    and less overhead with select/poll stuff, but will have deeper
 *    call stacks.
 * OWNTHREAD:
 *    Specifies whether this Transport object has its own thread (ie; if
 *    set, the TransportSelector should not run the select/poll loop for
 *    this transport, since that is another thread's job)
 * SYMMETRIC_CONNECTIONS:
 *    On connection-oriented transports (TCP/TLS), bind outbound client
 *    connections to the same port as the listening socket. This ensures
 *    the TCP source port matches the advertised SIP port in Via/Contact
 *    headers, enabling proper connection reuse by SIP servers. Note: This
 *    prevents multiple simultaneous connections to different destinations
 *    from the same transport. Suitable for client applications but may not
 *    be appropriate for server applications like repro.
 */
#define RESIP_TRANSPORT_FLAG_NOBIND                (1<<0)
#define RESIP_TRANSPORT_FLAG_RXALL                 (1<<1)
#define RESIP_TRANSPORT_FLAG_TXALL                 (1<<2)
#define RESIP_TRANSPORT_FLAG_TXNOW                 (1<<4)
#define RESIP_TRANSPORT_FLAG_OWNTHREAD             (1<<5)
#define RESIP_TRANSPORT_FLAG_SYMMETRIC_CONNECTIONS (1<<6)

/**
   @brief The base class for Transport classes.

   A Transport presents layer 4 of the OSI model, the transport layer.
   For IP-based protocols, this means that a Transport object has an
   IP address (v4 or v6), a transport layer protocol (UDP or TCP/TLS),
   and a port number.  These are managed through the Transport's Tuple
   member.

*/
class Transport : public FdSetIOObserver
{
   public:

      class SipMessageLoggingHandler
      {
      public:
          SipMessageLoggingHandler() = default;
          SipMessageLoggingHandler(const SipMessageLoggingHandler&) = delete;
          SipMessageLoggingHandler(SipMessageLoggingHandler&&) = delete;
          virtual ~SipMessageLoggingHandler() = default;

          SipMessageLoggingHandler& operator=(const SipMessageLoggingHandler&) = delete;
          SipMessageLoggingHandler& operator=(SipMessageLoggingHandler&&) = delete;

          virtual void outboundMessage(const Tuple &source, const Tuple &destination, const SipMessage &msg) = 0;
          // Note:  retransmissions store already encoded messages, so callback doesn't send SipMessage it sends
          //        the encoded version of the SipMessage instead.  If you need a SipMessage you will need to
          //        re-parse back into a SipMessage in the callback handler.
          virtual void outboundRetransmit(const Tuple &source, const Tuple &destination, const SendData &data) {}
          virtual void inboundMessage(const Tuple& source, const Tuple& destination, const SipMessage &msg) = 0;
      };

      using SipMessageLoggingHandlerList = std::vector<std::shared_ptr<SipMessageLoggingHandler> >;

      void setSipMessageLoggingHandler(std::shared_ptr<SipMessageLoggingHandler> handler);
      void addSipMessageLoggingHandler(std::shared_ptr<SipMessageLoggingHandler> handler);
      void setSipMessageLoggingHandlers(const SipMessageLoggingHandlerList& handlers);
      void unsetSipMessageLoggingHandler() noexcept;
      SipMessageLoggingHandlerList getSipMessageLoggingHandlers() const noexcept;

      /**
         @brief General exception class for Transport.

         This would be thrown if there was an attempt to bind to a port
         that is already in use.
      */
      class Exception final : public BaseException
      {
         public:
            Exception(const Data& msg, const Data& file, int line);
            const char* name() const noexcept override { return "TransportException"; }
      };
      
      /**
         @param rxFifo the TransactionMessage Fifo that will receive
         any ConnectionTerminated or TransportFailure messages.
      
         @param tlsDomain the domain name of the Transport
      
         @param socketFunc subclassers can call this function after
         the socket is created.  This is not currently used by
         Transport.
      */
      Transport(Fifo<TransactionMessage>& rxFifo, 
                const GenericIPAddress& address,
                const Data& tlsDomain = Data::Empty, // !dcm! where is this used?
                AfterSocketCreationFuncPtr socketFunc = nullptr,
                Compression &compression = Compression::Disabled
         );

      /**
         @param rxFifo the TransactionMessage Fifo that will receive
         any ConnectionTerminated or TransportFailure messages.
      
         @param interfaceObj a "presentation format" representation
         of the IP address of this transport
         @see Tuple::inet_ntop() for information about "presentation
         format"
      
         @param portNum is the port to receive and/or send on
      
         @param tlsDomain the domain name of the Transport

         @todo Note that because of InternalTransport's constructor,
         tlsDomain is always set to Data::Empty at construction time,
         in practice.
      
         @param socketFunc subclassers can call this function after
         the socket is created.  This is not currently used by
         Transport.
      */
      Transport(Fifo<TransactionMessage>& rxFifo, 
                int portNum, 
                IpVersion version, 
                const Data& interfaceObj,
                const Data& tlsDomain = Data::Empty,
                AfterSocketCreationFuncPtr socketFunc = nullptr,
                Compression &compression = Compression::Disabled,
                unsigned transportFlags = 0,
                const Data& netNs = Data::Empty);

      virtual ~Transport();

      virtual void onReload();

      /**
         @note Subclasses override this method by checking whether
         there are unprocessed messages on the TransactionMessage
         Fifo (that was passed in to the constructor).
      */
      virtual bool isFinished() const=0;
      
      std::unique_ptr<SendData> makeSendData( const Tuple& tuple, const Data& data, const Data& tid, const Data &sigcompId = Data::Empty);
      
      /**
         @todo !bwc! What we do with a SendData is flexible. It might make a
         copy, or send synchronously, or convert to another type,
         etc.

         @todo !bch! Should this be protected and not public?
               !bwc! TransportSelector uses this directly for retransmissions.
      */
      virtual void send(std::unique_ptr<SendData> data)=0;

      /**
         Called when a writer is done adding messages to the TxFifo; this is
         used to interrupt the select call if the Transport is running in its
         own thread. This does nothing if select is not currently blocking, so
         don't bother calling this from the same thread that selects on this
         Transport's fds. Default impl is a no-op.
      */
      virtual void poke(){};

      /**
         If there is work to do, this is the method that does it. If
         the socket is readable, it is read.  If the socket is
         writable and there are outgoing messages to be sent, they are
         sent.

         Incoming messages are parsed and dispatched to the relevant
         entity.  SIP messages will be posted to the
         TransactionMessage Fifo.

         @see sendData()

         @param fdset is the FdSet after select() has been called.
         @see FdSet::select()
      */
      virtual void process(FdSet& fdset) = 0;

      /**
         Adds the Transport's socket FD to the appropriate read or
         write sets as applicable.
      */
      virtual void buildFdSet( FdSet& fdset) =0;

      virtual unsigned int getTimeTillNextProcessMS(){return UINT_MAX;}

      /**
         Version of process to be invoked periodically when using callback-based 
         IO (via FdPollGrp).
      */
      virtual void process() = 0;

      virtual void setPollGrp(FdPollGrp *grp) = 0;

      /**
         Posts a ConnectionTerminated message to TransactionMessage
         Fifo.
      */
      void flowTerminated(const Tuple& flow, 
                          TransportFailure::FailureReason failureReason, 
                          int failureSubCode, 
                          const Data& failureString, 
                          const std::list<Data> additionalFailureStrings,
                          bool closedLocally = false);
      void keepAlivePong(const Tuple& flow);

      /**
         Posts a TransportFailure to the TransactionMessage Fifo.
      */
      void fail(const Data& tid,
                TransportFailure::FailureReason reason = TransportFailure::Failure,
                int subCode = 0);

      /**
         Posts a TcpConnectState to the TransactionMessage Fifo.
      */
      void setTcpConnectState(const Data& tid, TcpConnectState::State state);

      /**
         Generates a generic log for the platform specific socket
         error number.

         @param e the socket error number
      */
      static void error(int e);
      static Data errorToString(int e);

      // These methods are used by the TransportSelector
      const Data& interfaceName() const { return mInterface; }

      int port() const { return mTuple.getPort(); } 
    
      /// @deprecated use ipVersion()
      bool isV4() const { return mTuple.isV4(); } // !dcm! -- deprecate ASAP

      IpVersion ipVersion() const { return mTuple.ipVersion(); }
    
      /**
         @return the domain name that will be used for TLS, to, for
         example, find the certificate to present in the TLS
         handshake.
      */
      const Data& tlsDomain() const { return mTlsDomain; }
      const sockaddr& boundInterface() const { return mTuple.getSockaddr(); }
      const Tuple& getTuple() const { return mTuple; }
    
      /// @return This transport's TransportType.
      const TransportType transport() const { return mTuple.getType(); }
      virtual bool isReliable() const =0;
      virtual bool isDatagram() const =0;

      /// @return net namespace in which Transport is bound
      const Data& netNs() const { return(mTuple.getNetNs()); }

      /**
         @return true here if the subclass has a specific contact
         value that it wishes the TransportSelector to use.
      */
      virtual bool hasSpecificContact() const { return false; }

      /**
         Perform basic sanity checks on message. Return false
         if there is a problem eg) no Vias.

         @note --SIDE EFFECT-- This will queue a response if it CAN
         for a via-less request. Response will go straight into the
         TxFifo
      */
      bool basicCheck(const SipMessage& msg);

      void makeFailedResponse(const SipMessage& msg,
                              int responseCode = 400,
                              const char * warning = nullptr);
      std::unique_ptr<SendData> make503(SipMessage& msg,
                                      uint32_t retryAfter);

      std::unique_ptr<SendData> make100(SipMessage& msg);
      void setRemoteSigcompId(SipMessage&msg, Data& id);
      // mark the received= and rport parameters if necessary
      static void stampReceived(SipMessage* request);

      /**
         Returns true if this Transport should be included in the
         FdSet processing loop, false if the Transport will provide
         its own cycles.  If the Transport is going to provide its own
         cycles, the startOwnProcessing() and shutdown() will be
         called to tell the Transport when to process.
      
         @retval true will run in the SipStack's processing context
         @retval false provides own cycles, just puts messages in rxFifo
      */
      virtual bool shareStackProcessAndSelect() const=0;

      /**
         transports that returned false to
         shareStackProcessAndSelect() shouldn't put messages into the
         fifo until this is called
       
         @todo ?dcm? avoid the received a message but haven't added a
         transport to the TransportSelector race, but this might not
         be necessary.
      */
      virtual void startOwnProcessing()=0;

      /// only applies to transports that shareStackProcessAndSelect 
      virtual bool hasDataToSend() const = 0;
      
      /**
         This starts shutting-down procedures for this Transport.  New
         requests may be denied while "mShuttingDown" is true.
         
         Overriding implementations should chain through to this.
       
         @todo ?dcm? pure virtual protected method to enforce this?
         @see basicCheck()
         @see isFinished()
      */
      virtual void shutdown()
      {
         // !jf! should use the fifo to pass this in
         mShuttingDown = true;
      }
      virtual bool isShuttingDown() { return mShuttingDown; }

      // also used by the TransportSelector.
      // requires that the two transports be
      bool operator==(const Transport& rhs) const;

      //# queued messages on this transport
      virtual unsigned int getFifoSize() const=0;

      void callSocketFunc(Socket sock) const;
      virtual void invokeAfterSocketCreationFunc() const = 0;  //used to invoke the after socket creation func immediately for all existing sockets - can be used to modify QOS settings at runtime

      /**
         Sets the DSCP class this transport puts on its sockets, and returns
         whether it was accepted. The range is 0 to 63; -1 asks for no marking,
         and is the state of a transport this was never called on. Callable from
         any thread.

         A value outside -1..63 is refused and the transport keeps the one it
         had. A value that differs schedules a refresh of the sockets this
         transport already holds, which it serves from its own processing cycle
         -- and with it, the AfterSocketCreationFunc a user installed. Setting
         the same value again schedules no refresh, so a service may call this on
         every configuration reload.
      */
      bool setDscp(int dscp);

      /**
         The class to write to a socket right now, or -1 to leave it alone.

         | mDscp | mWasMarkRequested | result |
         |-------|-------------------|--------|
         | >= 0  | any               | mDscp |
         | -1    | true              | 0, undo the mark we made |
         | -1    | false             | -1, never marked, leave the socket alone |

         The last two rows are why a mark is tracked at all: undoing one and
         never having made one are different actions.
      */
      int effectiveDscp() const;

      /**
         effectiveDscp() for a value the caller has already read. A traversal
         has to read mDscp exactly once -- a value that changes while it runs
         raises its own request, and reading again would mix the two passes.
      */
      int effectiveDscp(int wanted) const;

      /**
         The one place a socket of this transport is configured. Puts the
         effective DSCP class on {sock}, then hands it to the user's
         AfterSocketCreationFunc. Every site that configures a socket -- the
         listener, an accepted connection, an outgoing connection -- routes
         through here, so a socket cannot be created without passing it.
      */
      void applySocketOptions(Socket sock) const;

      /**
         Re-runs the per-socket set-up on every socket this transport holds --
         the listener, and each established connection.

         Call this directly only while the transport is still single-threaded,
         before its processing thread starts. Once it is running, ask through
         setDscp() instead: the traversal walks the list of connections that
         thread owns.
      */
      void applyDscpToOwnSockets();

   protected:

      /**
         Serves a pending refresh and a pending report. Called by the owning
         thread at the top of its processing cycle.
      */
      void drainDscpRefresh();

   private:

      /**
         Compares the class this transport's listener carries against {wanted},
         the value the drain cycle acted on, and logs the mismatch. Read from the
         socket rather than from the configured value: the two differ when the
         write failed, and the read-back is the only evidence the marking is
         real. {wanted} below zero -- a transport the feature never touched --
         reports nothing.
      */
      void reportDscp(int wanted) const;

   public:

      virtual void setCongestionManager(CongestionManager* manager)
      {
         mCongestionManager=manager;
      }

      CongestionManager::RejectionBehavior getRejectionBehaviorForIncoming() const
      {
         if(mCongestionManager)
         {
            return mCongestionManager->getRejectionBehavior(&mStateMachineFifo.getFifo());
         }
         return CongestionManager::NORMAL;
      }

      void flushStateMacFifo()
      {
          mStateMachineFifo.flush();
      }

      uint32_t getExpectedWaitForIncoming() const
      {
         return (uint32_t)mStateMachineFifo.getFifo().expectedWaitTimeMilliSec()/1000;
      }

      // called by Connection to deliver a received message
      virtual void pushRxMsgUp(SipMessage* msg);

      // set the receive buffer length (SO_RCVBUF)
      virtual void setRcvBufLen(int buflen) { };	// make pure?

      inline unsigned int getKey() const {return mTuple.mTransportKey;} 
      inline void setKey(unsigned int pKey) { mTuple.mTransportKey = pKey;} // should only be called once after creation

   protected:

      /**
         The transport's own listening or bound socket, or INVALID_SOCKET for a
         transport that holds none.
      */
      virtual Socket getListenerSocket() const { return INVALID_SOCKET; }

      Data mInterface;
      Tuple mTuple;

      CongestionManager* mCongestionManager;
      ProducerFifoBuffer<TransactionMessage> mStateMachineFifo; // passed in
      std::atomic<bool> mShuttingDown;

      void setTlsDomain(const Data& domain) { mTlsDomain = domain; }
   private:
      static const Data transportNames[MAX_TRANSPORT];
      friend EncodeStream& operator<<(EncodeStream& strm, const Transport& rhs);

      Data mTlsDomain;
      SipMessageLoggingHandlerList mSipMessageLoggingHandlers;

   protected:
      AfterSocketCreationFuncPtr mSocketFunc;
      Compression &mCompression;
      unsigned mTransportFlags;

      // The signalling DSCP class, and the state its refresh needs.
      std::atomic<int> mDscp { -1 };           //!< the class to write, -1 for "do not mark"
      /// Set by setDscp() when the value changes, cleared by the owning thread's
      /// refresh. Sequentially consistent on purpose: under a relaxed order that
      /// refresh could see the request and still read the previous mDscp.
      std::atomic<bool> mDscpRefreshPending { false };
      /// Set by every setDscp() call, cleared by the owning thread's report, so
      /// a reload that changed nothing still says what the listener carries.
      std::atomic<bool> mDscpReportPending { false };
      /// Whether this transport has asked a socket to carry a class that a clear
      /// would have to undo.
      mutable std::atomic<bool> mWasMarkRequested { false };
};

EncodeStream& operator<<(EncodeStream& strm, const Transport& rhs);

}

#endif

/* ====================================================================
 * The Vovida Software License, Version 1.0
 *
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2000 Vovida Networks, Inc.  All rights reserved.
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
 * 3. The names "VOCAL", "Vovida Open Communication Application Library",
 *    and "Vovida Open Communication Application Library (VOCAL)" must
 *    not be used to endorse or promote products derived from this
 *    software without prior written permission. For written
 *    permission, please contact vocal@vovida.org.
 *
 * 4. Products derived from this software may not be called "VOCAL", nor
 *    may "VOCAL" appear in their name, without prior written
 *    permission of Vovida Networks, Inc.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESSED OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, TITLE AND
 * NON-INFRINGEMENT ARE DISCLAIMED.  IN NO EVENT SHALL VOVIDA
 * NETWORKS, INC. OR ITS CONTRIBUTORS BE LIABLE FOR ANY DIRECT DAMAGES
 * IN EXCESS OF $1,000, NOR FOR ANY INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
 * USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
 * DAMAGE.
 *
 * ====================================================================
 *
 * This software consists of voluntary contributions made by Vovida
 * Networks, Inc. and many individuals on behalf of Vovida Networks,
 * Inc.  For more information on Vovida Networks, Inc., please see
 * <http://www.vovida.org/>.
 *
 * vi: set shiftwidth=3 expandtab:
 */
