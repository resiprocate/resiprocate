#ifndef TestSipEndPoint_hxx
#define TestSipEndPoint_hxx

#include <list>
#include <set>

#include "resip/stack/SipMessage.hxx"
#include "resip/stack/ParserCategories.hxx"
#include "resip/stack/SdpContents.hxx"
#include "resip/stack/Transport.hxx"
#include "rutil/HashMap.hxx"
#include "tfm/DialogSet.hxx"
#include "tfm/ExpectFunctorDefs.hxx"
#include "tfm/ExpectAction.hxx"
#include "tfm/Event.hxx"
#include "tfm/TestEndPoint.hxx"
#include "tfm/TransportDriver.hxx"

#include <functional>
#include <memory>

class TestProxy;
class TestSipEndPoint;
class TestUser;
// vk
enum messageType {
     textPlain    = 0 ,
     messageCpim  = 1
};
// end - vk

namespace resip
{
class SdpContents;
class NameAddr;
class DeprecatedDialog;
class Security;
}

class TestSipEndPoint : public TestEndPoint, public TransportDriver::Client
{
   public:
      static resip::Uri NoOutboundProxy;
      
      TestSipEndPoint(const resip::Uri& from,
                      const resip::Uri& contact, 
                      const resip::Uri& outboundProxy=NoOutboundProxy,
                      bool hasStack=true,
                      const resip::Data& interfaceObj = resip::Data::Empty,
                      resip::Security* security = 0);
      
      explicit TestSipEndPoint(const resip::Uri& contact, 
                               const resip::Uri& outboundProxy=NoOutboundProxy,
                               bool hasStack=true,
                               const resip::Data& interfaceObj = resip::Data::Empty,
                               resip::Security* security = 0);
      
      virtual ~TestSipEndPoint();
      virtual void clean();
      void setTransport(resip::Transport*);
      virtual resip::Transport* getTransport() { return mTransport; }

      class SipEndPointAction : public Action
      {
         public:
            explicit SipEndPointAction(TestSipEndPoint* endPoint);
            using TestEndPoint::Action::operator();
            virtual void operator()();
            virtual void operator()(TestSipEndPoint& endPoint) = 0;
         protected:
            TestSipEndPoint* mEndPoint;
      };

      class Refer : public SipEndPointAction
      {
         public:
            Refer(TestSipEndPoint* endPoint, 
                  const resip::Uri& who, 
                  const resip::Uri& to, 
                  bool replaces = false);
            
            using SipEndPointAction::operator();
            virtual void operator()(TestSipEndPoint& endPoint);
            virtual resip::Data toString() const;

            resip::Uri mTo;
            resip::Uri mWho;
            bool mReplaces;
      };
      Refer* refer(const resip::Uri& who, const resip::Uri& to);
      Refer* referReplaces(const resip::Uri& who, const resip::Uri& to);
      
      class ReInvite : public Action
      {
         public:
            ReInvite(TestSipEndPoint* from, const resip::Uri& to, bool matchUserOnly = false, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual void operator()();
            virtual void operator()(std::shared_ptr<Event> event);
            virtual resip::Data toString() const;
            virtual void go();
         private:
            TestSipEndPoint & mEndPoint;
            resip::NameAddr mTo;
            bool mMatchUserOnly;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      friend class ReInvite;
      ReInvite* reInvite(const TestSipEndPoint& endPoint);
      ReInvite* reInvite(resip::Uri& url);
      ReInvite* reInvite(const resip::Data& user);
      ReInvite* reInvite(const resip::Data& user, const std::shared_ptr<resip::SdpContents>& sdp);
               
      class Update;  // defined after MessageAction
      friend class Update;
      Update* update(const TestSipEndPoint& endPoint);
      Update* update(const resip::Uri& url);
      Update* update(const resip::Data& user);
      Update* update(const resip::Data& user, const std::shared_ptr<resip::SdpContents>& sdp);

      class InviteReferReplaces : public ExpectAction
      {
         public:
            InviteReferReplaces(TestSipEndPoint* from, bool replaces);
            using ExpectAction::operator();
            virtual void operator()(std::shared_ptr<Event> event);
            virtual resip::Data toString() const;
         private:
            TestSipEndPoint& mEndPoint;
            bool mReplaces;
      };
      friend class InviteReferReplaces;
      InviteReferReplaces* inviteReferReplaces();
      InviteReferReplaces* inviteReferredBy();

      typedef std::function<std::shared_ptr<resip::SipMessage>(std::shared_ptr<resip::SipMessage>)> MessageConditionerFn;

      typedef std::function<resip::Data(const resip::Data&)> RawConditionerFn;

      class IdentityMessageConditioner
      {
         public:
            std::shared_ptr<resip::SipMessage> operator()(std::shared_ptr<resip::SipMessage> msg);
      };
      static IdentityMessageConditioner identity;

      class IdentityRawConditioner
      {
         public:
            resip::Data operator()( const resip::Data& );
      };
      static IdentityRawConditioner raw_identity;

      
      class ChainConditions
      {
         public:
            ChainConditions(MessageConditionerFn fn1, MessageConditionerFn fn2);
            std::shared_ptr<resip::SipMessage> operator()(std::shared_ptr<resip::SipMessage> msg);

         private:
            MessageConditionerFn mFn1;
            MessageConditionerFn mFn2;
      };

      class ChainRawConditions
      {
         public:
            ChainRawConditions(RawConditionerFn fn1, RawConditionerFn fn2);
            resip::Data operator()( const resip::Data& );

         private:
            RawConditionerFn mFn1;
            RawConditionerFn mFn2;
      };

      class SaveMessage
      {
         public:
            SaveMessage(std::shared_ptr<resip::SipMessage>& msgPtr);
            std::shared_ptr<resip::SipMessage> operator()(std::shared_ptr<resip::SipMessage> msg);
         private:
            std::shared_ptr<resip::SipMessage>& mMsgPtr;
      };

      class MessageAction : public Action
      {
         public:
            MessageAction(TestSipEndPoint& from, const resip::Uri& to);
            virtual void operator()();
            virtual void operator()(std::shared_ptr<Event> event);
            void setConditioner(MessageConditionerFn conditioner);
            void setRawConditioner(RawConditionerFn conditioner);
            virtual std::shared_ptr<resip::SipMessage> go() = 0;

         protected:
            TestSipEndPoint& mEndPoint;
            resip::Uri mTo;
            std::shared_ptr<resip::SipMessage> mMsg;
            MessageConditionerFn mConditioner;
            RawConditionerFn mRawConditioner;
      };

      // A MessageAction, so that a test can change the UPDATE with condition() before it is sent
      class Update : public MessageAction
      {
         public:
            Update(TestSipEndPoint* from, const resip::Uri& to, bool matchUserOnly = false, std::shared_ptr<resip::SdpContents> sdp = nullptr);

            virtual std::shared_ptr<resip::SipMessage> go();
            virtual resip::Data toString() const;
         private:
            bool mMatchUserOnly;
            std::shared_ptr<resip::SdpContents> mSdp;
      };

      typedef enum
      {
         RelProvModeNone,
         RelProvModeSupported,
         RelProvModeRequired
      } EndpointReliableProvisionalMode;
      class Invite : public MessageAction
      {
         public:
            Invite(TestSipEndPoint* from, 
                   const resip::Uri& to, 
                   bool useOutbound=false,
                   EndpointReliableProvisionalMode mode=RelProvModeNone,
                   std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual resip::Data toString() const;
            
         private:
            virtual std::shared_ptr<resip::SipMessage> go();
            std::shared_ptr<resip::SdpContents> mSdp;
            bool mUseOutbound;
            EndpointReliableProvisionalMode mRelProvMode;
      };
      friend class Invite;
      Invite* invite(const TestUser& endPoint, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* invite(const TestSipEndPoint& endPoint, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* invite(const resip::Uri& url, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* invite(const TestUser& endPoint, const std::shared_ptr<resip::SdpContents>& sdp, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* invite(const resip::Uri& url, const std::shared_ptr<resip::SdpContents>& sdp, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* invite(const resip::Data& url, EndpointReliableProvisionalMode mode = RelProvModeNone);

      Invite* inviteWithOutbound(const TestUser& endPoint, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* inviteWithOutbound(const TestSipEndPoint& endPoint, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* inviteWithOutbound(const resip::Uri& url, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* inviteWithOutbound(const TestUser& endPoint, const std::shared_ptr<resip::SdpContents>& sdp, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* inviteWithOutbound(const resip::Uri& url, const std::shared_ptr<resip::SdpContents>& sdp, EndpointReliableProvisionalMode mode = RelProvModeNone);
      Invite* inviteWithOutbound(const resip::Data& url, EndpointReliableProvisionalMode mode = RelProvModeNone);

      class SendSip : public MessageAction
      {
         public:
            SendSip(TestSipEndPoint* from,
                  const resip::Uri& to,
                  std::shared_ptr<resip::SipMessage>& msg);
            virtual resip::Data toString() const;

         private:
            virtual std::shared_ptr<resip::SipMessage> go();
            std::shared_ptr<resip::SipMessage> mMsgToTransmit;
      };

      SendSip* sendSip(std::shared_ptr<resip::SipMessage>& msg,
                        const resip::Uri& to);
      SendSip* sendSip(std::shared_ptr<resip::SipMessage>& msg,
                        const TestUser& endPoint);

      class RawInvite : public MessageAction
      {
         public:
            RawInvite(TestSipEndPoint* from, 
                      const resip::Uri& to, 
                      const resip::Data& rawText);
            virtual resip::Data toString() const;

         private:
            virtual std::shared_ptr<resip::SipMessage> go();
            resip::Data mRawText;
      };
      friend class RawInvite;
      RawInvite* rawInvite(const TestSipEndPoint* endPoint, const resip::Data& rawText);
      RawInvite* rawInvite(const TestUser& endPoint, const resip::Data& rawText);
      
      class RawSend : public Action
      {
         public:
            RawSend(TestSipEndPoint* from, 
                    const resip::Uri& to, 
                    const resip::Data& rawText);
            void setRawConditioner(RawConditionerFn conditioner);
            virtual void operator()();
            virtual void operator()(std::shared_ptr<Event> event);
            virtual resip::Data toString() const;

         private:
            virtual void go();

         private:
            TestSipEndPoint& mEndPoint;
            resip::NameAddr mTo;
            resip::Data mRawText;
            RawConditionerFn mRawConditioner;
            
      };
      friend class RawSend;
      RawSend* rawSend(const TestSipEndPoint* endPoint, const resip::Data& rawText);
      RawSend* rawSend(const TestUser& endPoint, const resip::Data& rawText);
      RawSend* rawSend(const resip::Uri& target, const resip::Data& rawText);

      class Subscribe : public MessageAction
      {
         public:
            Subscribe(TestSipEndPoint* from, const resip::Uri& to, const resip::Token& eventPackage, int pExpires=3600, const std::string PAssertedIdentity="", bool ignoreExistingDialog=false);
            Subscribe(TestSipEndPoint* from, const resip::Uri& to, const resip::Token& eventPackage, const resip::Mime& accept, std::shared_ptr<resip::Contents> contents = nullptr);
            Subscribe(TestSipEndPoint* from, const resip::Uri& to, const resip::Token& eventPackage, std::string allow, std::string supported, int pExpires, std::string PAssertedIdentity);

            using MessageAction::operator();
            virtual void operator()(std::shared_ptr<Event> event);
            virtual resip::Data toString() const;

         private:
            virtual std::shared_ptr<resip::SipMessage> go();

            resip::Token mEventPackage;
            resip::Mime mAccept;
            std::shared_ptr<resip::Contents> mContents;
            std::string mAllow;
            std::string mSupported;
            int mExpires;
            std::string mPAssertedIdentity;
            bool mIgnoreExistingDialog;
      };
      friend class Subscribe;
      Subscribe* subscribe(const TestSipEndPoint* endPoint, const resip::Token& eventPackage);
      Subscribe* subscribe(const TestUser& endPoint, const resip::Token& eventPackage);
      Subscribe* subscribe(const resip::Uri& url, const resip::Token& eventPackage, const resip::Mime& accept, const std::shared_ptr<resip::Contents>& contents);
      Subscribe* subscribe(const resip::Uri& url, 
                           const resip::Token& eventPackage,
                           const int pExpires = 3600,
                           const std::string PAssertedIdentity="",
                           bool ignoreExistingDialog=false);

      Subscribe* subscribe(const resip::Uri& url, 
                           const resip::Token& eventPackage,
                           const std::string allow,
                           const std::string supported,
                           const int pExpires,
                           const std::string PAssertedIdentity);


      class Publish : public MessageAction
      {
         public:
            Publish(TestSipEndPoint* from, const resip::Uri& to, 
                    resip::MethodTypes type,
                    std::shared_ptr<resip::Contents> contents = nullptr);

            Publish(TestSipEndPoint* from, const resip::Uri& to, 
                    const resip::Token& eventPackage, 
                    std::shared_ptr<resip::Contents> contents = nullptr,
                    int pExpires=3600, 
                    const std::string PAssertedIdentity="",
                    const std::string pSIPIfEtag="");

            virtual resip::Data toString() const;
/*
            Publish(TestSipEndPoint* from, const resip::Uri& to, const resip::Token& eventPackage, const resip::Mime& accept, std::shared_ptr<resip::Contents> contents = nullptr);
            Publish(TestSipEndPoint* from, const resip::Uri& to, const resip::Token& eventPackage, std::string allow, std::string supported, int pExpires, std::string PAssertedIdentity);

            virtual void operator()(std::shared_ptr<Event> event);
*/

         private:
            virtual std::shared_ptr<resip::SipMessage> go();
            resip::MethodTypes mType;
            std::shared_ptr<resip::Contents> mContents;

            /*
            resip::Mime mAccept;
            std::string mAllow;
            std::string mSupported;
            */
            resip::Token mEventPackage;
            int mExpires;
            std::string mPAssertedIdentity;
            std::string mSIPIfEtag;
      };
      friend class Publish;
      Publish* publish(const resip::NameAddr& target, const resip::Data& text);

      Publish* publish(const resip::Uri& url, const resip::Token& eventPackage, 
                           const int pExpires, 
                           const std::string PAssertedIdentity, 
                           const std::string publishBody,
                           const std::string pSIPIfEtag="");
                           // const resip::Data& text);

      class Request : public MessageAction
      {
         public:
            Request(TestSipEndPoint* from, const resip::Uri& to, 
                    resip::MethodTypes type,
                    std::shared_ptr<resip::Contents> contents = nullptr);
            virtual resip::Data toString() const;

         private:
            virtual std::shared_ptr<resip::SipMessage> go();
            resip::MethodTypes mType;
            std::shared_ptr<resip::Contents> mContents;
      };
      friend class Request;
      Request* request(const TestUser& endPoint, 
                       resip::MethodTypes method, 
                       std::shared_ptr<resip::Contents> c = nullptr);

      Request* request(const resip::Uri& to, 
                       resip::MethodTypes method, 
                       std::shared_ptr<resip::Contents> c = nullptr);
      
      Request* info(const TestSipEndPoint* endPoint);
      Request* info(const TestUser& endPoint);
      Request* info(const resip::Uri& url);
      Request* info(const resip::Uri& url, std::shared_ptr<resip::Contents> contents);

      Request* message(const TestSipEndPoint* endPoint, const resip::Data& text);
      Request* message(const TestUser& endPoint, const resip::Data& text);
      // vk
      Request* message(const resip::NameAddr& target, const resip::Data& text, const messageType contentType = textPlain);
      // end - vk

      //create message that do not require exsistance of other endpoint
      Request* message(const resip::Uri& target, const resip::Data& text);
      Request* message(const resip::Uri& target, std::shared_ptr<resip::Contents> contents);

      // vk
      Request* options(const resip::Uri& target);
      // end - vk
      
      class CloseTransport : public Action
      {
         public:
            CloseTransport(TestSipEndPoint* endPoint);
            virtual void operator()(std::shared_ptr<Event> event);
            virtual void operator()();
            virtual resip::Data toString() const;

         private:
            TestSipEndPoint* mEndPoint;
      };
      friend class CloseTransport;
      CloseTransport* closeTransport();
      // JF

      // Closes the connection that the triggering message (or, without one, the last message
      // received) arrived on, as if this end point dropped it.  Unlike closeTransport, the end
      // point can carry on: the next message it sends to that peer opens a new connection.
      class CloseConnection : public Action
      {
         public:
            CloseConnection(TestSipEndPoint* endPoint);
            virtual void operator()(std::shared_ptr<Event> event);
            virtual void operator()();
            virtual resip::Data toString() const;

         private:
            void close(const resip::SipMessage& received);
            TestSipEndPoint* mEndPoint;
      };
      friend class CloseConnection;
      CloseConnection* closeConnection();

      class MessageExpectAction : public ExpectAction
      {
         public:
            MessageExpectAction(TestSipEndPoint& from);
            using ExpectAction::operator();
            virtual void operator()(std::shared_ptr<Event> event);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage>) = 0;
            void setConditioner(MessageConditionerFn conditioner);
            void setRawConditioner(RawConditionerFn conditioner);

         protected:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SipMessage> mMsg;
            MessageConditionerFn mConditioner;
            RawConditionerFn mRawConditioner;
      };

      class Retransmit : public MessageExpectAction
      {
         public:
            Retransmit(TestSipEndPoint& endPoint, 
                       std::shared_ptr<resip::SipMessage>& msg);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage>);
            virtual resip::Data toString() const;

         private:
            std::shared_ptr<resip::SipMessage>& mMsgToRetransmit;
      };
      friend class Retransmit;     
      Retransmit* retransmit(std::shared_ptr<resip::SipMessage>& msg);

      class Send300 : public MessageExpectAction
      {
         public:
            explicit Send300(TestSipEndPoint& endpoint, std::set<resip::NameAddr> alternates);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            std::set<resip::NameAddr> mAlternates;
            TestSipEndPoint& mEndpoint;
      };
      MessageExpectAction* send300(std::set<resip::NameAddr> alternates);

      // vk
      class Send301 : public MessageExpectAction
      {
         public:
            explicit Send301(TestSipEndPoint& endpoint, std::set<resip::NameAddr> alternates);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            std::set<resip::NameAddr> mAlternates;
            TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* send301(std::set<resip::NameAddr> alternates);

      class Send400 : public MessageExpectAction
      {
         public:
            explicit Send400(TestSipEndPoint & endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;

      };
      MessageExpectAction* send400();

      class Send407 : public MessageExpectAction
      {
         public:
            explicit Send407(TestSipEndPoint & endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;

      };
      MessageExpectAction* send407();

      class Send408 : public MessageExpectAction
      {
         public:
            explicit Send408(TestSipEndPoint & endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;

      };
      MessageExpectAction* send408();

      class Send410 : public MessageExpectAction
      {
         public:
            explicit Send410(TestSipEndPoint & endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;

      };
      MessageExpectAction* send410();

      class Send482 : public MessageExpectAction
      {
         public:
            explicit Send482(TestSipEndPoint & endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;

      };
      MessageExpectAction* send482();


      class Send483 : public MessageExpectAction
      {
         public:
            explicit Send483(TestSipEndPoint & endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;

      };
      MessageExpectAction* send483();

      class Send500WithRetryAfter : public MessageExpectAction
      {
         public:
            explicit Send500WithRetryAfter(TestSipEndPoint& endpoint, int retryAfter);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            int mRetryAfter;
            TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* send500WithRetryAfter(int retryAfter);

      class Send503WithRetryAfter : public MessageExpectAction
      {
         public:
            explicit Send503WithRetryAfter(TestSipEndPoint& endpoint, int retryAfter);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            int mRetryAfter;
            TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* send503WithRetryAfter(int retryAfter);

      // end - vk

      class Send302 : public MessageExpectAction
      {
         public:
            explicit Send302(TestSipEndPoint & endPoint);
            Send302(TestSipEndPoint& endPoint, const resip::Uri& redirectTo);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint & mEndPoint;                                                      
         private:
            std::unique_ptr<resip::Uri> mRedirectTo;
      };
      MessageExpectAction* send302();
      MessageExpectAction* send302(const resip::Uri& redirectTarget);


      class RawReply : public MessageExpectAction
      {
         public:
            RawReply(TestSipEndPoint& from, const resip::Data& rawText);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage>);

         private:
            resip::Data mRawText;
      };



      class Respond : public MessageExpectAction
      {
         public:
            Respond(TestSipEndPoint& endPoint, int responseCode);

            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);

         private:
            TestSipEndPoint& mEndPoint;
            const int mCode;
      };
      MessageExpectAction* respond(int code);

      // 202 to SUBSCRIBE
      class Send202ToSubscribe : public MessageExpectAction
      {
         public:
            Send202ToSubscribe(TestSipEndPoint& endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* send202ToSubscribe();

      // 200 to PUBLISH
      class Send200ToPublish : public MessageExpectAction
      {
         public:
            Send200ToPublish(TestSipEndPoint& endPoint);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* send200ToPublish();

      // 
      class Send423Or200ToPublish : public MessageExpectAction
      {
         public:
            Send423Or200ToPublish(TestSipEndPoint& endPoint, int minExpres);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;
            uint32_t mMinExpires;
      };
      MessageExpectAction* send423Or200ToPublish(int minExpires);

      // 200 to REGISTER
      class Send200ToRegister : public MessageExpectAction
      {
         public:
            Send200ToRegister(TestSipEndPoint& endPoint, const resip::NameAddr& contact);
            Send200ToRegister(TestSipEndPoint& endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);

            TestSipEndPoint& mEndPoint;
            bool mUseContact;
            resip::NameAddr mContact;
      };
      MessageExpectAction* send200ToRegister(const resip::NameAddr& contact);
      MessageExpectAction* send200ToRegister();

      class Send401 : public MessageExpectAction
      {
         public:
            Send401(TestSipEndPoint& endPoint);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
            TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* send401();

      class Notify : public MessageExpectAction
      {
         public:
            Notify(TestSipEndPoint& endPoint, std::shared_ptr<resip::Contents> contents, const resip::Data& eventPackage, const resip::Data& subscriptionState, int expires, int minExpires, bool firstNotify=false);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);

            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::Contents> mContents;
            resip::Data mEventPackage;
            resip::Data mSubscriptionState;
            uint32_t mExpires;
            uint32_t mMinExpires;
            bool mFirstNotify;
      };
      MessageExpectAction* notify(std::shared_ptr<resip::Contents> contents, const resip::Data& eventPackage, const resip::Data& subscriptionState, int expires, int minExpires, bool firstNotify=false);

      class Answer : public MessageExpectAction 
      { 
         public:
            explicit Answer(TestSipEndPoint & endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      MessageExpectAction* answer();
      MessageExpectAction* answer(std::shared_ptr<resip::SdpContents> sdp);


      class AnswerUpdate : public MessageExpectAction 
      { 
         public:
            explicit AnswerUpdate(TestSipEndPoint & endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual std::shared_ptr<resip::SipMessage>
            go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      MessageExpectAction* answerUpdate();
      MessageExpectAction* answerUpdate(std::shared_ptr<resip::SdpContents> sdp);


      class AnswerTo : public MessageAction
      {
         public:
            AnswerTo(
               TestSipEndPoint& from,
               const std::shared_ptr<resip::SipMessage>&msg,
                std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual resip::Data toString() const;
         private:
            virtual std::shared_ptr<resip::SipMessage> go();
            const std::shared_ptr<resip::SipMessage>& mMsg;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      // need the ability to delay the answer to an INVITE: outside of the expect-action. i.e. In the Branch's end action (And(...)-action)
      // or a new sequence action perhaps.
      MessageAction* answerTo(
         const std::shared_ptr<resip::SipMessage>& msg,
          std::shared_ptr<resip::SdpContents> sdp = nullptr);

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Ring, 180);
      MessageExpectAction* ring();

      class RingNewBranch : public MessageExpectAction
      {
      public:
         explicit RingNewBranch(TestSipEndPoint& endPoint);
         virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
      private:
         TestSipEndPoint& mEndPoint;
      };
      MessageExpectAction* ringNewBranch();

//      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Ring183, 183);
      class Ring183 : public MessageExpectAction
      {
         public:
            explicit Ring183(TestSipEndPoint & endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr, bool removeContact = false);
            explicit Ring183(TestSipEndPoint & endPoint, std::shared_ptr<resip::SdpContents> sdp, int rseq);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
            bool mReliable;
            int mRseq;
            bool mRemoveContact;
      };
      MessageExpectAction* ring183();
      MessageExpectAction* ring183(std::shared_ptr<resip::SdpContents> sdp);
      MessageExpectAction* ring183_missingContact(std::shared_ptr<resip::SdpContents> sdp);
      MessageExpectAction* reliableProvisional(std::shared_ptr<resip::SdpContents> sdp, int rseq);
      MessageExpectAction* reliableProvisional(int rseq);
      
      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Ok, 200);
      MessageExpectAction* ok();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send403, 403);
      MessageExpectAction* send403();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send404, 404);
      MessageExpectAction* send404();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send415, 415);
      MessageExpectAction* send415();

      class Send420 : public MessageExpectAction
      {
         public:
            explicit Send420(TestSipEndPoint& endPoint, const resip::Token& unsupported);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            resip::Token mUnsupported;
      };
      MessageExpectAction* send420(const resip::Token& unsupported);
      
      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send480, 480);
      MessageExpectAction* send480();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send486, 486);
      MessageExpectAction* send486();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send487, 487);
      MessageExpectAction* send487();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send488, 488);
      MessageExpectAction* send488();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send491, 491);
      MessageExpectAction* send491();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send202, 202);
      MessageExpectAction* send202();

      // vk
      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send200, 200);
      MessageExpectAction* send200();
      // end - vk

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send100, 100);
      MessageExpectAction* send100();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send503, 503);
      MessageExpectAction* send503();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send500, 500);
      MessageExpectAction* send500();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send513, 513);
      MessageExpectAction* send513();

      // vk
      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send501, 501);
      MessageExpectAction* send501();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send502, 502);
      MessageExpectAction* send502();
      // end- vk

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send504, 504);
      MessageExpectAction* send504();

      // vk
      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send506, 506);
      MessageExpectAction* send506();
      // end - vk

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send600, 600);
      MessageExpectAction* send600();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send603, 603);
      MessageExpectAction* send603();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send604, 604);
      MessageExpectAction* send604();

      EXPECT_FUNCTOR_RESPONSE(TestSipEndPoint, Send606, 606);
      MessageExpectAction* send606();

      EXPECT_FUNCTOR(TestSipEndPoint, Dump);
      MessageExpectAction* dump();

      class Ack : public MessageExpectAction
      {
         public:
            explicit Ack(TestSipEndPoint& endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      MessageExpectAction* ack();
      MessageExpectAction* ack(std::shared_ptr<resip::SdpContents> sdp);

      class AckNewTid : public MessageExpectAction
      {
         public:
            explicit AckNewTid(TestSipEndPoint& endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      MessageExpectAction* ackNewTid();
      MessageExpectAction* ackNewTid(std::shared_ptr<resip::SdpContents> sdp);

      class AckOldTid : public MessageExpectAction
      {
         public:
            explicit AckOldTid(TestSipEndPoint& endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      MessageExpectAction* ackOldTid();
      MessageExpectAction* ackOldTid(std::shared_ptr<resip::SdpContents> sdp);

      EXPECT_FUNCTOR(TestSipEndPoint, AckReferred);
      MessageExpectAction* ackReferred();

      EXPECT_FUNCTOR_TARGETED(TestSipEndPoint, ByeTo);
      ExpectAction* bye(const resip::Uri& target);
      ExpectAction* bye(const TestSipEndPoint* target);
      ExpectAction* bye(const TestSipEndPoint& target);

      EXPECT_FUNCTOR(TestSipEndPoint, Bye);
      MessageExpectAction* bye();

      EXPECT_FUNCTOR(TestSipEndPoint, Cancel);
      MessageExpectAction* cancel();

      class Prack : public MessageExpectAction
      {
         public:
            explicit Prack(TestSipEndPoint& endPoint, std::shared_ptr<resip::SdpContents> sdp = nullptr);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            std::shared_ptr<resip::SdpContents> mSdp;
      };
      MessageExpectAction* prack();
      MessageExpectAction* prack(std::shared_ptr<resip::SdpContents> sdp);

      EXPECT_FUNCTOR_TARGETED(TestSipEndPoint, Notify200To);
      ExpectAction* notify200(const resip::Uri& target);
      ExpectAction* notify200(const TestSipEndPoint& target);

      EXPECT_FUNCTOR(TestSipEndPoint, Notify200); 
      MessageExpectAction* notify200();

      class Reflect : public MessageExpectAction
      {
         public:
            explicit Reflect(TestSipEndPoint& endPoint, resip::MethodTypes method, const resip::Uri& reqUri);
            virtual std::shared_ptr<resip::SipMessage> go(std::shared_ptr<resip::SipMessage> msg);
         private:
            TestSipEndPoint& mEndPoint;
            resip::MethodTypes mMethod;
            resip::Uri mReqUri;
      };
      MessageExpectAction* reflect(const resip::Uri& reqUri, resip::MethodTypes method=resip::UNKNOWN);
      MessageExpectAction* reflect(const TestUser& user, resip::MethodTypes method=resip::UNKNOWN);

      class Matcher
      {
         public:
            virtual ~Matcher() = default;
            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const = 0;
            virtual resip::Data toString() const = 0;
      };

      class AlwaysMatches : public Matcher
      {
         public:
            AlwaysMatches(){}

            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const { return true; }
            virtual resip::Data toString() const { return "AlwaysMatches";}
      };

      class MatchNonceCount : public Matcher
      {
         public:
            MatchNonceCount(int count) : mCount(count) {}
            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const;
            virtual resip::Data toString() const;
         private:
            int mCount;
      };

      class SaveMatcher : public Matcher
      {
         public:
            SaveMatcher(Matcher* matcher, std::shared_ptr<resip::SipMessage>& msg);
            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const;
            virtual resip::Data toString() const;

         private:
            std::shared_ptr<resip::SipMessage>& mMsg;
            std::unique_ptr<Matcher> mMatcher;
      };
         
      class From : public Matcher
      {
         public:
            From(const TestSipEndPoint& testEndPoint);
            From(TestProxy& testProxy);
            From(const resip::Uri& contact);
            From(const resip::Data& instanceId);
            
            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const;
            virtual resip::Data toString() const;

         private:
            const TestSipEndPoint* mEndPoint;
            TestProxy* mProxy;
            const resip::Uri mContact;
            const resip::Data mInstanceId;
            
            // value semantics
      };

      class Contact : public Matcher
      {
         public:
            Contact(const TestSipEndPoint& testEndPoint);
            Contact(TestProxy& testProxy);
            Contact(const resip::Uri& contact);

            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const;
            virtual resip::Data toString() const;

         private:
            const TestSipEndPoint* mEndPoint;
            TestProxy* mProxy;
            const resip::Uri mContact;
            
            // value semantics
      };

     class UnknownHeaderMatch : public Matcher
     {
       public:
         UnknownHeaderMatch(const resip::Data& name, const resip::Data& value);

         virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const;
         virtual resip::Data toString() const;

       private:
         resip::Data mName;
         resip::Data mValue;

     };



      class HasMessageBodyMatch : public Matcher
      {
         public:
            HasMessageBodyMatch() {}

            virtual bool isMatch(std::shared_ptr<resip::SipMessage>& message) const;
            virtual resip::Data toString() const;
      };

      class ToMatch : public TestEndPoint::ExpectPreCon
      {
         public:
            ToMatch(const TestSipEndPoint& tua, const resip::Uri& to);
            virtual resip::Data toString() const;
            virtual bool passes(std::shared_ptr<Event> event);

         private:
            const TestSipEndPoint* mEndPoint;
            const resip::Uri mTo;
      };
      // predicate to examine subject of Pidf
      ToMatch& toMatch(const resip::Uri& to);

      class SipExpect : public ExpectBase
      {
         public:
            SipExpect(TestSipEndPoint& endPoint, 
                      std::pair<resip::MethodTypes, int> msgTypeCode, 
                      Matcher* matcher,
                      ExpectPreCon& preCon,
                      int timeoutMs,
                      ActionBase* expectAction);
            virtual ~SipExpect();
            virtual TestEndPoint* getEndPoint() const;
            virtual unsigned int getTimeout() const;

            /// determine if the message matches (checks from and message type)
            virtual bool isMatch(std::shared_ptr<Event> event) const;
            virtual resip::Data explainMismatch(std::shared_ptr<Event> event) const;

            virtual void onEvent(TestEndPoint&, std::shared_ptr<Event> event);
            
            int getStatusCode() const { return mMsgTypeCode.second; }
            virtual resip::Data getMsgTypeString() const;
            virtual EncodeStream& output(EncodeStream& s) const;
            
            class Exception final : public resip::BaseException
            {
               public:
                  Exception(const resip::Data& msg,
                            const resip::Data& file,
                            int line);
                  virtual resip::Data getName() const;
                  const char* name() const noexcept override;
            };

            virtual Box layout() const;
            virtual void render(AsciiGraphic::CharRaster &out) const;

         private:
            TestSipEndPoint& mEndPoint;
            std::pair<resip::MethodTypes, int> mMsgTypeCode;
            Matcher* mMatcher;
            ExpectPreCon& mPreCon;
            unsigned int mTimeoutMs;
            ActionBase* mExpectAction;
      };

      // syntactic sugar
      ExpectBase* expect(resip::MethodTypes msgType, 
                         Matcher* matcher, 
                         int timeoutMs, 
                         ActionBase* expectAction);
      ExpectBase* expect(resip::MethodTypes msgType, 
                         Matcher* matcher, 
                         ExpectPreCon& pred, 
                         int timeoutMs, 
                         ActionBase* expectAction);

      ExpectBase* expect(std::pair<resip::MethodTypes, int> msgTypeCode, 
                         Matcher* matcher, 
                         int timeoutMs, 
                         ActionBase* expectAction);
      ExpectBase* expect(std::pair<resip::MethodTypes, int> msgTypeCode, 
                         Matcher* matcher, 
                         ExpectPreCon& pred, 
                         int timeoutMs, 
                         ActionBase* expectAction);

      virtual void process(resip::FdSet& fdset);
      virtual void buildFdSet(resip::FdSet& fdset);
      virtual void handleEvent(std::shared_ptr<Event> event);
      
      virtual resip::Data getName() const;
      int getPort() const ;
      const resip::NameAddr & getContact() const;
      const std::set<resip::NameAddr> & getDefaultContacts() const;
      const resip::Uri& getAddressOfRecord() const;
      const resip::Uri& getUri() const;
      resip::Data getAddressOfRecordString() const;
      
      // .bwc. If rawData is specified, do all target resolution steps
      // based on sipMessage, but put the bits in rawData on the wire.
      virtual void send(const std::shared_ptr<resip::SipMessage>& sipMessage,
                        RawConditionerFn rawCondition=raw_identity);
      
      // !dlb! need to shove the interface through MessageAction
      void storeSentSubscribe(const std::shared_ptr<resip::SipMessage>& subscribe);

   protected:
      void storeSentInvite(const std::shared_ptr<resip::SipMessage>& invite);
      void storeReceivedInvite(const std::shared_ptr<resip::SipMessage>& invite);

      void storeSentUpdate(const std::shared_ptr<resip::SipMessage>& update);
      void storeReceivedUpdate(const std::shared_ptr<resip::SipMessage>& update);
      
      std::shared_ptr<resip::SipMessage> getSentInvite(const resip::CallId& callId);
      std::shared_ptr<resip::SipMessage> getReceivedInvite(const resip::CallId& callId);

      std::shared_ptr<resip::SipMessage> getReceivedUpdate(const resip::CallId& callId);

      //void storeSentSubscribe(const std::shared_ptr<resip::SipMessage>& subscribe);
      void storeReceivedSubscribe(const std::shared_ptr<resip::SipMessage>& subscribe);

      void storeReceivedPublish(const std::shared_ptr<resip::SipMessage>& publish);

      std::shared_ptr<resip::SipMessage> getSentSubscribe(std::shared_ptr<resip::SipMessage> msg);
      std::shared_ptr<resip::SipMessage> getReceivedSubscribe(const resip::CallId& callId);
      std::shared_ptr<resip::SipMessage> getReceivedPublish(const resip::CallId& callId);
      std::shared_ptr<resip::SipMessage> makeResponse(resip::SipMessage& request, int code);
      
      resip::DeprecatedDialog* getDialog(); // get the first dialog
      resip::DeprecatedDialog* getDialog(const resip::CallId& callId,
                                          const resip::Data& remoteTag=resip::Data::Empty);
      resip::DeprecatedDialog* getDialog(const resip::Uri& target);      
      resip::DeprecatedDialog* getDialog(const resip::NameAddr& target);      
      resip::DeprecatedDialog* getDialog(const resip::Data& user);

      resip::Uri mAor;
      resip::NameAddr mContact;
      resip::Uri mOutboundProxy;
      
      std::set<resip::NameAddr> mContactSet;

      resip::Fifo<resip::TransactionMessage> mIncoming;
      resip::Transport* mTransport;
      resip::Data nwIf;
      resip::Security* mSecurity;
      
      typedef std::list<std::shared_ptr<resip::SipMessage>> InviteList;
      typedef std::list<std::shared_ptr<resip::SipMessage>> UpdateList;
      
      typedef std::list<std::shared_ptr<resip::SipMessage>> ReceivedSubscribeList;
      typedef std::list<std::shared_ptr<resip::SipMessage>> ReceivedPublishList;
      typedef std::list<DialogSet> SentSubscribeList;
      typedef std::list<resip::DeprecatedDialog*> DialogList;
      typedef HashMap<resip::Data, std::shared_ptr<resip::SipMessage>> RequestMap;

   protected:
      InviteList mInvitesSent;
      InviteList mInvitesReceived;

      UpdateList mUpdatesSent;
      UpdateList mUpdatesReceived;
      
   public: // !dlb! hack
      DialogList mDialogs;
      SentSubscribeList mSubscribesSent;
      //!dcm! allow MessageExpectAction to use the last message received if the
      //!available event is not a SipEvent
      std::shared_ptr<resip::SipMessage> mLastMessage;
      
   protected:
      
      ReceivedSubscribeList mSubscribesReceived;
      ReceivedPublishList mPublishReceived;
      RequestMap mRequests;
      resip::RAckCategory mRelRespInfo;

      // A test that fails part way through can leave a call up in the UA or proxy at the other end, which can
      // still send (or retransmit) a request or response, such as a BYE when its 2xx is never ACKed.  It
      // would go to whichever test is running by then and fail it.  The Call-IDs this endpoint sends or
      // receives are recorded per test, clean() marks them as earlier tests' Call-IDs, and handleEvent()
      // drops messages with those.  Call-IDs are random per call, so a later test never uses one again.
      void recordCallId(const resip::SipMessage& msg);
      bool isFromEarlierTest(const resip::SipMessage& msg);
      std::set<resip::Data> mCallIdsThisTest;
      std::set<resip::Data> mEarlierTestsCallIds;

      static std::shared_ptr<resip::SipMessage> nil;

      // disabled
      TestSipEndPoint(const TestSipEndPoint&);
      TestSipEndPoint& operator=(const TestSipEndPoint&);
};

/// SIP status codes in similar form to requests
enum {SIP_100 = 100,
      SIP_180 = 180,
      SIP_183 = 183,
      SIP_200 = 200,
      SIP_202 = 202,
      SIP_301 = 301, // vk
      SIP_302 = 302,
      SIP_400 = 400,
      SIP_402 = 402,
      SIP_403 = 403,
      SIP_404 = 404,
      SIP_407 = 407,
      SIP_408 = 408,
      SIP_413 = 413,
      SIP_480 = 480,
      SIP_481 = 481,
      SIP_482 = 482,
      SIP_483 = 483,
      SIP_486 = 486,
      SIP_487 = 487,
      SIP_500 = 500,
      SIP_503 = 503};

TestSipEndPoint::From* from(const TestSipEndPoint& testEndPoint);
TestSipEndPoint::From* from(TestProxy& testProxy);
TestSipEndPoint::From* from(const resip::NameAddr& contact);
TestSipEndPoint::From* from(const TestSipEndPoint* testEndPoint);
TestSipEndPoint::From* from(TestProxy* testProxy);
TestSipEndPoint::From* from(const resip::NameAddr* contact);
TestSipEndPoint::From* from(const resip::Uri& clientUri);
TestSipEndPoint::From* from(const resip::Data& instanceId);

TestSipEndPoint::SaveMatcher* saveMatcher(TestSipEndPoint::Matcher* matcher, std::shared_ptr<resip::SipMessage>& msg);

TestSipEndPoint::AlwaysMatches* alwaysMatches();

inline TestSipEndPoint::MatchNonceCount* matchNonceCount(int count) { return new TestSipEndPoint::MatchNonceCount(count); } 

TestSipEndPoint::Contact* contact(const TestSipEndPoint& testEndPoint);
TestSipEndPoint::Contact* contact(TestProxy& testProxy);
TestSipEndPoint::Contact* contact(const resip::NameAddr& contact);
TestSipEndPoint::Contact* contact(const resip::Uri& contact);
TestSipEndPoint::Contact* contact(const TestSipEndPoint* testEndPoint);
TestSipEndPoint::Contact* contact(TestProxy* testProxy);
TestSipEndPoint::Contact* contact(const resip::NameAddr* contact);

TestSipEndPoint::UnknownHeaderMatch* unknownHeaderMatch(const resip::Data& name, const resip::Data& value);

TestSipEndPoint::HasMessageBodyMatch* hasMessageBodyMatch();

TestSipEndPoint::MessageAction*
condition(TestSipEndPoint::MessageConditionerFn fn, 
          TestSipEndPoint::MessageAction* action);

TestSipEndPoint::MessageAction*
rawcondition(TestSipEndPoint::RawConditionerFn fn, 
          TestSipEndPoint::MessageAction* action);

TestSipEndPoint::RawSend*
rawcondition(TestSipEndPoint::RawConditionerFn fn, 
          TestSipEndPoint::RawSend* action);

TestSipEndPoint::MessageAction*
save(std::shared_ptr<resip::SipMessage>& msgPtr,
     TestSipEndPoint::MessageAction* action);

class OptionTagConditioner
{
   public:
      typedef enum 
      {
         Supported, 
         Required
      } Location;
         
      OptionTagConditioner(const resip::Tokens& tags, Location loc);
      std::shared_ptr<resip::SipMessage> operator()(std::shared_ptr<resip::SipMessage> msg);
   private:
      resip::Tokens mTags;
      Location mLocation;
};

TestSipEndPoint::MessageAction*
addSupported(const resip::Tokens& tokens, TestSipEndPoint::MessageAction* action);

TestSipEndPoint::MessageAction*
addSupported(const resip::Data& tag, TestSipEndPoint::MessageAction* action);

TestSipEndPoint::MessageAction*
addRequired(const resip::Tokens& tokens, TestSipEndPoint::MessageAction* action);

TestSipEndPoint::MessageAction*
addRequired(const resip::Tokens& tag, TestSipEndPoint::MessageAction* action);

TestSipEndPoint::MessageAction*
operator<=(std::shared_ptr<resip::SipMessage>& msgPtr,
           TestSipEndPoint::MessageAction* action);

TestSipEndPoint::MessageExpectAction*
condition(TestSipEndPoint::MessageConditionerFn fn, 
          TestSipEndPoint::MessageExpectAction* action);

TestSipEndPoint::MessageExpectAction*
rawcondition(TestSipEndPoint::RawConditionerFn fn, 
          TestSipEndPoint::MessageExpectAction* action);

TestSipEndPoint::MessageExpectAction*
save(std::shared_ptr<resip::SipMessage>& msgPtr,
     TestSipEndPoint::MessageExpectAction* action);

TestSipEndPoint::MessageExpectAction*
operator<=(std::shared_ptr<resip::SipMessage>& msgPtr,
           TestSipEndPoint::MessageExpectAction* action);

// syntactic sugar for passing method and response code
// as e.g.
// CANCEL/200
std::pair<resip::MethodTypes, int>
operator/(resip::MethodTypes meth, int code);

// syntactic sugar for composing conditions
TestSipEndPoint::MessageConditionerFn
compose(TestSipEndPoint::MessageConditionerFn fn2,
        TestSipEndPoint::MessageConditionerFn fn1);

TestSipEndPoint::MessageConditionerFn
compose(TestSipEndPoint::MessageConditionerFn fn3,
        TestSipEndPoint::MessageConditionerFn fn2,
        TestSipEndPoint::MessageConditionerFn fn1);

TestSipEndPoint::MessageConditionerFn
compose(TestSipEndPoint::MessageConditionerFn fn4,
        TestSipEndPoint::MessageConditionerFn fn3,
        TestSipEndPoint::MessageConditionerFn fn2,
        TestSipEndPoint::MessageConditionerFn fn1);

// syntactic sugar for composing conditions
TestSipEndPoint::RawConditionerFn
rawcompose(TestSipEndPoint::RawConditionerFn fn2,
        TestSipEndPoint::RawConditionerFn fn1);

TestSipEndPoint::RawConditionerFn
rawcompose(TestSipEndPoint::RawConditionerFn fn3,
        TestSipEndPoint::RawConditionerFn fn2,
        TestSipEndPoint::RawConditionerFn fn1);

TestSipEndPoint::RawConditionerFn
rawcompose(TestSipEndPoint::RawConditionerFn fn4,
        TestSipEndPoint::RawConditionerFn fn3,
        TestSipEndPoint::RawConditionerFn fn2,
        TestSipEndPoint::RawConditionerFn fn1);

#endif // TestSipEndPoint_hxx

#ifdef RTP_ON
class CreateRtpSession : public ExpectAction
{
   public:
      CreateRtpSession(TestSipEndPoint* endPoint, const std::shared_ptr<resip::SdpContents>& localSdp)
         : mEndPoint(endPoint), mLocalSdp(localSdp) {}

      virtual void operator()(std::shared_ptr<Event> event);
      virtual resip::Data toString() const;
   private:
      TestSipEndPoint* mEndPoint;
      std::shared_ptr<resip::SdpContents> mLocalSdp;
};
friend class CreateRtpSession;     

CreateRtpSession* createRtpSession(const std::shared_ptr<resip::SdpContents>& localSdp)
{ 
   return new CreateRtpSession(this, localSdp);
}

class SendDtmf : public ExpectAction
{
   public:
      typedef vector< pair<char,int> > DtmfSequence;

      SendDtmf(TestSipEndPoint* endPoint, const DtmfSequence& dtmfString);


      virtual void operator()(std::shared_ptr<Event> event);
   private:
      TestSipEndPoint* mEndPoint;
      DtmfSequence mDtmfString;

      class SendDtmfChar : public SipEndPointAction
      {
         public:
            SendDtmfChar(TestSipEndPoint* endpoint, int dtmf) 
               : SipEndPointAction(endpoint), mDtmf(dtmf) {}
                  
            virtual void operator()(TestSipEndPoint& endPoint);
                  
            int mDtmf;
      };
};
friend class SendDtmf;     

SendDtmf* sendDtmf(const SendDtmf::DtmfSequence& dSeq)
{ 
   return new SendDtmf(this, dSeq);
}
#endif

// Copyright 2005 Purplecomm, Inc.
/*
  Copyright (c) 2005, PurpleComm, Inc. 
  All rights reserved.

  Redistribution and use in source and binary forms, with or without modification,
  are permitted provided that the following conditions are met:

  * Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.
  * Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.
  * Neither the name of PurpleComm, Inc. nor the names of its contributors may
  be used to endorse or promote products derived from this software without
  specific prior written permission.

  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
  DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE
  FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
  DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
  SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
  CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
  OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/
