#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#if defined(USE_SSL)

#include "resip/stack/ssl/TlsConnection.hxx"
#include "resip/stack/ssl/TlsTransport.hxx"
#include "resip/stack/ssl/Security.hxx"
#include "rutil/Logger.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/DnsUtil.hxx"
#include "rutil/Socket.hxx"

#include <cerrno>
#include <cstdint>
#include <cstring>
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
#include <openssl/bio.h>
#endif

using namespace resip;

#define RESIPROCATE_SUBSYSTEM Subsystem::TRANSPORT

#if defined(USE_SSL) && !defined(WIN32) && defined(MSG_NOSIGNAL)
#define RESIP_NOSIGPIPE_BIO

// OpenSSL's socket BIO writes with write(), which raises SIGPIPE when the peer
// has closed the connection (the close_notify of SSL_shutdown() and every
// SSL_write() end up there), and that kills an application that does not
// ignore the signal.  Linux has no SO_NOSIGPIPE, so this socket BIO writes with
// send() and MSG_NOSIGNAL.  (On Apple platforms SO_NOSIGPIPE covers it too.)
// It does what OpenSSL's socket BIO (bss_sock.c) does otherwise.
namespace
{

// The descriptor is kept in the BIO's data pointer, so creating the BIO
// allocates nothing.  The BIO never closes it: the socket belongs to the
// Connection, and only BIO_NOCLOSE is accepted.
int
bioFd(BIO* bio)
{
   return (int)(intptr_t)BIO_get_data(bio);
}

int
noSigpipeBioCreate(BIO* bio)
{
   BIO_set_data(bio, 0);
   BIO_set_init(bio, 0);
   return 1;
}

int
noSigpipeBioDestroy(BIO* bio)
{
   if (bio == 0)
   {
      return 0;
   }
   BIO_set_data(bio, 0);
   BIO_set_init(bio, 0);
   return 1;
}

int
noSigpipeBioWrite(BIO* bio, const char* buf, int len)
{
   if (buf == 0 || !BIO_get_init(bio))
   {
      return 0;
   }
   errno = 0;
   int ret = (int)::send(bioFd(bio), buf, (size_t)len, MSG_NOSIGNAL);
   BIO_clear_retry_flags(bio);
   if (ret <= 0 && BIO_sock_should_retry(ret))
   {
      BIO_set_retry_write(bio);
   }
   return ret;
}

int
noSigpipeBioPuts(BIO* bio, const char* str)
{
   return noSigpipeBioWrite(bio, str, (int)strlen(str));
}

int
noSigpipeBioRead(BIO* bio, char* buf, int len)
{
   if (buf == 0 || !BIO_get_init(bio))
   {
      return 0;
   }
   errno = 0;
   int ret = (int)::recv(bioFd(bio), buf, (size_t)len, 0);
   BIO_clear_retry_flags(bio);
   if (ret <= 0)
   {
      if (BIO_sock_should_retry(ret))
      {
         BIO_set_retry_read(bio);
      }
#ifdef BIO_FLAGS_IN_EOF
      else if (ret == 0)
      {
         BIO_set_flags(bio, BIO_FLAGS_IN_EOF);
      }
#endif
   }
   return ret;
}

long
noSigpipeBioCtrl(BIO* bio, int cmd, long num, void* ptr)
{
   long ret = 1;
   switch (cmd)
   {
      case BIO_C_SET_FD:
         // As OpenSSL's: the descriptor is *ptr, the close flag is num (only
         // BIO_NOCLOSE)
         if (ptr == 0 || num != BIO_NOCLOSE)
         {
            return 0;
         }
         BIO_set_data(bio, (void*)(intptr_t)*static_cast<int*>(ptr));
         BIO_set_init(bio, 1);
         break;
      case BIO_C_GET_FD:
         if (BIO_get_init(bio))
         {
            if (ptr)
            {
               *static_cast<int*>(ptr) = bioFd(bio);
            }
            ret = bioFd(bio);
         }
         else
         {
            ret = -1;
         }
         break;
      case BIO_CTRL_GET_CLOSE:
         ret = BIO_NOCLOSE;
         break;
      case BIO_CTRL_DUP:
      case BIO_CTRL_FLUSH:
         break;
#ifdef BIO_FLAGS_IN_EOF
      case BIO_CTRL_EOF:
         ret = BIO_test_flags(bio, BIO_FLAGS_IN_EOF) ? 1 : 0;
         break;
#endif
      default:
         ret = 0;
         break;
   }
   return ret;
}

// Created once and never freed: it is used for as long as the process runs
const BIO_METHOD*
noSigpipeBioMethod()
{
   static BIO_METHOD* method = []() -> BIO_METHOD*
   {
      const int index = BIO_get_new_index();
      if (index == -1)
      {
         return 0;
      }
      BIO_METHOD* m = BIO_meth_new(index | BIO_TYPE_SOURCE_SINK | BIO_TYPE_DESCRIPTOR, "resip socket");
      if (m)
      {
         BIO_meth_set_write(m, noSigpipeBioWrite);
         BIO_meth_set_read(m, noSigpipeBioRead);
         BIO_meth_set_puts(m, noSigpipeBioPuts);
         BIO_meth_set_ctrl(m, noSigpipeBioCtrl);
         BIO_meth_set_create(m, noSigpipeBioCreate);
         BIO_meth_set_destroy(m, noSigpipeBioDestroy);
      }
      return m;
   }();
   return method;
}

// Like BIO_new_socket(fd, BIO_NOCLOSE), without the SIGPIPE
BIO*
newNoSigpipeSocketBio(int fd)
{
   const BIO_METHOD* method = noSigpipeBioMethod();
   if (method == 0)
   {
      return 0;
   }
   BIO* bio = BIO_new(method);
   if (bio == 0)
   {
      return 0;
   }
   BIO_set_fd(bio, fd, BIO_NOCLOSE);
   return bio;
}

}
#endif

#if defined(USE_SSL)
// The peer's address and port, for log lines - ie: 192.0.2.1:5061 or [2001:db8::1]:5061
static Data
peerAddress(const Tuple& who)
{
   Data host = who.presentationFormat();
   Data address;
   {
      DataStream ds(address);
      if (host.find(":") != Data::npos)
      {
         ds << "[" << host << "]:" << who.getPort();
      }
      else
      {
         ds << host << ":" << who.getPort();
      }
   }
   return address;
}
#endif

TlsConnection::TlsConnection(Transport* transport, const Tuple& tuple,
   Socket fd, Security* security,
   bool server, Data domain, SecurityTypes::SSLType sslType,
   Compression& compression) :
   Connection(transport, tuple, fd, compression, server),
   mServer(server),
   mSecurity(security),
   mSslType(sslType),
   mDomain(domain)
{
#if defined(USE_SSL)
   InfoLog(<< "Creating TLS connection for domain " << mDomain << " " << tuple << " on " << fd);

   mSsl = NULL;
   mBio = NULL;

   if (mServer)
   {
      DebugLog(<< "Trying to form TLS connection - acting as server");
      if (mDomain.empty())
      {
         ErrLog(<< "Tranport was not created with a server domain so can not act as server");
         throw Security::Exception("Trying to act as server but no domain specified",
            __FILE__, __LINE__);
      }
   }
   else
   {
      DebugLog(<< "Trying to form TLS connection - acting as client");
   }
   resip_assert(mSecurity);

   TlsBaseTransport* t = dynamic_cast<TlsBaseTransport*>(transport);
   resip_assert(t);

   SSL_CTX* ctx = t->getCtx();
   resip_assert(ctx);

   mSsl = SSL_new(ctx);
   resip_assert(mSsl);

   resip_assert(mSecurity);

   if (mServer)
   {
      // clear SSL_VERIFY_PEER|SSL_VERIFY_CLIENT_ONCE set in SSL_CTX if we are a server
      int verify_mode = SSL_VERIFY_PEER;
      switch (t->getClientVerificationMode())
      {
         case SecurityTypes::None:
            verify_mode = SSL_VERIFY_NONE;
            DebugLog(<< "Not expecting client certificate");
            break;
         case SecurityTypes::Optional:
            verify_mode = SSL_VERIFY_PEER;
            DebugLog(<< "Optional client certificate mode");
            break;
         case SecurityTypes::Mandatory:
            verify_mode = SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT;
            DebugLog(<< "Mandatory client certificate mode");
            break;
         default:
            resip_assert(0);
      }
      SSL_set_verify(mSsl, verify_mode, 0);  // Modify verify flags, but leave callback same as set in Security.cxx
   }

#if defined(RESIP_NOSIGPIPE_BIO)
   mBio = newNoSigpipeSocketBio((int)fd);
#else
   mBio = BIO_new_socket((int)fd, 0/*close flag*/);
#endif
   if (!mBio)
   {
      throw Transport::Exception("Failed to create OpenSSL BIO for socket",
         __FILE__, __LINE__);
   }

   SSL_set_bio(mSsl, mBio, mBio);
   // Set application/ex data on context so that this Connection can be queried in certificate validation callback
   SSL_set_ex_data(mSsl, BaseSecurity::getResipConnectionExDataIdx(), this);

   mTlsState = Initial;
   mHandShakeWantsRead = false;

#endif // USE_SSL
}

TlsConnection::~TlsConnection()
{
#if defined(USE_SSL)
   // Only send a close_notify on a connection that is up: OpenSSL says not to
   // call SSL_shutdown() after a fatal error, and one before the handshake has
   // finished just fails and logs an error
   if (mTlsState == Up)
   {
      ERR_clear_error();
      int ret = SSL_shutdown(mSsl);
      if (ret < 0)
      {
         int err = SSL_get_error(mSsl, ret);
         switch (err)
         {
            case SSL_ERROR_WANT_READ:
            case SSL_ERROR_WANT_WRITE:
            case SSL_ERROR_NONE:
               // WANT_READ or WANT_WRITE can arise for bi-directional shutdown on
               // non-blocking sockets, safe to ignore
               StackLog(<< "Got TLS shutdown error condition of " << err);
               break;

            case SSL_ERROR_SYSCALL:
            {
               // The close_notify could not be sent: the socket has failed, almost
               // always because the peer has gone (its process ended, or it reset
               // the connection).  The connection is being torn down anyway, so
               // there is nothing to act on.
               const int e = getErrno();
               InfoLog(<< "TLS close_notify not sent, the connection has already failed"
                       << (e ? ": socket error=" : "") << (e ? Data(e) + " " + Transport::errorToString(e) : Data::Empty)
                       << ", peer=" << peerAddress(who()));
               ERR_clear_error();
               break;
            }

            default:
               handleOpenSSLErrorQueue(ret, err, "SSL_shutdown");
         }
      }
   }
   SSL_free(mSsl);
#endif // USE_SSL
}

const char*
TlsConnection::fromState(TlsConnection::TlsState s)
{
   switch(s)
   {
      case Initial: return "Initial"; break;
      case Handshaking: return "Handshaking"; break;
      case Broken: return "Broken"; break;
      case Up: return "Up"; break;
   }
   resip_assert(false);
   return "????";
}

TlsConnection::TlsState
TlsConnection::checkState()
{
#if defined(USE_SSL)
   //DebugLog(<<"state is " << fromTlsState(mTlsState));

   if (mTlsState == Up || mTlsState == Broken)
   {
      return mTlsState;
   }

   int handshakeRet = 0;

   ERR_clear_error();

   if (mTlsState != Handshaking)
   {
      if (mServer)
      {
         DebugLog(<< "TLS handshake starting (server mode)");
         SSL_set_accept_state(mSsl);
         mTlsState = Handshaking;
      }
      else
      {
         const Data& targetDomain = who().getTargetDomain();
         // RFC 6066 section 3: SNI carries a host name, never an IP address.
         // SSL_set_tlsext_host_name() also fails for an empty name, and the
         // error it leaves queued would make SSL_get_error() report the
         // handshake below as failed.
         if (!targetDomain.empty() && !DnsUtil::isIpAddress(targetDomain))
         {
            DebugLog(<< "TLS handshake starting (client mode), SNI=" << targetDomain);
            if (SSL_set_tlsext_host_name(mSsl, targetDomain.c_str()) != 1)
            {
               WarningLog(<< "Failed to set SNI " << targetDomain << ", continuing without it");
               ERR_clear_error();
            }
         }
         else
         {
            DebugLog(<< "TLS handshake starting (client mode), no SNI for target <" << targetDomain << ">");
         }
         SSL_set_connect_state(mSsl);
         mTlsState = Handshaking;
      }
   }

   mHandShakeWantsRead = false;
   handshakeRet = SSL_do_handshake(mSsl);

   if (handshakeRet <= 0)
   {
      int err = SSL_get_error(mSsl, handshakeRet);

      switch (err)
      {
         case SSL_ERROR_WANT_READ:
            StackLog(<< "TLS handshake want read");
            mHandShakeWantsRead = true;
            return mTlsState;

         case SSL_ERROR_WANT_WRITE:
            StackLog(<< "TLS handshake want write");
            ensureWritable();
            return mTlsState;

         case SSL_ERROR_ZERO_RETURN:
            StackLog(<< "TLS connection closed cleanly");
            return mTlsState;

         case SSL_ERROR_WANT_CONNECT:
            StackLog(<< "BIO not connected, try later");
            return mTlsState;

         case SSL_ERROR_WANT_ACCEPT:
            StackLog(<< "TLS connection want accept");
            return mTlsState;

         case SSL_ERROR_WANT_X509_LOOKUP:
            DebugLog(<< "Try later / SSL_ERROR_WANT_X509_LOOKUP");
            return mTlsState;

         default:
            TransportFailure::FailureReason failureReason = TransportFailure::ConnectionException;
            int failureSubCode = 0;
            Data failureString;
            DataStream ds(failureString);
            bool addToAdditionalFailureStrings = true;
            ds << "TLS handshake failed (" << (mServer ? "server" : "client") << " mode), peer=" << peerAddress(who());
            if (!mServer)
            {
               ds << ", target domain: <" << who().getTargetDomain() << ">";
            }
            ds << ": ";
            if (err == SSL_ERROR_SYSCALL)
            {
               int e = getErrno();
               switch (e)
               {
                  case EINTR:
                  case EAGAIN:
#if EAGAIN != EWOULDBLOCK
                  case EWOULDBLOCK:  // Treat EGAIN and EWOULDBLOCK as the same: http://stackoverflow.com/questions/7003234/which-systems-define-eagain-and-ewouldblock-as-different-values
#endif
                     StackLog(<< "try later: " << e);
                     return mTlsState;
               }
               ds << "socket error=" << e << ": " << Transport::errorToString(e);
               failureSubCode = e;
               if (e == 0)
               {
                  TlsBaseTransport* t = dynamic_cast<TlsBaseTransport*>(transport());
                  resip_assert(t);
                  if (mServer && t->getClientVerificationMode() != SecurityTypes::None)
                  {
                     ds << ", client may have disconnected to prompt for user certificate, because it can't supply a certificate (verification mode == " << (t->getClientVerificationMode() == SecurityTypes::Mandatory ? "Mandatory" : "Optional") << " for this transport) or because it does not support using client certificates";
                  }
               }
            }
            else if (err == SSL_ERROR_SSL)
            {
               ds << "SSL cipher or certificate failure(SSL_ERROR_SSL), note: ";
               int verifyErrorCode = SSL_get_verify_result(mSsl);
               switch (verifyErrorCode)
               {
                  case X509_V_OK:
                  {
                     // OpenSSL docs:  If no peer certificate was presented, the returned result code is X509_V_OK. 
                     // This is because no verification error occurred, it does however not indicate success.
#if OPENSSL_VERSION_NUMBER < 0x30000000L
                     X509* peerCert = SSL_get_peer_certificate(mSsl);
#else
                     X509* peerCert = SSL_get1_peer_certificate(mSsl);
#endif
                     if (peerCert)
                     {
                        ds << "peer supplied a certificate, it has either not been checked or it was checked successfully";
                        X509_free(peerCert);
                     }
                     else
                     {
                        ds << "peer did not supply a certificate";
                     }
                     break;
                  }

                  default:
                     ds << "peer certificate validation failure: " << X509_verify_cert_error_string(verifyErrorCode);
                     // We will have failure strings already added from the certificate validation callback already (Security.cxx), 
                     // adding errors from the SSL error queue doesn't appear to provide any additional information - disable it
                     addToAdditionalFailureStrings = false;
                     break;
               }
               if (mServer)
               {
                  TlsBaseTransport* t = dynamic_cast<TlsBaseTransport*>(transport());
                  resip_assert(t);
                  if (t->getClientVerificationMode() == SecurityTypes::Mandatory)
                  {
                     ds << "; mandatory client certificate verification required";
                  }
               }
               failureReason = TransportFailure::CertValidationFailure;
               failureSubCode = verifyErrorCode;
            }
            else
            {
               ds << "unhandled SSL_get_error result: " << err;
               failureSubCode = err;
            }
            if (mServer)
            {
               const char* sni = SSL_get_servername(mSsl, TLSEXT_NAMETYPE_host_name);
               ds << "; SNI received: " << (sni ? sni : "<none>");
            }
            ds.flush();
            ErrLog(<< failureString);
            handleOpenSSLErrorQueue(handshakeRet, err, "SSL_do_handshake", addToAdditionalFailureStrings);
            setFailureReason(failureReason, failureSubCode, failureString);
            mBio = NULL;
            mTlsState = Broken;
            return mTlsState;
      }
   }
   else // handshakeRet > 1
   {
      if (mServer)
      {
         const char* sni = SSL_get_servername(mSsl, TLSEXT_NAMETYPE_host_name);
         mSni = sni ? Data(sni) : Data::Empty;
      }
   }

   // force peer name to get checked and perhaps cert loaded
   computePeerName();

   //post-connection verification: check that certificate name matches domain name
   if (!mServer)
   {
      bool matches = false;
      for (std::list<BaseSecurity::PeerName>::iterator it = mPeerNames.begin(); it != mPeerNames.end(); it++)
      {
         if (BaseSecurity::matchHostName(it->mName, who().getTargetDomain()))
         {
            matches = true;
            break;
         }
      }
      if (!matches)
      {
         mTlsState = Broken;
         mBio = NULL;
         Data failureString;
         {
            DataStream ds(failureString);
            ds << "Certificate name mismatch: trying to connect to <"
               << who().getTargetDomain() << "> at " << peerAddress(who())
               << ", remote cert domain(s) are <"
               << getPeerNamesData() << ">";
         }
         ErrLog(<< failureString);
         setFailureReason(TransportFailure::CertNameMismatch, 0, failureString);
         return mTlsState;
      }
   }

   // One line per connection at Info level - the steps leading up to it are logged at Debug level
   const SSL_CIPHER* cipher = SSL_get_current_cipher(mSsl);
   InfoLog(<< "TLS handshake done (" << (mServer ? "server" : "client") << " mode), peer="
           << peerAddress(who()) << ", "
           << SSL_get_version(mSsl) << " " << (cipher ? SSL_CIPHER_get_name(cipher) : "<no cipher>")
           << (mServer ? ", SNI received: <" : ", target domain: <") << (mServer ? mSni : who().getTargetDomain())
           << ">, peer cert names: <" << getPeerNamesData() << ">");
   mTlsState = Up;
   if (!mOutstandingSends.empty())
   {
      ensureWritable();
   }
#endif // USE_SSL
   return mTlsState;
}

bool
TlsConnection::handleOpenSSLErrorQueue(int ret, unsigned long err, const char* op, bool addToAdditionalFailureStrings)
{
   bool hadReason = false;
   ErrLog(<< op << " error=" << err << ", ret=" << ret << ", peer=" << peerAddress(who()));
   while (true)
   {
      const char* file;
      int line;

#if OPENSSL_VERSION_NUMBER < 0x30000000L
      unsigned long code = ERR_get_error_line(&file, &line);
#else
      unsigned long code = ERR_get_error_all(&file, &line, NULL, NULL, NULL);
#endif
      if (code == 0)
      {
         break;
      }

      char buf[256];
      ERR_error_string_n(code, buf, sizeof(buf));
      Data errorString;
      {
         DataStream ds(errorString);
         ds << "  " << buf << " (file=" << file << ", line=" << line << ")";
      }
      ErrLog(<< errorString);
      if (addToAdditionalFailureStrings)
      {
         addAdditionalFailureString(errorString);
      }
      hadReason = true;
   }
   return hadReason;
}

int
TlsConnection::read(char* buf, int count)
{
#if defined(USE_SSL)
   resip_assert(mSsl);
   resip_assert(buf);

   switch (checkState())
   {
      case Broken:
         return -1;
         break;
      case Up:
         break;
      default:
         return 0;
         break;
   }

   if (!mBio)
   {
      DebugLog(<< "Got TLS read bad bio  ");
      return 0;
   }

   if (!isGood())
   {
      return -1;
   }

   // SSL_get_error() checks this thread's error queue first, so it must be empty before the
   // call: an error something else on this thread left there would otherwise turn a
   // retryable SSL_ERROR_WANT_READ into a fatal SSL_ERROR_SSL
   ERR_clear_error();
   int bytesRead = SSL_read(mSsl, buf, count);
   //StackLog(<< "SSL_read returned " << bytesRead << " bytes [" << Data(Data::Borrow, buf, (bytesRead > 0)?(bytesRead):(0)) << "]");

   if (bytesRead > 0)
   {
      int bytesPending = SSL_pending(mSsl);
      if (bytesPending > 0)
      {
         char* buffer = getWriteBufferForExtraBytes(bytesRead, bytesPending);
         if (buffer)
         {
            //StackLog(<< "reading remaining buffered bytes");
            bytesPending = SSL_read(mSsl, buffer, bytesPending);
            //StackLog(<< "SSL_read returned  " << bytesPending << " bytes [" << Data(Data::Borrow, buffer, (bytesPending > 0)?(bytesPending):(0)) << "]");

            if (bytesPending > 0)
            {
               bytesRead += bytesPending;
            }
            else
            {
               // It's not clear why SSL_read would return an error after SSL_pending returned > 0, however we have
               // seen a case where it has returned 0 with an error of SSL_ERROR_WANT_READ.  So we check the error
               // code returned, and if it is a retyable error, then we proceed with the bytes we already read in the 
               // in the initial SSL_read call.
               // Note:  SSL_read docs say the following: "Old documentation indicated a difference between 0 and -1 (return code), 
               //        and that -1 was retryable. You should instead call SSL_get_error() to find out if it's retryable."
               int err = SSL_get_error(mSsl, bytesPending);
               if (err != SSL_ERROR_WANT_READ &&
                  err != SSL_ERROR_WANT_WRITE &&
                  err != SSL_ERROR_NONE)
               {
                  // Not a retryable error, put the error return code into bytesRead to
                  // be used in the conditional block later in this method.
                  bytesRead = bytesPending;
               }
            }
         }
         else
         {
            resip_assert(0);
         }
      }
      else if (bytesPending < 0)
      {
         int err = SSL_get_error(mSsl, bytesPending);
         handleOpenSSLErrorQueue(bytesPending, err, "SSL_pending");
         return -1;
      }
   }

   if (bytesRead <= 0)
   {
      int err = SSL_get_error(mSsl, bytesRead);
      switch (err)
      {
         case SSL_ERROR_WANT_READ:
         case SSL_ERROR_WANT_WRITE:
         case SSL_ERROR_NONE:
         {
            StackLog(<< "Got TLS read got condition of " << err);
            return 0;
         }
         break;
         case SSL_ERROR_ZERO_RETURN:
         {
            DebugLog(<< "Got SSL_ERROR_ZERO_RETURN (TLS shutdown by peer)");
            return -1;
         }
         break;
         case SSL_ERROR_SYSCALL:
         {
            if (ERR_peek_error() == 0)
            {
               // Nothing from OpenSSL itself: the socket failed, or (OpenSSL 1.1.1)
               // the peer closed the connection without a TLS close_notify
               const int e = getErrno();
               if (bytesRead == 0 || e == 0)
               {
                  InfoLog(<< "TLS connection closed by the peer without a close_notify, peer=" << peerAddress(who()));
               }
               else
               {
                  InfoLog(<< "TLS read failed, socket error=" << e << ": " << Transport::errorToString(e) << ", peer=" << peerAddress(who()));
               }
               return -1;
            }
            handleOpenSSLErrorQueue(bytesRead, err, "SSL_read");
            return -1;
         }
         break;
         default:
         {
#if defined(SSL_R_UNEXPECTED_EOF_WHILE_READING)
            // How OpenSSL 3 reports a peer closing without a TLS close_notify
            if (err == SSL_ERROR_SSL &&
                ERR_GET_REASON(ERR_peek_error()) == SSL_R_UNEXPECTED_EOF_WHILE_READING)
            {
               InfoLog(<< "TLS connection closed by the peer without a close_notify, peer=" << peerAddress(who()));
               ERR_clear_error();
               return -1;
            }
#endif
            handleOpenSSLErrorQueue(bytesRead, err, "SSL_read");
            return -1;
         }
         break;
      }
      resip_assert(0);
   }
   StackLog(<< "SSL bytesRead=" << bytesRead);
   return bytesRead;
#endif // USE_SSL
   return -1;
}

bool
TlsConnection::transportWrite()
{
   switch(mTlsState)
   {
      case Handshaking:
      case Initial:
         checkState();
         if (mTlsState == Handshaking)
         {
            DebugLog(<< "transportWrite in Handshaking state, remove from write: " << (mHandShakeWantsRead ? "true" : "false"));
            return mHandShakeWantsRead;
         }
         else
         {
            DebugLog(<< "transportWrite in Initial state (Handshake complete), calling write");
         }
      case Up:
      case Broken:
      default:
         DebugLog(<< "transportWrite in " << fromState(mTlsState) << " state, calling write");
   }
   return false;
}

int
TlsConnection::write(const char* buf, int count)
{
#if defined(USE_SSL)
   resip_assert(mSsl);
   resip_assert(buf);
   int ret;

   switch (checkState())
   {
      case Broken:
         return -1;
         break;
      case Up:
         break;
      default:
         DebugLog(<< "Tried to Tls write, but connection state is not Up");
         return 0;
         break;
   }

   if (!mBio)
   {
      DebugLog(<< "Got TLS write bad bio");
      return 0;
   }

   if (count <= 0)
   {
      // SSL_write() returns 0 for this too, which would read as a failure below
      return 0;
   }

   ERR_clear_error();  // SSL_get_error() needs an empty error queue - see read()
   ret = SSL_write(mSsl, (const char*)buf, count);
   if (ret <= 0)  // 0 is a failure too: SSL_get_error() says whether it can be retried
   {
      int err = SSL_get_error(mSsl, ret);
      switch (err)
      {
         case SSL_ERROR_WANT_READ:
         case SSL_ERROR_WANT_WRITE:
         case SSL_ERROR_NONE:
         {
            StackLog(<< "Got TLS write got condition of " << err);
            return 0;
         }
         break;
         case SSL_ERROR_ZERO_RETURN:
         {
            DebugLog(<< "Got SSL_ERROR_ZERO_RETURN (TLS shutdown by peer)");
            return -1;
         }
         break;
         default:
         {
            handleOpenSSLErrorQueue(ret, err, "SSL_write");
            return -1;
         }
         break;
      }
   }

   Data monkey(Data::Borrow, buf, count);
   StackLog(<< "Did TLS write " << ret << " " << count << " " << "[[" << monkey << "]]");

   return ret;
#endif // USE_SSL
   return -1;
}

bool
TlsConnection::hasDataToRead() // has data that can be read 
{
#if defined(USE_SSL)
   //hack (for now)
   if (mTlsState == Initial)
      return false;

   if (checkState() != Up)
   {
      return false;
   }

   int p = SSL_pending(mSsl);
   //DebugLog(<<"hasDataToRead(): " <<p);
   return (p > 0);
#else // USE_SSL
   return false;
#endif 
}

bool
TlsConnection::isGood() // has data that can be read 
{
#if defined(USE_SSL)
   if (mBio == 0)
   {
      return false;
   }

   int mode = SSL_get_shutdown(mSsl);
   if (mode < 0)
   {
      int err = SSL_get_error(mSsl, mode);
      handleOpenSSLErrorQueue(mode, err, "SSL_get_shutdown");
      return false;
   }

   if (mode != 0)
   {
      return false;
   }

#endif
   return true;
}

bool
TlsConnection::isUsableFor(const Tuple& dest) const
{
#if defined(USE_SSL)
   // On a connection we opened, the certificate was checked against the domain it was opened
   // for.  Another domain can have the same address, so it needs a check of its own (which
   // fails until the handshake is done).  There is no domain to check for a response, or when
   // a URI has an IP address, eg. one from a Record-Route.
   const Data& targetDomain = dest.getTargetDomain();
   if (mServer || targetDomain.empty() || DnsUtil::isIpAddress(targetDomain) ||
       isEqualNoCase(targetDomain, mWho.getTargetDomain()))
   {
      return true;
   }

   for (const BaseSecurity::PeerName& peerName : mPeerNames)
   {
      if (BaseSecurity::matchHostName(peerName.mName, targetDomain))
      {
         return true;
      }
   }
   DebugLog(<< "Not using the TLS connection to " << peerAddress(mWho) << " for <" << targetDomain
            << ">, remote cert domain(s) are <" << getPeerNamesData() << ">");
   return false;
#else
   return true;
#endif // USE_SSL
}

bool
TlsConnection::isWritable()
{
#if defined(USE_SSL)
   switch (mTlsState)
   {
      case Handshaking:
         return mHandShakeWantsRead ? false : true;
      case Initial:
      case Up:
         return isGood();
      default:
         return false;
   }
   //dragos -- to remove
   DebugLog(<< "Current state: " << fromState(mTlsState));
   //end dragos
#endif 
   return false;
}

void
TlsConnection::getPeerNames(std::list<Data>& peerNames) const
{
   for (std::list<BaseSecurity::PeerName>::const_iterator it = mPeerNames.begin(); it != mPeerNames.end(); it++)
   {
      peerNames.push_back(it->mName);
   }
}

Data
TlsConnection::getPeerNamesData() const
{
   Data peerNamesString;
   for (std::list<BaseSecurity::PeerName>::const_iterator it = mPeerNames.begin(); it != mPeerNames.end(); it++)
   {
      if (it == mPeerNames.begin())
      {
         peerNamesString += it->mName;
      }
      else
      {
         peerNamesString += ", " + it->mName;
      }
   }
   return peerNamesString;
}

void
TlsConnection::computePeerName()
{
#if defined(USE_SSL)
   Data commonName;

   resip_assert(mSsl);

   if (!mBio)
   {
      ErrLog(<< "bad bio");
      return;
   }

   // print session info
   const SSL_CIPHER* ciph;
   ciph = SSL_get_current_cipher(mSsl);
   DebugLog(<< "TLS session set up with "
            << SSL_get_version(mSsl) << " "
            << SSL_CIPHER_get_version(ciph) << " "
            << SSL_CIPHER_get_name(ciph) << " ");

   // get the certificate if other side has one
#if OPENSSL_VERSION_NUMBER < 0x30000000L
   X509* cert = SSL_get_peer_certificate(mSsl);
#else
   X509* cert = SSL_get1_peer_certificate(mSsl);
#endif
   if (!cert)
   {
      DebugLog(<< "No peer certificate in TLS connection");
      return;
   }

   // check that this certificate is valid 
   if (X509_V_OK != SSL_get_verify_result(mSsl))
   {
      DebugLog(<< "Peer certificate in TLS connection is not valid");
      X509_free(cert); cert = NULL;
      return;
   }

   TlsBaseTransport* t = dynamic_cast<TlsBaseTransport*>(mTransport);
   resip_assert(t);

   mPeerNames.clear();
   BaseSecurity::getCertNames(cert, mPeerNames, t->isUseEmailAsSIP());
   if (mPeerNames.empty())
   {
      ErrLog(<< "Invalid certificate: no subjectAltName/CommonName found");
      X509_free(cert); cert = NULL;
      return;
   }

   if (!mServer)
   {
      // add the certificate to the Security store
      unsigned char* buf = NULL;
      int len = i2d_X509(cert, &buf);
      if (len > 0)
      {
         Data derCert(buf, len);
         for (std::list<BaseSecurity::PeerName>::iterator it = mPeerNames.begin(); it != mPeerNames.end(); it++)
         {
            if (!mSecurity->hasDomainCert(it->mName, false /* logErrors? */))
            {
               mSecurity->addDomainCertDER(it->mName, derCert);
            }
         }
      }
      OPENSSL_free(buf); buf = NULL;
   }

   X509_free(cert); cert = NULL;
#endif // USE_SSL
}

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2000-2005 Vovida Networks, Inc.  All rights reserved.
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
