// Paths are UTF-8 on Windows (see FileSystem::fopen).  The fixtures are named
// with the UTF-8 bytes of an accented Latin name and of a Chinese name; the
// second one is not in the ANSI code page of a Western Windows.  The test
// creates and checks its fixtures with its own code, not with the code under
// test: the wide Windows API with a local conversion, or the POSIX calls.

#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

#ifdef WIN32
#include <direct.h>
#include <io.h>
#include <share.h>
// <windows.h> comes with the rutil headers below, after <winsock2.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include "rutil/ConfigParse.hxx"
#include "rutil/Data.hxx"
#include "rutil/DataException.hxx"
#include "rutil/FileSystem.hxx"
#include "rutil/Log.hxx"
#include "rutil/Logger.hxx"

#define RESIPROCATE_SUBSYSTEM Subsystem::SIP

using namespace resip;
using namespace std;

static int failures = 0;

static void
check(const char* what, bool cond)
{
   cerr << (cond ? "ok   " : "FAIL ") << what << endl;
   if (!cond) ++failures;
}

// "accented" and "chinese" as UTF-8 bytes
static const char* accented = "\xc3\xa0" "cc\xc3\xa8" "ntat\xc3\xa9";
static const char* chinese = "\xe4\xb8\xad\xe6\x96\x87";

static const Data base("testFileSystem.tmp/");
static const Data accentedDir(base + accented + "/");
static const Data caFile(accentedDir + "ca.pem");
static const Data chineseFile(base + chinese + ".pem");
static const Data chineseInDir(accentedDir + chinese + ".pem");
static const Data emptyFile(accentedDir + "empty.pem");
static const Data newFile(accentedDir + "new.pem");
static const Data subDir(accentedDir + "sub");
static const Data newDir(accentedDir + "new_dir");
static const Data configFile(accentedDir + "test.config");
static const Data logFile(accentedDir + "test.log");
static const Data logFileOld(accentedDir + "test.log.old");
static const Data streamFile(accentedDir + "stream.pem");
static const Data renamedFile(accentedDir + chinese + ".renamed");
static const Data keyFile(accentedDir + "key.pem");

// The folder U+00C3 U+00A9, written here as UTF-8. In code page 1252 its name
// is the two bytes C3 A9, which are also the UTF-8 of U+00E9: a path with
// those bytes reaches it only through the ANSI fallback.
static const Data ansiFixtureDir(base + "\xc3\x83\xc2\xa9");
static const Data ansiPathDir(base + "\xc3\xa9");

class TestConfigParse : public ConfigParse
{
   public:
      virtual void printHelpText(int, char**) {}
};

// Binary content: CR LF and a NUL must come back unchanged
static const Data content("-----BEGIN\r\nab\0cd\r\n-----END\r\n", 29);

#ifdef WIN32
static std::wstring
wide(const Data& utf8)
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
makeDir(const Data& dir)
{
#ifdef WIN32
   CreateDirectoryW(wide(dir).c_str(), 0);
#else
   mkdir(dir.c_str(), 0700);
#endif
}

static void
removeDir(const Data& dir)
{
#ifdef WIN32
   RemoveDirectoryW(wide(dir).c_str());
#else
   rmdir(dir.c_str());
#endif
}

static void
removeFile(const Data& name)
{
#ifdef WIN32
   DeleteFileW(wide(name).c_str());
#else
   remove(name.c_str());
#endif
}

static FILE*
openFile(const Data& name, const char* mode)
{
#ifdef WIN32
   std::wstring m;
   for (const char* c = mode; *c; ++c)
   {
      m += (wchar_t)*c;
   }
   return _wfsopen(wide(name).c_str(), m.c_str(), _SH_DENYNO);
#else
   return fopen(name.c_str(), mode);
#endif
}

static bool
writeFile(const Data& name, const Data& data)
{
   FILE* f = openFile(name, "wb");
   if (!f)
   {
      return false;
   }
   const bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
   return fclose(f) == 0 && ok;
}

static bool
isDirectory(const Data& name)
{
#ifdef WIN32
   const DWORD attributes = GetFileAttributesW(wide(name).c_str());
   return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
   struct stat st;
   return stat(name.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

#ifndef WIN32
// The permission bits of a file, or 0 if it cannot be read
static mode_t
fileMode(const Data& name)
{
   struct stat st;
   return stat(name.c_str(), &st) == 0 ? (st.st_mode & 07777) : 0;
}
#endif

static bool
fileExists(const Data& name)
{
   FILE* f = openFile(name, "rb");
   if (f)
   {
      fclose(f);
   }
   return f != 0;
}

// Called at the start too, so that files left by an earlier run that stopped
// part way can't change the results
static void
removeTestFiles()
{
   removeFile(caFile);
   removeFile(chineseInDir);
   removeFile(emptyFile);
   removeFile(newFile);
   removeFile(configFile);
   removeFile(logFile);
   removeFile(logFileOld);
   removeFile(streamFile);
   removeFile(renamedFile);
   removeFile(keyFile);
   removeFile(ansiFixtureDir + "/a.pem");
   removeFile(ansiFixtureDir + "/b.pem");
   removeFile(ansiFixtureDir + "/c.pem");
   removeDir(ansiFixtureDir + "/sub");
   removeDir(ansiFixtureDir);
   removeDir(subDir);
   removeDir(newDir);
   removeDir(accentedDir);
   removeFile(chineseFile);
   removeDir(base);
}

static bool
readsBack(const Data& name, const Data& expected)
{
   try
   {
      return Data::fromFile(name) == expected;
   }
   catch (const DataException&)
   {
      return false;
   }
}

int
main()
{
   removeTestFiles();
   makeDir(base);
   makeDir(accentedDir);
   check("fixture: file in the accented folder", writeFile(caFile, content));
   check("fixture: Chinese file name", writeFile(chineseFile, content));
   check("fixture: empty file", writeFile(emptyFile, Data::Empty));

   // T1 and T2
   check("fromFile reads a file in a folder with an accented name", readsBack(caFile, content));
   check("fromFile reads a file with a Chinese name", readsBack(chineseFile, content));

#ifdef WIN32
   // T3: the same file by its name in the ANSI code page
   {
      const std::wstring w = wide(base + accented);
      char acp[MAX_PATH];
      BOOL usedDefault = FALSE;
      const int len = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w.c_str(), (int)w.size(),
                                          acp, (int)sizeof(acp) - 1, 0, &usedDefault);
      if (len <= 0 || usedDefault)
      {
         cerr << "skip fromFile with the ANSI code page path: the name is not in the code page" << endl;
      }
      else
      {
         const Data acpPath(acp, (Data::size_type)len);
         check("fromFile still reads a path that is not UTF-8 (ANSI code page bytes)",
               readsBack(acpPath + "/ca.pem", content));
      }
   }
#endif

   // T4
   {
      bool threw = false;
      try
      {
         Data::fromFile(accentedDir + "missing.pem");
      }
      catch (const DataException&)
      {
         threw = true;
      }
      check("fromFile of a missing file throws DataException", threw);
   }
   check("fromFile of an empty file is empty", readsBack(emptyFile, Data::Empty));

   // T5
   {
      FILE* f = FileSystem::fopen(newFile, "wb");
      check("FileSystem::fopen creates a file in the accented folder", f != 0);
      if (f)
      {
         fwrite(content.data(), 1, content.size(), f);
         fclose(f);
      }
      check("the new file is found under its UTF-8 name", fileExists(newFile));
      check("the new file has the content written", readsBack(newFile, content));
      FILE* missing = FileSystem::fopen(accentedDir + "none/x.pem", "rb");
      check("FileSystem::fopen of a missing file returns 0", missing == 0);
      if (missing)
      {
         fclose(missing);
      }
   }

   // T6: the folder is listed with UTF-8 names
   makeDir(subDir);
   check("fixture: Chinese file name in the accented folder", writeFile(chineseInDir, content));
   {
      FileSystem::Directory dir(accentedDir);
      bool foundCa = false;
      bool foundChinese = false;
      bool subIsDirectory = false;
      bool filesReadable = true;
      for (FileSystem::Directory::iterator it = dir.begin(); it != dir.end(); ++it)
      {
         const Data name(*it);
         if (name == "." || name == "..")
         {
            continue;
         }
         if (name == "ca.pem")
         {
            foundCa = true;
         }
         if (name == Data(chinese) + ".pem")
         {
            foundChinese = true;
         }
         if (name == "sub")
         {
            subIsDirectory = it.is_directory();
         }
         else if (!it.is_directory())
         {
            filesReadable = filesReadable && Data::fromFile(accentedDir + name).size() <= content.size();
         }
      }
      check("Directory lists ca.pem in the accented folder", foundCa);
      check("Directory lists the Chinese file name as UTF-8 bytes", foundChinese);
      check("Directory says that a subfolder is a directory", subIsDirectory);
      check("fromFile reads every regular file Directory lists", filesReadable);
   }

#ifdef WIN32
   // T7: the folder by its name in the ANSI code page is listed with names in
   // the ANSI code page, which for an ASCII name are the same bytes
   {
      const std::wstring w = wide(base + accented);
      char acp[MAX_PATH];
      BOOL usedDefault = FALSE;
      const int len = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w.c_str(), (int)w.size(),
                                          acp, (int)sizeof(acp) - 1, 0, &usedDefault);
      if (len <= 0 || usedDefault)
      {
         cerr << "skip Directory with the ANSI code page path: the name is not in the code page" << endl;
      }
      else
      {
         FileSystem::Directory dir(Data(acp, (Data::size_type)len) + "/");
         bool foundCa = false;
         for (FileSystem::Directory::iterator it = dir.begin(); it != dir.end(); ++it)
         {
            if (*it == "ca.pem")
            {
               foundCa = true;
            }
         }
         check("Directory still lists a path that is not UTF-8 (ANSI code page bytes)", foundCa);
      }
   }
#endif

   // T8
   check("Directory::create creates a folder with an accented parent", FileSystem::Directory(newDir).create() == 0);
   check("the new folder is found by its UTF-8 name", isDirectory(newDir));

   // T9: a configuration file in a UTF-8 folder is parsed
   {
      const Data text("Param9=utf8 value\r\nFlag9=\r\nPort9 = 5061\r\n");
      check("fixture: configuration file", writeFile(configFile, text));
      TestConfigParse cp;
      char program[] = "testFileSystem";
      char* argv[] = { program, 0 };
      bool threw = false;
      try
      {
         cp.parseConfig(1, argv, configFile);
      }
      catch (const BaseException&)
      {
         threw = true;
      }
      check("ConfigParse opens a configuration file in a UTF-8 folder", !threw);
      check("a value is read back from it", cp.getConfigData("Param9", "") == "utf8 value");
      check("a number is read back from it", cp.getConfigInt("Port9", 0) == 5061);
      // A CRLF line with an empty value: the key is present and has no CR
      Data flag("not set");
      check("a CRLF line with an empty value is a key without CR",
            cp.getConfigValue("Flag9", flag) && flag.empty());

      TestConfigParse missing;
      threw = false;
      try
      {
         missing.parseConfig(1, argv, accentedDir + "missing.config");
      }
      catch (const ConfigParse::Exception&)
      {
         threw = true;
      }
      check("ConfigParse throws its exception for a missing configuration file", threw);
   }

   // T10: the log file is created in a UTF-8 folder and holds the line
   {
      Log::initialize(Log::File, Log::Info, "testFileSystem", logFile.c_str());
      InfoLog(<< "line for the UTF-8 log file");
      Log::initialize(Log::Cout, Log::Warning, "testFileSystem");
      check("the log file is created in a UTF-8 folder", fileExists(logFile));
      FILE* f = openFile(logFile, "rb");
      Data logged;
      if (f)
      {
         char chunk[512];
         size_t n;
         while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0)
         {
            logged.append(chunk, (Data::size_type)n);
         }
         fclose(f);
      }
      check("the log file contains the line", logged.find("line for the UTF-8 log file") != Data::npos);
   }

   // T11: FileSystem::open, rename and remove with UTF-8 names
   {
      std::ofstream out;
      FileSystem::open(out, streamFile, std::ios_base::out | std::ios_base::binary);
      check("FileSystem::open opens a stream in the accented folder", out.is_open());
      out.write(content.data(), (std::streamsize)content.size());
      out.close();
      check("the stream wrote the content", readsBack(streamFile, content));

      FileSystem::open(out, streamFile, std::ios_base::out | std::ios_base::app | std::ios_base::binary);
      out.write(content.data(), (std::streamsize)content.size());
      out.close();
      check("FileSystem::open in append mode appends", readsBack(streamFile, content + content));

      std::ofstream missing;
      FileSystem::open(missing, accentedDir + "none/x.pem");
      check("FileSystem::open in a missing folder fails", !missing.is_open());

      check("FileSystem::rename gives the file a Chinese name", FileSystem::rename(streamFile, renamedFile) == 0);
      check("the file is found by its new name only", fileExists(renamedFile) && !fileExists(streamFile));
      check("FileSystem::rename of a missing file fails", FileSystem::rename(streamFile, renamedFile) != 0);
      check("FileSystem::remove removes the file", FileSystem::remove(renamedFile) == 0);
      check("the removed file is gone", !fileExists(renamedFile));
      check("FileSystem::remove of a missing file fails", FileSystem::remove(renamedFile) != 0);
   }

#ifdef WIN32
   // T12: every function reaches a file by its ANSI name when the bytes are
   // also valid UTF-8: the wide call finds nothing and the narrow one is tried
   if (GetACP() != 1252)
   {
      cerr << "skip the ANSI fallback checks: the ANSI code page is not 1252" << endl;
   }
   else
   {
      makeDir(ansiFixtureDir);
      check("fixture: file in the folder with the ANSI name", writeFile(ansiFixtureDir + "/a.pem", content));

      check("fallback: fromFile", readsBack(ansiPathDir + "/a.pem", content));

      FileSystem::Directory dir(ansiPathDir + "/");
      bool foundA = false;
      for (FileSystem::Directory::iterator it = dir.begin(); it != dir.end(); ++it)
      {
         if (*it == "a.pem")
         {
            foundA = true;
         }
      }
      check("fallback: Directory lists the folder", foundA);

      check("fallback: Directory::create", FileSystem::Directory(ansiPathDir + "/sub").create() == 0);
      check("the folder is created in the folder with the ANSI name", isDirectory(ansiFixtureDir + "/sub"));

      std::ofstream out;
      FileSystem::open(out, ansiPathDir + "/b.pem", std::ios_base::out | std::ios_base::binary);
      check("fallback: FileSystem::open", out.is_open());
      out.close();
      check("the stream's file is in the folder with the ANSI name", fileExists(ansiFixtureDir + "/b.pem"));

      check("fallback: FileSystem::rename", FileSystem::rename(ansiPathDir + "/b.pem", ansiPathDir + "/c.pem") == 0);
      check("the file is renamed in the folder with the ANSI name", fileExists(ansiFixtureDir + "/c.pem"));
      check("fallback: FileSystem::remove", FileSystem::remove(ansiPathDir + "/c.pem") == 0);
      check("the file is removed from the folder with the ANSI name", !fileExists(ansiFixtureDir + "/c.pem"));
   }
#endif

   // T13: a file that holds a secret is created readable by its owner alone.
   // The umask is set to 0 for the checks, so that the mode is the one the
   // file was created with and not one a strict umask narrowed anyway.
   {
#ifndef WIN32
      const mode_t previousUmask = umask(0);
#endif
      FILE* f = FileSystem::fopenOwnerOnly(keyFile);
      check("FileSystem::fopenOwnerOnly creates the file", f != 0);
      if (f)
      {
         fwrite(content.data(), 1, content.size(), f);
         fclose(f);
      }
      check("the new file has the content written", readsBack(keyFile, content));
#ifndef WIN32
      check("the new file is readable and writable by its owner only", fileMode(keyFile) == 0600);

      chmod(keyFile.c_str(), 0644);
      f = FileSystem::fopenOwnerOnly(keyFile);
      check("FileSystem::fopenOwnerOnly truncates a file that is already there", f != 0);
      if (f)
      {
         fwrite(content.data(), 1, content.size(), f);
         fclose(f);
      }
      check("a file that was readable by everyone is not any more", fileMode(keyFile) == 0600);
      check("it still has the content written", readsBack(keyFile, content));
      umask(previousUmask);
#endif
      FILE* missing = FileSystem::fopenOwnerOnly(accentedDir + "none/x.pem");
      check("FileSystem::fopenOwnerOnly in a missing folder fails", missing == 0);
      if (missing)
      {
         fclose(missing);
      }
   }

   removeTestFiles();
   cerr << (failures == 0 ? "\nall checks passed\n" : "\nFAILURES\n");
   return failures == 0 ? 0 : 1;
}

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2005 Vovida Networks, Inc.  All rights reserved.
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
 * 
 * This software consists of voluntary contributions made by Vovida
 * Networks, Inc. and many individuals on behalf of Vovida Networks,
 * Inc.  For more information on Vovida Networks, Inc., please see
 * <http://www.vovida.org/>.
 *
 */
