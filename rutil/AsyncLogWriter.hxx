#if !defined(RESIP_ASYNCLOGWRITER_HXX)
#define RESIP_ASYNCLOGWRITER_HXX

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <thread>

#include "rutil/Condition.hxx"
#include "rutil/Data.hxx"
#include "rutil/Log.hxx"
#include "rutil/Mutex.hxx"

namespace resip
{

/**
   The queue and background thread for asynchronous logging.  For use by Log only: see Log::setAsync().

   Locking: a thread that logs only ever waits for mMutex, which is never held while writing.  The background thread
   takes Log::_mutex to write, but never both mutexes at once.

   Never deleted, since any thread can be using it, up to the very end of the process.
*/
class AsyncLogWriter
{
   public:
      /// Null until asynchronous logging is first turned on
      static AsyncLogWriter* instance() { return mInstance.load(std::memory_order_acquire); }
      static void setEnabled(bool enable, size_t maxQueueBytes, unsigned int highWaterPercent,
                             unsigned int lowWaterPercent);

      /// Takes text, unless it returns false: then the caller has to write the line itself.
      bool add(Log::ThreadData& logger, Log::Level level, Data& text);
      void flush();
      bool enabled();
      uint64_t droppedCount();

   private:
      typedef Log::ThreadData ThreadData;

      /// Lines that were dropped because the queue was full
      struct Gap
      {
         uint64_t mCount;
         uint64_t mImportantCount;   ///< How many of them were Warning or above
         std::chrono::steady_clock::time_point mFirst;
         std::chrono::steady_clock::time_point mLast;
      };

      struct Entry
      {
         Entry(ThreadData* logger, Log::Level level, Data& text) : mLogger(logger), mLevel(level) { mText.takeBuf(text); }
         size_t size() const { return entrySize(mText); }
         static size_t entrySize(const Data& text) { return text.size() + sizeof(Entry); }

         ThreadData* mLogger;
         Log::Level mLevel;
         Data mText;
         std::unique_ptr<Gap> mGap;   ///< If set, then this marks the place in the log where lines are missing
      };

      enum State
      {
         NotStarted, ///< The thread is started by the first line
         Running,
         Stopping,   ///< The thread is writing the last lines: others wait, so that lines stay in order
         Stopped     ///< Lines are written by the threads that log them
      };

      explicit AsyncLogWriter(bool enabled);

      void enable(size_t maxBytes, unsigned int highWaterPercent, unsigned int lowWaterPercent);
      void stop();   ///< Writes what is queued, and ends the thread
      bool start();
      void run();
      void addToGap(ThreadData& logger, bool important);
      static void finishGap(Entry& entry);

      static void stopAtExit();
#ifndef WIN32
      static void beforeFork();
      static void afterForkInParent();
      static void afterForkInChild();
#endif

      static std::atomic<AsyncLogWriter*> mInstance;
      static Mutex& mControlMutex;   ///< Serializes turning asynchronous logging on and off

      Mutex mMutex;
      Condition mWork;     ///< There is something for the thread to do
      Condition mProgress; ///< Lines were written, or mState changed
      State mState;
      size_t mMaxBytes;
      unsigned int mHighWaterPercent;   ///< How full the queue can get with lines below Warning, in percent...
      unsigned int mLowWaterPercent;    ///< ...and how far it has to go down once those are being dropped
      std::deque<Entry> mQueue;
      size_t mPendingBytes;      ///< Queued, or taken from the queue but not written yet
      uint64_t mAdded;           ///< Entries to be written...
      uint64_t mWritten;         ///< ...and how many of them have been
      uint64_t mDroppedCount;
      bool mDroppingUnimportant;   ///< Lines below Warning are being dropped, until the low water mark is reached
      std::thread mThread;
};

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
