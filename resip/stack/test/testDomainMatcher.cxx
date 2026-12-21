// repro and DUM ask isMyDomain() whether a host belongs to them before they
// decide whether to challenge a request, which realm to challenge with, whether
// to strip a Proxy-Authorization header on the way out, and whether a route
// target counts as external.  ExtendedDomainMatcher answers that from the
// DomainSuffixes list, which stands for the domains it names and their
// subdomains, so an entry has to be matched a whole label at a time.

#include <iostream>

#include "resip/stack/BasicDomainMatcher.hxx"
#include "resip/stack/ExtendedDomainMatcher.hxx"
#include "rutil/Data.hxx"
#include "rutil/Logger.hxx"

using namespace resip;
using namespace std;

#define RESIPROCATE_SUBSYSTEM Subsystem::TEST

static int failures = 0;

static void
check(const Data& what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

static void
checkDomain(const DomainMatcher& matcher, const char* domain, bool expected)
{
   const Data what = Data(expected ? "mine:     " : "not mine: ") + domain;
   check(what, matcher.isMyDomain(domain) == expected);
}

static void
testExactDomains()
{
   cerr << "-- Domains, matched in full" << endl;
   ExtendedDomainMatcher matcher;
   matcher.addDomain("example.org");

   checkDomain(matcher, "example.org", true);
   checkDomain(matcher, "Example.ORG", true);
   checkDomain(matcher, "a.example.org", false);
   checkDomain(matcher, "notexample.org", false);
   checkDomain(matcher, "", false);

   matcher.removeDomain("example.org");
   checkDomain(matcher, "example.org", false);
}

static void
testDomainSuffixes()
{
   cerr << "-- DomainSuffixes, matched a label at a time" << endl;
   ExtendedDomainMatcher matcher;
   matcher.addDomainSuffix("example.org");

   checkDomain(matcher, "example.org", true);          // the entry itself
   checkDomain(matcher, "a.example.org", true);
   checkDomain(matcher, "A.Example.ORG", true);
   checkDomain(matcher, "a.b.example.org", true);

   checkDomain(matcher, "x.notexample.org", false);    // used to match
   checkDomain(matcher, "a.b.notexample.org", false);
   checkDomain(matcher, "notexample.org", false);
   checkDomain(matcher, "a.xample.org", false);
   checkDomain(matcher, "example.org.attacker.com", false);
   checkDomain(matcher, "org", false);
   checkDomain(matcher, "", false);

   matcher.removeDomainSuffix("example.org");
   checkDomain(matcher, "a.example.org", false);
}

static void
testDottedDomainSuffix()
{
   cerr << "-- a DomainSuffixes entry written with a leading dot" << endl;
   ExtendedDomainMatcher matcher;
   matcher.addDomainSuffix(".example.org");

   checkDomain(matcher, "a.example.org", true);
   checkDomain(matcher, "a.b.example.org", true);
   checkDomain(matcher, "x.notexample.org", false);
   checkDomain(matcher, "example.org", false);
}

int
main(int argc, char* argv[])
{
   Log::initialize(Log::Cerr, Log::Err, argv[0]);

   testExactDomains();
   testDomainSuffixes();
   testDottedDomainSuffix();

   cerr << (failures ? "FAILED" : "PASSED") << endl;
   return failures == 0 ? 0 : 1;
}

/* ====================================================================
 *
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
 * Copyright (c) 2026 Alhuda Khan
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
 */
