// Tests for the request filter store: text that a filter's regex takes from a
// request must reach an SQL Query action as a value, never as part of the query.

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <iostream>
#include <memory>
#include <vector>

#include "resip/stack/SipMessage.hxx"
#include "rutil/Data.hxx"
#include "rutil/Log.hxx"
#include "repro/AbstractDb.hxx"
#include "repro/FilterStore.hxx"

using namespace resip;
using namespace repro;

namespace
{

int gFailures = 0;

#define CHECK(cond) \
   do { \
      if(!(cond)) \
      { \
         gFailures++; \
         std::cerr << __FILE__ << ":" << __LINE__ << ": check failed: " #cond << std::endl; \
      } \
   } while(0)

// Accepts every write and holds nothing: FilterStore has its own copy
class EmptyDb : public AbstractDb
{
   public:
      bool isSane() override { return true; }

   private:
      bool dbWriteRecord(const Table, const Data&, const Data&) override { return true; }
      bool dbReadRecord(const Table, const Data&, Data&) const override { return false; }
      void dbEraseRecord(const Table, const Data&, bool) override {}
      Data dbNextKey(const Table, bool) override { return Data::Empty; }
      bool dbNextRecord(const Table, const Data&, Data&, bool, bool) override { return false; }
      bool dbBeginTransaction(const Table) override { return true; }
      bool dbCommitTransaction(const Table) override { return true; }
      bool dbRollbackTransaction(const Table) override { return true; }
};

struct Result
{
   bool matched;
   short action;
   Data actionData;
   std::vector<Data> values;
};

// Runs a request through a single filter on the From and Subject headers
Result
run(const Data& fromUser, const Data& subject, const Data& subjectRegex, short action, const Data& actionData)
{
   EmptyDb db;
   FilterStore store(db);
   CHECK(store.addFilter("From", "sip:([^@]*)@([^>]*)", subjectRegex.empty() ? "" : "Subject", subjectRegex,
                         "INVITE", "", action, actionData, 1));

   const Data text("INVITE sip:bob@example.com SIP/2.0\r\n"
                   "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=z9hG4bK-filter\r\n"
                   "Max-Forwards: 70\r\n"
                   "To: <sip:bob@example.com>\r\n"
                   "From: <sip:" + fromUser + "@example.org>;tag=1\r\n"
                   "Call-ID: filter\r\n"
                   "CSeq: 1 INVITE\r\n"
                   "Subject: " + subject + "\r\n"
                   "Content-Length: 0\r\n"
                   "\r\n");
   std::unique_ptr<SipMessage> msg(SipMessage::make(text, true /* isExternal */));
   Result result;
   result.action = -1;
   result.matched = store.process(*msg, result.action, result.actionData, result.values);
   return result;
}

std::vector<Data>
values(const Data& first, const Data& second)
{
   std::vector<Data> ret;
   ret.push_back(first);
   ret.push_back(second);
   return ret;
}

void
testQuery()
{
   const Data query("SELECT r FROM t WHERE u='$11' AND d='$12'");
   const Data queryTemplate("SELECT r FROM t WHERE u='?' AND d='?'");

   Result result = run("alice", "", "", FilterStore::SQLQuery, query);
   CHECK(result.matched && result.action == FilterStore::SQLQuery);
   CHECK(result.actionData == queryTemplate);
   CHECK(result.values == values("alice", "example.org"));

   // SQL in the request doesn't change the query
   const Data injection("x'/**/UNION/**/SELECT/**/passwordHash/**/FROM/**/users#");
   result = run(injection, "", "", FilterStore::SQLQuery, query);
   CHECK(result.matched);
   CHECK(result.actionData == queryTemplate);
   CHECK(result.values == values(injection, "example.org"));

   // Values go in the order of the query, more than once if it asks for that,
   // and replacement strings and ? in the request are only text
   result = run("$21?", "a $11", "(.*)", FilterStore::SQLQuery, "SELECT '$21', '$11', '$21'");
   CHECK(result.matched);
   CHECK(result.actionData == "SELECT '?', '?', '?'");
   CHECK(result.values.size() == 3 && result.values[0] == "a $11" &&
         result.values[1] == "$21?" && result.values[2] == "a $11");

   // A ? in the query is kept, and so is a $ that isn't a replacement string
   result = run("alice", "", "", FilterStore::SQLQuery, "SELECT '?', '$13', '$', '$1");
   CHECK(result.matched);
   CHECK(result.actionData == "SELECT '\?\?', '$13', '$', '$1");
   CHECK(result.values.empty());

   // The second condition still has to match
   result = run("alice", "hello", "^bye", FilterStore::SQLQuery, query);
   CHECK(!result.matched);
}

void
testReject()
{
   // Other actions get the text itself
   const Result result = run("alice", "", "", FilterStore::Reject, "403, Blocked $11?");
   CHECK(result.matched && result.action == FilterStore::Reject);
   CHECK(result.actionData == "403, Blocked alice?");
   CHECK(result.values.empty());
}

}

int
main(int argc, char** argv)
{
   Log::initialize(Log::Cout, argc > 1 ? Log::toLevel(argv[1]) : Log::Warning, argv[0]);

   testQuery();
   testReject();

   if(gFailures != 0)
   {
      std::cerr << "testFilterStore: " << gFailures << " check(s) failed" << std::endl;
      return 1;
   }
   std::cout << "testFilterStore: OK" << std::endl;
   return 0;
}

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2000 Vovida Networks, Inc.  All rights reserved.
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
 * ====================================================================
 */
