
#if defined(__has_include)
#  if __has_include("rutil/ResipBuildConfig.h")
#    include "rutil/ResipBuildConfig.h"
#  endif
#endif

#ifdef USE_SSL
#ifndef TURNTLSSOCKET_HXX
#define TURNTLSSOCKET_HXX

#include <memory>

#include <asio.hpp>
#include <asio/ssl.hpp>

#include "TurnTcpSocket.hxx"

namespace reTurn {

   class TurnTlsSocket : public TurnTcpSocket
{
public:
   /// validateServerCertificateHostname: check the server certificate is for the host name (or
   /// IP address) passed to connect().  rootCertificatesFile: the PEM file of root certificates
   /// to verify the server certificate with.
   explicit TurnTlsSocket(bool validateServerCertificateHostname,
                          const asio::ip::address& address = UnspecifiedIpAddress, 
                          unsigned short port = 0,
                          const std::string& rootCertificatesFile = "ca.pem");

   virtual unsigned int getSocketDescriptor() { return (unsigned int)mSocket->lowest_layer().native_handle(); }
   virtual  asio::error_code connect(const std::string& address, unsigned short port);

protected:
   virtual asio::error_code rawWrite(const char* buffer, unsigned int size);
   virtual asio::error_code rawWrite(const std::vector<asio::const_buffer>& buffers);

   virtual void readHeader();
   virtual void readBody(unsigned int len);
   virtual void cancelSocket();
   virtual void closeSocket();

private:
   asio::ssl::context mSslContext;
   // Made again for each connection attempt: once a handshake has failed, its SSL object can't
   // be used for another
   std::unique_ptr<asio::ssl::stream<asio::ip::tcp::socket>> mSocket;
   bool mValidateServerCertificateHostname;
};

} 

#endif
#endif

/* ====================================================================

 Copyright (c) 2008-2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 Copyright (c) 2007-2008, Plantronics, Inc.
 All rights reserved.

 Redistribution and use in source and binary forms, with or without
 modification, are permitted provided that the following conditions are 
 met:

 1. Redistributions of source code must retain the above copyright 
    notice, this list of conditions and the following disclaimer. 

 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution. 

 3. Neither the name of Plantronics nor the names of its contributors 
    may be used to endorse or promote products derived from this 
    software without specific prior written permission. 

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS 
 "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT 
 LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR 
 A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT 
 OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, 
 SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT 
 LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, 
 DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY 
 THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT 
 (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE 
 OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

 ==================================================================== */
