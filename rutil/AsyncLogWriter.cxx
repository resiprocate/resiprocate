#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "rutil/Socket.hxx"

#include <cstdlib>
#include <iostream>
#include <system_error>

#ifndef WIN32
#include <pthread.h>
#include <signal.h>
#endif

#include "rutil/AsyncLogWriter.hxx"
#include "rutil/DataStream.hxx"
#include "rutil/Lock.hxx"
#include "rutil/NeverDestroyed.hxx"
#include "rutil/Subsystem.hxx"

using namespace resip;

std::atomic<AsyncLogWriter*> AsyncLogWriter::mInstance{nullptr};
static NeverDestroyed<Mutex> controlMutexStorage;
Mutex& AsyncLogWriter::mControlMutex = controlMutexStorage.mObject;

void
AsyncLogWriter::setEnabled(bool enable, size_t maxQueueBytes, unsigned int highWaterPercent,
                           unsigned int lowWaterPercent)
{
   Lock lock(mControlMutex);
   AsyncLogWriter* writer = mInstance.load();
   if (!enable)
   {
      if (writer)
      {
         writer->stop();
      }
   }
   else if (writer)
   {
      writer->enable(maxQueueBytes, highWaterPercent, lowWaterPercent);
   }
   else
   {
      // This is only reached once per process, so the handlers are only registered once.

      // Have exit() write the lines that are still queued
      std::atexit(stopAtExit);
#ifndef WIN32
      // Have every fork() in this process (eg: ServerProcess::daemonize) call these functions.  A child has a copy of all
      // of our memory, including the queue and the mutexes, but only of the one thread that called fork().  So it has no
      // thread to write the queue, and a mutex that another thread had locked would stay locked forever.
      // - beforeFork: runs just before the fork.  Locks all of our mutexes, which waits until no other thread is in the
      //   middle of queueing or writing a line.
      // - afterForkInParent: unlocks them again.  The parent carries on as before, and writes the lines in its queue.
      // - afterForkInChild: replaces the writer with a new one that has an empty queue, since the parent writes the lines
      //   that were in it, and then unlocks the mutexes.  The child's own thread is started by the first line it logs.
      pthread_atfork(beforeFork, afterForkInParent, afterForkInChild);
#endif
      writer = new AsyncLogWriter(true);
      writer->enable(maxQueueBytes, highWaterPercent, lowWaterPercent);
      mInstance = writer;
   }
}

void
AsyncLogWriter::stopAtExit()
{
   setEnabled(false, 0, 0, 0);
}

AsyncLogWriter::AsyncLogWriter(bool enabled) :
   mState(enabled ? NotStarted : Stopped),
   mMaxBytes(0),
   mHighWaterPercent(0),
   mLowWaterPercent(0),
   mPendingBytes(0),
   mAdded(0),
   mWritten(0),
   mDroppedCount(0),
   mDroppingUnimportant(false)
{
}

bool
AsyncLogWriter::add(Log::ThreadData& logger, Log::Level level, Data& text)
{
   bool wake = false;
   {
      Lock lock(mMutex);
      while (mState == Stopping)
      {
         mProgress.wait(lock);
      }
      if (mState == Stopped || (mState == NotStarted && !start()))
      {
         return false;
      }

      // Lines below Warning can fill the queue up to the high water mark, so the rest is kept for more important ones.
      // Once those lines are being dropped, they are dropped until the queue is down to the low water mark: fewer gaps,
      // rather than one each time the background thread has written a few lines.
      const bool important = level <= Log::Warning || level == Log::StdErr;
      const size_t maxBytes = important ? mMaxBytes :
                              mMaxBytes / 100 * (mDroppingUnimportant ? mLowWaterPercent : mHighWaterPercent);
      const size_t size = Entry::entrySize(text);
      wake = mQueue.empty();
      // A line that is larger than the whole queue can be added when nothing else is waiting.  Crit is never dropped: the
      // thread that logs it waits until it is written, so there can't be many.
      if (mPendingBytes > 0 && mPendingBytes + size > maxBytes && level != Log::Crit)
      {
         ++mDroppedCount;
         mDroppingUnimportant = mDroppingUnimportant || !important;
         addToGap(logger, important);
      }
      else
      {
         mDroppingUnimportant = mDroppingUnimportant && important;
         mQueue.emplace_back(&logger, level, text);
         mPendingBytes += size;
         ++mAdded;
      }
   }
   if (wake)
   {
      mWork.notify_one();
   }
   return true;
}

// Call with mMutex locked.  The gap goes in the queue like a line does, so that it is written in the place where the
// lines would have been.
void
AsyncLogWriter::addToGap(ThreadData& logger, bool important)
{
   const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
   // Continue this logger's gap, unless a line has been added since.  Only gaps of other loggers can be after it.
   for (std::deque<Entry>::reverse_iterator it = mQueue.rbegin(); it != mQueue.rend() && it->mGap; ++it)
   {
      if (it->mLogger == &logger)
      {
         ++it->mGap->mCount;
         it->mGap->mImportantCount += important ? 1 : 0;
         it->mGap->mLast = now;
         return;
      }
   }

   // The header is made now, so that it has the time when the gap starts
   Data text;
   {
      oDataStream strm(text);
      const Log::MessageStructure messageStructure = logger.mMessageStructure;
      Log::tags(Log::Warning, Subsystem::NONE, __FILE__, __LINE__, __func__, strm, messageStructure);
      if (messageStructure != Log::JSON_CEE)
      {
         strm << Log::delim;
      }
   }
   mQueue.emplace_back(&logger, Log::Warning, text);
   Entry& entry = mQueue.back();
   entry.mGap.reset(new Gap);
   entry.mGap->mCount = 1;
   entry.mGap->mImportantCount = important ? 1 : 0;
   entry.mGap->mFirst = now;
   entry.mGap->mLast = now;
   mPendingBytes += entry.size();
   ++mAdded;
}

// Completes the text of a gap, once nothing can be added to it any more
void
AsyncLogWriter::finishGap(Entry& entry)
{
   const Gap& gap = *entry.mGap;
   oDataStream strm(entry.mText);
   strm << "*** LOG GAP: " << gap.mCount << " lines dropped here over "
        << std::chrono::duration_cast<std::chrono::milliseconds>(gap.mLast - gap.mFirst).count()
        << " ms, log queue full (" << gap.mImportantCount << " were warnings or errors) ***";
   if (entry.mLogger->mMessageStructure == Log::JSON_CEE)
   {
      strm << "\"}";
   }
}

void
AsyncLogWriter::flush()
{
   Lock lock(mMutex);
   const uint64_t target = mAdded;
   while (mWritten < target)
   {
      mProgress.wait(lock);
   }
}

void
AsyncLogWriter::enable(size_t maxBytes, unsigned int highWaterPercent, unsigned int lowWaterPercent)
{
   Lock lock(mMutex);
   mMaxBytes = maxBytes;
   mHighWaterPercent = highWaterPercent < 100 ? highWaterPercent : 100;
   mLowWaterPercent = lowWaterPercent < mHighWaterPercent ? lowWaterPercent : mHighWaterPercent;
   if (mState == Stopped)
   {
      mState = NotStarted;
   }
}

bool
AsyncLogWriter::enabled()
{
   Lock lock(mMutex);
   return mState == NotStarted || mState == Running;
}

uint64_t
AsyncLogWriter::droppedCount()
{
   Lock lock(mMutex);
   return mDroppedCount;
}

// Call with mMutex locked
bool
AsyncLogWriter::start()
{
#ifndef WIN32
   // Signals are for the application's own threads.  Leave the ones that a thread raises by crashing.
   sigset_t blocked, previous;
   sigfillset(&blocked);
   sigdelset(&blocked, SIGSEGV);
   sigdelset(&blocked, SIGBUS);
   sigdelset(&blocked, SIGFPE);
   sigdelset(&blocked, SIGILL);
   sigdelset(&blocked, SIGABRT);
   sigdelset(&blocked, SIGTRAP);
   pthread_sigmask(SIG_SETMASK, &blocked, &previous);
#endif
   try
   {
      mThread = std::thread(&AsyncLogWriter::run, this);
      mState = Running;
   }
   catch (const std::system_error& e)
   {
      std::cerr << "Can't start the logging thread, so logging is not asynchronous: " << e.what() << std::endl;
      mState = Stopped;
   }
#ifndef WIN32
   pthread_sigmask(SIG_SETMASK, &previous, 0);
#endif
   return mState == Running;
}

void
AsyncLogWriter::stop()
{
   {
      Lock lock(mMutex);
      if (mState != Running)
      {
         mState = Stopped;
         return;
      }
      mState = Stopping;
   }
   mWork.notify_one();
   mThread.join();
}

void
AsyncLogWriter::run()
{
   // So that a thread that needs Log::_mutex (eg: to change the log level) gets a turn
   const unsigned int MaxLinesPerLock = 100;

   std::deque<Entry> lines;
   bool last = false;

   while (!last)
   {
      {
         Lock lock(mMutex);
         while (mQueue.empty() && mState == Running)
         {
            mWork.wait(lock);
         }
         lines.swap(mQueue);
         last = mState == Stopping;
      }

      while (!lines.empty())
      {
         size_t bytes = 0;
         unsigned int written = 0;
         {
            Lock lock(Log::_mutex);
            ThreadData* logger = 0;
            for (; written < MaxLinesPerLock && !lines.empty(); ++written)
            {
               Entry& line = lines.front();
               const size_t size = line.size();   // As it was added to mPendingBytes
               if (line.mGap)
               {
                  finishGap(line);
               }
               if (logger && logger != line.mLogger)
               {
                  Log::flushStream(*logger);
               }
               logger = line.mLogger;
               Log::write(*logger, line.mLevel, line.mText, false);
               bytes += size;
               lines.pop_front();
            }
            if (logger)
            {
               Log::flushStream(*logger);
            }
         }
         {
            Lock lock(mMutex);
            mPendingBytes -= bytes;
            mWritten += written;
         }
         mProgress.notify_all();
      }
   }

   {
      Lock lock(mMutex);
      mState = Stopped;
   }
   mProgress.notify_all();
}

#ifndef WIN32
// A forked child has a copy of the queue and of the mutexes, but not the thread.  Holding the mutexes during the fork
// means the child's copies aren't locked by a thread it doesn't have, and that no stream has unflushed lines that both
// processes would write.
void
AsyncLogWriter::beforeFork()
{
   mControlMutex.lock();
   mInstance.load()->mMutex.lock();
   Log::_mutex.lock();
}

void
AsyncLogWriter::afterForkInParent()
{
   Log::_mutex.unlock();
   mInstance.load()->mMutex.unlock();
   mControlMutex.unlock();
}

void
AsyncLogWriter::afterForkInChild()
{
   // Start again with an empty queue, the parent writes what was in it.  The old object can't be reused or deleted: it
   // has the thread, and condition variables that the thread may have been waiting for.
   AsyncLogWriter* old = mInstance.load();
   const bool enabled = old->mState == NotStarted || old->mState == Running;
   AsyncLogWriter* writer = new AsyncLogWriter(enabled);
   writer->mMaxBytes = old->mMaxBytes;
   writer->mHighWaterPercent = old->mHighWaterPercent;
   writer->mLowWaterPercent = old->mLowWaterPercent;
   mInstance = writer;
   Log::_mutex.unlock();
   old->mMutex.unlock();
   mControlMutex.unlock();
}
#endif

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
