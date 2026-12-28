#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <memory>

#include "rutil/Logger.hxx"
#include "resip/stack/ConnectionBase.hxx"
#include "resip/stack/WsConnectionBase.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/WsDecorator.hxx"
#include "resip/stack/Cookie.hxx"
#include "resip/stack/WsBaseTransport.hxx"
#include "resip/stack/WsCookieContext.hxx"
#include "resip/stack/WsCookieContextFactory.hxx"
#include "resip/stack/Symbols.hxx"
#include "rutil/Sha1.hxx"

#ifdef USE_SSL
#include "resip/stack/ssl/Security.hxx"
#include "resip/stack/ssl/TlsConnection.hxx"
#endif

#include "rutil/DigestStream.hxx"

#ifdef USE_SIGCOMP
#include <osc/Stack.h>
#include <osc/TcpStream.h>
#include <osc/SigcompMessage.h>
#include <osc/StateChanges.h>
#endif

using namespace resip;

#define RESIPROCATE_SUBSYSTEM Subsystem::TRANSPORT

char 
ConnectionBase::connectionStates[ConnectionBase::MAX][32] = { "NewMessage", "ReadingHeaders", "PartialBody" };

#ifndef RESIP_SIP_MSG_MAX_BYTES
#define RESIP_SIP_MSG_MAX_BYTES  10485760
#endif

size_t
ConnectionBase::messageSizeMax = RESIP_SIP_MSG_MAX_BYTES;

ConnectionBase::ConnectionBase(Transport* transport, const Tuple& who, Compression &compression)
   : mSendPos(0),
     mTransport(transport),
     mWho(who),
     mFailureReason(TransportFailure::None),
     mFailureSubCode(0),
     mClosedLocally(false),
     mCompression(compression),
// NO: #ifdef USE_SIGCOMP // class def doesn't decl members conditionally
     mSigcompStack(0),
     mSigcompFramer(0),
// NO: #endif
     mSendingTransmissionFormat(Unknown),
     mReceivingTransmissionFormat(Unknown),
     mMessage(0),
     mBuffer(0),
     mBufferPos(0),
     mBufferSize(0),
     mWsFrameExtractor((Data::size_type)messageSizeMax),
     mLastUsed(Timer::getTimeMs()),
     mConnState(NewMessage)
{
   DebugLog (<< "ConnectionBase::ConnectionBase, who: " << mWho << " " << this);
#ifdef USE_SIGCOMP
   if (mCompression.isEnabled())
   {
      DebugLog (<< "Compression enabled for connection, who: " << mWho << " " << this);
      mSigcompStack = new osc::Stack(mCompression.getStateHandler());
      mCompression.addCompressorsToStack(mSigcompStack);
   }
   else
   {
      DebugLog (<< "Compression disabled for connection, who: " << mWho << " " << this);
   }
#else
   DebugLog (<< "No compression library available, who: " << mWho << " " << this);
#endif

   if(mTransport) 
   {
      mWho.mTransportKey = mTransport->getKey();
   }
}

ConnectionBase::~ConnectionBase()
{
   if(mTransport)
   {
      mTransport->flowTerminated(mWho, mFailureReason, mFailureSubCode, mFailureString, mAdditionalFailureStrings, mClosedLocally);
   }

   while (!mOutstandingSends.empty())
   {
      SendData* sendData = mOutstandingSends.front();
      if (mTransport)
      {
         mTransport->fail(sendData->transactionId,
            mFailureReason ? mFailureReason : TransportFailure::ConnectionUnknown,
            mFailureSubCode);
      }
      delete sendData;
      mOutstandingSends.pop_front();
   }
   delete [] mBuffer;
   delete mMessage;
#ifdef USE_SIGCOMP
   delete mSigcompStack;
#endif

   DebugLog (<< "ConnectionBase::~ConnectionBase, who: " << mWho << " " << this);
}

void
ConnectionBase::setFailureReason(TransportFailure::FailureReason failReason, int subCode, const Data& failureString)
{
   if (failReason > mFailureReason)
   {
      mFailureReason = failReason;
      mFailureSubCode = subCode;
      mFailureString = failureString;
   }
}

void
ConnectionBase::addAdditionalFailureString(const Data& additionalFailureString)
{
   mAdditionalFailureStrings.push_back(additionalFailureString);
}

FlowKey
ConnectionBase::getFlowKey() const
{
   return mWho.mFlowKey;
}

bool
ConnectionBase::preparseNewBytes(int bytesRead)
{
   DebugLog(<< "In State: " << connectionStates[mConnState] << ", who: " << mWho << " " << this); 
   
  start:   // If there is an overhang come back here, effectively recursing
   
   switch(mConnState)
   {
      case NewMessage:
      {
         if (bytesRead >= 4 && strncmp(mBuffer + mBufferPos, Symbols::CRLFCRLF, 4) == 0)
         {
            DebugLog(<< "Got incoming double-CRLF keepalive (aka ping), who: " << mWho << " " << this);
            mBufferPos += 4;
            bytesRead -= 4;
            onDoubleCRLF();
            if (bytesRead)
            {
               goto start;
            }
            else
            {
               delete [] mBuffer;
               mBuffer = 0;
               return true;
            }
         }
         else if (bytesRead >= 2 && strncmp(mBuffer + mBufferPos, Symbols::CRLF, 2) == 0)
         {
            //DebugLog(<< "Got incoming CRLF keepalive response (aka pong), who: " << mWho << " " << this);
            mBufferPos += 2;
            bytesRead -= 2;
            onSingleCRLF();
            if (bytesRead)
            {
               goto start;
            }
            else
            {
               delete [] mBuffer;
               mBuffer = 0;
               return true;
            }
         }

         resip_assert(mTransport);
         mMessage = new SipMessage(&mTransport->getTuple());
         
         DebugLog(<< "ConnectionBase::process setting source, who: " << mWho << " " << this);
         mMessage->setSource(mWho);
         mMessage->setTlsDomain(mTransport->tlsDomain());
         mMessage->setConnectionInfo(getConnectionInfo());
         mMsgHeaderScanner.prepareForMessage(mMessage);
         // Fall through to the next case.
      }
      case ReadingHeaders:
      {
         unsigned int chunkLength = (unsigned int)mBufferPos + bytesRead;
         char *unprocessedCharPtr;
         MsgHeaderScanner::ScanChunkResult scanChunkResult =
            mMsgHeaderScanner.scanChunk(mBuffer,
                                        chunkLength,
                                        &unprocessedCharPtr);
         if (scanChunkResult == MsgHeaderScanner::scrError)
         {
            //.jacob. Not a terribly informative warning.
            WarningLog(<< "Discarding preparse, who: " << mWho << " " << this);
            delete [] mBuffer;
            mBuffer = 0;
            delete mMessage;
            mMessage = 0;
            mConnState = NewMessage;
            return false;
         }

         if (mMsgHeaderScanner.getHeaderCount() > 1024)
         {
            WarningLog(<< "Discarding preparse; too many headers, who: " << mWho << " " << this);
            delete [] mBuffer;
            mBuffer = 0;
            delete mMessage;
            mMessage = 0;
            mConnState = NewMessage;
            return false;
         }

         unsigned int numUnprocessedChars = 
            (unsigned int)((mBuffer + chunkLength) - unprocessedCharPtr);

         if(numUnprocessedChars > ConnectionBase::ChunkSize &&
            scanChunkResult == MsgHeaderScanner::scrNextChunk)
         {
            WarningLog(<< "Discarding preparse; header-field-value (or "
                        "header name) too long, who: " << mWho << " " << this);
            delete [] mBuffer;
            mBuffer = 0;
            delete mMessage;
            mMessage = 0;
            mConnState = NewMessage;
            return false;
         }

         if(numUnprocessedChars==chunkLength)
         {
            // .bwc. MsgHeaderScanner wasn't able to parse anything useful;
            // don't bother mMessage yet, but make more room in mBuffer.
            size_t size = numUnprocessedChars*3/2;
            if (size < ConnectionBase::ChunkSize)
            {
               size = ConnectionBase::ChunkSize;
            }
            char* newBuffer = 0;
            try
            {
               newBuffer=MsgHeaderScanner::allocateBuffer(size);
            }
            catch(std::bad_alloc&)
            {
               ErrLog(<<"Failed to alloc a buffer during preparse, who: " << mWho << " " << this);
               return false;
            }
            memcpy(newBuffer, unprocessedCharPtr, numUnprocessedChars);
            delete [] mBuffer;
            mBuffer = newBuffer;
            mBufferPos = numUnprocessedChars;
            mBufferSize = size;
            mConnState = ReadingHeaders;
            return true;
         }

         mMessage->addBuffer(mBuffer);
         mBuffer=0;

         if (scanChunkResult == MsgHeaderScanner::scrNextChunk)
         {
            // Message header is incomplete...
            if (numUnprocessedChars == 0)
            {
               // ...but the chunk is completely processed.
               //.jacob. I've discarded the "assigned" concept.
               //DebugLog(<< "Data assigned, not fragmented, not complete");
               try
               {
                  mBuffer = MsgHeaderScanner::allocateBuffer(ChunkSize);
               }
               catch(std::bad_alloc&)
               {
                  ErrLog(<<"Failed to alloc a buffer during preparse, who: " << mWho << " " << this);
                  return false;
               }
               mBufferPos = 0;
               mBufferSize = ChunkSize;
            }
            else
            {
               // ...but some of the chunk must be shifted into the next one.
               size_t size = numUnprocessedChars*3/2;
               if (size < ConnectionBase::ChunkSize)
               {
                  size = ConnectionBase::ChunkSize;
               }
               char* newBuffer = 0;
               try
               {
                  newBuffer = MsgHeaderScanner::allocateBuffer(size);
               }
               catch(std::bad_alloc&)
               {
                  ErrLog(<<"Failed to alloc a buffer during preparse, who: " << mWho << " " << this);
                  return false;
               }
               memcpy(newBuffer, unprocessedCharPtr, numUnprocessedChars);
               mBuffer = newBuffer;
               mBufferPos = numUnprocessedChars;
               mBufferSize = size;
            }
            mConnState = ReadingHeaders;
         }
         else
         {
            size_t contentLength = 0;
            
            try
            {
               // The message header is complete.
               contentLength=mMessage->const_header(h_ContentLength).value();
            }
            catch(resip::BaseException& e)  // Could be SipMessage::Exception or ParseException
            {
               WarningLog(<<"Malformed Content-Length in connection-based transport"
                           ". Not much we can do to fix this, who: " << mWho << " " << this << ": " << e);
               // .bwc. Bad Content-Length. We are hosed.
               delete mMessage;
               mMessage = 0;
               mBuffer = 0;
               // .bwc. mMessage just took ownership of mBuffer, so we don't
               // delete it here. We do zero it though, for completeness.
               //.jacob. Shouldn't the state also be set here?
               return false;
            }
            
            if(contentLength > messageSizeMax || contentLength < 0)
            {
               WarningLog(<<"Content-Length in connection-based "
                           "transport exceeds maximum " << messageSizeMax << ", who: " << mWho << " " << this); 
               delete mMessage;
               mMessage = 0;
               mBuffer = 0;
               // .bwc. mMessage just took ownership of mBuffer, so we don't
               // delete it here. We do zero it though, for completeness.
               //.jacob. Shouldn't the state also be set here?
               return false;
            }

            if (numUnprocessedChars < contentLength)
            {
               // The message body is incomplete.
               DebugLog(<< "partial body received, who: " << mWho << " " << this);
               size_t newSize=resipMin(resipMax((size_t)numUnprocessedChars*3/2,
                                             (size_t)ConnectionBase::ChunkSize),
                                    contentLength);
               char* newBuffer = MsgHeaderScanner::allocateBuffer(newSize);
               memcpy(newBuffer, unprocessedCharPtr, numUnprocessedChars);
               mBufferPos = numUnprocessedChars;
               mBufferSize = newSize;
               mBuffer = newBuffer;
               
               mConnState = PartialBody;
            }
            else
            {
               // Do this stuff BEFORE we kick the message out the door.
               // Remember, deleting or passing mMessage on invalidates our
               // buffer!
               int overHang = numUnprocessedChars - (int)contentLength;

               mConnState = NewMessage;
               mBuffer = 0;
               if (overHang > 0) 
               {
                  // The next message has been partially read.
                  size_t size = overHang*3/2;
                  if (size < ConnectionBase::ChunkSize)
                  {
                     size = ConnectionBase::ChunkSize;
                  }
                  char* newBuffer = MsgHeaderScanner::allocateBuffer(size);
                  memcpy(newBuffer,
                         unprocessedCharPtr + contentLength,
                         overHang);
                  mBuffer = newBuffer;
                  mBufferPos = 0;
                  mBufferSize = size;
                  
                  DebugLog (<< "Extra bytes after message: " << overHang << ", who: " << mWho << " " << this);
                  //DebugLog (<< Data(mBuffer, overHang));
                  
                  bytesRead = overHang;
               }

               // The message body is complete.
               if (contentLength > 0)
                        mMessage->setBody(unprocessedCharPtr, (uint32_t)contentLength);
               CongestionManager::RejectionBehavior b=mTransport->getRejectionBehaviorForIncoming();
               if (b==CongestionManager::REJECTING_NON_ESSENTIAL
                     || (b==CongestionManager::REJECTING_NEW_WORK
                        && mMessage->isRequest()))
               {
                  const uint32_t expectedWait(mTransport->getExpectedWaitForIncoming());
                  // .bwc. If this fifo is REJECTING_NEW_WORK, we will drop
                  // requests but not responses ( ?bwc? is this right for ACK?). 
                  // If we are REJECTING_NON_ESSENTIAL, 
                  // we reject all incoming work, since losing something from the 
                  // wire will not cause instability or leaks (see 
                  // CongestionManager.hxx)
                  
                  // .bwc. This handles all appropriate checking for whether
                  // this is a response or an ACK.
                  std::unique_ptr<SendData> tryLater(transport()->make503(*mMessage, expectedWait));
                  if(tryLater.get())
                  {
                     transport()->send(std::move(tryLater));
                  }
                  delete mMessage; // dropping message due to congestion
                  mMessage = 0;
               }
               else if (!transport()->basicCheck(*mMessage))
               {
                  delete mMessage;
                  mMessage = 0;
               }
               else
               {
                  Transport::stampReceived(mMessage);
                  DebugLog(<< "##Connection, who: " << mWho << " " << this << " received: " << *mMessage);
                  resip_assert( mTransport );
                  mTransport->pushRxMsgUp(mMessage);
                  mMessage = 0;
               }

               if (overHang > 0) 
               {
                  goto start;
               }
            }
         }
         break;
      }
      case PartialBody:
      {
         size_t contentLength = 0;

         try
         {
             contentLength = mMessage->const_header(h_ContentLength).value();
         }
         catch(resip::BaseException& e)  // Could be SipMessage::Exception or ParseException
         {
            WarningLog(<<"Malformed Content-Length in connection-based transport"
                        ". Not much we can do to fix this, who: " << mWho << " " << this << ": " << e);
            // .bwc. Bad Content-Length. We are hosed.
            delete [] mBuffer;
            mBuffer = 0;
            delete mMessage;
            mMessage = 0;
            //.jacob. Shouldn't the state also be set here?
            return false;
         }

         mBufferPos += bytesRead;
         if (mBufferPos >= contentLength)
         {
            size_t overHang = mBufferPos - contentLength;
            char *overHangStart = mBuffer + contentLength;

            mMessage->addBuffer(mBuffer);
            mMessage->setBody(mBuffer, (uint32_t)contentLength);
            mConnState = NewMessage;
            mBuffer = 0;

            if (overHang > 0)
            {
                // The next message has been partially read.
                size_t size = overHang * 3 / 2;
                if (size < ConnectionBase::ChunkSize)
                {
                    size = ConnectionBase::ChunkSize;
                }
                char* newBuffer = MsgHeaderScanner::allocateBuffer(size);
                memcpy(newBuffer, overHangStart, overHang);
                mBuffer = newBuffer;
                mBufferPos = 0;
                mBufferSize = size;

                DebugLog(<< "Extra bytes after message: " << overHang << ", who: " << mWho << " " << this);
                //DebugLog(<< Data(mBuffer, overHang));

                bytesRead = (int)overHang;
            }

            // .bwc. basicCheck takes up substantial CPU. Don't bother doing it
            // if we're overloaded.
            CongestionManager::RejectionBehavior b=mTransport->getRejectionBehaviorForIncoming();
            if (b==CongestionManager::REJECTING_NON_ESSENTIAL
                  || (b==CongestionManager::REJECTING_NEW_WORK
                     && mMessage->isRequest()))
            {
               const uint32_t expectedWait(mTransport->getExpectedWaitForIncoming());
               // .bwc. If this fifo is REJECTING_NEW_WORK, we will drop
               // requests but not responses ( ?bwc? is this right for ACK?). 
               // If we are REJECTING_NON_ESSENTIAL, 
               // we reject all incoming work, since losing something from the 
               // wire will not cause instability or leaks (see 
               // CongestionManager.hxx)
               
               // .bwc. This handles all appropriate checking for whether
               // this is a response or an ACK.
               std::unique_ptr<SendData> tryLater = transport()->make503(*mMessage, expectedWait);
               if(tryLater.get())
               {
                  transport()->send(std::move(tryLater));
               }
               delete mMessage; // dropping message due to congestion
               mMessage = 0;
            }
            else if (!transport()->basicCheck(*mMessage))
            {
               delete mMessage;
               mMessage = 0;
            }
            else
            {
               DebugLog(<< "##ConnectionBase, who: " << mWho << " " << this << " received: " << *mMessage);

               Transport::stampReceived(mMessage);
               resip_assert( mTransport );
               mTransport->pushRxMsgUp(mMessage);
               mMessage = 0;
            }
            
            if (overHang > 0) 
            {
               goto start;
            }
         }
         else if (mBufferPos == mBufferSize)
         {
            // .bwc. We've filled our buffer and haven't read contentLength bytes yet; go ahead and make more room.
            resip_assert(contentLength >= mBufferSize);
            size_t newSize = resipMin(mBufferSize*3/2, contentLength);
            char* newBuffer = 0;
            try
            {
               newBuffer=new char[newSize];
            }
            catch(std::bad_alloc&)
            {
               ErrLog(<<"Failed to alloc a buffer while receiving body, who: " << mWho << " " << this);
               return false;
            }
            memcpy(newBuffer, mBuffer, mBufferSize);
            mBufferSize=newSize;
            delete [] mBuffer;
            mBuffer = newBuffer;
         }
         break;
      }
      default:
         resip_assert(0);
   }
   return true;
}

void
ConnectionBase::wsParseCookies(CookieList& cookieList, const SipMessage* message)
{
   Data name;
   Data value;
   StringCategories::const_iterator it = message->header(h_Cookies).begin();
   for (; it != message->header(h_Cookies).end(); ++it)
   {
      ParseBuffer pb((*it).value());
      while(!pb.eof())
      {
         const char* anchor =  pb.skipWhitespace();

         pb.skipToChar(Symbols::EQUALS[0]);
         pb.data(name, anchor);

         anchor = pb.skipChar(Symbols::EQUALS[0]);
         if(*(pb.position()) == Symbols::DOUBLE_QUOTE[0])
         {
            anchor = pb.skipChar(Symbols::DOUBLE_QUOTE[0]);
            pb.skipToChar(Symbols::DOUBLE_QUOTE[0]);
            pb.data(value, anchor);
            pb.skipChar(Symbols::DOUBLE_QUOTE[0]);
         }
         else
         {
            pb.skipToOneOf(Symbols::SEMI_COLON, ParseBuffer::Whitespace);
            pb.data(value, anchor);
         }

         Cookie cookie(name, value);
         cookieList.push_back(cookie);
         DebugLog(<< "Cookie: " << cookie << ", who: " << mWho << " " << this);

         if(!pb.eof() && *(pb.position()) == Symbols::SEMI_COLON[0])
         {
            pb.skipChar(Symbols::SEMI_COLON[0]);
         }

         pb.skipWhitespace();
      }
   }
}

/*
 * Returns true if handshake complete, false if more bytes needed
 * Sets dropConnection = true if an error occurs
 */
bool
ConnectionBase::wsProcessHandshake(int bytesRead, bool &dropConnection)
{
   mConnState = WebSocket;
   dropConnection = false;

   const size_t handshakeSizeMax = resipMin(messageSizeMax, (size_t)WsHandshakeSizeMax);
   if(mBufferPos + bytesRead > handshakeSizeMax)
   {
      WarningLog(<<"Too many bytes received during WS handshake, dropping connection.  Max handshake size = " << handshakeSizeMax << ", who: " << mWho << " " << this);
      dropConnection = true;
      return false;
   }

   resip_assert(mTransport);
   mMessage = new SipMessage(&mTransport->getTuple());
   resip_assert(mMessage);

   mMessage->setSource(mWho);   
   mMessage->setTlsDomain(mTransport->tlsDomain());

   if (!scanMsgHeader(bytesRead)) 
   {
      if(mBufferPos >= handshakeSizeMax)
      {
         WarningLog(<<"WS handshake is incomplete after " << mBufferPos << " bytes, dropping connection, who: " << mWho << " " << this);
         dropConnection = true;
      }
      else if(mBufferPos >= mBufferSize)
      {
         // The buffer is full: make room, since the next read needs at least one byte
         getWriteBufferForExtraBytes(0, (int)resipMin(handshakeSizeMax - mBufferPos, (size_t)ChunkSize));
      }
      return false;
   }

   try
   {
      WsConnectionBase* wsConnectionBase = dynamic_cast<WsConnectionBase*>(this);
      CookieList cookieList;
      if(wsConnectionBase)
      {
         std::shared_ptr<WsCookieContext> wsCookieContext;
         if (mMessage->exists(h_Cookies))
         {
            WsBaseTransport* wst = dynamic_cast<WsBaseTransport*>(mTransport);
            resip_assert(wst);
            try
            {
               wsParseCookies(cookieList, mMessage);
               wsConnectionBase->setCookies(cookieList);
               // Use of resip WsCookieContext capabilities is not mandatory,
               // only try to use it if cookieContextFactory is available
               if(wst->cookieContextFactory().get())
               {
                  Uri& requestUri = mMessage->header(h_RequestLine).uri();
                  wsCookieContext = wst->cookieContextFactory()->makeCookieContext(cookieList, requestUri);
                  wsConnectionBase->setWsCookieContext(wsCookieContext);
               }
            }
            catch(ParseException& ex)
            {
               WarningLog(<<"Failed to parse cookies into WsCookieContext, who: " << mWho << " " << this << ": " << ex);
            }
         }
         std::shared_ptr<WsConnectionValidator> wsConnectionValidator = wsConnectionBase->connectionValidator();
         if(wsConnectionValidator &&
            (!wsCookieContext || !wsConnectionValidator->validateConnection(*wsCookieContext)))
         {
            ErrLog(<<"WebSocket cookie validation failed, dropping connection, who: " << mWho << " " << this);
            // FIXME: should send back a HTTP error code:
            //   400 if the cookie was not in the right syntax
            //   403 if the cookie was well formed but rejected
            //       due to expiry or a bad HMAC
            delete mMessage;
            mMessage = 0;
            mBufferPos = 0;
            dropConnection = true;
            return false;
         }
      }

      std::unique_ptr<Data> wsResponsePtr = makeWsHandshakeResponse();

      if (wsResponsePtr.get())
      {
         DebugLog (<< "WebSocket upgrade accepted, cookie count = " << cookieList.size() << ", who: " << mWho << " " << this);

         mOutstandingSends.push_back(new SendData(
                  who(),
                  *wsResponsePtr.get(),
                  Data::Empty,
                  Data::Empty,
                  true));
      }
      else
      {
         ErrLog(<<"Failed to parse WebSocket initialization request, who: " << mWho << " " << this);
         delete mMessage;
         mMessage = 0;
         mBufferPos = 0;
         dropConnection = true;
         return false;
      }
   }
   catch(resip::ParseException& e)
   {
      ErrLog(<<"Cannot auth request is missing, who: " << mWho << " " << this << ": " << e);
      delete mMessage;
      mMessage = 0;
      mBufferPos = 0;
      dropConnection = true;
      return false;
   }

   delete mMessage;
   mMessage=0;
   mBufferPos = 0;

   return true;
}

bool
ConnectionBase::scanMsgHeader(int bytesRead)
{
   mMsgHeaderScanner.prepareForMessage(mMessage);
   char *unprocessedCharPtr;
   MsgHeaderScanner::ScanChunkResult scanResult = mMsgHeaderScanner.scanChunk(mBuffer, (int)mBufferPos + bytesRead, &unprocessedCharPtr);
   if (scanResult != MsgHeaderScanner::scrEnd)
   {
      if(scanResult != MsgHeaderScanner::scrNextChunk)
      {
         StackLog(<<"Failed to parse message, more bytes needed, who: " << mWho << " " << this);
         StackLog(<< Data(mBuffer, bytesRead));
      }
      delete mMessage;
      mMessage=0;
      mBufferPos += bytesRead;
      return false;
   }
   return true;
}

std::unique_ptr<Data>
ConnectionBase::makeWsHandshakeResponse()
{
   std::unique_ptr<Data> responsePtr;
   if(isUsingSecWebSocketKey())
   {
      responsePtr.reset(new Data("HTTP/1.1 101 WebSocket Protocol Handshake\r\n"
         "Upgrade: WebSocket\r\n"
         "Connection: Upgrade\r\n"
         "Sec-WebSocket-Protocol: sip\r\n"));

      DigestStream wsSha1Stream(SHA1);
      wsSha1Stream << (mMessage->const_header(h_SecWebSocketKey).value() + Symbols::WebsocketMagicGUID);
      Data wsAcceptKey = wsSha1Stream.getBin().base64encode();
      *responsePtr += "Sec-WebSocket-Accept: " + wsAcceptKey + "\r\n\r\n";
   }
   else if(isUsingDeprecatedSecWebSocketKeys())
   {
      ErrLog(<<"WS client wants to use depracated protocol version, unsupported, who: " << mWho << " " << this);
   }
   else
   {
      ErrLog(<<"No SecWebSocketKey header, who: " << mWho << " " << this);
   }
   return responsePtr;
}

bool ConnectionBase::isUsingDeprecatedSecWebSocketKeys()
{
   resip_assert(mMessage);
   return mMessage->exists(h_SecWebSocketKey1) &&
      mMessage->exists(h_SecWebSocketKey2);
}

bool ConnectionBase::isUsingSecWebSocketKey()
{
   resip_assert(mMessage);
   return mMessage->exists(h_SecWebSocketKey);
}

bool
ConnectionBase::wsProcessData(int bytesRead)
{
   bool dropConnection = false;
   // Always consumes the whole buffer:
   std::unique_ptr<Data> msg = mWsFrameExtractor.processBytes((uint8_t*)mBuffer, bytesRead, dropConnection);

   while(msg.get())
   {
      // mWsBuffer should now contain a discrete SIP message, let the
      // stack go to work on it

      if(msg->size() == 4 && memcmp(msg->data(), "\r\n\r\n", 4) == 0)
      {
         // sending a keep alive reply now
         StackLog(<<"got a SIP ping embedded in WebSocket frame, replying, who: " << mWho << " " << this);
         onDoubleCRLF();
         msg = mWsFrameExtractor.processBytes(0, 0, dropConnection);
         continue;
      }

      resip_assert(mTransport);
      mMessage = new SipMessage(&mTransport->getTuple());

      mMessage->setSource(mWho);
      mMessage->setTlsDomain(mTransport->tlsDomain());
      mMessage->setConnectionInfo(getConnectionInfo());

      Data::size_type msg_len = msg->size();
      // cast permitted, as it is borrowed:
      char *sipBuffer = (char *)msg->data();
      mMessage->addBuffer(sipBuffer);
      mMsgHeaderScanner.prepareForMessage(mMessage);
      char *unprocessedCharPtr;
      if (mMsgHeaderScanner.scanChunk(sipBuffer,
                                 (unsigned int)msg_len,
                                 &unprocessedCharPtr) !=
                    MsgHeaderScanner::scrEnd)
      {
         StackLog(<<"Scanner rejecting WebSocket SIP message as unparsable, length=" << msg_len << ", who: " << mWho << " " << this);
         StackLog(<< Data(sipBuffer, msg_len));
         delete mMessage;
         mMessage=0;
      }

      unsigned int used = (unsigned int)(unprocessedCharPtr - sipBuffer);
      if (mMessage && (used < msg_len))
      {
         mMessage->setBody(sipBuffer+used, (uint32_t)msg_len-used);
      }

      if (mMessage && !transport()->basicCheck(*mMessage))
      {
         delete mMessage;
         mMessage = 0;
      }

      if (mMessage)
      {
         Transport::stampReceived(mMessage);
         resip_assert( mTransport );
         mTransport->pushRxMsgUp(mMessage);
         mMessage = 0;
      }
      else
      {
         // Something wrong...
         ErrLog(<< "We don't have a valid SIP message, maybe drop the connection? who: " << mWho << " " << this);
      }
      msg = mWsFrameExtractor.processBytes(0, 0, dropConnection);
   }

   // Close, Ping and Pong frames are not SIP, so they are not passed to the parser
   // above (a browser closing its WebSocket used to be logged there as an invalid
   // SIP message)
   WsFrameExtractor::ControlFrame control;
   while(mWsFrameExtractor.popControlFrame(control))
   {
      switch(control.opcode)
      {
         case WsFrameExtractor::OpClose:
         {
            Data status("none");
            if(control.payload.size() >= 2)
            {
               const unsigned char* code = (const unsigned char*)control.payload.data();
               status = Data((code[0] << 8) | code[1]);
            }
            InfoLog(<< "WebSocket closed by the peer, status " << status << ", closing connection, who: " << mWho << " " << this);
            onWsClose(control.payload);
            break;
         }
         case WsFrameExtractor::OpPing:
            StackLog(<< "got a WebSocket Ping, replying, who: " << mWho << " " << this);
            onWsPing(control.payload);
            break;
         default:
            StackLog(<< "got a WebSocket Pong, who: " << mWho << " " << this);
            break;
      }
   }

   if(dropConnection)
   {
      return false;
   }

   return true;
}

#ifdef USE_SIGCOMP
void
ConnectionBase::decompressNewBytes(int bytesRead)
{
  mConnState = SigComp;

  if (!mSigcompFramer)
  {
    mSigcompFramer = new osc::TcpStream();
  }

  mSigcompFramer->addData(mBuffer, bytesRead);
  size_t bytesUncompressed;
  osc::StateChanges *sc = 0;
  char *uncompressed = new char[65536];
  while ((bytesUncompressed = mSigcompStack->uncompressMessage(
                *mSigcompFramer, uncompressed, 65536, sc)) > 0)
  {
    DebugLog (<< "Uncompressed Connection-oriented message, who: " << mWho << " " << this);
    mMessage = new SipMessage(&mTransport->getTuple());

    mMessage->setSource(mWho);
    mMessage->setTlsDomain(mTransport->tlsDomain());
    mMessage->setConnectionInfo(getConnectionInfo());

    char *sipBuffer = MsgHeaderScanner::allocateBuffer(bytesUncompressed);
    memmove(sipBuffer, uncompressed, bytesUncompressed);
    mMessage->addBuffer(sipBuffer);
    mMsgHeaderScanner.prepareForMessage(mMessage);
    char *unprocessedCharPtr;
    if (mMsgHeaderScanner.scanChunk(sipBuffer,
                                    bytesUncompressed,
                                    &unprocessedCharPtr) !=
        MsgHeaderScanner::scrEnd)
    {
       StackLog(<<"Scanner rejecting compressed message as unparsable, who: " << mWho << " " << this);
       StackLog(<< Data(sipBuffer, bytesUncompressed));
       delete mMessage;
       mMessage=0;
    }
  
    unsigned int used = unprocessedCharPtr - sipBuffer;
    if (mMessage && (used < bytesUncompressed))
    {
      mMessage->setBody(sipBuffer+used, bytesUncompressed-used);
    }

    if (mMessage && !transport()->basicCheck(*mMessage))
    {
      delete mMessage;
      mMessage = 0;
    }

    if (mMessage)
    {
      Transport::stampReceived(mMessage);
      // If the message made it this far, we should let it store
      // SigComp state: extract the compartment ID.
      const Via &via = mMessage->const_header(h_Vias).front();
      if (mMessage->isRequest())
      {
        // For requests, the compartment ID is read out of the
        // top via header field; if not present, we use the
        // TCP connection for identification purposes.
        if (via.exists(p_sigcompId))
        {
            Data compId = via.param(p_sigcompId);
            if(!compId.empty())
            {
                mSigcompStack->provideCompartmentId(sc, compId.data(), compId.size());
            }
        }
        else
        {
          mSigcompStack->provideCompartmentId(sc, this, sizeof(this));
        }
      }
      else
      {
        // For responses, the compartment ID is supposed to be
        // the same as the compartment ID of the request. We
        // *could* dig down into the transaction layer to try to
        // figure this out, but that's a royal pain, and a rather
        // severe layer violation. In practice, we're going to ferret
        // the ID out of the the Via header field, which is where we
        // squirreled it away when we sent this request in the first place.
        Data compId = via.param(p_branch).getSigcompCompartment();
        if(!compId.empty())
        {
           mSigcompStack->provideCompartmentId(sc, compId.data(), compId.size());
        }
      }
      resip_assert( mTransport );
      mTransport->pushRxMsgUp(mMessage);
      mMessage = 0;
      sc = 0;
    }
    else
    {
      delete sc;
      sc = 0;
    }
  }
  delete [] uncompressed;

  // If there was a decompression failure, let the other side know.
  osc::SigcompMessage *nack = mSigcompStack->getNack();
  if (nack)
  {
    if (mSendingTransmissionFormat == Compressed)
    {
      // !bwc! We are not telling anyone that we're interested in having our
      // FD put in the writable set...
      mOutstandingSends.push_back(new SendData(
                   who(),
                   Data(nack->getStreamMessage(), nack->getStreamLength()),
                   Data::Empty,
                   Data::Empty,
                   true));
    }
    else
    {
      delete nack;
    }
  }
}
#endif
            
std::pair<char*, size_t> 
ConnectionBase::getWriteBuffer()
{
   if (mConnState == NewMessage)
   {
      if (!mBuffer)
      {
         DebugLog (<< "Creating buffer for, who: " << mWho << " " << this);

         mBuffer = MsgHeaderScanner::allocateBuffer(ConnectionBase::ChunkSize);
         mBufferSize = ConnectionBase::ChunkSize;
      }
      mBufferPos = 0;
   }
   return getCurrentWriteBuffer();
}

std::pair<char*, size_t> 
ConnectionBase::getCurrentWriteBuffer()
{
   return std::make_pair(mBuffer + mBufferPos, mBufferSize - mBufferPos);
}

char*
ConnectionBase::getWriteBufferForExtraBytes(int bytesRead, int extraBytes)
{
   int currentPos = (int)mBufferPos + bytesRead;
   if (currentPos > 0 && extraBytes > 0)
   {
      if (((size_t)currentPos + (size_t)extraBytes) > mBufferSize)
      {
         mBufferSize = currentPos + extraBytes;
         char* buffer = MsgHeaderScanner::allocateBuffer(mBufferSize);
         memcpy(buffer, mBuffer, currentPos);
         delete[] mBuffer;
         mBuffer = buffer;
      }
      return &mBuffer[currentPos];
   }
   else
   {
      resip_assert(0);
      return mBuffer;
   }
}
            
void 
ConnectionBase::setBuffer(char* bytes, int count)
{
   mBuffer = bytes;
   mBufferPos = 0;
   mBufferSize = count;
}

Transport*
ConnectionBase::transport() const
{
   resip_assert_not_null(this);
   return mTransport;
}

const std::shared_ptr<const ConnectionInfo>&
ConnectionBase::getConnectionInfo()
{
   // Building it once is enough: a TLS connection finishes its handshake, and a
   // WebSocket connection its Upgrade, before any SIP message can arrive on it
   if(!mConnectionInfoBuilt)
   {
      mConnectionInfoBuilt = true;
      std::shared_ptr<ConnectionInfo> info;
#ifdef USE_SSL
      TlsConnection* tlsConnection = dynamic_cast<TlsConnection*>(this);
      if(tlsConnection)
      {
         info = std::make_shared<ConnectionInfo>();
         tlsConnection->getPeerNames(info->mTlsPeerNames);
         info->mTlsSni = tlsConnection->getSni();
      }
#endif
      WsConnectionBase* wsConnectionBase = dynamic_cast<WsConnectionBase*>(this);
      if(wsConnectionBase)
      {
         if(!info)
         {
            info = std::make_shared<ConnectionInfo>();
         }
         info->mWsCookies = wsConnectionBase->getCookies();
         info->mWsCookieContext = wsConnectionBase->getWsCookieContext();
      }
      mConnectionInfo = std::move(info);
   }
   return mConnectionInfo;
}

EncodeStream& 
resip::operator<<(EncodeStream& strm, 
                  const resip::ConnectionBase& c)

{
   strm << "CONN_BASE: " << &c << " " << c.mWho;
   return strm;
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

