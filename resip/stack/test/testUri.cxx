#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <memory>
#include <iostream>
#include <set>
#include <unordered_map>

#include "TestSupport.hxx"
#include "resip/stack/UnknownParameterType.hxx"
#include "resip/stack/Uri.hxx"
#include "rutil/DataStream.hxx"
#include "rutil/Logger.hxx"
#include "rutil/DnsUtil.hxx"
#include "rutil/ParseBuffer.hxx"
#include "resip/stack/SipMessage.hxx"
#include "resip/stack/Helper.hxx"

using namespace resip;
using namespace std;

#define RESIPROCATE_SUBSYSTEM Subsystem::TEST

int
main(int argc, char* argv[])
{
   Log::Level l = Log::Debug;
   Log::initialize(Log::Cerr, l, argv[0]);
   initNetwork();

   {
      const char* problem_uri = "sip:p66640t1741689630m63140c193s3@10.106.171.88:5094;+g.3gpp.accesstype=\"cellular\";+sip.instance=\"<urn:gsma:imei:35548888-144050-0>\";+g.3gpp.icsi-ref=\"urn%3Aurn-7%3A3gpp-service.ims.icsi.mmtel\"";

      try
      {
         NameAddr contact(problem_uri);
         //cout << Data::from(problem_uri) << endl;
         assert(contact.param(p_Instance) == Data("<urn:gsma:imei:35548888-144050-0>"));
         assert(contact.param(UnknownParameterType("+g.3gpp.accesstype")) == Data("cellular"));
         assert(contact.param(UnknownParameterType("+g.3gpp.icsi-ref")) == Data("urn%3Aurn-7%3A3gpp-service.ims.icsi.mmtel"));
      }
      catch (ParseException e)
      {
         cout << e.getMessage();
         return -1;
      }
   }

   {
      Uri uri("sip:speedy_AT_home.com@whistler.gloo.net:5062");
      uri.scheme() = Symbols::Pres;
      assert(Data::from(uri) == "pres:speedy_AT_home.com@whistler.gloo.net:5062");
   }

   {
      const char* a = "alice";
      const char* e = "example.com";

      NameAddr alice;
      alice.uri().user() = a;
      alice.uri().host() = e;

      NameAddr realm;
      realm.uri().host() = e;

      NameAddr aliceContact;
      aliceContact.uri().user() = a;
      aliceContact.uri().host() = "127.1.0.1";
      aliceContact.uri().port() = 32678;

      unique_ptr<SipMessage> msg(Helper::makeRegister(alice, alice, aliceContact));

      cout << *msg << endl;

      // Make the data
      NameAddr original(aliceContact);
      original.uri().param(UnknownParameterType("x")) = Data("\"1\"");

      Uri tmp = original.uri();
      Data buf;
      DataStream oldNA(buf);
      oldNA << Symbols::LA_QUOTE;
      oldNA << original.uri().scheme();
      oldNA << Symbols::COLON;
      oldNA << original.uri().getAor();
      oldNA << Symbols::RA_QUOTE;
      oldNA.flush();

      NameAddr modified;
      modified.uri() = tmp; // copy parameters;
      modified.uri().host() = e;
      modified.uri().port() = 65530;
      modified.uri().user() = "alphabet-soup";

      Data gruuData(Data::from(modified.uri()));
      msg->header(h_Contacts).back().param(p_pubGruu) = gruuData;

      cout << *msg << endl;

      Uri s1("sip:alice@example.com;gr=\"foo@example.com\"");
      Uri s2("sip:alice@example.com;gr=\"foo@example.com\"");
      assert(s1.param(p_gr) == Data("foo@example.com"));
      assert(s2.param(p_gr) == Data("foo@example.com"));
      cout << s1 << endl;
      cout << s2 << endl;
      cout << endl;
      Uri s3("sip:alice@example.com");
      s3.param(UnknownParameterType("foo")) = Data("value");
      Uri s4("sip:alice@example.com");
      s4.param(UnknownParameterType("foo")) = Data("\"value\"");
      cout << "s3's param =" << s3.param(UnknownParameterType("foo")) << endl;
      cout << "s4's param =" << s4.param(UnknownParameterType("foo")) << endl;
      cout << "s3 = " << s3 << endl;
      cout << "s4 = " << s4 << endl;
      Uri s5(s4);
      cout << "s5 = " << s5 << endl;
      Data s5d(Data::from(s5));
      cout << "s5d = " << s5d << endl;

      Uri s6("sip:bob@example.com");
      s6.host();

      Uri s7("sip:testproxy.example.com");
      assert(s7.user().empty());
      s7.user() = "test";
      assert(!s7.user().empty());
      s7.user().clear();
      assert(s7.user().empty());

      NameAddr na1;
      na1.uri().user() = "alice";
      na1.uri().host() = "example.com";

      Data q("\"");
      na1.param(UnknownParameterType("foo")) = Data(q + Data::from(s6) + q);
      NameAddr na2(na1);
      cout << "na1=" << na1 << endl;
      cout << "na2=" << na2 << endl;
   }

   {
      // Test order irrelevance of known parameters
      Uri sip1("sip:user@domain;ttl=15;method=foo");
      Uri sip2("sip:user@domain;method=foo;ttl=15");

      cerr << "!!" << sip1.host() << endl;
      cerr << "!!" << sip2.host() << endl;

      assert (sip1 == sip2);
      assert (sip2 == sip1);

#ifdef USE_NETNS
      cerr << "Testing NETNS" << endl;

      sip1.netNs() = "ns1";
      assert(sip1.netNs() == "ns1");
      assert(!(sip1 == sip2));
      assert(!(sip2 == sip1));
      Uri sip3(sip1);
      assert(sip1 == sip3);
      assert(!(sip2 == sip3));
      assert(!(sip3 == sip2));
      sip2 = sip1;
      assert(sip1 == sip2);
      assert(sip2 == sip1);
#endif
   }

   {
      assert(DnsUtil::isIpV6Address("::1"));
   }

#ifdef USE_IPV6
   {
      cerr << "!! " << DnsUtil::canonicalizeIpV6Address("FEDC:BA98:7654:3210:FEDC:BA98:7654:3210") << endl;
      assert(DnsUtil::canonicalizeIpV6Address("FEDC:BA98:7654:3210:FEDC:BA98:7654:3210") ==
             "fedc:ba98:7654:3210:fedc:ba98:7654:3210");
   }

   {
      cerr << "!! " << DnsUtil::canonicalizeIpV6Address("5f1b:df00:ce3e:e200:20:800:121.12.131.12") << endl;
      assert(DnsUtil::canonicalizeIpV6Address("5f1b:df00:ce3e:e200:20:800:121.12.131.12") ==
             "5f1b:df00:ce3e:e200:20:800:790c:830c");
   }

   {
      cerr << "!! " << DnsUtil::canonicalizeIpV6Address("5f1B::20:800:121.12.131.12") << endl;
      assert(DnsUtil::canonicalizeIpV6Address("5f1B::20:800:121.12.131.12") ==
             "5f1b::20:800:790c:830c");
   }
   
   {
      Uri uri("sip:[5f1b:df00:ce3e:e200:20:800:121.12.131.12]");

      cerr << "!! " << uri.host() << endl;
      assert(uri.host() == "5f1b:df00:ce3e:e200:20:800:121.12.131.12");
      cerr << "!! " << Data::from(uri) << endl;
      assert(Data::from(uri) == "sip:[5f1b:df00:ce3e:e200:20:800:121.12.131.12]");
   }

   {
      Uri uri("sip:user@[5f1b:df00:ce3e:e200:20:800:121.12.131.12]");

      cerr << "!! " << uri.host() << endl;
      assert(uri.host() == "5f1b:df00:ce3e:e200:20:800:121.12.131.12");
      cerr << "!! " << Data::from(uri) << endl;
      assert(Data::from(uri) == "sip:user@[5f1b:df00:ce3e:e200:20:800:121.12.131.12]");
   }
#endif
   
   {
      Uri uri("sips:192.168.2.12");

      assert(uri.scheme() == "sips");
      assert(uri.password() == "");
      assert(uri.userParameters() == "");
      assert(uri.host() == "192.168.2.12");
      assert(uri.port() == 0);
   }

   {
      Uri uri("sips:host.foo.com");
      assert(uri.scheme() == "sips");
      assert(uri.password() == "");
      assert(uri.userParameters() == "");
      assert(uri.host() == "host.foo.com");
      assert(uri.port() == 0);
   }

   {
      Uri uri("sip:user;x-v17:password@host.com:5555");

      cerr << "user!!" << uri.user() << endl;
      cerr << "password!!" << uri.password() << endl;
      cerr << "userParams!!" << uri.userParameters() << endl;

      assert(uri.scheme() == "sip");
      assert(uri.user() == "user;x-v17");
      assert(uri.password() == "password");
      assert(uri.userParameters() == "");
      assert(uri.host() == "host.com");
      assert(uri.port() == 5555);
   }

   {
      // A port above 65535 must not parse: Tuple stores it with
      // htons(), which would silently truncate it to a different
      // port (70000 -> 4464, 70596 -> 5060), and values above
      // INT_MAX would also wrap Uri::mPort (int) negative.
      Uri uri("sip:user@host.com:65535");
      assert(uri.port() == 65535);

      for (const char* bad : {"sip:user@host.com:65536",
                              "sip:user@host.com:70000",
                              "sip:user@host.com:4294967295"})
      {
         try
         {
            Uri badUri(bad);
            (void)badUri.port();
            assert(false);
         }
         catch (ParseException&)
         {
         }
      }
   }

   {
      // test bad parses
      try
      {
         Uri("noscheme@foo.com:1202");
         assert(false);
      }
      catch (ParseException&)
      {
      }
   }
   
   {
      Uri w1("sip:wombat@192.168.2.221:5062;transport=Udp");
      Uri w2("sip:wombat@192.168.2.221:5063;transport=Udp");
      assert(w1 != w2);
      assert(w1 < w2);
   }
   {
      Uri tel("tel:+358-555-1234567;pOstd=pP2;isUb=1411");
      assert(tel.user() == "+358-555-1234567");

      assert(Data::from(tel) == "tel:+358-555-1234567;pOstd=pP2;isUb=1411");
   }

   {
      // ENUM (RFC 3824): tel: URIs, and sip:/sips: URIs with user=phone and
      // an E.164 user, are searchable
      assert(Uri("tel:+14155551212").isEnumSearchable());
      assert(Uri("sip:+14155551212@enum.test;user=phone").isEnumSearchable());
      assert(Uri("sips:+14155551212@enum.test;user=phone").isEnumSearchable());
      assert(Uri("sip:+14155551212@enum.test;user=PHONE").isEnumSearchable());
      assert(!Uri("sip:+14155551212@enum.test").isEnumSearchable());
      assert(!Uri("sip:+14155551212@enum.test;user=ip").isEnumSearchable());
      assert(!Uri("sip:14155551212@enum.test;user=phone").isEnumSearchable());
      assert(!Uri("sip:alice@enum.test;user=phone").isEnumSearchable());
      assert(!Uri("sip:+1415555121234567@enum.test;user=phone").isEnumSearchable());

      std::vector<Data> suffixes;
      suffixes.push_back("e164.arpa");
      std::vector<Data> lookups = Uri("sip:+14155551212@enum.test;user=phone").getEnumLookups(suffixes);
      assert(lookups.size() == 1);
      assert(lookups[0] == "2.1.2.1.5.5.5.5.1.4.1.e164.arpa");
      assert(Uri("tel:+14155551212").getEnumLookups(suffixes) == lookups);
   }

   {
      Uri tel("tel:+358-555-1234567;pOstd=pP2;isUb=1411");
      Uri sip(Uri::fromTel(tel, Uri("sip:company.com")));

      cerr << "!! " << Data::from(sip) << endl;
      assert(Data::from(sip) == "sip:+358-555-1234567;isub=1411;postd=pp2@company.com;user=phone");
   }

   {
      Uri tel("tel:+358-555-1234567;foo=bar;aaaa=baz;pOstd=pP2;isUb=1411");
      Uri sip(Uri::fromTel(tel, Uri("sip:company.com")));

      cerr << "!! " << Data::from(sip) << endl;
      assert(Data::from(sip) == "sip:+358-555-1234567;isub=1411;postd=pp2;aaaa=baz;foo=bar@company.com;user=phone");
   }
   
   {
      Uri tel("tel:+358-555-1234567;postd=pp22");
      Uri sip(Uri::fromTel(tel, Uri("sip:foo.com")));
      assert(Data::from(sip) == "sip:+358-555-1234567;postd=pp22@foo.com;user=phone");
   }
   {
      Uri tel1("tel:+358-555-1234567;postd=pp22");
      Uri tel2("tel:+358-555-1234567;POSTD=PP22");
      cerr << "tel1=" << tel1 << " user=" << tel1.user() << endl;
      cerr << "tel2=" << tel2 << " user=" << tel2.user() << endl;
      assert (tel1 == tel2);
   }
   {
      Uri tel1("sip:+358-555-1234567;postd=pp22@foo.com;user=phone");
      Uri tel2("sip:+358-555-1234567;POSTD=PP22@foo.com;user=phone");
      assert (tel1 != tel2);
   }
   {
      Uri tel1("tel:+358-555-1234567;postd=pp22;isub=1411");
      Uri tel2("tel:+358-555-1234567;isub=1411;postd=pp22");
      // requires us to parse the user parameters
      //assert (tel1 == tel2);
   }
   {
      Uri tel1("sip:+358-555-1234567;postd=pp22;isub=1411@foo.com;user=phone");
      Uri tel2("sip:+358-555-1234567;isub=1411;postd=pp22@foo.com;user=phone");
      assert (tel1 != tel2);
   }
   {
      Uri tel1("tel:+358-555-1234567;postd=pp22");
      Uri tel2("tel:+358-555-1234567;POSTD=PP22");
      Uri sip1(Uri::fromTel(tel1, Uri("sip:foo.com")));
      Uri sip2(Uri::fromTel(tel2, Uri("sip:foo.com")));
      assert (sip1 == sip2);
      assert (Data::from(sip1) == "sip:+358-555-1234567;postd=pp22@foo.com;user=phone");
      assert (Data::from(sip2) == "sip:+358-555-1234567;postd=pp22@foo.com;user=phone");
   }
   {
      Uri tel1("tel:+358-555-1234567;tsp=a.b;phone-context=5");
      Uri tel2("tel:+358-555-1234567;phone-context=5;tsp=a.b");
      Uri sip1(Uri::fromTel(tel1, Uri("sip:foo.com")));
      Uri sip2(Uri::fromTel(tel2, Uri("sip:foo.com")));
      assert (sip1 == sip2);
      assert (Data::from(sip1) == "sip:+358-555-1234567;phone-context=5;tsp=a.b@foo.com;user=phone");
      assert (Data::from(sip2) == "sip:+358-555-1234567;phone-context=5;tsp=a.b@foo.com;user=phone");
   }

   {
      Uri uri("sip:fluffy@iii.ca:666");
      assert(uri.scheme() == "sip");
      assert(uri.user() == "fluffy");
      assert(uri.host() == "iii.ca");
      assert(uri.port() == 666);
   }
   
   {
      Uri uri("sip:fluffy@iii.ca;transport=tcp");
      assert(uri.param(p_transport) == "tcp");
   }
   
   {
      Uri uri("sips:fluffy@iii.ca;transport=tls");
      assert(uri.scheme() == "sips");
      assert(uri.param(p_transport) == "tls");
   }
   
   {
      Uri uri("sip:fluffy@iii.ca;transport=sctp");
      assert(uri.param(p_transport) == "sctp");
   }
   
   {
      Uri uri("sip:fluffy:password@iii.ca");
      assert(uri.password() == "password");
   }

   {
      Uri uri("sip:fluffy@iii.ca;user=phone;ttl=5;lr;maddr=1.2.3.4");
      assert(uri.param(p_ttl) == 5);
      assert(uri.exists(p_lr) == true);
      assert(uri.param(p_maddr) == "1.2.3.4");
      assert(uri.param(p_user) == "phone");
   }
 
   {
      Uri uri("sip:fluffy@iii.ca;x-fluffy=foo");
      assert(uri.exists(UnknownParameterType("x-fluffy")) == true);
      assert(uri.exists(UnknownParameterType("x-fufu")) == false);
      assert(uri.param(UnknownParameterType("x-fluffy")) == "foo");
   }
 
   {
      Uri uri("sip:fluffy@iii.ca;method=MESSAGE");
      assert(uri.param(p_method) == "MESSAGE");
   }

   {
      Uri uri("sip:+1(408) 444-1212:666@gw1");
      assert(uri.user() == "+1(408) 444-1212");
      assert(uri.password() == "666");
      assert(uri.host() == "gw1");
   }
 
   {
      Uri uri("sip:fluffy;x-utag=foo@iii.ca");
      assert(uri.user() == "fluffy;x-utag=foo");
      assert(uri.host() == "iii.ca");

      Data out(Data::from(uri));
      assert(out == "sip:fluffy;x-utag=foo@iii.ca");
   }

   {
      Uri uri("sip:fluffy;x-utag=foo:password@iii.ca");
      assert(uri.user() == "fluffy;x-utag=foo");
      assert(uri.host() == "iii.ca");
      assert(uri.password() == "password");

      Data out(Data::from(uri));
      cerr << "!! " << out << endl;
      assert(out == "sip:fluffy;x-utag=foo:password@iii.ca");
   }

   {
      Uri uri("tel:+14086661212");
      assert(uri.user() == "+14086661212");
      assert(uri.userParameters() == "");
      assert(uri.host() == "");
      assert(uri.password() == "");

      Data out(Data::from(uri));
      cerr << "!! " << out << endl;
      assert(out == "tel:+14086661212");
   }

   {
      Uri uri("tel:+14086661212;foo=bie");
      assert(uri.user() == "+14086661212");
      assert(uri.userParameters() == "foo=bie");
      assert(uri.host() == "");
      assert(uri.password() == "");

      Data out(Data::from(uri));
      cerr << "!! " << out << endl;
      assert(out == "tel:+14086661212;foo=bie");
   }

   {
      Uri uri("tel:+14086661212;");
      assert(uri.user() == "+14086661212");
      assert(uri.userParameters() == "");
      assert(uri.host() == "");
      assert(uri.password() == "");

      Data out(Data::from(uri));
      cerr << "!! " << out << endl;
      assert(out == "tel:+14086661212");
   }

   {
      Uri uri("sip:;:@");
      cerr << "uri.user() = " << uri.user() << endl;
      assert(uri.user() == ";");
      assert(uri.userParameters() == "");
      assert(uri.host() == "");
      assert(uri.password() == "");

      Data out(Data::from(uri));
      cerr << "!! " << out << endl;
      assert(out == "sip:;");
   }

   {
      Uri uri("tel:+1 (408) 555-1212");
      assert(uri.scheme() == "tel");
   }
   // Tests for user-less uris (was broken accidentally v1.44 Uri.cxx)
   {
     Data original("sip:1.2.3.4:5060");
     Data encoded;
     Uri uri(original);

     DataStream ds(encoded);
     uri.encode(ds);
     ds.flush();
     cout << "!! original data: " << original << endl;
     cout << "!! original uri : " << uri << endl;
     cout << "!! encoded  data: " << encoded << endl;

     assert( encoded == original );
   }

   {
      // Test order irrelevance of unknown parameters
      Uri sip1("sip:user@domain;foo=bar;baz=qux");
      Uri sip2("sip:user@domain;baz=qux;foo=bar");
      assert (sip1 == sip2);
      assert (sip2 == sip1);
   }

   {
      // Test order irrelevance of known parameters
      Uri sip1("sip:user@domain;ttl=15;method=foo");
      Uri sip2("sip:user@domain;method=foo;ttl=15");

      assert (sip1 == sip2);
      assert (sip2 == sip1);
   }

   // Test significant URI params.
   // user/ttl/method/maddr/transport in one URI only should never match.
   {
      Uri uri1("sip:bob@example.com;user=phone");
      Uri uri2("sip:bob@example.com");
      assert(uri1 != uri2);
   }

   {
      Uri uri1("sip:bob@example.com;ttl=60");
      Uri uri2("sip:bob@example.com");
      assert(uri1 != uri2);
   }

   {
      Uri uri1("sip:bob@example.com;method=INVITE");
      Uri uri2("sip:bob@example.com");
      assert(uri1 != uri2);
   }

   {
      Uri uri1("sip:carol@example.com;maddr=192.168.1.1");
      Uri uri2("sip:carol@example.com");
      assert(uri1 != uri2);
   }

   // Other parameters in one URI only should be ignored.
   {
      Uri uri1("sip:dave@example.com;lr");
      Uri uri2("sip:dave@example.com");
      assert(uri1 == uri2);
   }

   {
      Uri uri1("sip:eve@example.com;test=123");
      Uri uri2("sip:eve@example.com");
      assert(uri1 == uri2);
   }
   
   // Test known `gr` URI parameter.
   {
      Uri sip1("sip:janet@example.com");
      Uri sip2("sip:janet@example.com;gr=urn:uuid:123");
      assert(sip1 == sip2);  // Ignored when appearing in only one URI.
   }

   {
      Uri sip1("sip:janet@example.com;gr=urn:uuid:123");
      Uri sip2("sip:janet@example.com;gr=urn:uuid:321");
      assert(sip1 != sip2);  // Considered when appearing in both URIs.
   }

   {
      Uri sip1("sip:janet@example.com;gr=urn:uuid:123");
      Uri sip2("sip:janet@example.com;gr=urn:uuid:123");
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:janet@example.com");
      Uri sip2("sip:janet@example.com;gr");
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:janet@example.com;gr");
      Uri sip2("sip:janet@example.com;gr");
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:janet@example.com;gr");
      Uri sip2("sip:janet@example.com;gr=urn:uuid:123");
      assert(sip1 != sip2);
   }

   // Test known `rinstance` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;rinstance=a3f7b2c1");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;rinstance=a3f7b2c1");
      Uri sip2("sip:alice@example.com;rinstance=a3f7b2c1");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;rinstance=a3f7b2c1");
      Uri sip2("sip:alice@example.com;rinstance=d4e8f9a0");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test known `ob` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;ob");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ob");
      Uri sip2("sip:alice@example.com;ob");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   // Test known `comp` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;comp=sigcomp");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;comp=sigcomp");
      Uri sip2("sip:alice@example.com;comp=sigcomp");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;comp=other");
      Uri sip2("sip:alice@example.com;comp=sigcomp");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test known `ext` URI parameter. 
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;ext=123");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ext=123");
      Uri sip2("sip:alice@example.com;ext=123");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ext=123");
      Uri sip2("sip:alice@example.com;ext=456");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test known `duration` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;duration=30");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;duration=30");
      Uri sip2("sip:alice@example.com;duration=30");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;duration=30");
      Uri sip2("sip:alice@example.com;duration=60");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test `ws-src-ip` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;ws-src-ip=192.168.1.1");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ws-src-ip=192.168.1.1");
      Uri sip2("sip:alice@example.com;ws-src-ip=192.168.1.1");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ws-src-ip=192.168.1.1");
      Uri sip2("sip:alice@example.com;ws-src-ip=192.168.1.2");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test `ws-src-port` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;ws-src-port=8080");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ws-src-port=8080");
      Uri sip2("sip:alice@example.com;ws-src-port=8080");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;ws-src-port=8080");
      Uri sip2("sip:alice@example.com;ws-src-port=9090");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test `sigcomp-id` URI parameter.
   {
      Uri sip1("sip:alice@example.com");
      Uri sip2("sip:alice@example.com;sigcomp-id=urn:uuid:0C67446E-F1A1-11D9-94D3-000A95A0E128");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;sigcomp-id=urn:uuid:0C67446E-F1A1-11D9-94D3-000A95A0E128");
      Uri sip2("sip:alice@example.com;sigcomp-id=urn:uuid:0C67446E-F1A1-11D9-94D3-000A95A0E128");
      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      Uri sip1("sip:alice@example.com;sigcomp-id=urn:uuid:0C67446E-F1A1-11D9-94D3-000A95A0E128");
      Uri sip2("sip:alice@example.com;sigcomp-id=urn:uuid:0C67446E-F1A1-11D9-94D3-000A95A0E129");

      assert(sip1 < sip2);
      assert((sip2 < sip1) == false);
      assert(sip1 != sip2);
   }

   // Test parameters ordering.
   {
      // Known significant parameter single URI.
      Uri sip1("sip:janet@example.com");
      Uri sip2("sip:janet@example.com;ttl=5");

      assert(sip1 != sip2);
      assert((sip1 < sip2) == false);
      assert(sip2 < sip1);
   }

   {
      // Known significant parameter both URIs.
      Uri sip1("sip:janet@example.com;ttl=5");
      Uri sip2("sip:janet@example.com;ttl=5");
      Uri sip3("sip:janet@example.com;ttl=17");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);

      assert(sip2 < sip3);
      assert((sip3 < sip2) == false);
      assert(sip2 != sip3);
   }

   {
      // Known parameter single URI.
      Uri sip1("sip:janet@example.com");
      Uri sip2("sip:janet@example.com;gr=urn:uuid:123");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      // Known parameter both URIs.
      Uri sip1("sip:janet@example.com;gr=urn:uuid:123");
      Uri sip2("sip:janet@example.com;gr=urn:uuid:123");
      Uri sip3("sip:janet@example.com;gr=urn:uuid:321");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);

      assert(sip2 < sip3);
      assert((sip3 < sip2) == false);
      assert(sip2 != sip3);
   }

   {
      // Unknown parameter single URI.
      Uri sip1("sip:janet@example.com");
      Uri sip2("sip:janet@example.com;test=135");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);
   }

   {
      // Unknown parameter both URIs.
      Uri sip1("sip:janet@example.com;test=135");
      Uri sip2("sip:janet@example.com;test=135");
      Uri sip3("sip:janet@example.com;test=531");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);

      assert(sip2 < sip3);
      assert((sip3 < sip2) == false);
      assert(sip2 != sip3);
   }

   {
      // Mixed params.
      Uri sip1("sip:janet@example.com;ttl=5;gr=urn:uuid:123");
      Uri sip2("sip:janet@example.com;ttl=5;gr=urn:uuid:123;test=135");
      Uri sip3("sip:janet@example.com;ttl=17;gr=urn:uuid:123;test=135");

      assert((sip1 < sip2) == false);
      assert((sip2 < sip1) == false);
      assert(sip1 == sip2);

      assert(sip1 < sip3);
      assert((sip3 < sip1) == false);
      assert(sip1 != sip3);

      assert(sip2 < sip3);
      assert((sip3 < sip2) == false);
      assert(sip2 != sip3);
   }


   // tests from 3261 19.1.4
   {
      Uri sip1("sip:alice@atlanta.com;transport=TCP");
      Uri sip2("sip:alice@AtLanTa.CoM;Transport=tcp");

      assert(sip1 == sip2);
      assert(sip2 == sip1);
   }

   {
      Uri sip1("sip:carol@chicago.com");
      Uri sip2("sip:carol@chicago.com;newparam=5");
      Uri sip3("sip:carol@chicago.com;security=on");

      assert(sip1 == sip2);
      assert(sip2 == sip1);
      assert(sip2 == sip3);
      assert(sip3 == sip2);
      assert(sip3 == sip1);
      assert(sip1 == sip3);
   }

   {
      Uri sip1("sip:biloxi.com;transport=tcp;method=REGISTER?to=sip:bob%40biloxi.com");
      Uri sip2("sip:biloxi.com;method=REGISTER;transport=tcp?to=sip:bob%40biloxi.com");

      assert(sip1 == sip2);
      assert(sip2 == sip1);
   }

  {
     Uri sip1("sip:alice@atlanta.com?subject=project%20x&priority=urgent");
     Uri sip2("sip:alice@atlanta.com?priority=urgent&subject=project%20x");

     assert(sip1 == sip2);
     assert(sip2 == sip1);
  }

  {
     Uri sip1("SIP:ALICE@AtLanTa.CoM;Transport=udp"); // (different usernames)
     Uri sip2("sip:alice@AtLanTa.CoM;Transport=UDP");

     assert(sip1 != sip2);
  }

  {
     Uri sip1("sip:bob@biloxi.com"); // (can resolve to different ports)
     Uri sip2("sip:bob@biloxi.com:5060");

     assert(sip1 != sip2);
  }     

  {
     Uri sip1("sip:bob@biloxi.com"); // (can resolve to different transports)
     Uri sip2("sip:bob@biloxi.com;transport=udp");

     assert(sip1 != sip2);
  }     

  {
     Uri sip1("sip:bob@biloxi.com"); // (can resolve to different port and transports)
     Uri sip2("sip:bob@biloxi.com:6000;transport=tcp");

     assert(sip1 != sip2);
  }     

  // !dlb! we ignore embedded headers at the moment
  if (false)
  {
     Uri sip1("sip:carol@chicago.com"); // (different header component)
     Uri sip2("sip:carol@chicago.com?Subject=next%20meeting");

     assert(sip1 != sip2);
  }     

  {
     Uri sip1("sip:bob@phone21.boxesbybob.com"); // (even though that's what phone21.boxesbybob.com resolves to)
     Uri sip2("sip:bob@192.0.2.4");  

     assert(sip1 != sip2);
  }

  {
    Uri sip1("sip:carol@chicago.com");
    Uri sip2("sip:carol@chicago.com;security=on");
    Uri sip3("sip:carol@chicago.com;security=off");

    assert(sip1 == sip2);
    assert(sip1 == sip3);
    assert(sip2 != sip3);
    assert(sip3 != sip2);
  }

  {
    Uri sip1("sip:carol@chicago.com");
    Uri sip2("sip:carol@chicago.com:5060");
    Uri sip3("sip:1.2.3.4");
    Uri sip4("sip:1.2.3.4:5070");
    Uri sip1a("sip:carol@chicago.com;user=phone;foo=bar");
    Uri sip2a("sip:carol@chicago.com:5060;user=phone;foo=bar");
    Uri sip3a("sip:1.2.3.4;user=phone;foo=bar");
    Uri sip4a("sip:1.2.3.4:5070;user=phone;foo=bar");

    DebugLog( << "sip1.getAor==" << sip1.getAor() );
    DebugLog( << "sip1.getAorNoPort==" << sip1.getAorNoPort() );
    DebugLog( << "sip2.getAor==" << sip2.getAor() );
    DebugLog( << "sip2.getAorNoPort==" << sip2.getAorNoPort() );
    
    assert( sip1.getAor() == Data("carol@chicago.com") );
    assert( sip2.getAor() == Data("carol@chicago.com:5060") );
    assert( sip3.getAor() == Data("1.2.3.4") );
    assert( sip4.getAor() == Data("1.2.3.4:5070") );

    assert( sip1a.getAor() == Data("carol@chicago.com") );
    assert( sip2a.getAor() == Data("carol@chicago.com:5060") );
    assert( sip3a.getAor() == Data("1.2.3.4") );
    assert( sip4a.getAor() == Data("1.2.3.4:5070") );

    assert( sip1.getAorNoPort() == Data("carol@chicago.com") );
    assert( sip2.getAorNoPort() == Data("carol@chicago.com") );
    assert( sip3.getAorNoPort() == Data("1.2.3.4") );
    assert( sip4.getAorNoPort() == Data("1.2.3.4") );

    assert( sip1a.getAorNoPort() == Data("carol@chicago.com") );
    assert( sip2a.getAorNoPort() == Data("carol@chicago.com") );
    assert( sip3a.getAorNoPort() == Data("1.2.3.4") );
    assert( sip4a.getAorNoPort() == Data("1.2.3.4") );
  }

  // Displayname parse tests
  {
    NameAddr sip1("\"DispName\" <sip:user@host.com>");
    NameAddr sip2("\"DispName \"<sip:user@host.com>");
    NameAddr sip3("\"  DispName\"<sip:user@host.com>");
    NameAddr sip4("DispName <sip:user@host.com>");
    NameAddr sip5("DispName<sip:user@host.com>");
    NameAddr sip6("  DispName <sip:user@host.com>");
    NameAddr sip7("  DispName<sip:user@host.com>");
    NameAddr sip8("  Disp Name  <sip:user@host.com>");

    DebugLog( << "sip1.displayName=='" << sip1.displayName() << "'" );
    DebugLog( << "sip2.displayName=='" << sip2.displayName() << "'" );
    DebugLog( << "sip3.displayName=='" << sip3.displayName() << "'" );
    DebugLog( << "sip4.displayName=='" << sip4.displayName() << "'" );
    DebugLog( << "sip5.displayName=='" << sip5.displayName() << "'" );
    DebugLog( << "sip6.displayName=='" << sip6.displayName() << "'" );
    DebugLog( << "sip7.displayName=='" << sip7.displayName() << "'" );
    DebugLog( << "sip8.displayName=='" << sip8.displayName() << "'" );
    
    assert( sip1.displayName() == Data("DispName") );
    assert( sip2.displayName() == Data("DispName ") );
    assert( sip3.displayName() == Data("  DispName") );
    assert( sip4.displayName() == Data("DispName") );  
    assert( sip5.displayName() == Data("DispName") );
    assert( sip6.displayName() == Data("DispName") );  
    assert( sip7.displayName() == Data("DispName") ); 
    assert( sip8.displayName() == Data("Disp Name") );   

    assert( sip1.uri().getAor() == Data("user@host.com") );
    assert( sip2.uri().getAor() == Data("user@host.com") );
    assert( sip3.uri().getAor() == Data("user@host.com") );
    assert( sip4.uri().getAor() == Data("user@host.com") );
    assert( sip5.uri().getAor() == Data("user@host.com") );
    assert( sip6.uri().getAor() == Data("user@host.com") );
    assert( sip7.uri().getAor() == Data("user@host.com") );
    assert( sip8.uri().getAor() == Data("user@host.com") );
  }

   // Embedded header testing
   {
       NameAddr addr("sip:user@domain.com?Call-Info=%3csip:192.168.0.1%3e%3banswer-after=0");
       //cout << addr << endl;
       assert(Data::from(addr.uri()) == "sip:user@domain.com?Call-Info=%3csip:192.168.0.1%3e%3banswer-after=0");
       //cout << "CallInfo:  " << addr.uri().embedded().header(h_CallInfos).front() << endl;
       assert(Data::from(addr.uri().embedded().header(h_CallInfos).front()) == "<sip:192.168.0.1>;answer-after=0");
   }

   // URI containing special character #
   // technically, # is meant to be encoded, but some systems (Asterisk,
   // some Cisco gear) seem to send this un-encoded
   // Some carriers insert # between a phone number and a billing prefix
   {
      Uri uri = Uri("sip:1234#00442031111111@lvdx.com");
      //cout << "Encoded correctly: " << uri << endl;
      assert(Data::from(uri) == "sip:1234%2300442031111111@lvdx.com");

      Uri::setUriUserEncoding('#', false);
      uri = Uri("sip:1234#00442031111111@lvdx.com");
      //cout << "Non Encoded # for compatibility: " << uri << endl;
      assert(Data::from(uri) == "sip:1234#00442031111111@lvdx.com");
      Uri::setUriUserEncoding('#', true);
   }

   // An already-escaped '#' (%23) in the user part must be preserved on the
   // wire even when '#' encoding is disabled; it must not be unquoted to a bare
   // '#' (which is invalid in the RFC 3261 user part and rejected by strict
   // parsers downstream).
   {
      Uri::setUriUserEncoding('#', false);

      // user() still exposes the decoded value
      Uri uri = Uri("sip:1234%2300442031111111@lvdx.com");
      assert(uri.user() == "1234#00442031111111");
      assert(Data::from(uri) == "sip:1234%2300442031111111@lvdx.com");

      // ... and it survives a host retarget (which re-serializes the URI)
      uri.host() = "pn.internal";
      assert(Data::from(uri) == "sip:1234%2300442031111111@pn.internal");

      // a literal '#' input still passes through as a literal '#'
      Uri literalUri = Uri("sip:1234#00442031111111@lvdx.com");
      literalUri.host() = "pn.internal";
      assert(Data::from(literalUri) == "sip:1234#00442031111111@pn.internal");

      // modifying the user part after parse abandons the as-received bytes and
      // falls back to table-based escaping ('#' disabled -> bare '#')
      Uri modified = Uri("sip:1234%2300442031111111@lvdx.com");
      modified.user() = "5678#99";
      assert(Data::from(modified) == "sip:5678#99@lvdx.com");

      // the preserved bytes survive a copy and an assignment
      Uri copied = uri;
      assert(Data::from(copied) == "sip:1234%2300442031111111@pn.internal");
      Uri assigned;
      assigned = uri;
      assert(Data::from(assigned) == "sip:1234%2300442031111111@pn.internal");

      // a URI derived via getAorAsUri (e.g. used to build an on-wire Route)
      // also preserves the escaping
      Uri aorUri = Uri("sip:1234%2300442031111111@lvdx.com").getAorAsUri();
      assert(Data::from(aorUri) == "sip:1234%2300442031111111@lvdx.com");

      // an escaped user part followed by a password: the raw capture must cover
      // only the user part (up to the colon), not the password
      Uri withPassword = Uri("sip:1234%2300:secret@lvdx.com");
      withPassword.host() = "pn.internal";
      assert(Data::from(withPassword) == "sip:1234%2300:secret@pn.internal");

      Uri::setUriUserEncoding('#', true);

      // the raw form is emitted byte-for-byte: a lowercase escape stays
      // lowercase, and an escaped otherwise-safe character stays escaped
      // rather than being canonicalised by the encoding table
      assert(Data::from(Uri("sip:12%2a34@lvdx.com")) == "sip:12%2a34@lvdx.com");
   }

   {
      Uri uri = Uri("sip:1234#00442031111111;phone-context=+89@lvdx.com");
      assert(uri.userIsTelephoneSubscriber());
      Token telSub(uri.getUserAsTelephoneSubscriber());
      assert(telSub.value()=="1234#00442031111111");
      static ExtensionParameter p_phoneContext("phone-context");
      assert(telSub.exists(p_phoneContext));
      assert(telSub.param(p_phoneContext)=="+89");
      telSub.param(p_phoneContext)="+98";
      uri.setUserAsTelephoneSubscriber(telSub);
      assert(Data::from(uri) == "sip:1234%2300442031111111;phone-context=+98@lvdx.com");
   }

   {
      Uri uri = Uri("sip:+1-(234)-00442031111111@lvdx.com");
      assert(uri.userIsTelephoneSubscriber());
      Token telSub(uri.getUserAsTelephoneSubscriber());
      assert(telSub.value()=="+1-(234)-00442031111111");
      assert(!telSub.exists(p_extension));
      telSub.param(p_extension)="4545";
      uri.setUserAsTelephoneSubscriber(telSub);
      assert(Data::from(uri) == "sip:+1-(234)-00442031111111;ext=4545@lvdx.com");
   }

   {
      Uri uri = Uri("/");
      assert(uri.path() == "/");
      assert(Data::from(uri) == "/");
   }

   {
      const char rawInput[] = {':'};
      const Data input(Data::Share, rawInput, sizeof(rawInput));
      Uri uri = Uri(input);
   }

   {
      const char rawInput[] = {':', '@'};
      const Data input(Data::Share, rawInput, sizeof(rawInput));
      Uri uri = Uri(input);
   }

   {
      Uri uri = Uri("/;p1=123;p2=456");
      assert(uri.path() == "/");
      assert(uri.param(UnknownParameterType("p1")) == Data("123"));
      assert(uri.param(UnknownParameterType("p2")) == Data("456"));
      assert(Data::from(uri) == "/;p1=123;p2=456");
   }

   // Test NameAddr operator== with All Contacts NameAddr
   {
      NameAddr defaultNameAddr;
      NameAddr allContactsNameAddr;
      allContactsNameAddr.setAllContacts();
      assert(!(defaultNameAddr == allContactsNameAddr));
   }

   // ---------------------------------------------------------------------
   // urn: scheme support (RFC 8141), stored as an opaque NID:NSS blob with
   // its own ABNF distinct from sip:/sips: (RFC 3261) and tel: (RFC 3966).
   // ---------------------------------------------------------------------

   // Basic parse without angle brackets (as in a Request-URI).
   {
      Uri uri("urn:service:sos");
      assert(uri.scheme() == "urn");
      assert(uri.user() == "service:sos");
      assert(uri.host().empty());
      assert(uri.port() == 0);
      assert(uri.password().empty());
   }

   // Round-trip: ':' must not be escaped (unlike the sip:/sips: table).
   {
      Uri uri("urn:service:sos");
      assert(Data::from(uri) == "urn:service:sos");
   }

   // Same urn: inside a NameAddr with angle brackets and a tag (as in a
   // real To/From): must parse (isWellFormed()) without confusing the
   // tag's ';' with part of the URI.
   {
      NameAddr na("<urn:service:sos>;tag=abc123");
      assert(na.isWellFormed());
      assert(na.uri().scheme() == "urn");
      assert(na.uri().user() == "service:sos");
      assert(na.param(p_tag) == "abc123");
      assert(Data::from(na.uri()) == "urn:service:sos");
   }

   // ';' is a valid sub-delim inside a urn: NSS (RFC 8141) and must NOT
   // be treated as a delimiter (unlike tel:, RFC 3966). Must be preserved
   // as-is, even with several ';' in a row.
   {
      NameAddr na("<urn:example:a;b;c>;tag=xyz");
      assert(na.isWellFormed());
      assert(na.uri().user() == "example:a;b;c");
      assert(Data::from(na.uri()) == "urn:example:a;b;c");
   }

   // Regression test: a bare (unbracketed) urn: directly followed by a
   // NameAddr parameter must NOT swallow it into the URI's user part --
   // the ';' must be recognized as the tag separator, not NSS content.
   // (RFC 3261 sec 20 allows omitting "<...>" here because urn:service:sos
   // itself contains none of ',', '?', ';'.)
   {
      NameAddr na("urn:service:sos;tag=abc123");
      assert(na.isWellFormed());
      assert(na.uri().scheme() == "urn");
      assert(na.uri().user() == "service:sos");
      assert(na.param(p_tag) == "abc123");
   }

   // Regression test: a urn: Request-URI (no angle brackets -- Request-URIs
   // are never bracketed) whose NSS legitimately contains ';' must NOT be
   // truncated at the first one -- there are no NameAddr parameters that
   // can follow a Request-URI, so ';'/'?'/',' are just NSS content here.
   {
      const Data msgText(
         "INVITE urn:example:a;b;c SIP/2.0\r\n"
         "Via: SIP/2.0/UDP host.example.com;branch=z9hG4bK1234\r\n"
         "Max-Forwards: 70\r\n"
         "To: <urn:example:a;b;c>\r\n"
         "From: <sip:caller@example.com>;tag=1234\r\n"
         "Call-ID: urntest124@example.com\r\n"
         "CSeq: 1 INVITE\r\n"
         "Content-Length: 0\r\n"
         "\r\n");
      unique_ptr<SipMessage> msg(SipMessage::make(msgText));
      assert(msg.get());
      assert(msg->header(h_RequestLine).uri().user() == "example:a;b;c");
   }

   // A full Request-Line with urn: (no angle brackets) must parse too.
   {
      const Data msgText(
         "INVITE urn:service:sos SIP/2.0\r\n"
         "Via: SIP/2.0/UDP host.example.com;branch=z9hG4bK1234\r\n"
         "Max-Forwards: 70\r\n"
         "To: <urn:service:sos>\r\n"
         "From: <sip:caller@example.com>;tag=1234\r\n"
         "Call-ID: urntest123@example.com\r\n"
         "CSeq: 1 INVITE\r\n"
         "Content-Length: 0\r\n"
         "\r\n");
      unique_ptr<SipMessage> msg(SipMessage::make(msgText));
      assert(msg.get());
      assert(msg->header(h_RequestLine).uri().scheme() == "urn");
      assert(msg->header(h_RequestLine).uri().user() == "service:sos");
      assert(msg->header(h_To).uri().scheme() == "urn");
      assert(msg->header(h_To).uri().user() == "service:sos");
   }

   // %XX decoding in the NSS, same as for sip:/sips: user: internal value
   // is decoded, and re-encoding restores the original escaping.
   {
      NameAddr na("<urn:example:a%20b>"); // %20 = space
      assert(na.isWellFormed());
      assert(na.uri().user() == "example:a b");
      assert(Data::from(na.uri()) == "urn:example:a%20b");
   }
   {
      NameAddr na("<urn:example:a%23b>"); // %23 = '#'
      assert(na.isWellFormed());
      assert(na.uri().user() == "example:a#b");
      assert(Data::from(na.uri()) == "urn:example:a%23b");
   }

   // Programmatic construction: only space must be escaped (not pchar,
   // no structural role). ':', '@', ';' and the rest of sub-delims must
   // not (RFC 8141 pchar), and neither must '?'/'#' -- although not
   // pchar, they mark rq-components/fragment in a real URN and escaping
   // them would break round-trip (see the next two blocks).
   {
      Uri uri;
      uri.scheme() = "urn";
      uri.user() = Data("a b#c?d:e@f;g");
      assert(Data::from(uri) == "urn:a%20b#c?d:e@f;g");
   }

   // Round-trip of a real r-component (RFC 8141: "?+"), no pct-encoding:
   // must come back unchanged, '?' and '+' unescaped.
   {
      Uri uri("urn:example:nss?+rcomponent");
      assert(uri.user() == "example:nss?+rcomponent");
      assert(Data::from(uri) == "urn:example:nss?+rcomponent");
   }

   // Round-trip of a real fragment (RFC 8141: '#'): must come back
   // unchanged, '#' unescaped.
   {
      Uri uri("urn:example:nss#fragment");
      assert(uri.user() == "example:nss#fragment");
      assert(Data::from(uri) == "urn:example:nss#fragment");
   }

   // Critical distinction: an ESCAPED '#' ("%23", '#' as NSS data) and a
   // LITERAL '#' (the real fragment separator) decode to the same
   // logical value via user() ("example:a#b" either way), but must
   // re-serialize each in its original form -- otherwise a received
   // '%23' would silently turn into a real fragment separator on
   // re-transmission, changing the URN's structural meaning.
   {
      Uri uriEscaped("urn:example:a%23b");
      Uri uriLiteral("urn:example:a#b");
      assert(uriEscaped.user() == "example:a#b");
      assert(uriLiteral.user() == "example:a#b");
      assert(Data::from(uriEscaped) == "urn:example:a%23b");
      assert(Data::from(uriLiteral) == "urn:example:a#b");
   }

   // getAor()/getAorNoPort()/getAOR(bool) must canonicalize via
   // getUrnEncodingTable(), not dump mUser raw -- consistent with how
   // this AOR path canonicalizes sip:/sips: user (see getAorInternal()).
   {
      Uri uri("urn:service:sos");
      assert(uri.getAor() == "service:sos");
      assert(uri.getAorNoPort() == "service:sos");
      assert(uri.getAOR(false) == "urn:service:sos");

      Uri uriSpace;
      uriSpace.scheme() = "urn";
      uriSpace.user() = Data("a b");
      assert(uriSpace.getAor() == "a%20b");
   }

   // host()/port()/password()/param() on a urn: must not throw and must
   // behave like tel: (defaults, no host semantics).
   {
      Uri uri("urn:service:sos");
      bool threw = false;
      try
      {
         Data h = uri.host();
         int p = uri.port();
         Data pw = uri.password();
         bool hasTransport = uri.exists(p_transport);
         (void)h; (void)p; (void)pw; (void)hasTransport;
      }
      catch (const BaseException&)
      {
         threw = true;
      }
      assert(!threw);
      assert(uri.host().empty());
      assert(uri.port() == 0);
      assert(uri.password().empty());
      assert(!uri.exists(p_transport));
   }

   // operator==: NID is case-insensitive, NSS is case-sensitive (RFC
   // 8141), same NSS case rule as the sip:/sips: user part.
   {
      // Same NSS, NID differs only in case -> equal (NID case-insensitive).
      Uri uri1("urn:EXAMPLE:abc");
      Uri uri2("urn:example:abc");
      assert(uri1 == uri2);

      // Same NID, NSS differs only in case -> not equal (NSS case-sensitive).
      Uri uri3("urn:example:ABC");
      Uri uri4("urn:example:abc");
      assert(!(uri3 == uri4));

      Uri uri5("urn:example:ABC");
      Uri uri6("urn:example:ABC");
      assert(uri5 == uri6);
   }

   // Regression test: operator<, the hash function and getAor() must all
   // agree with operator== on NID case-insensitivity -- otherwise
   // std::set<Uri>/HashMap<Uri,...> and registration/auth keys would
   // treat two "equal" urn: Uris as distinct.
   {
      Uri uri1("urn:EXAMPLE:abc");
      Uri uri2("urn:example:abc");
      assert(uri1 == uri2);
      assert(!(uri1 < uri2) && !(uri2 < uri1));
      assert(std::hash<Uri>()(uri1) == std::hash<Uri>()(uri2));
      assert(uri1.getAor() == uri2.getAor());

      std::set<Uri> uriSet;
      uriSet.insert(uri1);
      uriSet.insert(uri2);
      assert(uriSet.size() == 1);
   }

   // Regression test (GitHub issue #517): std::hash<Uri> must agree with operator== for Uris that are
   // written differently but compare equal, or an unordered_map lookup misses a key that is there.  The
   // user part is kept as received on the wire (%61 vs a), so the hash can't be taken from the encoded form.
   {
      const char* equalPairs[][2] = {
         { "sip:alice@example.invalid", "sip:%61lice@example.invalid" },      // escaped user part
         { "sip:alice@example.invalid", "sip:alice@EXAMPLE.invalid" },        // host case
         { "SIP:alice@example.invalid", "sip:alice@example.invalid" },        // scheme case
         { "sip:alice@example.invalid;transport=tcp;lr", "sip:alice@example.invalid;lr;transport=tcp" },  // parameter order
         { "sip:alice@example.invalid;foo=bar", "sip:alice@example.invalid" }, // unknown parameter on one side only
         { "sip:alice@[::1]", "sip:alice@[0:0:0:0:0:0:0:1]" },               // IPv6 host
         { "sip:alice@example.invalid:5070", "sip:%61lice@Example.Invalid:5070" },
      };
      for (size_t i = 0; i < sizeof(equalPairs) / sizeof(equalPairs[0]); ++i)
      {
         Uri uri1(equalPairs[i][0]);
         Uri uri2(equalPairs[i][1]);
         std::cerr << "Uri hash vs operator==: " << uri1 << " / " << uri2 << std::endl;
         assert(uri1 == uri2);
         assert(std::hash<Uri>()(uri1) == std::hash<Uri>()(uri2));

         std::unordered_map<Uri, int> uriMap;
         uriMap[uri1] = 1;
         assert(uriMap.find(uri2) != uriMap.end());
         uriMap[uri2] = 2;
         assert(uriMap.size() == 1);
      }

      // The user part is case-sensitive for sip:, so these differ - check the hash isn't simply ignoring the user
      Uri alice("sip:alice@example.invalid");
      Uri bob("sip:bob@example.invalid");
      assert(!(alice == bob));
      assert(std::hash<Uri>()(alice) != std::hash<Uri>()(bob));
   }

   // Malformed urn: NID/NSS must be rejected with a ParseException instead
   // of silently reaching the application as if it were well-formed
   // (RFC 8141 sec 2 NID grammar, sec 5.1 "urn" NID prohibition).
   {
      const char* badUrns[] = {
         "urn:",                                // no NID at all
         "urn:a",                                // no NID:NSS separator
         "urn:a:nss",                             // NID too short (1 char)
         "urn:-ab:nss",                           // NID starts with '-'
         "urn:ab-:nss",                           // NID ends with '-'
         "urn:a_b:nss",                           // '_' not allowed in NID
         "urn:abcdefghijklmnopqrstuvwxyz01234567:nss", // NID > 32 chars
         "urn:example:",                          // empty NSS
         "urn:urn:nss",                           // NID must not be "urn"
         "urn:URN:nss",                           // ...case-insensitively
      };
      for (const char* bad : badUrns)
      {
         bool threw = false;
         try
         {
            Uri uri(bad);
            uri.checkParsed();
         }
         catch (ParseException&)
         {
            threw = true;
         }
         assert(threw);
      }
   }

   // No regression: sip: and tel: must behave exactly as before
   // (their own escaping table still applies, not the new urn: one).
   {
      Uri uri("sip:alice@example.com:5060");
      assert(Data::from(uri) == "sip:alice@example.com:5060");
      assert(uri.host() == "example.com");
      assert(uri.port() == 5060);
   }
   {
      Uri uri("tel:+34911234567");
      assert(Data::from(uri) == "tel:+34911234567");
      assert(uri.host().empty());
   }

   {
      // Password, net namespace and path are stored out of line.  Check that
      // they survive parsing, copying, assignment and encoding, and that they
      // take part in equality.
      Uri withPassword("sip:alice:secret@example.com");
      assert(withPassword.password() == "secret");
      Uri copied(withPassword);
      assert(copied.password() == "secret");
      assert(Data::from(copied) == "sip:alice:secret@example.com");
      Uri assigned("sip:bob@example.com");
      assigned = withPassword;
      assert(assigned.password() == "secret");
      assert(assigned == withPassword);

      Uri plain("sip:alice@example.com");
      const Uri& constPlain = plain;
      assert(constPlain.password().empty());
      assert(constPlain.path().empty());
      assert(constPlain.netNs().empty());
      assert(!(plain == withPassword));
      // Assigning a Uri without these parts clears them.
      assigned = plain;
      assert(assigned.password().empty());
      assert(assigned == plain);

      plain.netNs() = "vrf1";
      Uri sameNs("sip:alice@example.com");
      assert(!(plain == sameNs));
      assert(!plain.aorEqual(sameNs));
      sameNs.netNs() = "vrf1";
      assert(plain == sameNs);
      assert(plain.aorEqual(sameNs));

      // Paths are compared too.
      Uri root("/");
      Uri other("/other");
      assert(other.path() == "/other");
      assert(!(root == other));
   }

   cerr << endl << "All OK" << endl;
   return 0;
}
/* ====================================================================
 * The Vovida Software License, Version 1.0 
 * 
 * Copyright (c) 2026 SIP Spectrum, Inc. https://www.sipspectrum.com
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
