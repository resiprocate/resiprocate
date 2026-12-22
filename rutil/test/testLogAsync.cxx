// Tests asynchronous logging (Log::setAsync): that nothing is lost or reordered, that a stalled output doesn't hold up
// the threads that log, and that the queue is written at exit and behaves in a forked child.

#include "rutil/Log.hxx"
#include "rutil/Logger.hxx"
#include "rutil/ThreadIf.hxx"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32
#include <sys/wait.h>
#include <unistd.h>
#endif

#define RESIPROCATE_SUBSYSTEM resip::Subsystem::TEST

using namespace resip;
using namespace std;

// Short enough for Data's own buffer: LeakSanitizer can't see some of the longer ones, see build/lsan-suppressions.txt
static const char* LogFile = "asyncLog.log";
static const char* LogFile2 = "asyncLog2.log";

static void
check(bool ok, const string& what)
{
   if (!ok)
   {
      throw runtime_error(what);
   }
}

static void
removeFiles()
{
   remove(LogFile);
   remove(LogFile2);
   remove((string(LogFile) + ".old").c_str());
}

static vector<string>
readLines(const char* name)
{
   vector<string> lines;
   ifstream file(name);
   string line;
   while (getline(file, line))
   {
      lines.push_back(line);
   }
   return lines;
}

static int
countLines(const vector<string>& lines, const string& text)
{
   int count = 0;
   for (const string& line : lines)
   {
      if (line.find(text) != string::npos)
      {
         ++count;
      }
   }
   return count;
}

// Checks that "<name> 0." to "<name> <count - 1>." are each there once, and in order
static void
checkSequence(const vector<string>& lines, const string& name, int count)
{
   int next = 0;
   for (const string& line : lines)
   {
      const size_t at = line.find(name + " ");
      if (at != string::npos)
      {
         const int number = atoi(line.c_str() + at + name.size() + 1);
         check(number == next, name + ": expected line " + to_string(next) + ", found " + to_string(number));
         ++next;
      }
   }
   check(next == count, name + ": found " + to_string(next) + " of " + to_string(count) + " lines");
}

static void
logSequence(const string& name, int count)
{
   for (int i = 0; i < count; ++i)
   {
      InfoLog(<< name.c_str() << " " << i << ".");
   }
}

// Stands in for the console, and can be made to stall
class StallingBuffer : public streambuf
{
   public:
      void stall() { lock_guard<mutex> lock(mMutex); mStalled = true; }
      void resume() { { lock_guard<mutex> lock(mMutex); mStalled = false; } mChanged.notify_all(); }
      // Waits until the background thread is stuck
      void waitForWriter() { unique_lock<mutex> lock(mMutex); mChanged.wait(lock, [this] { return mWaiting; }); }
      vector<string> lines()
      {
         lock_guard<mutex> lock(mMutex);
         vector<string> result;
         istringstream text(mText);
         string line;
         while (getline(text, line))
         {
            result.push_back(line);
         }
         return result;
      }

   protected:
      streamsize xsputn(const char* s, streamsize n) override
      {
         unique_lock<mutex> lock(wait());
         mText.append(s, (size_t)n);
         return n;
      }
      int overflow(int c) override
      {
         unique_lock<mutex> lock(wait());
         mText += (char)c;
         return c;
      }

   private:
      // Returns once not stalled, with the mutex locked
      unique_lock<mutex> wait()
      {
         unique_lock<mutex> lock(mMutex);
         mWaiting = mStalled;
         mChanged.notify_all();
         mChanged.wait(lock, [this] { return !mStalled; });
         mWaiting = false;
         return lock;
      }

      mutex mMutex;
      condition_variable mChanged;
      bool mStalled = false;
      bool mWaiting = false;
      string mText;
};

// Makes cout use a StallingBuffer
class StallingCout
{
   public:
      StallingCout() : mOriginal(cout.rdbuf(&mBuffer)) {}
      ~StallingCout() { mBuffer.resume(); Log::setAsync(false); cout.rdbuf(mOriginal); }
      StallingBuffer mBuffer;
   private:
      streambuf* mOriginal;
};

static void
testOrder()
{
   removeFiles();
   Log::initialize(Log::File, Log::Info, "testLogAsync", LogFile);
   logSequence("before", 10);
   Log::setAsync(true, 100000000);
   check(Log::isAsync(), "isAsync() should be true");

   vector<thread> threads;
   for (int t = 0; t < 8; ++t)
   {
      threads.emplace_back([t] { logSequence("thread" + to_string(t), 5000); });
   }
   for (thread& t : threads)
   {
      t.join();
   }
   Log::flush();
   vector<string> lines = readLines(LogFile);
   checkSequence(lines, "before", 10);
   for (int t = 0; t < 8; ++t)
   {
      checkSequence(lines, "thread" + to_string(t), 5000);
   }

   // Turning it off while threads log mustn't lose or reorder lines, nor should turning it on again
   atomic<bool> done(false);
   thread toggle([&] { while (!done) { Log::setAsync(false); Log::setAsync(true, 100000000); } });
   threads.clear();
   for (int t = 0; t < 4; ++t)
   {
      threads.emplace_back([t] { logSequence("toggle" + to_string(t), 5000); });
   }
   for (thread& t : threads)
   {
      t.join();
   }
   done = true;
   toggle.join();
   Log::setAsync(false);
   check(!Log::isAsync(), "isAsync() should be false");
   lines = readLines(LogFile);
   for (int t = 0; t < 4; ++t)
   {
      checkSequence(lines, "toggle" + to_string(t), 5000);
   }
   check(Log::asyncDroppedCount() == 0, "lines were dropped");
}

static void
testReinitialize()
{
   removeFiles();
   Log::initialize(Log::File, Log::Info, "testLogAsync", LogFile);
   Log::setAsync(true, 100000000);
   logSequence("first", 20000);
   Log::initialize(Log::File, Log::Info, "testLogAsync", LogFile2);
   logSequence("second", 1000);
   Log::setAsync(false);
   checkSequence(readLines(LogFile), "first", 20000);
   checkSequence(readLines(LogFile2), "second", 1000);
   check(countLines(readLines(LogFile2), "first ") == 0, "old lines are in the new log");
}

static void
testRollOver()
{
   removeFiles();
   Log::initialize(Log::File, Log::Info, "testLogAsync", LogFile);
   Log::setMaxByteCount(100000);
   Log::setAsync(true, 100000000);
   logSequence("roll", 5000);
   Log::setAsync(false);
   Log::setMaxByteCount(0);
   Log::initialize(Log::Cout, Log::Info, "testLogAsync");  // Closes the file

   ifstream file(LogFile, ios::binary | ios::ate);
   check(file.tellg() > 0 && file.tellg() <= 100000, "the log file has the wrong size");
   ifstream old((string(LogFile) + ".old").c_str(), ios::binary | ios::ate);
   check(old.tellg() > 90000 && old.tellg() <= 100000, "the old log file has the wrong size");
   vector<string> lines = readLines(LogFile);
   check(!lines.empty() && countLines(lines, "roll 4999.") == 1, "the last line is missing");
}

static void
testLocalLogger()
{
   removeFiles();
   Log::initialize(Log::File, Log::Info, "testLogAsync", LogFile);
   Log::setAsync(true, 100000000);
   Log::LocalLoggerId id = Log::localLoggerCreate(Log::File, Log::Info, LogFile2);
   class LocalThread : public ThreadIf
   {
      public:
         explicit LocalThread(Log::LocalLoggerId id) : mLoggerId(id) {}
         void thread() override
         {
            Log::setThreadLocalLogger(mLoggerId);
            logSequence("local", 20000);
            Log::setThreadLocalLogger(0);
         }
      private:
         Log::LocalLoggerId mLoggerId;
   } local(id);
   local.run();
   logSequence("global", 20000);
   local.join();
   // Deletes the logger, so the lines that are still queued for it have to be written first
   check(Log::localLoggerRemove(id) == 0, "the local logger couldn't be removed");
   checkSequence(readLines(LogFile2), "local", 20000);
   Log::setAsync(false);
   checkSequence(readLines(LogFile), "global", 20000);
   check(countLines(readLines(LogFile), "local ") == 0, "local lines are in the global log");
}

static void
testStall()
{
   StallingCout out;
   Log::initialize(Log::Cout, Log::Info, "testLogAsync");
   const uint64_t droppedBefore = Log::asyncDroppedCount();
   Log::setAsync(true, 200000);
   out.mBuffer.stall();
   InfoLog(<< "stuck");
   out.mBuffer.waitForWriter();

   // Nothing can be written, so these fill the queue up to the part kept for more important lines
   const auto start = chrono::steady_clock::now();
   const int infoLines = 5000;
   for (int i = 0; i < infoLines; ++i)
   {
      InfoLog(<< "info line " << i << ".");
   }
   const uint64_t droppedInfo = Log::asyncDroppedCount() - droppedBefore;
   check(droppedInfo > 0 && droppedInfo < (uint64_t)infoLines, "some lines should have been dropped");
   for (int i = 0; i < 20; ++i)
   {
      ErrLog(<< "error line " << i << ".");
   }
   check(Log::asyncDroppedCount() - droppedBefore == droppedInfo, "there should have been space for the errors");
   InfoLog(<< "dropped after the errors");
   InfoLog(<< "dropped after the errors");
   ErrLog(<< "last error");
   while (Log::asyncDroppedCount() - droppedBefore == droppedInfo + 2)
   {
      ErrLog(<< "filler");
   }
   // isLogging() and level() mustn't wait for the background thread either
   check(Log::level() == Log::Info, "wrong level");
   const auto took = chrono::steady_clock::now() - start;
   check(took < chrono::seconds(5), "logging was held up by the stalled output");

   out.mBuffer.resume();
   Log::flush();
   const vector<string> lines = out.mBuffer.lines();
   const int keptInfo = infoLines - (int)droppedInfo;
   checkSequence(lines, "info line", keptInfo);
   checkSequence(lines, "error line", 20);
   // Each gap is marked exactly where the lines are missing
   size_t first = 0;
   while (first < lines.size() && lines[first].find("info line 0.") == string::npos)
   {
      ++first;
   }
   const auto has = [&lines](size_t index, const string& text)
   {
      const string found = index < lines.size() ? lines[index] : "(none)";
      check(found.find(text) != string::npos, "line " + to_string(index) + " isn't " + text + ": " + found);
   };
   has(first + keptInfo - 1, "info line " + to_string(keptInfo - 1) + ".");
   has(first + keptInfo, "LOG GAP: " + to_string(droppedInfo) + " lines dropped here");
   has(first + keptInfo, "(0 were warnings or errors)");
   has(first + keptInfo + 1, "error line 0.");
   has(first + keptInfo + 20, "error line 19.");
   has(first + keptInfo + 21, "LOG GAP: 2 lines dropped here");
   has(first + keptInfo + 22, "last error");
   has(lines.size() - 1, "LOG GAP: 1 lines dropped here");
   has(lines.size() - 1, "(1 were warnings or errors)");
   check(countLines(lines, "LOG GAP") == 3, "there should be 3 gaps");

   // It carries on as normal after that
   logSequence("after", 100);
   Log::flush();
   checkSequence(out.mBuffer.lines(), "after", 100);
}

// Once lines below Warning are being dropped, they are dropped until the queue is down to the low water mark
static void
testLowWaterMark(unsigned int highWaterPercent, unsigned int lowWaterPercent)
{
   StallingCout out;
   Log::initialize(Log::Cout, Log::Info, "testLogAsync");
   const uint64_t droppedBefore = Log::asyncDroppedCount();
   const size_t maxBytes = 200000;
   Log::setAsync(true, maxBytes, highWaterPercent, lowWaterPercent);
   out.mBuffer.stall();
   InfoLog(<< "stuck");
   out.mBuffer.waitForWriter();

   // Fill the queue to the high water mark
   int kept = 0;
   while (Log::asyncDroppedCount() == droppedBefore)
   {
      InfoLog(<< "info line " << kept++ << ".");
   }
   --kept;

   // A larger queue, so that what is queued is now just above the low water mark: still dropped.  setAsync() logs a line
   // of its own at Info, which is dropped or kept like any other.
   Log::setAsync(true, maxBytes * highWaterPercent / (lowWaterPercent + 2), highWaterPercent, lowWaterPercent);
   InfoLog(<< "still dropped");
   check(Log::asyncDroppedCount() - droppedBefore == 3, "the lines should have been dropped");
   // Just below it
   Log::setAsync(true, maxBytes * highWaterPercent / (lowWaterPercent - 2), highWaterPercent, lowWaterPercent);
   InfoLog(<< "kept again");
   check(Log::asyncDroppedCount() - droppedBefore == 3, "the lines should have been kept");

   out.mBuffer.resume();
   Log::flush();
   const vector<string> lines = out.mBuffer.lines();
   checkSequence(lines, "info line", kept);
   check(countLines(lines, "still dropped") == 0, "a dropped line is in the log");
   // Followed by the line from setAsync(), then "kept again"
   check(lines.size() >= 3 && lines[lines.size() - 3].find("LOG GAP: 3 lines dropped here") != string::npos,
         "the gap should be one");
   check(lines.back().find("kept again") != string::npos, "the last line is missing");
}

// A local logger can be removed while its dropped lines haven't been reported yet
static void
testStallLocalLogger()
{
   StallingCout out;
   Log::initialize(Log::Cout, Log::Info, "testLogAsync");
   Log::setAsync(true, 200000);
   for (int i = 0; i < 20; ++i)
   {
      Log::LocalLoggerId id = Log::localLoggerCreate(Log::Cout, Log::Info);
      out.mBuffer.stall();
      InfoLog(<< "stuck");
      out.mBuffer.waitForWriter();
      class LocalThread : public ThreadIf
      {
         public:
            explicit LocalThread(Log::LocalLoggerId id) : mLoggerId(id) {}
            void thread() override
            {
               Log::setThreadLocalLogger(mLoggerId);
               logSequence("local", 5000);
               Log::setThreadLocalLogger(0);
            }
         private:
            Log::LocalLoggerId mLoggerId;
      } local(id);
      local.run();
      local.join();
      int removed = -1;
      thread remove([&] { removed = Log::localLoggerRemove(id); });
      this_thread::sleep_for(chrono::milliseconds(20));
      // Added while the logger is being removed
      for (int e = 0; e < 150; ++e)
      {
         ErrLog(<< "error line " << e);
      }
      out.mBuffer.resume();
      remove.join();
      check(removed == 0, "the local logger couldn't be removed");
      check(countLines(out.mBuffer.lines(), "LOG GAP") == i + 1, "dropped lines weren't reported by flush()");
   }
}

static void
testCritWaits()
{
   StallingCout out;
   Log::initialize(Log::Cout, Log::Info, "testLogAsync");
   Log::setAsync(true);
   out.mBuffer.stall();
   atomic<bool> returned(false);
   thread logging([&] { CritLog(<< "critical line"); returned = true; });
   out.mBuffer.waitForWriter();
   this_thread::sleep_for(chrono::milliseconds(200));
   const bool early = returned;
   out.mBuffer.resume();
   logging.join();
   check(!early, "CritLog returned before the line was written");
   check(countLines(out.mBuffer.lines(), "critical line") == 1, "the critical line is missing");
}

static void
testLineFormats()
{
   StallingCout out;
   Log::setAsync(true);
   // A line that fits in Log::Guard's own buffer can't be handed to another thread without copying it.  A short file
   // name makes it fit.
   Log::initialize(Log::Cout, Log::Info, "");
#line 1 "t.cxx"
   for (int i = 0; i < 1000; ++i) { InfoLog(<< "short " << i << "."); }
   Log::initialize(Log::Cout, Log::Info, "", 0, 0, "LOG_DAEMON", Log::JSON_CEE);
   InfoLog(<< "json \"quoted\"");
   Log::flush();
   const vector<string> lines = out.mBuffer.lines();
   checkSequence(lines, "short", 1000);
   check(countLines(lines, "\"msg\":\"json \\\"quoted\\\"\"}") == 1, "the JSON line is wrong");
}

// Run as another process: logs, then exits while other threads are still logging.  They carry on doing that while static
// objects are destroyed.
static void
exitWhileLogging(bool async)
{
   static atomic<int> started(0);
   // Too long for Data's own buffer
   const string appName(300, 'a');
   Log::initialize(Log::File, Log::Info, appName.c_str(), LogFile);
   Log::setAsync(async, 100000000);
   for (int t = 0; t < 3; ++t)
   {
      thread([] { ++started; for (;;) { InfoLog(<< "other thread"); } }).detach();
   }
   // Threads that end, and so release their local logger
   class LocalThread : public ThreadIf
   {
      public:
         explicit LocalThread(Log::LocalLoggerId id) : mLoggerId(id) {}
         void thread() override { Log::setThreadLocalLogger(mLoggerId); InfoLog(<< "local"); }
      private:
         Log::LocalLoggerId mLoggerId;
   };
   const Log::LocalLoggerId id = Log::localLoggerCreate(Log::File, Log::Info, LogFile2);
   thread([id] { ++started; for (;;) { LocalThread local(id); local.run(); local.join(); } }).detach();
   while (started < 4)
   {
      this_thread::yield();
   }
   logSequence("exiting", 1000);
   ErrLog(<< "the reason for exiting");
   exit(3);
}

static void
testExit(const string& self, const string& mode)
{
   removeFiles();
#ifdef WIN32
   const int status = system(("\"\"" + self + "\" " + mode + "\"").c_str());
#else
   const int result = system(("\"" + self + "\" " + mode).c_str());
   const int status = WIFEXITED(result) ? WEXITSTATUS(result) : -1;
#endif
   check(status == 3, "the process that exits returned " + to_string(status));
   const vector<string> lines = readLines(LogFile);
   checkSequence(lines, "exiting", 1000);
   check(countLines(lines, "the reason for exiting") == 1, "the last line is missing");
}

#ifndef WIN32
static void
testFork()
{
   removeFiles();
   Log::initialize(Log::File, Log::Info, "testLogAsync", LogFile);
   Log::setAsync(true, 100000000);

   // Fork while lines are being queued and written.  The other threads can't be in the middle of formatting a line then:
   // glibc's localtime_r has a lock that a child would never get.
   mutex gates[3];
   atomic<bool> done(false);
   vector<thread> threads;
   vector<int> counts(3, 0);
   for (int t = 0; t < 3; ++t)
   {
      threads.emplace_back([&, t]
      {
         while (!done)
         {
            lock_guard<mutex> gate(gates[t]);
            InfoLog(<< "busy" << t << " " << counts[t]++ << ".");
         }
      });
   }
   const int Children = 20;
   string childFailure;
   for (int c = 0; c < Children; ++c)
   {
      logSequence("parent" + to_string(c) + "x", 200);
      for (mutex& gate : gates)
      {
         gate.lock();
      }
      const pid_t pid = fork();
      for (mutex& gate : gates)
      {
         gate.unlock();
      }
      if (pid == 0)
      {
         alarm(30);
         logSequence("child" + to_string(c) + "x", 200);
         // _exit, as a child with the sanitizers' threads missing can't do a full exit
         Log::flush();
         _exit(Log::isAsync() ? 0 : 1);
      }
      int status = 0;
      if (pid < 0 || waitpid(pid, &status, 0) != pid || status != 0)
      {
         childFailure = "child " + to_string(c) + " failed, status " + to_string(status);
         break;
      }
   }
   done = true;
   for (thread& t : threads)
   {
      t.join();
   }
   Log::setAsync(false);
   check(childFailure.empty(), childFailure);

   const vector<string> lines = readLines(LogFile);
   for (int c = 0; c < Children; ++c)
   {
      checkSequence(lines, "parent" + to_string(c) + "x", 200);
      checkSequence(lines, "child" + to_string(c) + "x", 200);
   }
   for (int t = 0; t < 3; ++t)
   {
      checkSequence(lines, "busy" + to_string(t), counts[t]);
   }
}
#endif

int
main(int argc, char* argv[])
{
#ifndef WIN32
   // A deadlock never returns: let SIGALRM end the test
   alarm(240);
#endif

   if (argc > 1)
   {
      exitWhileLogging(string(argv[1]) == "exitAsync");
   }

   try
   {
      cerr << "testOrder" << endl;
      testOrder();
      cerr << "testReinitialize" << endl;
      testReinitialize();
      cerr << "testRollOver" << endl;
      testRollOver();
      cerr << "testLocalLogger" << endl;
      testLocalLogger();
      cerr << "testStall" << endl;
      testStall();
      cerr << "testLowWaterMark" << endl;
      testLowWaterMark(Log::AsyncHighWaterPercentDefault, Log::AsyncLowWaterPercentDefault);
      testLowWaterMark(90, 50);
      cerr << "testStallLocalLogger" << endl;
      testStallLocalLogger();
      cerr << "testCritWaits" << endl;
      testCritWaits();
      cerr << "testLineFormats" << endl;
      testLineFormats();
      cerr << "testExit" << endl;
      for (int i = 0; i < 10; ++i)
      {
         testExit(argv[0], "exitAsync");
         testExit(argv[0], "exitSync");
      }
#ifndef WIN32
      cerr << "testFork" << endl;
      testFork();
#endif
   }
   catch (const exception& e)
   {
      cerr << "FAILED: " << e.what() << endl;
      return 1;
   }
   Log::initialize(Log::Cout, Log::Info, "testLogAsync");
   removeFiles();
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
