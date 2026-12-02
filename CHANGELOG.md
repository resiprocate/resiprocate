# Change Log

## 1.15.0 Changes

### General / Build
* Remove rutil/WinLeakCheck.hxx and rename last remaining .cpp sources to .cxx
* Build: install a public `rutil/ResipBuildConfig.h` instead of the internal `config.h`, so library consumers get a stable public header
* Add `ENABLE_ASAN` and `ENABLE_UBSAN` CMake options for AddressSanitizer and UndefinedBehaviorSanitizer builds
* Add `.gitattributes` to normalize line endings to LF across platforms; exclude SIP parser test fixtures where CRLF is protocol-significant
* Build Netxx from contrib on Linux; drop `libnetxx-dev` as an external dependency
* Linux CI: move to Debian 12 (Bookworm) and build sipXtapi from source
* Linux CI: install sipXtapi's bundled speex before sipXmediaLib to fix build ordering
* Add CI job running clang-16 with AddressSanitizer and UBSan
* Clean up clang and clang-tidy warnings across the tree
* Build API documentation with Doxygen and publish it to GitHub Pages
* Remove superseded Visual Studio project files and the AppVeyor config
* CMake: Fix soci inclusion for reConServer
* Warn instead of aborting for POSIX-only settings on Windows
* Fix RPM packaging overrides broken by the repro.config cleanup
* Update README with build configuration options
* Add missing copyright headers for original author Jacob Butcher
* Docs: fix the Windows doc target and expand RESIP_DEPRECATED in Doxygen
* Properly set close on exec for BSDs
* Tests: build with OpenSSL 4's `const X509_get_subject_name` and with OpenSSL 1.1.1

### Security
* Use a keyed hash for hash containers keyed by network data (issue #488)
  * Prevents hash-flooding / hash-collision denial-of-service attacks on SIP and DNS tables
* Add `constantTimeEquals` utility and use it for every HMAC comparison in the codebase
* Compare WebSocket cookie MAC in constant time (repro)
* Fix integer overflow and resource exhaustion in `WsFrameExtractor` (#478)
* PEM file security
  * Keep PEM file names inside the certificate directory (prevent path traversal)
  * Encode file-name characters that Windows does not allow
  * Check TLS domain names during PEM load; drop the `onRemovePEM` assert
* Keep TLS certificate serial numbers positive (required by RFC 5280; some TLS stacks reject negative serials)

### OpenSSL / TLS
* Modernize deprecated OpenSSL calls; fix upcoming OpenSSL 4 forward-compatibility break (#489, #490)
* Fix remaining build errors with OpenSSL 4.x
* Drop pre-OpenSSL 1.1.1 compatibility code (1.1.1 is now the minimum)
* Replace deprecated RSA APIs; use SHA-256 for DTLS certificates
* Clear the OpenSSL error queue before TLS/DTLS I/O
* Fix certificate reload use-after-free
* Fix URI subjectAltName parsing and wildcard matching
* Add session ID context for client certificate verification
* Fix `write()`, SNI and shutdown edge cases
* Handle empty peer names and root certificates added after transport creation
* Rename `SSLv23` to `DynamicTLS` and document TLS version selection
* TLS: log one line per handshake, and the peer address on failures
* DH parameters: remove use of OpenSSL 3's deprecated DH API
* Keep OpenSSL option bits above bit 31 on Windows; fix MSVC warnings
* Fix 1-byte heap buffer overflow in SigComp message decompression
* Fix digest auth failing when user credential file has CRLF line endings

### rutil
* Data: saturate `convertInt()` and `convertDouble()` instead of overflowing
* Data: store sizes in 32 bits again (reverts to 36-byte `Data`; previous size_t change caused alignment issues)
* Data: fixes found by the first ASan/UBSan test run
* Enable `Data` move semantics; remove obsolete `RESIP_HAS_RVALUE_REFS` guard
* `ParseBuffer::skipToTermCRLF()`: keep pointer inside the buffer (bounds fix)
* `Data::urlDecode`: stop reading past a trailing `%` character
* `Random`: clean up `initialize()` seeding and check its failures
* `Random`: set the initialised flag after seeding, not before
* `rutil/hep`: decode RTCP SR/RR fields from their correct wire offsets
* `rutil/hep`: check RTCP packet size before reading SR/RR fields
* `rutil`: downgrade c-ares deprecation errors to warnings

### stack
* Fix multipart/signed body verification against the received bytes
  * Record the first body part as it arrived on the wire
  * Verify multipart/signed against those received bytes, not a re-encoded copy
  * Inspect a signed body in DUM without dropping the received bytes
* `SipMessage`: allocate the start line from the message pool (reduces allocations)
* `Uri`: keep password, net namespace and path out of line
* Give `ParserContainer`'s `HeaderKit` real move semantics
* Stop copying the shared `HeaderKit::Empty` into parser containers
* Make the transmit buffer size estimate atomic
* Add an ordered view over `SipMessage::KnownHeaders`
* Avoid undefined behaviour in `SipMessage::header(ExtensionHeader)`
* Avoid undefined behaviour in `MsgHeaderScanner::scanChunk`
* Use unsigned integers to pass string lengths in `SipMessage`
* Modernize loops and use `nullptr` in `SipMessage`
* Handle repeated and unknown MIME headers in body parts
* `resip/stack`: check SDP `t=` typed times and `z=` adjustment times
* `resip/stack`: report multipart parse errors with `ParseException`
* Match server transactions on Via `sent-by` host/port as well as branch parameter (improves interoperability)
* Fix non-deterministic SIP header encoding order
* Preserve percent-escaping in the URI user part
* Fix `Tuple::isEqualWithMask()` for IPv4 masks of 0 and over 32
* Don't pass `memcpy()` a null/missing buffer when copying an empty value
* Fix session-level SDP direction attribute incorrectly overriding a media-level direction attribute
* `std::hash<resip::Uri>` now agrees with `Uri::operator==`
* Add URN scheme (RFC 8141) support to `resip::Uri`
  * Sanity checks before copying user part from a `urn:` URI to a SIP URI
  * Fixes to `urn:` parsing, AOR memory safety, and NID validation
* Expose TLS SNI to applications; share per-connection details between `SipMessage`s
* Handle WebSocket control frames; fix double framing on partial writes
* Let a transport carry a DSCP class on its sockets
* Skip the IPv6 traffic class byte where the platform refuses it
* `Stun`: close sockets when a STUN binding response is not usable
* Fix non-deterministic SIP header encoding order

### Transport / Threading
* `TransportSelector`: serialize shared transport add/remove to fix races (#502)
* Always queue TU registration through `TransactionController`
* Fix two thread-safety gaps in source interface lookup
* Give `TuSelector` list a single owner thread
* Allow concurrent `TransportSelector::transmit()` calls after transport setup
* Extract route source lookup in `TransportSelector`
* Keep processing TCP write requests after a failed connect
* Resume accepting after a TCP listener accept error
* Retry a TCP listener after a failed connection setup
* `FdPoll`: defer opted-in `epoll_ctl` failures and bound readiness dispatch
* `FdPollGrp`: use `poll()` where `epoll` is not available
* Check only the shared send fifo in `InternalTransport::isFinished()` and `poke()`
* Fix `FdPoll`/`FdPollItemIf` interface for c-ares integration
* Add `testHupDelivery`: a Windows test that a TCP request sent just before peer close is delivered

### DNS
* `AresDns`: stop using deprecated c-ares calls (#445)
* `AresDns`: close c-ares gaps — socket callback, IPv6 servers, `ReturnAllResults` flag
* `AresDns`: report lookups cut short by a DNS server reload; free their payloads
* `AresDns`: fail over from a refused DNS server; use a poll group set after init
* `AresDns`/`FdPoll`: review fixes for the c-ares `FdPollItemIf` change
* Move c-ares wrapper to `FdPollItemIf` interface
* `rutil`: test `AresDns` through each `FdPollGrp`, offline
* `rutil/dns`: bound record names by `RDLENGTH` and test the SOA minimum TTL check
* `rutil/dns`: check `RDATA` length before reading individual record fields

### XML / Body Parsing
* Bound nesting depth when parsing XML and multipart bodies (DoS prevention)
* `XMLCursor`: free a partly-parsed element on failure; enforce exact depth limit
* Handle repeated and unknown MIME headers in body parts

### SDP / SdpHelper
* Validate `a=crypto` key lifetime and MKI fields per RFC 4568
* Bound the SRTP lifetime exponent from `a=crypto` (prevents overflow)
* Fix session-level SDP direction attribute overriding media-level direction

### dum
* Don't expire an INVITE session while a session modification is in flight
* Handle every in-dialog message in every invite session state (reduces unhandled-message assertions)
* Answer in-dialog `OPTIONS` on dialogs that have no `InviteSession`
* Reject `REGISTER` for an AOR outside the registrar's domains with `404`
* Enforce RFC 3261 `Call-ID`/`CSeq` ordering for registration bindings
* Fix `ClientAuthManager` challenge selection for multi-realm and multi-algorithm `WWW-Authenticate` headers
* Handle rejected session refreshes per the response code
* Refuse overlapping `MESSAGE` / out-of-dialog requests in a `DialogSet`; never send `Retry-After: 0`
* `Helper`: don't copy `Record-Route` into `REGISTER`, `PUBLISH`, or `MESSAGE` responses
* Add `InviteSessionHandler::onUpdateNoOfferAnswer` callback
* Fix: free tracked dialogs when `DialogEventStateManager` is deleted
* Don't report an INVITE failure on a new session after its dialogs end
* Keep registration bindings when a request to remove them fails
* Honour `UserProfile` override host/port in out-of-dialog `2xx` `Contact`
* Add URN scheme to `MasterProfile` allowed schemes in DUM

### repro
* SQL injection fixes
  * Escape all SQL values in `query()`; fix PostgreSQL reconnect; add `testSqlDb`
  * Insert into `authorizedIdentity` in `MySqlDb::addTlsPeerIdentity`
  * Escape SQL values in `query()` under the connection lock
  * Escape user and TLS peer values in the credential SQL
  * `repro.config`: document that custom auth query tags require single quotes
* HTML escaping
  * Escape SIP-supplied URIs and `User-Agent` strings in web admin HTML pages
  * Escape the AOR in the registrations table; remove the checkbox injection vector
* Digest auth hardening
  * Harden digest response checks after the empty-A1 fix
  * Fail digest auth when the A1 has no hash for the requested algorithm
  * `Helper`: check digest credentials without parsing the body
* Build `CommandServer` into the repro executable (no longer in separate shared library)
* Free request contexts still in progress when the proxy shuts down
* Restyle and improve the repro web admin UI
* Give every `HttpAdminUserFile` account access to admin pages
* Add ACL configuration logic to `HttpProvider` for use by implementations
* Add `Tuple::isAddressAllowed()` utility method
* Clean up `repro.config`: document defaults, comment out default settings
* Add `repro/dh2048.pem`; group `.pem` files with config files in IDE projects
* Fix RPM packaging overrides broken by the repro.config cleanup
* `repro.config`: say the custom auth query tags need single quotes

### reTurn
* Idle timeout for TCP/TLS connections
* Optional cap on connections per client IP
* Enforce `MaxAllocationsPerUser` (issue #484)
* TCP/TLS clients bind to the local address and port requested; sync TLS client gets a fresh SSL stream per connection attempt
* Refuse peers on the server's own host and in configurable address ranges
* Refuse loopback and unspecified peer addresses
* Make IPv6 UDP client sockets IPv6-only
* One framed-length check covering both sync and async TCP/TLS sockets
* Close the sync client's connection after receiving an oversized frame
* Free the `ChannelBind` response in `TurnSocket::channelBind()`
* Check the shared-secret username before attempting to decode it
* Log address family and length when rejecting an address attribute
* Check STUN attribute lengths before reading address fields and headers
* Fix out-of-range TURN channel numbers and the sync client's recursive lock
* TLS client SNI and certificate name checking; server handshake timeout; unified OpenSSL option parsing
* End-to-end test of `reTurnServer` over UDP, TCP, and TLS
* Add `fuzzReTurnStun` fuzzer for the reTurn STUN/TURN parser
* Shutdown order fixes; `ChannelData` padding over TCP/TLS; correct relay port binding; UDP sockets don't share ports; sync client data buffering and connect timeout

### reflow
* End-to-end `FlowManager` test; fix DTLS-SRTP without TURN
* Fix DTLS retransmission and timer locking; no `SSL_shutdown` on destruction; RFC 7983 packet classification
* DTLS cookie exchange before creating a server socket; cap DTLS sockets per flow
* Clear the OpenSSL error queue around DTLS handshakes; revive DTLS tests
* Check DTLS-SRTP fingerprints properly; use the negotiated SRTP profile
* Free DTLS timers however they end; don't wait for them at `FlowManager` shutdown
* DTLS datagrams within the MTU; stalled server handshakes can't lock out a peer; TURN clients classify packets by first byte (RFC 7983)
* Drop the `dtls_wrapper` filter BIO
* Shutdown order; `ChannelData` padding over TCP/TLS; reflow reports bind failures
* Build without `NOMINMAX`; parenthesize `max()` calls that the Windows `max` macro expands

### recon
* Set up DTLS-SRTP when it is negotiated alongside an `RTP/AVP` media line
* Improve TLS client support in `recon/testua`
* Skip RTP ports already bound by another socket instead of failing the call
* Don't read the RTCP port when the remote SDP disables RTCP
* Don't point the RTCP flow at port 0 when RTCP is disabled
* Move `GST_USE_UNSTABLE_API` flag from source code to CMakeLists.txt
* Improve gain calculations in `SipXBridgeMixer`
* Stop including `gstwebrtcbin.h` as the needed symbols are now in public GStreamer API headers

### Fuzzing / Testing
* Add multiple new OSS-Fuzz targets
  * `fuzzStack`: pick one SIP parser per input; catch `BaseException`; replay seeds as ctests
  * `fuzzReTurnStun`: fuzz reTurn's STUN/TURN message parser
  * `fuzzXmlContents`: fuzz XML body parsing
* Replay seeds and past OSS-Fuzz findings as ctests
* `TFM` test framework fixes
  * Fix a thread race, memory leaks, and undefined behaviour
  * Lock each `TestSipEndPoint`'s state independently instead of the whole framework
  * Rerun only the failed test cases instead of the whole suite
  * Complete a branch before handling the next event; retry failing tests once in CI
  * Stream test progress; raise `dumTests` timeout
  * Fix the sequence timer race; run TLS tests on OpenSSL 3
  * Start each `sanityTests`/`dumTests` run with a fresh log file
* Fix and enable previously-disabled DUM tests
* Tests: free what unit tests allocate (suppress ASan leak reports)
* Add `testHepAgent`: start the network stack and drop its unused sockaddr


## 1.14.0 Changes

### General
* Requires C++11 compiler support (minimum)
* Update local ASIO drop from v1.18.1 to v1.36.0, with compatibility updates for Asio 1.34 and later
* Update Windows CMake builds from OpenSSL 1.1.1q (zeroc nuget package) to OpenSSL 3.5.5 (openssl-native nuget package)
* Resolve /w3 and SDL compilation errors/warnings on Visual Studio 2022 builds
* Fix MSVC compile warning C4819
* Add C++20 compatibility fixes
  * Fix potential ambiguity of the comparison operator for BranchParameter
  * Fix deprecated implicit this captures and dangling pointer captures
  * Fix warnings about operations on enums of different types
  * Remove operations on volatile variables
  * Fix weak_bind constructor definition
* Fix GCC compiler warning: ISO C++ forbids converting a string constant to 'char*'
* Fix usage of `<cctype>` functions
* Remove custom definition of strncasecmp
* Fix test crashes in release builds
* Remove NDEBUG for tests to improve test reliability
* Expose `config.h` to library users
* Fix git command execution error when the build directory is not under the source directory
* Add OpenHarmony (ohos) compile documentation

### Security
* Use CSPRNG for security-sensitive SIP/STUN/TURN tokens (CWE-338)
  * Use crypto RNG when generating certificates and nonce
  * Use crypto RNG to generate various IDs that are supposed to be unique
  * Improve transaction ID uniqueness
* Authenticate STUN Binding responses (CWE-345)
* Add Digest Authentication Support for SHA256 and SHA512/256 algorithms
* Add new DigestStream class, capable of MD5, SHA1, SHA256, SHA512 and SHA512/256 hash algorithms

### rutil
* Data class: add `prefixNoCase` and `postfixNoCase` methods, with unit tests
* Mark `Data` move constructor, assignment, and `takeBuf` as noexcept
* Fix `Data::npos` incompatibility with `std::string` and `string_view`
* rutil/Log: Selectively enable FQDN resolution upon Logger initialization
* Add option to enable monotonic clock (`_RESIP_MONOTONIC_CLOCK`)
* StatisticsManager: when a new poll interval is set, recalculate nNextPoll immediately
* Log filename in exception in `Data::fromFile`
* Reduce log level of stats messages

### stack
* Add SIP Diversion header (RFC 5806) support
* Add `Tuple::isSpecialPurposeAddress()` per RFC 6890
* Add support for iteration over SIP headers
* Add new parameters and parsing for RFC 8224 Identity headers
* Add Digest Authentication Support for SHA256 and SHA512/256 (RFC 7616)
* Symmetric Connection support with new transport flag `RESIP_TRANSPORT_FLAG_SYMMETRIC_CONNECTIONS`
* Support Public IP/Port use in transport RecordRoutes
* Session Timer improvements (refresher role, OPTIONS refresh, Supported/Requires headers)
* `resip/stack`: consider known parameters when comparing URIs
* Add `getByIndex` method to `ParserContainer`
* Fix failure ACK routing over TLS when stack has multiple TLS transports
* Make RRDecorator logic safer
* Refine ConnectionTerminated error notifications
* Fix NameAddr parsing bug when angle brackets are included in quoted parameters
* Log message parsing context in case of SIP message parsing errors

### TLS/SSL
* TLS handshake fixes; avoid undefined client verification mode; disable TLS compression by default
* Allow applications to get TLS connection/handshake errors and propagate SSL validation errors to ConnectionTerminated
* `Security.hxx`: fix missing `X509_free` call in `checkAndSetIdentity`
* Update OpenSSL NuGet package to 3.5.5 on Windows
* WinSecurity: expand constructors and ensure domain certificates load correctly

### dum
* Fix endless 200 OK retransmission on overlapping/glare re-INVITE (correlate 2xx ACK to mInvite200)
* Refactor SIP capability handling in InviteSession
* Prevent crashes when UAS Invite Dialog ends up in the same DialogSet as a UAC Invite Dialog
* Add `ServerRegistration::reject` overload that accepts a specific SipMessage
* Improve logging and error tracking in DialogUsageManager

### repro
* Add REST API alongside existing HTML WebAdmin interface
* Add REST API for SIP stack statistics (`/api/v1/stats`)
* Allow user/domain change with password on update
* RFC 5626 Outbound fix: do not remove contact registration on locally generated 408 timeouts

### reTurn
* Implement real HMAC when `USE_SSL` isn't defined; add MESSAGE-INTEGRITY-SHA256 (RFC 8489)
* Improve nonce generation: use crypto random; incorporate sender's protocol, IP, and port
* Do not respond to STUN responses (server-side correctness fix)

### recon
* Fix race condition crash
* Ensure BridgeMixerWeights are recalculated when setting record channel number

### sdpcontainer / resipmedia
* Move SdpContainer to new `resipmedia` library for broader reuse; rename `SdpHelperResip` to `SdpHelper`
* CMake: build resipmedia by default
* Add `rtcp-mux` attribute, `PROTOCOL_TYPE_UDP_TLS_RTP_SAVPF`, and RFC 7714 crypto suites (WebRTC DTLS-SRTP)
* Add `SdpHelper` unit tests; fix SDP capability negotiation handling
* Add `getMediaLineAtIndex` API; add more crypto type definitions

### DNS
* Expose DNS server change API via `DnsStub`
* Expose `ARES_FLAG_NOCHECKRESP` ares flag

### HTTP
* `HttpProvider`: add `ConnectTimeoutSeconds` and `RequestTimeoutSeconds` options
* `HttpGetMessage`: add status, headers, and userData fields

### Deprecated
* Deprecate old `Pidf.hxx`/`Pidf.cxx` in favour of `GenericPidfContents`


## 1.13.2 Changes
* DNS fixes
  * ares__send_query: make sure if a query goes over TCP that it times out correctly
  * fix DNS parsing bug if NULLs are embedded into domain name
  * if we fail to parse a DNS record when adding to the cache, then avoid caching it
  * if a DNS record ends up in cache with no destination records, then ensure we don't try to access non-existing record
  * ensure items removed from cache are properly removed from LRU list
  * fix memory leak in DNSStub logic
  * ares_parse_a_reply - bring over a leak fix from c-ares
  * ares_send.c - bring over fix from c-ares - returns correct error code when we are out of servers, and avoids extra allocations
  * RRList::update - make sure we don't use ULONG_MAX as TTL
  * AresDns - added helper method dnsRRTypeToString
  * DnsResult - reduce number of log statements leaving detail the same (or better)
  * DnsAAAARecord and DnsHostRecord - throw if name fails to parse
  * RRList - cleanup DNSCache logging - reduce complexity and ensure cached failure lookups are logged as well
  * DnsStub - fix bug in typeToData
  * DnsStub - ensure we won't infinite loop on CName lookups
  * ares read_tcp_data and ares__send_query - if malloc fails don't continue to use memory
* update linux CI to use ubuntu-22.04, since 20.04 will be decommissioned in April 2025
* bump contrib\srtp\CMakeLists.txt cmake_minimum_required version to match base resip CMakeLists.txt
* Fix inconsistent include guards in p2p/DictionaryValue.hxx
* Replace set with unordered_set in BasicDomainMatcher and ExtendedDomainMatcher
* Use find() instead of count() for element existence checks in STL containers
* Optimize locking in DnsInterface::isSupported()
* Early return in ExtendedDomainMatcher::isMyDomain() when mDomainSuffixList is empty
* Apply fixes from static code analysis (Coverity)
* Fix NameAddr parsing bug when angle brackets are included in quoted parameters
* If SSL_read fails after SSL_pending returns > 0, then keep bytes from original read if error code is retryable
* Optimize lock scopes for improved efficiency
* Allow applications to see low level connection error information, including TLS handshake failure errors
* fixed 2 memory leaks from SSL_get_peer_certificate calls


## 1.13.1 Changes
* various build system and compilation fixes
* add Windows CI script for GitHub actions
* fix assert in TransactionState that is possible if client sends an ACK to a response on a non-INVITE transaction
* allow recon(sipXtapi) on windows to find codec dll's in same directory as the executable
* ensure a STUN error attribute is at least minimum size


## 1.13 Changes

### General
* switch to CMake build system (supports both linux and Windows builds)
* added OpenSSL 3 Support (OpenSSL 1.1 is minimum supported version)
* add new media engine options to recon: Kurento, G-Streamer, and LibWebRTC
* now requires C++11 compiler support
* replace std::auto_ptr, resip::SharedPtr, boost::shared_ptr with std::unique_ptr / std::shared_ptr
* replace boost::bind with std::bind or lambda expressions; replace pcre with std::regex
* remove boost dependency for reTurn, reflow, resip/recon
* see http://www.sipspectrum.com/blog/updating-applications-to-resip-113 for help porting applications
