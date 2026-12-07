#if !defined(TestUsage_hxx)
#define TestUsage_hxx

#include "tfm/EndPoint.hxx"
#include "resip/dum/Handle.hxx"

class DumUserAgent;

class TestUsage : public EndPoint
{
   public:
      TestUsage(DumUserAgent* ua);
      virtual ~TestUsage();

      DumUserAgent* getDumUserAgent() const;
      virtual bool isMyEvent(Event*)=0;

   protected:
      // True once a BindHandle action has stored a DUM handle in handle.  isMyEvent() uses this
      // rather than handle.isValid(), which turns false once the usage has ended: the usage's last
      // events (Terminated, say) would then match any usage of the type, not just this one.
      template<class T>
      static bool isBound(resip::Handle<T> handle)
      {
         return handle != resip::Handle<T>::NotValid();
      }

      DumUserAgent* mUa;
};

#endif 
