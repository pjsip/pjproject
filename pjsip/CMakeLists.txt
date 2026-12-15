list(APPEND CMAKE_MESSAGE_CONTEXT "pjsip")

# ##############################################################################
# Module options

# Include Digest AKAv1/AKAv2 authentication, using the bundled milenage
option(PJSIP_WITH_DIGEST_AKA_AUTH "Enable Digest AKA authentication" OFF)

# ##############################################################################
# pjsip

add_library(pjsip
  src/pjsip/sip_config.c
  src/pjsip/sip_multipart.c
  src/pjsip/sip_errno.c
  src/pjsip/sip_msg.c
  src/pjsip/sip_parser.c
  src/pjsip/sip_tel_uri.c
  src/pjsip/sip_uri.c
  src/pjsip/sip_endpoint.c
  src/pjsip/sip_util.c
  src/pjsip/sip_util_proxy.c
  src/pjsip/sip_resolve.c
  src/pjsip/sip_transport.c
  src/pjsip/sip_transport_loop.c
  src/pjsip/sip_transport_udp.c
  src/pjsip/sip_transport_tcp.c
  src/pjsip/sip_transport_tls.c
  src/pjsip/sip_auth_aka.c
  src/pjsip/sip_auth_client.c
  src/pjsip/sip_auth_msg.c
  src/pjsip/sip_auth_parser.c
  src/pjsip/sip_auth_server.c
  src/pjsip/sip_transaction.c
  src/pjsip/sip_util_statefull.c
  src/pjsip/sip_dialog.c
  src/pjsip/sip_ua_layer.c
)

# headers
target_sources(pjsip
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS
      include
    FILES
      include/pjsip.h
      include/pjsip/print_util.h
      include/pjsip/sip_auth.h
      include/pjsip/sip_auth_aka.h
      include/pjsip/sip_auth_msg.h
      include/pjsip/sip_auth_parser.h
      include/pjsip/sip_config.h
      include/pjsip/sip_dialog.h
      include/pjsip/sip_endpoint.h
      include/pjsip/sip_errno.h
      include/pjsip/sip_event.h
      include/pjsip/sip_module.h
      include/pjsip/sip_msg.h
      include/pjsip/sip_multipart.h
      include/pjsip/sip_parser.h
      include/pjsip/sip_private.h
      include/pjsip/sip_resolve.h
      include/pjsip/sip_tel_uri.h
      include/pjsip/sip_transaction.h
      include/pjsip/sip_transport.h
      include/pjsip/sip_transport_loop.h
      include/pjsip/sip_transport_tcp.h
      include/pjsip/sip_transport_tls.h
      include/pjsip/sip_transport_udp.h
      include/pjsip/sip_types.h
      include/pjsip/sip_ua_layer.h
      include/pjsip/sip_uri.h
      include/pjsip/sip_util.h
)

# dependencies
target_link_libraries(pjsip
  PUBLIC
    pjlib
    # included by the public headers
    pjlib-util
  PRIVATE
    pjlib-ssl
)

if(PJSIP_WITH_DIGEST_AKA_AUTH)
  target_sources(pjsip
    PRIVATE
      ../third_party/milenage/milenage.c
      ../third_party/milenage/rijndael.c
  )
endif()
target_compile_definitions(pjsip
  PUBLIC
    PJSIP_HAS_DIGEST_AKA_AUTH=$<BOOL:${PJSIP_WITH_DIGEST_AKA_AUTH}>
)

# configuration; the TLS transport follows PJ_HAS_SSL_SOCK, as with autoconf
configure_file(
  include/pjsip/sip_autoconf.h.cm
  include/pjsip/sip_autoconf.h
)

# add generated file to headers file set
target_sources(pjsip
  PUBLIC
    FILE_SET config_headers TYPE HEADERS
    BASE_DIRS "${CMAKE_CURRENT_BINARY_DIR}/include"
    FILES
      "${CMAKE_CURRENT_BINARY_DIR}/include/pjsip/sip_autoconf.h"
)

# A file set's BASE_DIRS land after whatever include directories the target
# already had, so the source tree would be searched first and an autotools
# build's leftover pjsip/sip_autoconf.h would shadow the one just generated.
# ./configure-android is the established Android workflow, so that leftover is
# the normal state of a working tree. BEFORE puts the build directory first.
target_include_directories(pjsip BEFORE
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
)

# ##############################################################################
# pjsip-simple

add_library(pjsip-simple
  src/pjsip-simple/errno.c
  src/pjsip-simple/evsub.c
  src/pjsip-simple/evsub_msg.c
  src/pjsip-simple/iscomposing.c
  src/pjsip-simple/mwi.c
  src/pjsip-simple/pidf.c
  src/pjsip-simple/dialog_info.c
  src/pjsip-simple/presence.c
  src/pjsip-simple/dlg_event.c
  src/pjsip-simple/presence_body.c
  src/pjsip-simple/publishc.c
  src/pjsip-simple/rpid.c
  src/pjsip-simple/xpidf.c
)

# headers
target_sources(pjsip-simple
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS
      include
    FILES
      include/pjsip_simple.h
      include/pjsip-simple/dialog_info.h
      include/pjsip-simple/dlg_event.h
      include/pjsip-simple/errno.h
      include/pjsip-simple/evsub.h
      include/pjsip-simple/evsub_msg.h
      include/pjsip-simple/iscomposing.h
      include/pjsip-simple/mwi.h
      include/pjsip-simple/pidf.h
      include/pjsip-simple/presence.h
      include/pjsip-simple/publish.h
      include/pjsip-simple/rpid.h
      include/pjsip-simple/types.h
      include/pjsip-simple/xpidf.h
)

# dependencies
# PUBLIC: what the public headers include
target_link_libraries(pjsip-simple PUBLIC pjlib pjlib-util pjsip)

# ##############################################################################
# pjsip-ua

add_library(pjsip-ua
  src/pjsip-ua/sip_inv.c
  src/pjsip-ua/sip_reg.c
  src/pjsip-ua/sip_replaces.c
  src/pjsip-ua/sip_xfer.c
  src/pjsip-ua/sip_100rel.c
  src/pjsip-ua/sip_timer.c
  src/pjsip-ua/sip_siprec.c
)

# headers
target_sources(pjsip-ua
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS
      include
    FILES
      include/pjsip_ua.h
      include/pjsip-ua/sip_100rel.h
      include/pjsip-ua/sip_inv.h
      include/pjsip-ua/sip_regc.h
      include/pjsip-ua/sip_replaces.h
      include/pjsip-ua/sip_siprec.h
      include/pjsip-ua/sip_timer.h
      include/pjsip-ua/sip_xfer.h
)

# dependencies
target_link_libraries(pjsip-ua
  PUBLIC
    pjlib
    # included by the public headers
    pjmedia pjsip pjsip-simple
  PRIVATE
    pjlib-util
)

# ##############################################################################
# pjsua-lib

add_library(pjsua-lib
  src/pjsua-lib/pjsua_acc.c
  src/pjsua-lib/pjsua_call.c
  src/pjsua-lib/pjsua_core.c
  src/pjsua-lib/pjsua_im.c
  src/pjsua-lib/pjsua_media.c
  src/pjsua-lib/pjsua_pres.c
  src/pjsua-lib/pjsua_dump.c
  src/pjsua-lib/pjsua_aud.c
  src/pjsua-lib/pjsua_txt.c
  src/pjsua-lib/pjsua_vid.c
)

# libpjsua, as make names it, so a shared build keeps make's libpjsua.so.2
set_target_properties(pjsua-lib PROPERTIES OUTPUT_NAME pjsua)

# headers
target_sources(pjsua-lib
  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS
      include
    FILES
      include/pjsua.h
      include/pjsua-lib/pjsua.h
      include/pjsua-lib/pjsua_internal.h
)

# dependencies
target_link_libraries(pjsua-lib
  PUBLIC
    pjlib
    # included by pjsua.h
    pjlib-util
    pjnath
    pjmedia
    pjmedia-codec
    pjmedia-videodev
    pjsip
    pjsip-simple
    pjsip-ua
  PRIVATE
    pjmedia-audiodev
)

# ##############################################################################
# pjsua2

if(PJ_BUILD_PJSUA2)
add_library(pjsua2
  src/pjsua2/account.cpp
  src/pjsua2/endpoint.cpp
  src/pjsua2/json.cpp
  src/pjsua2/persistent.cpp
  src/pjsua2/types.cpp
  src/pjsua2/siptypes.cpp
  src/pjsua2/call.cpp
  src/pjsua2/presence.cpp
  src/pjsua2/media.cpp
)

# headers
target_sources(pjsua2
  PUBLIC
    FILE_SET HEADERS
      BASE_DIRS
        include
      FILES
        include/pjsua2.hpp
        include/pjsua2/account.hpp
        include/pjsua2/call.hpp
        include/pjsua2/config.hpp
        include/pjsua2/doxygen.hpp
        include/pjsua2/endpoint.hpp
        include/pjsua2/json.hpp
        include/pjsua2/media.hpp
        include/pjsua2/persistent.hpp
        include/pjsua2/presence.hpp
        include/pjsua2/siptypes.hpp
        include/pjsua2/types.hpp

)

# the public headers use C++11
target_compile_features(pjsua2 PUBLIC cxx_std_11)

# dependencies
target_link_libraries(pjsua2
  PUBLIC
    pjlib
    # included by the public headers (pjsua-lib brings the rest)
    pjlib-util
    pjsua-lib
  PRIVATE
    pjnath
    pjmedia
    pjmedia-codec
    pjmedia-audiodev
    pjmedia-videodev
    pjsip
    pjsip-simple
    pjsip-ua
)
endif() # PJ_BUILD_PJSUA2

# The other libraries list the source include directory in their own file
# sets, ahead of the build directory pjsip passes on, so a leftover
# pjsip/sip_autoconf.h would shadow the generated one there too.
foreach(_pj_tgt pjsip-simple pjsip-ua pjsua-lib pjsua2)
  if(TARGET ${_pj_tgt})
    target_include_directories(${_pj_tgt} BEFORE
      PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>
    )
  endif()
endforeach()
unset(_pj_tgt)

# ##############################################################################
# Test application

# The sources, except main, are an INTERFACE target so that another build
# (the Zephyr test app) compiles the same list.
add_library(pjsip-test-sources INTERFACE)
target_sources(pjsip-test-sources INTERFACE
  src/test/dlg_core_test.c
  src/test/dlg_target_refresh_test.c
  src/test/dns_test.c
  src/test/msg_err_test.c
  src/test/msg_logger.c
  src/test/msg_test.c
  src/test/multipart_test.c
  src/test/regc_test.c
  src/test/test.c
  src/test/transport_loop_test.c
  src/test/transport_tcp_test.c
  src/test/transport_test.c
  src/test/transport_udp_test.c
  src/test/tsx_basic_test.c
  src/test/tsx_bench.c
  src/test/tsx_uac_test.c
  src/test/tsx_uas_test.c
  src/test/txdata_test.c
  src/test/uri_test.c
  src/test/inv_offer_answer_test.c
  src/test/auth_async_test.c
  src/test/auth_srv_test.c
  src/test/auth_aka_test.c
  src/test/srv_failover_test.c
)
# pjsua is not part of the Zephyr port: its tests stay out of that build
if(NOT DEFINED ZEPHYR_BASE)
  target_sources(pjsip-test-sources INTERFACE
    src/test/pjsua_auth_test.c
    src/test/pjsua_call_test.c
    src/test/pjsua_acc_test.c
    src/test/pjsua_pres_test.c
    src/test/pjsua_dns_test.c
  )
endif()

if(BUILD_TESTING)
  # pjsip test application
  add_executable(pjsip-test src/test/${PJ_TEST_MAIN})

  target_link_libraries(pjsip-test
    PRIVATE
      pjsip-test-sources
      pjlib
      pjlib-util
      pjnath
      pjmedia
      pjsip
      pjsip-simple
      pjsip-ua
      pjsua-lib
  )

  # Run from pjsip/build, as make
  add_test(NAME pjsip-test
    COMMAND pjsip-test
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build"
  )

  # pjsua stress test application
  add_executable(pjsua-stress
    src/test/pjsua_stress.c
  )

  target_link_libraries(pjsua-stress
    PRIVATE
      pjlib
      pjlib-util
      pjnath
      pjmedia
      pjmedia-codec
      pjmedia-audiodev
      pjmedia-videodev
      pjsip
      pjsip-simple
      pjsip-ua
      pjsua-lib
  )

  # pjsua2 test application
  if(PJ_BUILD_PJSUA2)
  add_executable(pjsua2-test
    src/pjsua2-test/main.cpp
    src/pjsua2-test/instant_messaging.cpp
    src/pjsua2-test/auth_challenge.cpp
    src/pjsua2-test/audio_media_port.cpp
    src/pjsua2-test/call_replace.cpp
    src/pjsua2-test/object_lifetime.cpp
  )

  target_link_libraries(pjsua2-test
    PRIVATE
      pjlib
      pjlib-util
      pjnath
      pjmedia
      pjmedia-audiodev
      pjmedia-videodev
      pjsip
      pjsip-simple
      pjsip-ua
      pjsua-lib
      pjsua2
  )

  # Run from pjsip/build, as pjsip-test
  add_test(NAME pjsua2-test
    COMMAND pjsua2-test
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build"
  )
  endif() # PJ_BUILD_PJSUA2
endif()
