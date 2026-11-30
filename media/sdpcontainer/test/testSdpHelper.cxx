#include <rutil/Logger.hxx>
#include <media/sdpcontainer/SdpHelper.hxx>

#include <cstdint>
#include <iostream>

using namespace resip;
using namespace std;

#define RESIPROCATE_SUBSYSTEM Subsystem::TEST

// Build a minimal single-m-line SDP with the requested session level and media level
// direction attributes.  Pass 0 for either to omit it.
static Data
makeDirectionSdp(const char* sessionDirection, const char* mediaDirection)
{
   Data txt("v=0\r\n"
            "o=test 1 1 IN IP4 10.0.0.1\r\n"
            "s=-\r\n"
            "c=IN IP4 10.0.0.1\r\n"
            "t=0 0\r\n");
   if(sessionDirection)
   {
      txt += Data("a=") + sessionDirection + "\r\n";
   }
   txt += "m=audio 45894 RTP/AVP 0\r\n";
   if(mediaDirection)
   {
      txt += Data("a=") + mediaDirection + "\r\n";
   }
   return txt;
}

// Parse 'txt' and return the resolved direction of the media line at 'mediaLineIndex'.
static sdpcontainer::SdpMediaLine::SdpDirectionType
parseDirection(const Data& txt, unsigned int mediaLineIndex = 0)
{
   HeaderFieldValue hfv(txt.data(), txt.size());
   Mime type("application", "sdp");
   SdpContents stackSdp(hfv, type);
   std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

   assert(sdp->getMediaLines().size() > mediaLineIndex);
   sdpcontainer::Sdp::MediaLineList::const_iterator it = sdp->getMediaLines().begin();
   for(unsigned int i = 0; i < mediaLineIndex; i++)
   {
      it++;
   }
   return (*it)->getDirection();
}

static const char* const CryptoKey = "inline:d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj";

// Parse an SDES offer whose one m= line has the given a=crypto lines (the text after
// "a=crypto:"; pass 0 to leave the second one out) and return the cryptos SdpHelper kept.
static sdpcontainer::SdpMediaLine::CryptoList
parseCryptos(const Data& crypto1, const char* crypto2 = 0)
{
   Data txt("v=0\r\n"
            "o=test 1 1 IN IP4 10.0.0.1\r\n"
            "s=-\r\n"
            "c=IN IP4 10.0.0.1\r\n"
            "t=0 0\r\n"
            "m=audio 45894 RTP/SAVP 0\r\n");
   txt += Data("a=crypto:") + crypto1 + "\r\n";
   if(crypto2)
   {
      txt += Data("a=crypto:") + crypto2 + "\r\n";
   }
   HeaderFieldValue hfv(txt.data(), txt.size());
   Mime type("application", "sdp");
   SdpContents stackSdp(hfv, type);
   std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

   assert(sdp.get());
   assert(sdp->getMediaLines().size() == 1);
   return sdp->getMediaLines().front()->getCryptos();
}

// Parse one AES_CM_128_HMAC_SHA1_80 a=crypto line with the given key parameter(s) and
// session parameters.  Returns false if SdpHelper dropped the line as invalid.
static bool
parseKeyParams(const char* keyParams, sdpcontainer::SdpMediaLine::SdpCrypto& crypto, const char* sessionParams = 0)
{
   Data line = Data("1 AES_CM_128_HMAC_SHA1_80 ") + keyParams;
   if(sessionParams)
   {
      line += Data(" ") + sessionParams;
   }
   sdpcontainer::SdpMediaLine::CryptoList cryptos = parseCryptos(line);
   if(cryptos.empty())
   {
      return false;
   }
   assert(cryptos.size() == 1);
   crypto = cryptos.front();
   return true;
}

// Parse a line whose one key parameter is CryptoKey followed by 'keyInfoSuffix' ("|2^20",
// "|2^20|1:4", ...).  Returns false if the line was dropped as invalid.
static bool
parseKeyInfo(const char* keyInfoSuffix, sdpcontainer::SdpMediaLine::SdpCrypto::SdpCryptoKeyParam& keyParam)
{
   Data keyParams = Data(CryptoKey) + keyInfoSuffix;
   sdpcontainer::SdpMediaLine::SdpCrypto crypto;
   if(!parseKeyParams(keyParams.c_str(), crypto))
   {
      return false;
   }
   assert(crypto.getCryptoKeyParams().size() == 1);
   keyParam = crypto.getCryptoKeyParams().front();
   return true;
}

// The lifetime from a line whose one key parameter ends in 'keyInfoSuffix'; the line must be valid.
static uint64_t
parseCryptoLifetime(const char* keyInfoSuffix)
{
   sdpcontainer::SdpMediaLine::SdpCrypto::SdpCryptoKeyParam keyParam;
   bool valid = parseKeyInfo(keyInfoSuffix, keyParam);
   assert(valid);
   (void)valid;
   return keyParam.getSrtpLifetime();
}

// True if a line whose one key parameter ends in 'keyInfoSuffix' is dropped as invalid.
static bool
keyInfoIsInvalid(const char* keyInfoSuffix)
{
   sdpcontainer::SdpMediaLine::SdpCrypto::SdpCryptoKeyParam keyParam;
   return !parseKeyInfo(keyInfoSuffix, keyParam);
}

int
main(int argc, char* argv[])
{
   Log::Level l = Log::Debug;

   if (argc > 1)
   {
      switch (*argv[1])
      {
         case 'd': l = Log::Debug;
            break;
         case 'i': l = Log::Info;
            break;
         case 's': l = Log::Stack;
            break;
         case 'c': l = Log::Crit;
            break;
      }

   }

   Log::initialize(Log::Cout, l, argv[0]);
   CritLog(<< "SdpHelper Test Driver Starting");

   // Simple SDP
   {
      Data txt("v=0\r\n"
         "o=VGW 1251901012 1251901012 IN IP4 10.1.83.143\r\n"
         "s=VGW\r\n"
         "c=IN IP4 10.1.83.143\r\n"
         "t=0 0\r\n"
         "a=sendrecv\r\n"
         "a=x-ActiveSpeaker:on\r\n"
         "m=audio 45894 RTP/AVP 103 \r\n"
         "a=rtpmap:103 ISAC/16000/1\r\n"
         "a=fmtp:103 mode=30, type=fixed, bitrate=32000\r\n"
         "a=silenceSupp:off - - - -\r\n");
      HeaderFieldValue hfv(txt.data(), txt.size());
      Mime type("application", "sdp");
      SdpContents stackSdp(hfv, type);
      std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

      cout << *sdp << endl;

      assert(sdp->getSdpVersion() == 0);

      assert(sdp->getOriginatorUserName() == "VGW");
      assert(sdp->getOriginatorSessionId() == 1251901012);
      assert(sdp->getOriginatorSessionVersion() == 1251901012);
      assert(sdp->getOriginatorNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(sdp->getOriginatorAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(sdp->getOriginatorUnicastAddress() == "10.1.83.143");

      assert(sdp->getSessionName() == "VGW");

      assert(sdp->getTimes().size() == 1);
      assert(sdp->getTimes().front().getStartTime() == 0);
      assert(sdp->getTimes().front().getStopTime() == 0);

      assert(sdp->getMediaLines().size() == 1);
      sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
      assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
      assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVP);
      assert(mediaLine.getConnections().size() == 1);
      assert(mediaLine.getConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(mediaLine.getConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(mediaLine.getConnections().front().getAddress() == "10.1.83.143");
      assert(mediaLine.getConnections().front().getPort() == 45894);
      assert(mediaLine.getRtcpConnections().size() == 1);
      assert(mediaLine.getRtcpConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(mediaLine.getRtcpConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(mediaLine.getRtcpConnections().front().getAddress() == "10.1.83.143");
      assert(mediaLine.getRtcpConnections().front().getPort() == 45895);

      assert(mediaLine.getCodecs().size() == 1);
      assert(mediaLine.getCodecs().front().getPayloadType() == 103);
      assert(mediaLine.getCodecs().front().getMimeSubtype() == "ISAC");
      assert(mediaLine.getCodecs().front().getRate() == 16000);
      assert(mediaLine.getCodecs().front().getFormatParameters() == "mode=30, type=fixed, bitrate=32000");
      assert(mediaLine.getCodecs().front().getNumChannels() == 1);

      assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
   }

   // Simple DTLS-SRTP SDP - fingerprints at session level
   {
      Data txt("v=0\r\n"
         "o=DTLS 1251901012 1 IN IP4 10.1.83.143\r\n"
         "s=sess\r\n"
         "c=IN IP4 10.1.83.143\r\n"
         "t=0 0\r\n"
         "a=fingerprint:SHA-1 4A:AD:B9:B1:3F:82:18:3B:54:02:12:DF:3E:5D:49:6B:19:E5:7C:AB\r\n"
         "a=fingerprint:SHA-256 6D:DA:AB:D0:35:60:98:D6:6C:F4:B0:EF:A0:0B:BF:06:CE:D7:A7:0B:89:2C:6D:17:E8:77:C9:69:1A:04:F1:DF\r\n"
         "m=audio 45894 UDP/TLS/RTP/SAVP 0\r\n"
         "a=sendrecv\r\n");
      HeaderFieldValue hfv(txt.data(), txt.size());
      Mime type("application", "sdp");
      SdpContents stackSdp(hfv, type);
      std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

      cout << *sdp << endl;

      assert(sdp->getSdpVersion() == 0);

      assert(sdp->getOriginatorUserName() == "DTLS");
      assert(sdp->getOriginatorSessionId() == 1251901012);
      assert(sdp->getOriginatorSessionVersion() == 1);
      assert(sdp->getOriginatorNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(sdp->getOriginatorAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(sdp->getOriginatorUnicastAddress() == "10.1.83.143");

      assert(sdp->getSessionName() == "sess");

      assert(sdp->getTimes().size() == 1);
      assert(sdp->getTimes().front().getStartTime() == 0);
      assert(sdp->getTimes().front().getStopTime() == 0);

      assert(sdp->getMediaLines().size() == 1);
      sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
      assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
      assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_UDP_TLS_RTP_SAVP);
      assert(mediaLine.getConnections().size() == 1);
      assert(mediaLine.getConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(mediaLine.getConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(mediaLine.getConnections().front().getAddress() == "10.1.83.143");
      assert(mediaLine.getConnections().front().getPort() == 45894);
      assert(mediaLine.getRtcpConnections().size() == 1);
      assert(mediaLine.getRtcpConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(mediaLine.getRtcpConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(mediaLine.getRtcpConnections().front().getAddress() == "10.1.83.143");
      assert(mediaLine.getRtcpConnections().front().getPort() == 45895);

      // SdpHelper will prefer SHA-256 over SHA-1 if both are present
      assert(mediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_SHA_256);
      assert(mediaLine.getFingerPrint() == "6D:DA:AB:D0:35:60:98:D6:6C:F4:B0:EF:A0:0B:BF:06:CE:D7:A7:0B:89:2C:6D:17:E8:77:C9:69:1A:04:F1:DF");

      assert(mediaLine.getCodecs().size() == 1);
      assert(mediaLine.getCodecs().front().getPayloadType() == 0);
      assert(mediaLine.getCodecs().front().getMimeSubtype() == "PCMU");
      assert(mediaLine.getCodecs().front().getRate() == 8000);
      assert(mediaLine.getCodecs().front().getNumChannels() == 1);
      assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
   }

   // Several fingerprints, none SHA-256: SdpHelper takes the strongest SHA-2 one, then SHA-1, and
   // only MD5 if there is nothing else - not just the first one
   {
      struct { const char* fingerprints; sdpcontainer::SdpMediaLine::SdpFingerPrintHashFuncType expected; const char* value; } cases[] = {
         { "a=fingerprint:MD5 AA:BB\r\n"
           "a=fingerprint:SHA-1 4A:AD\r\n",
           sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_SHA_1, "4A:AD" },
         { "a=fingerprint:SHA-1 4A:AD\r\n"
           "a=fingerprint:SHA-512 51:2A\r\n"
           "a=fingerprint:SHA-384 38:4A\r\n",
           sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_SHA_384, "38:4A" },
         { "a=fingerprint:MD5 AA:BB\r\n",
           sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_MD5, "AA:BB" },
      };
      for (const auto& c : cases)
      {
         Data txt = Data("v=0\r\n"
            "o=DTLS 1251901012 1 IN IP4 10.1.83.143\r\n"
            "s=sess\r\n"
            "c=IN IP4 10.1.83.143\r\n"
            "t=0 0\r\n"
            "m=audio 45894 UDP/TLS/RTP/SAVP 0\r\n") + c.fingerprints;
         HeaderFieldValue hfv(txt.data(), txt.size());
         Mime type("application", "sdp");
         SdpContents stackSdp(hfv, type);
         std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

         assert(sdp->getMediaLines().size() == 1);
         sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
         assert(mediaLine.getFingerPrintHashFunction() == c.expected);
         assert(mediaLine.getFingerPrint() == c.value);
      }
   }

   // RFC5939 (Capability Negotiation) Example 4.1
   // Note: The Sdp class doesn't currently support the rtcp-db attribute, so it will ignored
   {
      Data txt("v=0\r\n"
         "o=- 25678 753849 IN IP4 192.0.2.1\r\n"
         "s=\r\n"
         "c=IN IP4 192.0.2.1\r\n"
         "t=0 0\r\n"
         "m=audio 53456 RTP/AVP 0 18\r\n"
         "a=tcap:1 RTP/SAVPF RTP/SAVP RTP/AVPF\r\n"
         "a=acap:1 crypto:1 AES_CM_128_HMAC_SHA1_80 inline:WVNfX19zZW1jdGwgKCkgewkyMjA7fQp9CnVubGVz|2^20|1:4 FEC_ORDER=FEC_SRTP\r\n"
         "a=acap:2 rtcp-fb:0 nack\r\n"
         "a=pcfg:1 t=1 a=1,[2]\r\n"
         "a=pcfg:2 t=2 a=1\r\n"
         "a=pcfg:3 t=3 a=[2]\r\n");
      HeaderFieldValue hfv(txt.data(), txt.size());
      Mime type("application", "sdp");
      SdpContents stackSdp(hfv, type);
      std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

      cout << *sdp << endl;

      assert(sdp->getSdpVersion() == 0);

      assert(sdp->getOriginatorUserName() == "-");
      assert(sdp->getOriginatorSessionId() == 25678);
      assert(sdp->getOriginatorSessionVersion() == 753849);
      assert(sdp->getOriginatorNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(sdp->getOriginatorAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(sdp->getOriginatorUnicastAddress() == "192.0.2.1");

      assert(sdp->getSessionName() == "");

      assert(sdp->getTimes().size() == 1);
      assert(sdp->getTimes().front().getStartTime() == 0);
      assert(sdp->getTimes().front().getStopTime() == 0);

      assert(sdp->getMediaLines().size() == 1);
      sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
      assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
      assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVP);
      assert(mediaLine.getConnections().size() == 1);
      assert(mediaLine.getConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(mediaLine.getConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(mediaLine.getConnections().front().getAddress() == "192.0.2.1");
      assert(mediaLine.getConnections().front().getPort() == 53456);
      assert(mediaLine.getRtcpConnections().size() == 1);
      assert(mediaLine.getRtcpConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(mediaLine.getRtcpConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(mediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
      assert(mediaLine.getRtcpConnections().front().getPort() == 53457);
      assert(mediaLine.getCryptos().size() == 0);

      assert(mediaLine.getCodecs().size() == 2);
      assert(mediaLine.getCodecs().front().getPayloadType() == 0);
      assert(mediaLine.getCodecs().front().getMimeSubtype() == "PCMU");
      assert(mediaLine.getCodecs().front().getRate() == 8000);
      assert(mediaLine.getCodecs().front().getNumChannels() == 1);
      assert(mediaLine.getCodecs().back().getPayloadType() == 18);
      assert(mediaLine.getCodecs().back().getMimeSubtype() == "G729");
      assert(mediaLine.getCodecs().back().getRate() == 8000);
      assert(mediaLine.getCodecs().back().getNumChannels() == 1);

      assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

      assert(mediaLine.getPotentialMediaViews().size() == 3);
      assert(mediaLine.getPotentialMediaViews().front().getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVPF);
      assert(mediaLine.getPotentialMediaViews().front().getPotentialMediaViewString() == "1 t=1 a=1,[2]");
      assert((++mediaLine.getPotentialMediaViews().begin())->getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
      assert((++mediaLine.getPotentialMediaViews().begin())->getPotentialMediaViewString() == "2 t=2 a=1");
      assert(mediaLine.getPotentialMediaViews().back().getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVPF);
      assert(mediaLine.getPotentialMediaViews().back().getPotentialMediaViewString() == "3 t=3 a=[2]");

      const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().front();

      assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
      assert(potentialMediaLine.getConnections().size() == 1);
      assert(potentialMediaLine.getConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(potentialMediaLine.getConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
      assert(potentialMediaLine.getConnections().front().getPort() == 53456);
      assert(potentialMediaLine.getRtcpConnections().size() == 1);
      assert(potentialMediaLine.getRtcpConnections().front().getNetType() == sdpcontainer::Sdp::NET_TYPE_IN);
      assert(potentialMediaLine.getRtcpConnections().front().getAddressType() == sdpcontainer::Sdp::ADDRESS_TYPE_IP4);
      assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
      assert(potentialMediaLine.getRtcpConnections().front().getPort() == 53457);
      assert(potentialMediaLine.getCryptos().size() == 1);
      assert(potentialMediaLine.getCryptos().front().getTag() == 1);
      assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_80);
      assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
      assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
      assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "WVNfX19zZW1jdGwgKCkgewkyMjA7fQp9CnVubGVz");
      assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
      assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
      assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 4);
      // Note: FEC_ORDER=FEC_SRTP is currently not parsed by sdpcontainer

      assert(potentialMediaLine.getCodecs().size() == 2);
      assert(potentialMediaLine.getCodecs().front().getPayloadType() == 0);
      assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "PCMU");
      assert(potentialMediaLine.getCodecs().front().getRate() == 8000);
      assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);
      assert(potentialMediaLine.getCodecs().back().getPayloadType() == 18);
      assert(potentialMediaLine.getCodecs().back().getMimeSubtype() == "G729");
      assert(potentialMediaLine.getCodecs().back().getRate() == 8000);
      assert(potentialMediaLine.getCodecs().back().getNumChannels() == 1);

      assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
   }

   // RFC5939 (Capability Negotiation) Example 4.2
   // Note: The Sdp class doesn't currently support the rtcp-db attribute, so it will ignored
   {
      Data txt("v=0\r\n"
         "o=- 25678 753849 IN IP4 192.0.2.1\r\n"
         "s=\r\n"
         "c=IN IP4 192.0.2.1\r\n"  // c= and t= lines are reversed in RFC
         "t=0 0\r\n"
         "a=acap:1 setup:actpass\r\n"
         "a=acap:2 fingerprint: SHA-1 4A:AD:B9:B1:3F:82:18:3B:54:02:12:DF:3E:5D:49:6B:19:E5:7C:AB\r\n"
         "a=tcap:1 UDP/TLS/RTP/SAVP RTP/SAVP\r\n"
         "m=audio 59000 RTP/AVP 98\r\n"
         "a=rtpmap:98 AMR/8000\r\n"
         "a=acap:3 crypto:1 AES_CM_128_HMAC_SHA1_32 inline:NzB4d1BINUAvLEw6UzF3WSJ+PSdFcGdUJShpX1Zj|2^20|1:32\r\n"
         "a=pcfg:1 t=1 a=1,2\r\n"
         "a=pcfg:2 t=2 a=3\r\n");
      HeaderFieldValue hfv(txt.data(), txt.size());
      Mime type("application", "sdp");
      SdpContents stackSdp(hfv, type);
      std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

      cout << *sdp << endl;

      // Note:  purposing skipping common sdpcontainer parsing tests that already passed above

      assert(sdp->getMediaLines().size() == 1);
      sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
      assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
      assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVP);
      assert(mediaLine.getConnections().size() == 1);
      assert(mediaLine.getConnections().front().getAddress() == "192.0.2.1");
      assert(mediaLine.getConnections().front().getPort() == 59000);
      assert(mediaLine.getRtcpConnections().size() == 1);
      assert(mediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
      assert(mediaLine.getRtcpConnections().front().getPort() == 59001);
      assert(mediaLine.getCryptos().size() == 0);

      assert(mediaLine.getCodecs().size() == 1);
      assert(mediaLine.getCodecs().front().getPayloadType() == 98);
      assert(mediaLine.getCodecs().front().getMimeSubtype() == "AMR");
      assert(mediaLine.getCodecs().front().getRate() == 8000);
      assert(mediaLine.getCodecs().front().getNumChannels() == 1);

      assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

      assert(mediaLine.getPotentialMediaViews().size() == 2);
      assert(mediaLine.getPotentialMediaViews().front().getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_UDP_TLS_RTP_SAVP);
      assert(mediaLine.getPotentialMediaViews().front().getPotentialMediaViewString() == "1 t=1 a=1,2");
      assert(mediaLine.getPotentialMediaViews().back().getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
      assert(mediaLine.getPotentialMediaViews().back().getPotentialMediaViewString() == "2 t=2 a=3");

      {  // Validate potential media view 1
         const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().front();

         assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
         assert(potentialMediaLine.getConnections().size() == 1);
         assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
         assert(potentialMediaLine.getConnections().front().getPort() == 59000);
         assert(potentialMediaLine.getRtcpConnections().size() == 1);
         assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
         assert(potentialMediaLine.getRtcpConnections().front().getPort() == 59001);
         assert(potentialMediaLine.getCryptos().size() == 0);
         assert(potentialMediaLine.getTcpSetupAttribute() == sdpcontainer::SdpMediaLine::TCP_SETUP_ATTRIBUTE_ACTPASS);
         assert(potentialMediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_SHA_1);
         assert(potentialMediaLine.getFingerPrint() == "4A:AD:B9:B1:3F:82:18:3B:54:02:12:DF:3E:5D:49:6B:19:E5:7C:AB");

         assert(potentialMediaLine.getCodecs().size() == 1);
         assert(potentialMediaLine.getCodecs().front().getPayloadType() == 98);
         assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "AMR");
         assert(potentialMediaLine.getCodecs().front().getRate() == 8000);
         assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

         assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
      }

      {  // Validate potential media view 2
         const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().back();

         assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
         assert(potentialMediaLine.getConnections().size() == 1);
         assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
         assert(potentialMediaLine.getConnections().front().getPort() == 59000);
         assert(potentialMediaLine.getRtcpConnections().size() == 1);
         assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
         assert(potentialMediaLine.getRtcpConnections().front().getPort() == 59001);
         assert(potentialMediaLine.getTcpSetupAttribute() == sdpcontainer::SdpMediaLine::TCP_SETUP_ATTRIBUTE_NONE);
         assert(potentialMediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_NONE);
         assert(potentialMediaLine.getCryptos().size() == 1);
         assert(potentialMediaLine.getCryptos().front().getTag() == 1);
         assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_32);
         assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
         assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
         assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "NzB4d1BINUAvLEw6UzF3WSJ+PSdFcGdUJShpX1Zj");
         assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
         assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
         assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 32);

         assert(potentialMediaLine.getCodecs().size() == 1);
         assert(potentialMediaLine.getCodecs().front().getPayloadType() == 98);
         assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "AMR");
         assert(potentialMediaLine.getCodecs().front().getRate() == 8000);
         assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

         assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
      }
   }

   // RFC5939 (Capability Negotiation) Example 4.3
   // Note: The Sdp class doesn't currently support the rtcp-db attribute, so it will ignored
   {
      Data txt("v=0\r\n"
         "o=- 25678 753849 IN IP4 192.0.2.1\r\n"
         "s=\r\n"
         "c=IN IP4 192.0.2.1\r\n"   // c= and t= lines are reversed in RFC
         "t=0 0\r\n"
         "a=acap:1 key-mgmt:mikey AQAFgM0XflABAAAAAAAAAAAAAAsAyO...\r\n"
         "a=tcap:1 RTP/SAVPF RTP/SAVP RTP/AVPF\r\n"
         "m=audio 59000 RTP/AVP 98\r\n"
         "a=rtpmap:98 AMR/8000\r\n"
         "a=acap:2 crypto:1 AES_CM_128_HMAC_SHA1_32 inline:NzB4d1BINUAvLEw6UzF3WSJ+PSdFcGdUJShpX1Zj|2^20|1:32\r\n"
         "a=pcfg:1 t=2 a=1|2\r\n"
         "m=video 52000 RTP/AVP 31\r\n"
         "a=rtpmap:31 H261/90000\r\n"
         "a=acap:3 crypto:1 AES_CM_128_HMAC_SHA1_80 inline:d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj|2^20|1:32\r\n"
         "a=acap:4 rtcp-fb:* nack\r\n"
         "a=pcfg:1 t=1 a=1,4|3,4\r\n"
         "a=pcfg:2 t=2 a=1|3\r\n"
         "a=pcfg:3 t=3 a=4\r\n");
      HeaderFieldValue hfv(txt.data(), txt.size());
      Mime type("application", "sdp");
      SdpContents stackSdp(hfv, type);
      std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

      cout << *sdp << endl;

      // Note:  purposing skipping common sdpcontainer parsing tests that already passed above

      assert(sdp->getMediaLines().size() == 2);
      {  // Validate media line 1
         sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
         assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
         assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVP);
         assert(mediaLine.getCryptos().size() == 0);
         assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

         assert(mediaLine.getPotentialMediaViews().size() == 2);
         assert(mediaLine.getPotentialMediaViews().front().getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
         assert(mediaLine.getPotentialMediaViews().front().getPotentialMediaViewString() == "1 t=2 a=1");
         assert(mediaLine.getPotentialMediaViews().back().getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
         assert(mediaLine.getPotentialMediaViews().back().getPotentialMediaViewString() == "1 t=2 a=2");

         {  // Validate potential media view 1
            const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().front();

            assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
            assert(potentialMediaLine.getConnections().size() == 1);
            assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getConnections().front().getPort() == 59000);
            assert(potentialMediaLine.getRtcpConnections().size() == 1);
            assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getRtcpConnections().front().getPort() == 59001);
            assert(potentialMediaLine.getCryptos().size() == 0);
            assert(potentialMediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_MIKEY);
            assert(potentialMediaLine.getKeyManagementData() == "AQAFgM0XflABAAAAAAAAAAAAAAsAyO...");

            assert(potentialMediaLine.getCodecs().size() == 1);
            assert(potentialMediaLine.getCodecs().front().getPayloadType() == 98);
            assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "AMR");
            assert(potentialMediaLine.getCodecs().front().getRate() == 8000);
            assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

            assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
         }
         {  // Validate potential media view 2
            const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().back();

            assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
            assert(potentialMediaLine.getConnections().size() == 1);
            assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getConnections().front().getPort() == 59000);
            assert(potentialMediaLine.getRtcpConnections().size() == 1);
            assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getRtcpConnections().front().getPort() == 59001);
            assert(potentialMediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_NONE);
            assert(potentialMediaLine.getCryptos().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getTag() == 1);
            assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_32);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "NzB4d1BINUAvLEw6UzF3WSJ+PSdFcGdUJShpX1Zj");
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 32);

            assert(potentialMediaLine.getCodecs().size() == 1);
            assert(potentialMediaLine.getCodecs().front().getPayloadType() == 98);
            assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "AMR");
            assert(potentialMediaLine.getCodecs().front().getRate() == 8000);
            assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

            assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
         }
      }

      {  // Validate media line 2
         sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().back();
         assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_VIDEO);
         assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVP);
         assert(mediaLine.getCryptos().size() == 0);
         assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

         assert(mediaLine.getPotentialMediaViews().size() == 5);

         auto itPotentialMediaView = mediaLine.getPotentialMediaViews().begin();
         {  // Validate potential media view 1
            const sdpcontainer::SdpMediaLine& potentialMediaLine = *itPotentialMediaView;

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVPF);
            assert(potentialMediaLine.getPotentialMediaViewString() == "1 t=1 a=1,4");
            assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_VIDEO);
            assert(potentialMediaLine.getConnections().size() == 1);
            assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getConnections().front().getPort() == 52000);
            assert(potentialMediaLine.getRtcpConnections().size() == 1);
            assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getRtcpConnections().front().getPort() == 52001);
            assert(potentialMediaLine.getCryptos().size() == 0);
            assert(potentialMediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_MIKEY);
            assert(potentialMediaLine.getKeyManagementData() == "AQAFgM0XflABAAAAAAAAAAAAAAsAyO...");

            assert(potentialMediaLine.getCodecs().size() == 1);
            assert(potentialMediaLine.getCodecs().front().getPayloadType() == 31);
            assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "H261");
            assert(potentialMediaLine.getCodecs().front().getRate() == 90000);
            assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

            assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
         }
         {  // Validate potential media view 2
            const sdpcontainer::SdpMediaLine& potentialMediaLine = *(++itPotentialMediaView);

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVPF);
            assert(potentialMediaLine.getPotentialMediaViewString() == "1 t=1 a=3,4");
            assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_VIDEO);
            assert(potentialMediaLine.getConnections().size() == 1);
            assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getConnections().front().getPort() == 52000);
            assert(potentialMediaLine.getRtcpConnections().size() == 1);
            assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getRtcpConnections().front().getPort() == 52001);
            assert(potentialMediaLine.getTcpSetupAttribute() == sdpcontainer::SdpMediaLine::TCP_SETUP_ATTRIBUTE_NONE);
            assert(potentialMediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_NONE);
            assert(potentialMediaLine.getCryptos().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getTag() == 1);
            assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_80);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj");
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 32);

            assert(potentialMediaLine.getCodecs().size() == 1);
            assert(potentialMediaLine.getCodecs().front().getPayloadType() == 31);
            assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "H261");
            assert(potentialMediaLine.getCodecs().front().getRate() == 90000);
            assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

            assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
         }
         {  // Validate potential media view 3
            const sdpcontainer::SdpMediaLine& potentialMediaLine = *(++itPotentialMediaView);

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
            assert(potentialMediaLine.getPotentialMediaViewString() == "2 t=2 a=1");
            assert(potentialMediaLine.getTcpSetupAttribute() == sdpcontainer::SdpMediaLine::TCP_SETUP_ATTRIBUTE_NONE);
            assert(potentialMediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_NONE);
            assert(potentialMediaLine.getCryptos().size() == 0);
            assert(potentialMediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_MIKEY);
            assert(potentialMediaLine.getKeyManagementData() == "AQAFgM0XflABAAAAAAAAAAAAAAsAyO...");
         }
         {  // Validate potential media view 4
            const sdpcontainer::SdpMediaLine& potentialMediaLine = *(++itPotentialMediaView);

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
            assert(potentialMediaLine.getPotentialMediaViewString() == "2 t=2 a=3");
            assert(potentialMediaLine.getTcpSetupAttribute() == sdpcontainer::SdpMediaLine::TCP_SETUP_ATTRIBUTE_NONE);
            assert(potentialMediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_NONE);
            assert(potentialMediaLine.getCryptos().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getTag() == 1);
            assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_80);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj");
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 32);
         }
         {  // Validate potential media view 5
            const sdpcontainer::SdpMediaLine& potentialMediaLine = *(++itPotentialMediaView);

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_AVPF);
            assert(potentialMediaLine.getPotentialMediaViewString() == "3 t=3 a=4");
            assert(potentialMediaLine.getTcpSetupAttribute() == sdpcontainer::SdpMediaLine::TCP_SETUP_ATTRIBUTE_NONE);
            assert(potentialMediaLine.getFingerPrintHashFunction() == sdpcontainer::SdpMediaLine::FINGERPRINT_HASH_FUNC_NONE);
            assert(potentialMediaLine.getCryptos().size() == 0);
            // sdpcontainer doesn't currently support rtcp-fb attributes, so we won't validate that here;
         }
      }
   }

   // RFC5939 (Capability Negotiation) Example 4.4
   // Note:  Since we don't handle attribute deletion in potential media views yet, the potential media view in this
   //        example won't work, since it will return the session level a=key=mgmt attribute when it shouldn't, see
   //        TODO notes below.
   {
      Data txt("v=0\r\n"
         "o=- 25678 753849 IN IP4 192.0.2.1\r\n"
         "s=\r\n"
         "c=IN IP4 192.0.2.1\r\n"  // c= and t= lines are reversed in RFC
         "t=0 0\r\n"
         "a=key-mgmt:mikey AQAFgM0XflABAAAAAAAAAAAAAAsAyO...\r\n"
         "m=audio 59000 RTP/SAVP 98\r\n"
         "a=rtpmap:98 AMR/8000\r\n"
         "a=acap:1 crypto:1 AES_CM_128_HMAC_SHA1_32 inline:NzB4d1BINUAvLEw6UzF3WSJ+PSdFcGdUJShpX1Zj|2^20|1:32\r\n"
         "a=pcfg:1 a=-s:1\r\n"
         "m=video 52000 RTP/SAVP 31\r\n"
         "a=rtpmap:31 H261/90000\r\n"
         "a=acap:2 crypto:1 AES_CM_128_HMAC_SHA1_80 inline:d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj|2^20|1:32\r\n"
         "a=pcfg:1 a=-s:2\r\n");
      HeaderFieldValue hfv(txt.data(), txt.size());
      Mime type("application", "sdp");
      SdpContents stackSdp(hfv, type);
      std::unique_ptr<sdpcontainer::Sdp> sdp(SdpHelper::createSdpFromResipSdp(stackSdp));

      cout << *sdp << endl;

      // Note:  purposing skipping common sdpcontainer parsing tests that already passed above

      assert(sdp->getMediaLines().size() == 2);
      {  // Validate media line 1
         sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().front();
         assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
         assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
         assert(mediaLine.getCryptos().size() == 0);
         assert(mediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_MIKEY);
         assert(mediaLine.getKeyManagementData() == "AQAFgM0XflABAAAAAAAAAAAAAAsAyO...");
         assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

         assert(mediaLine.getPotentialMediaViews().size() == 1);

         {  // Validate potential media view 1
            const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().front();

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
            assert(potentialMediaLine.getPotentialMediaViewString() == "1 a=-s:1");  // indicates all session level attributes are to be deleted
            assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_AUDIO);
            assert(potentialMediaLine.getConnections().size() == 1);
            assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getConnections().front().getPort() == 59000);
            assert(potentialMediaLine.getRtcpConnections().size() == 1);
            assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getRtcpConnections().front().getPort() == 59001);
            // TODO - deletes not implemented, so this will fail
            //assert(potentialMediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_NONE);
            assert(potentialMediaLine.getCryptos().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getTag() == 1);
            assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_32);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "NzB4d1BINUAvLEw6UzF3WSJ+PSdFcGdUJShpX1Zj");
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 32);

            assert(potentialMediaLine.getCodecs().size() == 1);
            assert(potentialMediaLine.getCodecs().front().getPayloadType() == 98);
            assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "AMR");
            assert(potentialMediaLine.getCodecs().front().getRate() == 8000);
            assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

            assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
         }
      }

      {  // Validate media line 2
         sdpcontainer::SdpMediaLine& mediaLine = *sdp->getMediaLines().back();
         assert(mediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_VIDEO);
         assert(mediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
         assert(mediaLine.getCryptos().size() == 0);
         assert(mediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_MIKEY);
         assert(mediaLine.getKeyManagementData() == "AQAFgM0XflABAAAAAAAAAAAAAAsAyO...");
         assert(mediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

         assert(mediaLine.getPotentialMediaViews().size() == 1);

         {  // Validate potential media view 1
            const sdpcontainer::SdpMediaLine& potentialMediaLine = mediaLine.getPotentialMediaViews().front();

            assert(potentialMediaLine.getTransportProtocolType() == sdpcontainer::SdpMediaLine::PROTOCOL_TYPE_RTP_SAVP);
            assert(potentialMediaLine.getPotentialMediaViewString() == "1 a=-s:2");
            assert(potentialMediaLine.getMediaType() == sdpcontainer::SdpMediaLine::MEDIA_TYPE_VIDEO);
            assert(potentialMediaLine.getConnections().size() == 1);
            assert(potentialMediaLine.getConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getConnections().front().getPort() == 52000);
            assert(potentialMediaLine.getRtcpConnections().size() == 1);
            assert(potentialMediaLine.getRtcpConnections().front().getAddress() == "192.0.2.1");
            assert(potentialMediaLine.getRtcpConnections().front().getPort() == 52001);
            // TODO - deletes not implemented, so this will fail
            //assert(potentialMediaLine.getKeyManagementProtocol() == sdpcontainer::SdpMediaLine::KEYMANAGEMENT_PROTOCOL_NONE);
            assert(potentialMediaLine.getCryptos().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getTag() == 1);
            assert(potentialMediaLine.getCryptos().front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_80);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().size() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getKeyValue() == "d0RmdmcmVCspeEc3QGZiNWpVLFJhQX1cfHAwJSoj");
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576); // 2^20
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiValue() == 1);
            assert(potentialMediaLine.getCryptos().front().getCryptoKeyParams().front().getSrtpMkiLength() == 32);

            assert(potentialMediaLine.getCodecs().size() == 1);
            assert(potentialMediaLine.getCodecs().front().getPayloadType() == 31);
            assert(potentialMediaLine.getCodecs().front().getMimeSubtype() == "H261");
            assert(potentialMediaLine.getCodecs().front().getRate() == 90000);
            assert(potentialMediaLine.getCodecs().front().getNumChannels() == 1);

            assert(potentialMediaLine.getDirection() == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
         }
      }
   }

   // Direction resolution: a media level direction overrides a session level one.
   //
   // RFC 4566 makes a session level attribute only a default for media sections that do
   // not state their own.  Medium::exists() falls back to the session, so resolving the
   // direction from the medium alone let a session level a=sendrecv shadow a media level
   // a=sendonly
   {
      CritLog(<< "Testing direction resolution");

      // Media level direction wins over a conflicting session level one.
      assert(parseDirection(makeDirectionSdp("sendrecv", "sendonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDONLY);
      assert(parseDirection(makeDirectionSdp("sendrecv", "recvonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_RECVONLY);
      assert(parseDirection(makeDirectionSdp("sendrecv", "inactive")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_INACTIVE);
      assert(parseDirection(makeDirectionSdp("sendonly", "sendrecv")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
      assert(parseDirection(makeDirectionSdp("inactive", "recvonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_RECVONLY);
      assert(parseDirection(makeDirectionSdp("recvonly", "inactive")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_INACTIVE);

      // Session level direction applies when the medium states none.
      assert(parseDirection(makeDirectionSdp("sendrecv", 0)) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
      assert(parseDirection(makeDirectionSdp("sendonly", 0)) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDONLY);
      assert(parseDirection(makeDirectionSdp("recvonly", 0)) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_RECVONLY);
      assert(parseDirection(makeDirectionSdp("inactive", 0)) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_INACTIVE);

      // Media level direction applies when the session states none.
      assert(parseDirection(makeDirectionSdp(0, "sendrecv")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
      assert(parseDirection(makeDirectionSdp(0, "sendonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDONLY);
      assert(parseDirection(makeDirectionSdp(0, "recvonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_RECVONLY);
      assert(parseDirection(makeDirectionSdp(0, "inactive")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_INACTIVE);

      // Both state the same direction.
      assert(parseDirection(makeDirectionSdp("sendonly", "sendonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDONLY);
      assert(parseDirection(makeDirectionSdp("recvonly", "recvonly")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_RECVONLY);
      assert(parseDirection(makeDirectionSdp("inactive", "inactive")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_INACTIVE);
      assert(parseDirection(makeDirectionSdp("sendrecv", "sendrecv")) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);

      // Neither states one: sendrecv is the SDP default.
      assert(parseDirection(makeDirectionSdp(0, 0)) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
   }

   // Direction is resolved per media line, and each overrides the session independently.
   // This is the shape of a SIPREC recorder offer: a session level a=sendrecv from the
   // browser, with both m= lines forced to a=sendonly.
   {
      Data txt("v=0\r\n"
         "o=test 1 1 IN IP4 10.0.0.1\r\n"
         "s=-\r\n"
         "c=IN IP4 10.0.0.1\r\n"
         "t=0 0\r\n"
         "a=sendrecv\r\n"
         "m=audio 45894 RTP/AVP 0\r\n"
         "a=label:1\r\n"
         "a=sendonly\r\n"
         "m=audio 45896 RTP/AVP 0\r\n"
         "a=label:2\r\n"
         "a=recvonly\r\n"
         "m=audio 45898 RTP/AVP 0\r\n"
         "a=label:3\r\n");

      assert(parseDirection(txt, 0) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDONLY);
      assert(parseDirection(txt, 1) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_RECVONLY);
      // Third line states no direction of its own, so it inherits the session default.
      assert(parseDirection(txt, 2) == sdpcontainer::SdpMediaLine::DIRECTION_TYPE_SENDRECV);
   }

   // SRTP key lifetimes (RFC 4568 6.1): a non-zero decimal number or 2^n, no more than the
   // crypto-suite's maximum of 2^48.  A lifetime that is too large or otherwise invalid makes
   // the whole a=crypto line invalid.  The n of a 2^n lifetime comes from the offer, so a
   // huge n must be rejected without costing one step per unit of n.
   {
      CritLog(<< "Testing SRTP key lifetimes");

      assert(parseCryptoLifetime("") == 0);  // not given
      assert(parseCryptoLifetime("|2^20") == 1048576);
      assert(parseCryptoLifetime("|2^31") == 2147483648u);
      assert(parseCryptoLifetime("|2^0") == 1);
      assert(parseCryptoLifetime("|2^32") == UINT64_C(4294967296));
      assert(parseCryptoLifetime("|2^47") == UINT64_C(140737488355328));
      assert(parseCryptoLifetime("|2^48") == UINT64_C(281474976710656));
      // Decimal form, including one at the very end of the attribute
      assert(parseCryptoLifetime("|1048576") == 1048576);
      assert(parseCryptoLifetime("|4294967296") == UINT64_C(4294967296));
      assert(parseCryptoLifetime("|281474976710656") == UINT64_C(281474976710656));

      // Too large
      assert(keyInfoIsInvalid("|2^49"));
      assert(keyInfoIsInvalid("|2^4294967295"));
      assert(keyInfoIsInvalid("|2^99999999999"));
      assert(keyInfoIsInvalid("|2^99999999999999999999"));  // doesn't fit in 64 bits either
      assert(keyInfoIsInvalid("|281474976710657"));
      assert(keyInfoIsInvalid("|99999999999999999999"));
      // Otherwise invalid
      assert(keyInfoIsInvalid("|0"));
      assert(keyInfoIsInvalid("|3^20"));  // only powers of 2 may use ^
      assert(keyInfoIsInvalid("|10^6"));
      assert(keyInfoIsInvalid("|2^"));
      assert(keyInfoIsInvalid("|"));
      assert(keyInfoIsInvalid("|x"));
   }

   // MKI (RFC 4568 6.1, 9.2): mki-value ":" mki-length, the length in 1..128.  An MKI with no
   // length makes the line invalid.
   {
      CritLog(<< "Testing SRTP MKI");

      sdpcontainer::SdpMediaLine::SdpCrypto::SdpCryptoKeyParam keyParam;
      assert(parseKeyInfo("|2^20|1:4", keyParam));
      assert(keyParam.getSrtpLifetime() == 1048576);
      assert(keyParam.getSrtpMkiValue() == 1);
      assert(keyParam.getSrtpMkiLength() == 4);

      assert(parseKeyInfo("|1048576|7:128", keyParam));
      assert(keyParam.getSrtpLifetime() == 1048576);
      assert(keyParam.getSrtpMkiValue() == 7);
      assert(keyParam.getSrtpMkiLength() == 128);

      // MKI with no lifetime
      assert(parseKeyInfo("|1:4", keyParam));
      assert(keyParam.getSrtpLifetime() == 0);
      assert(keyParam.getSrtpMkiValue() == 1);
      assert(keyParam.getSrtpMkiLength() == 4);

      assert(keyInfoIsInvalid("|2^20|1"));     // no length
      assert(keyInfoIsInvalid("|1048576|1"));
      assert(keyInfoIsInvalid("|2^20|1:"));
      assert(keyInfoIsInvalid("|2^20|1:0"));   // length out of range
      assert(keyInfoIsInvalid("|2^20|1:129"));
      assert(keyInfoIsInvalid("|2^49|1:4"));   // bad lifetime still counts with an MKI

      // The value has to fit in mki-length bytes
      assert(parseKeyInfo("|2^20|255:1", keyParam));
      assert(keyParam.getSrtpMkiValue() == 255);
      assert(keyInfoIsInvalid("|2^20|256:1"));
      assert(parseKeyInfo("|4294967295:4", keyParam));
      assert(keyParam.getSrtpMkiValue() == 4294967295u);
      assert(keyInfoIsInvalid("|4294967296:4"));
      assert(parseKeyInfo("|2^20|4294967296:5", keyParam));
      assert(keyParam.getSrtpMkiValue() == UINT64_C(4294967296));
      assert(keyInfoIsInvalid("|2^20|72057594037927936:7"));  // 2^56
      assert(parseKeyInfo("|2^20|18446744073709551615:8", keyParam));
      assert(keyParam.getSrtpMkiValue() == UINT64_C(18446744073709551615));
      assert(keyParam.getSrtpMkiLength() == 8);
      assert(parseKeyInfo("|2^20|18446744073709551615:128", keyParam));
      assert(keyParam.getSrtpMkiValue() == UINT64_C(18446744073709551615));
      assert(keyParam.getSrtpMkiLength() == 128);
      // An MKI value that doesn't fit in 64 bits can't be stored, so the line is dropped
      assert(keyInfoIsInvalid("|2^20|18446744073709551616:9"));
   }

   // Several key parameters, FEC_KEY, and dropping only the invalid line
   {
      CritLog(<< "Testing SRTP key parameter lists and FEC_KEY");

      sdpcontainer::SdpMediaLine::SdpCrypto crypto;
      Data keyParams = Data(CryptoKey) + "|2^20|1:4;" + CryptoKey + "|2^48|2:4";
      assert(parseKeyParams(keyParams.c_str(), crypto));
      assert(crypto.getCryptoKeyParams().size() == 2);
      assert(crypto.getCryptoKeyParams().front().getSrtpLifetime() == 1048576);
      assert(crypto.getCryptoKeyParams().front().getSrtpMkiValue() == 1);
      assert(crypto.getCryptoKeyParams().back().getSrtpLifetime() == UINT64_C(281474976710656));
      assert(crypto.getCryptoKeyParams().back().getSrtpMkiValue() == 2);

      // One bad key parameter makes the whole line invalid
      keyParams = Data(CryptoKey) + "|2^20|1:4;" + CryptoKey + "|2^49|2:4";
      assert(!parseKeyParams(keyParams.c_str(), crypto));

      // FEC_KEY uses the same format and rules (RFC 4568 6.3.5)
      Data fecKey = Data("FEC_KEY=") + CryptoKey + "|2^48|2:4";
      assert(parseKeyParams(CryptoKey, crypto, fecKey.c_str()));
      assert(crypto.getSrtpFecKey().getKeyMethod() == sdpcontainer::SdpMediaLine::CRYPTO_KEY_METHOD_INLINE);
      assert(crypto.getSrtpFecKey().getSrtpLifetime() == UINT64_C(281474976710656));
      assert(crypto.getSrtpFecKey().getSrtpMkiValue() == 2);
      assert(crypto.getSrtpFecKey().getSrtpMkiLength() == 4);
      fecKey = Data("FEC_KEY=") + CryptoKey + "|2^49";
      assert(!parseKeyParams(CryptoKey, crypto, fecKey.c_str()));
      fecKey = Data("FEC_KEY=") + CryptoKey + "|2^20|1";
      assert(!parseKeyParams(CryptoKey, crypto, fecKey.c_str()));

      // Session parameters that end too early
      assert(!parseKeyParams(CryptoKey, crypto, "KDR"));
      assert(!parseKeyParams(CryptoKey, crypto, "WSH=x"));

      // An invalid line is dropped but the other a=crypto lines and the SDP are kept
      Data badLine = Data("1 AES_CM_128_HMAC_SHA1_80 ") + CryptoKey + "|2^";
      Data goodLine = Data("2 AES_CM_128_HMAC_SHA1_32 ") + CryptoKey + "|2^20";
      sdpcontainer::SdpMediaLine::CryptoList cryptos = parseCryptos(badLine, goodLine.c_str());
      assert(cryptos.size() == 1);
      assert(cryptos.front().getTag() == 2);
      assert(cryptos.front().getSuite() == sdpcontainer::SdpMediaLine::CRYPTO_SUITE_TYPE_AES_CM_128_HMAC_SHA1_32);
      assert(cryptos.front().getCryptoKeyParams().front().getSrtpLifetime() == 1048576);
   }

   CritLog(<< "SdpHelper Test Driver Finished - all tests passed");

   return 0;
}

/* ====================================================================

 Copyright (c) 2026, SIP Spectrum, Inc. https://www.sipspectrum.com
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
