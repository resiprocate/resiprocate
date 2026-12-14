#include <cstdio>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#ifndef WIN32
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "rutil/Data.hxx"
#include "rutil/FdPoll.hxx"
#include "rutil/Logger.hxx"
#include "rutil/Socket.hxx"

// Socket events through each FdPollGrp implementation the build has.

using namespace std;
using namespace resip;

static int failures = 0;

static void
check(bool condition, const string& what)
{
   cerr << (condition ? "ok   " : "FAIL ") << what << endl;
   if (!condition)
   {
      ++failures;
   }
}

class RecordingItem : public FdPollItemIf
{
   public:
      RecordingItem() : mEvents(0), mMask(0) {}

      void processPollEvent(FdPollEventMask mask) override
      {
         ++mEvents;
         mMask |= mask;
      }

      int mEvents;
      FdPollEventMask mMask;
};

#ifndef WIN32
static Socket
boundUdpSocket()
{
   Socket fd = ::socket(AF_INET, SOCK_DGRAM, 0);
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   ::bind(fd, (sockaddr*)&addr, sizeof(addr));
   return fd;
}

// An open descriptor that the group of this implementation refuses to
// register: epoll rejects regular files, kqueue rejects /dev/null.
class FailingFd
{
   public:
      explicit FailingFd(const string& impl) : mFile(NULL), mFd(-1)
      {
         if (impl == "kqueue")
         {
            mFd = ::open("/dev/null", O_RDWR);
         }
         else
         {
            mFile = ::tmpfile();
            if (mFile != NULL)
            {
               mFd = ::fileno(mFile);
            }
         }
      }

      ~FailingFd()
      {
         release();
      }

      FailingFd(const FailingFd&) = delete;
      FailingFd& operator=(const FailingFd&) = delete;

      bool valid() const { return mFd >= 0; }
      int fd() const { return mFd; }

      void release()
      {
         if (mFile != NULL)
         {
            ::fclose(mFile);
         }
         else if (mFd >= 0)
         {
            ::close(mFd);
         }
         mFile = NULL;
         mFd = -1;
      }

   private:
      FILE* mFile;
      int mFd;
};

// A daemon that has closed stdin can be handed a socket as descriptor 0.
// Asking for write events on it must work like on any other descriptor; an
// idle UDP socket is always writable.
static void
modifiesDescriptorZero(const string& impl)
{
   const string what = impl + ": modPollItem() applies to descriptor 0";
   const int savedStdin = ::dup(0);
   ::close(0);
   const Socket fd = boundUdpSocket();
   if (fd != 0)
   {
      cerr << "skip " << what << " (socket got descriptor " << fd << ")" << endl;
   }
   else
   {
      unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
      RecordingItem item;
      FdPollItemHandle handle = group->addPollItem(fd, FPEM_Read, &item);
      group->waitAndProcess(0);
      const bool quietWhenReadOnly = (item.mEvents == 0);

      group->modPollItem(handle, FPEM_Read | FPEM_Write);
      group->waitAndProcess(100);
      check(quietWhenReadOnly && (item.mMask & FPEM_Write) != 0, what);
      group->delPollItem(handle);
   }
   ::close(fd);
   ::dup2(savedStdin, 0);
   ::close(savedStdin);
}

// A socket closed while still registered: poll() flags it POLLNVAL, which
// must reach the item as an error rather than as an empty event mask.
// Only the poll group can be asked this; epoll and kqueue drop a closed
// descriptor silently, and select() fails outright.
static void
reportsClosedSocketAsError()
{
   const string what = "poll: a socket closed while registered is reported as an error";
   unique_ptr<FdPollGrp> group(FdPollGrp::create("poll"));
   RecordingItem item;
   const Socket fd = boundUdpSocket();
   FdPollItemHandle handle = group->addPollItem(fd, FPEM_Read, &item);
   ::close(fd);
   group->waitAndProcess(100);
   check(item.mEvents > 0 && (item.mMask & FPEM_Error) != 0, what);
   group->delPollItem(handle);
}

// A socket closed before delPollItem() of an item that handles failures:
// the group must carry on, and the next item handed the same descriptor
// must get its events.
static void
deletesClosedSocket(const string& impl)
{
   const string what = impl + ": delPollItem() after close() leaves the group usable";
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem closed;
   const Socket fd = boundUdpSocket();
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(fd, FPEM_Read, &closed);
   ::close(fd);
   group->delPollItem(handle);

   RecordingItem reused;
   const Socket next = boundUdpSocket();
   handle = group->addPollItem(next, FPEM_Write, &reused);
   group->waitAndProcess(100);
   check(closed.mEvents == 0 && (reused.mMask & FPEM_Write) != 0, what);
   group->delPollItem(handle);
   ::close(next);
}

// A socket closed while registered, then asked for other events: epoll
// and kqueue reject the change, and the item must hear of it as an error rather
// than wait for events that will never come.
static void
reportsFailedModifyAsError(const string& impl)
{
   const string what = impl + ": modPollItem() on a closed socket is reported as an error";
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   const Socket fd = boundUdpSocket();
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(fd, FPEM_Read, &item);
   group->modPollItem(handle, FPEM_Read);
   ::close(fd);
   group->modPollItem(handle, FPEM_Read|FPEM_Write);
   check(item.mEvents == 0, what + ": delivery is deferred");
   group->waitAndProcess(100);
   check(item.mEvents == 1 && (item.mMask & FPEM_Error) != 0, what);
   group->delPollItem(handle);
}

// Closes fd and puts another socket on the same descriptor number, as a new
// socket does after a close() without delPollItem()
static bool
reuseDescriptor(Socket fd)
{
   ::close(fd);
   const Socket other = boundUdpSocket();
   if (other == INVALID_SOCKET)
   {
      return false;
   }
   const bool same = (other == fd) || (::dup2(other, fd) == fd);
   if (other != fd)
   {
      ::close(other);
   }
   return same;
}

// A socket closed while registered, and its descriptor number taken by a new
// socket: a modify must find that the registration is gone, as EPOLL_CTL_MOD
// does, instead of silently watching the new socket.
static void
modifyDetectsReusedDescriptor(const string& impl)
{
   const string what = impl + ": modPollItem() on a reused descriptor is reported as an error";
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   const Socket fd = boundUdpSocket();
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(fd, FPEM_Read, &item);
   if (!reuseDescriptor(fd))
   {
      check(false, what + " (descriptor setup failed)");
      group->delPollItem(handle);
      return;
   }
   group->modPollItem(handle, FPEM_Read|FPEM_Write);
   check(item.mEvents == 0, what + ": delivery is deferred");
   for (int attempt = 0; attempt < 3 && item.mEvents == 0; attempt++)
   {
      group->waitAndProcess(0);
   }
   check(item.mEvents > 0 && (item.mMask & FPEM_Error) != 0, what);
   group->delPollItem(handle);
   ::close(fd);
}

// A hangup must allow the last bytes to be read before EOF, rather than
// become a fatal error that makes Connection discard those bytes.
static void
reportsHangup(const string& impl)
{
   const string what = impl + ": hangup preserves unread data";
   int pair[2];
   if (::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) < 0)
   {
      cerr << "skip " << what << " (socketpair() failed)" << endl;
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   FdPollItemHandle handle = group->addPollItem(pair[0], FPEM_Read, &item);
   const char payload[] = "pending data";
   const ssize_t sent = ::send(pair[1], payload, sizeof(payload), 0);
   ::close(pair[1]);
   group->waitAndProcess(100);
   check(sent == static_cast<ssize_t>(sizeof(payload)) && item.mEvents > 0 && (item.mMask & FPEM_Read) != 0, what);
   check((item.mMask & FPEM_Error) == 0, what + ": HUP is not a fatal error");
   char received[sizeof(payload)];
   const ssize_t bytes = ::recv(pair[0], received, sizeof(received), MSG_DONTWAIT);
   check(bytes == static_cast<ssize_t>(sizeof(payload)) && memcmp(received, payload, sizeof(payload)) == 0,
         what + ": final bytes");
   check(::recv(pair[0], received, sizeof(received), MSG_DONTWAIT) == 0, what + ": EOF");
   group->delPollItem(handle);
   ::close(pair[0]);
}

// epoll refuses regular files and kqueue /dev/null; that must reach the item
// as an error instead of taking the process down.
static void
reportsFailedAddAsError(const string& impl)
{
   const string what = impl + ": addPollItem() of a refused descriptor is reported as an error";
   FailingFd file(impl);
   if (!file.valid())
   {
      cerr << "skip " << what << " (no refused descriptor)" << endl;
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(file.fd(), FPEM_Read, &item);
   group->waitAndProcess(0);
   check(item.mEvents > 0 && (item.mMask & FPEM_Error) != 0, what);
   group->delPollItem(handle);
}

enum FatalCase { FatalAdd, FatalModify, FatalDelete, FatalLiveDuplicate, FatalModifyReused };

// Items added without addPollItemNotifyOnFailure() keep the fail-fast
// behavior, and so does adding a descriptor another live item still holds.
static void
retainsFatalControlFailures(const string& impl, FatalCase fatalCase)
{
   const char* names[] = { ": failed ADD without opt-in remains fatal",
                           ": failed MOD without opt-in remains fatal",
                           ": failed DEL without opt-in remains fatal",
                           ": adding a descriptor owned by a live item remains fatal",
                           ": MOD of a reused descriptor without opt-in remains fatal" };
   const string what = impl + names[fatalCase];
   const pid_t child = ::fork();
   if(child == 0)
   {
      const rlimit noCore = {0, 0};
      ::setrlimit(RLIMIT_CORE, &noCore);
      unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
      RecordingItem item;
      RecordingItem other;
      if(fatalCase == FatalAdd)
      {
         FailingFd file(impl);
         if(!file.valid()) ::_exit(2);
         group->addPollItem(file.fd(), FPEM_Read, &item);
      }
      else
      {
         const Socket fd = boundUdpSocket();
         if(fd == INVALID_SOCKET) ::_exit(2);
         if(fatalCase == FatalLiveDuplicate)
         {
            group->addPollItemNotifyOnFailure(fd, FPEM_Read, &item);
            group->addPollItemNotifyOnFailure(fd, FPEM_Read, &other);
         }
         else
         {
            const FdPollItemHandle handle = group->addPollItem(fd, FPEM_Read, &item);
            if(fatalCase == FatalModifyReused)
            {
               if(!reuseDescriptor(fd)) ::_exit(2);
            }
            else
            {
               ::close(fd);
            }
            if(fatalCase == FatalModify || fatalCase == FatalModifyReused)
            {
               group->modPollItem(handle, FPEM_Read|FPEM_Write);
            }
            else
            {
               group->delPollItem(handle);
            }
         }
      }
      ::_exit(0);
   }
   if(child < 0)
   {
      check(false, what + " (fork() failed)");
      return;
   }
   int status = 0;
   pid_t waited;
   do
   {
      waited = ::waitpid(child, &status, 0);
   } while(waited < 0 && errno == EINTR);
   check(waited == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT, what);
}

// Whether a select() over buildFdSet() would return at once
static bool
selectReady(FdPollGrp& group)
{
   FdSet fdset;
   group.buildFdSet(fdset);
   fdset.selectMilliSeconds(0);
   return fdset.readyToRead(group.getEPollFd());
}

// A select()-driven loop sees only the epoll or kqueue fd: a queued error must make
// it readable, and stop doing so once the error is delivered or cancelled.
static void
wakesSelectForQueuedErrors(const string& impl)
{
   FailingFd file(impl);
   if(!file.valid())
   {
      check(false, impl + ": create descriptor for select wakeup test");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   check(!selectReady(*group), impl + ": idle group is not readable");

   RecordingItem item;
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(file.fd(), FPEM_Read, &item);
   check(selectReady(*group), impl + ": a queued error makes the group fd readable");
   FdSet fdset;
   group->buildFdSet(fdset);
   fdset.selectMilliSeconds(0);
   group->processFdSet(fdset);
   check(item.mEvents == 1 && (item.mMask & FPEM_Error) != 0,
         impl + ": processFdSet() delivers the queued error");
   check(!selectReady(*group), impl + ": a delivered error no longer wakes select()");
   group->delPollItem(handle);

   handle = group->addPollItemNotifyOnFailure(file.fd(), FPEM_Read, &item);
   group->delPollItem(handle);
   check(!selectReady(*group), impl + ": a cancelled error no longer wakes select()");
   group->waitAndProcess(0);
   check(item.mEvents == 1, impl + ": a cancelled error is not delivered");
}

class BoundedWritableItem : public RecordingItem
{
   public:
      BoundedWritableItem(FdPollGrp& group, Socket fd, bool edge)
         : mGroup(group), mFd(fd),
           mHandle(group.addPollItem(fd, FPEM_Write | (edge ? FPEM_Edge : 0), this))
      {
      }

      ~BoundedWritableItem() override
      {
         mGroup.delPollItem(mHandle);
         ::close(mFd);
      }

      void processPollEvent(FdPollEventMask mask) override
      {
         RecordingItem::processPollEvent(mask);
         // Let the old unbounded loop finish, so this test fails instead of hanging.
         if(mEvents >= 2)
         {
            mGroup.modPollItem(mHandle, FPEM_Read);
         }
      }

   private:
      FdPollGrp& mGroup;
      Socket mFd;
      FdPollItemHandle mHandle;
};

static void
dispatchesReadyDescriptorsFairly(const string& impl, bool edge)
{
   const string what = impl + (edge ? " ET: ready descriptors span multiple waits" :
                                      " LT: continuously ready descriptors yield to the caller");
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   vector<unique_ptr<BoundedWritableItem>> items;
   // One more descriptor than a single wait dispatches
   const unsigned count = FdPollGrp::EpollMaxEventsPerWait + 1;
   items.reserve(count);
   for(unsigned i = 0; i < count; ++i)
   {
      const Socket fd = boundUdpSocket();
      if(fd == INVALID_SOCKET)
      {
         check(false, what + " (socket creation failed)");
         return;
      }
      items.emplace_back(new BoundedWritableItem(*group, fd, edge));
   }

   group->waitAndProcess(0);
   unsigned callbacks = 0;
   bool noErrors = true;
   for(const auto& item : items)
   {
      callbacks += item->mEvents;
      noErrors = noErrors && (item->mMask & FPEM_Error) == 0;
   }
   check(noErrors && callbacks > 0 && callbacks < count, what + ": bounded dispatch per call");

   for(unsigned i = 0; i < 3; ++i)
   {
      group->waitAndProcess(0);
   }
   unsigned serviced = 0;
   for(const auto& item : items)
   {
      serviced += (item->mMask & FPEM_Write) != 0;
   }
   check(serviced == count, what + ": every descriptor is serviced");
}

class RetryingErrorItem : public RecordingItem
{
   public:
      explicit RetryingErrorItem(FdPollGrp& group) : mGroup(group), mHandle(nullptr) {}

      void processPollEvent(FdPollEventMask mask) override
      {
         RecordingItem::processPollEvent(mask);
         mGroup.modPollItem(mHandle, FPEM_Read);
      }

      FdPollGrp& mGroup;
      FdPollItemHandle mHandle;
};

static void
defersErrorsQueuedByCallbacks(const string& impl)
{
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem ready;
   const Socket readyFd = boundUdpSocket();
   const FdPollItemHandle readyHandle = group->addPollItem(readyFd, FPEM_Write, &ready);
   RetryingErrorItem failed(*group);
   const Socket failedFd = boundUdpSocket();
   failed.mHandle = group->addPollItemNotifyOnFailure(failedFd, FPEM_Read, &failed);
   ::close(failedFd);
   group->modPollItem(failed.mHandle, FPEM_Read);

   FdSet fdset;
   group->buildFdSet(fdset);
   fdset.selectMilliSeconds(0);
   group->processFdSet(fdset);
   check(failed.mEvents == 1 && (failed.mMask & FPEM_Error) != 0 && ready.mEvents == 1,
         impl + ": processFdSet() defers errors queued by an error callback");

   // The error queued by the callback must wake the next select() too.
   // Stop the writable socket from making the group fd readable instead.
   group->modPollItem(readyHandle, FPEM_Read);
   check(selectReady(*group), impl + ": an error queued by a callback keeps the group fd readable");
   FdSet next;
   group->buildFdSet(next);
   next.selectMilliSeconds(0);
   group->processFdSet(next);
   check(failed.mEvents == 2, impl + ": the next processFdSet() delivers the newly queued error");
   group->waitAndProcess(0);
   check(failed.mEvents == 3, impl + ": so does the next wait");
   group->delPollItem(failed.mHandle);
   group->delPollItem(readyHandle);
   ::close(readyFd);
}

class ReplacingErrorItem : public RecordingItem
{
   public:
      ReplacingErrorItem(FdPollGrp& group, int fd, FdPollItemHandle& handle,
                         RecordingItem& replacement)
         : mGroup(group), mFd(fd), mHandle(handle), mReplacement(replacement) {}

      void processPollEvent(FdPollEventMask mask) override
      {
         RecordingItem::processPollEvent(mask);
         mGroup.delPollItem(mHandle);
         mHandle = mGroup.addPollItemNotifyOnFailure(mFd, FPEM_Read, &mReplacement);
         // Repeated failures must not duplicate the newly queued callback.
         mGroup.modPollItem(mHandle, FPEM_Read);
         mGroup.modPollItem(mHandle, FPEM_Write);
      }

   private:
      FdPollGrp& mGroup;
      int mFd;
      FdPollItemHandle& mHandle;
      RecordingItem& mReplacement;
};

static void
defersErrorsAfterRegistrationReuse(const string& impl)
{
   FailingFd first(impl);
   FailingFd second(impl);
   if(!first.valid() || !second.valid())
   {
      check(false, impl + ": create descriptors for registration reuse test");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem original;
   RecordingItem replacement;
   const int fd = second.fd();

   // Leave an obsolete error before the trigger's entry. The latest error
   // for this fd must retain its position after the trigger, not replace it.
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(fd, FPEM_Read, &original);
   group->delPollItem(handle);
   ReplacingErrorItem trigger(*group, fd, handle, replacement);
   const FdPollItemHandle triggerHandle =
      group->addPollItemNotifyOnFailure(first.fd(), FPEM_Read, &trigger);
   handle = group->addPollItemNotifyOnFailure(fd, FPEM_Read, &original);

   group->waitAndProcess(0);
   check(trigger.mEvents == 1 && original.mEvents == 0 && replacement.mEvents == 0,
         impl + ": callback fd reuse cancels old errors and defers the replacement's failure");
   group->waitAndProcess(0);
   check(replacement.mEvents == 1 && (replacement.mMask & FPEM_Error) != 0,
         impl + ": repeated ctl failures deliver one error on the next wait");
   group->waitAndProcess(0);
   check(replacement.mEvents == 1, impl + ": no duplicate error remains after delivery");

   group->modPollItem(handle, FPEM_Read);
   group->delPollItem(handle);
   group->delPollItem(triggerHandle);
   group->waitAndProcess(0);
   check(replacement.mEvents == 1, impl + ": removal cancels an undelivered error");
   check(!selectReady(*group), impl + ": no wakeup remains after cancellation");
}

// A UDP socket bound to loopback with one datagram waiting: readable and
// writable at once. The datagram is not readable the moment sendto()
// returns, so wait for it.
static Socket
readableWritableSocket()
{
   const Socket fd = boundUdpSocket();
   if (fd == INVALID_SOCKET)
   {
      return fd;
   }
   sockaddr_in addr;
   socklen_t len = sizeof(addr);
   if (::getsockname(fd, (sockaddr*)&addr, &len) < 0 ||
       ::sendto(fd, "x", 1, 0, (sockaddr*)&addr, len) != 1)
   {
      ::close(fd);
      return INVALID_SOCKET;
   }
   pollfd waitRead;
   waitRead.fd = fd;
   waitRead.events = POLLIN;
   waitRead.revents = 0;
   if (::poll(&waitRead, 1, 1000) != 1 || (waitRead.revents & POLLIN) == 0)
   {
      ::close(fd);
      return INVALID_SOCKET;
   }
   return fd;
}

class SelfDeletingItem : public RecordingItem
{
   public:
      SelfDeletingItem() : mGroup(NULL), mHandle(NULL) {}

      void processPollEvent(FdPollEventMask mask) override
      {
         RecordingItem::processPollEvent(mask);
         if (mEvents == 1)
         {
            mGroup->delPollItem(mHandle);
         }
      }

      FdPollGrp* mGroup;
      FdPollItemHandle mHandle;
};

// A readiness batch can hold two events for one descriptor (kqueue reports
// read and write separately); the second must not reach a deleted item.
static void
deletedItemGetsNoMoreEvents(const string& impl)
{
   const string what = impl + ": an item deleted by its callback gets no more events";
   const Socket fd = readableWritableSocket();
   if (fd == INVALID_SOCKET)
   {
      check(false, what + " (socket setup failed)");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   SelfDeletingItem item;
   item.mGroup = group.get();
   item.mHandle = group->addPollItem(fd, FPEM_Read | FPEM_Write, &item);
   group->waitAndProcess(100);
   check(item.mEvents == 1, what);
   ::close(fd);
}

class InterestDroppingItem : public FdPollItemIf
{
   public:
      InterestDroppingItem() : mGroup(NULL), mHandle(NULL), mDropped(0) {}

      void processPollEvent(FdPollEventMask mask) override
      {
         if (mMasks.empty())
         {
            // keep only the interest that was delivered, whichever came first
            const FdPollEventMask kept = (mask & FPEM_Read) ? FPEM_Read : FPEM_Write;
            mDropped = (kept == FPEM_Read) ? FPEM_Write : FPEM_Read;
            mGroup->modPollItem(mHandle, kept);
         }
         mMasks.push_back(mask);
      }

      FdPollGrp* mGroup;
      FdPollItemHandle mHandle;
      FdPollEventMask mDropped;
      vector<FdPollEventMask> mMasks;
};

// An event of a batch for an interest the item dropped in an earlier
// callback must not be delivered, whichever of the two events came first.
static void
droppedInterestIsNotDelivered(const string& impl)
{
   const string what = impl + ": an event for a dropped interest is not delivered";
   const Socket fd = readableWritableSocket();
   if (fd == INVALID_SOCKET)
   {
      check(false, what + " (socket setup failed)");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   InterestDroppingItem item;
   item.mGroup = group.get();
   item.mHandle = group->addPollItem(fd, FPEM_Read | FPEM_Write, &item);
   group->waitAndProcess(100);
   bool droppedDelivered = false;
   for (size_t i = 1; i < item.mMasks.size(); ++i)
   {
      droppedDelivered = droppedDelivered || (item.mMasks[i] & item.mDropped) != 0;
   }
   check(!item.mMasks.empty() && !droppedDelivered, what);
   group->delPollItem(item.mHandle);
   ::close(fd);
}

// An interest that is dropped must leave the kernel: nothing is delivered
// for it afterwards, and a select() loop on the group fd is not woken by it.
static void
droppedInterestLeavesTheKernel(const string& impl)
{
   const string what = impl + ": a dropped interest is removed, not only ignored";
   const Socket fd = boundUdpSocket();     // writable, nothing to read
   if (fd == INVALID_SOCKET)
   {
      check(false, what + " (socket setup failed)");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   FdPollItemHandle handle = group->addPollItem(fd, FPEM_Read | FPEM_Write, &item);
   group->waitAndProcess(100);
   check((item.mMask & FPEM_Write) != 0, what + ": Write is delivered first");
   group->modPollItem(handle, FPEM_Read);
   if (impl == "epoll" || impl == "kqueue")
   {
      check(!selectReady(*group), what + ": the group fd is not readable");
   }
   const int before = item.mEvents;
   const bool did = group->waitAndProcess(50);
   check(!did && item.mEvents == before, what + ": nothing is delivered");
   group->delPollItem(handle);
   ::close(fd);
}

class CrossReplacingItem : public RecordingItem
{
   public:
      struct Shared
      {
         Shared() : mFired(false), mReplacementHandle(NULL) {}
         bool mFired;
         FdPollItemHandle mReplacementHandle;
      };

      CrossReplacingItem(FdPollGrp& group, Socket fd, Shared& shared, RecordingItem& replacement)
         : mGroup(group), mFd(fd), mShared(shared), mReplacement(replacement),
           mOther(NULL), mDeleted(false),
           mHandle(group.addPollItem(fd, FPEM_Read, this))
      {
      }

      void processPollEvent(FdPollEventMask mask) override
      {
         RecordingItem::processPollEvent(mask);
         if (!mShared.mFired)
         {
            // delete the other item and give its descriptor to a new one
            mShared.mFired = true;
            mGroup.delPollItem(mOther->mHandle);
            mOther->mDeleted = true;
            mShared.mReplacementHandle = mGroup.addPollItem(mOther->mFd, FPEM_Read, &mReplacement);
         }
      }

      FdPollGrp& mGroup;
      Socket mFd;
      Shared& mShared;
      RecordingItem& mReplacement;
      CrossReplacingItem* mOther;
      bool mDeleted;
      FdPollItemHandle mHandle;
};

// Two items on two readable sockets: the callback that runs first deletes
// the other item and adds a new one for the same (still open) descriptor.
// The new item must not get the event of the batch that was meant for the
// deleted one.
static void
replacedDescriptorGetsNoStaleEvent(const string& impl)
{
   const string what = impl + ": a deleted and re-added descriptor gets no stale event";
   const Socket fdA = readableWritableSocket();
   const Socket fdB = readableWritableSocket();
   if (fdA == INVALID_SOCKET || fdB == INVALID_SOCKET)
   {
      check(false, what + " (socket setup failed)");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   CrossReplacingItem::Shared shared;
   RecordingItem replacement;
   CrossReplacingItem itemA(*group, fdA, shared, replacement);
   CrossReplacingItem itemB(*group, fdB, shared, replacement);
   itemA.mOther = &itemB;
   itemB.mOther = &itemA;
   group->waitAndProcess(100);
   check(shared.mFired && itemA.mEvents + itemB.mEvents == 1, what + ": the deleted item is not called");
   check(replacement.mEvents == 0, what);
   if (!itemA.mDeleted)
   {
      group->delPollItem(itemA.mHandle);
   }
   if (!itemB.mDeleted)
   {
      group->delPollItem(itemB.mHandle);
   }
   if (shared.mReplacementHandle != NULL)
   {
      group->delPollItem(shared.mReplacementHandle);
   }
   ::close(fdA);
   ::close(fdB);
}

class ReadingItem : public FdPollItemIf
{
   public:
      ReadingItem(Socket fd) : mFd(fd), mFirstMask(0), mBytes(0), mFirstBytes(-2),
                               mFailed(false), mErrorMask(false), mCallbacks(0) {}

      void processPollEvent(FdPollEventMask mask) override
      {
         // one recv() per callback, as Connection does
         char buffer[64];
         const ssize_t got = ::recv(mFd, buffer, sizeof(buffer), MSG_DONTWAIT);
         if (mCallbacks++ == 0)
         {
            mFirstMask = mask;
            mFirstBytes = got;
         }
         if (got > 0)
         {
            mBytes += (int)got;
         }
         else if (got == 0 || (got < 0 && errno != EAGAIN))
         {
            mFailed = true;
         }
         if (mask & FPEM_Error)
         {
            mErrorMask = true;
            mFailed = true;
         }
      }

      Socket mFd;
      FdPollEventMask mFirstMask;
      int mBytes;
      ssize_t mFirstBytes;
      bool mFailed;
      bool mErrorMask;
      int mCallbacks;
};

// A connected TCP pair on loopback: *local is the end the group watches,
// *peer is the other end.
static bool
tcpLoopbackPair(Socket* local, Socket* peer)
{
   const Socket listener = ::socket(AF_INET, SOCK_STREAM, 0);
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   socklen_t len = sizeof(addr);
   if (listener == INVALID_SOCKET ||
       ::bind(listener, (sockaddr*)&addr, sizeof(addr)) < 0 ||
       ::getsockname(listener, (sockaddr*)&addr, &len) < 0 ||
       ::listen(listener, 1) < 0)
   {
      if (listener != INVALID_SOCKET)
      {
         ::close(listener);
      }
      return false;
   }
   *peer = ::socket(AF_INET, SOCK_STREAM, 0);
   if (*peer == INVALID_SOCKET || ::connect(*peer, (sockaddr*)&addr, sizeof(addr)) < 0)
   {
      if (*peer != INVALID_SOCKET)
      {
         ::close(*peer);
      }
      ::close(listener);
      return false;
   }
   *local = ::accept(listener, NULL, NULL);
   ::close(listener);
   if (*local == INVALID_SOCKET)
   {
      ::close(*peer);
      return false;
   }
   return true;
}

// A peer that sends data and then resets the connection (RST): the data
// must be read before the failure is reported, or Connection drops a SIP
// response it was sent. poll() and select() give Read first; kqueue must
// too, although it knows of the reset at once. epoll is not covered: it
// reports the error at once, with the data still unread.
static void
readsDataBeforeReset(const string& impl, bool withWrite)
{
   const string what = impl + (withWrite ? ": data before a reset is read first (Read|Write)" :
                                           ": data before a reset is read first (Read)");
   Socket local = INVALID_SOCKET;
   Socket peer = INVALID_SOCKET;
   if (!tcpLoopbackPair(&local, &peer))
   {
      cerr << "skip " << what << " (no TCP pair)" << endl;
      return;
   }
   const linger reset = { 1, 0 };
   const bool sent = ::send(peer, "12345", 5, 0) == 5 &&
                     ::setsockopt(peer, SOL_SOCKET, SO_LINGER, &reset, sizeof(reset)) == 0;
   ::close(peer);      // sends the RST
   // Wait for the data, then give the RST time to arrive
   pollfd waitRead;
   waitRead.fd = local;
   waitRead.events = POLLIN;
   waitRead.revents = 0;
   const bool readable = ::poll(&waitRead, 1, 1000) == 1;
   ::poll(NULL, 0, 50);
   if (!sent || !readable)
   {
      check(false, what + " (setup failed)");
      ::close(local);
      return;
   }

   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   ReadingItem item(local);
   FdPollItemHandle handle = group->addPollItem(local, FPEM_Read | (withWrite ? FPEM_Write : 0), &item);
   group->waitAndProcess(100);
   check(item.mCallbacks > 0 && (item.mFirstMask & FPEM_Read) != 0 && (item.mFirstMask & FPEM_Error) == 0,
         what + ": the first callback is Read without Error");
   check(item.mFirstBytes == 5, what + ": recv() returns the data");
   for (int i = 0; i < 5 && !item.mFailed; ++i)
   {
      group->waitAndProcess(100);
   }
   check(item.mFailed, what + ": the failure is seen afterwards");
   group->delPollItem(handle);
   ::close(local);
}

// A refused TCP connect must reach the item as an error (both groups that
// report it, epoll and kqueue, flag it on the socket itself), once per wait
// although kqueue reports it on the read and on the write filter. The error
// callback gets Read and Write too, whatever the item registered.
static void
reportsRefusedConnect(const string& impl, FdPollEventMask registered)
{
   const string what = impl + ": a refused connect is reported as an error" +
      (registered == FPEM_Write ? " (Write only)" : "");
   const Socket listener = ::socket(AF_INET, SOCK_STREAM, 0);
   sockaddr_in addr;
   memset(&addr, 0, sizeof(addr));
   addr.sin_family = AF_INET;
   addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   socklen_t len = sizeof(addr);
   if (listener == INVALID_SOCKET ||
       ::bind(listener, (sockaddr*)&addr, sizeof(addr)) < 0 ||
       ::getsockname(listener, (sockaddr*)&addr, &len) < 0)
   {
      cerr << "skip " << what << " (no free port)" << endl;
      if (listener != INVALID_SOCKET)
      {
         ::close(listener);
      }
      return;
   }
   ::close(listener);   // nothing listens on the port any more

   const Socket fd = ::socket(AF_INET, SOCK_STREAM, 0);
   ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
   if (::connect(fd, (sockaddr*)&addr, sizeof(addr)) == 0 || errno != EINPROGRESS)
   {
      cerr << "skip " << what << " (connect() did not stay in progress)" << endl;
      ::close(fd);
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   FdPollItemHandle handle = group->addPollItemNotifyOnFailure(fd, registered, &item);
   int callbacksOfErrorWait = 0;
   for (int i = 0; i < 5 && (item.mMask & FPEM_Error) == 0; ++i)
   {
      const int before = item.mEvents;
      group->waitAndProcess(100);
      callbacksOfErrorWait = item.mEvents - before;
   }
   check((item.mMask & FPEM_Error) != 0, what);
   check(callbacksOfErrorWait == 1, what + ": one callback in the wait that reports it");
   const FdPollEventMask all = FPEM_Error|FPEM_Read|FPEM_Write;
   check((item.mMask & all) == all, what + ": the error comes with Read and Write");
   group->delPollItem(handle);
   ::close(fd);
}

// A select()-driven loop sees only the group's own descriptor; it must
// become readable for a ready item and deliver its events.
static void
servesSelectLoop(const string& impl)
{
   const string what = impl + ": buildFdSet() and processFdSet() serve a select() loop";
   const Socket fd = boundUdpSocket();
   if (fd == INVALID_SOCKET)
   {
      check(false, what + " (socket setup failed)");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem item;
   FdPollItemHandle handle = group->addPollItem(fd, FPEM_Write, &item);
   FdSet fdset;
   group->buildFdSet(fdset);
   fdset.selectMilliSeconds(100);
   group->processFdSet(fdset);
   check((item.mMask & FPEM_Write) != 0, what);
   group->delPollItem(handle);
   ::close(fd);
}

// Waits until the item has been given {mask}, for at most two seconds
static bool
waitsForEvent(FdPollGrp& group, RecordingItem& item, FdPollEventMask mask)
{
   for (int attempt = 0; attempt < 20 && (item.mMask & mask) == 0; attempt++)
   {
      group.waitAndProcess(100);
   }
   return (item.mMask & mask) != 0;
}

// A fork() child that goes on using a group of its parent. The kqueue group
// re-creates its kqueue (not inherited) and must not close the descriptor
// number, which the child may use for something else; poll and fdset keep no
// kernel state. Not epoll: its instance is shared with the parent, so the
// child's changes would act on the parent's registrations.
static void
worksInForkedChild(const string& impl)
{
   const string what = impl + ": a group keeps working in a fork() child";
   const bool isKqueue = (impl == "kqueue");
   int pairA[2];
   if (::socketpair(AF_UNIX, SOCK_DGRAM, 0, pairA) < 0)
   {
      check(false, what + " (socketpair() failed)");
      return;
   }
   unique_ptr<FdPollGrp> group(FdPollGrp::create(impl.c_str()));
   RecordingItem itemA;
   FdPollItemHandle handleA = group->addPollItem(pairA[0], FPEM_Read, &itemA);
   // The kqueue group queues an error for this one, delivered by a later wait
   FailingFd refused(impl);
   RecordingItem failing;
   FdPollItemHandle handleFailing = NULL;
   if (isKqueue)
   {
      handleFailing = group->addPollItemNotifyOnFailure(refused.fd(), FPEM_Read, &failing);
   }
   const int oldNumber = group->getEPollFd();

   if (isKqueue)
   {
      // A child that never calls the group: destroying it must not close the
      // number, which is not the parent's kqueue there and may be in use
      const pid_t idle = ::fork();
      if (idle == 0)
      {
         const rlimit noCore = {0, 0};
         ::setrlimit(RLIMIT_CORE, &noCore);
         const Socket other = boundUdpSocket();
         if (other == INVALID_SOCKET) ::_exit(2);
         if (other != oldNumber)
         {
            if (::dup2(other, oldNumber) != oldNumber) ::_exit(3);
            ::close(other);
         }
         group.reset();
         ::_exit(::fcntl(oldNumber, F_GETFD) == -1 ? 14 : 0);
      }
      if (idle < 0)
      {
         check(false, what + " (fork() failed)");
         return;
      }
      int idleStatus = 0;
      pid_t idleWaited;
      do
      {
         idleWaited = ::waitpid(idle, &idleStatus, 0);
      } while (idleWaited < 0 && errno == EINTR);
      const int idleCode = (idleWaited == idle && WIFEXITED(idleStatus)) ? WEXITSTATUS(idleStatus) : -1;
      check(idleCode == 0, what + ": an idle child does not close the parent's number, exit code " + to_string(idleCode));
   }

   const pid_t child = ::fork();
   if (child == 0)
   {
      const rlimit noCore = {0, 0};
      ::setrlimit(RLIMIT_CORE, &noCore);
      if (isKqueue)
      {
         // The kqueue number is closed in the child: take it for another use
         const Socket other = boundUdpSocket();
         if (other == INVALID_SOCKET) ::_exit(2);
         if (other != oldNumber)
         {
            if (::dup2(other, oldNumber) != oldNumber) ::_exit(3);
            ::close(other);
         }
         if (!selectReady(*group)) ::_exit(10);
         group->waitAndProcess(0);
         if (failing.mEvents == 0 || (failing.mMask & FPEM_Error) == 0) ::_exit(11);
         group->delPollItem(handleFailing);
      }
      char byte = 'a';
      char received;
      if (::send(pairA[1], &byte, 1, 0) != 1) ::_exit(4);
      if (!waitsForEvent(*group, itemA, FPEM_Read)) ::_exit(12);
      if (::recv(pairA[0], &received, 1, MSG_DONTWAIT) != 1) ::_exit(5);

      int pairB[2];
      if (::socketpair(AF_UNIX, SOCK_DGRAM, 0, pairB) < 0) ::_exit(6);
      RecordingItem itemB;
      FdPollItemHandle handleB = group->addPollItem(pairB[0], FPEM_Read, &itemB);
      if (::send(pairB[1], &byte, 1, 0) != 1) ::_exit(7);
      if (!waitsForEvent(*group, itemB, FPEM_Read)) ::_exit(13);

      group->delPollItem(handleB);
      group->delPollItem(handleA);
      group.reset();
      if (isKqueue && ::fcntl(oldNumber, F_GETFD) == -1) ::_exit(14);
      ::_exit(0);
   }
   if (child < 0)
   {
      check(false, what + " (fork() failed)");
      return;
   }
   int status = 0;
   pid_t waited;
   do
   {
      waited = ::waitpid(child, &status, 0);
   } while (waited < 0 && errno == EINTR);
   const int code = (waited == child && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
   check(code == 0, what + ": child exit code " + to_string(code));

   // The parent's group is not affected by the child
   itemA.mMask = 0;
   char byte = 'p';
   check(::send(pairA[1], &byte, 1, 0) == 1 && waitsForEvent(*group, itemA, FPEM_Read),
         what + ": the parent's group still works");
   if (isKqueue)
   {
      group->waitAndProcess(0);
      check(failing.mEvents > 0 && (failing.mMask & FPEM_Error) != 0,
            what + ": the parent still gets its queued error");
      group->delPollItem(handleFailing);
   }
   group->delPollItem(handleA);
   ::close(pairA[0]);
   ::close(pairA[1]);
}

#endif

int
main()
{
   Log::initialize(Log::Cout, Log::None, Data::Empty);
   initNetwork();

#ifdef WIN32
   cerr << "skip: these checks need POSIX descriptors" << endl;
#else
   // getImplList() is "event|epoll|fdset|..."; "event" is an alias for the first
   const string impls(FdPollGrp::getImplList());
   bool havePoll = false;
   for (size_t start = 0; start < impls.size(); )
   {
      size_t end = impls.find('|', start);
      if (end == string::npos)
      {
         end = impls.size();
      }
      const string impl = impls.substr(start, end - start);
      start = end + 1;
      if (impl == "event")
      {
         continue;
      }
      havePoll = havePoll || impl == "poll";
      modifiesDescriptorZero(impl);
      if (impl != "epoll")
      {
         worksInForkedChild(impl);
      }
      deletesClosedSocket(impl);
      deletedItemGetsNoMoreEvents(impl);
      droppedInterestIsNotDelivered(impl);
      droppedInterestLeavesTheKernel(impl);
      // the poll group (tried) hands the new item the old item's event
      if (impl == "epoll" || impl == "kqueue")
      {
         replacedDescriptorGetsNoStaleEvent(impl);
      }
      // epoll reports a reset at once, with the data unread, and so does poll()
      // on Linux (POLLERR with POLLIN); macOS poll() passes but is not pinned here
      if (impl == "kqueue" || impl == "fdset")
      {
         readsDataBeforeReset(impl, true);
         readsDataBeforeReset(impl, false);
      }
      // select() fails outright on a closed descriptor, and has no hangup
      if (impl == "epoll" || impl == "poll" || impl == "kqueue")
      {
         reportsFailedModifyAsError(impl);
         reportsHangup(impl);
      }
      if (impl == "epoll" || impl == "kqueue")
      {
         reportsFailedAddAsError(impl);
         modifyDetectsReusedDescriptor(impl);
         retainsFatalControlFailures(impl, FatalAdd);
         retainsFatalControlFailures(impl, FatalModify);
         retainsFatalControlFailures(impl, FatalDelete);
         retainsFatalControlFailures(impl, FatalModifyReused);
         retainsFatalControlFailures(impl, FatalLiveDuplicate);
         wakesSelectForQueuedErrors(impl);
         dispatchesReadyDescriptorsFairly(impl, false);
         // kqueue ignores FPEM_Edge: it is always level-triggered
         if (impl == "epoll")
         {
            dispatchesReadyDescriptorsFairly(impl, true);
         }
         defersErrorsQueuedByCallbacks(impl);
         defersErrorsAfterRegistrationReuse(impl);
         reportsRefusedConnect(impl, FPEM_Read|FPEM_Write);
         reportsRefusedConnect(impl, FPEM_Write);
         servesSelectLoop(impl);
      }
   }

#ifdef __APPLE__
   // Apple has no epoll: the kqueue group is the default there
   check(impls.find("kqueue") != string::npos, "kqueue: in getImplList() on Apple");
   {
      unique_ptr<FdPollGrp> group(FdPollGrp::create());
      check(string(group->getImplName()) == "kqueue", "kqueue: the default group on Apple");
   }
#endif

   if (havePoll)
   {
      reportsClosedSocketAsError();
   }
   else
   {
      cerr << "skip poll: not in this build" << endl;
   }
#endif

   cerr << (failures == 0 ? "PASS" : "FAILED") << endl;

   return failures == 0 ? 0 : 1;
}


/* ====================================================================

 Copyright (c) 2026, SIP Spectrum, Inc. http://www.sipspectrum.com
 All rights reserved.

 Redistribution and use in source and binary forms, with or without
 modification, are permitted provided that the following conditions are
 met:

 1. Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.

 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

 3. Neither the name of Plantronics nor the names of its contributors
    may be used to endorse or promote products derived from this
    software without specific prior written permission.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

 ==================================================================== */