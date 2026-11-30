#if !defined(SdpHelper_hxx)
#define SdpHelper_hxx

#include "Sdp.hxx"
#include "SdpMediaLine.hxx"
#include <resip/stack/SdpContents.hxx>

using namespace sdpcontainer;

namespace resip
{
   class ParseBuffer;
   class Data;
}

/**
  This class is used to form a higher level representation of SDP from
  a resiprocate representation.

  Author: Scott Godin (sgodin AT SipSpectrum DOT com)
*/

class SdpHelper
{
public:
   // The main method use to create a higher level Sdp object from a SdpContents object
   static sdpcontainer::Sdp* createSdpFromResipSdp(const resip::SdpContents& resipSdp);

   // Helper methods to convert from SdpContents address type to sdpcontainer address type
   static sdpcontainer::Sdp::SdpAddressType convertResipAddressType(resip::SdpContents::AddrType resipAddrType);
   // Helper method to convert from SdpContents encryption key type to sdpcontainer encryption method
   static sdpcontainer::SdpMediaLine::SdpEncryptionMethod convertResipEncryptionMethod(resip::SdpContents::Session::Encryption::KeyType resipMethod);

   // Helper methods to parse specific SDP attribute lines that SdpContents class doesn't provide parsing for
   static sdpcontainer::SdpMediaLine::SdpCrypto* parseCryptoLine(const resip::Data& cryptoLine);
   static bool parseFingerPrintLine(const resip::Data& fingerprintLine, sdpcontainer::SdpMediaLine::SdpFingerPrintHashFuncType& hashType, resip::Data& fingerPrint);
   static bool parseTransportCapabilitiesLine(const resip::Data& tcapLine, std::list<sdpcontainer::SdpMediaLine::SdpTransportProtocolCapabilities>& tcapList);
   static bool parsePotentialConfigurationLine(const resip::Data& pcfgLine, std::list<sdpcontainer::SdpMediaLine::SdpPotentialConfiguration>& pcfgList);

private:
   static sdpcontainer::SdpMediaLine* parseMediaLine(const resip::SdpContents::Session::Medium& resipMedia, const resip::SdpContents::Session& resipSession, bool sessionRtcpEnabled);
   // Returns false if the key parameter is invalid under RFC 4568, in which case the whole
   // a=crypto line is invalid.  May also throw resip::ParseException.
   static bool parseCryptoParams(resip::ParseBuffer& pb,
                                 sdpcontainer::SdpMediaLine::SdpCryptoKeyMethod& keyMethod,
                                 resip::Data& keyValue,
                                 uint64_t& srtpLifetime,
                                 uint64_t& srtpMkiValue, 
                                 unsigned int& srtpMkiLength);

};

#endif  // _SdpHelper_hxx_


/* ====================================================================

 Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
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
