// Security keeps each certificate and key in a file named after the AOR or
// domain it belongs to.  Those names can come from the network (the Request-URI
// of a certificate SUBSCRIBE, the domain on the WebAdmin cert page, the names
// in a TLS peer's certificate), and '/' is legal in the user part of a SIP URI,
// so a name must not be able to reach a file outside the certificate directory.
// Names can also contain characters Windows doesn't allow in a file name (the
// ':' before a port or in an IPv6 address, '*' in the user part); those must
// still be stored and found again, including by preload().

#include <cstdio>
#include <fstream>
#include <iostream>

#ifdef USE_SSL

#include <openssl/ssl.h>

#include "resip/stack/ssl/Security.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/Data.hxx"
#include "rutil/FileSystem.hxx"
#include "rutil/Log.hxx"

#ifdef WIN32
#include <direct.h>
#include <share.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

using namespace resip;
using namespace std;

static int failures = 0;

static void
check(const char* what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

static void
makeDir(const Data& dir)
{
#ifdef WIN32
   _mkdir(dir.c_str());
#else
   mkdir(dir.c_str(), 0700);
#endif
}

static void
removeDir(const Data& dir)
{
#ifdef WIN32
   _rmdir(dir.c_str());
#else
   rmdir(dir.c_str());
#endif
}

static bool
fileExists(const Data& name)
{
   std::ifstream f(name.c_str(), std::ios::binary);
   return f.is_open();
}

// A folder named with UTF-8 bytes (accented Latin letters), which Windows reads
// as UTF-8 and not in the ANSI code page.  The fixtures are made and checked
// with the test's own calls, not with the code under test.
static const Data utf8Dir(Data("testSecurityPemPath.certs/") + "\xc3\xa0" "cc\xc3\xa8" "ntat\xc3\xa9" + "/");

#ifdef WIN32
static std::wstring
utf8Wide(const Data& utf8)
{
   std::wstring w;
   const int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), 0, 0);
   if (len > 0)
   {
      w.resize((size_t)len);
      MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &w[0], len);
   }
   return w;
}
#endif

static void
makeDirU(const Data& dir)
{
#ifdef WIN32
   CreateDirectoryW(utf8Wide(dir).c_str(), 0);
#else
   mkdir(dir.c_str(), 0700);
#endif
}

static void
removeDirU(const Data& dir)
{
#ifdef WIN32
   RemoveDirectoryW(utf8Wide(dir).c_str());
#else
   rmdir(dir.c_str());
#endif
}

static void
removeFileU(const Data& name)
{
#ifdef WIN32
   DeleteFileW(utf8Wide(name).c_str());
#else
   remove(name.c_str());
#endif
}

static FILE*
openU(const Data& name, const char* mode)
{
#ifdef WIN32
   std::wstring m;
   for (const char* c = mode; *c; ++c)
   {
      m += (wchar_t)*c;
   }
   return _wfsopen(utf8Wide(name).c_str(), m.c_str(), _SH_DENYNO);
#else
   return fopen(name.c_str(), mode);
#endif
}

static bool
fileExistsU(const Data& name)
{
   FILE* f = openU(name, "rb");
   if (f)
   {
      fclose(f);
   }
   return f != 0;
}

// Copies a file; false if it can't be read or written
static bool
copyFileU(const Data& from, const Data& to)
{
   FILE* in = openU(from, "rb");
   if (!in)
   {
      return false;
   }
   Data bytes;
   char chunk[1024];
   size_t n;
   while ((n = fread(chunk, 1, sizeof(chunk), in)) > 0)
   {
      bytes.append(chunk, (Data::size_type)n);
   }
   fclose(in);
   FILE* out = openU(to, "wb");
   if (!out)
   {
      return false;
   }
   const bool ok = fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size();
   return fclose(out) == 0 && ok;
}

// Shows what is in the root store, which has no public accessor
class RootCountSecurity : public Security
{
   public:
      RootCountSecurity(const Data& path) : Security(path, BaseSecurity::StrongestSuite) {}
      int rootCount() const
      {
         return sk_X509_OBJECT_num(X509_STORE_get0_objects(mRootSslCerts));
      }
};

static const Data utf8Aor("carol@example.org");
static const Data utf8CertFile(utf8Dir + "user_cert_" + utf8Aor + ".pem");
static const Data utf8KeyFile(utf8Dir + "user_key_" + utf8Aor + ".pem");
static const Data utf8RootFile(utf8Dir + "ca_root.pem");

static const Data base("testSecurityPemPath.certs/");
static const Data certs(base + "certs/");
static const Data outsideAor("outside@example.org");
static const Data outsideFile(base + "user_cert_" + outsideAor + ".pem");
static const Data planted(base + "planted@example.org.pem");
static const Data aor("alice@example.org");
static const Data namesDir(base + "names/");

// Called at the start too, so that files left by an earlier run that stopped
// part way can't change the results
static void
removeTestFiles()
{
   removeFileU(utf8CertFile);
   removeFileU(utf8KeyFile);
   removeFileU(utf8RootFile);
   removeDirU(utf8Dir);
   try
   {
      FileSystem::Directory dir(namesDir);
      for (FileSystem::Directory::iterator it = dir.begin(); it != dir.end(); ++it)
      {
         if (*it != "." && *it != "..")
         {
            remove((namesDir + *it).c_str());
         }
      }
   }
   catch (...)
   {
      // No directory yet
   }
   removeDir(namesDir);
   remove(outsideFile.c_str());
   remove((base + "user_key_" + outsideAor + ".pem").c_str());
   remove(planted.c_str());
   remove((certs + "user_cert_" + aor + ".pem").c_str());
   remove((certs + "user_key_" + aor + ".pem").c_str());
   removeDir(certs + "user_cert_x");
   removeDir(certs + "domain_cert_x");
   removeDir(certs);
   removeDir(base);
}

int
main(int, char**)
{
   Log::initialize(Log::Cout, Log::None, "testSecurityPemPath");

   removeTestFiles();
   makeDir(base);
   makeDir(certs);
   // Where the name starts with "x/", the first path component is
   // "user_cert_x" (or "domain_cert_x").  Create it so that "../" resolves on
   // POSIX too, not only on Windows, which removes "dir/.." without looking
   // at the directory.
   makeDir(certs + "user_cert_x");
   makeDir(certs + "domain_cert_x");

   // A certificate outside the certificate directory
   {
      Security writer(base, BaseSecurity::StrongestSuite);
      writer.generateUserCert(outsideAor, 1 /* expireDays */, 1024 /* keyLen */);
   }
   check("control: certificate written outside the certificate directory", fileExists(outsideFile));

   Security security(certs, BaseSecurity::StrongestSuite);

   // Names that are a single file in the certificate directory still work
   security.generateUserCert(aor, 1, 1024);
   check("certificate for an ordinary AOR is written", fileExists(certs + "user_cert_" + aor + ".pem"));
   {
      Security reader(certs, BaseSecurity::StrongestSuite);
      check("certificate for an ordinary AOR is read back", reader.hasUserCert(aor));
      check("private key for an ordinary AOR is read back", reader.hasUserPrivateKey(aor));
   }

   // Reading: certs/user_cert_x/../../user_cert_outside@example.org.pem
   check("'/' in a name does not read a certificate outside the directory",
         !security.hasUserCert("x/../../user_cert_" + outsideAor));
   check("'\\' in a name does not read a certificate outside the directory",
         !security.hasUserCert("x\\..\\..\\user_cert_" + outsideAor));

   // Writing: certs/user_cert_x/../../planted@example.org.pem
   security.generateUserCert("x/../../planted@example.org", 1, 1024);
   check("'/' in a name does not write a file outside the directory", !fileExists(planted));

   // A TLS domain with no certificate or key file configured is loaded from
   // certs/domain_cert_x/../../user_cert_outside@example.org.pem, the
   // certificate outside the directory.  Loading the key from the same kind
   // of path fails either way, but the certificate must not be loaded first.
   {
      const Data domain("x/../../user_cert_" + outsideAor);
      Security domainSecurity(certs, BaseSecurity::StrongestSuite);
      bool threw = false;
      try
      {
         SSL_CTX_free(domainSecurity.createDomainCtx(TLS_method(), domain, Data::Empty, Data::Empty, Data::Empty));
      }
      catch (const BaseSecurity::Exception&)
      {
         threw = true;
      }
      check("'/' in a TLS domain is refused", threw);
      check("'/' in a TLS domain does not load a certificate outside the directory",
            !domainSecurity.hasDomainCert(domain));
   }

   // Names with characters Windows doesn't allow in a file name are stored
   // under an encoded file name there, and preload() turns it back into the
   // name.  The certificate is stored under the AOR that generateUserCert
   // takes from the URI.
   makeDir(namesDir);
   {
      const char* names[] = { "alice@example.org:5070",
                              "bob@[2001:db8::1]:5070",
                              "a*b@example.org",
                              "c%23d@example.org" };
      Security writer(namesDir, BaseSecurity::StrongestSuite);
      for (const char* n : names)
      {
         writer.generateUserCert(n, 1, 1024);
      }

      Security reader(namesDir, BaseSecurity::StrongestSuite);
      Security preloaded(namesDir, BaseSecurity::StrongestSuite);
      preloaded.preload();
      for (const char* n : names)
      {
         const Data stored(Uri(Data("sip:") + n).getAor());
         check((Data("certificate is read back for ") + stored).c_str(), reader.hasUserCert(stored));
         check((Data("private key is read back for ") + stored).c_str(), reader.hasUserPrivateKey(stored));
         // getUserCert only looks in memory, so this shows preload() found it
         check((Data("certificate is preloaded for ") + stored).c_str(), preloaded.getUserCert(stored) != nullptr);
      }
#ifdef WIN32
      check("':' is written as %3A on Windows",
            fileExists(namesDir + "user_cert_alice@example.org%3A5070.pem"));
#endif
   }

   // A folder whose name is UTF-8 that is not in the ANSI code page of a
   // Western Windows.  What Security writes there is what it reads back.
   makeDirU(base);
   makeDirU(utf8Dir);
   {
      Security writer(utf8Dir, BaseSecurity::StrongestSuite);
      writer.generateUserCert(utf8Aor, 1, 1024);
   }
   check("certificate is written under a UTF-8 folder name", fileExistsU(utf8CertFile));
   check("private key is written under a UTF-8 folder name", fileExistsU(utf8KeyFile));
   {
      Security reader(utf8Dir, BaseSecurity::StrongestSuite);
      check("certificate is read back from a UTF-8 folder name", reader.hasUserCert(utf8Aor));
      check("private key is read back from a UTF-8 folder name", reader.hasUserPrivateKey(utf8Aor));
      Security preloaded(utf8Dir, BaseSecurity::StrongestSuite);
      preloaded.preload();
      check("certificate is preloaded from a UTF-8 folder name", preloaded.getUserCert(utf8Aor) != nullptr);
   }
   // A self-signed certificate is its own root: copy the one written in the
   // ASCII folder at the start, so that this fixture doesn't depend on the
   // code under test, to a file without the prefix preload() recognises
   check("fixture: root certificate file", copyFileU(outsideFile, utf8RootFile));
   {
      RootCountSecurity roots(utf8Dir);
      const int before = roots.rootCount();
      roots.addCAFile(utf8RootFile);
      roots.preload();
      check("addCAFile with a UTF-8 path loads the root certificate", roots.rootCount() == before + 1);
   }

   removeTestFiles();

   cerr << (failures == 0 ? "\nall checks passed\n" : "\nFAILURES\n");
   return failures == 0 ? 0 : -1;
}

#else // USE_SSL

int
main(int, char**)
{
   // The certificate store is only built with SSL, so there is nothing to check.
   return 0;
}

#endif // USE_SSL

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
