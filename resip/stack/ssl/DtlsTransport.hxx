
#if defined(__has_include)
#  if __has_include("rutil/ResipBuildConfig.h")
#    include "rutil/ResipBuildConfig.h"
#  endif
#endif

#if !defined(RESIP_DTLSTRANSPORT_HXX)
#define RESIP_DTLSTRANSPORT_HXX

#ifdef USE_DTLS

#ifndef RESIP_UDPTRANSPORT_HXX
#include "resip/stack/UdpTransport.hxx"
#endif

#ifndef RESIP_SENDDATA_HXX
#include "resip/stack/SendData.hxx"
#endif

#ifndef RESIP_HEAPINSTANCECOUNTER_HXX
#include "rutil/HeapInstanceCounter.hxx"
#endif

#include <array>
#include <list>
#include <map>
#include <memory>
#include <openssl/ssl.h>

#include "resip/stack/Compression.hxx"
#include "resip/stack/SecurityTypes.hxx"
#include "resip/stack/TransportFailure.hxx"
#include "resip/stack/ssl/Security.hxx"

namespace resip
{

class TransactionMessage;

/**
   @internal

   The event handling and the parsing of SIP messages are those of UdpTransport. This
   class only puts DTLS between them and the socket.
*/
class DtlsTransport : public UdpTransport
{
   public:
      RESIP_HeapCount(DtlsTransport);
      // Specify which udp port to use for send and receive
      // interface can be an ip address or dns name. If it is an ip address,
      // only bind to that interface.
      DtlsTransport(Fifo<TransactionMessage>& fifo,
                    int portNum,
                    IpVersion version,
                    const Data& interfaceObj,
                    Security& security,
                    const Data& sipDomain,
                    AfterSocketCreationFuncPtr socketFunc = 0,
                    Compression &compression = Compression::Disabled,
                    const Data& certificateFilename = "", 
                    const Data& privateKeyFilename = "",
                    const Data& privateKeyPassPhrase = "");
      virtual  ~DtlsTransport();

      bool isReliable() const { return false; }
      bool isDatagram() const { return true; }

      /// How long a handshake may take, in ms. This is how long SIP transactions wait.
      static constexpr uint64_t HandshakeTimeoutMs = 32000;

   protected:
      virtual void processRxParse(int len, const Tuple& sender);
      virtual void processTxOne(SendData* data);

   private:
      struct DtlsConnection
      {
         SSL* mSsl = nullptr;
         uint64_t mCreatedMs = 0;
         /// For a connection we opened, the domain the peer's certificate has to be for
         Data mTargetDomain;
         /// Set once the handshake is done and the peer's name has been checked
         bool mUp = false;
         std::list<BaseSecurity::PeerName> mPeerNames;
         /// What is to be sent when the connection is up
         std::list<std::unique_ptr<SendData> > mPending;
      };
      /// By the address and port of the peer
      typedef std::map<Tuple, DtlsConnection> DtlsConnectionMap;

      DtlsConnectionMap::iterator addConnection(const Tuple& peer, bool server);
      void removeConnection(DtlsConnectionMap::iterator it,
                            TransportFailure::FailureReason reason = TransportFailure::Failure);
      /// Removes the connections with a handshake that didn't finish in HandshakeTimeoutMs
      void removeExpiredHandshakes();

      /// Goes on with the handshake and, once it is done, sends what is pending. Returns
      /// false if the connection has been removed.
      bool handshake(DtlsConnectionMap::iterator it);
      bool isPeerNameValid(const DtlsConnection& connection, const Data& targetDomain) const;
      /// Sends sendData over a connection that is up
      void write(DtlsConnection& connection, const SendData& sendData);

      SSL_CTX* mClientCtx;
      SSL_CTX* mServerCtx;
      DtlsConnectionMap mConnections;
      uint64_t mNextExpiryCheckMs;

      std::array<char, MaxMessageSize> mRxSslBuffer{};
};

}

#endif /* USE_DTLS */

#endif /* ! RESIP_DTLSTRANSPORT_HXX */

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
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
 */
