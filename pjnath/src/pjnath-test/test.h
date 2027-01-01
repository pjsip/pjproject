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
#include <pjlib.h>
#include <pjlib-util.h>
#include <pjnath.h>
#include "../../../pjlib/src/pjlib-test/test_profile.h"

#if defined(PJ_EXCLUDE_BENCHMARK_TESTS) && (PJ_EXCLUDE_BENCHMARK_TESTS==1)
#   define WITH_BENCHMARK           0
#else
#   define WITH_BENCHMARK           1
#endif

#define INCLUDE_STUN_TEST           1
#define INCLUDE_ICE_TEST            1
/* The trickle ICE test needs more heap than a 640 KB board has to spare:
 * it passes with 448 KB, not with 384, while the other ICE tests run in 320.
 * From 1 MB of RAM the Zephyr test's Kconfig sizes the heap for it
 */
#define INCLUDE_TRICKLE_ICE_TEST    (PJTEST_TARGET_RAM_KB >= 1024)
/* The valid list test fills 32 checks against 16 remote candidates, and
 * the STUN transactions this keeps alive, each a pool and a group lock,
 * do not fit a 640 KB board's heap either
 */
#define INCLUDE_ICE_VALID_LIST_FULL_TEST (PJTEST_TARGET_RAM_KB >= 1024)
#define INCLUDE_STUN_SOCK_TEST      1
#define INCLUDE_TURN_SOCK_TEST      1
#define INCLUDE_CONCUR_TEST         PJ_HAS_THREADS
/* The 50 rounds of concur_test: its four pollers and the ICE test's four
 * on one select ioqueue make Zephyr's select() return at once, and on
 * native_sim a thread that never blocks stops the simulated clock
 */
#if defined(__ZEPHYR__)
#   define INCLUDE_CONCUR_STRESS_TEST 0
#else
#   define INCLUDE_CONCUR_STRESS_TEST INCLUDE_CONCUR_TEST
#endif

#define GET_AF(use_ipv6) (use_ipv6?pj_AF_INET6():pj_AF_INET())

#if defined(PJ_HAS_IPV6) && PJ_HAS_IPV6
#   define USE_IPV6     1
#else
#   define USE_IPV6     0
#endif

#if defined(PJ_HAS_SSL_SOCK) && PJ_HAS_SSL_SOCK
#   define USE_TLS      1
#else
#   define USE_TLS      0
#endif

#define ICE_TEST_ARRAY_COUNT    6

/* Test id to be specified in ice_test() */
enum ice_test_id_t
{
    ICE_TEST_BASIC_HOST,
    ICE_TEST_BASIC_SRFLX,
    ICE_TEST_BASIC_RELAY,
    ICE_TEST_STUN_RES_FAIL,
    ICE_TEST_TURN_ALLOC_FAIL,
    ICE_TEST_STUN_FAIL_TURN_DEALLOC,

    ICE_TEST_START_ARRAY,
};

int stun_test(void);
int sess_auth_test(void);
int stun_sock_test(void);
int turn_sock_test(void*);
int ice_test(void*);
int ice_conc_test(void);
int trickle_ice_test(void);
int ice_wait_valid_pair_test(void);
int ice_valid_list_full_test(void);
int ice_shared_tp_nom_test(void);
int ice_rx_data_stop_test(void);
int ice_stun_ka_fail_test(void);
int ice_trickle_restart_test(void);
int ice_use_cand_role_test(void);
int ice_early_check_comp_test(void);
int concur_test(void);
int test_main(int argc, char *argv[]);

#define app_perror(msg, rc) app_perror_dbg(msg, rc, __FILE__, __LINE__)
extern void app_perror_dbg(const char *msg, pj_status_t rc,
                           const char *file, int line);
extern void app_set_sock_nb(pj_sock_t sock);
extern pj_pool_factory *mem;

int ice_one_conc_test(pj_stun_config *stun_cfg, int err_quit);

#define UT_MAX_TESTS    80
#include "../../../pjlib/src/pjlib-test/test_util.h"

struct test_app_t
{
    ut_app_t    ut_app;
};
extern struct test_app_t test_app;


////////////////////////////////////
/*
 * Utilities
 */
typedef struct app_sess_t
{
    pj_caching_pool      cp;
    pj_pool_t           *pool;
    pj_stun_config       stun_cfg;
} app_sess_t;

pj_status_t create_stun_config(app_sess_t *stun_cfg);
void destroy_stun_config(app_sess_t *stun_cfg);

void poll_events(pj_stun_config *stun_cfg, unsigned msec,
                 pj_bool_t first_event_only);

typedef struct pjlib_state
{
    unsigned    timer_cnt;      /* Number of timer entries */
    unsigned    pool_used_cnt;  /* Number of app pools      */
} pjlib_state;


void capture_pjlib_state(pj_stun_config *cfg, struct pjlib_state *st);
int check_pjlib_state(pj_stun_config *cfg, 
                      const struct pjlib_state *initial_st);

pj_turn_tp_type get_turn_tp_type(pj_uint32_t flag);

#define ERR_MEMORY_LEAK     1
#define ERR_TIMER_LEAK      2

