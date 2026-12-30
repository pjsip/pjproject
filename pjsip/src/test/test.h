/* 
 * Copyright (C) 2008-2026 Teluu Inc. (http://www.teluu.com)
 * Copyright (C) 2003-2008 Benny Prijono <benny@prijono.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA 
 */
#ifndef __TEST_H__
#define __TEST_H__

#include <pjsip/sip_types.h>
#include <pjsip/sip_msg.h>
#include <pjsip/sip_ua_layer.h>
#include <pjsip-ua/sip_inv.h>
#include <pj/string.h>
#include "../../../pjlib/src/pjlib-test/test_profile.h"

extern pjsip_endpoint *endpt;

/*
 * Initialize the UA layer and the invite usage, which are process wide
 * singletons that more than one test needs. Safe to call from several tests
 * running in parallel: the first caller performs the initialization and the
 * others wait for it. Returns PJ_SUCCESS if the module is ready to use.
 */
pj_status_t init_ua_layer(const pjsip_ua_init_param *prm);
pj_status_t init_inv_usage(const pjsip_inv_callback *cb);

/*
 * Register a module of a test that may run in several threads at once,
 * likewise: the first caller registers it and the others wait for it. Each
 * module needs its own busy flag, initially PJ_FALSE. Don't register a
 * module while in the critical section: registration waits for the threads
 * that are calling modules, which may be waiting for the critical section.
 */
pj_status_t register_module_once(pjsip_module *mod, pj_bool_t *busy);

/* An external resolver that holds the query until the test answers it */
typedef struct held_query_t
{
    pj_bool_t                started;
    void                    *token;
    pjsip_resolver_callback *cb;
} held_query_t;
extern held_query_t held_query;
extern pjsip_ext_resolver held_resolver;

/* Add a loopback address of this type, port 9, to the answer */
void held_query_add_addr(pjsip_server_addresses *addr,
                         pjsip_transport_type_e type);

/* Answer the held query, if any, with the UDP loopback or with a failure */
void held_query_answer(pj_bool_t resolved);

extern pj_caching_pool caching_pool;

/* Check if we are using ASan */
#ifndef __has_feature
    #define __has_feature(x) 0
#endif
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
    #define ASAN_ENABLED 1
#else
    #define ASAN_ENABLED 0
#endif

/* Apple Clang ASan crashes on longjmp, see #4846 */
#if defined(__APPLE__) && ASAN_ENABLED
    #define APPLE_ASAN 1
#else
    #define APPLE_ASAN 0
#endif

#define TEST_UDP_PORT       15060
#define TEST_UDP_PORT_STR   "15060"

/**
 * Memory size to use in caching pool: a tenth of the target's RAM, from
 * 64 KB on a 640 KB board to 2 MB.
 */
#ifndef PJSIP_TEST_MEM_SIZE
#  define PJSIP_TEST_MEM_SIZE       (PJTEST_RAM_SCALE(10, 64, 2048) * 1024)
#endif

#define INCLUDE_MESSAGING_GROUP     1
#define INCLUDE_TRANSPORT_GROUP     1
#define INCLUDE_TSX_GROUP           1
#define INCLUDE_INV_GROUP           1
#define INCLUDE_REGC_GROUP          1

#define INCLUDE_BENCHMARKS          WITH_BENCHMARK

/*
 * Include tests that normally would fail under certain gcc
 * optimization levels.
 */
#ifndef INCLUDE_GCC_TEST
#   define INCLUDE_GCC_TEST         0
#endif


#if defined(PJ_EXCLUDE_BENCHMARK_TESTS) && (PJ_EXCLUDE_BENCHMARK_TESTS==1)
#   define WITH_BENCHMARK           0
#else
#   define WITH_BENCHMARK           1
#endif

#define INCLUDE_URI_TEST        (INCLUDE_MESSAGING_GROUP && !APPLE_ASAN)
#define INCLUDE_MSG_TEST        (INCLUDE_MESSAGING_GROUP && !APPLE_ASAN)
#define INCLUDE_MULTIPART_TEST  INCLUDE_MESSAGING_GROUP
#define INCLUDE_TXDATA_TEST     INCLUDE_MESSAGING_GROUP
#define INCLUDE_TSX_BENCH       (INCLUDE_MESSAGING_GROUP && WITH_BENCHMARK && \
                                 PJSIP_TEST_HAS_LOOP)
/* The loop transport runs on a worker thread, and the transaction, dialog
 * and registration tests run over it
 */
#define PJSIP_TEST_HAS_LOOP     PJ_HAS_THREADS
/* pjsua is not part of the Zephyr port (its sources are left out of the
 * build there, see pjsip/CMakeLists.txt); elsewhere it needs worker threads
 */
#if defined(__ZEPHYR__)
#   define PJSIP_TEST_HAS_PJSUA 0
#else
#   define PJSIP_TEST_HAS_PJSUA PJ_HAS_THREADS
#endif
#define INCLUDE_UDP_TEST        INCLUDE_TRANSPORT_GROUP
#define INCLUDE_LOOP_TEST       (INCLUDE_TRANSPORT_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_TCP_TEST        (INCLUDE_TRANSPORT_GROUP && PJ_HAS_TCP)
#define INCLUDE_RESOLVE_TEST    INCLUDE_TRANSPORT_GROUP
/* Its servers are threads */
#define INCLUDE_SRV_FAILOVER_TEST (INCLUDE_TRANSPORT_GROUP && PJ_HAS_THREADS)
#define INCLUDE_TSX_TEST        (INCLUDE_TSX_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_TSX_DESTROY_TEST (INCLUDE_TSX_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_INV_OA_TEST     (INCLUDE_INV_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_DLG_TARGET_REFRESH_TEST (INCLUDE_INV_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_REGC_TEST       (INCLUDE_REGC_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_AUTH_ASYNC_TEST (INCLUDE_REGC_GROUP && PJSIP_TEST_HAS_LOOP)
#define INCLUDE_PJSUA_AUTH_TEST (INCLUDE_REGC_GROUP && PJSIP_TEST_HAS_PJSUA)
#define INCLUDE_PJSUA_CALL_TEST (INCLUDE_REGC_GROUP && PJSIP_TEST_HAS_PJSUA)
#define INCLUDE_PJSUA_ACC_TEST  (INCLUDE_REGC_GROUP && PJSIP_TEST_HAS_PJSUA)
#define INCLUDE_PJSUA_PRES_TEST (INCLUDE_REGC_GROUP && PJSIP_TEST_HAS_PJSUA)
#define INCLUDE_PJSUA_DNS_TEST  (INCLUDE_TRANSPORT_GROUP && PJSIP_TEST_HAS_PJSUA)
#define INCLUDE_DLG_CORE_TEST   INCLUDE_MESSAGING_GROUP
#define INCLUDE_AUTH_SRV_TEST   INCLUDE_MESSAGING_GROUP
#define INCLUDE_AUTH_AKA_TEST   (INCLUDE_MESSAGING_GROUP && \
                                 PJSIP_HAS_DIGEST_AKA_AUTH)


/* The tests */
int uri_test(void);
int msg_test(void);
int msg_err_test(void);
int multipart_test(void);
int txdata_test(void);
int txdata_dest_name_test(void);
int txdata_raw_dest_name_test(void);
int tsx_bench(void);
int tsx_destroy_test(void);
int transport_udp_test(void);
int transport_udp_restart_test(void);
int transport_udp_rx_overflow_test(void);
int transport_udp_shutdown_cb_test(void);
int transport_loop_test(void);
int transport_loop_multi_test(void);
int transport_count_test(void);
int transport_loop_resolve_error_test(void);
int transport_tcp_test(void);
int transport_tcp_keep_alive_test(void);
int transport_rx_overflow_test(void);
int resolve_test(void);
int ip6_only_name_test(void);
int srv_failover_test(void);
int regc_test(void);
int auth_async_test(void);
int auth_srv_test(void);
int auth_aka_test(void);
int pjsua_auth_test(void);
int pjsua_call_test(void);
int pjsua_late_sdp_offer_test(void);
#if PJ_HAS_THREADS
int pjsua_stun_wait_test(void);
#endif
int pjsua_acc_test(void);
int pjsua_pres_test(void);
int srv_failover_pjsua_test(void);
int pjsua_dns_test(void);
int inv_offer_answer_test(void);
int dlg_core_test(void);
int dlg_ack_resolve_test(void);
int dlg_target_refresh_test(void);

#define MAX_TSX_TESTS   10

struct tsx_test_param
{
    int type;
    int port;
    char *tp_type;
};
extern struct tsx_test_param tsx_test[MAX_TSX_TESTS];

int tsx_basic_test(unsigned tid);
int tsx_send_cb_terminate_test(unsigned tid);
int tsx_uac_test(unsigned tid);
int tsx_uas_test(unsigned tid);

/* Transport test helpers (transport_test.c). */
int generic_transport_test(pjsip_transport *tp);
int transport_send_recv_test( pjsip_transport_type_e tp_type,
                              pjsip_transport *ref_tp,
                              const char *host_port_transport,
                              int *p_usec_rtt);
int transport_rt_test( pjsip_transport_type_e tp_type,
                       pjsip_transport *ref_tp,
                       const char *host_port_transport,
                       int *pkt_lost);
int transport_load_test(pjsip_transport_type_e tp_type,
                        const char *host_port_transport);

/* Test main entry */
int  test_main(int argc, char *argv[]);

/* Test utilities. */
void app_perror(const char *msg, pj_status_t status);
int  init_msg_logger(void);
int  msg_logger_set_enabled(pj_bool_t enabled);
void flush_events(unsigned duration);

/* Tell the endpoint that events are no longer handled, so that modules can be
 * added or removed without locking. This does nothing when tests run in
 * parallel, as other tests may still be handling events.
 */
void stop_handle_events(void);
void restore_test_endpt(void);
pjsip_transport *wait_loop_transport_clear(int secs);

void report_ival(const char *name, int value, const char *valname, const char *desc);
void report_sval(const char *name, const char* value, const char *valname, const char *desc);

/* Utility to check if the user part of From/To is equal to the string */
PJ_INLINE(pj_bool_t) is_user_equal(const pjsip_fromto_hdr *hdr, const char *user)
{
    const pjsip_sip_uri *sip_uri = (pjsip_sip_uri*)pjsip_uri_get_uri(hdr->uri);
    const pj_str_t *scheme = pjsip_uri_get_scheme(sip_uri);

    if (pj_stricmp2(scheme, "sip") && pj_stricmp2(scheme, "sips"))
        return PJ_FALSE;

    return pj_strcmp2(&sip_uri->user, user)==0;
}

/* Settings. */
extern int log_level;

#define UT_MAX_TESTS    48
#include "../../../pjlib/src/pjlib-test/test_util.h"

struct test_app_t
{
    ut_app_t         ut_app;
};
extern struct test_app_t test_app;

#endif  /* __TEST_H__ */
