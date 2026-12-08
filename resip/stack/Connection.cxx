#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include "rutil/ResipAssert.h"
#include "rutil/Socket.hxx"
#include "rutil/Logger.hxx"
#include "resip/stack/Connection.hxx"
#include "resip/stack/ConnectionManager.hxx"
#include "resip/stack/InteropHelper.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/TcpBaseTransport.hxx"

#ifdef USE_SSL
#include "resip/stack/ssl/Security.hxx"
#endif

#ifdef WIN32
#include <Mswsock.h>
#endif

#ifdef USE_SIGCOMP
#include <osc/Stack.h>
#include <osc/SigcompMessage.h>
#endif

using namespace resip;

volatile bool Connection::mEnablePostConnectSocketFuncCall = false;

#define RESIPROCATE_SUBSYSTEM Subsystem::TRANSPORT

Connection::Connection(Transport* transport,const Tuple& who, Socket socket,
                       Compression &compression,
                       bool isServer)
   : ConnectionBase(transport,who,compression),
     mFirstWriteAfterConnectedPending(false),
     mInWritable(false),
     mFlowTimerEnabled(false),
     mPollItemHandle(0),
     mIsServer(isServer),
     mWsCloseReceived(false)
{
   mWho.mFlowKey=(FlowKey)socket;
   InfoLog (<< "Connection::Connection: new connection created to who: " << mWho << ", is server = " << mIsServer);

   if(transport && isWebSocket(transport->transport()))
   {
      mSendingTransmissionFormat = WebSocketHandshake;
      mReceivingTransmissionFormat = WebSocketHandshake;
   }

   if(mWho.mFlowKey && ConnectionBase::transport())
   {
      getConnectionManager().addConnection(this);
   }
}

Connection::~Connection()
{
   if(mWho.mFlowKey && ConnectionBase::transport())
   {
      getConnectionManager().removeConnection(this);
      // remove first then close, since conn manager may need socket
      closeSocket(mWho.mFlowKey);
   }
}

void
Connection::requestWrite(SendData* sendData)
{
   mOutstandingSends.push_back(sendData);
   if (isWritable())
   {
      ensureWritable();
   }
}

void 
Connection::removeFrontOutstandingSend()
{
   delete mOutstandingSends.front();
   mOutstandingSends.pop_front();

   if (mOutstandingSends.empty())
   {
      resip_assert(mInWritable);
      getConnectionManager().removeFromWritable(this);
      mInWritable = false;
   }
}

int
Connection::performWrite()
{
   if(transportWrite())
   {
      // If we get here it means:
      // a. on a previous invocation, SSL_do_handshake wanted to write
      //         (SSL_ERROR_WANT_WRITE)
      // b. now the handshake is complete or it wants to read
      if(mInWritable)
      {
         getConnectionManager().removeFromWritable(this);
         mInWritable = false;
      }
      else
      {
         WarningLog(<<"performWrite invoked while not in write set");
      }
      return 0; // Q. What does this transportWrite() mean?
                // A. It makes the TLS handshake move along after it
                //    was waiting in the write set.
   }

   // If the TLS handshake returned SSL_ERROR_WANT_WRITE again
   // then we could get here without really having something to write
   // so just return, remaining in the write set.
   if(mOutstandingSends.empty())
   {
      // FIXME: this needs to be more elaborate with respect
      // to TLS handshaking but it doesn't appear we can do that
      // without ABI breakage.
      return 0;
   }

   switch(mOutstandingSends.front()->command)
   {
   case SendData::CloseConnection:
      // .bwc. Close this connection.  A WebSocket connection sends a Close frame
      // first: it is framed below, and the connection is closed once it is written.
      // We are the ones closing it, unless this Close answers one from the peer.
      if(!mWsCloseReceived)
      {
         setClosedLocally();
      }
      if(mSendingTransmissionFormat != WebSocketData)
      {
         return -1;
      }
      break;
   case SendData::EnableFlowTimer:
      enableFlowTimer();
      removeFrontOutstandingSend();
      return 0;
      break;
   case SendData::SendWsPong:
      if(mSendingTransmissionFormat != WebSocketData)
      {
         WarningLog(<<"WebSocket Pong queued on a connection that is not a WebSocket, dropping it");
         removeFrontOutstandingSend();
         return 0;
      }
      break;
   default:
      // do nothing
      break;
   }

   const Data& sigcompId = mOutstandingSends.front()->sigcompId;

   if(mSendingTransmissionFormat == Unknown)
   {
      if (sigcompId.size() > 0 && mCompression.isEnabled())
      {
         mSendingTransmissionFormat = Compressed;
      }
      else
      {
         mSendingTransmissionFormat = Uncompressed;
      }
   }
   else if(mSendingTransmissionFormat == WebSocketHandshake)
   {
      mSendingTransmissionFormat = WebSocketData;
      // this is the handshake response, which is HTTP and is sent as it is: marking it
      // stops a retry after a partial write from framing the rest of it
      mOutstandingSends.front()->isAlreadyEncoded = true;
   }
   else if(mSendingTransmissionFormat == WebSocketData &&
           !mOutstandingSends.front()->isAlreadyEncoded)
   {
      // Frame the data, once: it is replaced in place, so the SendData keeps its command,
      // and marked as encoded, so a write retried after a partial write (or
      // SSL_ERROR_WANT_WRITE) sends the same bytes instead of framing them again
      SendData* sd = mOutstandingSends.front();
      uint8_t opcode = WsFrameExtractor::OpBinary;
      if(sd->command == SendData::CloseConnection)
      {
         opcode = WsFrameExtractor::OpClose;
         if(sd->data.empty())
         {
            // a Close we start ourselves: status 1000, normal closure
            static const char normalClosure[2] = { 0x03, (char)0xE8 };
            sd->data = Data(normalClosure, 2);
         }
      }
      else if(sd->command == SendData::SendWsPong)
      {
         opcode = WsFrameExtractor::OpPong;
      }

      const Data& dataRaw = sd->data;
      uint64_t dataSize = 1 + 1 + dataRaw.size();
      uint64_t lSize = (uint64_t)dataRaw.size();
      uint8_t* uBuffer;

      if(lSize > 0x7D && lSize <= 0xFFFF)
      {
         dataSize += 2;
      }
      else if(lSize > 0xFFFF)
      {
         dataSize += 8;
      }

      Data framed(Data::Take, new char[(int)dataSize], (Data::size_type)dataSize);
      resip_assert(framed.data());
      uBuffer = (uint8_t*)framed.data();

      // FIN plus the opcode
      uBuffer[0] = (uint8_t)(0x80 | opcode);
      if(lSize <= 0x7D)
      {
         uBuffer[1] = (uint8_t)lSize;
         uBuffer = &uBuffer[2];
      }
      else if(lSize <= 0xFFFF)
      {
         uBuffer[1] = 0x7E;
         uBuffer[2] = (uint8_t)((lSize >> 8) & 0xFF);
         uBuffer[3] = (uint8_t)(lSize & 0xFF);
         uBuffer = &uBuffer[4];
      }
      else
      {
         uBuffer[1] = 0x7F;
         uBuffer[2] = (uint8_t)((lSize >> 56) & 0xFF);
         uBuffer[3] = (uint8_t)((lSize >> 48) & 0xFF);
         uBuffer[4] = (uint8_t)((lSize >> 40) & 0xFF);
         uBuffer[5] = (uint8_t)((lSize >> 32) & 0xFF);
         uBuffer[6] = (uint8_t)((lSize >> 24) & 0xFF);
         uBuffer[7] = (uint8_t)((lSize >> 16) & 0xFF);
         uBuffer[8] = (uint8_t)((lSize >> 8) & 0xFF);
         uBuffer[9] = (uint8_t)(lSize & 0xFF);
         uBuffer = &uBuffer[10];
      }

      memcpy(uBuffer, dataRaw.data(), dataRaw.size());
      sd->data.takeBuf(framed);
      sd->isAlreadyEncoded = true;
   }

#ifdef USE_SIGCOMP
   // Perform compression here, if appropriate
   if (mSendingTransmissionFormat == Compressed
       && !(mOutstandingSends.front()->isAlreadyEncoded))
   {
      const Data& uncompressed = mOutstandingSends.front()->data;
      osc::SigcompMessage *sm = 
        mSigcompStack->compressMessage(uncompressed.data(), uncompressed.size(),
                                       sigcompId.data(), sigcompId.size(),
                                       true);
      DebugLog (<< "Compressed message from "
                << uncompressed.size() << " bytes to " 
                << sm->getStreamLength() << " bytes");

      SendData *oldSd = mOutstandingSends.front();
      SendData *newSd = new SendData(oldSd->destination,
                                     Data(sm->getStreamMessage(),
                                          sm->getStreamLength()),
                                     oldSd->transactionId,
                                     oldSd->sigcompId,
                                     true);
      mOutstandingSends.front() = newSd;
      delete oldSd;
      delete sm;
   }
#endif

   // Note:  The first time the socket is available for write, is when the TCP connect call is completed
   if (mFirstWriteAfterConnectedPending)
   {
      mFirstWriteAfterConnectedPending = false;  // reset

      // Notify all outstanding sends that we are now connected - stops the TCP Connection timer for all transactions
      for (std::list<SendData*>::iterator it = mOutstandingSends.begin(); it != mOutstandingSends.end(); it++)
      {
         mTransport->setTcpConnectState((*it)->transactionId, TcpConnectState::Connected);
      }
      if (mEnablePostConnectSocketFuncCall)
      {
          mTransport->applySocketOptions(getSocket());
      }
   }

   const Data& data = mOutstandingSends.front()->data;
   int nBytes = write(data.data() + mSendPos,int(data.size() - mSendPos));

   //DebugLog (<< "Tried to send " << data.size() - mSendPos << " bytes, sent " << nBytes << " bytes");

   if (nBytes < 0)
   {
      //fail(data.transactionId);
      InfoLog(<< "Write failed on socket: " << this->getSocket() << " " << mWho << ", closing connection");
      return -1;
   }
   else if (nBytes == 0)
   {
      // Nothing was written - likely socket buffers are backed up and EWOULDBLOCK was returned
      // no need to do calculations in else statement
      return 0;
   }
   else
   {
      // Safe because of the conditional above ( < 0 ).
      Data::size_type bytesWritten = static_cast<Data::size_type>(nBytes);
      mSendPos += bytesWritten;
      if (mSendPos == data.size())
      {
         mSendPos = 0;
         // only a WebSocket Close gets this far as a CloseConnection
         const bool closeNow = mOutstandingSends.front()->command == SendData::CloseConnection;
         removeFrontOutstandingSend();
         if (closeNow)
         {
            DebugLog(<< "WebSocket Close sent, closing connection: " << mWho);
            return -1;
         }
      }
      return (int)bytesWritten;
   }
}


bool 
Connection::performWrites(unsigned int max)
{
   int res;
   // if max==0, we will overflow into UINT_MAX. This is intentional.
   while((res=performWrite())>0 && !mOutstandingSends.empty() && --max!=0)
   {;}

   if(res<0)
   {
      // error writing, caller should ensure this connection is deleted
      return false;
   }
   return true;
}

void 
Connection::ensureWritable()
{
   if(!mInWritable)
   {
      //assert(!mOutstandingSends.empty()); // empty during TLS handshake
      // therefore must be careful to check mOutstandingSends later
      getConnectionManager().addToWritable(this);
      mInWritable = true;
   }
}

ConnectionManager&
Connection::getConnectionManager() const
{
   TcpBaseTransport* transport = static_cast<TcpBaseTransport*>(ConnectionBase::transport());
   
   return transport->getConnectionManager();
}
            
EncodeStream& 
resip::operator<<(EncodeStream& strm, const resip::Connection& c)
{
   strm << "CONN: " << &c << " " << int(c.getSocket()) << " " << c.mWho;
   return strm;
}

int
Connection::read()
{
   std::pair<char*, size_t> writePair = getWriteBuffer();
   size_t bytesToRead = resipMin(writePair.second, 
                                 static_cast<size_t>(Connection::ChunkSize));
         
   resip_assert(bytesToRead > 0);

   int bytesRead = read(writePair.first, (int)bytesToRead);
   if (bytesRead <= 0)
   {
      return bytesRead;
   }  

   getConnectionManager().touch(this);

#ifdef USE_SIGCOMP
   // If this is the first data we read, determine whether the
   // connection is compressed.
   if(mReceivingTransmissionFormat == Unknown)
   {
     // mBuffer might have been reallocated inside read()
     writePair = getCurrentWriteBuffer();

     if (((writePair.first[0] & 0xf8) == 0xf8) && mCompression.isEnabled())
     {
       mReceivingTransmissionFormat = Compressed;
     }
     else
     {
       mReceivingTransmissionFormat = Uncompressed;
     }
   }

   // SigComp compressed messages are handed very differently
   // than non-compressed messages: they are guaranteed to
   // be framed within SigComp, and each frame contains
   // *exactly* one SIP message. Processing looks a lot like
   // it does for Datagram-oriented transports.

   if (mReceivingTransmissionFormat == Compressed)
   {
     decompressNewBytes(bytesRead);
   }
   else
#endif
   {
      if (mReceivingTransmissionFormat == WebSocketHandshake)
      {
         bool dropConnection = false;
         if(wsProcessHandshake(bytesRead, dropConnection))
         {
            ensureWritable();
            if(performWrites())
            {
               mReceivingTransmissionFormat = WebSocketData;
            }
            else
            {
               // The write failed, returning -1 to the read will cause this connection to get deleted in performReads
               bytesRead = -1;
            }
         }
         else if(dropConnection)
         {
            bytesRead=-1;
         }
      }
      else
      {
         if (mReceivingTransmissionFormat == WebSocketData)
         {
            if(!wsProcessData(bytesRead))
            {
               bytesRead=-1;
            }
         }
         else if(!preparseNewBytes(bytesRead))
         {
            // Iffy; only way we have right now to indicate that this connection has
            // gone away.
            bytesRead=-1;
         }
      }
   }
   return bytesRead;
}

bool 
Connection::performReads(unsigned int max)
{
   int bytesRead;

   // if max==0, we will overflow into UINT_MAX. This is intentional.
   while((bytesRead = read())>0 && --max!=0)
   {
      DebugLog(<< "Connection::performReads() " << " read=" << bytesRead);
   }

   if ( bytesRead < 0 ) 
   {
      DebugLog(<< "Closing connection bytesRead=" << bytesRead);
      delete this;
      return false;
   }
   return true;
}

void
Connection::enableFlowTimer()
{
   if(!mFlowTimerEnabled)
   {
      mFlowTimerEnabled = true;

      // ensure connection is in a FlowTimer LRU list on the connection manager
      getConnectionManager().moveToFlowTimerLru(this);
   }
}

void
Connection::onDoubleCRLF()
{
   // !bwc! TODO might need to make this more efficient.
   // !bwc! Need to make this sigcomp-friendly
   if(InteropHelper::getOutboundVersion()>=8)
   {
      DebugLog(<<"Sending response CRLF (aka pong).");
      requestWrite(new SendData(mWho,Symbols::CRLF,Data::Empty,Data::Empty));
   }
}

void
Connection::onSingleCRLF()
{
   DebugLog(<<"Received response CRLF (aka pong).");
   mTransport->keepAlivePong(mWho);
}

void
Connection::onWsClose(const Data& payload)
{
   // RFC 6455 section 5.5.1: answer with a Close of our own, echoing the peer's
   // status code, then close the TCP connection (performWrite() does both).  The
   // write is queued, so anything already waiting to be sent goes out first.
   // The peer is closing, so requests it has not answered fail (see setClosedLocally()).
   mWsCloseReceived = true;
   SendData* close = new SendData(mWho,
                                  payload.size() >= 2 ? Data(payload.data(), 2) : Data::Empty,
                                  Data::Empty, Data::Empty);
   close->command = SendData::CloseConnection;
   requestWrite(close);
}

void
Connection::onWsPing(const Data& payload)
{
   // RFC 6455 section 5.5.3: a Pong carries the Ping's payload back
   SendData* pong = new SendData(mWho, payload, Data::Empty, Data::Empty);
   pong->command = SendData::SendWsPong;
   requestWrite(pong);
}

bool 
Connection::hasDataToRead()
{
   return true;
}

bool 
Connection::isGood()
{
   return true;
}

bool 
Connection::checkConnectionTimedout()
{
   int errNum = 0;
   int errNumSize = sizeof(errNum);
   if(getsockopt(mWho.mFlowKey, SOL_SOCKET, SO_ERROR, (char *)&errNum, (socklen_t *)&errNumSize) == 0)
   {
      if (errNum == ETIMEDOUT || errNum == EHOSTUNREACH || 
          errNum == ECONNREFUSED || errNum == ECONNABORTED)
      {
         Data failureString;
         {
            DataStream ds(failureString);
            ds << "Exception on socket " << mWho.mFlowKey << " " << mWho << ", errNum=" << errNum << ", err=" << Transport::errorToString(errNum);
         }
         InfoLog(<< failureString << "; closing connection");
         setFailureReason(TransportFailure::ConnectionException, errNum, failureString);
         delete this;
         return true;
      }
      else if (errNum != 0)
      {
         WarningLog(<< "checkConnectionTimedout " << mWho.mFlowKey << " " << mWho << " code: " << errNum << "; ignoring - should we error out?");
      }
   }
   return false;
}

bool 
Connection::isWritable()
{
   return true;
}

/**
    Virtual function of FdPollItemIf, called to process io events
**/
void
Connection::processPollEvent(FdPollEventMask mask) 
{
   /* The original code in ConnectionManager.cxx didn't check
    * for error events unless no writable event. (e.g., writable
    * masked error. Why?)
    */
   if ( mask & FPEM_Error ) 
   {
      Socket fd = getSocket();
      int errNum = getSocketError(fd);
      Data failureString;
      {
         DataStream ds(failureString);
         ds << "Exception on socket " << fd << " " << mWho << ", errNum=" << errNum << ", err=" << Transport::errorToString(errNum);
      }

      InfoLog(<< failureString << "; closing connection");
      setFailureReason(TransportFailure::ConnectionException, errNum, failureString);
      delete this;
      return;
   }
   if ( mask & FPEM_Write ) 
   {
      if(!performWrites())
      {
         delete this;
         return;
      }
   }
   if ( mask & FPEM_Read ) 
   {
       if (!performReads())
       {
           // Just deleted self
           return;
       }
   }
   mTransport->flushStateMacFifo();
}

bool 
Connection::isServer() const
{ 
   return mIsServer; 
}

void 
Connection::invokeAfterSocketCreationFunc() const
{
    mTransport->applySocketOptions(getSocket());
}

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2000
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
