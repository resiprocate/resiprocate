#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

//#include <ctype.h>
#include <cstring>
#include <iomanip>
#include <algorithm>
#include <memory>
#include <new>
#include <utility>
#include <vector>

#include "resip/stack/Auth.hxx"
#include "resip/stack/BasicNonceHelper.hxx"
#include "resip/stack/Helper.hxx"
#include "resip/stack/NonceHelper.hxx"
#include "resip/stack/OctetContents.hxx"
#include "rutil/Coders.hxx"
#include "rutil/ConstantTimeEquals.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/Logger.hxx"
#include "rutil/Random.hxx"
#include "rutil/Timer.hxx"
#include "rutil/DataStream.hxx"
#include "rutil/DigestStream.hxx"
#include "rutil/DnsUtil.hxx"
#include "rutil/compat.hxx"
#include "rutil/ParseBuffer.hxx"
#include "rutil/TransportType.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/Pkcs7Contents.hxx"
#include "resip/stack/MultipartSignedContents.hxx"
#include "resip/stack/MultipartMixedContents.hxx"
#include "resip/stack/MultipartAlternativeContents.hxx"

#ifdef USE_SSL
#include "resip/stack/ssl/Security.hxx"
#include "rutil/ssl/OpenSSLDeleter.hxx"
#endif

using namespace resip;
using namespace std;

#define RESIPROCATE_SUBSYSTEM Subsystem::SIP

const int Helper::tagSize = 4;

// !jf! this should be settable by the application in case a group of apps
// (e.g. proxies) want to share the same secret
Helper::NonceHelperPtr Helper::mNonceHelperPtr;

void Helper::integer2hex(char* _d, unsigned int _s, bool _l)
{
   int i;
   unsigned char j;
   int k = 0;
   char* s;

   _s = htonl(_s);
   s = (char*)&_s;

   for (i = 0; i < 4; i++) 
   {
      j = (s[i] >> 4) & 0xf;
      if (j <= 9) 
      {
         if(_l || j != 0 || k != 0)
         {
            _d[k++] = (j + '0');
         }
      }
      else 
      {
         _d[k++] = (j + 'a' - 10);
      }

      j = s[i] & 0xf;
      if (j <= 9) 
      {
         if(_l || j != 0 || k != 0)
         {
            _d[k++] = (j + '0');
         }
      }
      else 
      {
         _d[k++] = (j + 'a' - 10);
      }
   }
}

unsigned int Helper::hex2integer(const char* _s)
{
   unsigned int i, res = 0;

   for(i = 0; i < 8; i++) 
   {
      if ((_s[i] >= '0') && (_s[i] <= '9')) 
      {
         res *= 16;
         res += _s[i] - '0';
      }
      else if ((_s[i] >= 'a') && (_s[i] <= 'f')) 
      {
         res *= 16;
         res += _s[i] - 'a' + 10;
      } 
      else if ((_s[i] >= 'A') && (_s[i] <= 'F')) 
      {
         res *= 16;
         res += _s[i] - 'A' + 10;
      }
      else 
      {
         return res;
      }
   }

   return res;
}

int
Helper::jitterValue(int input, int lowerPercentage, int upperPercentage, int minimum)
{
   resip_assert(upperPercentage >= lowerPercentage);
   if (input < minimum)
   {
      return input;
   }
   else if (lowerPercentage == 100 && upperPercentage == 100)
   {
      return input;
   }
   else
   {
      const int rnd = Random::getRandom() % (upperPercentage - lowerPercentage) + lowerPercentage;
      return (input * rnd) / 100;
   }
}

SipMessage*
Helper::makeRequest(const NameAddr& target, const NameAddr& from, const NameAddr& contact, MethodTypes method)
{
   std::unique_ptr<SipMessage> request(new SipMessage);
   RequestLine rLine(method);
   rLine.uri() = target.uri();
   request->header(h_To) = target;
   request->header(h_RequestLine) = rLine;
   request->header(h_MaxForwards).value() = 70;
   request->header(h_CSeq).method() = method;
   request->header(h_CSeq).sequence() = 1;
   request->header(h_From) = from;
   request->header(h_From).param(p_tag) = Helper::computeTag(Helper::tagSize);
   request->header(h_Contacts).push_back(contact);
   request->header(h_CallId).value() = Helper::computeCallId();
   //request->header(h_ContentLength).value() = 0;
   
   Via via;
   request->header(h_Vias).push_back(via);
   
   return request.release();
}

SipMessage*
Helper::makeRequest(const NameAddr& target, const NameAddr& from, MethodTypes method)
{
   NameAddr contact;
   return makeRequest(target, from, contact, method);
}

SipMessage*
Helper::makeRegister(const NameAddr& to, const NameAddr& from)
{
   NameAddr contact;
   return makeRegister(to, from, contact);
}

SipMessage*
Helper::makeRegister(const NameAddr& to, const NameAddr& from, const NameAddr& contact)
{
   std::unique_ptr<SipMessage> request(new SipMessage);
   RequestLine rLine(REGISTER);

   rLine.uri().scheme() = to.uri().scheme();
   rLine.uri().host() = to.uri().host();
   rLine.uri().port() = to.uri().port();
   if (to.uri().exists(p_transport))
   {
      rLine.uri().param(p_transport) = to.uri().param(p_transport);
   }

   request->header(h_To) = to;
   request->header(h_RequestLine) = rLine;
   request->header(h_MaxForwards).value() = 70;
   request->header(h_CSeq).method() = REGISTER;
   request->header(h_CSeq).sequence() = 1;
   request->header(h_From) = from;
   request->header(h_From).param(p_tag) = Helper::computeTag(Helper::tagSize);
   request->header(h_CallId).value() = Helper::computeCallId();
   resip_assert(!request->exists(h_Contacts) || request->header(h_Contacts).empty());
   request->header(h_Contacts).push_back( contact );
   
   Via via;
   request->header(h_Vias).push_back(via);
   
   return request.release();
}

SipMessage*
Helper::makeRegister(const NameAddr& to,const Data& transport)
{
   NameAddr contact;
   return makeRegister(to, transport, contact);
   
}

SipMessage*
Helper::makeRegister(const NameAddr& to, const Data& transport, const NameAddr& contact)
{
   std::unique_ptr<SipMessage> request(new SipMessage);
   RequestLine rLine(REGISTER);

   rLine.uri().scheme() = to.uri().scheme();
   rLine.uri().host() = to.uri().host();
   rLine.uri().port() = to.uri().port();
   if (!transport.empty())
   {
      rLine.uri().param(p_transport) = transport;
   }

   request->header(h_To) = to;
   request->header(h_RequestLine) = rLine;
   request->header(h_MaxForwards).value() = 70;
   request->header(h_CSeq).method() = REGISTER;
   request->header(h_CSeq).sequence() = 1;
   request->header(h_From) = to;
   request->header(h_From).param(p_tag) = Helper::computeTag(Helper::tagSize);
   request->header(h_CallId).value() = Helper::computeCallId();
   resip_assert(!request->exists(h_Contacts) || request->header(h_Contacts).empty());
   request->header(h_Contacts).push_back( contact );
   
   Via via;
   request->header(h_Vias).push_back(via);
   
   return request.release();
}

SipMessage*
Helper::makeInvite(const NameAddr& target, const NameAddr& from)
{
   return Helper::makeRequest(target, from, INVITE);
}

SipMessage*
Helper::makeInvite(const NameAddr& target, const NameAddr& from, const NameAddr& contact)
{
   return Helper::makeRequest(target, from, contact, INVITE);
}

SipMessage*
Helper::makeCancel(const SipMessage& request)
{
   resip_assert(request.isRequest());
   resip_assert(request.header(h_RequestLine).getMethod() == INVITE);
   std::unique_ptr<SipMessage> cancel(new SipMessage);

   RequestLine rLine(CANCEL, request.header(h_RequestLine).getSipVersion());
   rLine.uri() = request.header(h_RequestLine).uri();
   cancel->header(h_RequestLine) = rLine;
   cancel->header(h_MaxForwards).value() = 70;
   cancel->header(h_To) = request.header(h_To);
   cancel->header(h_From) = request.header(h_From);
   cancel->header(h_CallId) = request.header(h_CallId);
   if (request.exists(h_ProxyAuthorizations))
   {
      cancel->header(h_ProxyAuthorizations) = request.header(h_ProxyAuthorizations);
   }
   if (request.exists(h_Authorizations))
   {
      cancel->header(h_Authorizations) = request.header(h_Authorizations);
   }

   if (request.exists(h_Routes))
   {
      cancel->header(h_Routes) = request.header(h_Routes);
   }

   cancel->header(h_CSeq) = request.header(h_CSeq);
   cancel->header(h_CSeq).method() = CANCEL;
   cancel->header(h_Vias).push_back(request.header(h_Vias).front());

   return cancel.release();
}

SipMessage*
Helper::makeFailureAck(const SipMessage& request, const SipMessage& response)
{
   resip_assert(request.header(h_Vias).size() >= 1);
   resip_assert(request.header(h_RequestLine).getMethod() == INVITE);

   std::unique_ptr<SipMessage> ack(new SipMessage);

   RequestLine rLine(ACK, request.header(h_RequestLine).getSipVersion());
   rLine.uri() = request.header(h_RequestLine).uri();
   ack->header(h_RequestLine) = rLine;
   ack->header(h_MaxForwards).value() = 70;
   ack->header(h_CallId) = request.header(h_CallId);
   ack->header(h_From) = request.header(h_From);
   ack->header(h_To) = response.header(h_To); // to get to-tag
   ack->header(h_Vias).push_back(request.header(h_Vias).front());
   ack->header(h_CSeq) = request.header(h_CSeq);
   ack->header(h_CSeq).method() = ACK;
   if (request.exists(h_Routes))
   {
      ack->header(h_Routes) = request.header(h_Routes);
   }

   return ack.release();
}

SipMessage*
Helper::makePublish(const NameAddr& target, const NameAddr& from)
{
   NameAddr contact;
   return makePublish(target, from, contact);
}

SipMessage*
Helper::makePublish(const NameAddr& target, const NameAddr& from, const NameAddr& contact)
{
   std::unique_ptr<SipMessage> request(new SipMessage);
   RequestLine rLine(PUBLISH);
   rLine.uri() = target.uri();

   request->header(h_To) = target;
   request->header(h_RequestLine) = rLine;
   request->header(h_MaxForwards).value() = 70;
   request->header(h_CSeq).method() = PUBLISH;
   request->header(h_CSeq).sequence() = 1;
   request->header(h_From) = from;
   request->header(h_From).param(p_tag) = Helper::computeTag(Helper::tagSize);
   request->header(h_CallId).value() = Helper::computeCallId();
   resip_assert(!request->exists(h_Contacts) || request->header(h_Contacts).empty());
   request->header(h_Contacts).push_back( contact );
   Via via;
   request->header(h_Vias).push_back(via);
   
   return request.release();
}

SipMessage*
Helper::makeMessage(const NameAddr& target, const NameAddr& from)
{
   NameAddr contact;
   return makeMessage(target, from, contact);
}

SipMessage*
Helper::makeMessage(const NameAddr& target, const NameAddr& from, const NameAddr& contact)
{
   std::unique_ptr<SipMessage> request(new SipMessage);
   RequestLine rLine(MESSAGE);
   rLine.uri() = target.uri();

   request->header(h_To) = target;
   request->header(h_RequestLine) = rLine;
   request->header(h_MaxForwards).value() = 70;
   request->header(h_CSeq).method() = MESSAGE;
   request->header(h_CSeq).sequence() = 1;
   request->header(h_From) = from;
   request->header(h_From).param(p_tag) = Helper::computeTag(Helper::tagSize);
   request->header(h_CallId).value() = Helper::computeCallId();
   resip_assert(!request->exists(h_Contacts) || request->header(h_Contacts).empty());
   request->header(h_Contacts).push_back( contact );
   Via via;
   request->header(h_Vias).push_back(via);
   
   return request.release();
}

SipMessage*
Helper::makeSubscribe(const NameAddr& target, const NameAddr& from)
{
   NameAddr contact;
   return makeSubscribe(target, from, contact);
}

SipMessage*
Helper::makeSubscribe(const NameAddr& target, const NameAddr& from, const NameAddr& contact)
{
   std::unique_ptr<SipMessage> request(new SipMessage);
   RequestLine rLine(SUBSCRIBE);
   rLine.uri() = target.uri();

   request->header(h_To) = target;
   request->header(h_RequestLine) = rLine;
   request->header(h_MaxForwards).value() = 70;
   request->header(h_CSeq).method() = SUBSCRIBE;
   request->header(h_CSeq).sequence() = 1;
   request->header(h_From) = from;
   request->header(h_From).param(p_tag) = Helper::computeTag(Helper::tagSize);
   request->header(h_CallId).value() = Helper::computeCallId();
   resip_assert(!request->exists(h_Contacts) || request->header(h_Contacts).empty());
   request->header(h_Contacts).push_front( contact );
   Via via;
   request->header(h_Vias).push_front(via);
   
   return request.release();
}

void
Helper::makeResponse(SipMessage& response, 
                     const SipMessage& request, 
                     int responseCode, 
                     const Data& reason,
                     const Data& hostname,
                     const Data& warning)
{
   DebugLog(<< "Helper::makeResponse(" << request.brief() << " code=" << responseCode << " reason=" << reason);
   response.header(h_StatusLine).responseCode() = responseCode;
   response.header(h_From) = request.header(h_From);
   response.header(h_To) = request.header(h_To);
   response.header(h_CallId) = request.header(h_CallId);
   response.header(h_CSeq) = request.header(h_CSeq);
   response.header(h_Vias) = request.header(h_Vias);

   if (!warning.empty())
   {
      WarningCategory warn;
      warn.code() = 399;
      warn.hostname() = hostname;
      warn.text() = warning;
      response.header(h_Warnings).push_back(warn);
   }

   if(responseCode > 100 &&
      response.const_header(h_To).isWellFormed() &&
      !response.const_header(h_To).exists(p_tag))
   {
      // Only generate a To: tag if one doesn't exist.  Think Re-INVITE.   
      // No totag for failure responses or 100s   
      // ?bwc? Should we be generating to-tags for failure responses or not?
      // The comments say no, but the code says yes. Which is it?
      response.header(h_To).param(p_tag) = Helper::computeTag(Helper::tagSize);
   }

   // .bwc. This will only throw if the topmost Via is malformed, and that 
   // should have been caught at the transport level.
   response.setRFC2543TransactionId(request.getRFC2543TransactionId());
   
   //response.header(h_ContentLength).value() = 0;
   
   // Record-Route is copied so a dialog-creating response carries the route
   // set (RFC 3261 12.1.1).  It must not appear in responses to REGISTER
   // (RFC 3261 10.3), PUBLISH (RFC 3903 6) or MESSAGE (RFC 3428 Table 2).
   const MethodTypes method = request.method();
   if (responseCode >= 180 && responseCode < 300 &&
       method != REGISTER && method != PUBLISH && method != MESSAGE &&
       request.exists(h_RecordRoutes))
   {
      response.header(h_RecordRoutes) = request.header(h_RecordRoutes);
   }

   // .bwc. If CSeq is malformed, basicCheck would have already attempted to
   // parse it, meaning we won't throw here (we never try to parse the same
   // thing twice, see LazyParser::checkParsed())
   if (responseCode/100 == 2 &&
         !response.exists(h_Contacts) &&
         !(response.const_header(h_CSeq).method()==CANCEL) )
   {
      // in general, this should not create a Contact header since only requests
      // that create a dialog (or REGISTER requests) should produce a response with
      // a contact(s). 
      
      NameAddr contact;
      response.header(h_Contacts).push_back(contact);
   }

   if (request.isExternal())
   {
       response.setFromTU();
   }
   else
   {
       // This makes a response to an internally generated request look like it's 
       // external even though it isn't
       response.setFromExternal();
   }

   if (reason.size())
   {
      response.header(h_StatusLine).reason() = reason;
   }
   else
   {
      getResponseCodeReason(responseCode, response.header(h_StatusLine).reason());
   }
}

void
Helper::makeResponse(SipMessage& response, 
                     const SipMessage& request, 
                     int responseCode, 
                     const NameAddr& myContact, 
                     const Data& reason,
                     const Data& hostname,
                     const Data& warning)
{
   makeResponse(response,request, responseCode, reason,hostname, warning);
   // in general, this should not create a Contact header since only requests
   // that create a dialog (or REGISTER requests) should produce a response with
   // a contact(s). 
   response.header(h_Contacts).clear();
   response.header(h_Contacts).push_back(myContact);
}

SipMessage*
Helper::makeResponse(const SipMessage& request, 
                     int responseCode, 
                     const Data& reason, 
                     const Data& hostname, 
                     const Data& warning)
{
   // .bwc. Exception safety. Catch/rethrow is dicey because we can't rethrow
   // resip::BaseException, since it is abstract.
   std::unique_ptr<SipMessage> response(new SipMessage);
   
   makeResponse(*response, request, responseCode, reason, hostname, warning);
   return response.release();
}

SipMessage*
Helper::makeResponse(const SipMessage& request, 
                     int responseCode, 
                     const NameAddr& myContact, 
                     const Data& reason, 
                     const Data& hostname, 
                     const Data& warning)
{
   // .bwc. Exception safety. Catch/rethrow is dicey because we can't rethrow
   // resip::BaseException, since it is abstract.
   std::unique_ptr<SipMessage> response(new SipMessage);

   makeResponse(*response, request, responseCode, reason, hostname, warning);

   // in general, this should not create a Contact header since only requests
   // that create a dialog (or REGISTER requests) should produce a response with
   // a contact(s). 
   response->header(h_Contacts).clear();
   response->header(h_Contacts).push_back(myContact);
   return response.release();
}

void
Helper::makeRawResponse(Data& raw,
                        const SipMessage& msg, 
                        int responseCode,
                        const Data& additionalHeaders,
                        const Data& body)
{
   raw.reserve(256);
   {
      DataStream encodeStream(raw);
      encodeStream << "SIP/2.0 " << responseCode << " ";
      Data reason;
      getResponseCodeReason(responseCode, reason);
      encodeStream << reason << Symbols::CRLF;
      msg.encodeSingleHeader(Headers::Via,encodeStream);
      msg.encodeSingleHeader(Headers::To,encodeStream);
      msg.encodeSingleHeader(Headers::From,encodeStream);
      msg.encodeSingleHeader(Headers::CallID,encodeStream);
      msg.encodeSingleHeader(Headers::CSeq,encodeStream);
      encodeStream << additionalHeaders;
      encodeStream << "Content-Length: " << body.size() << "\r\n\r\n";
   }
}

SipMessage*
Helper::make405(const SipMessage& request,
                const int* allowedMethods,
                int len)
{
   SipMessage* resp = Helper::makeResponse(request, 405);

   if (len < 0)
   {
      int upperBound = static_cast<int>(MAX_METHODS);

      // The UNKNOWN method name is the first in the enum
      for (int i = 1; i < upperBound; i++)
      {
         int last = 0;

         // ENUMS must be contiguous in order for this to work.
         resip_assert(i - last <= 1);
         Token t;
         t.value() = getMethodName(static_cast<resip::MethodTypes>(i));
         resp->header(h_Allows).push_back(t);
         last = i;
      }
   }
   else
   {
      // use user's list
      for (int i = 0; i < len; i++)
      {
         Token t;
         t.value() = getMethodName(static_cast<resip::MethodTypes>(allowedMethods[i]));
         resp->header(h_Allows).push_back(t);
      }
   }
   return resp;
}

void
Helper::getResponseCodeReason(int responseCode, Data& reason)
{
   switch (responseCode)
   {
      case 100: reason = "Trying"; break;
      case 180: reason = "Ringing"; break;
      case 181: reason = "Call Is Being Forwarded"; break;
      case 182: reason = "Queued"; break;
      case 183: reason = "Session Progress"; break;
      case 200: reason = "OK"; break;
      case 202: reason = "Accepted"; break;
      case 300: reason = "Multiple Choices"; break;
      case 301: reason = "Moved Permanently"; break;
      case 302: reason = "Moved Temporarily"; break;
      case 305: reason = "Use Proxy"; break;
      case 380: reason = "Alternative Service"; break;
      case 400: reason = "Bad Request"; break;
      case 401: reason = "Unauthorized"; break;
      case 402: reason = "Payment Required"; break;
      case 403: reason = "Forbidden"; break;
      case 404: reason = "Not Found"; break;
      case 405: reason = "Method Not Allowed"; break;
      case 406: reason = "Not Acceptable"; break;
      case 407: reason = "Proxy Authentication Required"; break;
      case 408: reason = "Request Timeout"; break;
      case 410: reason = "Gone"; break;
      case 412: reason = "Precondition Failed"; break;
      case 413: reason = "Request Entity Too Large"; break;
      case 414: reason = "Request-URI Too Long"; break;
      case 415: reason = "Unsupported Media Type"; break;
      case 416: reason = "Unsupported URI Scheme"; break;
      case 420: reason = "Bad Extension"; break;
      case 421: reason = "Extension Required"; break;
      case 422: reason = "Session Interval Too Small"; break;
      case 423: reason = "Interval Too Brief"; break;
      case 428: reason = "Use Identity Header"; break;
      case 430: reason = "Flow failed"; break;
      case 436: reason = "Bad Identity Info"; break;
      case 437: reason = "Unsupported Credential"; break;
      case 438: reason = "Invalid Identity Header"; break;
      case 439: reason = "First Hop Lacks Outbound Support"; break;
      case 480: reason = "Temporarily Unavailable"; break;
      case 481: reason = "Call/Transaction Does Not Exist"; break;
      case 482: reason = "Loop Detected"; break;
      case 483: reason = "Too Many Hops"; break;
      case 484: reason = "Address Incomplete"; break;
      case 485: reason = "Ambiguous"; break;
      case 486: reason = "Busy Here"; break;
      case 487: reason = "Request Terminated"; break;
      case 488: reason = "Not Acceptable Here"; break;
      case 489: reason = "Event Package Not Supported"; break;
      case 491: reason = "Request Pending"; break;
      case 493: reason = "Undecipherable"; break;
      case 500: reason = "Server Internal Error"; break;
      case 501: reason = "Not Implemented"; break;
      case 502: reason = "Bad Gateway"; break;
      case 503: reason = "Service Unavailable"; break;
      case 504: reason = "Server Time-out"; break;
      case 505: reason = "Version Not Supported"; break;
      case 513: reason = "Message Too Large"; break;
      case 600: reason = "Busy Everywhere"; break;
      case 603: reason = "Decline"; break;
      case 604: reason = "Does Not Exist Anywhere"; break;
      case 606: reason = "Not Acceptable"; break;
   }
}

static const Data cookie("z9hG4bK"); // magic cookie per rfc3261   
Data 
Helper::computeUniqueBranch()
{
   Data result(16, Data::Preallocate);
   result += cookie;
   result += Random::getCryptoRandomHex(4);
   result += "C1";
   result += Random::getCryptoRandomHex(2);
   return result;
}

Data
Helper::computeCallId()
{
   Data hostAndSalt(DnsUtil::getLocalHostName() + Random::getCryptoRandomHex(16));
#ifndef USE_SSL // .bwc. None of this is neccessary if we're using openssl
#if defined(__linux__) || defined(__APPLE__)
   pid_t pid = getpid();
   hostAndSalt.append((char*)&pid,sizeof(pid));
#endif
#ifdef __APPLE__
   pthread_t thread = pthread_self();
   hostAndSalt.append((char*)&thread,sizeof(thread));
#endif
#ifdef WIN32
   DWORD proccessId = ::GetCurrentProcessId();
   DWORD threadId = ::GetCurrentThreadId();
   hostAndSalt.append((char*)&proccessId,sizeof(proccessId));
   hostAndSalt.append((char*)&threadId,sizeof(threadId));
#endif
#endif // of USE_SSL
   return hostAndSalt.md5(Data::BASE64);
}

Data
Helper::computeTag(int numBytes)
{
   return Random::getCryptoRandomHex(numBytes);
}

void
Helper::setNonceHelper(NonceHelper *nonceHelper)
{
   mNonceHelperPtr.mNonceHelper = nonceHelper;
}

NonceHelper* 
Helper::getNonceHelper()
{
   if (mNonceHelperPtr.mNonceHelper == 0)
   {
      mNonceHelperPtr.mNonceHelper = new BasicNonceHelper();
   }
   return mNonceHelperPtr.mNonceHelper;
}


Data
Helper::makeNonce(const SipMessage& request, const Data& timestamp)
{
   return getNonceHelper()->makeNonce(request, timestamp);
}

bool
Helper::isDigestAlgorithmSupported(const Auth& auth, DigestType& digestType)
{
   if (!auth.exists(p_algorithm))
   {
      // No algorithm specified, assume MD5
      digestType = MD5;
      return true;
   }

   Data algorithmName = auth.param(p_algorithm);
   return isDigestAlgorithmSupported(algorithmName, digestType);
}

bool
Helper::isDigestAlgorithmSupported(const Data& algorithmName, DigestType& digestType)
{
   if (resip::isEqualNoCase(algorithmName, "MD5"))
   {
      digestType = MD5;
      return true;
   }
#ifdef USE_SSL
   else if (resip::isEqualNoCase(algorithmName, "SHA-256"))
   {
      digestType = SHA256;
      return true;
   }
   else if (resip::isEqualNoCase(algorithmName, "SHA-512-256"))
   {
      digestType = SHA512_256;
      return true;
   }
#endif
   return false;
}

// Create a custom A1 string (applicable for password storage, that supports multiple digest algorithms)
// Format: [<algorithm_name>]<hex_encoded_A1_hash>[<algorithm2_name>]<hex_encoded_A1_hash2>....
// Example: [MD5]5f4dcc3b5aa765d61d8327deb882cf99[SHA-256]6bb4837eb74329105ee4568dda7dc67ed2ca2ad9e59fcbfbcde5e7f8c1b6d9d1
// For backward compatibility, if no algorithm name is found, MD5 is assumed.
Data 
Helper::createResipA1HashString(const Data& username,
                                const Data& realm,
                                const Data& password)
{
   Data a1Input;
   {
      DataStream a1InputStream(a1Input);
      a1InputStream << username
                    << Symbols::COLON
                    << realm
                    << Symbols::COLON
                    << password;
   }

   Data result;
   DataStream resultStream(result);

   // Add MD5 tag/hash
   DigestStream a1md5(MD5);
   a1md5 << a1Input;
   resultStream << "[" << DigestStream::getDigestName(resip::MD5) << "]" << a1md5.getHex();

#ifdef USE_SSL
   DigestStream a1sha256(SHA256);
   a1sha256 << a1Input;
   resultStream << "[" << DigestStream::getDigestName(resip::SHA256) << "]" << a1sha256.getHex();

   DigestStream a1sha512_256(SHA512_256);
   a1sha512_256 << a1Input;
   resultStream << "[" << DigestStream::getDigestName(resip::SHA512_256) << "]" << a1sha512_256.getHex();
#endif

   resultStream.flush();
   return result;
}

// Length of the hex encoding of a digestType hash.
static size_t
digestHexSize(DigestType digestType)
{
   switch (digestType)
   {
   case resip::MD5:
      return 32;
   case resip::SHA1:
      return 40;
#ifdef USE_SSL
   case resip::SHA256:
   case resip::SHA512_256:
      return 64;
   case resip::SHA512:
      return 128;
#endif
   }
   return 0;
}

// Extract the algorithm specific A1 hash from a custom resip A1 hash string. Returns empty string if hash
// algorithm not found in string, or if the hash found is not the right length for the algorithm.  Callers
// must not hash an empty A1: the result would not depend on the password.
Data
Helper::extractA1FromResipA1HashString(const Data& resipA1HashString, DigestType digestType)
{
   if (resipA1HashString.size() == 32)
   {
      if (digestType == MD5)
      {
         // Backward compatibility - assume MD5 if no tags found / size is full md5 hash in hex (32 bytes)
         return resipA1HashString;
      }
      else
      {
         // SHA256 or SHA512-256 requested, but only MD5 hash found
         return Data::Empty;
      }
   }

   ParseBuffer pb(resipA1HashString);
   Data digestTag;
   {
      DataStream digestTagStream(digestTag);
      digestTagStream << "[" << DigestStream::getDigestName(digestType) << "]";
   }
   pb.skipToChars(digestTag);
   if (!pb.eof())
   {
      pb.skipN(digestTag.size());
      const char* anchor = (const char*)pb.position();
      pb.skipToChar('[');
      Data a1 = pb.data(anchor);
      if (a1.size() == digestHexSize(digestType))
      {
         return a1;
      }
   }
   return Data::Empty;
}

bool
Helper::isDigestTypeSupportedInResipA1HashString(const Data& resipA1HashString, DigestType digestType)
{
   return !extractA1FromResipA1HashString(resipA1HashString, digestType).empty();
}

// The body to hash when checking a digest response.  Only qop=auth-int covers
// the body.  It is hashed as the bytes that arrived, through an opaque wrapper,
// because SipMessage::getContents() can parse the body and credentials have not
// been checked yet at this point.  holder keeps the wrapper alive for the caller.
static const Contents*
getDigestEntityBody(const SipMessage& request, const Data& qop, std::unique_ptr<Contents>& holder)
{
   if (qop != Symbols::authInt)
   {
      return nullptr;
   }

   const HeaderFieldValue& rawBody = request.getRawBody();
   if (rawBody.getBuffer() == nullptr)
   {
      // Not a received body: either none at all, or one set with setContents().
      return request.getContents();
   }

   holder = std::make_unique<OctetContents>(rawBody, OctetContents::getStaticType());
   return holder.get();
}

namespace
{
enum DigestCheckResult
{
   DigestMatch,
   DigestMismatch,
   DigestUnsupportedQop,
   DigestIncomplete,          // missing uri, or cnonce/nc with a qop
   DigestNoHashForAlgorithm   // the stored A1 has no usable hash for the algorithm
};
}

// Checks the response in auth, whose nonce, realm and algorithm the caller has
// already validated, against passwordOrResipPasswordHashA1.
static DigestCheckResult
checkDigestResponse(const SipMessage& request,
                    const Auth& auth,
                    const Data& realm,
                    const Data& passwordOrResipPasswordHashA1,
                    bool isPasswordHashResipA1,
                    DigestType digestType)
{
   const bool hasQop = auth.exists(p_qop);
   if (hasQop && auth.param(p_qop) != Symbols::auth && auth.param(p_qop) != Symbols::authInt)
   {
      InfoLog(<< "Unsupported qop=" << auth.param(p_qop));
      return DigestUnsupportedQop;
   }
   if (!auth.exists(p_uri) || (hasQop && (!auth.exists(p_cnonce) || !auth.exists(p_nc))))
   {
      return DigestIncomplete;
   }

   // RFC 3261 section 22.4: the digest-uri in the credentials must
   // be the Request-URI of this request. Without this check a
   // captured Authorization header can be replayed against a
   // different target with the same method inside the nonce window.
   // URI parameters are ignored; a missing port means the default
   // port for the scheme.
   const Uri& requestUri = request.header(h_RequestLine).uri();
   Uri authUri;
   try
   {
      authUri = Uri(auth.param(p_uri));
   }
   catch (...)
   {
      InfoLog(<< "Unparseable digest uri=" << auth.param(p_uri));
      return DigestMismatch;
   }
   const auto effectivePort = [](const Uri& uri)
   {
      return uri.port() != 0 ? uri.port()
                             : (isEqualNoCase(uri.scheme(), "sips") ? 5061 : 5060);
   };
   if (!isEqualNoCase(authUri.scheme(), requestUri.scheme()) ||
       authUri.user() != requestUri.user() ||
       !isEqualNoCase(authUri.host(), requestUri.host()) ||
       effectivePort(authUri) != effectivePort(requestUri))
   {
      InfoLog(<< "Digest uri=" << auth.param(p_uri)
              << " does not match Request-URI=" << requestUri);
      return DigestMismatch;
   }

   // The client picks the algorithm, and the stored A1 may have no hash for
   // it.  With an empty A1 the expected response would not depend on the
   // password.
   Data a1;
   if (isPasswordHashResipA1)
   {
      a1 = Helper::extractA1FromResipA1HashString(passwordOrResipPasswordHashA1, digestType);
      if (a1.empty())
      {
         InfoLog(<< "No " << DigestStream::getDigestName(digestType) << " hash in the A1 for this user.");
         return DigestNoHashForAlgorithm;
      }
   }

   const Data& qop = hasQop ? auth.param(p_qop) : Data::Empty;
   const Data& cnonce = hasQop ? auth.param(p_cnonce) : Data::Empty;
   const Data& nc = hasQop ? auth.param(p_nc) : Data::Empty;
   std::unique_ptr<Contents> bodyHolder;
   const Contents* entityBody = getDigestEntityBody(request, qop, bodyHolder);
   const Data& method = getMethodName(request.header(h_RequestLine).getMethod());

   const Data expected = isPasswordHashResipA1 ?
      Helper::makeResponseDigestWithA1(a1, method, auth.param(p_uri), auth.param(p_nonce),
                                       qop, cnonce, nc, entityBody, digestType) :
      Helper::makeResponseDigest(auth.param(p_username), passwordOrResipPasswordHashA1, realm,
                                 method, auth.param(p_uri), auth.param(p_nonce),
                                 qop, cnonce, nc, entityBody, digestType);

   const Data& response = auth.param(p_response);
   if (response.size() == expected.size() &&
       constantTimeEquals(response.data(), expected.data(), expected.size()))
   {
      return DigestMatch;
   }
   return DigestMismatch;
}

Helper::AuthResult
Helper::authenticateRequest(const SipMessage& request,
                            const Data& realm,
                            const Data& password,
                            int expiresDelta)
{
   return authenticateRequest(request, realm, password, expiresDelta, false /* isPasswordHashResipA1? */);
}

Helper::AuthResult
Helper::authenticateRequestWithA1(const SipMessage& request,
                                  const Data& realm,
                                  const Data& resipPasswordHashA1,
                                  int expiresDelta)
{
   return authenticateRequest(request, realm, resipPasswordHashA1, expiresDelta, true /* isPasswordHashResipA1? */);
}

static Data digest("digest");
Helper::AuthResult 
Helper::authenticateRequest(const SipMessage& request,
                            const Data& realm,
                            const Data& passwordOrResipPasswordHashA1,
                            int expiresDelta,
                            bool isPasswordHashResipA1)
{
   DebugLog(<< "Authenticating " << (isPasswordHashResipA1 ? "with HA1" : "") << ": realm=" << realm << " expires=" << expiresDelta);
   //DebugLog(<< request);

   // !bwc! Somewhat inefficient. Maybe optimize later.
   ParserContainer<Auth> auths;

   if (request.exists(h_ProxyAuthorizations))
   {
      auths.append(request.header(h_ProxyAuthorizations));
   }

   if (request.exists(h_Authorizations))
   {
      auths.append(request.header(h_Authorizations));
   }

   if (auths.empty())
   {
      DebugLog(<< "No authentication headers. Failing request.");
      return Failed;
   }

   // ?bwc? Why is const_iterator& operator=(const iterator& rhs)
   // not working properly?
   //ParserContainer<Auth>::const_iterator i = auths.begin();

   ParserContainer<Auth>::iterator i = auths.begin();
   bool noHashForAlgorithm = false;

   for (; i != auths.end(); i++)
   {
      if (i->exists(p_realm) &&
         i->exists(p_nonce) &&
         i->exists(p_response) &&
         i->param(p_realm) == realm)
      {
         if (!isEqualNoCase(i->scheme(), digest))
         {
            DebugLog(<< "Scheme must be Digest");
            continue;
         }

         DigestType digestType;
         if (!isDigestAlgorithmSupported((*i), digestType))
         {
            DebugLog(<< "Digest algorithm not supported");
            continue;
         }

         NonceHelper::Nonce x_nonce = getNonceHelper()->parseNonce(i->param(p_nonce));
         if (x_nonce.getCreationTime() == 0)
         {
            return BadlyFormed;
         }

         if (expiresDelta > 0)
         {
            uint64_t now = Timer::getTimeSecs();
            if (x_nonce.getCreationTime() + expiresDelta < now)
            {
               DebugLog(<< "Nonce has expired.");
               return Expired;
            }
         }

         Data then(x_nonce.getCreationTime());

         if (i->param(p_nonce) != makeNonce(request, then))
         {
            InfoLog(<< "Not my nonce.");
            return Failed;
         }

         InfoLog(<< " algorithm=" << DigestStream::getDigestName(digestType)
            << " username=" << (i->param(p_username))
            << " method=" << getMethodName(request.header(h_RequestLine).getMethod())
            << " uri=" << i->param(p_uri)
            << " nonce=" << i->param(p_nonce));

         switch (checkDigestResponse(request, *i, realm, passwordOrResipPasswordHashA1, isPasswordHashResipA1, digestType))
         {
         case DigestMatch:
            return Authenticated;
         case DigestMismatch:
         case DigestUnsupportedQop:
            return Failed;
         case DigestNoHashForAlgorithm:
            // Another credential in the request may use an algorithm we do have
            noHashForAlgorithm = true;
            break;
         case DigestIncomplete:
            break;
         }
      }
      else
      {
         return BadlyFormed;
      }
   }

   return noHashForAlgorithm ? Failed : BadlyFormed;
}

std::pair<Helper::AuthResult,Data>
Helper::advancedAuthenticateRequest(const SipMessage& request,
                                    const Data& realm,
                                    const Data& resipPasswordHashA1,
                                    int expiresDelta,
                                    bool proxyAuthorization)
{
   Data username;
   DebugLog(<< "Authenticating: realm=" << realm << " expires=" << expiresDelta);
   //DebugLog(<< request);

   const ParserContainer<Auth>* auths = 0;
   if (proxyAuthorization)
   {
      if (request.exists(h_ProxyAuthorizations))
      {
         auths = &request.header(h_ProxyAuthorizations);
      }
   }
   else
   {
      if (request.exists(h_Authorizations))
      {
         auths = &request.header(h_Authorizations);
      }
   }

   if (auths)
   {
      bool noHashForAlgorithm = false;
      for (ParserContainer<Auth>::const_iterator i = auths->begin(); i != auths->end(); i++)
      {
         if (i->exists(p_realm) &&
            i->exists(p_nonce) &&
            i->exists(p_response) &&
            i->param(p_realm) == realm)
         {
            if (!isEqualNoCase(i->scheme(), digest))
            {
               DebugLog(<< "Scheme must be Digest");
               continue;
            }

            DigestType digestType;
            if (!isDigestAlgorithmSupported((*i), digestType))
            {
               DebugLog(<< "Digest algorithm not supported");
               continue;
            }

            NonceHelper::Nonce x_nonce = getNonceHelper()->parseNonce(i->param(p_nonce));
            if (x_nonce.getCreationTime() == 0)
            {
               return make_pair(BadlyFormed, username);
            }

            if (expiresDelta > 0)
            {
               uint64_t now = Timer::getTimeSecs();
               if (x_nonce.getCreationTime() + expiresDelta < now)
               {
                  DebugLog(<< "Nonce has expired.");
                  return make_pair(Expired, username);
               }
            }

            Data then(x_nonce.getCreationTime());
            if (i->param(p_nonce) != makeNonce(request, then))
            {
               InfoLog(<< "Not my nonce. expected=" << makeNonce(request, then)
                  << " received=" << i->param(p_nonce)
                  << " then=" << then);

               return make_pair(BadlyFormed, username);
            }

            switch (checkDigestResponse(request, *i, realm, resipPasswordHashA1, true /* isPasswordHashResipA1? */, digestType))
            {
            case DigestMatch:
               if (i->exists(p_username))
               {
                  username = i->param(p_username);
               }
               return make_pair(Authenticated, username);
            case DigestMismatch:
            case DigestUnsupportedQop:
               return make_pair(Failed, username);
            case DigestNoHashForAlgorithm:
               // Another credential in the request may use an algorithm we do have
               noHashForAlgorithm = true;
               break;
            case DigestIncomplete:
               break;
            }
         }
         else
         {
            return make_pair(BadlyFormed, username);
         }
      }
      return make_pair(noHashForAlgorithm ? Failed : BadlyFormed, username);
   }
   DebugLog(<< "No authentication headers. Failing request.");
   return make_pair(Failed, username);
}

SipMessage*
Helper::makeProxyChallenge(const SipMessage& request, const Data& realm, bool useAuth, bool stale, const std::vector<DigestType>& digestTypes)
{
   return makeChallenge(request, realm, challengeQopFromUseAuthInt(useAuth), stale, true, digestTypes);
}

SipMessage*
Helper::makeProxyChallenge(const SipMessage& request, const Data& realm, ChallengeQop qop, bool stale, const std::vector<DigestType>& digestTypes)
{
   return makeChallenge(request, realm, qop, stale, true, digestTypes);
}

SipMessage*
Helper::makeWWWChallenge(const SipMessage& request, const Data& realm, bool useAuth, bool stale, const std::vector<DigestType>& digestTypes)
{
   return makeChallenge(request, realm, challengeQopFromUseAuthInt(useAuth), stale, false, digestTypes);
}

SipMessage*
Helper::makeWWWChallenge(const SipMessage& request, const Data& realm, ChallengeQop qop, bool stale, const std::vector<DigestType>& digestTypes)
{
   return makeChallenge(request, realm, qop, stale, false, digestTypes);
}

SipMessage*
Helper::makeChallenge(const SipMessage& request, const Data& realm, bool useAuth, bool stale, bool proxy, const std::vector<DigestType>& digestTypes)
{
   return makeChallenge(request, realm, challengeQopFromUseAuthInt(useAuth), stale, proxy, digestTypes);
}

SipMessage*
Helper::makeChallenge(const SipMessage& request, const Data& realm, ChallengeQop qop, bool stale, bool proxy, const std::vector<DigestType>& digestTypes)
{
   SipMessage* response;
   if (proxy)
   {
      response = Helper::makeResponse(request, 407);
   }
   else
   {
      response = Helper::makeResponse(request, 401);
   }
   if (digestTypes.empty())
   {
      addChallenge(*response, request, realm, qop, stale, proxy, MD5);
   }
   else
   {
      for (auto it = digestTypes.begin(); it != digestTypes.end(); ++it)
      {
         addChallenge(*response, request, realm, qop, stale, proxy, *it);
      }
   }
   return response;
}

void
Helper::addChallenge(SipMessage& response, const SipMessage& request, const Data& realm, bool useAuth, bool stale, bool proxy, DigestType digestType)
{
   addChallenge(response, request, realm, challengeQopFromUseAuthInt(useAuth), stale, proxy, digestType);
}

void
Helper::addChallenge(SipMessage& response, const SipMessage& request, const Data& realm, ChallengeQop qop, bool stale, bool proxy, DigestType digestType)
{
   Auth auth;
   auth.scheme() = Symbols::Digest;
   Data timestamp(Timer::getTimeSecs());
   auth.param(p_nonce) = makeNonce(request, timestamp);
   auth.param(p_algorithm) = DigestStream::getDigestName(digestType);
   auth.param(p_realm) = realm;
   switch (qop)
   {
   case ChallengeQop::None:
      break;
   case ChallengeQop::Auth:
      auth.param(p_qopOptions) = Symbols::auth;
      break;
   case ChallengeQop::AuthAndAuthInt:
      auth.param(p_qopOptions) = "auth,auth-int";
      break;
   }
   if (stale)
   {
      auth.param(p_stale) = "true";
   }
   if (proxy)
   {
      response.header(h_ProxyAuthenticates).push_back(auth);
   }
   else
   {
      response.header(h_WWWAuthenticates).push_back(auth);
   }
}

// priority-order list of preferred qop tokens.  auth comes first:  auth-int
// also covers the body, so it fails whenever an element on the path (an SBC,
// a NAT ALG, a B2BUA) rewrites the SDP.
static Data preferredTokens[] =
{
   "auth",
   "auth-int"
};
static size_t pTokenSize = sizeof(preferredTokens) / sizeof(*preferredTokens);
Data
Helper::qopOption(const Auth& challenge)
{
   bool found = false;
   size_t index = pTokenSize;
   if (challenge.exists(p_qopOptions) && !challenge.param(p_qopOptions).empty())
   {
      ParseBuffer pb(challenge.param(p_qopOptions).data(), challenge.param(p_qopOptions).size());
      do
      {
         const char* anchor = pb.skipWhitespace();
         pb.skipToChar(Symbols::COMMA[0]);
         Data q;
         pb.data(q, anchor);
         if (!pb.eof())
         {
            pb.skipChar();
         }
         for (size_t i = 0; i < pTokenSize; i++)
         {
            if (q == preferredTokens[i])
            {
               // found a preferred token; is it higher priority?
               if (i < index)
               {
                  found = true;
                  index = i;
               }
            }
         }
      } while (!pb.eof());
   }

   if (found)
   {
      return preferredTokens[index];
   }

   return Data::Empty;
}

void 
Helper::updateNonceCount(unsigned int& nonceCount, Data& nonceCountString)
{
   if (!nonceCountString.empty())
   {
      return;
   }
   nonceCount++;
   {
      //DataStream s(nonceCountString);

      //s << std::setw(8) << std::setfill('0') << std::hex << nonceCount;
      constexpr size_t bufSize = 128;
      char buf[bufSize];
      *buf = 0;

      std::snprintf(buf, bufSize, "%08x", nonceCount);
      nonceCountString = buf;
   }
   DebugLog(<< "nonceCount is now: [" << nonceCountString << "]");
}

bool
Helper::algorithmAndQopSupported(const Auth& challenge)
{
   DigestType digestType; // Will be discarded
   return algorithmAndQopSupported(challenge, digestType);
}

bool 
Helper::algorithmAndQopSupported(const Auth& challenge, DigestType& digestType)
{
   if (!(challenge.exists(p_nonce) && challenge.exists(p_realm)))
   {
      return false;
   }
   return (isDigestAlgorithmSupported(challenge, digestType) &&
           (!challenge.exists(p_qop) ||
            isEqualNoCase(challenge.param(p_qop), Symbols::auth) ||
            isEqualNoCase(challenge.param(p_qop), Symbols::authInt)));
}


SipMessage&
Helper::addAuthorization(SipMessage& request,
                         const SipMessage& challenge,
                         const Data& username,
                         const Data& password,
                         const Data& cnonce,
                         unsigned int& nonceCount)
{
   Data nonceCountString = Data::Empty;

   resip_assert(challenge.isResponse());
   resip_assert(challenge.header(h_StatusLine).responseCode() == 401 ||
      challenge.header(h_StatusLine).responseCode() == 407);

   const ParserContainer<Auth>* pChallengeAuthenticates;
   ParserContainer<Auth>* pRequestAuthorizations;

   if (challenge.exists(h_ProxyAuthenticates))
   {
      pChallengeAuthenticates = &challenge.header(h_ProxyAuthenticates);
      pRequestAuthorizations = &request.header(h_ProxyAuthorizations);
   }
   else if (challenge.exists(h_WWWAuthenticates))
   {
      pChallengeAuthenticates = &challenge.header(h_WWWAuthenticates);
      pRequestAuthorizations = &request.header(h_Authorizations);
   }
   else
   {
      return request;
   }

   // iterate all auth challenges and add challenge response to request authorization header with the first supported digest algorithm
   for (auto i = pChallengeAuthenticates->begin(); i != pChallengeAuthenticates->end(); i++)
   {
      DigestType digestType;
      if (isDigestAlgorithmSupported(*i, digestType))
      {
         pRequestAuthorizations->push_back(makeChallengeResponseAuth(request, username, password, *i,
            cnonce, nonceCount, nonceCountString));
         break;
      }
   }

   return request;
}

Auth 
Helper::makeChallengeResponseAuth(const SipMessage& request,
                                  const Data& username,
                                  const Data& password,
                                  const Auth& challenge,
                                  const Data& cnonce,
                                  unsigned int& nonceCount,
                                  Data& nonceCountString)
{
   Auth auth;
   Data authQop = qopOption(challenge);
   if(!authQop.empty())
   {
       updateNonceCount(nonceCount, nonceCountString);
   }
   makeChallengeResponseAuth(request, username, password, challenge, cnonce, authQop, nonceCountString, auth);
   return auth;
}

void
Helper::makeChallengeResponseAuth(const SipMessage& request,
                                  const Data& username,
                                  const Data& password,
                                  const Auth& challenge,
                                  const Data& cnonce,
                                  const Data& authQop,
                                  const Data& nonceCountString,
                                  Auth& auth)
{
   auth.scheme() = Symbols::Digest;
   auth.param(p_username) = username;
   resip_assert(challenge.exists(p_realm));
   auth.param(p_realm) = challenge.param(p_realm);
   resip_assert(challenge.exists(p_nonce));
   auth.param(p_nonce) = challenge.param(p_nonce);
   Data digestUri;
   {
      DataStream s(digestUri);
      //s << request.header(h_RequestLine).uri().host(); // wrong 
      s << request.header(h_RequestLine).uri(); // right 
   }
   auth.param(p_uri) = digestUri;

   DigestType digestType = MD5;
   isDigestAlgorithmSupported(challenge, digestType);

   if (!authQop.empty())
   {
      auth.param(p_response) = Helper::makeResponseDigest(username, 
                                                          password,
                                                          challenge.param(p_realm), 
                                                          getMethodName(request.header(h_RequestLine).getMethod()), 
                                                          digestUri, 
                                                          challenge.param(p_nonce),
                                                          authQop,
                                                          cnonce,
                                                          nonceCountString,
                                                          request.getContents(),
                                                          digestType);
      auth.param(p_cnonce) = cnonce;
      auth.param(p_nc) = nonceCountString;
      auth.param(p_qop) = authQop;
   }
   else
   {
      resip_assert(challenge.exists(p_realm));
      auth.param(p_response) = Helper::makeResponseDigest(username, 
                                                          password,
                                                          challenge.param(p_realm), 
                                                          getMethodName(request.header(h_RequestLine).getMethod()),
                                                          digestUri, 
                                                          challenge.param(p_nonce),
                                                          Data::Empty /* qop */, Data::Empty /* cnonce */, Data::Empty /* cnonceCount */, 0 /* body */,
                                                          digestType);
   }
   
   if (challenge.exists(p_algorithm))
   {
      auth.param(p_algorithm) = challenge.param(p_algorithm);
   }
   else
   {
      auth.param(p_algorithm) = "MD5";
   }

   if (challenge.exists(p_opaque) && challenge.param(p_opaque).size() > 0)
   {
      auth.param(p_opaque) = challenge.param(p_opaque);
   }
}

Auth 
Helper::makeChallengeResponseAuthWithA1(const SipMessage& request,
                                        const Data& username,
                                        const Data& resipPasswordHashA1,
                                        const Auth& challenge,
                                        const Data& cnonce,
                                        unsigned int& nonceCount,
                                        Data& nonceCountString)
{
   Auth auth;
   Data authQop = qopOption(challenge);
   if(!authQop.empty())
   {
       updateNonceCount(nonceCount, nonceCountString);
   }
   makeChallengeResponseAuthWithA1(request, username, resipPasswordHashA1, challenge, cnonce, authQop, nonceCountString, auth);
   return auth;
}

void
Helper::makeChallengeResponseAuthWithA1(const SipMessage& request,
                                        const Data& username,
                                        const Data& resipPasswordHashA1,
                                        const Auth& challenge,
                                        const Data& cnonce,
                                        const Data& authQop,
                                        const Data& nonceCountString,
                                        Auth& auth)
{
   auth.scheme() = Symbols::Digest;
   auth.param(p_username) = username;
   resip_assert(challenge.exists(p_realm));
   auth.param(p_realm) = challenge.param(p_realm);
   resip_assert(challenge.exists(p_nonce));
   auth.param(p_nonce) = challenge.param(p_nonce);
   Data digestUri;
   {
      DataStream s(digestUri);
      //s << request.const_header(h_RequestLine).uri().host(); // wrong 
      s << request.const_header(h_RequestLine).uri(); // right 
   }
   auth.param(p_uri) = digestUri;

   DigestType digestType = MD5;
   isDigestAlgorithmSupported(challenge, digestType);

   const Data a1 = Helper::extractA1FromResipA1HashString(resipPasswordHashA1, digestType);
   if (a1.empty())
   {
      // A response made from an empty A1 would not depend on the password, so
      // send none.  ClientAuthManager checks isDigestTypeSupportedInResipA1HashString
      // before it gets here.
      WarningLog(<< "No " << DigestStream::getDigestName(digestType) << " hash in the A1 for " << username
                 << ", sending credentials without a response");
   }
   else if (!authQop.empty())
   {
      auth.param(p_response) = Helper::makeResponseDigestWithA1(a1,
                                                                getMethodName(request.header(h_RequestLine).getMethod()), 
                                                                digestUri, 
                                                                challenge.param(p_nonce),
                                                                authQop,
                                                                cnonce,
                                                                nonceCountString,
                                                                request.getContents(),
                                                                digestType);
      auth.param(p_cnonce) = cnonce;
      auth.param(p_nc) = nonceCountString;
      auth.param(p_qop) = authQop;
   }
   else
   {
      resip_assert(challenge.exists(p_realm));
      auth.param(p_response) = Helper::makeResponseDigestWithA1(a1,
                                                                getMethodName(request.header(h_RequestLine).getMethod()),
                                                                digestUri, 
                                                                challenge.param(p_nonce),
                                                                Data::Empty, Data::Empty, Data::Empty, 0,
                                                                digestType);
   }
   
   if (challenge.exists(p_algorithm))
   {
      auth.param(p_algorithm) = challenge.param(p_algorithm);
   }
   else
   {
      auth.param(p_algorithm) = "MD5";
   }

   if (challenge.exists(p_opaque) && challenge.param(p_opaque).size() > 0)
   {
      auth.param(p_opaque) = challenge.param(p_opaque);
   }
}

Data
Helper::makeResponseDigestWithA1(const Data& a1,
                                 const Data& method, const Data& digestUri, const Data& nonce,
                                 const Data& qop, const Data& cnonce, const Data& cnonceCount,
                                 const Contents* entityBody,
                                 DigestType digestType)
{
#ifdef RESIP_DIGEST_LOGGING
   Data _a2;
   DataStream a2(_a2);
#else
   DigestStream a2(digestType);
#endif
   a2 << method
      << Symbols::COLON
      << digestUri;

   if (qop == Symbols::authInt)
   {
      if (entityBody)
      {
         DigestStream eStream(digestType);
         eStream << *entityBody;
         a2 << Symbols::COLON << eStream.getHex();
#ifdef RESIP_DIGEST_LOGGING
         StackLog(<< "auth-int, body length = " << eStream.bytesTaken());
#endif
      }
      else
      {
         // No body, use digest of empty string
         a2 << Symbols::COLON << DigestStream(digestType).getHex();
#ifdef RESIP_DIGEST_LOGGING
         StackLog(<< "auth-int, no body");
#endif
      }
   }

#ifdef RESIP_DIGEST_LOGGING
   Data _r;
   DataStream r(_r);
#else
   DigestStream r(digestType);
#endif
   r << a1
      << Symbols::COLON
      << nonce
      << Symbols::COLON;

   if (!qop.empty())
   {
      r << cnonceCount
         << Symbols::COLON
         << cnonce
         << Symbols::COLON
         << qop
         << Symbols::COLON;
   }
#ifdef RESIP_DIGEST_LOGGING
   a2.flush();
   StackLog(<< "A2 = " << _a2);
   DigestStream a2digest(digestType);
   a2digest << _a2;
   r << a2digest.getHex();
   r.flush();
   StackLog(<< "response to be hashed (HA1:nonce:HA2) = " << _r);
   DigestStream rdigest(digestType);
   rdigest << _r;
   return rdigest.getHex();
#else
   r << a2.getHex();

   return r.getHex();
#endif
}

//RFC 2617 3.2.2.1
Data
Helper::makeResponseDigest(const Data& username, const Data& password, const Data& realm,
   const Data& method, const Data& digestUri, const Data& nonce,
   const Data& qop, const Data& cnonce, const Data& cnonceCount,
   const Contents* entity, DigestType digestType)
{
   DigestStream a1(digestType);
   a1 << username
      << Symbols::COLON
      << realm
      << Symbols::COLON
      << password;

   return makeResponseDigestWithA1(a1.getHex(), method, digestUri, nonce, qop,
      cnonce, cnonceCount, entity, digestType);
}

Data
Helper::makeEntityBodyHash(const SipMessage& request, DigestType digestType)
{
   std::unique_ptr<Contents> bodyHolder;
   const Contents* entityBody = getDigestEntityBody(request, Symbols::authInt, bodyHolder);
   DigestStream body(digestType);
   if (entityBody)
   {
      body << *entityBody;
   }
   return body.getHex();
}

Uri
Helper::makeUri(const Data& aor, const Data& scheme)
{
   resip_assert(!aor.prefix("sip:"));
   resip_assert(!aor.prefix("sips:"));
   
   Data tmp(aor.size() + scheme.size() + 1, Data::Preallocate);
   tmp += scheme;
   tmp += Symbols::COLON;
   tmp += aor;
   Uri uri(tmp);
   return uri;
}

void
Helper::processStrictRoute(SipMessage& request)
{
   if (request.exists(h_Routes) && 
       !request.const_header(h_Routes).empty() &&
       !request.const_header(h_Routes).front().uri().exists(p_lr))
   {
      // The next hop is a strict router.  Move the next hop into the
      // Request-URI and move the ultimate destination to the end of the
      // route list.  Force the message target to be the next hop router.
      request.header(h_Routes).push_back(NameAddr(request.const_header(h_RequestLine).uri()));
      request.header(h_RequestLine).uri() = request.const_header(h_Routes).front().uri();
      request.header(h_Routes).pop_front(); // !jf!
      resip_assert(!request.hasForceTarget());
      request.setForceTarget(request.const_header(h_RequestLine).uri());
   }
}

void
Helper::massageRoute(const SipMessage& request, NameAddr& rt)
{
   resip_assert(request.isRequest());
   // .bwc. Let's not record-route with a tel uri or something, shall we?
   // If the topmost route header is malformed, we can get along without.
   if (!request.empty(h_Routes) && 
       request.header(h_Routes).front().isWellFormed() &&
       (request.header(h_Routes).front().uri().scheme() == "sip" ||
        request.header(h_Routes).front().uri().scheme() == "sips" ))
   {
      rt.uri().scheme() = request.header(h_Routes).front().uri().scheme();
   }
   else if(request.header(h_RequestLine).uri().scheme() == "sip" ||
           request.header(h_RequestLine).uri().scheme() == "sips")
   {
      rt.uri().scheme() = request.header(h_RequestLine).uri().scheme();
   }
   
   rt.uri().param(p_lr);
}

int
Helper::getPortForReply(SipMessage& request)
{
   resip_assert(request.isRequest());
   int port = 0;
   TransportType transportType = toTransportType(
      request.const_header(h_Vias).front().transport());
   if(isReliable(transportType))
   {
      // 18.2.2 - bullet 1 and 2 
      port = request.getSource().getPort();
      if(port == 0) // .slg. not sure if it makes sense for sourcePort to be 0
      {
         port = request.const_header(h_Vias).front().sentPort();
      }
   }
   else   // unreliable transport 18.2.2 bullets 3 and 4
   {
      if (request.const_header(h_Vias).front().exists(p_rport))
      {
         port = request.getSource().getPort();
      }
      else
      {
         port = request.const_header(h_Vias).front().sentPort();
      }
   }

   // If we haven't got a valid port yet, then use the default
   if (port <= 0 || port > 65535) 
   {
      if(transportType == TLS ||
         transportType == DTLS)
      {
         port = Symbols::DefaultSipsPort;
      }
      else
      {
         port = Symbols::DefaultSipPort;
      }
   }
   return port;
}

Uri 
Helper::fromAor(const Data& aor, const Data& scheme)
{
   return makeUri(aor, scheme);
}

bool
Helper::validateMessage(const SipMessage& message,resip::Data* reason)
{
   if (message.empty(h_To) || 
       message.empty(h_From) || 
       message.empty(h_CSeq) || 
       message.empty(h_CallId) || 
       message.empty(h_Vias) ||
       message.empty(h_Vias))
   {
      InfoLog(<< "Missing mandatory header fields (To, From, CSeq, Call-Id or Via)");
      DebugLog(<< message);
      if(reason) *reason="Missing mandatory header field";
      return false;
   }
   else
   {
      if(!message.header(h_CSeq).isWellFormed())
      {
         InfoLog(<<"Malformed CSeq header");
         if(reason) *reason="Malformed CSeq header";
         return false;
      }
      
      if(!message.header(h_Vias).front().isWellFormed())
      {
         InfoLog(<<"Malformed topmost Via header");
         if(reason) *reason="Malformed topmost Via header";
         return false;
      }
      
      if (message.isRequest())
      {
         if(!message.header(h_RequestLine).isWellFormed())
         {
            InfoLog(<< "Illegal request line");
            if(reason) *reason="Malformed Request Line";
            return false;            
         }
         
         if(message.header(h_RequestLine).method()!=message.header(h_CSeq).method())
         {
            InfoLog(<< "Method mismatch btw Request Line and CSeq");
            if(reason) *reason="Method mismatch btw Request Line and CSeq";
            return false;
         }
      }
      else
      {
         if(!message.header(h_StatusLine).isWellFormed())
         {
            InfoLog(<< "Malformed status line");
            if(reason) *reason="Malformed status line";
            return false;            
         }
      }
      
      return true;
   }
}

#if defined(USE_SSL) && !defined(OPENSSL_NO_BF)
#include <openssl/opensslv.h>
#include <openssl/blowfish.h>
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
#include <openssl/evp.h>
#include <openssl/params.h>
#include <openssl/core_names.h>
#endif

static const Data sep("[]");
static const Data pad("\0\0\0\0\0\0\0", 7);
static const Data GRUU("_GRUU");
static const int saltBytes(16);

Data
Helper::gruuUserPart(const Data& instanceId,
                     const Data& aor,
                     const Data& key)
{
   unsigned char ivec[8];      

   ivec[0] = '\x6E';
   ivec[1] = '\xE7';
   ivec[2] = '\xB0';
   ivec[3] = '\x4A';
   ivec[4] = '\x45';
   ivec[5] = '\x93';
   ivec[6] = '\x7D';
   ivec[7] = '\x51';

   const Data salt(resip::Random::getCryptoRandomHex(saltBytes));

   const Data token(salt + instanceId + sep + aor + '\0' +
                    pad.substr(0, (8 - ((salt.size() + 
                                         instanceId.size() + 
                                         sep.size() + 1 
                                         + aor.size() ) % 8))
                               % 8));
   std::vector<unsigned char> out;

#if OPENSSL_VERSION_NUMBER < 0x30000000L
   out.resize(token.size());

   BF_KEY fish;
   BF_set_key(&fish, (int)key.size(), (const unsigned char*)key.data());

   BF_cbc_encrypt((const unsigned char*)token.data(),
                  &out[0],
                  (long)token.size(),
                  &fish,
                  ivec,
                  BF_ENCRYPT);
#else
   const EVP_CIPHER* pCipher = EVP_bf_cbc();
   std::size_t out_size = token.size();
   int block_size = EVP_CIPHER_get_block_size(pCipher);
   if (block_size > 1)
   {
      std::size_t tail_size = out_size % block_size;
      if (tail_size > 0)
         out_size += block_size - tail_size;
   }
   out.resize(out_size);

   std::unique_ptr<EVP_CIPHER_CTX, OpenSSLDeleter> pCipherCtx(EVP_CIPHER_CTX_new());
   if (!pCipherCtx)
      throw std::bad_alloc();

   std::size_t keylen = key.size();
   const OSSL_PARAM params[] = {
      OSSL_PARAM_construct_size_t(OSSL_CIPHER_PARAM_KEYLEN, &keylen),
      OSSL_PARAM_construct_end()
   };
   int res = EVP_EncryptInit_ex2(pCipherCtx.get(), pCipher,
      reinterpret_cast<const unsigned char*>(key.data()), ivec, params);
   if (res <= 0)
      throw std::runtime_error("Failed to initialize encryption context");

   resip_assert(static_cast<unsigned int>(EVP_CIPHER_CTX_get_iv_length(pCipherCtx.get())) <= sizeof(ivec));

   int outlen = static_cast<int>(out_size);
   res = EVP_EncryptUpdate(pCipherCtx.get(), out.data(), &outlen,
      reinterpret_cast<const unsigned char*>(token.data()), (int)token.size());
   if (res > 0)
   {
      resip_assert(static_cast<unsigned int>(outlen) <= out_size);
      int outlen2 = static_cast<int>(out_size - outlen);
      res = EVP_EncryptFinal_ex(pCipherCtx.get(), out.data() + outlen, &outlen2);
      if (res > 0)
      {
         outlen += outlen2;
         resip_assert(static_cast<unsigned int>(outlen) <= out_size);
         out.resize(static_cast<unsigned int>(outlen));
      }
   }

   if (res <= 0)
      throw std::runtime_error("Failed to encrypt GRUU user part");
#endif

   return GRUU + Data(out.data(), (Data::size_type)out.size()).base64encode(true/*safe URL*/);
}

std::pair<Data, Data>
Helper::fromGruuUserPart(const Data& gruuUserPart,
                         const Data& key)
{
   unsigned char ivec[8];      

   ivec[0] = '\x6E';
   ivec[1] = '\xE7';
   ivec[2] = '\xB0';
   ivec[3] = '\x4A';
   ivec[4] = '\x45';
   ivec[5] = '\x93';
   ivec[6] = '\x7D';
   ivec[7] = '\x51';

   if (gruuUserPart.size() < GRUU.size())
   {
      return std::pair<Data, Data>();
   }

   const Data gruu = gruuUserPart.substr(GRUU.size());
   const Data decoded = gruu.base64decode();
   std::vector<unsigned char> out(gruuUserPart.size() + 1);

#if OPENSSL_VERSION_NUMBER < 0x30000000L
   BF_KEY fish;
   BF_set_key(&fish, (int)key.size(), (const unsigned char*)key.data());

   BF_cbc_encrypt((const unsigned char*)decoded.data(),
                  &out[0],
                  (long)decoded.size(),
                  &fish,
                  ivec,
                  BF_DECRYPT);
#else
   std::unique_ptr<EVP_CIPHER_CTX, OpenSSLDeleter> pCipherCtx(EVP_CIPHER_CTX_new());
   if (!pCipherCtx)
      throw std::bad_alloc();

   std::size_t keylen = key.size();
   const OSSL_PARAM params[] = {
       OSSL_PARAM_construct_size_t(OSSL_CIPHER_PARAM_KEYLEN, &keylen),
       OSSL_PARAM_construct_end()
   };
   int res = EVP_DecryptInit_ex2(pCipherCtx.get(), EVP_bf_cbc(),
      reinterpret_cast<const unsigned char*>(key.data()), ivec, params);
   if (res <= 0)
      throw std::runtime_error("Failed to initialize decryption context");

   resip_assert(static_cast<unsigned int>(EVP_CIPHER_CTX_get_iv_length(pCipherCtx.get())) <= sizeof(ivec));

   const std::size_t out_size = out.size();
   int outlen = static_cast<int>(out_size);
   res = EVP_DecryptUpdate(pCipherCtx.get(), out.data(), &outlen,
      reinterpret_cast<const unsigned char*>(decoded.data()), (int)decoded.size());
   if (res > 0)
   {
      resip_assert(static_cast<unsigned int>(outlen) <= out_size);
      int outlen2 = static_cast<int>(out_size - outlen);
      res = EVP_DecryptFinal_ex(pCipherCtx.get(), out.data() + outlen, &outlen2);
      if (res > 0)
      {
         outlen += outlen2;
         resip_assert(static_cast<unsigned int>(outlen) <= out_size);
         out.resize(static_cast<unsigned int>(outlen));
      }
   }

   if (res <= 0)
      throw std::runtime_error("Failed to decrypt GRUU user part");
#endif

   const Data pair(out.data(), (Data::size_type)out.size());

   Data::size_type pos = pair.find(sep);
   if (pos == Data::npos)
   {
      return std::pair<Data, Data>();
   }

   return std::make_pair(pair.substr(2*saltBytes, pos), // strip out the salt
                         pair.substr(pos+sep.size()));
}
#endif

Helper::ContentsSecAttrs::ContentsSecAttrs(std::unique_ptr<Contents> contents,
                                           std::unique_ptr<SecurityAttributes> attributes)
   : mContents(std::move(contents)),
     mAttributes(std::move(attributes))
{}


Contents*
extractFromPkcs7Recurse(Contents* tree,
                        const Data& signerAor,
                        const Data& receiverAor,
                        SecurityAttributes* attributes,
                        Security& security)
{
   Pkcs7Contents* pk;
   if ((pk = dynamic_cast<Pkcs7Contents*>(tree)))
   {
      InfoLog( << "GREG1: " << *pk );
#if defined(USE_SSL)
      Contents* contents = security.decrypt(receiverAor, pk);
      if (contents)
      {
         attributes->setEncrypted();
      }
      return contents;
#else
      return 0;
#endif
   }
   MultipartSignedContents* mps;
   if ((mps = dynamic_cast<MultipartSignedContents*>(tree)))
   {
      InfoLog( << "GREG2: " << *mps );
#if defined(USE_SSL)
      Data signer;
      SignatureStatus sigStatus;
      Contents* b = extractFromPkcs7Recurse(security.checkSignature(mps, 
                                                                    &signer,
                                                                    &sigStatus),
                                            signerAor,
                                            receiverAor, attributes, security);
      attributes->setSigner(signer);
      attributes->setSignatureStatus(sigStatus);
      return b->clone();
#else
      return mps->parts().front()->clone();
#endif      
   }
   MultipartAlternativeContents* alt;
   if ((alt = dynamic_cast<MultipartAlternativeContents*>(tree)))
   {
      InfoLog( << "GREG3: " << *alt );
      for (MultipartAlternativeContents::Parts::reverse_iterator i = alt->parts().rbegin();
           i != alt->parts().rend(); ++i)
      {
         Contents* b = extractFromPkcs7Recurse(*i, signerAor, receiverAor, attributes, security);
         if (b)
         {
            return b;
         }
      }
   }

   MultipartMixedContents* mult;
   if ((mult = dynamic_cast<MultipartMixedContents*>(tree)))
   {
      InfoLog( << "GREG4: " << *mult );
      for (MultipartMixedContents::Parts::iterator i = mult->parts().begin();
           i != mult->parts().end(); ++i)
      {
         Contents* b = extractFromPkcs7Recurse(*i, signerAor, receiverAor,
                                               attributes, security);
         if (b)
         {
            return b;
         }
      };

      return 0;
   }

   return tree->clone();
}

Helper::ContentsSecAttrs
Helper::extractFromPkcs7(const SipMessage& message, 
                         Security& security)
{
   SecurityAttributes* attr = new SecurityAttributes;
   // .dlb. currently flattening SecurityAttributes?
   //attr->setIdentity(message.getIdentity());
   attr->setIdentity(message.header(h_From).uri().getAor());
   Contents *b = message.getContents();
   if (b) 
   {
      Data fromAor(message.header(h_From).uri().getAor());
      Data toAor(message.header(h_To).uri().getAor());
      if (message.isRequest())
      {
         b = extractFromPkcs7Recurse(b, fromAor, toAor, attr, security);
      }
      else // its a response
      {
         b = extractFromPkcs7Recurse(b, toAor, fromAor, attr, security);
      }
   }
   std::unique_ptr<Contents> c(b);
   std::unique_ptr<SecurityAttributes> a(attr);
   return ContentsSecAttrs(std::move(c), std::move(a));
}

Helper::FailureMessageEffect 
Helper::determineFailureMessageEffect(const SipMessage& response,
    const std::set<int>* additionalTransactionTerminatingResponses)
{
   resip_assert(response.isResponse());
   int code = response.header(h_StatusLine).statusCode();
   resip_assert(code >= 400);
   
   if (additionalTransactionTerminatingResponses &&
       (additionalTransactionTerminatingResponses->end() != additionalTransactionTerminatingResponses->find(code)))
   {
      return Helper::TransactionTermination;
   }

   switch(code)
   {
      case 404:
      case 410:
      case 416:
      case 480:  // but maybe not, still not quite decided:
      case 481:
      case 482: // but maybe not, still not quite decided:
      case 484:
      case 485:
      case 502:
      case 604:
         return DialogTermination;
      case 403:
      case 489: //only for only subscription
      case 408:  //again, maybe not. This seems best.
         return UsageTermination;      
      case 400:
      case 401:
      case 402:
      case 405:  //doesn't agree w/  -00 of dialogusage
      case 406:
      case 412:
      case 413:
      case 414:
      case 415:
      case 420:
      case 421:
      case 423:

      case 429: // but if this the refer creating the Subscription, no sub will be created.
      case 486:
      case 487:
      case 488:
      case 491: 
      case 493:
      case 494:
      case 500:
      case 505:
      case 513:
      case 603:
      case 606:
         return TransactionTermination;
      case 483: // who knows, gravefully terminate or just destroy dialog
      case 501:
         return ApplicationDependant;
      default:
         if (code < 600)
         {
            if (response.exists(h_RetryAfter))

            {
               return RetryAfter;
            }
            else
            {
               return OptionalRetryAfter;
            }
         }
         else
         {
            if (response.exists(h_RetryAfter))
            {
               return RetryAfter;
            }
            else
            {
               return ApplicationDependant;
            }
         }
   }
}

SdpContents* 
Helper::getSdpRecurse(Contents* tree)
{
   if (dynamic_cast<SdpContents*>(tree))
   {
      return static_cast<SdpContents*>(tree);
   }

   MultipartSignedContents* mps;
   if ((mps = dynamic_cast<MultipartSignedContents*>(tree)))
   {
      try
      {
         // Read the parts through the const overload.  The mutable one runs the
         // non-const checkParsed(), which marks the body DIRTY, and this
         // function only reads.  Once the body is DIRTY,
         // BaseSecurity::checkSignature() no longer has the bytes that arrived
         // and has to fall back to a re-encoding.  DUM callers are shielded by
         // EncryptionManager running first, direct Helper::getSdp() callers are
         // not.
         const MultipartSignedContents* constMps = mps;
         const MultipartSignedContents::Parts& parts = constMps->parts();

         // front() below needs a part to hand out.
         if (parts.empty())
         {
            return 0;
         }

         Contents* contents = getSdpRecurse(parts.front());
         return static_cast<SdpContents*>(contents);
      }
      catch (ParseException& e)
      {
         ErrLog(<< e.name() << endl << e.getMessage());       
      }
      catch (BaseException& e)
      {
         ErrLog(<< e.name() << endl << e.getMessage());
      }

      return 0;
   }

   MultipartAlternativeContents* alt;
   if ((alt = dynamic_cast<MultipartAlternativeContents*>(tree)))
   {
      try
      {
         for (MultipartAlternativeContents::Parts::reverse_iterator i = alt->parts().rbegin();
              i != alt->parts().rend(); ++i)
         {
            Contents* contents = getSdpRecurse(*i);
            if (contents)
            {
               return static_cast<SdpContents*>(contents);
            }
         }
      }
      catch (ParseException& e)
      {
         ErrLog(<< e.name() << endl << e.getMessage());
      }
      catch (BaseException& e)
      {
         ErrLog(<< e.name() << endl << e.getMessage());
      }

      return 0;
   }

   MultipartMixedContents* mult;
   if ((mult = dynamic_cast<MultipartMixedContents*>(tree)))
   {

      try
      {
         for (MultipartMixedContents::Parts::iterator i = mult->parts().begin();
              i != mult->parts().end(); ++i)
         {
            Contents* contents = getSdpRecurse(*i);
            if (contents)
            {
               return static_cast<SdpContents*>(contents);
            }
         }
      }
      catch (ParseException& e)
      {
         ErrLog(<< e.name() << endl << e.getMessage());
      }
      catch (BaseException& e)
      {
         ErrLog(<< e.name() << endl << e.getMessage());
      }

      return 0;
   }

   return 0;
}

unique_ptr<SdpContents> Helper::getSdp(Contents* tree)
{
   if (tree) 
   {
      SdpContents* sdp = getSdpRecurse(tree);

      if (sdp)
      {
         //DebugLog(<< "Got sdp");
         return unique_ptr<SdpContents>(static_cast<SdpContents*>(sdp->clone()));
      }
   }

   //DebugLog(<< "No sdp");
   return nullptr;
}

bool 
Helper::isClientBehindNAT(const SipMessage& request, bool privateToPublicOnly)
{
   resip_assert(request.isRequest());
   resip_assert(!request.header(h_Vias).empty());

   // If received parameter is on top Via, then the source of the message doesn't match
   // the address provided in the via.  Assume this is because the sender is behind a NAT.
   // The assumption here is that this SipStack instance is the first hop in a public SIP server
   // architecture, and that clients are directly connected to this instance.
   if(request.header(h_Vias).front().exists(p_received))
   {
      if(privateToPublicOnly)
      {
         // Ensure the via host is an IP address (note: web-rtc uses hostnames here instead)
         if(DnsUtil::isIpV4Address(request.header(h_Vias).front().sentHost()) 
#ifdef USE_IPV6
             || DnsUtil::isIpV6Address(request.header(h_Vias).front().sentHost())
#endif
             )
         {
            if(Tuple(request.header(h_Vias).front().sentHost(), 0, UNKNOWN_TRANSPORT).isPrivateAddress() &&
                !Tuple(request.header(h_Vias).front().param(p_received), 0, UNKNOWN_TRANSPORT).isPrivateAddress())
            {
                return true;
            }
            else
            {
                return false;
            }
         }
         else
         {
             // In this case the via host is likely a hostname (possible with web-rtc) and we will assume the
             // client is behind a NAT, even though we don't know for sure
             return !Tuple(request.header(h_Vias).front().param(p_received), 0, UNKNOWN_TRANSPORT).isPrivateAddress();
         }
      }
      return true;
   }
   return false;
}

Tuple
Helper::getClientPublicAddress(const SipMessage& request)
{
   resip_assert(request.isRequest());
   resip_assert(!request.header(h_Vias).empty());

   // Iterate through Via's starting at the bottom (closest to the client).  Return the first
   // public address found from received parameter if present, or Via host.
   Vias::const_iterator it = request.header(h_Vias).end();
   while(true)
   {
      it--;
      if(it->exists(p_received))
      {
         // Check IP from received parameter
         Tuple address(it->param(p_received), 0, UNKNOWN_TRANSPORT);
         if(!address.isPrivateAddress())
         {
            address.setPort(it->exists(p_rport) ? it->param(p_rport).port() : it->sentPort());
            address.setType(Tuple::toTransport(it->transport()));
            return address;
         }
      }

      // Check IP from Via sentHost
      if(DnsUtil::isIpV4Address(it->sentHost())  // Ensure the via host is an IP address (note: web-rtc uses hostnames here instead)
#ifdef USE_IPV6
          || DnsUtil::isIpV6Address(it->sentHost())
#endif
          )
      {
         Tuple address(it->sentHost(), 0, UNKNOWN_TRANSPORT);
         if(!address.isPrivateAddress())
         {
            address.setPort(it->exists(p_rport) ? it->param(p_rport).port() : it->sentPort());
            address.setType(Tuple::toTransport(it->transport()));
            return address;
         }
      }

      if(it == request.header(h_Vias).begin()) break;
   }
   return Tuple();
}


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
 */
