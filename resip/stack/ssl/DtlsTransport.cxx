
#if defined(HAVE_CONFIG_H)
  #include "config.h"
#endif

#ifdef USE_SSL
#ifdef USE_DTLS

#include <cstring>
#include <memory>

#ifndef RESIP_COMPAT_HXX
#include "rutil/compat.hxx"
#endif

#ifndef RESIP_DATA_HXX
#include "rutil/Data.hxx"
#endif

#ifndef RESIP_DNSUTIL_HXX
#include "rutil/DnsUtil.hxx"
#endif

#ifndef RESIP_SOCKET_HXX
#include "rutil/Socket.hxx"
#endif

#ifndef RESIP_LOGGER_HXX
#include "rutil/Logger.hxx"
#endif

#ifndef RESIP_SIPMESSAGE_HXX
#include "resip/stack/SipMessage.hxx"
#endif

#ifndef RESIP_HELPER_HXX
#include "resip/stack/Helper.hxx"
#endif

#ifndef RESIP_SECURITY_HXX
#include "resip/stack/ssl/Security.hxx"
#endif

#include "resip/stack/Symbols.hxx"
#include "rutil/Timer.hxx"

#ifndef RESIP_DTLSTRANSPORT_HXX
#include "resip/stack/ssl/DtlsTransport.hxx"
#endif

#include <openssl/opensslv.h>
#if !defined(LIBRESSL_VERSION_NUMBER)
#include <openssl/e_os2.h>
#endif
#include <openssl/evp.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/pkcs7.h>
#include <openssl/x509v3.h>
#include <openssl/ssl.h>

#ifdef USE_SIGCOMP
#include <osc/Stack.h>
#include <osc/StateChanges.h>
#include <osc/SigcompMessage.h>
#endif

#define RESIPROCATE_SUBSYSTEM Subsystem::TRANSPORT

using namespace std;
using namespace resip;

DtlsTransport::DtlsTransport(Fifo<TransactionMessage>& fifo,
   int portNum,
   IpVersion version,
   const Data& interfaceObj,
   Security& security,
   const Data& sipDomain,
   AfterSocketCreationFuncPtr socketFunc,
   Compression& compression,
   const Data& certificateFilename,
   const Data& privateKeyFilename,
   const Data& privateKeyPassPhrase)
   : UdpTransport(fifo, portNum, version, StunDisabled, interfaceObj, socketFunc, compression),
   mNextExpiryCheckMs(0)
{
   // Note on AfterSocketCreateFuncPtr:  because this class uses UdpTransport the bind operation 
   //   is called in the UdpTransport constructor and the transport type passed to AfterSocketCreationFuncPtr
   //   will end up being UDP and not DTLS.  TODO - this should be fixed.  Creating a UdpBaseTransport is one
   //   solution that would align with the TCP flavour of transports.

   setTlsDomain(sipDomain);
   InfoLog(<< "Creating DTLS transport host=" << interfaceObj
      << " port=" << mTuple.getPort()
      << " ipv4=" << version);

   mTxFifo.setDescription("DtlsTransport::mTxFifo");

   mTuple.setType(DTLS);

   mClientCtx = security.createDomainCtx(DTLS_client_method(), Data::Empty, certificateFilename, privateKeyFilename, privateKeyPassPhrase);
   mServerCtx = security.createDomainCtx(DTLS_server_method(), sipDomain, certificateFilename, privateKeyFilename, privateKeyPassPhrase);
   resip_assert(mClientCtx);
   resip_assert(mServerCtx);

   /* DTLS: partial reads end up discarding unread UDP bytes :-(
    * Setting read ahead solves this problem.
    * Source of this comment is: apps/s_client.c from OpenSSL source
    */
   SSL_CTX_set_read_ahead(mClientCtx, 1);
   SSL_CTX_set_read_ahead(mServerCtx, 1);
}

DtlsTransport::~DtlsTransport()
{
   DebugLog(<< "Shutting down " << mTuple);

   while (!mConnections.empty())
   {
      removeConnection(mConnections.begin());
   }
   SSL_CTX_free(mClientCtx); mClientCtx = nullptr;
   SSL_CTX_free(mServerCtx); mServerCtx = nullptr;
}

// The errors on this thread's OpenSSL error queue, as text
static Data
getOpenSSLErrors()
{
   Data errors;
   while (const unsigned long code = ERR_get_error())
   {
      char errorString[256];
      ERR_error_string_n(code, errorString, sizeof(errorString));
      if (!errors.empty())
      {
         errors += ", ";
      }
      errors += errorString;
   }
   return errors;
}

// Sets the address a datagram BIO sends to
static void
setPeer(BIO* bio, const Tuple& peer)
{
   const sockaddr& sa = peer.getSockaddr();
#if defined(LIBRESSL_VERSION_NUMBER)
   BIO_dgram_set_peer(bio, const_cast<sockaddr*>(&sa));  // it has no BIO_ADDR
#else
   BIO_ADDR* address = BIO_ADDR_new();
   resip_assert(address);
#ifdef USE_IPV6
   if (peer.ipVersion() == V6)
   {
      const sockaddr_in6& sin6 = reinterpret_cast<const sockaddr_in6&>(sa);
      BIO_ADDR_rawmake(address, AF_INET6, &sin6.sin6_addr, sizeof(sin6.sin6_addr), sin6.sin6_port);
   }
   else
#endif
   {
      const sockaddr_in& sin = reinterpret_cast<const sockaddr_in&>(sa);
      BIO_ADDR_rawmake(address, AF_INET, &sin.sin_addr, sizeof(sin.sin_addr), sin.sin_port);
   }
   BIO_dgram_set_peer(bio, address);
   BIO_ADDR_free(address);
#endif
}

DtlsTransport::DtlsConnectionMap::iterator
DtlsTransport::addConnection(const Tuple& peer, bool server)
{
   DebugLog(<< "DTLS handshake starting (" << (server ? "server" : "client") << " mode), peer=" << peer);

   SSL* ssl = SSL_new(server ? mServerCtx : mClientCtx);
   resip_assert(ssl);

   // Each datagram we receive is written to rbio, for OpenSSL to read. When it has none left
   // it has to wait for the next one, it isn't at the end of a file.
   BIO* rbio = BIO_new(BIO_s_mem());
   resip_assert(rbio);
   BIO_set_mem_eof_return(rbio, -1);

   // What OpenSSL sends goes to the peer directly
   BIO* wbio = BIO_new_dgram((int)mFd, BIO_NOCLOSE);
   resip_assert(wbio);
   setPeer(wbio, peer);

   SSL_set_bio(ssl, rbio, wbio);  // ssl owns both

   if (server)
   {
      // clear SSL_VERIFY_PEER|SSL_VERIFY_CLIENT_ONCE set in SSL_CTX if we are a server
      SSL_set_verify(ssl, SSL_VERIFY_NONE, nullptr);
      SSL_set_accept_state(ssl);
   }
   else
   {
      const Data& targetDomain = peer.getTargetDomain();
      if (!targetDomain.empty() && !DnsUtil::isIpAddress(targetDomain))  // see TlsConnection::checkState
      {
         SSL_set_tlsext_host_name(ssl, targetDomain.c_str());
      }
      SSL_set_connect_state(ssl);
   }

   DtlsConnection connection;
   connection.mSsl = ssl;
   connection.mCreatedMs = Timer::getTimeMs();
   connection.mTargetDomain = peer.getTargetDomain();
   return mConnections.insert(DtlsConnectionMap::value_type(peer, std::move(connection))).first;
}

void
DtlsTransport::removeConnection(DtlsConnectionMap::iterator it, TransportFailure::FailureReason reason)
{
   DtlsConnection& connection = it->second;
   for (const std::unique_ptr<SendData>& sendData : connection.mPending)
   {
      fail(sendData->transactionId, reason);
   }
   ERR_clear_error();
   if (SSL_is_init_finished(connection.mSsl))
   {
      SSL_shutdown(connection.mSsl);  // tell the peer, without waiting for its answer
      ERR_clear_error();
   }
   SSL_free(connection.mSsl);
   mConnections.erase(it);
}

void
DtlsTransport::removeExpiredHandshakes()
{
   const uint64_t now = Timer::getTimeMs();
   if (now < mNextExpiryCheckMs)
   {
      return;
   }
   mNextExpiryCheckMs = now + 1000;

   for (DtlsConnectionMap::iterator it = mConnections.begin(); it != mConnections.end();)
   {
      DtlsConnectionMap::iterator current = it++;
      if (!current->second.mUp && now - current->second.mCreatedMs > HandshakeTimeoutMs)
      {
         InfoLog(<< "DTLS handshake timed out, peer=" << current->first);
         removeConnection(current);
      }
   }
}

bool
DtlsTransport::isPeerNameValid(const DtlsConnection& connection, const Data& targetDomain) const
{
   for (const BaseSecurity::PeerName& peerName : connection.mPeerNames)
   {
      if (BaseSecurity::matchHostName(peerName.mName, targetDomain))
      {
         return true;
      }
   }
   return false;
}

bool
DtlsTransport::handshake(DtlsConnectionMap::iterator it)
{
   DtlsConnection& connection = it->second;
   SSL* ssl = connection.mSsl;
   if (!connection.mUp)
   {
      ERR_clear_error();  // SSL_get_error() checks this thread's error queue first
      DTLSv1_handle_timeout(ssl);  // sends our last messages again if it is time to
      ERR_clear_error();
      const int ret = SSL_do_handshake(ssl);
      if (ret != 1)
      {
         const int err = SSL_get_error(ssl, ret);
         if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE)
         {
            return true;
         }
         const long verifyResult = SSL_get_verify_result(ssl);
         ErrLog(<< "DTLS handshake failed, peer=" << it->first << ", error=" << err << ": " << getOpenSSLErrors()
                << (verifyResult == X509_V_OK ? "" : ", certificate: ")
                << (verifyResult == X509_V_OK ? "" : X509_verify_cert_error_string(verifyResult)));
         removeConnection(it, verifyResult == X509_V_OK ? TransportFailure::Failure : TransportFailure::CertValidationFailure);
         return false;
      }

      if (!SSL_is_server(ssl))
      {
         // The certificate has been verified. As in TlsConnection, it has to be for the domain
         // we want to reach too.
#if OPENSSL_VERSION_NUMBER < 0x30000000L
         X509* cert = SSL_get_peer_certificate(ssl);
#else
         X509* cert = SSL_get1_peer_certificate(ssl);
#endif
         BaseSecurity::getCertNames(cert, connection.mPeerNames);
         X509_free(cert);
         if (!isPeerNameValid(connection, connection.mTargetDomain))
         {
            ErrLog(<< "Certificate name mismatch: trying to connect to <" << connection.mTargetDomain
                   << "> at " << it->first);
            removeConnection(it, TransportFailure::CertNameMismatch);
            return false;
         }
      }
      connection.mUp = true;
      InfoLog(<< "DTLS handshake done (" << (SSL_is_server(ssl) ? "server" : "client") << " mode), peer=" << it->first
              << ", " << SSL_get_version(ssl) << " " << SSL_get_cipher_name(ssl));
   }

   while (!connection.mPending.empty())
   {
      const std::unique_ptr<SendData> sendData(std::move(connection.mPending.front()));
      connection.mPending.pop_front();
      write(connection, *sendData);
   }
   return true;
}

void
DtlsTransport::processRxParse(int len, const Tuple& sender)
{
   removeExpiredHandshakes();

   // The first byte of a DTLS record is its type
   const int recordType = static_cast<unsigned char>(mRxBuffer[0]);
   DtlsConnectionMap::iterator it = mConnections.find(sender);
   if (it == mConnections.end())
   {
      // If we don't have a connection to this peer, then we're a server, and it has to start
      // with a handshake
      if (recordType != SSL3_RT_HANDSHAKE)
      {
         DebugLog(<< "Dropping a datagram that isn't the start of a DTLS handshake, from " << sender);
         return;
      }
      it = addConnection(sender, true);
   }

   SSL* ssl = it->second.mSsl;
   BIO* rbio = SSL_get_rbio(ssl);
   (void)BIO_reset(rbio);
   BIO_write(rbio, mRxBuffer.data(), len);

   if (!it->second.mUp && (!handshake(it) || !it->second.mUp))
   {
      return;
   }

   // A datagram can have more than one record
   while (true)
   {
      ERR_clear_error();
      const int count = SSL_read(ssl, mRxSslBuffer.data(), static_cast<int>(mRxSslBuffer.size()) - 1);
      if (count <= 0)
      {
         const int err = SSL_get_error(ssl, count);
         if (err == SSL_ERROR_ZERO_RETURN)
         {
            DebugLog(<< "DTLS connection closed by " << sender);
            removeConnection(it);
         }
         else if (err != SSL_ERROR_WANT_READ && err != SSL_ERROR_WANT_WRITE)
         {
            InfoLog(<< "DTLS read failed, peer=" << sender << ", error=" << err << ": " << getOpenSSLErrors());
            removeConnection(it);
         }
         return;
      }
      if (count == 4 && memcmp(mRxSslBuffer.data(), Symbols::CRLFCRLF, 4) == 0)
      {
         StackLog(<< "Throwing away incoming keep-alive");
         ++mRxKeepaliveCnt;
         continue;
      }
      processRxParseSip(mRxSslBuffer.data(), count, sender);
   }
}

void
DtlsTransport::processTxOne(SendData* data)
{
   resip_assert(data);
   std::unique_ptr<SendData> sendData(data);
   if (sendData->command != SendData::NoCommand)
   {
      return;  // as in UdpTransport
   }
   ++mTxMsgCnt;
   resip_assert(sendData->destination.getPort() != 0);

   removeExpiredHandshakes();

   DtlsConnectionMap::iterator it = mConnections.find(sendData->destination);
   if (it == mConnections.end())
   {
      // If we don't have a connection to this peer, then we're a client
      it = addConnection(sendData->destination, false);
   }

   DtlsConnection& connection = it->second;
   if (!connection.mUp)
   {
      // Until the connection is up, SIP retransmissions only help the handshake along
      bool isRetransmission = false;
      for (const std::unique_ptr<SendData>& pending : connection.mPending)
      {
         isRetransmission = isRetransmission ||
            (pending->transactionId == sendData->transactionId && pending->data == sendData->data);
      }
      if (!isRetransmission)
      {
         connection.mPending.push_back(std::move(sendData));
      }
      handshake(it);
      return;
   }
   write(connection, *sendData);
}

void
DtlsTransport::write(DtlsConnection& connection, const SendData& sendData)
{
   // The connection may have been opened for another domain with the same address, and there
   // can only be one to an address. So the certificate has to be for this domain too, if there
   // is one: not for a response, or when a URI has an IP address.
   const Data& targetDomain = sendData.destination.getTargetDomain();
   if (!SSL_is_server(connection.mSsl) && !targetDomain.empty() && !DnsUtil::isIpAddress(targetDomain) &&
       !isPeerNameValid(connection, targetDomain))
   {
      ErrLog(<< "Certificate name mismatch: not using the DTLS connection to " << sendData.destination
             << ", opened for <" << connection.mTargetDomain << ">, for <" << targetDomain << ">");
      fail(sendData.transactionId, TransportFailure::CertNameMismatch);
      ++mTxFailCnt;
      return;
   }

   const char* buffer = sendData.data.data();
   int expected = (int)sendData.data.size();

#ifdef USE_SIGCOMP
   // If message needs to be compressed, compress it here.
   std::unique_ptr<osc::SigcompMessage> sm;
   if (mSigcompStack && sendData.sigcompId.size() > 0 && !sendData.isAlreadyEncoded)
   {
      sm.reset(mSigcompStack->compressMessage(sendData.data.data(), sendData.data.size(),
                                              sendData.sigcompId.data(), sendData.sigcompId.size(),
                                              isReliable()));
      DebugLog(<< "Compressed message from " << sendData.data.size() << " bytes to "
               << sm->getDatagramLength() << " bytes");
      buffer = reinterpret_cast<const char*>(sm->getDatagramMessage());
      expected = (int)sm->getDatagramLength();
   }
#endif

   ERR_clear_error();
   const int count = SSL_write(connection.mSsl, buffer, expected);
   if (count != expected)
   {
      const int err = SSL_get_error(connection.mSsl, count);
      InfoLog(<< "DTLS write failed, sending " << expected << " bytes to " << sendData.destination
              << ", error=" << err << ": " << getOpenSSLErrors());
      fail(sendData.transactionId);
      ++mTxFailCnt;
   }
}

#endif /* USE_DTLS */
#endif /* USE_SSL */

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
