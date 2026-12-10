#if !defined(TFM_TestRepro_hxx)
#define TFM_TestRepro_hxx

#include "repro/AbstractDb.hxx"
#include "repro/Proxy.hxx"
#include "repro/ProxyConfig.hxx"
#include "repro/Registrar.hxx"
#include "repro/OutboundFlowTable.hxx"
#include "repro/ProcessorChain.hxx"
#include "repro/Store.hxx"
#include "resip/stack/Dispatcher.hxx"
#include "resip/dum/DialogUsageManager.hxx"
#include "resip/dum/DumThread.hxx"
#include "resip/dum/InMemoryRegistrationDatabase.hxx"
#include "resip/dum/MasterProfile.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/stack/EventStackThread.hxx"
#include "rutil/FdPoll.hxx"
#include "rutil/CongestionManager.hxx"
#include "tfm/TestProxy.hxx"
#include "tfm/repro/CommandLineParser.hxx"

#include <memory>

namespace repro
{
    class QValueTargetHandler;
    class LoadBalancerTargetHandler;
}

class TfmProxyConfig : public repro::ProxyConfig
{
public:
   TfmProxyConfig(repro::AbstractDb* db, const CommandLineParser& args, int timerC);
};

class TestRepro : public TestProxy
{
   public:
      TestRepro(const resip::Data& name,
                const resip::Data& host, 
                const CommandLineParser& args, 
                const resip::Data& nwInterface = resip::Data::Empty,
                resip::Security* security=0,
                int timerC = 40);
      ~TestRepro();

      virtual void addUser(const resip::Data& userid, const resip::Uri& aor, const resip::Data& password);
      virtual void deleteUser(const resip::Data& userid, const resip::Uri& aor);
      virtual void deleteBindings(const resip::Uri& aor);
      virtual void addRoute(const resip::Data& matchingPattern,
                            const resip::Data& rewriteExpression, 
                            const resip::Data& method,
                            const resip::Data& event,
                            int priority,
                            int weight);
      virtual void deleteRoute(const resip::Data& matchingPattern, 
                               const resip::Data& method, 
                               const resip::Data& event,
                               int priority);
      virtual bool addTrustedHost(const resip::Data& host, resip::TransportType transport, short port = 0, short mask = 0, short family=resip::V4);
      virtual void deleteTrustedHost(const resip::Data& host, resip::TransportType transport, short port = 0, short mask = 0, short family=resip::V4);

      void setQValueTargetHandlerCancelGroups(bool enabled);
      // 0 (the default) tries all the targets
      void setLoadBalancerMaxAttempts(unsigned int maxAttempts);
      // 0 turns the no-response timer off; the default is 2000
      void setLoadBalancerNoResponseTimeoutMs(unsigned int timeoutMs);
      // Forgets every node the load balancer has demoted
      void clearLoadBalancerDemotions();

   private:
      repro::ProcessorChain &makeRequestProcessorChain(repro::ProcessorChain &chain,
                                                       repro::ProxyConfig &config,
                                                       resip::Dispatcher *authRequestDispatcher,
                                                       resip::RegistrationPersistenceManager &regData,
                                                       resip::SipStack *stack);
      repro::ProcessorChain &makeResponseProcessorChain(repro::ProcessorChain &chain,
                                                        resip::RegistrationPersistenceManager &regData);
      repro::ProcessorChain &makeTargetProcessorChain(repro::ProcessorChain &chain, repro::ProxyConfig &config);

      resip::FdPollGrp *mPollGrp;
      resip::EventThreadInterruptor* mInterruptor;
      resip::SipStack* mStack;
      resip::EventStackThread* mStackThread;

      repro::OutboundFlowTable mOutboundFlows;  // before mRegistrar and mProxy, which use it
      repro::Registrar mRegistrar;
      std::shared_ptr<resip::MasterProfile> mProfile;
      repro::AbstractDb* mDb;
      TfmProxyConfig mConfig;
      resip::Dispatcher* mAuthRequestDispatcher;
      repro::ProcessorChain mRequestProcessors;
      repro::ProcessorChain mResponseProcessors;
      repro::ProcessorChain mTargetProcessors;
      // Set by makeTargetProcessorChain while mProxy is constructed, so declared before it: declared
      // after it, their initializers would run later and set them back to null
      repro::QValueTargetHandler *mQValueTargetHandler = nullptr;
      repro::LoadBalancerTargetHandler *mLoadBalancerTargetHandler = nullptr;
      resip::InMemoryRegistrationDatabase mRegData;
      repro::Proxy mProxy;
      resip::DialogUsageManager* mDum;
      resip::DumThread* mDumThread;
      std::unique_ptr<resip::CongestionManager> mCongestionManager;
};

#endif
