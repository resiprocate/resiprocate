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
      // rather than handle.isValid(): isValid() looks the id up in DUM's handle map, and isMyEvent()
      // runs in the test's thread while DUM's thread adds and removes usages in that map unlocked.
      template<class T>
      static bool isBound(resip::Handle<T> handle)
      {
         return handle != resip::Handle<T>::NotValid();
      }

      DumUserAgent* mUa;
};

#endif 
