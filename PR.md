# Doxygen documentation fixes for docs.pjsip.org

> Working draft of this pull request's description. Delete before submitting.

## Summary

This is the pjproject part of an overhaul of https://docs.pjsip.org
(pjsip/pjproject_docs#82). It reworks the whole site: 293 files changed, about 21,700
lines added and 5,700 removed.

Why:

- **More complete:** the PJSUA-LIB and PJSIP APIs had no guide, and much of the API was
  missing from the reference.
- **Better organized:** pages grouped by what the reader is doing, with every moved page
  redirected.
- **Friendlier to search engines and LLMs:** descriptive, unique titles and URLs,
  self-contained pages, and symbols that link to the API reference.
- **Semi-automatic updates later:** the docs drift from the code. Right after 2.18, pages
  still called 2.18 features unreleased. The site now builds and checks itself on any
  OS, and fails on any broken API reference. That prepares the next step: updating the
  docs from merged pull requests and releases with an agent.

The main changes on the site:

1. **Get Started is split in two.** Building PJSIP is organized by target platform
   (Android, iOS, Linux/macOS/Unix, Windows, Zephyr), with one reference page per build
   system (GNU, CMake, Visual Studio). Developing with PJSIP is organized by language
   (C, C++, Python, Java/Kotlin, C#), each with a first program. This follows the order
   people work in: build for the target, then write the application in their language.
2. **A new PJSUA-LIB Guide.** PJSUA-LIB is PJSIP's flagship API. Its chapters are
   concepts, initialization and transports, accounts, calls, media, presence and
   messaging, network and security, and logging.
3. **The PJSUA2 Guide is revamped.** It covers programming only; building moved to Get
   Started. There is a new features page, and new concept pages: object lifetime,
   thread registration, and the mapping to PJSUA-LIB. Calls, media, and network and
   security are split into focused pages: call control, call quality, audio devices,
   codecs, NAT traversal, network changes, TLS and SRTP, and logging. Every page is
   checked against the source; the programs were built and run, and the snippets
   compile.
4. **A new PJSIP Guide**, brief for now: an introduction, and a Getting Started page that
   walks through `embedded_ua.c`.
5. **The API reference.** Each library gets an overview, features, usage with a tested
   example, and API groups. This pull request's Doxygen fixes put the missing API into
   the reference, and bring Doxygen's warnings from 718 to 130; nearly all that remain
   are in PJLIB's test sources.
6. **"Guides" replaces "Specific Guides".** The pages are regrouped into topic sections
   with descriptive URLs. A Porting section is new, and Troubleshooting is now its own
   section. Errors found along the way were fixed, but the pages have not yet been
   reviewed one by one.
7. **Checked against the source and against each other.** The PJSUA-LIB, PJSUA2 and
   PJSIP Guides, the Get Started pages, the API reference pages and the features
   datasheet were checked against pjproject at the pinned commit. The datasheet now
   lists the features it missed, such as SHA-256 digest authentication, SIPREC,
   real-time text and the AI media port, and cites the right RFCs. The example programs
   were built and run, and the Linux and Android builds were tested as the pages
   describe them. Where pages covered the same thing differently, they were made
   consistent, or the shared part moved to one page that the others link to. The iOS and
   Windows build pages are still to be run on those systems.

## Changes in this pull request

The API reference is generated from the Doxygen comments in these headers. This fixes
errors that hide or misplace parts of the API, documents undocumented public API, fixes
spelling, and removes Doxygen pages that the site never shows; their content moves to
the site's hand-written pages. Library by library, from the bottom up.

### PJLIB

- **API that was missing from the reference:** the atomic queue, `pj_term_get_color()`
  and `pj_term_set_color()`, the stack check functions, `pj_timer_heap_dump()`, and the
  public logging API were
  inside `#if` blocks that Doxygen saw as false. `doxygen.cfg` now predefines `DOXYGEN`,
  and these blocks use `|| defined(DOXYGEN)`, the convention pjlib already used
  elsewhere. Predefining the feature macros instead would hide their own documentation.
- **`doxygen.cfg` no longer predefines `PJ_LOG_MAX_LEVEL=4`,** which hid the macro's
  documentation; the logging API is shown through the `DOXYGEN` guard above.
- **`config.h`:** the `#ifdef DOXYGEN` block now undefines `PJ_HAS_IPV6` instead of
  defining it, so the documented definition is the one shown.
- **API in no group:** `pj_get_version()`, `pj_dump_config()` and the version macros join
  Build Configuration; `pj_set_cloexec_flag()` joins Operating System Dependent
  Functionality. The atomic queue gets its own group under Data Structure.
- **Errors:** an `@{` without a group in `atomic_queue.h`, a wrong `@file` name in
  `unittest.h`, a stray `@param` in `errno.h`, an unknown `\addr` command, links to macros
  that are only defined in the excluded compat headers, `#include` and `#if` in comments
  taken for links, a duplicate section label and a `///` comment in the test sources.
- **Undocumented public API:** `PJ_FILE_IO` and its values, `PJ_JNI_HAS_JNI_ONLOAD`,
  `PJ_ALIGNOF`, the atomic list alignment macros, `pj_ssl_cert_info::raw_chain`,
  `pj_ssl_cert_lookup_criteria::keyword`, `pj_test_display_stat()`'s parameters, and the
  stack check functions (no longer marked internal). The helper macros of
  `PJ_STATIC_ASSERT` are hidden from the reference.
- **Spelling:** 86 fixes in the comments of about 20 headers. Only comment text changes.
- **`pool_alt.h` excluded from Doxygen:** it is the alternative pool API used for
  debugging, and duplicates the declarations of `pool.h`.
- **`include/pj/doxygen.h` removed**, and from CMake and the Visual Studio project. Its
  pages (main page, coding convention, building, porting) are not shown on
  docs.pjsip.org; what is still accurate is now on the site's PJLIB pages and in a new
  guide to porting PJSIP.
- **`doxygen.cfg`:** obsolete settings removed with their comments, `PAPER_TYPE` set to a
  valid value, and the first line, `# Doxyfile 1.3-rc3`, replaced by one that names the
  Doxygen version it is checked with (1.9.8).

Doxygen warnings for PJLIB: 194 before, 130 after; nearly all that remain are
undocumented internals of the test sources.

### PJLIB-UTIL

- **API that was missing from the reference:** the CLI console and telnet front ends
  (`cli_console.h`, `cli_telnet.h` used `@ingroup` with `@{`, which adds no members to a
  group; now `@addtogroup`), and the message types and functions of the simple STUN
  helper, which were above the start of its group.
- **Undocumented public API:** the getopt API (`pj_getopt()`, `pj_getopt_long()`,
  `pj_getopt_long_only()`, `pj_optarg` and the others), the simple STUN helper's
  structures and functions, `pj_dns_parsed_rr::rdata`, and a parameter of
  `pj_dns_server_get_addr()`.
- **Errors:** an unescaped `"` in `pj_scan_get_quotes()`'s documentation hid its
  `end_quotes` parameter; a `PJ_STATIC_ASSERT` in `dns.h` was documented as a function.
- **Spelling:** 22 fixes in the comments. Only comment text changes.
- **The Doxygen main page** in `types.h` removed; its one sentence is on the site's
  PJLIB-UTIL page.
- **`doxygen.cfg`:** the same cleanup as PJLIB.

Doxygen warnings for PJLIB-UTIL: 92 before, 0 after.

### PJNATH

- **Doxygen pages removed** from `pjnath/docs/`, and from the Visual Studio project:
  `doc_mainpage.h` (the main page, which still cited TURN and ICE drafts, and an empty
  samples group), `doc_samples.h` (sample pages with Windows XP screenshots) and
  `doc_nat.h` (the NAT introduction, already a page on docs.pjsip.org). What is still
  accurate is on the site's PJNATH pages. The ICE, STUN and TURN introductions stay.
- **Unused images removed:** the two screenshots, `ice-arch.jpg`, `stun-arch.jpg` and
  `UML-class-diagram.png` with its `.dia` source; nothing refers to them.
- **Errors:** four `PJ_STATIC_ASSERT`s documented as functions, a broken `\ref` in
  `doc_stun.h`, and references to the removed sample pages, which now point to the
  samples' source and to docs.pjsip.org.
- **Spelling:** 35 fixes in the comments. Only comment text changes.
- **`doxygen.cfg`:** the same cleanup as PJLIB.

Doxygen warnings for PJNATH: 38 before, 0 after.

### PJMEDIA

- **API that was missing from the reference:**
  - RTCP XR, stream keep-alive, the SRTP error codes, the extra RTCP statistics,
    `pjmedia_wasapi_get_endpoint()` and the video device settings were inside `#if`
    blocks that Doxygen saw as false; they now use `|| defined(DOXYGEN)`. `doxygen.cfg`
    predefines `DOXYGEN` and no longer `PJMEDIA_HAS_SRTP` and
    `PJMEDIA_STREAM_ENABLE_KA`, which hid their own documentation.
  - The members that `pjmedia_stream_info`, `pjmedia_vid_stream_info` and
    `pjmedia_txt_stream_info` declare through a macro were dropped; `doxygen.cfg` now
    sets `INCLUDE_PATH` so that the macro expands.
- **API in no group:** `stream_common.h` gets a group under Streams; the A-law and U-law
  conversion, the H.263, H.264 and VP8/VP9 packetizers and the video codec utilities
  get groups; the AMR and G.722.1 SDP matching join their codec groups. The audio and
  video subsystem groups now have a parent group, and the video device error codes no
  longer share their group name with the audio ones.
- **Errors:** wrong `@param` names, a wrong `@file` name in `lyra.h` and
  `amr_sdp_match.h`, an unclosed group in `avi_stream.h`, links that did not resolve, a
  diagram in `sdp_neg.h` taken for commands, a broken character in `g7221.h`, a
  function documented in both `session.h` and `stream.h`, and wrong field descriptions
  in `pjmedia_rtcp_session_setting`.
- **Undocumented public API:** about 130 items, among them the audio and video
  subsystem structures, the error code ranges, `pjmedia_clock_param`, the loopback
  transport settings and the RTCP XR statistics. The internal identifiers of
  `signatures.h`, `avi.h` and `amr_helper.h` are left undocumented.
- **Outdated text:** the audio and video device overviews listed backends long gone
  (Symbian, BB10) and missed current ones; links to the old Trac wiki and to moved
  docs.pjsip.org pages now point to the current pages.
- **Spelling:** 110 fixes in the comments. Only comment text changes.
- **`include/pjmedia/doxygen.h` removed**, and from CMake and the Visual Studio project.
  Its main page (a footprint table from 1.8.2) and samples page are not shown on
  docs.pjsip.org; what is still accurate is on the site's PJMEDIA pages. Doxygen no
  longer reads the samples, which were there only for those pages, and five images
  that nothing else used are removed.
- **`doxygen.cfg`:** the same cleanup as PJLIB.

Doxygen warnings for PJMEDIA: 39 before, 0 after.

### PJSIP

PJSIP's `doxygen.cfg` also reads the PJSUA-LIB and PJSUA2 headers; their warnings are
left for their own sections. This covers `pjsip`, `pjsip-ua` and `pjsip-simple`.

- **API that was missing from the reference:**
  - The PJSIP-SIMPLE error codes and `pjsipsimple_strerror()` had no group; they get
    one under the event and presence framework.
  - `pjsip_endpt_log_error()`, `pjsip_tsx_layer_dump()`, `pjsip_tsx_state_str()`,
    `pjsip_role_name()`, `pjsip_parser_const()` and the utilities for writing header
    parsers (`pjsip_parse_param_imp()` and the others) were below the end of their
    groups.
  - SIPREC was a top-level group; it moves under the User Agent Library, with the rest of
    PJSIP-UA, and its title, which ran onto a second line, is fixed.
  - `pjsip_cached_auth::nc`, `cnonce` and `cached_hdr`, and
    `pjsip_sip_uri::orig_userpass` were inside `#if` blocks that Doxygen saw as false;
    they now use `|| defined(DOXYGEN)`.
- **Internals hidden from the reference:** `print_util.h`, `sip_auth_parser.h`, the
  internal asynchronous authentication API in `sip_auth.h`, the dialog's
  `pjsip_dlg_on_*()` callbacks, `pjsip_ua_register_dlg()` and
  `pjsip_ua_unregister_dlg()`, and the failed-servers functions of the endpoint and the
  resolver. All are marked internal in the headers or used only inside PJSIP, as are
  the operation tables of `pidf.h` and `dialog_info.h`, which nothing uses.
- **Errors:** an unclosed group in `dialog_info.h`, wrong `@param` names in
  `dlg_event.h`, XML element names in `rpid.h` taken for HTML tags, and a link to
  `PJSIP_CRED_DATA_PLAIN_PASSWORD`, which does not exist (`PJSIP_CRED_DATA_PLAIN_PASSWD`).
- **Undocumented public API:** the 45 functions and 4 types of `dialog_info.h`, the 29
  functions and 4 types of `pidf.h`, the credential data macros of `sip_auth.h`,
  `pjsip_sip_cfg_var`, and three macros of `sip_config.h` that PJSIP does not use
  (documented as such).
- **Wrong text:** the endpoint overview said that the endpoint answers the requests no
  module handles; it drops them.
- **Spelling:** 78 fixes in the comments of 23 headers. Only comment text changes.
- **`docs/doxygen.h` removed**, and from the Visual Studio project. Its main page (from
  2008, with links to the old site and PDF) and its samples pages are not shown on
  docs.pjsip.org; what is still accurate is on the site's PJSIP pages. Doxygen no longer
  reads the samples, and the four images that only those pages used are removed.
- **`doxygen.cfg`:** the same cleanup as PJLIB. `EXCLUDE` listed patterns, which it does
  not take, so `pjsua_internal.h` was read; the patterns move to `EXCLUDE_PATTERNS`,
  with the generated `sip_autoconf.h`.

Doxygen warnings for PJSIP: 259 before, 0 after.

### PJSUA-LIB

- **API that was missing from the reference:** `pjsua_acc_config::use_stream_ka` and
  `stream_ka_cfg` were inside an `#if` block that Doxygen saw as false; it now uses
  `|| defined(DOXYGEN)`.
- **Code samples moved to docs.pjsip.org:** the initialization and startup fragments in
  the basic API group and the conference bridge fragment in the media group could not be
  compiled (they had `...` placeholders), and the last one passed a C string to
  `pjsua_player_create()` and called `pjsua_player_get_conf_port()` and
  `pjsua_call_get_conf_port()` without their arguments. A complete, tested program and
  a corrected conference bridge example are now on the site's PJSUA-LIB pages, and the
  groups point to them. The text that says what to call in which order stays.
- **Outdated text:** the top group's overview listed the libraries under old names, linked
  to a page of the old site and had an empty samples section; it now points to
  docs.pjsip.org.
- **Errors:** a wrong `@param` name in `pjsua_avi_player_create()`, a link to
  `PJSUA_REG_USE_ALL_PROXY`, which does not exist, and a stray `#` that made "on" a
  link.
- **Spelling:** 33 fixes in the comments. Only comment text changes.

Doxygen warnings for PJSUA-LIB: 4 before, 0 after.

### PJSUA2

- **Deprecated API documented as available:** `DEPRECATED_FOR_TICKET_2232` (default 1)
  compiles out `Endpoint::codecEnum()`, `videoCodecEnum()`, `mediaEnumPorts()`,
  `AudDevManager::enumDev()`, `VidDevManager::enumDev()`, `Account::enumBuddies()`,
  `findBuddy()` and their member lists, but Doxygen did not see the macro and documented
  them next to their replacements. Those blocks now also test `!defined(DOXYGEN)`; the
  build is unchanged, with the macro set either way.
- **API that was missing from the reference:** the stream keep-alive members of
  `StreamInfo` were inside an `#if` block that Doxygen saw as false; it now uses
  `|| defined(DOXYGEN)`.
- **Parameter documentation:** methods that take a parameter structure, such as
  `Call::makeCall()`, `answer()`, `hangup()`, `sendInstantMessage()` and
  `Account::sendRequest()`, documented its fields as `@param prm.field`, which Doxygen
  rejects (about 75 warnings). Each now has one `@param prm` with the list of the fields
  it uses, keeping the descriptions.
- **Errors:** wrong parameter names in `VideoPlayer::createVideoPlayer()` and
  `VideoRecorder::createVideoRecorder()`, whose file name was described as "the
  filename to be played".
- **Undocumented public API:** `fromPj()` and `toPj()` of four codec structures, and the
  members of `ExtraAudioDevice`.
- **`doxygen.hpp`:** the main page, which pointed to "The PJSIP Book", removed; the group
  definitions stay.
- **Spelling:** 32 fixes in the comments. Only comment text changes.

Doxygen warnings for PJSUA2: 92 before, 0 after. With this, PJSIP's `doxygen.cfg`, which
reads PJSIP, PJSUA-LIB and PJSUA2, gives no warnings.

## Remaining

- PJLIB: `PJ_DECL`, `PJ_DEF` and `PJ_DECL_DATA` have documentation that Doxygen cannot
  attach, because `doxygen.cfg` predefines them; `pool.h`'s include guard, below the
  alternative pool include on purpose, is reported as an undocumented macro.

## Testing

- Doxygen 1.9.8 (the version Read the Docs uses) on each changed library, before and
  after.
- PJLIB, PJLIB-UTIL, PJNATH, PJMEDIA, PJSIP, PJSUA-LIB and PJSUA2 build with no new
  warnings (GNU build, Linux);
  the changed headers compile as C and C++.
- docs.pjsip.org built against this branch: no new warnings, and the API reference shows
  the added API.
