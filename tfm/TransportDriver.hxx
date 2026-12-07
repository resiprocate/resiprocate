#ifndef TransportDriver_hxx
#define TransportDriver_hxx

#include "resip/stack/TimerQueue.hxx"

#include <sys/types.h>
#include <vector>
#include <map>
#include <memory>

//#ifndef WIN32
//#include <sys/select.h> // posix
//#endif

namespace resip
{
    class Transport;
}

// Processes the test clients (DUM user agents, raw SIP and STUN end points) from the thread that
// runs the tests: SequenceSet does so while it waits for an event, and waitMs() while a test
// waits.  So the test thread is the only one that touches a DUM or an end point, as DUM expects,
// and actions and matching need no locks.  The SIP stacks and the proxy under test still run in
// threads of their own.
class TransportDriver
{
   public:
      class Client
      {
         public:
            virtual ~Client()=0;
            virtual void process(resip::FdSet& fdset) = 0;
            virtual void registerWithTransportDriver();
            virtual void unregisterFromTransportDriver();
            virtual void buildFdSet(resip::FdSet& fdset) = 0;
            virtual resip::Transport* getTransport() { return 0; }
      };
      
      void addClient(Client* client);
      void removeClient(Client* client);
      resip::Transport* getClientTransport(unsigned int transportKey);
      static TransportDriver& instance();

      // One pass over the clients, after waiting at most maxWaitMs for one of their sockets.  Only
      // from the test thread, and not from inside a client.
      void pump(unsigned int maxWaitMs);

      // Wait ms milliseconds, processing the clients meanwhile.  Use this rather than a plain sleep
      // in a test: nothing else processes them.
      static void waitMs(unsigned int ms);

      // How long one pass waits for a socket when there is nothing sooner to do.  DUM has no
      // socket here, so this is also how often a DUM is polled when nothing else is happening.
      static const unsigned int DefaultWaitMs = 25;

   private:
      //Singleton, don't call
      friend class std::unique_ptr<TransportDriver>;      
      TransportDriver();
      ~TransportDriver();

      // build the FD set to use in a select to find out when process bust be called again
      void buildFdSet(resip::FdSet& fdset);
      
      void process(unsigned int maxWaitMs);

      unsigned int mNextTransportKey;
      std::vector<Client*> mClients;
      typedef std::map<unsigned int, resip::Transport*> TransportMap;
      TransportMap mTransports;
      bool mPumping;
};

#endif

// Copyright 2005 Purplecomm, Inc.
/*
  Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
  Copyright (c) 2005, PurpleComm, Inc.
  All rights reserved.

  Redistribution and use in source and binary forms, with or without modification,
  are permitted provided that the following conditions are met:

  * Redistributions of source code must retain the above copyright notice, this
    list of conditions and the following disclaimer.
  * Redistributions in binary form must reproduce the above copyright notice,
    this list of conditions and the following disclaimer in the documentation
    and/or other materials provided with the distribution.
  * Neither the name of PurpleComm, Inc. nor the names of its contributors may
    be used to endorse or promote products derived from this software without
    specific prior written permission.

  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
  DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE LIABLE
  FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
  DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
  SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
  CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
  OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/
