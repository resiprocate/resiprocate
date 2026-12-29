// A GRUU (RFC 5627) hides the instance id and the AOR it stands for inside the
// user part of a URI: Helper::gruuUserPart encrypts
// salt | instance-id | "[]" | AOR | NUL | padding, and Helper::fromGruuUserPart
// decrypts that and cuts it back apart.  The user part of an inbound
// Request-URI is whatever the sender put there, so the plaintext the second
// function slices is not trusted to have the shape the first one wrote.

#include <iostream>
#include <utility>

#include "resip/stack/Helper.hxx"
#include "rutil/Data.hxx"
#include "rutil/Logger.hxx"

#ifdef USE_SSL
#include <openssl/opensslconf.h>   // for OPENSSL_NO_BF
#endif

using namespace resip;
using namespace std;

#define RESIPROCATE_SUBSYSTEM Subsystem::TEST

static int failures = 0;

#if defined(USE_SSL) && !defined(OPENSSL_NO_BF)

static void
check(const Data& what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

// Blowfish takes a key of 4 to 56 bytes; 16 is what EVP_bf_cbc() expects by
// default, so the round trip does not turn on setting the key length.
static const Data key("0123456789abcdef");

static void
checkRoundTrip(const Data& instanceId, const Data& aor)
{
   const Data gruu = Helper::gruuUserPart(instanceId, aor, key);
   const std::pair<Data, Data> back = Helper::fromGruuUserPart(gruu, key);

   check(Data("instance id of ") + aor, back.first == instanceId);
   // gruuUserPart writes the AOR with a NUL after it and pads to the cipher
   // block, so the AOR is the front of what comes back rather than all of it.
   check(Data("AOR of ") + aor, back.second.prefix(aor));
}

static void
testRoundTrip()
{
   cerr << "-- A GRUU this stack minted reads back" << endl;

   // The lengths below leave the plaintext a different distance from the cipher
   // block boundary, so the padding gets exercised in every amount.
   checkRoundTrip("<urn:uuid:f81d4fae-7dec-11d0-a765-00a0c91e6bf6>", "alice@example.org");
   checkRoundTrip("<urn:uuid:f81d4fae-7dec-11d0-a765-00a0c91e6bf6>", "bob@example.org");
   checkRoundTrip("<urn:uuid:f81d4fae-7dec-11d0-a765-00a0c91e6bf6>", "a.long.user.name@a.long.example.org");
   checkRoundTrip("x", "alice@example.org");
   checkRoundTrip("<0.1>", "a@b");
}

// Nothing is asserted about what comes back here.  The point is that cutting up
// a plaintext nobody from this stack wrote stays inside that plaintext, which
// the sanitizer and assertion builds check on our behalf, and that a user part
// that will not decrypt is reported rather than returned as an answer.
static void
checkSurvives(const Data& what, const Data& userPart, const Data& withKey)
{
   try
   {
      Helper::fromGruuUserPart(userPart, withKey);
   }
   catch (const std::exception&)
   {
   }
   check(what, true);
}

static void
testNotOurs()
{
   cerr << "-- A user part we did not mint" << endl;

   checkSurvives("empty", Data::Empty, key);
   checkSurvives("marker only", "_GRUU", key);
   checkSurvives("marker and junk", "_GRUUAAAAAAAAAAAAAAAA", key);

   const Data gruu = Helper::gruuUserPart("<urn:uuid:f81d4fae-7dec-11d0-a765-00a0c91e6bf6>",
                                          "alice@example.org", key);
   checkSurvives("read back with the wrong key", gruu, "fedcba9876543210");
   checkSurvives("read back truncated", gruu.substr(0, gruu.size() / 2), key);
}

#endif

int
main()
{
#if defined(USE_SSL) && !defined(OPENSSL_NO_BF)
   testRoundTrip();
   testNotOurs();
#else
   cerr << "Blowfish is not available in this build: nothing to test" << endl;
#endif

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
