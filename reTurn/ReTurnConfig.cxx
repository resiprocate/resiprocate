#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <sstream>

#ifndef WIN32
#include <csignal>
#endif

#include <sys/stat.h>

#include <asio/placeholders.hpp>
#include <functional>
#include "ReTurnConfig.hxx"

#include "ReTurnSubsystem.hxx"
#include "rutil/ParseBuffer.hxx"
#include <rutil/Logger.hxx>
#ifdef USE_SSL
#include <openssl/ssl.h>
#include "rutil/ssl/OpenSSLOptions.hxx"
#endif

#define RESIPROCATE_SUBSYSTEM ReTurnSubsystem::RETURN

#ifdef PACKAGE_VERSION
#define SOFTWARE_STRING "reTURNServer " PACKAGE_VERSION " (RFC5389)"
#else
#define SOFTWARE_STRING "reTURNServer (RFC5389)"
#endif

using namespace std;
using namespace resip;

#ifdef BOOST_ASIO_HAS_STD_CHRONO
using namespace std::chrono;
#else
#include <chrono>
using namespace std::chrono;
#endif

namespace reTurn {

void
PeerAddressList::add(const resip::Data& entry)
{
   const std::string text(entry.c_str(), entry.size());
   const std::string::size_type slash = text.find('/');
   const std::string addressText = text.substr(0, slash);
   asio::error_code ec;
   const asio::ip::address address = asio::ip::make_address(addressText, ec);
   // Some platforms take shorthand IPv4 addresses ("10.0.0" or "10"), which aren't meant here
   if(ec || (address.is_v4() && (addressText.find_first_not_of("0123456789.") != std::string::npos ||
                                 std::count(addressText.begin(), addressText.end(), '.') != 3)))
   {
      throw std::invalid_argument("not an IP address or address range: " + text);
   }
   const unsigned long maxPrefix = address.is_v4() ? 32 : 128;
   unsigned long prefix = maxPrefix;
   if(slash != std::string::npos)
   {
      const std::string bits = text.substr(slash + 1);
      if(bits.empty() || bits.size() > 3 || bits.find_first_not_of("0123456789") != std::string::npos ||
         (prefix = std::stoul(bits)) > maxPrefix)
      {
         throw std::invalid_argument("not an IP address or address range: " + text);
      }
   }
   if(address.is_v4())
   {
      mV4.push_back(asio::ip::make_network_v4(address.to_v4(), (unsigned short)prefix).canonical());
   }
   else
   {
      // Without any scope id, as the peer addresses it's compared with have none
      mV6.push_back(asio::ip::make_network_v6(asio::ip::address_v6(address.to_v6().to_bytes()), (unsigned short)prefix).canonical());
   }
}

bool
PeerAddressList::contains(const asio::ip::address& address) const
{
   if(address.is_v4())
   {
      return std::any_of(mV4.begin(), mV4.end(), [&address](const asio::ip::network_v4& range)
         { return asio::ip::make_network_v4(address.to_v4(), range.prefix_length()).network() == range.network(); });
   }
   const asio::ip::address_v6 v6(address.to_v6().to_bytes());
   return std::any_of(mV6.begin(), mV6.end(), [&v6](const asio::ip::network_v6& range)
      { return asio::ip::make_network_v6(v6, range.prefix_length()).network() == range.network(); });
}

std::string
PeerAddressList::toString() const
{
   std::string list;
   for(const auto& range : mV4)
   {
      list += (list.empty() ? "" : ", ") + range.to_string();
   }
   for(const auto& range : mV6)
   {
      list += (list.empty() ? "" : ", ") + range.to_string();
   }
   return list;
}

ReTurnConfig::ReTurnConfig() :
   mSoftwareName(SOFTWARE_STRING),
   mPadSoftwareName(true),
   mTurnPort(3478),
   mTlsTurnPort(5349),
   mAltStunPort(0), // Note:  The default is to disable RFC3489 binding support
   mTurnAddress(asio::ip::make_address("0.0.0.0")),
   mTurnV6Address(asio::ip::make_address("::0")),
   mAltStunAddress(asio::ip::make_address("0.0.0.0")),
   mAuthenticationRealm("reTurn"),
   mUserDatabaseCheckInterval(60),
   mNonceLifetime(3600),            // 1 hour - at least 1 hours is recommended by the RFC
   mAllocationPortRangeMin(49152),  // must be even - This default range is the Dynamic and/or Private Port range - recommended by RFC
   mAllocationPortRangeMax(65535),  // must be odd
   mDefaultAllocationLifetime(600), // 10 minutes
   mMaxAllocationLifetime(3600),    // 1 hour
   mMaxAllocationsPerUser(0),       // 0 - no max
   mAllowLocalPeers(false),
   mTlsServerCertificateFilename("server.pem"),
   mTlsServerPrivateKeyFilename(""),
   mTlsTempDhFilename("dh2048.pem"),
   mTlsPrivateKeyPassword(""),
   mTlsHandshakeTimeout(30),
   mTcpConnectionIdleTimeout(60),
   mMaxTcpConnectionsPerIp(0),      // 0 - no max
#ifdef USE_SSL
   // The same defaults as repro (resip::BaseSecurity::OpenSSLCTXSetOptions)
   mOpenSSLCTXSetOptions(SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_COMPRESSION),
#else
   mOpenSSLCTXSetOptions(0),
#endif
   mOpenSSLCTXClearOptions(0),
   mUsersDatabaseFilename(""),
   mUserDatabaseHashedPasswords(false),
   mDaemonize(false),
   mPidFile(""),
   mRunAsUser(""),
   mRunAsGroup("")
{
}

void ReTurnConfig::parseConfig(int argc, char** argv, const resip::Data& defaultConfigFilename)
{
   resip::ConfigParse::parseConfig(argc, argv, defaultConfigFilename);

   mSoftwareName = getConfigData("SoftwareName", SOFTWARE_STRING);
   mPadSoftwareName = getConfigBool("PadSoftwareName", true);
   mTurnPort = getConfigUnsignedShort("TurnPort", mTurnPort);
   mTlsTurnPort = getConfigUnsignedShort("TlsTurnPort", mTlsTurnPort);
   mAltStunPort = getConfigUnsignedShort("AltStunPort", mAltStunPort);
   mTurnAddress = asio::ip::make_address(getConfigData("TurnAddress", "0.0.0.0").c_str());
   mTurnV6Address = asio::ip::make_address(getConfigData("TurnV6Address", "::0").c_str());
   mAltStunAddress = asio::ip::make_address(getConfigData("AltStunAddress", "0.0.0.0").c_str());
   mAuthenticationRealm = getConfigData("AuthenticationRealm", mAuthenticationRealm);
   mUserDatabaseCheckInterval = getConfigUnsignedShort("UserDatabaseCheckInterval", 60);
   mNonceLifetime = getConfigUnsignedLong("NonceLifetime", mNonceLifetime);
   mAllocationPortRangeMin = getConfigUnsignedShort("AllocationPortRangeMin", mAllocationPortRangeMin);
   mAllocationPortRangeMax = getConfigUnsignedShort("AllocationPortRangeMax", mAllocationPortRangeMax);
   mDefaultAllocationLifetime = getConfigUnsignedLong("DefaultAllocationLifetime", mDefaultAllocationLifetime);
   mMaxAllocationLifetime = getConfigUnsignedLong("MaxAllocationLifetime", mMaxAllocationLifetime);
   mMaxAllocationsPerUser = getConfigUnsignedLong("MaxAllocationsPerUser", mMaxAllocationsPerUser);
   mAllowLocalPeers = getConfigBool("AllowLocalPeers", mAllowLocalPeers);
   // Both empty unless set; reTurnServer.config sets DeniedPeerAddresses to the ranges that are
   // never a peer to relay to (multicast, reserved and link-local)
   for(const std::pair<const char*, PeerAddressList*>& setting : { std::make_pair("AllowedPeerAddresses", &mAllowedPeerAddresses),
                                                                   std::make_pair("DeniedPeerAddresses", &mDeniedPeerAddresses) })
   {
      std::vector<Data> entries;
      getConfigValue(setting.first, entries);
      for(const Data& entry : entries)
      {
         if(!entry.empty())
         {
            try
            {
               setting.second->add(entry);
            }
            catch(const std::invalid_argument& e)
            {
               throw std::invalid_argument(std::string(setting.first) + ": " + e.what());
            }
         }
      }
   }
   mTlsServerCertificateFilename = getConfigData("TlsServerCertificateFilename", mTlsServerCertificateFilename);
   mTlsServerPrivateKeyFilename = getConfigData("TlsServerPrivateKeyFilename", mTlsServerPrivateKeyFilename);
   mTlsTempDhFilename = getConfigData("TlsTempDhFilename", mTlsTempDhFilename);
   mTlsPrivateKeyPassword = getConfigData("TlsPrivateKeyPassword", mTlsPrivateKeyPassword);
   mTlsHandshakeTimeout = getConfigUnsignedLong("TlsHandshakeTimeout", mTlsHandshakeTimeout);
   mTcpConnectionIdleTimeout = getConfigUnsignedLong("TcpConnectionIdleTimeout", mTcpConnectionIdleTimeout);
   mMaxTcpConnectionsPerIp = getConfigUnsignedLong("MaxTcpConnectionsPerIp", mMaxTcpConnectionsPerIp);
#ifdef USE_SSL
   // As repro: a list of SSL_OP_* names replaces the default
   for (const char* name : { "OpenSSLCTXSetOptions", "OpenSSLCTXClearOptions" })
   {
      std::set<Data> values;
      if (getConfigValue(name, values))
      {
         uint64_t& options = (Data(name) == "OpenSSLCTXSetOptions") ? mOpenSSLCTXSetOptions : mOpenSSLCTXClearOptions;
         options = 0;
         for (const Data& value : values)
         {
            options |= parseOpenSSLCTXOption(value);  // throws std::invalid_argument for an unknown name
         }
      }
   }
#endif
   mUserDatabaseHashedPasswords = getConfigBool("UserDatabaseHashedPasswords", mUserDatabaseHashedPasswords);
   mDaemonize = getConfigBool("Daemonize", mDaemonize);
   mPidFile = getConfigData("PidFile", mPidFile);
   mRunAsUser = getConfigData("RunAsUser", mRunAsUser);
   mRunAsGroup = getConfigData("RunAsGroup", mRunAsGroup);

   if(mPadSoftwareName)
   {
      // padding size to a multiple of 4, to help compatibility with older clients
      while(mSoftwareName.size() % 4)
      {
         mSoftwareName += ' ';
      }
   }

   // TODO: For ShortTermCredentials use mAuthenticationCredentials[username] = password;


   // LongTermCredentials
   mUsersDatabaseFilename = getConfigData("UserDatabaseFile", "");
   if(mUsersDatabaseFilename.size() == 0)
   {
      throw ConfigParse::Exception("Missing user database option! Expected \"UserDatabaseFile = file location\".", __FILE__, __LINE__);
   }

   AddBasePathIfRequired(mTlsServerCertificateFilename);
   AddBasePathIfRequired(mTlsServerPrivateKeyFilename);
   AddBasePathIfRequired(mTlsTempDhFilename);
   AddBasePathIfRequired(mUsersDatabaseFilename);
   
   authParse(mUsersDatabaseFilename);
}

ReTurnConfig::~ReTurnConfig()
{
}

void
ReTurnConfig::addUser(const resip::Data& username, const resip::Data& password, const resip::Data& realm)
{
   UserAuthData newUser(
      mUserDatabaseHashedPasswords ?
         UserAuthData::createFromHex(username, realm, password)
       : UserAuthData::createFromPassword(username, realm, password)
      );
   mRealmUsersAuthenticaionCredentials[std::make_pair(username, realm)] = newUser.getHa1();
   RealmUsers& realmUsers(mUsers[realm]);
   realmUsers.insert(pair<resip::Data,UserAuthData>(username, newUser));
}

void
ReTurnConfig::authParse(const resip::Data& accountDatabaseFilename)
{
   std::ifstream accountDatabaseFile(accountDatabaseFilename.c_str());
   std::string sline;
   int lineNbr = 0, userCount = 0;
   if(!accountDatabaseFile)
   {
      throw ReTurnConfig::Exception("Error opening/reading user database file!", __FILE__, __LINE__);
   }

   mUsers.clear();
   mRealmUsersAuthenticaionCredentials.clear();

   while(std::getline(accountDatabaseFile, sline))
   {
      AccountState accountState;
      Data username;
      Data password;
      Data realm;
      Data state;
      Data line(sline);
      ParseBuffer pb(line);

      lineNbr++;

      // Jump over empty lines.
      if(line.size() == 0)
      {
          continue;
      }

      pb.skipWhitespace();
      if(!pb.eof() && *pb.position() == '#')
      {
         // Line is commented out, skip it
         continue;
      }

      const char * anchor = pb.position();

      pb.skipToOneOf(" :");

      if (pb.eof())
      {
         ErrLog(<< "Missing or invalid credentials at line " << lineNbr);
         continue;
      }

      pb.data(username, anchor);

      pb.skipToChar(':');
      if (!pb.eof())
      {
         pb.skipChar(':');
         pb.skipWhitespace();
      }

      anchor = pb.position();
      pb.skipToOneOf(" :");

      if (pb.eof())
      {
         ErrLog(<< "Missing or invalid credentials at line " << lineNbr);
         continue;
      }

      pb.data(password, anchor);

      pb.skipToChar(':');
      if (!pb.eof())
      {
         pb.skipChar(':');
         pb.skipWhitespace();
      }

      anchor = pb.position();
      pb.skipToOneOf(" :");

      if (pb.eof())
      {
         ErrLog(<< "Missing or invalid credentials at line " << lineNbr);
         continue;
      }

      pb.data(realm, anchor);

      pb.skipToChar(':');
      if (!pb.eof())
      {
         pb.skipChar(':');
         pb.skipWhitespace();
      }

      anchor = pb.position();
      // Include the CR: getline only strips the LF, so a file with CRLF line
      // endings would otherwise leave a trailing CR on this last field.
      pb.skipToOneOf(" \t\r\n");

      pb.data(state, anchor);
      state.lowercase();

      if (state.size() != 0)
      {
         if(state == "authorized")
         {
            accountState = AUTHORIZED;
         }
         else if(state == "restricted")
         {
            accountState = RESTRICTED;
         }
         else if(state == "refused")
         {
            accountState = REFUSED;
         }
         else
         {
            ErrLog(<< "Invalid state value at line " << lineNbr << ", state= " << state);
            continue;
         }
      }
      else
      {
         ErrLog(<< "Missing state value at line " << lineNbr);
         continue;
      }

      if(accountState != REFUSED) 
      {
         try {
            addUser(username, password, realm);
         } catch (ConfigParse::Exception& ex) {
            ErrLog(<< "Exception adding user: " << username << ", cause: " << ex << ", skipping record");
         }
      }
      userCount++;
   }

   InfoLog(<< "Processed " << userCount << " user(s) from " << lineNbr << " line(s) in " << accountDatabaseFilename);
   accountDatabaseFile.close();

   if(mUsers.find(mAuthenticationRealm) == mUsers.end())
   {
      WarningLog(<<"AuthenticationRealm = " << mAuthenticationRealm << " but no users defined for this realm in " << accountDatabaseFilename);
   }
}

void
ReTurnConfig::printHelpText(int argc, char **argv)
{
   std::cerr << "Command line format is:" << std::endl;
   std::cerr << "  " << removePath(argv[0]) << " [<ConfigFilename>] [--<ConfigValueName>=<ConfigValue>] [--<ConfigValueName>=<ConfigValue>] ..." << std::endl;
   std::cerr << "Sample Command lines:" << std::endl;
   std::cerr << "  " << removePath(argv[0]) << " reTurnServer.config --LogLevel=INFO" << std::endl;
}

// LongTermAuthentication
bool
ReTurnConfig::isUserNameValid(const resip::Data& username, const resip::Data& realm) const
{
   return getUser(username, realm).get() != NULL;
}

Data
ReTurnConfig::getHa1ForUsername(const Data& username, const resip::Data& realm) const
{
   ReadLock lock(mUserDataMutex);
   std::map<RealmUserPair, resip::Data>::const_iterator it = mRealmUsersAuthenticaionCredentials.find(std::make_pair(username, realm));
   if(it != mRealmUsersAuthenticaionCredentials.end())
   {
      return it->second;
   }
   else
   {
      return Data::Empty;
   }
}

std::unique_ptr<UserAuthData>
ReTurnConfig::getUser(const resip::Data& userName, const resip::Data& realm) const
{
   ReadLock lock(mUserDataMutex);
   std::unique_ptr<UserAuthData> ret;
   std::map<resip::Data,RealmUsers>::const_iterator it = mUsers.find(realm);
   if(it == mUsers.end())
      return ret;

   RealmUsers realmUsers = it->second;
   RealmUsers::const_iterator it2 = realmUsers.find(userName);
   if(it2 == realmUsers.end())
      return ret;

   return std::unique_ptr<UserAuthData>(new UserAuthData(it2->second));
}

ReTurnUserFileScanner::ReTurnUserFileScanner(asio::io_context& ioService, ReTurnConfig& reTurnConfig)
 : mLoadedTime(time(0)),
   mReTurnConfig(reTurnConfig),
   mHup(false),
   mLoopInterval(3),
   mNextFileCheck(mLoadedTime + reTurnConfig.mUserDatabaseCheckInterval),
   mTimer(ioService, seconds(mLoopInterval))
#ifndef WIN32
   // After all parsing is done, we can set up the signal handler
   // For the moment, HUP will re-read the users file.
   // It won't re-read the whole config
   , mSignals(ioService, SIGHUP)
#endif
{
#ifndef WIN32
   waitForSignal();
#endif
}

void
ReTurnUserFileScanner::start()
{
   int timerInterval = mLoopInterval;

   if(timerInterval > 0)
   {
      mTimer.expires_after(seconds(timerInterval));
      mTimer.async_wait(std::bind(&ReTurnUserFileScanner::timeout, this, std::placeholders::_1));
   }
}

bool
ReTurnUserFileScanner::hasUserFileChanged()
{
   StackLog(<<"checking user database freshness");

   time_t latestFileTS = 0;
#ifdef WIN32
   StackLog(<<"not yet implemented on Windows");
#else
   struct stat user_stat;
   int ret = stat(mReTurnConfig.mUsersDatabaseFilename.c_str(), &user_stat);
   if(ret == 0)
   {
      latestFileTS = user_stat.st_mtime;
   }
   else
   {
      ErrLog(<<"Call to stat failed, not checking " << mReTurnConfig.mUsersDatabaseFilename << " freshness, errno = " << errno);
   }
#endif

   return latestFileTS > mLoadedTime;
}

void
ReTurnUserFileScanner::timeout(const asio::error_code& e)
{
   bool mustReload = mHup;

   if(!mustReload && mReTurnConfig.mUserDatabaseCheckInterval > 0)
   {
      time_t now = time(0);
      if(now >= mNextFileCheck)
      {
         mustReload = hasUserFileChanged();
         mNextFileCheck = now + mReTurnConfig.mUserDatabaseCheckInterval;
      }
   }

   if(mustReload)
   {
      InfoLog(<<"change in user database detected, reloading...");
      WriteLock lock(mReTurnConfig.mUserDataMutex);
      try
      {
         mReTurnConfig.authParse(mReTurnConfig.mUsersDatabaseFilename);
         InfoLog(<<"user database reload completed");
         mLoadedTime = time(0);
         mNextFileCheck = mLoadedTime + mReTurnConfig.mUserDatabaseCheckInterval;
      }
      catch (ReTurnConfig::Exception&)
      {
         WarningLog(<<"user reload failed, will check again in " << mReTurnConfig.mUserDatabaseCheckInterval << " second(s).");
         mNextFileCheck = time(0) + mReTurnConfig.mUserDatabaseCheckInterval;
      }
   }

   // clear any signal
   mHup = false;

   // set the timer again:
   start();
}

#ifndef WIN32
void
ReTurnUserFileScanner::waitForSignal()
{
   mSignals.async_wait(std::bind(&ReTurnUserFileScanner::onSignal, this, std::placeholders::_1, std::placeholders::_2));
}

// Called by the io_context, not by the signal handler itself, so this can log and take locks
void
ReTurnUserFileScanner::onSignal(const asio::error_code& e, int signum)
{
   if(e)
   {
      return;
   }
   InfoLog(<<"HUP signal received, scheduling a users.txt reload");
   mHup = true;
   // also rotate the log file
   Log::reset();
   waitForSignal();
}
#endif

} // namespace


/* ====================================================================

 Copyright (c) 2008-2026, SIP Spectrum, Inc. https://www.sipspectrum.com
 Copyright (c) 2007-2008, Plantronics, Inc.
 All rights reserved.

 Redistribution and use in source and binary forms, with or without
 modification, are permitted provided that the following conditions are 
 met:

 1. Redistributions of source code must retain the above copyright 
    notice, this list of conditions and the following disclaimer. 

 2. Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution. 

 3. Neither the name of Plantronics nor the names of its contributors 
    may be used to endorse or promote products derived from this 
    software without specific prior written permission. 

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS 
 "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT 
 LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR 
 A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT 
 OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, 
 SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT 
 LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, 
 DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY 
 THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT 
 (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE 
 OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

 ==================================================================== */
