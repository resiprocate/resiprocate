// Compiled against an installed reSIProcate by build/install-check: the
// installed include directory is the only reSIProcate path on the include
// path, and none of reSIProcate's own compile definitions are set.

#include "rutil/ResipBuildConfig.h"
#include "required_macros.h"

#include "resip/version.h"
#include "rutil/Data.hxx"
#include "rutil/FdPoll.hxx"
#include "rutil/Logger.hxx"
#include "resip/stack/Helper.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/SipStack.hxx"
#include "resip/dum/DialogUsageManager.hxx"
#include "resip/dum/MasterProfile.hxx"
#ifdef USE_SSL
#include "resip/stack/ssl/Security.hxx"
#endif

int
main()
{
   resip::Data data("install-check");
   return data.empty() ? 1 : 0;
}
