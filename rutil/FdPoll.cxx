#include "rutil/ResipAssert.h"
#include <string.h>

#include "rutil/FdPoll.hxx"
#include "rutil/Logger.hxx"
#include "rutil/BaseException.hxx"

#include <vector>

#ifdef RESIP_POLL_IMPL_EPOLL
#  include <stdint.h>
#  include <sys/epoll.h>
#  include <sys/eventfd.h>
#  include <sys/ioctl.h>
#  include <unistd.h>
#endif
#if defined(RESIP_POLL_IMPL_POLL) && !defined(WIN32)
#  include <poll.h>
#  include <sys/ioctl.h>
#endif
#ifdef RESIP_POLL_IMPL_KQUEUE
#  include <stdint.h>
#  include <sys/types.h>
#  include <sys/event.h>
#  include <sys/ioctl.h>
#  include <sys/time.h>
#  include <unistd.h>
#endif

using namespace resip;
#define RESIPROCATE_SUBSYSTEM Subsystem::SIP

#if defined(RESIP_POLL_IMPL_EPOLL) || defined(RESIP_POLL_IMPL_POLL) || defined(RESIP_POLL_IMPL_KQUEUE)
// True if fd has received data that nobody has read yet.
// A peer that sends data and then resets the connection (RST) makes the
// kernel report the error at once, but the data is still in the socket
// buffer, and recv() returns it before the failure. The groups use this
// to deliver Read before the error: the owner (Connection) drops the
// connection on an error without reading it, and the data would be lost
// (a TLS alert, a final SIP response).
static bool
hasUnreadData(Socket fd)
{
#ifdef WIN32
   u_long unread = 0;
   return ::ioctlsocket(fd, FIONREAD, &unread) == 0 && unread > 0;
#else
   int unread = 0;
   return ::ioctl(fd, FIONREAD, &unread) == 0 && unread > 0;
#endif
}
#endif

/*****************************************************************
 *
 * FdPollItemIf and FdPollItemBase impl
 *
 *****************************************************************/

FdPollItemIf::~FdPollItemIf()
{
}

FdPollItemBase::FdPollItemBase(FdPollGrp *grp, Socket fd, FdPollEventMask mask) :
  mPollGrp(grp), mPollSocket(fd), mPollHandle(0)
{
   if(mPollGrp)
   {
      mPollHandle = mPollGrp->addPollItem(fd, mask, this);
   }
}

FdPollItemBase::~FdPollItemBase()
{
   if(mPollGrp)
   {
      mPollGrp->delPollItem(mPollHandle);
   }
}

/*****************************************************************
 *
 * FdPollGrp
 *
 * Implementation for some of the base class methods.
 * While some of these are epoll-specific, we can (and do) implement
 * them at this level.
 * For now we use delegation for the impl data structures
 * rather than inhieritance. Long term, not sure which will
 * be cleaner.
 *
 *****************************************************************/

FdPollGrp::FdPollGrp()
{
}

FdPollGrp::~FdPollGrp()
{
}

void
FdPollGrp::processItem(FdPollItemIf *item, FdPollEventMask mask)
{
   try
   {
      item->processPollEvent( mask );
   }
   catch(BaseException& e)
   {
           // kill it or something?
       ErrLog(<<"Exception thrown for FdPollItem: " << e);
   }
   item = NULL; // WATCHOUT: item may have been deleted
   /*
    * If FPEM_Error was reported, should really make sure it was deleted
    * or disabled from polling. Otherwise were in stuck in an infinite loop.
    * But difficult to do that checking robustly until we serials the items.
    */
}

int
FdPollGrp::getEPollFd() const
{
   return -1;
}

/*****************************************************************
 *
 * FdPollImplFdSet
 *
 *****************************************************************/

/**
  This is an implemention built around FdSet, which in turn is built
  around select(). As such, it should work on all platforms. The
  number of concurrent fds is limited by your platform's select call.
**/

namespace resip
{

class FdPollItemFdSetInfo
{
   public:
      FdPollItemFdSetInfo()
         : mSocketFd(INVALID_SOCKET), mItemObj(0), mEvMask(0), mNextIdx(-1)
      {
      }

      Socket mSocketFd; // socket
      FdPollItemIf* mItemObj; // callback object
      FdPollEventMask mEvMask; // events the application wants
      size_t mNextIdx;         // next link for live or free list
};

class FdPollImplFdSet : public FdPollGrp
{
   public:
      FdPollImplFdSet();
      ~FdPollImplFdSet();

      virtual const char* getImplName() const { return "fdset"; }
      virtual ImplType getImplType() const { return FdSetImpl; }

      virtual FdPollItemHandle addPollItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item);
      virtual void modPollItem(FdPollItemHandle handle, FdPollEventMask newMask);
      virtual void delPollItem(FdPollItemHandle handle);

      virtual bool waitAndProcess(int ms=0);
      virtual void buildFdSet(FdSet& fdSet);
      virtual bool processFdSet(FdSet& fdset);

   protected:
      void killCache(Socket fd);

      std::vector<FdPollItemFdSetInfo> mItems;

      /*
       * The ItemInfos are stored in a vector (above) that grows as needed.
       * Every Info is in one single-linked list, either the "Live" list
       * or the "Free" list. This is somewhat like using
       * boost::intrusive::slist, except we use indices not pointers
       * since the vector may reallocate and move around.
       */
      size_t mLiveHeadIdx;
      size_t mFreeHeadIdx;

      /*
       * This is temporary cache of poll events. It is a member (and
       * not on stack) for two reasons: (1) simpler memory management,
       * and (2) so delPollItem() can traverse it and clean up.
       */
      FdSet mSelectSet;
};

};      // namespace

// NOTE: shift by one so that idx=0 doesn't have NULL handle
#define IMPL_FDSET_IdxToHandle(idx) ((FdPollItemHandle)( ((char*)0) + ((idx)+1) ))
#define IMPL_FDSET_HandleToIdx(handle) ( ((char*)(handle)) - ((char*)0) - 1)

FdPollImplFdSet::FdPollImplFdSet()
   : mLiveHeadIdx(-1), mFreeHeadIdx(-1)
{
}

FdPollImplFdSet::~FdPollImplFdSet()
{
   unsigned itemIdx;
   for (itemIdx=0; itemIdx < mItems.size(); itemIdx++)
   {
      FdPollItemFdSetInfo& info = mItems[itemIdx];
      if (info.mItemObj)
      {
         CritLog(<<"FdPollItem idx="<<itemIdx
               <<" not deleted prior to destruction");
      }
   }
}

FdPollItemHandle
FdPollImplFdSet::addPollItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item)
{
   // if this isn't true then the linked lists will get messed up
   resip_assert(item);
   resip_assert(fd!=INVALID_SOCKET);

   size_t useIdx;
   if (mFreeHeadIdx != (size_t)-1)
   {
      useIdx = mFreeHeadIdx;
      mFreeHeadIdx = mItems[useIdx].mNextIdx;
   }
   else
   {
      useIdx = mItems.size();
      size_t newsz = 10+useIdx + useIdx/3; // plus 30% margin
      // WATCHOUT: below may trigger re-allocation, invalidating any iters
      // We don't use iters (only indices), but need to watchout for
      // cached pointers
      mItems.resize(newsz);
      // push new items onto the free list
      size_t itemIdx;
      for (itemIdx=useIdx+1; itemIdx < newsz; itemIdx++)
      {
         mItems[itemIdx].mNextIdx = mFreeHeadIdx;
         mFreeHeadIdx = itemIdx;
      }
   }
   FdPollItemFdSetInfo& info = mItems[useIdx];
   info.mItemObj = item;
   info.mSocketFd = fd;
   info.mEvMask = newMask;
   info.mNextIdx = mLiveHeadIdx;
   mLiveHeadIdx = useIdx;

   if(info.mEvMask & FPEM_Read)  mSelectSet.setRead(info.mSocketFd);
   if(info.mEvMask & FPEM_Write) mSelectSet.setWrite(info.mSocketFd);
   if(info.mEvMask & FPEM_Error) mSelectSet.setExcept(info.mSocketFd);

   return IMPL_FDSET_IdxToHandle(useIdx);
}

void
FdPollImplFdSet::modPollItem(const FdPollItemHandle handle, FdPollEventMask newMask)
{
   size_t useIdx = IMPL_FDSET_HandleToIdx(handle);
   resip_assert(useIdx != (size_t)-1 && useIdx < mItems.size());
   FdPollItemFdSetInfo& info = mItems[useIdx];
   resip_assert(info.mSocketFd!=INVALID_SOCKET);
   resip_assert(info.mItemObj);
   info.mEvMask = newMask;

   if(info.mSocketFd != INVALID_SOCKET)
   {
      killCache(info.mSocketFd);
      if(info.mEvMask & FPEM_Read)  mSelectSet.setRead(info.mSocketFd);
      if(info.mEvMask & FPEM_Write) mSelectSet.setWrite(info.mSocketFd);
      if(info.mEvMask & FPEM_Error) mSelectSet.setExcept(info.mSocketFd);
   }
}

void
FdPollImplFdSet::delPollItem(FdPollItemHandle handle)
{
   if(!handle) return;

   size_t useIdx = IMPL_FDSET_HandleToIdx(handle);
   //DebugLog(<<"deleting epoll item fd="<<fd);
   resip_assert(useIdx != (size_t)-1 && useIdx < mItems.size());
   FdPollItemFdSetInfo& info = mItems[useIdx];
   resip_assert(info.mSocketFd!=INVALID_SOCKET);
   resip_assert(info.mItemObj);
   killCache(info.mSocketFd);
   // we don't change the lists here since the select loop might
   // be iterating. Just mark it as dead and gc it later.
   info.mSocketFd = INVALID_SOCKET;
   info.mItemObj = NULL;
   info.mEvMask = 0;
}


/**
    There is a boundary case:
    1. fdA and fdB are added to epoll
    2. events occur on fdA and fdB
    2. waitAndProcess() select and gets events for fdA and fdB
    3. handler for fdA deletes fdB (closing fd)
    5. handler (same or differnt) opens new fd, gets fd as fdB, and adds
       it to us but under different object
    6. cache processes "old" fdB event masks but binds it to the new
       (wrong) object

    For read or write events it would be relatively harmless to
    pass these events to the new object (all objects should be prepared
    to get EAGAIN). But passing an error event could incorrectly kill
    the wrong object.

    To prevent this, we kill the events in the mSelectSet. In POSIX,
    I'm pretty sure this is always safe. In Windows, I don't know what
    happens if the fd isn't already in the FdSet.
**/
void
FdPollImplFdSet::killCache(Socket fd)
{
   mSelectSet.clear(fd);
}

bool
FdPollImplFdSet::waitAndProcess(int ms)
{
   if(ms<0)
   {
      // On Linux, passing a NULL timeout ptr to select() will wait
      // forever, but I don't want to trust that on all platforms.
      // So use 60sec as approximation of "forever".
      // Use 60sec b/c fits in short.
      ms = 60*1000;
   }

   // Create copy; is cheaper than rebuilding from scratch every time.
   FdSet fdset(mSelectSet);

   // Step 2: Select on our built FdSet
   int numReady = fdset.selectMilliSeconds(ms);
   if ( numReady < 0 )
   {
      int err = getErrno();
      if ( err!=EINTR )
      {
         CritLog(<<"select() failed: " <<strError(err));
         resip_assert(0);     // .kw. not sure correct behavior...
      }
      return false;
   }

   if ( numReady==0 )
   {
      return false;     // timer expired
   }

   return processFdSet(fdset);
}

void 
FdPollImplFdSet::buildFdSet(FdSet& fdset)
{
   size_t* prevIdxRef=&mLiveHeadIdx;
   int loopCnt = 0;
   size_t itemIdx;

   // Step 1: build a new FdSet from the Items vector
   while ( (itemIdx = *prevIdxRef) != (size_t)-1 )
   {
      resip_assert( ++loopCnt < 99123123 );
      FdPollItemFdSetInfo& info = mItems[itemIdx];
      if ( info.mItemObj==0 )
      {
         // item was deleted, need to garbage collect
         resip_assert( info.mEvMask==0 );
         // unlink from live list
         *prevIdxRef = info.mNextIdx;
         // link into free list
         info.mNextIdx = mFreeHeadIdx;
         mFreeHeadIdx = itemIdx;
         continue;
      }
      if ( info.mEvMask!=0 )
      {
         resip_assert(info.mSocketFd!=INVALID_SOCKET);
         if(info.mEvMask & FPEM_Read)  fdset.setRead(info.mSocketFd);
         if(info.mEvMask & FPEM_Write) fdset.setWrite(info.mSocketFd);
         if(info.mEvMask & FPEM_Error) fdset.setExcept(info.mSocketFd);
      }
      prevIdxRef = &info.mNextIdx;
   }
}

bool
FdPollImplFdSet::processFdSet(FdSet& fdset)
{
   bool didsomething = false;
   size_t itemIdx;
   size_t* prevIdxRef = &mLiveHeadIdx;
   int loopCnt = 0;

   // Step 3: Invoke callbacks
   // Could take advantage of early via numReady, but book keeping
   // seems tedious especially if items are deleted during walk
   while ( (itemIdx = *prevIdxRef) != (size_t)-1 )
   {
      FdPollItemFdSetInfo& info = mItems[itemIdx];
      resip_assert( ++loopCnt < 99123123 );
      if ( info.mEvMask!=0 && info.mItemObj!=0 )
      {
         FdPollEventMask usrMask = 0;
         resip_assert(info.mSocketFd!=INVALID_SOCKET);
         if(fdset.readyToRead(info.mSocketFd))  usrMask |= FPEM_Read;
         if(fdset.readyToWrite(info.mSocketFd)) usrMask |= FPEM_Write;
         if(fdset.hasException(info.mSocketFd)) usrMask |= FPEM_Error;

         // items's mask may have changed since select occured, so mask it again
         usrMask &= info.mEvMask;
         if ( usrMask )
         {
            processItem(info.mItemObj, usrMask);
            didsomething = true;
         }
      }
      // WATCHOUT: {info} may have moved due to add during processItem()
      // set pointer using index, not {info}
      prevIdxRef = &mItems[itemIdx].mNextIdx;
   }

   return didsomething;
}

// end of ImplFdSet


/*****************************************************************
 *
 * FdPollImplPoll
 *
 *****************************************************************/
#ifdef RESIP_POLL_IMPL_POLL

namespace resip
{

class FdPollItemPollInfo
{
   public:
      FdPollItemPollInfo()
         : mSocketFd(INVALID_SOCKET), mItemObj(0), mFdPollCacheIndex(-1), mSerial(0)
      {
      }

      Socket mSocketFd; // socket
      FdPollItemIf* mItemObj; // callback object
      unsigned int mFdPollCacheIndex;
      unsigned int mSerial; // identifies this registration of the fd
};

class FdPollImplPoll : public FdPollGrp
{
   public:
      FdPollImplPoll();
      ~FdPollImplPoll();

      virtual const char* getImplName() const { return "poll"; }
      virtual ImplType getImplType() const { return PollImpl; }

      virtual FdPollItemHandle addPollItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item);
      virtual void modPollItem(FdPollItemHandle handle, FdPollEventMask newMask);
      virtual void delPollItem(FdPollItemHandle handle);

      virtual bool waitAndProcess(int ms=0);

      /// See baseclass. This is integer fd, not Socket
      virtual int getEPollFd() const { return -1; }
      virtual void buildFdSet(FdSet& fdSet);
      virtual bool processFdSet(FdSet& fdset);

   protected:
      typedef std::map<Socket, FdPollItemPollInfo> FdPollItemPollInfoMap;
      FdPollItemPollInfoMap mItems; // indexed by fd/handle

      /*
       * This is temporary cache of pollfds. It is a member (and
       * not on stack) for two reasons: (1) simpler memory management,
       * and (2) so delPollItem() can traverse it and clean up.
       */
      std::vector<pollfd> mPollFdCache;  // This list is adjustable while we are waiting/processing
      std::vector<pollfd> mPollFds;
      /*
       * The registration serial of each entry, in step with mPollFdCache and
       * mPollFds. An event is delivered only if the fd's current registration
       * has the serial of the entry that polled it: a callback may delete an
       * item and add a new one for the same fd before that fd's entry is
       * reached, and the new item must not get the old item's events.
       */
      std::vector<unsigned int> mSerialCache;
      std::vector<unsigned int> mSerials;
      unsigned int mNextSerial;
      RecursiveMutex mMutex;
};

// NOTE: shift by one so that fd=0 doesn't have NULL handle
#define IMPL_POLL_FdToHandle(fd) ((FdPollItemHandle)( ((char*)0) + ((fd)+1) ))
#define IMPL_POLL_HandleToFd(handle) ( ((char*)(handle)) - ((char*)0) - 1)

};      // namespace

FdPollImplPoll::FdPollImplPoll() :
   mNextSerial(0)
{
   int sz = 200;
   mPollFdCache.reserve(sz);
   mPollFds.reserve(sz);
   mSerialCache.reserve(sz);
   mSerials.reserve(sz);
}

FdPollImplPoll::~FdPollImplPoll()
{
   FdPollItemPollInfoMap::iterator it;
   for(it = mItems.begin(); it != mItems.end(); it++)
   {
       CritLog(<<"FdPollItem fd=" << it->first <<" not deleted prior to destruction");
   }
}

static inline unsigned short
CvtPollToUsrMask(unsigned long sysMask)
{
   unsigned usrMask = 0;
   // A hangup can still have unread data; readers must drain it and close on EOF.
   if(sysMask & (POLLIN|POLLHUP)) usrMask |= FPEM_Read;
   if(sysMask & POLLOUT) usrMask |= FPEM_Write;
   // POLLNVAL: the socket was closed while still in the set
   if(sysMask & (POLLERR|POLLNVAL)) usrMask |= FPEM_Error|FPEM_Read|FPEM_Write;
   // NOTE: above, fake read and write if error to encourage
   // apps to actually do something about it
   return usrMask;
}

static inline unsigned long
CvtUsrToPollMask(unsigned short usrMask)
{
   unsigned long sysMask = 0;
   if(usrMask & FPEM_Read)  sysMask |= POLLIN;
   if(usrMask & FPEM_Write) sysMask |= POLLOUT;
   //if(usrMask & FPEM_Error)  sysMask |= POLLERR;  // Note:  We don't need to ask for error signalling, POLLERR is an output mask only for revents member
   return sysMask;
}

FdPollItemHandle
FdPollImplPoll::addPollItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item)
{
   resip_assert(fd>=0);
   //InfoLog(<<"adding poll item fd="<<fd);
   
   RecursiveLock lock(mMutex);
   FdPollItemPollInfo& info = mItems[fd];
   info.mSocketFd = fd;
   info.mItemObj = item;
   info.mFdPollCacheIndex = (unsigned int)mPollFdCache.size();
   info.mSerial = ++mNextSerial;

   pollfd pollFD;
   pollFD.fd = fd;
   pollFD.events = (short)CvtUsrToPollMask(newMask);
   pollFD.revents = 0;
   mPollFdCache.push_back(pollFD);
   mSerialCache.push_back(info.mSerial);

   return IMPL_POLL_FdToHandle(fd);
}

void
FdPollImplPoll::modPollItem(const FdPollItemHandle handle, FdPollEventMask newMask)
{
   int fd = (int)IMPL_POLL_HandleToFd(handle);

   RecursiveLock lock(mMutex);
   FdPollItemPollInfoMap::iterator it = mItems.find(fd);
   if(it != mItems.end())
   {
      FdPollItemPollInfo& info = it->second;
      resip_assert(info.mSocketFd!=INVALID_SOCKET);
      resip_assert(info.mItemObj);

      if(info.mSocketFd != INVALID_SOCKET)
      {
         mPollFdCache[info.mFdPollCacheIndex].events = (short)CvtUsrToPollMask(newMask);
      }
   }
}

void
FdPollImplPoll::delPollItem(FdPollItemHandle handle)
{
   int fd = (int)IMPL_POLL_HandleToFd(handle);
   //InfoLog(<<"deleting poll item fd="<<fd);

   RecursiveLock lock(mMutex);
   FdPollItemPollInfoMap::iterator it = mItems.find(fd);
   if(it != mItems.end())
   {
      FdPollItemPollInfo& info = it->second;
      resip_assert(info.mSocketFd!=INVALID_SOCKET);
      resip_assert(info.mItemObj);
      resip_assert(info.mFdPollCacheIndex != -1);
      resip_assert(mPollFdCache.size() >= 1);

      if(mPollFdCache.size() > 1)
      {
         // About to reassign this cache slot to be the current last item in the cache, then
         // we will remove the last item
         size_t lastCacheIndex = mPollFdCache.size() - 1;

         // Adjust index of last item in cache - to be index of deleted item
         mItems[mPollFdCache[lastCacheIndex].fd].mFdPollCacheIndex = info.mFdPollCacheIndex;

         // Adjust Cache - reassign index being deleted to last index
         mPollFdCache[info.mFdPollCacheIndex] = mPollFdCache[mPollFdCache.size() - 1];
         mSerialCache[info.mFdPollCacheIndex] = mSerialCache[lastCacheIndex];
      }
      // Remove last cache item - no longer used - was last item, or re-assigned above
      mPollFdCache.pop_back();
      mSerialCache.pop_back();

      // Remove from Map
      mItems.erase(it);
   }
}

bool
FdPollImplPoll::waitAndProcess(int ms)
{
   // Copy vector - cheaper than rebuilding from scratch each time
   // Need to copy, since vector cannot be changed while Poll is running.
   { // Scope for Lock
      RecursiveLock lock(mMutex);
      mPollFds = mPollFdCache;
      mSerials = mSerialCache;
      //InfoLog(<<"FdPollImplPoll::waitAndProcess() ms=" << ms << ", numFds " << mPollFds.size());
   }

   if(mPollFds.size() == 0)
   {
       // no handles to poll
       return false;
   }

   bool didsomething=false;

   pollfd *pollFDArray = &(mPollFds.front());
#ifdef WIN32
   int numReadyFDs = WSAPoll(pollFDArray, (ULONG)mPollFds.size(), ms);
#else
   int numReadyFDs = poll(pollFDArray, mPollFds.size(), ms);
#endif
   if ( numReadyFDs < 0 )
   {
      int err = getErrno();
      if ( err != EINTR )
      {
         CritLog(<<"poll() failed: " << err << " " << strError(err));
         resip_assert(0);     // .kw. not sure correct behavior...
      }
      return false;
   }

   if ( numReadyFDs==0 )
   {
      return false;     // timer expired
   }

   // Process poll result now
   {  // Scope for Lock
      RecursiveLock lock(mMutex);
      for (size_t index = 0; index < mPollFds.size() && numReadyFDs > 0; index++) 
      {
         int revents = pollFDArray[index].revents;
         if (revents)
         {
            //InfoLog(<<"FdPollImplPoll::waitAndProcess() fd=" << pollFDArray[index].fd << " signalled, revent=" << revents);

            numReadyFDs--;
            FdPollItemPollInfoMap::iterator it = mItems.find(pollFDArray[index].fd);
            // Skip an fd whose item was deleted, or deleted and replaced,
            // by an earlier callback of this wait
            if(it != mItems.end() && it->second.mSerial == mSerials[index])
            {
               FdPollItemIf* pdPollItem = it->second.mItemObj;
               unsigned short usrMask = CvtPollToUsrMask(revents);
               // A peer that sent data and then reset the connection gets
               // POLLERR together with POLLIN at once, with the data still
               // unread, and the owner drops the connection on an error
               // without reading it. Deliver Read only while data is
               // waiting and the item reads (as the kqueue group does);
               // poll() is level-triggered, so the error comes on a later
               // wait, once the item has read the data. Test the item's
               // current registration: an earlier callback of this wait
               // may have dropped its Read interest.
               if ((revents & POLLERR) &&
                   (mPollFdCache[it->second.mFdPollCacheIndex].events & POLLIN) &&
                   hasUnreadData(pollFDArray[index].fd))
               {
                  usrMask = FPEM_Read;
               }
               processItem(pdPollItem, usrMask);
               didsomething = true;
            }
         }
      }//for
   }

   return didsomething;
}

void
FdPollImplPoll::buildFdSet(FdSet& fdset)
{
   CritLog(<<"buildFdSet failed - API not supported for FdPollImplPoll.");
   resip_assert(false);
}

bool
FdPollImplPoll::processFdSet(FdSet& fdset)
{
   CritLog(<<"processFdSet failed - API not supported for FdPollImplPoll.");
   resip_assert(false);
   return false;
}

#endif // RESIP_POLL_IMPL_POLL



/*****************************************************************
 *
 * FdPollImplEpoll
 *
 *****************************************************************/

#ifdef RESIP_POLL_IMPL_EPOLL

namespace resip
{

class FdPollImplEpoll : public FdPollGrp
{
   public:
      FdPollImplEpoll();
      ~FdPollImplEpoll();

      virtual const char*       getImplName() const { return "epoll"; }
      virtual ImplType getImplType() const { return EPollImpl; }

      virtual FdPollItemHandle  addPollItem(Socket fd,
                                  FdPollEventMask newMask, FdPollItemIf *item);
      virtual FdPollItemHandle  addPollItemNotifyOnFailure(Socket fd,
                                  FdPollEventMask newMask, FdPollItemIf *item);
      virtual void              modPollItem(FdPollItemHandle handle,
                                  FdPollEventMask newMask);
      virtual void              delPollItem(FdPollItemHandle handle);

      virtual bool              waitAndProcess(int ms=0);

      /// See baseclass. This is integer fd, not Socket
      virtual int               getEPollFd() const { return mEPollFd; }
      virtual void buildFdSet(FdSet& fdSet);
      virtual bool processFdSet(FdSet& fdset);

   protected:
      enum ItemFlags
      {
         NotifyOnFailure = 0x01, // ctl failures become a deferred FPEM_Error
         ErrorQueued = 0x02,     // a deferred FPEM_Error is waiting in mErrorQueue
         NotRegistered = 0x04    // fd is not in the epoll set (ADD failed or MOD returned ENOENT)
      };

      struct ItemInfo
      {
         ItemInfo() : mItem(NULL), mSerial(0), mFlags(0) {}
         FdPollItemIf*  mItem;
         unsigned int   mSerial;  // identifies this registration of the fd
         unsigned char  mFlags;   // ItemFlags
      };

      struct QueuedError
      {
         QueuedError(int fd, unsigned int serial) : mFd(fd), mSerial(serial) {}
         int            mFd;
         unsigned int   mSerial;
      };

      FdPollItemHandle          addItem(Socket fd, FdPollEventMask newMask,
                                  FdPollItemIf *item, bool notifyOnFailure);
      void                      killCache(Socket fd);
      bool epollWait(int ms);
      void                      queueError(int fd);
      void                      cancelError(ItemInfo& info);
      bool                      processQueuedErrors();
      void                      updateWakeup();

      std::vector<ItemInfo>     mItems; // indexed by fd
      unsigned int              mNextSerial;
      int                       mEPollFd;       // from epoll_create()

      /*
       * This is temporary cache of poll events. It is a member (and
       * not on stack) for two reasons: (1) simpler memory management,
       * and (2) so delPollItem() can traverse it and clean up.
       */
      std::vector<struct epoll_event> mEvCache;
      int                       mEvCacheCur;
      int                       mEvCacheLen;

      /*
       * Registrations whose epoll_ctl() failed. The failure cannot be
       * reported to the item from inside add/modPollItem(), since the
       * caller may not expect the item to go away under it, so it is
       * reported as FPEM_Error on the next epollWait(). An entry only
       * applies while the fd still has the registration serial it was
       * queued for, so removing or reusing the fd cancels it.
       */
      std::vector<QueuedError>  mErrorQueue;
      unsigned int              mErrorsQueued; // registrations with ErrorQueued set

      /*
       * Readable while mErrorsQueued > 0, so that a select() over the
       * epoll fd (buildFdSet()) wakes up to deliver queued errors.
       */
      int                       mWakeupFd;
      bool                      mWakeupSignaled;
};

};      // namespace

// NOTE: shift by one so that fd=0 doesn't have NULL handle
#define IMPL_EPOLL_FdToHandle(fd) ((FdPollItemHandle)( ((char*)0) + ((fd)+1) ))
#define IMPL_EPOLL_HandleToFd(handle) ( ((char*)(handle)) - ((char*)0) - 1)

FdPollImplEpoll::FdPollImplEpoll() :
  mNextSerial(0),
  mEPollFd(-1),
  mErrorsQueued(0),
  mWakeupFd(-1),
  mWakeupSignaled(false)
{
   if ( (mEPollFd = epoll_create(EpollMaxEventsPerWait)) < 0 )
   {
      CritLog(<<"epoll_create() failed: "<<strError(errno));
      abort();
   }
   if ( (mWakeupFd = eventfd(0, EFD_NONBLOCK|EFD_CLOEXEC)) < 0 )
   {
      CritLog(<<"eventfd() failed: "<<strError(errno));
      abort();
   }
   struct epoll_event ev;
   memset(&ev, 0, sizeof(ev));  // make valgrind happy
   ev.events = EPOLLIN;
   ev.data.fd = mWakeupFd;
   if (epoll_ctl(mEPollFd, EPOLL_CTL_ADD, mWakeupFd, &ev) < 0)
   {
      CritLog(<<"epoll_ctl(ADD) of the wakeup eventfd failed: "<<strError(errno));
      abort();
   }
   mEvCache.resize(EpollMaxEventsPerWait);
   mEvCacheCur = mEvCacheLen = 0;
}

FdPollImplEpoll::~FdPollImplEpoll()
{
   resip_assert( mEvCacheLen == 0 );  // poll not active
   unsigned itemIdx;
   for (itemIdx=0; itemIdx < mItems.size(); itemIdx++)
   {
      if (mItems[itemIdx].mItem)
      {
         CritLog(<<"FdPollItem idx="<<itemIdx
               <<" not deleted prior to destruction");
      }
   }
   if (mWakeupFd != -1)
   {
      close(mWakeupFd);
   }
   if (mEPollFd != -1)
   {
      close(mEPollFd);
   }
}

static inline unsigned short
CvtSysToUsrMask(unsigned long sysMask)
{
   unsigned usrMask = 0;
   // A hangup can still have unread data; readers must drain it and close on EOF.
   if(sysMask & (EPOLLIN|EPOLLHUP)) usrMask |= FPEM_Read;
   if(sysMask & EPOLLOUT) usrMask |= FPEM_Write;
   if(sysMask & EPOLLERR) usrMask |= FPEM_Error|FPEM_Read|FPEM_Write;
   // NOTE: above, fake read and write if error to encourage
   // apps to actually do something about it
   return usrMask;
}

static inline unsigned long
CvtUsrToSysMask(unsigned short usrMask)
{
   unsigned long sysMask = 0;
   if(usrMask & FPEM_Read)  sysMask |= EPOLLIN;
   if(usrMask & FPEM_Write) sysMask |= EPOLLOUT;
   if(usrMask & FPEM_Edge)  sysMask |= EPOLLET;
   return sysMask;
}

FdPollItemHandle
FdPollImplEpoll::addPollItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item)
{
   return addItem(fd, newMask, item, false);
}

FdPollItemHandle
FdPollImplEpoll::addPollItemNotifyOnFailure(Socket fd, FdPollEventMask newMask, FdPollItemIf *item)
{
   return addItem(fd, newMask, item, true);
}

FdPollItemHandle
FdPollImplEpoll::addItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item,
                         bool notifyOnFailure)
{
   resip_assert(fd>=0);
   //DebugLog(<<"adding epoll item fd="<<fd);
   if (mItems.size() <= (unsigned)fd)
   {
      unsigned newsz = fd+1;
      newsz += newsz/3; // plus 30% margin
      // WATCHOUT: below may trigger re-allocation, invalidating any iters
      // Currently only iterator is destructor, so should be safe
      mItems.resize(newsz);
   }
   ItemInfo& info = mItems[fd];
   const bool replacesItem = (info.mItem != NULL);
   if (replacesItem)
   {
      // The previous owner either closed fd without calling delPollItem()
      // first, or still owns it. Its delPollItem() would now remove this
      // item instead.
      ErrLog(<<"epoll fd="<<fd<<" added while still registered to another item");
      resip_assert(info.mItem == NULL);
   }
   cancelError(info);
   info.mItem = item;
   info.mSerial = ++mNextSerial;
   info.mFlags = notifyOnFailure ? NotifyOnFailure : 0;
   killCache(fd);  // nothing pending for the old item may reach this one
   struct epoll_event ev;
   memset(&ev, 0, sizeof(ev));  // make valgrind happy
   ev.events = CvtUsrToSysMask(newMask);
   ev.data.fd = fd;
   if (epoll_ctl(mEPollFd, EPOLL_CTL_ADD, fd, &ev) < 0)
   {
      int err = errno;
      // EEXIST without a previous item: an earlier EPOLL_CTL_DEL for fd
      // failed, so take the stale entry over. With a previous item, the
      // entry is live and belongs to that item: fail as before.
      if (err != EEXIST || replacesItem || epoll_ctl(mEPollFd, EPOLL_CTL_MOD, fd, &ev) < 0)
      {
         // A stale entry stays in the kernel unless MOD found it gone
         bool entryRemains = false;
         if (err == EEXIST && !replacesItem)
         {
            err = errno;
            entryRemains = (err != ENOENT);
         }
         if (!notifyOnFailure || replacesItem)
         {
            // Preserve fail-fast behavior unless the item opts in to error cleanup.
            CritLog(<<"epoll_ctl(ADD) fd="<<fd<<" failed: " << strError(err));
            abort();
         }
         ErrLog(<<"epoll_ctl(ADD) fd="<<fd<<" failed: " << strError(err));
         if (!entryRemains)
         {
            info.mFlags |= NotRegistered;
         }
         queueError(fd);
      }
   }
   return IMPL_EPOLL_FdToHandle(fd);
}

void
FdPollImplEpoll::modPollItem(const FdPollItemHandle handle, FdPollEventMask newMask)
{
   int fd = IMPL_EPOLL_HandleToFd(handle);
   resip_assert(fd>=0 && ((unsigned)fd) < mItems.size());
   ItemInfo& info = mItems[fd];
   resip_assert(info.mItem != NULL);

   if (info.mFlags & NotRegistered)
   {
      // Already failed; the item gets (or got) its FPEM_Error
      queueError(fd);
      return;
   }

   struct epoll_event ev;
   memset(&ev, 0, sizeof(ev));  // make valgrind happy
   ev.events = CvtUsrToSysMask(newMask);
   ev.data.fd = fd;
   if (epoll_ctl(mEPollFd, EPOLL_CTL_MOD, fd, &ev) < 0)
   {
      // Usually EBADF or ENOENT: fd was closed while still registered.
      // Either way the item no longer gets the events it asked for, so
      // tell it, rather than leave it waiting.
      int err = errno;
      if (!(info.mFlags & NotifyOnFailure))
      {
         CritLog(<<"epoll_ctl(MOD) fd="<<fd<<" failed: " << strError(err));
         abort();
      }
      ErrLog(<<"epoll_ctl(MOD) fd="<<fd<<" failed: " << strError(err));
      if (err == ENOENT)
      {
         info.mFlags |= NotRegistered;
      }
      queueError(fd);
   }
}

void
FdPollImplEpoll::delPollItem(FdPollItemHandle handle)
{
   int fd = IMPL_EPOLL_HandleToFd(handle);
   //DebugLog(<<"deleting epoll item fd="<<fd);
   resip_assert(fd>=0 && ((unsigned)fd) < mItems.size());
   ItemInfo& info = mItems[fd];
   resip_assert( info.mItem != NULL );
   const unsigned char flags = info.mFlags;
   cancelError(info);
   info.mItem = NULL;
   info.mFlags = 0;
   killCache(fd);
   if (flags & NotRegistered)
   {
      // The expected teardown after a failed ADD (or MOD with ENOENT):
      // there is no epoll entry to remove.
      DebugLog(<<"epoll fd="<<fd<<" removed without an epoll entry");
      return;
   }
   if (epoll_ctl(mEPollFd, EPOLL_CTL_DEL, fd, NULL) < 0)
   {
      int err = errno;
      // EBADF/ENOENT usually means fd was closed before delPollItem().
      // That only removes the epoll entry once every reference to the open
      // file is closed; one kept by dup() or fork() leaves the entry, whose
      // events would then reach whichever item reuses fd.
      if (!(flags & NotifyOnFailure))
      {
         CritLog(<<"epoll_ctl(DEL) fd="<<fd<<" failed: " << strError(err));
         abort();
      }
      WarningLog(<<"epoll_ctl(DEL) fd="<<fd<<" failed: " << strError(err));
   }
}

void
FdPollImplEpoll::queueError(int fd)
{
   ItemInfo& info = mItems[fd];
   if (!(info.mFlags & ErrorQueued))
   {
      mErrorQueue.push_back(QueuedError(fd, info.mSerial));
      info.mFlags |= ErrorQueued;
      ++mErrorsQueued;
      updateWakeup();
   }
}

void
FdPollImplEpoll::cancelError(ItemInfo& info)
{
   // Its entry stays in mErrorQueue; processQueuedErrors() skips it
   if (info.mFlags & ErrorQueued)
   {
      info.mFlags &= ~ErrorQueued;
      resip_assert(mErrorsQueued > 0);
      if (--mErrorsQueued == 0)
      {
         mErrorQueue.clear();
      }
      updateWakeup();
   }
}

bool
FdPollImplEpoll::processQueuedErrors()
{
   if (mErrorsQueued == 0)
   {
      return false;
   }
   bool didsomething = false;
   // Only the errors queued so far: an item that fails again while handling
   // its error is reported on the next call, not in a loop here
   std::vector<QueuedError> errors;
   errors.swap(mErrorQueue);
   size_t idx = 0;
   try
   {
      for (; idx < errors.size(); idx++)
      {
         const QueuedError& error = errors[idx];
         ItemInfo& info = mItems[error.mFd];
         if (info.mSerial != error.mSerial || !(info.mFlags & ErrorQueued))
         {
            continue;      // fd was removed or reused since
         }
         info.mFlags &= ~ErrorQueued;
         --mErrorsQueued;
         processItem(info.mItem, FPEM_Error|FPEM_Read|FPEM_Write);
         didsomething = true;
      }
   }
   catch (...)
   {
      // Keep undelivered errors if the caller catches a callback exception
      mErrorQueue.insert(mErrorQueue.begin(), errors.begin() + idx + 1, errors.end());
      updateWakeup();
      throw;
   }
   updateWakeup();
   return didsomething;
}

void
FdPollImplEpoll::updateWakeup()
{
   const bool wanted = (mErrorsQueued > 0);
   if (wanted == mWakeupSignaled)
   {
      return;
   }
   uint64_t value = 1;
   if (wanted)
   {
      if (write(mWakeupFd, &value, sizeof(value)) < 0)
      {
         ErrLog(<<"write() to the epoll wakeup eventfd failed: "<<strError(errno));
         return;
      }
   }
   else if (read(mWakeupFd, &value, sizeof(value)) < 0 && errno != EAGAIN)
   {
      ErrLog(<<"read() from the epoll wakeup eventfd failed: "<<strError(errno));
   }
   mWakeupSignaled = wanted;
}


/**
    There is a boundary case:
    1. fdA and fdB are added to epoll
    2. events occur on fdA and fdB
    2. waitAndProcess() reads queue for fdA and fdB into its cache
    3. handler for fdA deletes fdB (closing fd)
    5. handler (same or differnt) opens new fd, gets fd as fdB, and adds
       it to epoll but under different object
    6. cache processes "old" fdB but binds it to the new (wrong) object

    For read or write events it would be relatively harmless to
    pass these events to the new object (all objects should be prepared
    to get EAGAIN). But passing an error event could incorrectly kill
    the wrong object.

    To prevent this, we walk the cache and kill any events for our fd.
    In theory, the kernel does the same.

    An alternative approach would be use a serial number counter,
    as a lifetime indicator for each fd, and store both a 32-bit serial
    and 32-bit fd into the epoll event in the kernel. We could then
    recognize stale events. (Queued errors already carry such a serial.)
**/
void
FdPollImplEpoll::killCache(int fd)
{
   int ne;
   for (ne=mEvCacheCur; ne < mEvCacheLen; ne++)
   {
      if ( mEvCache[ne].data.fd == fd )
      {
         mEvCache[ne].data.fd = INVALID_SOCKET;
      }
   }
}


bool
FdPollImplEpoll::waitAndProcess(int ms)
{
   resip_assert( mEvCache.size() > 0 );

   return epollWait(ms);
}

void
FdPollImplEpoll::buildFdSet(FdSet& fdset)
{
   int fd = getEPollFd();
   if (fd != -1)
   {
      fdset.setRead(fd);
   }
}

bool
FdPollImplEpoll::processFdSet(FdSet& fdset)
{
   // Queued errors keep the epoll fd readable through mWakeupFd
   int fd = getEPollFd();
   if (fd != -1 && fdset.readyToRead(fd))
   {
      return epollWait(0);
   }
   return false;
}

bool
FdPollImplEpoll::epollWait(int waitMs)
{
   bool didsomething = processQueuedErrors();
   if (didsomething)
   {
      waitMs = 0;
   }
   // Dispatch one complete batch so the caller can run timers and other work.
   int nfds = epoll_wait(mEPollFd, &mEvCache.front(), mEvCache.size(), waitMs);
   if (nfds < 0)
   {
      int err = errno;
      if (err==EINTR)
      {
         // signal handler (like alarm) broke loop. generally ok
         DebugLog(<<"epoll_wait() broken by EINTR");
         nfds = 0;   // clean-up and return. could add return code
         // to indicate this, but not needed by us
      }
      else
      {
         CritLog(<<"epoll_wait() failed: " << strError(err));
         abort();   // TBD: just throw instead?
      }
   }
   mEvCacheLen = nfds;     // for killCache()
   int ne;
   for (ne=0; ne < nfds; ne++)
   {
      int fd = mEvCache[ne].data.fd;
      if (fd == INVALID_SOCKET || fd == mWakeupFd)
      {
         continue;      // killed by killCache(), or queued errors (handled above)
      }
      int sysEvtMask = mEvCache[ne].events;
      resip_assert(fd>=0 && fd < (int)mItems.size());
      FdPollItemIf *item = mItems[fd].mItem;
      if (item == NULL)
      {
         /* this can happen if item was deleted after
          * event was generated in kernel, etc. */
         continue;
      }
      mEvCacheCur = ne;  // for killCache()
      unsigned short usrMask = CvtSysToUsrMask(sysEvtMask);
      // A peer that sent data and then reset the connection gets EPOLLERR
      // together with EPOLLIN at once, with the data still unread, and the
      // owner drops the connection on an error without reading it. EPOLLIN
      // is only reported to an item that registered Read. Deliver Read
      // only while data is waiting (as the kqueue group does); the
      // registration is level-triggered, so the error comes on a later
      // wait, once the item has read the data.
      if ((sysEvtMask & EPOLLERR) && (sysEvtMask & EPOLLIN) && hasUnreadData(fd))
      {
         usrMask = FPEM_Read;
      }
      processItem(item, usrMask);
      item = NULL; // WATCHOUT: item may not exist anymore
      didsomething = true;
   }
   mEvCacheLen = 0;
   return didsomething;
}

#endif // RESIP_POLL_IMPL_EPOLL

/*****************************************************************
 *
 * FdPollImplKqueue
 *
 * kqueue() for systems without epoll (macOS, iOS, BSD). It follows
 * FdPollImplEpoll, with these differences:
 *  - registrations are always level-triggered; FPEM_Edge is ignored
 *  - an item with neither Read nor Write registers nothing, so it gets no
 *    error or hangup events either
 *  - while unread data remains, Read comes before an error (reset): the
 *    error follows on a later wait, once the item has read the data
 *  - a modify detects a closed or reused fd (ENOENT), like epoll: filters
 *    the item holds are enabled again, not added again, and EV_ENABLE
 *    fails when the knote is gone
 *  - no lock, like epoll
 *  - read and write readiness of an fd arrive as two kevents, each
 *    delivered as its own callback, filtered by the item's current interest
 *  - the wakeup for queued errors is an EVFILT_USER event, not an eventfd
 *  - a kqueue is not inherited by fork() children (the epoll instance is
 *    shared): the group notices the new pid on its next call and creates a
 *    kqueue of its own in the child, registering its items again
 *
 *****************************************************************/

#ifdef RESIP_POLL_IMPL_KQUEUE

namespace resip
{

class FdPollImplKqueue : public FdPollGrp
{
   public:
      FdPollImplKqueue();
      ~FdPollImplKqueue();

      virtual const char*       getImplName() const { return "kqueue"; }
      virtual ImplType getImplType() const { return KQueueImpl; }

      virtual FdPollItemHandle  addPollItem(Socket fd,
                                  FdPollEventMask newMask, FdPollItemIf *item);
      virtual FdPollItemHandle  addPollItemNotifyOnFailure(Socket fd,
                                  FdPollEventMask newMask, FdPollItemIf *item);
      virtual void              modPollItem(FdPollItemHandle handle,
                                  FdPollEventMask newMask);
      virtual void              delPollItem(FdPollItemHandle handle);

      virtual bool              waitAndProcess(int ms=0);

      /// See baseclass. This is the kqueue fd (kqueue()), an int, not a Socket
      virtual int               getEPollFd() const;
      virtual void buildFdSet(FdSet& fdSet);
      virtual bool processFdSet(FdSet& fdset);

   protected:
      enum ItemFlags
      {
         NotifyOnFailure = 0x01, // kevent() failures become a deferred FPEM_Error
         ErrorQueued = 0x02,     // a deferred FPEM_Error is waiting in mErrorQueue
         NotRegistered = 0x04    // the registration failed; there is nothing to delete
      };

      struct ItemInfo
      {
         ItemInfo() : mItem(NULL), mSerial(0), mFlags(0), mFilters(0) {}
         FdPollItemIf*  mItem;
         unsigned int   mSerial;  // identifies this registration of the fd
         unsigned char  mFlags;   // ItemFlags
         unsigned char  mFilters; // FPEM_Read/FPEM_Write: the knotes registered in the kernel
      };

      struct QueuedError
      {
         QueuedError(int fd, unsigned int serial) : mFd(fd), mSerial(serial) {}
         int            mFd;
         unsigned int   mSerial;
      };

      FdPollItemHandle          addItem(Socket fd, FdPollEventMask newMask,
                                  FdPollItemIf *item, bool notifyOnFailure);
      int                       changeFilters(int fd, FdPollEventMask wanted, ItemInfo& info);
      void                      killCache(Socket fd);
      bool                      kqueueWait(int ms);
      void                      queueError(int fd);
      void                      cancelError(ItemInfo& info);
      bool                      processQueuedErrors();
      void                      updateWakeup();
      void                      checkFork();
      void                      recreate();

      std::vector<ItemInfo>     mItems; // indexed by fd
      unsigned int              mNextSerial;
      int                       mKqueueFd;       // from kqueue()
      pid_t                     mPid;            // the process that created mKqueueFd

      /*
       * Temporary cache of the events of one wait. It is a member so that
       * delPollItem() can traverse it (killCache()).
       */
      std::vector<struct kevent> mEvCache;
      int                       mEvCacheCur;
      int                       mEvCacheLen;

      /*
       * Registrations whose kevent() change failed, reported as FPEM_Error
       * on the next kqueueWait(); see FdPollImplEpoll for the details.
       */
      std::vector<QueuedError>  mErrorQueue;
      unsigned int              mErrorsQueued; // registrations with ErrorQueued set

      /*
       * An EVFILT_USER event, registered and triggered while
       * mErrorsQueued > 0: the kqueue fd stays readable, so that a
       * select() over it (buildFdSet()) wakes up to deliver queued errors.
       */
      bool                      mWakeupSignaled;
};

};      // namespace

// NOTE: shift by one so that fd=0 doesn't have NULL handle
#define IMPL_KQUEUE_FdToHandle(fd) ((FdPollItemHandle)( ((char*)0) + ((fd)+1) ))
#define IMPL_KQUEUE_HandleToFd(handle) ( ((char*)(handle)) - ((char*)0) - 1)

// A killed cache entry has this ident (see killCache())
#define IMPL_KQUEUE_KilledIdent ((uintptr_t)-1)

FdPollImplKqueue::FdPollImplKqueue() :
  mNextSerial(0),
  mKqueueFd(-1),
  mPid(getpid()),
  mErrorsQueued(0),
  mWakeupSignaled(false)
{
   if ( (mKqueueFd = kqueue()) < 0 )
   {
      CritLog(<<"kqueue() failed: "<<strError(errno));
      abort();
   }
   mEvCache.resize(EpollMaxEventsPerWait);
   mEvCacheCur = mEvCacheLen = 0;
}

FdPollImplKqueue::~FdPollImplKqueue()
{
   resip_assert( mEvCacheLen == 0 );  // poll not active
   unsigned itemIdx;
   for (itemIdx=0; itemIdx < mItems.size(); itemIdx++)
   {
      if (mItems[itemIdx].mItem)
      {
         CritLog(<<"FdPollItem idx="<<itemIdx
               <<" not deleted prior to destruction");
      }
   }
   // In a fork() child that never used the group, mKqueueFd is the
   // parent's number, closed here, and may belong to something else now
   if (mKqueueFd != -1 && getpid() == mPid)
   {
      close(mKqueueFd);
   }
}

int
FdPollImplKqueue::getEPollFd() const
{
   // create() hands out non-const groups only; the fork check is not a
   // change of the group the caller can see
   const_cast<FdPollImplKqueue*>(this)->checkFork();
   return mKqueueFd;
}

/**
   A kqueue is not inherited by fork(): in the child its descriptor number
   is closed, and the child's next open() may take it. Called at the entry
   of every method that uses the kqueue.
**/
void
FdPollImplKqueue::checkFork()
{
   if (getpid() != mPid)
   {
      recreate();
   }
}

/**
   Creates a kqueue in a fork() child and registers the items again. The
   old descriptor number is never closed: in the child it is not ours.
   A fork() inside a callback leaves the cached events (mEvCache) valid,
   they are copies. An item whose registration fails is treated like a
   failed modify.
**/
void
FdPollImplKqueue::recreate()
{
   WarningLog(<<"kqueue: fork() detected, creating a kqueue for the child");
   if ( (mKqueueFd = kqueue()) < 0 )
   {
      CritLog(<<"kqueue() failed: "<<strError(errno));
      abort();
   }
   mPid = getpid();
   mWakeupSignaled = false;
   for (size_t fd = 0; fd < mItems.size(); fd++)
   {
      ItemInfo& info = mItems[fd];
      if (info.mItem == NULL || (info.mFlags & NotRegistered) || info.mFilters == 0)
      {
         continue;
      }
      const FdPollEventMask wanted = info.mFilters;
      info.mFilters = 0;
      const int err = changeFilters((int)fd, wanted, info);
      if (err != 0)
      {
         if (!(info.mFlags & NotifyOnFailure))
         {
            CritLog(<<"kevent(ADD) fd="<<fd<<" after fork failed: " << strError(err));
            abort();
         }
         ErrLog(<<"kevent(ADD) fd="<<fd<<" after fork failed: " << strError(err));
         changeFilters((int)fd, 0, info);   // drop a filter that was added; result ignored
         info.mFilters = 0;
         info.mFlags |= NotRegistered;
         queueError((int)fd);
      }
   }
   // Errors queued before the fork must make the new kqueue readable
   updateWakeup();
}

FdPollItemHandle
FdPollImplKqueue::addPollItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item)
{
   return addItem(fd, newMask, item, false);
}

FdPollItemHandle
FdPollImplKqueue::addPollItemNotifyOnFailure(Socket fd, FdPollEventMask newMask, FdPollItemIf *item)
{
   return addItem(fd, newMask, item, true);
}

/**
   Makes the kernel registrations of fd match {wanted} (FPEM_Read and
   FPEM_Write; FPEM_Error and FPEM_Edge add nothing) with one kevent()
   call: EV_ENABLE for each wanted filter the item holds already (like
   EPOLL_CTL_MOD, this makes the kernel check that the knote still exists,
   so a closed or reused fd gives ENOENT; EV_ADD would succeed on the new
   fd), EV_ADD for each wanted filter it does not hold, EV_DELETE for each
   held one that is not wanted.
   EV_RECEIPT gives every change its own result, so one failure does not
   hide the others. Returns 0, or the errno of the first failed change.
**/
int
FdPollImplKqueue::changeFilters(int fd, FdPollEventMask wanted, ItemInfo& info)
{
   static const struct
   {
      unsigned char bit;
      short         filter;
   } kinds[2] = { { FPEM_Read, EVFILT_READ }, { FPEM_Write, EVFILT_WRITE } };

   struct kevent changes[2];
   int nchanges = 0;
   for (int kind = 0; kind < 2; kind++)
   {
      if (wanted & kinds[kind].bit)
      {
         const int action = (info.mFilters & kinds[kind].bit) ? EV_ENABLE : EV_ADD;
         EV_SET(&changes[nchanges], fd, kinds[kind].filter, action|EV_RECEIPT, 0, 0, NULL);
         nchanges++;
      }
      else if (info.mFilters & kinds[kind].bit)
      {
         EV_SET(&changes[nchanges], fd, kinds[kind].filter, EV_DELETE|EV_RECEIPT, 0, 0, NULL);
         nchanges++;
      }
   }
   if (nchanges == 0)
   {
      return 0;
   }
   struct kevent results[2];
   const struct timespec noWait = { 0, 0 };
   int nresults = kevent(mKqueueFd, changes, nchanges, results, nchanges, &noWait);
   if (nresults < 0)
   {
      return errno;     // nothing known about the changes: keep mFilters
   }
   int firstError = 0;
   for (int idx = 0; idx < nresults; idx++)
   {
      if (!(results[idx].flags & EV_ERROR))
      {
         continue;      // not a receipt
      }
      const int err = (int)results[idx].data;
      const unsigned char bit = (results[idx].filter == EVFILT_READ) ? FPEM_Read : FPEM_Write;
      bool wantedKnote = false;
      for (int change = 0; change < nchanges; change++)
      {
         if (changes[change].filter == results[idx].filter)
         {
            wantedKnote = (changes[change].flags & EV_DELETE) == 0;
         }
      }
      if (err == 0 && wantedKnote)
      {
         info.mFilters |= bit;
      }
      else
      {
         // A delete took the knote away. A failed change leaves none:
         // EBADF/ENOENT say the kernel holds nothing (a failed enable: the
         // fd was closed or reused), EINVAL that the add did not happen.
         info.mFilters &= ~bit;
         if (err != 0 && firstError == 0)
         {
            firstError = err;
         }
      }
   }
   return firstError;
}

FdPollItemHandle
FdPollImplKqueue::addItem(Socket fd, FdPollEventMask newMask, FdPollItemIf *item,
                          bool notifyOnFailure)
{
   resip_assert(fd>=0);
   checkFork();
   if (mItems.size() <= (unsigned)fd)
   {
      unsigned newsz = fd+1;
      newsz += newsz/3; // plus 30% margin
      // WATCHOUT: below may trigger re-allocation, invalidating any iters
      // Currently only iterator is destructor, so should be safe
      mItems.resize(newsz);
   }
   ItemInfo& info = mItems[fd];
   const bool replacesItem = (info.mItem != NULL);
   if (replacesItem)
   {
      // The previous owner either closed fd without calling delPollItem()
      // first, or still owns it. Its delPollItem() would now remove this
      // item instead.
      ErrLog(<<"kqueue fd="<<fd<<" added while still registered to another item");
      resip_assert(info.mItem == NULL);
   }
   cancelError(info);
   info.mItem = item;
   info.mSerial = ++mNextSerial;
   info.mFlags = notifyOnFailure ? NotifyOnFailure : 0;
   killCache(fd);  // nothing pending for the old item may reach this one
   if (replacesItem && info.mFilters != 0)
   {
      // kqueue has no EEXIST: deleting the previous item's filters tells
      // whether they are still live. If they are, the previous item still
      // owns fd: fail as epoll does. If close() dropped them, take fd over.
      const int err = changeFilters(fd, 0, info);
      if (err != ENOENT && err != EBADF)
      {
         CritLog(<<"kqueue fd="<<fd<<" is still registered to a live item");
         abort();
      }
   }
   info.mFilters = 0;
   const int err = changeFilters(fd, newMask, info);
   if (err != 0)
   {
      if (!notifyOnFailure || replacesItem)
      {
         // Preserve fail-fast behavior unless the item opts in to error cleanup.
         CritLog(<<"kevent(ADD) fd="<<fd<<" failed: " << strError(err));
         abort();
      }
      ErrLog(<<"kevent(ADD) fd="<<fd<<" failed: " << strError(err));
      changeFilters(fd, 0, info);   // drop a filter that was added; result ignored
      info.mFilters = 0;
      info.mFlags |= NotRegistered;
      queueError(fd);
   }
   return IMPL_KQUEUE_FdToHandle(fd);
}

void
FdPollImplKqueue::modPollItem(const FdPollItemHandle handle, FdPollEventMask newMask)
{
   checkFork();
   int fd = IMPL_KQUEUE_HandleToFd(handle);
   resip_assert(fd>=0 && ((unsigned)fd) < mItems.size());
   ItemInfo& info = mItems[fd];
   resip_assert(info.mItem != NULL);

   if (info.mFlags & NotRegistered)
   {
      // Already failed; the item gets (or got) its FPEM_Error
      queueError(fd);
      return;
   }

   const int err = changeFilters(fd, newMask, info);
   if (err != 0)
   {
      // Usually EBADF: fd was closed while still registered.
      // Either way the item no longer gets the events it asked for, so
      // tell it, rather than leave it waiting.
      if (!(info.mFlags & NotifyOnFailure))
      {
         CritLog(<<"kevent(MOD) fd="<<fd<<" failed: " << strError(err));
         abort();
      }
      ErrLog(<<"kevent(MOD) fd="<<fd<<" failed: " << strError(err));
      changeFilters(fd, 0, info);   // drop what is left; result ignored
      info.mFilters = 0;
      info.mFlags |= NotRegistered;
      queueError(fd);
   }
}

void
FdPollImplKqueue::delPollItem(FdPollItemHandle handle)
{
   checkFork();
   int fd = IMPL_KQUEUE_HandleToFd(handle);
   resip_assert(fd>=0 && ((unsigned)fd) < mItems.size());
   ItemInfo& info = mItems[fd];
   resip_assert( info.mItem != NULL );
   const unsigned char flags = info.mFlags;
   cancelError(info);
   info.mItem = NULL;
   info.mFlags = 0;
   killCache(fd);
   if ((flags & NotRegistered) || info.mFilters == 0)
   {
      // The expected teardown after a failed registration: there is
      // no kernel entry to remove.
      DebugLog(<<"kqueue fd="<<fd<<" removed without a kqueue entry");
      info.mFilters = 0;
      return;
   }
   const int err = changeFilters(fd, 0, info);
   info.mFilters = 0;
   if (err != 0)
   {
      // EBADF/ENOENT usually means fd was closed before delPollItem().
      // The kernel drops the entries of a closed fd even while a dup()
      // is open, so nothing is left to reach the next item of this fd.
      if (!(flags & NotifyOnFailure))
      {
         CritLog(<<"kevent(DELETE) fd="<<fd<<" failed: " << strError(err));
         abort();
      }
      WarningLog(<<"kevent(DELETE) fd="<<fd<<" failed: " << strError(err));
   }
}

void
FdPollImplKqueue::queueError(int fd)
{
   ItemInfo& info = mItems[fd];
   if (!(info.mFlags & ErrorQueued))
   {
      mErrorQueue.push_back(QueuedError(fd, info.mSerial));
      info.mFlags |= ErrorQueued;
      ++mErrorsQueued;
      updateWakeup();
   }
}

void
FdPollImplKqueue::cancelError(ItemInfo& info)
{
   // Its entry stays in mErrorQueue; processQueuedErrors() skips it
   if (info.mFlags & ErrorQueued)
   {
      info.mFlags &= ~ErrorQueued;
      resip_assert(mErrorsQueued > 0);
      if (--mErrorsQueued == 0)
      {
         mErrorQueue.clear();
      }
      updateWakeup();
   }
}

bool
FdPollImplKqueue::processQueuedErrors()
{
   if (mErrorsQueued == 0)
   {
      return false;
   }
   bool didsomething = false;
   // Only the errors queued so far: an item that fails again while handling
   // its error is reported on the next call, not in a loop here
   std::vector<QueuedError> errors;
   errors.swap(mErrorQueue);
   size_t idx = 0;
   try
   {
      for (; idx < errors.size(); idx++)
      {
         const QueuedError& error = errors[idx];
         ItemInfo& info = mItems[error.mFd];
         if (info.mSerial != error.mSerial || !(info.mFlags & ErrorQueued))
         {
            continue;      // fd was removed or reused since
         }
         info.mFlags &= ~ErrorQueued;
         --mErrorsQueued;
         processItem(info.mItem, FPEM_Error|FPEM_Read|FPEM_Write);
         didsomething = true;
      }
   }
   catch (...)
   {
      // Keep undelivered errors if the caller catches a callback exception
      mErrorQueue.insert(mErrorQueue.begin(), errors.begin() + idx + 1, errors.end());
      updateWakeup();
      throw;
   }
   updateWakeup();
   return didsomething;
}

void
FdPollImplKqueue::updateWakeup()
{
   const bool wanted = (mErrorsQueued > 0);
   if (wanted == mWakeupSignaled)
   {
      return;
   }
   struct kevent change;
   if (wanted)
   {
      EV_SET(&change, 0, EVFILT_USER, EV_ADD|EV_RECEIPT, NOTE_TRIGGER, 0, NULL);
   }
   else
   {
      EV_SET(&change, 0, EVFILT_USER, EV_DELETE|EV_RECEIPT, 0, 0, NULL);
   }
   struct kevent result;
   const struct timespec noWait = { 0, 0 };
   const int nresults = kevent(mKqueueFd, &change, 1, &result, 1, &noWait);
   if (nresults < 0)
   {
      ErrLog(<<"kevent() of the kqueue wakeup event failed: "<<strError(errno));
      return;
   }
   if (nresults > 0 && (result.flags & EV_ERROR) && result.data != 0)
   {
      ErrLog(<<"kevent() of the kqueue wakeup event failed: "<<strError((int)result.data));
      return;
   }
   mWakeupSignaled = wanted;
}

/**
    The boundary case described at FdPollImplEpoll::killCache() applies:
    a callback may delete an fd and add a new item for the same fd number
    while events of the old one are still in the cache. Walk the cache and
    kill the events of our fd (EVFILT_USER has ident 0 but is not an fd).
**/
void
FdPollImplKqueue::killCache(int fd)
{
   int ne;
   for (ne=mEvCacheCur; ne < mEvCacheLen; ne++)
   {
      if ( mEvCache[ne].filter != EVFILT_USER && mEvCache[ne].ident == (uintptr_t)fd )
      {
         mEvCache[ne].ident = IMPL_KQUEUE_KilledIdent;
      }
   }
}

bool
FdPollImplKqueue::waitAndProcess(int ms)
{
   resip_assert( mEvCache.size() > 0 );
   checkFork();

   return kqueueWait(ms);
}

void
FdPollImplKqueue::buildFdSet(FdSet& fdset)
{
   checkFork();
   int fd = getEPollFd();
   if (fd != -1)
   {
      fdset.setRead(fd);
   }
}

bool
FdPollImplKqueue::processFdSet(FdSet& fdset)
{
   // Queued errors keep the kqueue fd readable through the EVFILT_USER event
   checkFork();
   int fd = getEPollFd();
   if (fd != -1 && fdset.readyToRead(fd))
   {
      return kqueueWait(0);
   }
   return false;
}

bool
FdPollImplKqueue::kqueueWait(int waitMs)
{
   bool didsomething = processQueuedErrors();
   if (didsomething)
   {
      waitMs = 0;
   }
   struct timespec timeout;
   struct timespec* pTimeout = NULL;     // wait forever
   if (waitMs >= 0)
   {
      timeout.tv_sec = waitMs / 1000;
      timeout.tv_nsec = (waitMs % 1000) * 1000000L;
      pTimeout = &timeout;
   }
   // Dispatch one complete batch so the caller can run timers and other work.
   int nevents = kevent(mKqueueFd, NULL, 0, &mEvCache.front(), (int)mEvCache.size(), pTimeout);
   if (nevents < 0)
   {
      int err = errno;
      if (err==EINTR)
      {
         // signal handler (like alarm) broke loop. generally ok
         DebugLog(<<"kevent() broken by EINTR");
         nevents = 0;
      }
      else
      {
         CritLog(<<"kevent() failed: " << strError(err));
         abort();
      }
   }
   mEvCacheLen = nevents;     // for killCache()
   int ne;
   for (ne=0; ne < nevents; ne++)
   {
      const struct kevent& event = mEvCache[ne];
      if (event.filter == EVFILT_USER || event.ident == IMPL_KQUEUE_KilledIdent)
      {
         continue;      // queued errors (handled above), or killed by killCache()
      }
      int fd = (int)event.ident;
      resip_assert(fd>=0 && fd < (int)mItems.size());
      FdPollItemIf *item = mItems[fd].mItem;
      if (item == NULL)
      {
         /* this can happen if item was deleted after
          * event was generated in kernel, etc. */
         continue;
      }
      FdPollEventMask usrMask = (event.filter == EVFILT_READ) ? FPEM_Read : FPEM_Write;
      if (((event.flags & EV_EOF) && event.fflags != 0) || (event.flags & EV_ERROR))
      {
         // A peer that sent data and then reset the connection reports the
         // error at once, but the data is still in the socket buffer and
         // the owner (Connection) drops the connection on an error without
         // reading it. recv() returns the data before the failure, so, as
         // the epoll and poll groups do, while data is waiting and the
         // item reads, deliver Read only. The knote is
         // level-triggered, so the error comes on a later wait, once the
         // item has read the data. Both filters' events of this wait are
         // dropped, so that the other one is not delivered as an error.
         if ((mItems[fd].mFilters & FPEM_Read) &&
             hasUnreadData(fd))
         {
            usrMask = FPEM_Read;
            mEvCacheCur = ne;  // for killCache()
            killCache(fd);
            processItem(item, usrMask);
            item = NULL; // WATCHOUT: item may not exist anymore
            didsomething = true;
            continue;
         }
         // NOTE: fake read and write if error to encourage
         // apps to actually do something about it
         usrMask = FPEM_Error|FPEM_Read|FPEM_Write;
      }
      else
      {
         // A plain EV_EOF stays a Read (or Write): a hangup can still have
         // unread data; readers must drain it and close on EOF.
         // An earlier callback of this batch may have dropped the interest.
         usrMask &= mItems[fd].mFilters;
      }
      if (usrMask == 0)
      {
         continue;
      }
      mEvCacheCur = ne;  // for killCache()
      if (usrMask & FPEM_Error)
      {
         // The error callback gets Read and Write too: the other filter's
         // event of this fd in the batch would only repeat it
         killCache(fd);
      }
      processItem(item, usrMask);
      item = NULL; // WATCHOUT: item may not exist anymore
      didsomething = true;
   }
   mEvCacheLen = 0;
   mEvCacheCur = 0;
   return didsomething;
}

#endif // RESIP_POLL_IMPL_KQUEUE

/*****************************************************************
 *
 * Factory
 *
 *****************************************************************/

/*static*/FdPollGrp*
FdPollGrp::create(const char *implName)
{
   if ( implName==0 || implName[0]==0 || strcmp(implName,"event")==0 )
      implName = 0;     // pick the first (best) one supported
#ifdef RESIP_POLL_IMPL_EPOLL
   if ( implName==0 || strcmp(implName,"epoll")==0 )
   {
      return new FdPollImplEpoll();
   }
#endif
#ifdef RESIP_POLL_IMPL_KQUEUE
   if ( implName==0 || strcmp(implName,"kqueue")==0 )
   {
      return new FdPollImplKqueue();
   }
#endif
#ifdef RESIP_POLL_IMPL_POLL
   if ( implName==0 || strcmp(implName,"poll")==0 )
   {
      return new FdPollImplPoll();
   }
#endif
   if ( implName==0 || strcmp(implName,"fdset")==0 )
   {
      return new FdPollImplFdSet();
   }
   resip_assert(0);
   return NULL;
}

/*static*/const char*
FdPollGrp::getImplList()
{
   // .kw. this isn't really scalable approach if we get a lot of impls
   // but it works for now
   return "event"
#ifdef RESIP_POLL_IMPL_EPOLL
      "|epoll"
#endif
#ifdef RESIP_POLL_IMPL_KQUEUE
      "|kqueue"
#endif
      "|fdset"
#ifdef RESIP_POLL_IMPL_POLL
      "|poll"
#endif
      ;
}

/* ====================================================================
 * The Vovida Software License, Version 1.0
 *
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2000-2005 Jacob Butcher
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
 * 3. The names "VOCAL", "Vovida Open Communication Application Library",
 *    and "Vovida Open Communication Application Library (VOCAL)" must
 *    not be used to endorse or promote products derived from this
 *    software without prior written permission. For written
 *    permission, please contact vocal@vovida.org.
 *
 * 4. Products derived from this software may not be called "VOCAL", nor
 *    may "VOCAL" appear in their name, without prior written
 *    permission of Vovida Networks, Inc.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESSED OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, TITLE AND
 * NON-INFRINGEMENT ARE DISCLAIMED.  IN NO EVENT SHALL VOVIDA
 * NETWORKS, INC. OR ITS CONTRIBUTORS BE LIABLE FOR ANY DIRECT DAMAGES
 * IN EXCESS OF $1,000, NOR FOR ANY INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE
 * USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH
 * DAMAGE.
 *
 * vi: set shiftwidth=3 expandtab:
 */
