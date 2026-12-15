// Sends a ServerProcess a flood of SIGHUPs while its main thread and another thread log to a file, then a
// SIGTERM.  A signal handler that logs deadlocks here, and a logger reset that takes no lock crashes.

#include "rutil/Log.hxx"
#include "rutil/Logger.hxx"
#include "rutil/ServerProcess.hxx"

#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <unistd.h>

#define RESIPROCATE_SUBSYSTEM resip::Subsystem::TEST

using namespace resip;
using namespace std;

static void
check(bool ok, const char* what)
{
   if (!ok)
   {
      throw runtime_error(what);
   }
}

class TestProcess : public ServerProcess
{
   public:
      TestProcess() : ServerProcess(chrono::milliseconds(0)) { installSignalHandler(); }

      int mLoops = 0;
      int mReloads = 0;

   protected:
      void onLoop() override { InfoLog(<< "main thread"); ++mLoops; }
      void onReload() override { ++mReloads; }
};

int
main()
{
   const char* logFile = "testServerProcess.log";
   unlink(logFile);
   Log::initialize(Log::File, Log::Info, "testServerProcess", logFile);

   // A deadlock never returns: let SIGALRM end the test
   alarm(60);

   TestProcess process;
   const pthread_t mainThread = pthread_self();
   atomic<bool> stop(false);

   thread logging([&] { while (!stop) { InfoLog(<< "other thread"); } });
   thread signals([&]
   {
      const auto end = chrono::steady_clock::now() + chrono::seconds(3);
      while (chrono::steady_clock::now() < end)
      {
         pthread_kill(mainThread, SIGHUP);
         this_thread::sleep_for(chrono::microseconds(50));
      }
      pthread_kill(mainThread, SIGTERM);
   });

   process.mainLoop();

   stop = true;
   signals.join();
   logging.join();
   Log::initialize(Log::Cout, Log::Info, "testServerProcess");
   unlink(logFile);

   cerr << process.mLoops << " loops, " << process.mReloads << " reloads" << endl;
   check(process.mLoops > 0, "the main loop didn't run");
   check(process.mReloads > 0, "no SIGHUP reached onReload()");
   cerr << "All OK" << endl;
   return 0;
}

/* ====================================================================
 *
 * Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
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
