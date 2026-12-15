
#if defined(__has_include)
#  if __has_include("rutil/ResipBuildConfig.h")
#    include "rutil/ResipBuildConfig.h"
#  endif
#endif

#include <atomic>
#include <chrono>

#include "rutil/Data.hxx"

namespace resip
{

class ServerProcess
{
public:
   ServerProcess(std::chrono::milliseconds waitPeriod = std::chrono::milliseconds(50));
   virtual ~ServerProcess();

   void mainLoop();

   /* Runs in the signal handler, so it must only set flags: anything that takes
      a lock or allocates memory (logging does both) can deadlock if the signal
      interrupted a thread that was doing the same.  mainLoop() does the rest. */
   void onSignal(int signo);

protected:
   /* Returns true when this build can perform POSIX process control:
      fork(), setuid/setgid and PID file handling.

      Windows has none of these, so there this logs a warning naming the
      dependent settings and returns false.  The caller then skips an
      operation that cannot work on this platform rather than attempting it
      and failing.

      dependentSettings is only the label used in that warning, e.g.
      "Daemonize" or "RunAsUser/RunAsGroup"; it is not inspected.

      Call this only once the setting is known to be configured, so that no
      warning is produced for settings the operator never set. */
   bool checkPosixProcessControl(const Data& dependentSettings);

   /* The main subclass can call installSignalHandler()
      if it wants signals handled. */
   void installSignalHandler();

   /* The main subclass can call dropPrivileges()
      if and when it wants to drop root privileges */
   void dropPrivileges(const Data& runAsUser, const Data& runAsGroup);

   /* If the PID file is specified, checks if we are already running
      an instance of this binary */
   bool isAlreadyRunning();

   /* The main subclass can call daemonize() if and
      when it wants to become a daemon */
   void daemonize();

   /* Filename of PID file, or empty string for no PID file */
   void setPidFile(const Data& pidFile);

   virtual void doWait();
   virtual void onLoop();

   virtual void onReload();

private:
   std::chrono::milliseconds mWaitPeriod;
   Data mPidFile;
   std::atomic<bool> mFinished;
   std::atomic<bool> mReceivedHUP;
};

}

/* ====================================================================
 *
 * Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2012 Daniel Pocock.  All rights reserved.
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
 * 3. Neither the name of the author(s) nor the names of any contributors
 *    may be used to endorse or promote products derived from this software
 *    without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR(S) AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR(S) OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 * ====================================================================
 *
 */
/*
 * vi: set shiftwidth=3 expandtab:
 */
