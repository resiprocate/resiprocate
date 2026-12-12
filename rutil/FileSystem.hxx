#ifndef RESIP_FileSystem_hxx
#define RESIP_FileSystem_hxx

#include "rutil/BaseException.hxx"
#include "rutil/Data.hxx"

#include <cstdio>
#include <ios>
#include <string>

#if !defined(WIN32)
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/uio.h>
#if defined(__ANDROID__)
#include <fcntl.h>
#else
#include <sys/fcntl.h>
#endif
#include <unistd.h>
#include <dirent.h>
#else
#include <direct.h>
#include "rutil/Socket.hxx"
#endif


namespace resip
{

/**
   @brief Provides file-system traversal. Wraps the POSIX/Windows 
   implementation, depending on environment.
*/
class FileSystem
{
   public:

      /**
         @brief Opens a file like ::fopen, with a path that is UTF-8 on Windows.

         On Windows the path is UTF-8: it is decoded with
         MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS) and opened with
         _wfsopen(..., _SH_DENYNO), so a name outside the ANSI code page can be opened. If the
         path is not valid UTF-8 it is used as ANSI code page bytes, as before.
         If _wfsopen fails with ENOENT or EBADF the narrow _fsopen is tried too,
         because the bytes may be an ANSI name that happens to be valid UTF-8.
         The other functions of this class that take a path follow the same
         rule; for a Win32 call the errors are ERROR_FILE_NOT_FOUND and
         ERROR_PATH_NOT_FOUND.
         _wfsopen and _fsopen with _SH_DENYNO are used instead of _wfopen and
         fopen, which the /sdl build rejects as deprecated; they share the file
         like fopen does.
         This is the rule of OpenSSL's openssl_fopen (crypto/o_fopen.c).
         On other platforms a path is a sequence of bytes and this is ::fopen.

         @param path the file name; UTF-8 on Windows
         @param mode the mode, as for ::fopen
         @return the stream, or 0 with errno set
      */
      static FILE* fopen(const Data& path, const char* mode);

      /**
         @brief Creates a file for writing like fopen(path, "wb"), with a path
         that is UTF-8 on Windows, that only its owner can read.

         For a file that holds a secret, such as a private key. On POSIX the
         file is created with mode 0600 and a file that is already there is
         reduced to 0600, so neither the process umask nor the mode the file
         was created with earlier can leave it readable by the group or by
         everyone. Windows has no mode to set here, where a file's permissions
         come from the inherited ACL of the folder it is created in, so there
         this is fopen(path, "wb").

         @param path the file name; UTF-8 on Windows
         @return the stream, or 0 with errno set
      */
      static FILE* fopenOwnerOnly(const Data& path);

      /**
         @brief Opens a file stream like std::ofstream::open, with a path that
         is UTF-8 on Windows, by the rule of fopen().

         On Windows the wide open needs MSVC, or libstdc++ with
         _GLIBCXX_HAVE__WFOPEN (MinGW-w64); without it the path is used as
         ANSI code page bytes. After a failed wide open the narrow open is
         tried only if errno is ENOENT or EBADF, which the MSVC and libstdc++
         file buffers set because they open the file with the C runtime.

         @param stream the stream to open; check stream.is_open() afterwards
         @param path the file name; UTF-8 on Windows
         @param mode the mode, as for std::ofstream::open
      */
      static void open(std::ofstream& stream, const Data& path,
                       std::ios_base::openmode mode = std::ios_base::out);

      /**
         @brief Renames a file like ::rename, with paths that are UTF-8 on
         Windows, by the rule of fopen().
         @return 0, or -1 with errno set
      */
      static int rename(const Data& from, const Data& to);

      /**
         @brief Removes a file like ::remove, with a path that is UTF-8 on
         Windows, by the rule of fopen().
         @return 0, or -1 with errno set
      */
      static int remove(const Data& path);

      class Exception final : public BaseException
      {
         public:
            Exception(const Data& msg,
                      const Data& file,
                      const int line)
               : BaseException(msg, file, line) {}
         protected:
            const char* name() const noexcept override { return "ConfigParse::Exception"; }
      };

      class Directory
      {
         public:
            typedef Data value_type;
            typedef value_type* pointer;
            typedef const value_type* const_pointer;
            typedef value_type& reference;
            typedef const value_type& const_reference;

            Directory(const Data& path);
            
            class iterator
            {
               public:
                  iterator(const Directory& dir);
                  iterator();
                  ~iterator();

                  iterator& operator++();
                  bool operator!=(const iterator& rhs) const;
                  bool operator==(const iterator& rhs) const;
                  const Data& operator*() const;
                  const Data* operator->() const;
                  bool is_directory() const;
               private:
#ifdef WIN32
                  HANDLE mWinSearch;
                  bool mIsDirectory;
                  bool mWide;
#else
                  DIR* mNixDir;
                  struct dirent* mDirent;
#endif
                  Data mFile;
                  Data mPath;
                  Data mFullFilename;
            };

            iterator begin() const;
            iterator end() const;
            const Data& getPath() const { return mPath; }
            int create() const;
         private:
            Data mPath;
      };
};   

}

#endif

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
 * 
 * This software consists of voluntary contributions made by Vovida
 * Networks, Inc. and many individuals on behalf of Vovida Networks,
 * Inc.  For more information on Vovida Networks, Inc., please see
 * <http://www.vovida.org/>.
 *
 */
