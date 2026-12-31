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


#include "test.h"
#include <pjlib.h>
#include <pjlib-util.h>
#include <pjsip.h>
#include <pjsip_ua.h>

#define THIS_FILE   "test.c"

pjsip_endpoint *endpt;
pj_caching_pool caching_pool;
int log_level = 3;
int param_log_decor = PJ_LOG_HAS_NEWLINE | PJ_LOG_HAS_TIME | PJ_LOG_HAS_SENDER |
                      PJ_LOG_HAS_MICRO_SEC | PJ_LOG_HAS_INDENT;

static pj_oshandle_t fd_report;
const char *system_name = "Unknown";
static char buf[1024];
struct test_app_t test_app;
struct tsx_test_param tsx_test[MAX_TSX_TESTS];

void app_perror(const char *msg, pj_status_t rc)
{
    char errbuf[256];

    PJ_CHECK_STACK();

    pj_strerror(rc, errbuf, sizeof(errbuf));
    PJ_LOG(3,(THIS_FILE, "%s: [pj_status_t=%d] %s", msg, rc, errbuf));

}

void stop_handle_events(void)
{
    if (!PJ_HAS_THREADS || test_app.ut_app.prm_nthreads == 0)
        pjsip_endpt_stop_handle_events(endpt);
}

void flush_events(unsigned duration)
{
    pj_time_val stop_time;

    pj_gettimeofday(&stop_time);
    stop_time.msec += duration;
    pj_time_val_normalize(&stop_time);

    /* Process all events for the specified duration. */
    for (;;) {
        pj_time_val timeout = {0, 1}, now;

        pjsip_endpt_handle_events(endpt, &timeout);

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, stop_time))
            break;
    }

    stop_handle_events();
}

/* Wait until there is no loop transport instance */
pjsip_transport *wait_loop_transport_clear(int secs)
{
    pj_time_val timeout;
    
    pj_gettimeofday(&timeout);
    timeout.sec += secs;

    for (;;) {
        pj_sockaddr_in addr;
        pjsip_transport *loop = NULL;
        pj_time_val now;
        pj_status_t status;

        loop = NULL;
        pj_bzero(&addr, sizeof(addr));
        status = pjsip_endpt_acquire_transport(endpt,
                                               PJSIP_TRANSPORT_LOOP_DGRAM,
                                               &addr, sizeof(addr), NULL,
                                               &loop);
        if (status!=PJ_SUCCESS)
            return NULL;

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, timeout)) {
            return loop;
        }

        pjsip_transport_dec_ref(loop);
        loop = NULL;
        flush_events(500);
    }
}

pj_status_t register_static_modules(pj_size_t *count, pjsip_module **modules)
{
    PJ_UNUSED_ARG(modules);

    *count = 0;
    return PJ_SUCCESS;
}

static pj_status_t init_report(void)
{
    char tmp[80];
    pj_time_val timestamp;
    pj_parsed_time date_time;
    pj_ssize_t len;
    pj_status_t status;
    
    pj_ansi_snprintf(tmp, sizeof(tmp),
                     "pjsip-static-bench-%s-%s.htm", PJ_OS_NAME, PJ_CC_NAME);

    status = pj_file_open(NULL, tmp, PJ_O_WRONLY, &fd_report);
    if (status != PJ_SUCCESS) {
        /* No file system, say: run without the report */
        PJ_PERROR(3,(THIS_FILE, status, "Report file %s not created", tmp));
        fd_report = NULL;
        return PJ_SUCCESS;
    }

    /* Title */
    len = pj_ansi_snprintf(buf, sizeof(buf),
                               "<HTML>\n"
                               " <HEAD>\n"
                               "  <TITLE>PJSIP %s (%s) - Static Benchmark</TITLE>\n"
                               " </HEAD>\n"
                               "<BODY>\n"
                               "\n", 
                               PJ_VERSION,
                               (PJ_DEBUG ? "Debug" : "Release"));
    if (fd_report)
        pj_file_write(fd_report, buf, &len);


    /* Title */
    len = pj_ansi_snprintf(buf, sizeof(buf),
                               "<H1>PJSIP %s (%s) - Static Benchmark</H1>\n", 
                               PJ_VERSION,
                               (PJ_DEBUG ? "Debug" : "Release"));
    if (fd_report)
        pj_file_write(fd_report, buf, &len);

    len = pj_ansi_snprintf(buf, sizeof(buf), 
                               "<P>Below is the benchmark result generated "
                               "by <b>test-pjsip</b> program. The program "
                               "is single-threaded only.</P>\n");
    if (fd_report)
        pj_file_write(fd_report, buf, &len);


    /* Write table heading */
    len = pj_ansi_snprintf(buf, sizeof(buf), 
                               "<TABLE border=\"1\" cellpadding=\"4\">\n"
                               "  <TR><TD bgColor=\"aqua\" align=\"center\">Variable</TD>\n"
                               "      <TD bgColor=\"aqua\" align=\"center\">Value</TD>\n"
                               "      <TD bgColor=\"aqua\" align=\"center\">Description</TD>\n"
                               "  </TR>\n");
    if (fd_report)
        pj_file_write(fd_report, buf, &len);


    /* Write version */
    report_sval("version", PJ_VERSION, "", "PJLIB/PJSIP version");


    /* Debug or release */
    report_sval("build-type", (PJ_DEBUG ? "Debug" : "Release"), "", "Build type");


    /* Write timestamp */
    pj_gettimeofday(&timestamp);
    report_ival("timestamp", (int)timestamp.sec, "",
                "System timestamp of the test");


    /* Write time of day */
    pj_time_decode(&timestamp, &date_time);
    len = pj_ansi_snprintf(tmp, sizeof(tmp), "%04d-%02d-%02d %02d:%02d:%02d",
                               date_time.year, date_time.mon+1, date_time.day,
                               date_time.hour, date_time.min, date_time.sec);
    report_sval("date-time", tmp, "", "Date/time of the test");


    /* Write System */
    report_sval("system", system_name, "", "System description");


    /* Write OS type */
    report_sval("os-family", PJ_OS_NAME, "", "Operating system family");


    /* Write CC name */
    len = pj_ansi_snprintf(tmp, sizeof(tmp), "%s-%d.%d.%d", PJ_CC_NAME,
                          PJ_CC_VER_1, PJ_CC_VER_2, PJ_CC_VER_2);
    report_sval("cc-name", tmp, "", "Compiler name and version");


    return PJ_SUCCESS;
}

void report_sval(const char *name, const char* value, const char *valname, 
                 const char *desc)
{
    pj_ssize_t len;

    len = pj_ansi_snprintf(buf, sizeof(buf),
                               "  <TR><TD><TT>%s</TT></TD>\n"
                               "      <TD align=\"right\"><B>%s %s</B></TD>\n"
                               "      <TD>%s</TD>\n"
                               "  </TR>\n",
                               name, value, valname, desc);
    if (fd_report)
        pj_file_write(fd_report, buf, &len);
}


void report_ival(const char *name, int value, const char *valname, 
                 const char *desc)
{
    pj_ssize_t len;

    len = pj_ansi_snprintf(buf, sizeof(buf),
                               "  <TR><TD><TT>%s</TT></TD>\n"
                               "      <TD align=\"right\"><B>%d %s</B></TD>\n"
                               "      <TD>%s</TD>\n"
                               "  </TR>\n",
                               name, value, valname, desc);
    if (fd_report)
        pj_file_write(fd_report, buf, &len);

}

static void close_report(void)
{
    pj_ssize_t len;

    if (fd_report) {
        len = pj_ansi_snprintf(buf, sizeof(buf), "</TABLE>\n</BODY>\n</HTML>\n");
        pj_file_write(fd_report, buf, &len);

        pj_file_close(fd_report);
    }
}


/* Recreate the test endpoint after a test destroyed it, e.g: with PJSUA */
void restore_test_endpt(void)
{
    pj_status_t status;

    status = pjsip_endpt_create(&caching_pool.factory, "endpt", &endpt);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "Error creating endpoint"));
        return;
    }
    status = pjsip_tsx_layer_init_module(endpt);
    if (status != PJ_SUCCESS)
        PJ_PERROR(1, (THIS_FILE, status, "Error initializing tsx layer"));
}

/*
 * pjsip_ua_instance() and pjsip_inv_usage_instance() are process wide
 * singletons that more than one test initializes, so an unguarded
 * "if (id == -1) init()" lets two tests running in parallel both register
 * the same module, which trips the assertion in
 * pjsip_endpt_register_module().
 *
 * Claim the initialization under the critical section but perform it
 * outside: pjsip_endpt_register_module() takes a mutex, may sleep for
 * 100ms when the endpoint is already running, and runs the module's
 * load()/start() callbacks, none of which may happen while the critical
 * section is held (see pj_enter_critical_section()).
 *
 * The module ID alone doesn't tell that the module is ready, as it is set
 * before load() is called.
 */
static pj_bool_t ua_init_busy;
static pj_bool_t inv_usage_init_busy;

/* Returns PJ_TRUE if the caller is to initialize the module and then call
 * end_module_init(), or PJ_FALSE if the module is ready. Waits while another
 * thread is initializing it.
 */
static pj_bool_t begin_module_init(const pjsip_module *mod, pj_bool_t *busy)
{
    for (;;) {
        pj_bool_t wait, claimed;

        pj_enter_critical_section();
        wait = *busy;
        claimed = (!wait && mod->id == -1);
        if (claimed)
            *busy = PJ_TRUE;
        pj_leave_critical_section();

        if (!wait)
            return claimed;

        pj_thread_sleep(50);
    }
}

static void end_module_init(pj_bool_t *busy)
{
    pj_enter_critical_section();
    *busy = PJ_FALSE;
    pj_leave_critical_section();
}

pj_status_t init_ua_layer(const pjsip_ua_init_param *prm)
{
    pj_status_t status = PJ_SUCCESS;

    if (begin_module_init(pjsip_ua_instance(), &ua_init_busy)) {
        status = pjsip_ua_init_module(endpt, prm);
        end_module_init(&ua_init_busy);
    }

    return status;
}

pj_status_t init_inv_usage(const pjsip_inv_callback *cb)
{
    pj_status_t status = PJ_SUCCESS;

    if (begin_module_init(pjsip_inv_usage_instance(), &inv_usage_init_busy)) {
        status = pjsip_inv_usage_init(endpt, cb);
        end_module_init(&inv_usage_init_busy);
    }

    return status;
}

pj_status_t register_module_once(pjsip_module *mod, pj_bool_t *busy)
{
    pj_status_t status = PJ_SUCCESS;

    if (begin_module_init(mod, busy)) {
        status = pjsip_endpt_register_module(endpt, mod);
        end_module_init(busy);
    }

    return status;
}

held_query_t held_query;

static void hold_resolve(pjsip_resolver_t *resolver, pj_pool_t *pool,
                         const pjsip_host_info *target, void *token,
                         pjsip_resolver_callback *cb)
{
    PJ_UNUSED_ARG(resolver);
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(target);

    held_query.started = PJ_TRUE;
    held_query.token = token;
    held_query.cb = cb;
}

pjsip_ext_resolver held_resolver = { &hold_resolve };

void held_query_add_addr(pjsip_server_addresses *addr,
                         pjsip_transport_type_e type)
{
    pjsip_server_address_record *e = &addr->entry[addr->count++];
    int af = (type & PJSIP_TRANSPORT_IPV6) ? pj_AF_INET6() : pj_AF_INET();

    e->type = type;
    e->name = pj_str(af == pj_AF_INET6() ? "::1" : "127.0.0.1");
    pj_sockaddr_init(af, &e->addr, &e->name, 9);
    e->addr_len = pj_sockaddr_get_len(&e->addr);
}

void held_query_answer(pj_bool_t resolved)
{
    pjsip_server_addresses addr;

    if (!held_query.cb)
        return;

    pj_bzero(&addr, sizeof(addr));
    held_query_add_addr(&addr, PJSIP_TRANSPORT_UDP);

    if (resolved)
        (*held_query.cb)(PJ_SUCCESS, held_query.token, &addr);
    else
        (*held_query.cb)(PJ_ERESOLVE, held_query.token, NULL);
    held_query.cb = NULL;
}



int test_main(int argc, char *argv[])
{
    pj_status_t rc;
    const char *filename;
    unsigned tsx_test_cnt=0;
#if INCLUDE_TSX_TEST
    unsigned i;
    pjsip_transport *tp;
#if PJ_HAS_TCP
    pjsip_tpfactory *tpfactory;
#endif  /* PJ_HAS_TCP */
#endif  /* INCLUDE_TSX_TEST */
    int line;

    pj_log_set_level(log_level);
    pj_log_set_decor(param_log_decor);

    PJ_TEST_SUCCESS(pj_init(), NULL, return 10);
    PJ_TEST_SUCCESS(pjlib_util_init(), NULL, return 20);
    PJ_TEST_SUCCESS(init_report(), NULL, return 30);

    if (test_app.ut_app.prm_config) {
        pj_dump_config();
    }

    pj_caching_pool_init( &caching_pool, &pj_pool_factory_default_policy, 
                          PJSIP_TEST_MEM_SIZE );

    PJ_TEST_SUCCESS(pjsip_endpt_create(&caching_pool.factory, "endpt", &endpt),
                    NULL, { 
                        pj_caching_pool_destroy(&caching_pool); 
                        return 40; 
                    });

    /* Init logger module. */
    init_msg_logger();
    msg_logger_set_enabled(1);

    /* Start transaction layer module. */
    PJ_TEST_SUCCESS(rc = pjsip_tsx_layer_init_module(endpt),
                    NULL, goto on_return);

    /* These register header parsers, which must not be done while other
     * tests parse messages in parallel.
     */
    PJ_TEST_SUCCESS(rc = pjsip_replaces_init_module(endpt),
                    NULL, goto on_return);
    PJ_TEST_SUCCESS(rc = pjsip_timer_init_module(endpt),
                    NULL, goto on_return);

    tsx_test[tsx_test_cnt].port = 5060;
    tsx_test[tsx_test_cnt].tp_type = "loop-dgram";
    tsx_test[tsx_test_cnt].type = PJSIP_TRANSPORT_LOOP_DGRAM;
    ++tsx_test_cnt;

    PJ_TEST_SUCCESS(rc=ut_app_init1(&test_app.ut_app, &caching_pool.factory), 
                    NULL, goto on_return);

#if INCLUDE_LOOP_TEST
    /* Exclusive, as it counts the transports, and first, as the loop
     * transports of other tests stay for a while after the test.
     */
    UT_ADD_TEST(&test_app.ut_app, transport_count_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_FIRST);
#endif

#if INCLUDE_URI_TEST
    UT_ADD_TEST(&test_app.ut_app, uri_test, 0);
#endif

#if INCLUDE_MSG_TEST
    UT_ADD_TEST(&test_app.ut_app, msg_test, 0);
    UT_ADD_TEST(&test_app.ut_app, msg_err_test, 0);
#endif

#if INCLUDE_MULTIPART_TEST
    UT_ADD_TEST(&test_app.ut_app, multipart_test, 0);
#endif

#if INCLUDE_TXDATA_TEST
    UT_ADD_TEST(&test_app.ut_app, txdata_test, 0);
    /* Exclusive, as they change the resolver */
    UT_ADD_TEST(&test_app.ut_app, txdata_dest_name_test, PJ_TEST_EXCLUSIVE);
    UT_ADD_TEST(&test_app.ut_app, txdata_raw_dest_name_test,
                PJ_TEST_EXCLUSIVE);
#endif

#if INCLUDE_AUTH_SRV_TEST
    UT_ADD_TEST(&test_app.ut_app, auth_srv_test, 0);
#endif

#if INCLUDE_AUTH_AKA_TEST
    UT_ADD_TEST(&test_app.ut_app, auth_aka_test, 0);
#endif

#if INCLUDE_DLG_CORE_TEST
    UT_ADD_TEST(&test_app.ut_app, dlg_core_test, 0);
    /* Exclusive, as it changes the resolver */
    UT_ADD_TEST(&test_app.ut_app, dlg_ack_resolve_test, PJ_TEST_EXCLUSIVE);
#endif

#if INCLUDE_TSX_BENCH
    UT_ADD_TEST(&test_app.ut_app, tsx_bench, 0);
#endif

#if INCLUDE_LOOP_TEST
    UT_ADD_TEST(&test_app.ut_app, transport_loop_multi_test, 0);
#endif

#if INCLUDE_RESOLVE_TEST
    UT_ADD_TEST(&test_app.ut_app, resolve_test, 0);
    UT_ADD_TEST(&test_app.ut_app, ip6_only_name_test, PJ_TEST_EXCLUSIVE);
#endif

    /* Exclusive, as it changes the resolver and the transaction timers */
#if INCLUDE_SRV_FAILOVER_TEST
    UT_ADD_TEST(&test_app.ut_app, srv_failover_test, PJ_TEST_EXCLUSIVE);
#endif

#if INCLUDE_INV_OA_TEST
    UT_ADD_TEST(&test_app.ut_app, inv_offer_answer_test, 0);
#endif

#if INCLUDE_DLG_TARGET_REFRESH_TEST
    UT_ADD_TEST(&test_app.ut_app, dlg_target_refresh_test, 0);
#endif

#if INCLUDE_TSX_TEST
    {
        /* Two UDP transports, the target being the one the manager does
         * not send from: a datagram whose source and destination endpoints
         * are the same does not arrive on every platform (Zephyr drops it)
         */
        pjsip_transport *tp2, *sender;
        pj_sockaddr_in rem;

        PJ_TEST_SUCCESS(rc=pjsip_udp_transport_start(endpt, NULL, NULL, 1,
                                                     &tp),
                        NULL, goto on_return);
        PJ_TEST_SUCCESS(rc=pjsip_udp_transport_start(endpt, NULL, NULL, 1,
                                                     &tp2),
                        NULL, goto on_return);
        pj_sockaddr_in_init(&rem, &tp->local_name.host,
                            (pj_uint16_t)tp->local_name.port);
        PJ_TEST_SUCCESS(rc=pjsip_endpt_acquire_transport(endpt,
                                                         PJSIP_TRANSPORT_UDP,
                                                         &rem, sizeof(rem),
                                                         NULL, &sender),
                        NULL, goto on_return);
        pjsip_transport_dec_ref(sender);
        tsx_test[tsx_test_cnt].port = (sender == tp ? tp2 : tp)->local_name.port;
    }
    tsx_test[tsx_test_cnt].tp_type = "udp";
    tsx_test[tsx_test_cnt].type = PJSIP_TRANSPORT_UDP;
    ++tsx_test_cnt;

#if PJ_HAS_TCP
    PJ_TEST_SUCCESS(rc=pjsip_tcp_transport_start(endpt, NULL, 1, &tpfactory),
                    NULL, goto on_return);
    tsx_test[tsx_test_cnt].port = tpfactory->addr_name.port;
    tsx_test[tsx_test_cnt].tp_type = "tcp";
    tsx_test[tsx_test_cnt].type = PJSIP_TRANSPORT_TCP;
    ++tsx_test_cnt;
#endif

    pj_assert(tsx_test[0].type == PJSIP_TRANSPORT_LOOP_DGRAM);

    for (i = 0; i < tsx_test_cnt; ++i) {
        UT_ADD_TEST1(&test_app.ut_app, tsx_basic_test, (void*)(uintptr_t)i, 0);
        UT_ADD_TEST1(&test_app.ut_app, tsx_uac_test, (void*)(uintptr_t)i, 0);
        UT_ADD_TEST1(&test_app.ut_app, tsx_uas_test, (void*)(uintptr_t)i, 0);
    }

#if PJ_HAS_TCP && PJ_HAS_THREADS
    /* Exclusive, as any thread polling the endpoint may wait for the
     * transaction's lock that this test holds.
     */
    UT_ADD_TEST1(&test_app.ut_app, tsx_send_cb_terminate_test,
                 (void*)(uintptr_t)(tsx_test_cnt - 1), PJ_TEST_EXCLUSIVE);
#endif
#endif

#if INCLUDE_LOOP_TEST
    UT_ADD_TEST(&test_app.ut_app, transport_loop_test, 0);
#endif

#if INCLUDE_UDP_TEST
    /* Transport tests share same testing codes which are not reentrant */
    UT_ADD_TEST(&test_app.ut_app, transport_udp_test, 0);
    UT_ADD_TEST(&test_app.ut_app, transport_udp_rx_overflow_test, 0);
#if PJ_HAS_THREADS
    /* Exclusive, as it polls the endpoint and floods its transport */
    UT_ADD_TEST(&test_app.ut_app, transport_udp_restart_test,
                PJ_TEST_EXCLUSIVE);
    /* Replaces the transport state callback and shuts down all transports */
    UT_ADD_TEST(&test_app.ut_app, transport_udp_shutdown_cb_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif
#endif

#if INCLUDE_TCP_TEST
    UT_ADD_TEST(&test_app.ut_app, transport_tcp_test, 0);
    UT_ADD_TEST(&test_app.ut_app, transport_tcp_keep_alive_test, 0);
    UT_ADD_TEST(&test_app.ut_app, transport_rx_overflow_test, 0);
#endif

    /* Note: put exclusive tests last */

    /*
     * regc_test() needs exclusive because it modifies pjsip_cfg()
     */
#if INCLUDE_REGC_TEST
    UT_ADD_TEST(&test_app.ut_app, regc_test, PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

#if INCLUDE_AUTH_ASYNC_TEST
    UT_ADD_TEST(&test_app.ut_app, auth_async_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

#if INCLUDE_PJSUA_AUTH_TEST
    UT_ADD_TEST(&test_app.ut_app, pjsua_auth_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

#if INCLUDE_PJSUA_CALL_TEST
    UT_ADD_TEST(&test_app.ut_app, pjsua_call_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
    UT_ADD_TEST(&test_app.ut_app, pjsua_late_sdp_offer_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#if PJ_HAS_THREADS
    UT_ADD_TEST(&test_app.ut_app, pjsua_stun_wait_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif
#endif

#if INCLUDE_PJSUA_ACC_TEST
    UT_ADD_TEST(&test_app.ut_app, pjsua_acc_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

#if INCLUDE_PJSUA_PRES_TEST
    UT_ADD_TEST(&test_app.ut_app, pjsua_pres_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

#if INCLUDE_PJSUA_DNS_TEST
    UT_ADD_TEST(&test_app.ut_app, pjsua_dns_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

#if INCLUDE_SRV_FAILOVER_TEST && INCLUDE_PJSUA_ACC_TEST
    UT_ADD_TEST(&test_app.ut_app, srv_failover_pjsua_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

    /* This needs to be exclusive, because there must NOT be any other
     * loop transport otherwise some test will fail (e.g. sending will
     * fallback to that transport)
     */
#if INCLUDE_LOOP_TEST
    UT_ADD_TEST(&test_app.ut_app, transport_loop_resolve_error_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

    /*
     * Better be last because it recreates the endpt
     */
#if INCLUDE_TSX_DESTROY_TEST
    UT_ADD_TEST(&test_app.ut_app, tsx_destroy_test,
                PJ_TEST_EXCLUSIVE | PJ_TEST_KEEP_LAST);
#endif

    if (ut_run_tests(&test_app.ut_app, "pjsip tests", argc, argv)) {
        rc = 99;
    } else {
        rc = 0;
    }

    ut_app_destroy(&test_app.ut_app);

on_return:
    flush_events(500);

    /* Show additional info on the log. e.g: not released memory pool. */
    // Commented out to make the output tidy :D (blp)
    //pj_log_set_level(4);

    /* Dumping memory pool usage */
    /* Field peak_used_size is deprecated by #3897 */
    //PJ_LOG(3,(THIS_FILE, "Peak memory size=%lu MB",
    //                     (unsigned long)
    //                     (caching_pool.peak_used_size / 1000000)));

    pjsip_endpt_destroy(endpt);
    pj_caching_pool_destroy(&caching_pool);

    PJ_LOG(3,(THIS_FILE, " "));
 
    pj_thread_get_stack_info(pj_thread_this(), &filename, &line);
    PJ_LOG(3,(THIS_FILE, "Stack max usage: %u, deepest: %s:%u", 
                      pj_thread_get_stack_max_usage(pj_thread_this()),
                      filename, line));
    if (rc == 0)
        PJ_LOG(3,(THIS_FILE, "Looks like everything is okay!.."));
    else
        PJ_LOG(3,(THIS_FILE, "Test completed with error(s)"));

    report_ival("test-status", rc, "", "Overall test status/result (0==success)");
    close_report();
    return rc;
}

