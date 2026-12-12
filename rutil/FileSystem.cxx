#include "rutil/FileSystem.hxx"
#include "rutil/Logger.hxx"

#include <errno.h>
#include <fstream>
#include <stdio.h>
#ifdef WIN32
#include <share.h>
#endif
#include <sys/stat.h>

#include "rutil/ResipAssert.h"
using namespace resip;

#define RESIPROCATE_SUBSYSTEM Subsystem::SIP


static FileSystem::Directory::iterator staticEnd;


#ifdef WIN32
// Decodes a UTF-8 path to UTF-16. Returns false if the bytes are not valid
// UTF-8 (wide is then empty): the caller then uses the narrow API with the
// bytes as they are.
static bool
utf8ToWide(const Data& path, std::wstring& wide)
{
   wide.clear();
   if (path.empty())
   {
      return true;
   }
   const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                       path.data(), (int)path.size(), 0, 0);
   if (len <= 0)
   {
      return false;
   }
   wide.resize((size_t)len);
   if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                           path.data(), (int)path.size(), &wide[0], len) != len)
   {
      wide.clear();
      return false;
   }
   return true;
}


// After a wide call on a UTF-8 path failed with the errno value err: true if
// the narrow call is to be tried, because the wide name was not found and the
// bytes may be a name in the ANSI code page that happens to be valid UTF-8.
// These are the two values of OpenSSL's openssl_fopen.
static bool
retryNarrow(int err)
{
   return err == ENOENT || err == EBADF;
}


// The same rule for the Win32 error code of a wide call
static bool
retryNarrowWin32(DWORD err)
{
   return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}


FILE*
FileSystem::fopen(const Data& path, const char* mode)
{
   std::wstring widePath;
   if (utf8ToWide(path, widePath))
   {
      std::wstring wideMode;
      for (const char* m = mode; *m; ++m)
      {
         wideMode += (wchar_t)(unsigned char)*m;
      }
      FILE* f = _wfsopen(widePath.c_str(), wideMode.c_str(), _SH_DENYNO);
      if (f || !retryNarrow(errno))
      {
         return f;
      }
   }
   return _fsopen(path.c_str(), mode, _SH_DENYNO);
}


FILE*
FileSystem::fopenOwnerOnly(const Data& path)
{
   return FileSystem::fopen(path, "wb");
}


void
FileSystem::open(std::ofstream& stream, const Data& path, std::ios_base::openmode mode)
{
#if defined(_MSC_VER) || defined(_GLIBCXX_HAVE__WFOPEN)
   std::wstring widePath;
   if (utf8ToWide(path, widePath))
   {
      errno = 0;
      stream.open(widePath.c_str(), mode);
      if (stream.is_open() || !retryNarrow(errno))
      {
         return;
      }
      stream.clear();
   }
#endif
   stream.open(path.c_str(), mode);
}


int
FileSystem::rename(const Data& from, const Data& to)
{
   std::wstring wideFrom;
   std::wstring wideTo;
   if (utf8ToWide(from, wideFrom) && utf8ToWide(to, wideTo))
   {
      const int result = _wrename(wideFrom.c_str(), wideTo.c_str());
      if (result == 0 || !retryNarrow(errno))
      {
         return result;
      }
   }
   return ::rename(from.c_str(), to.c_str());
}


int
FileSystem::remove(const Data& path)
{
   std::wstring widePath;
   if (utf8ToWide(path, widePath))
   {
      const int result = _wremove(widePath.c_str());
      if (result == 0 || !retryNarrow(errno))
      {
         return result;
      }
   }
   return ::remove(path.c_str());
}
#else
FILE*
FileSystem::fopen(const Data& path, const char* mode)
{
   return ::fopen(path.c_str(), mode);
}


FILE*
FileSystem::fopenOwnerOnly(const Data& path)
{
   const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
   if (fd == -1)
   {
      return 0;
   }
   // The mode above only applies to a file that did not exist yet
   if (::fchmod(fd, S_IRUSR | S_IWUSR) != 0)
   {
      const int error = errno;
      ::close(fd);
      errno = error;
      return 0;
   }
   FILE* file = ::fdopen(fd, "wb");
   if (!file)
   {
      const int error = errno;
      ::close(fd);
      errno = error;
   }
   return file;
}


void
FileSystem::open(std::ofstream& stream, const Data& path, std::ios_base::openmode mode)
{
   stream.open(path.c_str(), mode);
}


int
FileSystem::rename(const Data& from, const Data& to)
{
   return ::rename(from.c_str(), to.c_str());
}


int
FileSystem::remove(const Data& path)
{
   return ::remove(path.c_str());
}
#endif


FileSystem::Directory::Directory(const Data& path)
   : mPath(path)
{
}


#ifndef WIN32
// !jf! added this constructor since it was missing - don't know if it is correct
FileSystem::Directory::iterator::iterator() : mNixDir(0), mDirent(0)
{
}


FileSystem::Directory::iterator::iterator(const Directory& dir)
{
   resip_assert(!dir.getPath().empty());   
   //InfoLog(<< "FileSystem::Directory::iterator::iterator: " << dir.getPath());   
   mPath = dir.getPath();
   if ((mNixDir = opendir( dir.getPath().c_str() )))
   {
      errno = 0;
      mDirent = readdir(mNixDir);
      if(errno != 0)
      {
         throw Exception("Failed readdir", __FILE__, __LINE__);
      }
      if (mDirent)
      {
         //InfoLog(<< "FileSystem::Directory::iterator::iterator, first file " << mFile);   
         mFile = mDirent->d_name;
         mFullFilename = mPath + '/' + mFile;
      }
   }
   else
   {
      mDirent = 0;
   }
}


FileSystem::Directory::iterator::~iterator()
{
   if (mNixDir)
   {
      closedir(mNixDir);
   }
}


FileSystem::Directory::iterator& 
FileSystem::Directory::iterator::operator++()
{
   if (mDirent)
   {
      errno = 0;
      mDirent = readdir(mNixDir);
      if(errno != 0)
      {
         throw Exception("Failed readdir", __FILE__, __LINE__);
      }
      if (mDirent)
      {
         mFile = mDirent->d_name;
         mFullFilename = mPath + '/' + mFile;
         //InfoLog(<< "FileSystem::Directory::iterator::iterator, next file " << mFile);   
      }
   }
   return *this;
}


bool 
FileSystem::Directory::iterator::operator!=(const iterator& rhs) const
{
   return !(*this == rhs);
}


bool 
FileSystem::Directory::iterator::operator==(const iterator& rhs) const
{
   if (mDirent && rhs.mDirent)
   {
      return **this == *rhs;
   }

   return mDirent == rhs.mDirent;
}


const Data& 
FileSystem::Directory::iterator::operator*() const
{
   return mFile;
}


const Data*
FileSystem::Directory::iterator::operator->() const
{
   return &mFile;
}

bool
FileSystem::Directory::iterator::is_directory() const
{
#if HAVE_STRUCT_DIRENT_D_TYPE
   return mDirent->d_type == DT_DIR;
#else
   struct stat s;
   StackLog(<<"calling stat() for " << mDirent->d_name);
   if(stat(mFullFilename.c_str(), &s) < 0)
   {
      ErrLog(<<"Error calling stat() for " << mFullFilename.c_str() << ": " << strError(errno));
      throw Exception("stat() failed", __FILE__, __LINE__);
   }
   return S_ISDIR(s.st_mode);
#endif
}

int 
FileSystem::Directory::create() const
{
   if(mkdir(mPath.c_str(), 0777) == -1)
   {
      return errno;
   }
   return 0;
}

#else

static Data
wideToUtf8(const wchar_t* wide)
{
   const int len = WideCharToMultiByte(CP_UTF8, 0, wide, -1, 0, 0, 0, 0);
   if (len <= 1)
   {
      return Data::Empty;
   }
   std::string utf8((size_t)len, '\0');
   WideCharToMultiByte(CP_UTF8, 0, wide, -1, &utf8[0], len, 0, 0);
   return Data(utf8.data(), (Data::size_type)(len - 1));
}


FileSystem::Directory::iterator::iterator() :
   mWinSearch(0),
   mIsDirectory(false),
   mWide(false)
{
}


FileSystem::Directory::iterator::iterator(const Directory& dir) :
   mWinSearch(0),
   mIsDirectory(false),
   mWide(false)
{
   mPath = dir.getPath();
   Data searchPath;
   if (dir.getPath().empty() || dir.getPath().postfix("/") || dir.getPath().postfix("\\"))
   {
      searchPath = dir.getPath() + Data("*");
   }
   else
   {
      searchPath = dir.getPath() + Data("/*");
   }

   // The path is UTF-8 if it can be decoded as such, and the names returned
   // are UTF-8 too. Otherwise it is in the ANSI code page, as it always was,
   // and so are the names.
   std::wstring wideSearchPath;
   if (utf8ToWide(searchPath, wideSearchPath))
   {
      WIN32_FIND_DATAW wideData;
      HANDLE search = FindFirstFileW(wideSearchPath.c_str(), &wideData);
      if (search != INVALID_HANDLE_VALUE)
      {
         mWinSearch = search;
         mWide = true;
         mFile = wideToUtf8(wideData.cFileName);
         mFullFilename = mPath + '/' + mFile;
         mIsDirectory = (wideData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) > 0;
         return;
      }
      if (!retryNarrowWin32(GetLastError()))
      {
         return;
      }
   }

   WIN32_FIND_DATAA fileData;
   mWinSearch = FindFirstFileA( searchPath.c_str(), &fileData);
   
   if (mWinSearch == INVALID_HANDLE_VALUE)
   {
      mWinSearch = 0;
   }
   else
   {
      mFile = fileData.cFileName;
      mFullFilename = mPath + '/' + mFile;
      mIsDirectory = (fileData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) > 0;
   }
}


FileSystem::Directory::iterator::~iterator()
{
   if (mWinSearch)
   {
      FindClose(mWinSearch);
   }
}


FileSystem::Directory::iterator&
FileSystem::Directory::iterator::operator++()
{
   if (!mWinSearch)
   {
      return *this;
   }

   // The same API as the first call, so the names keep the encoding of the
   // path the caller gave
   bool found;
   if (mWide)
   {
      WIN32_FIND_DATAW wideData;
      found = FindNextFileW(mWinSearch, &wideData) != 0;
      if (found)
      {
         mFile = wideToUtf8(wideData.cFileName);
         mIsDirectory = (wideData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) > 0;
      }
   }
   else
   {
      WIN32_FIND_DATAA fileData;
      found = FindNextFileA(mWinSearch, &fileData) != 0;
      if (found)
      {
         mFile = fileData.cFileName;
         mIsDirectory = (fileData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) > 0;
      }
   }

   if (found)
   {
      mFullFilename = mPath + '/' + mFile;
   }
   else
   {
      // ERROR_NO_MORE_FILES at the end of the folder. Any other failure ends
      // the listing too: with the search left open the iterator would never
      // become end(), and a loop over the folder would not stop.
      const DWORD err = GetLastError();
      if (err != ERROR_NO_MORE_FILES)
      {
         WarningLog(<< "FindNextFile failed in " << mPath << ", error " << err);
      }
      FindClose(mWinSearch);
      mWinSearch = 0;
   }
   return *this;
}


bool 
FileSystem::Directory::iterator::operator!=(const iterator& rhs) const
{
   return !(*this == rhs);
}


bool 
FileSystem::Directory::iterator::operator==(const iterator& rhs) const
{
   if (mWinSearch && rhs.mWinSearch)
   {
      return **this == *rhs;
   }
   else
   {
      return mWinSearch == rhs.mWinSearch;
   }
}


const Data& 
FileSystem::Directory::iterator::operator*() const
{
   return mFile;
}


const Data* 
FileSystem::Directory::iterator::operator->() const
{
   return &mFile;
}

bool
FileSystem::Directory::iterator::is_directory() const
{
   return mIsDirectory;
}

int 
FileSystem::Directory::create() const
{
   std::wstring widePath;
   if (utf8ToWide(mPath, widePath))
   {
      if (_wmkdir(widePath.c_str()) == 0)
      {
         return 0;
      }
      if (!retryNarrow(errno))
      {
         return (int)GetLastError();
      }
   }
   if(_mkdir(mPath.c_str()) == -1)
   {
      return (int)GetLastError();
   }
   return 0;
}

#endif


FileSystem::Directory::iterator FileSystem::Directory::begin() const
{
   return iterator(*this);   
}


FileSystem::Directory::iterator FileSystem::Directory::end() const
{
   return staticEnd;   
}

/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2000-2005 Vovida Networks, Inc.  All rights reserved.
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
