#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <cstdio>
#include <iostream>

#ifdef USE_SSL

// (resip's headers first: they include <windows.h>, whose wincrypt.h defines X509_NAME as a
// macro - which OpenSSL's headers undefine, if they come after it)
#include "resip/stack/ssl/Security.hxx"
#include "resip/stack/Contents.hxx"
#include "resip/stack/MultipartSignedContents.hxx"
#include "resip/stack/Pkcs7Contents.hxx"
#include "resip/stack/PlainContents.hxx"
#include "resip/stack/SecurityAttributes.hxx"
#include "rutil/BaseException.hxx"
#include "rutil/Data.hxx"
#include "rutil/Log.hxx"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pkcs7.h>
#include <openssl/x509.h>

#ifdef WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

using namespace resip;
using namespace std;

// Drives the failure exits of BaseSecurity's S/MIME paths, which take bodies
// straight off the wire: a plaintext whose MIME doesn't parse, at each of the
// three points in decrypt() a parse of it can throw from, and a signature that
// doesn't cover the body it came with.  Both leaked - decrypt() the plaintext
// buffer, checkSignature() the stack PKCS7_get0_signers() returns - and a leak
// is not a wrong answer, so what these cases are really for is the sanitizer CI
// job, which runs with detect_leaks=1.

static int failures = 0;

static void
check(const char* what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

// A certificate directory of the test's own, so that the generated test cert and
// key don't land in C:\sipCerts\ or ~/.sipCerts/ where the default Security()
// would put them.
static const Data certsDir("testSMIMEMalformed.certs/");
static const Data aor("smime@example.org");

static void
makeDir(const Data& dir)
{
#ifdef WIN32
   _mkdir(dir.c_str());
#else
   mkdir(dir.c_str(), 0700);
#endif
}

// Called at the start too, so that files left by an earlier run that stopped
// part way can't change the results
static void
removeTestFiles()
{
   remove((certsDir + "user_cert_" + aor + ".pem").c_str());
   remove((certsDir + "user_key_" + aor + ".pem").c_str());
#ifdef WIN32
   _rmdir(certsDir.c_str());
#else
   rmdir(certsDir.c_str());
#endif
}

// An application/pkcs7-mime body enveloped to aor's certificate carrying plaintext
// verbatim.  PKCS7_encrypt directly, because BaseSecurity::encrypt() takes a Contents
// and so can only ever produce a well formed MIME plaintext.
static Pkcs7Contents*
envelopeTo(Security& security, const Data& aor, const Data& plaintext)
{
   X509* cert = security.hasUserCert(aor) ? security.getUserCert(aor) : nullptr;
   if (!cert)
   {
      return nullptr;
   }

   Pkcs7Contents* body = nullptr;
   STACK_OF(X509)* certs = sk_X509_new_null();
   sk_X509_push(certs, cert);
   BIO* in = BIO_new_mem_buf((void*)plaintext.data(), (int)plaintext.size());
   PKCS7* pkcs7 = PKCS7_encrypt(certs, in, EVP_aes_128_cbc(), PKCS7_BINARY | PKCS7_NOCERTS);
   if (pkcs7)
   {
      BIO* out = BIO_new(BIO_s_mem());
      i2d_PKCS7_bio(out, pkcs7);
      char* der = nullptr;
      long len = BIO_get_mem_data(out, &der);
      body = new Pkcs7Contents(Data(der, (Data::size_type)len));
      BIO_free(out);
      PKCS7_free(pkcs7);
   }
   BIO_free(in);
   sk_X509_free(certs);
   return body;
}

static bool
decryptThrows(Security& security, const Data& aor, const Data& plaintext)
{
   Pkcs7Contents* body = envelopeTo(security, aor, plaintext);
   if (!body)
   {
      return false;
   }

   bool threw = false;
   Contents* decrypted = nullptr;
   try
   {
      decrypted = security.decrypt(aor, body);
   }
   catch (const BaseException&)
   {
      threw = true;
   }
   delete decrypted;
   delete body;
   return threw;
}

int
main(int, char**)
{
   Log::initialize(Log::Cout, Log::None, "testSMIMEMalformed");

   removeTestFiles();
   makeDir(certsDir);

   Security security(certsDir, BaseSecurity::StrongestSuite);
   security.generateUserCert(aor);
   check("a certificate and key to work with",
         security.hasUserCert(aor) && security.hasUserPrivateKey(aor));
   if (!security.hasUserCert(aor) || !security.hasUserPrivateKey(aor))
   {
      removeTestFiles();
      return 1;
   }

   // decrypt(): no Content-Type anywhere in the plaintext, so the walk over it runs
   // off the end and throws with the buffer still unowned
   check("decrypt rejects a plaintext with no Content-Type",
         decryptThrows(security, aor, Data("not a mime body at all")));

   // decrypt(): Content-Type is there and the Contents gets built, then the header
   // without a colon throws from preParseHeaders, after the buffer changed hands
   check("decrypt rejects a plaintext whose headers don't parse",
         decryptThrows(security, aor, Data("Content-Type: text/plain\r\nbroken\r\n\r\nhi")));

   // decrypt(): the Content-Type is well formed and so are the headers, so the
   // Contents is built and preParseHeaders is already past; what doesn't parse is
   // the body, and the only thing that touches it before the return is the
   // getBodyData() in the InfoLog, so this case needs Info logging on to reach it
   {
      Log::setLevel(Log::Info);
      check("decrypt rejects a plaintext whose body doesn't parse",
            decryptThrows(security, aor,
                          Data("Content-Type: multipart/mixed; boundary=xyz\r\n"
                               "\r\n"
                               "no boundary anywhere in here")));
      Log::setLevel(Log::None);
   }

   // decrypt(): and a well formed plaintext still comes back
   {
      Pkcs7Contents* body = envelopeTo(security, aor, Data("Content-Type: text/plain\r\n\r\nhello"));
      Contents* decrypted = nullptr;
      try
      {
         decrypted = body ? security.decrypt(aor, body) : nullptr;
      }
      catch (const BaseException& e)
      {
         cerr << "decrypt threw on a well formed plaintext: " << e << endl;
      }
      check("decrypt accepts a well formed plaintext",
            decrypted && decrypted->getBodyData() == "hello");
      delete decrypted;
      delete body;
   }

   // checkSignature(): its own signature, which verifies
   {
      PlainContents plain("hello");
      MultipartSignedContents* multi = security.sign(aor, &plain);
      check("sign made a multipart/signed body", multi && multi->parts().size() == 2);
      if (multi && multi->parts().size() == 2)
      {
         Data signedBy;
         SignatureStatus sigStat = SignatureNone;
         // The return is a reference into multi.  Don't delete it.
         Contents* verified = security.checkSignature(multi, &signedBy, &sigStat);
         check("checkSignature accepts a signature over the body it came with",
               verified && sigStat == SignatureSelfSigned);
      }
      delete multi;
   }

   // checkSignature(): the signer still matches a certificate we hold, so
   // PKCS7_get0_signers() hands back a stack, but the signature covers other bytes
   {
      PlainContents plain("hello");
      MultipartSignedContents* multi = security.sign(aor, &plain);
      if (multi && multi->parts().size() == 2)
      {
         delete multi->parts().front();
         multi->parts().front() = new PlainContents("tampered");

         Data signedBy;
         SignatureStatus sigStat = SignatureNone;
         Contents* verified = security.checkSignature(multi, &signedBy, &sigStat);
         check("checkSignature rejects a signature that covers other bytes",
               verified && sigStat == SignatureIsBad);
      }
      delete multi;
   }

   removeTestFiles();

   cerr << (failures ? "FAILED" : "all ok") << endl;
   return failures ? 1 : 0;
}

#else

int
main(int, char**)
{
   std::cerr << "testSMIMEMalformed: built without SSL, nothing to check" << std::endl;
   return 0;
}

#endif

/* ====================================================================
 *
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
 *
 */
