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
#include "server.h"

enum
{
    NO  = 0,
    YES = 1,
    SRV = 3,
};

#define NODELAY         0xFFFFFFFF
#define SRV_DOMAIN      "pjsip.lab.domain"
#define MAX_THREADS     16

#define THIS_FILE       "ice_test.c"
#define INDENT          "    "

/* Client flags */
enum
{
    WRONG_TURN  = 1,
    DEL_ON_ERR  = 2,
    CLIENT_IPV4 = 4,
    CLIENT_IPV6 = 8
};

/* Test results */
struct test_result
{
    pj_status_t start_status;   /* start ice successful?        */      
    pj_status_t init_status;    /* init successful?             */
    pj_status_t nego_status;    /* negotiation successful?      */
    unsigned    rx_cnt[4];      /* Number of data received      */
};

/*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
/* Test session configuration */
struct test_cfg
{
    pj_ice_sess_role role;      /* Role.                        */
    unsigned    comp_cnt;       /* Component count              */
    unsigned    enable_host;    /* Enable host candidates       */
    unsigned    enable_stun;    /* Enable srflx candidates      */
    unsigned    enable_turn;    /* Enable turn candidates       */
    unsigned    client_flag;    /* Client flags                 */

    unsigned    answer_delay;   /* Delay before sending SDP     */
    unsigned    send_delay;     /* unused */
    unsigned    destroy_delay;  /* unused */

    struct test_result expected;/* Expected result              */

    pj_bool_t   nom_regular;    /* Use regular nomination?      */
    pj_ice_sess_trickle trickle;    /* Trickle ICE mode         */
};

/* ICE endpoint state */
struct ice_ept
{
    struct test_cfg      cfg;   /* Configuratino.               */
    pj_ice_strans       *ice;   /* ICE stream transport         */
    struct test_result   result;/* Test result.                 */

    pj_str_t             ufrag; /* username fragment.           */
    pj_str_t             pass;  /* password                     */

    /* Trickle ICE */
    pj_bool_t            last_cand; /* Got last candidate?      */
};

/* Session param */
struct sess_param
{
    unsigned             worker_cnt;
    unsigned             worker_timeout;
    pj_bool_t            worker_quit;

    pj_bool_t            destroy_after_create;
    pj_bool_t            destroy_after_one_done;
};

/* The test session */
struct test_sess
{
    pj_pool_t           *pool;
    pj_stun_config      *stun_cfg;
    pj_dns_resolver     *resolver;

    struct sess_param   *param;

    test_server         *server1;   /* Test server for IPv4.    */
    test_server         *server2;   /* Test server for IPv6.    */

    /* Never answer, used as the STUN and TURN server when the test server
     * has none. Index 0 for IPv4, 1 for IPv6.
     */
    pj_sock_t            silent_sock[2];
    pj_uint16_t          silent_port[2];

    pj_thread_t         *worker_threads[MAX_THREADS];

    unsigned             server_flag;
    struct ice_ept       caller;
    struct ice_ept       callee;
};


static void ice_on_rx_data(pj_ice_strans *ice_st,
                           unsigned comp_id,
                           void *pkt, pj_size_t size,
                           const pj_sockaddr_t *src_addr,
                           unsigned src_addr_len);
static void ice_on_ice_complete(pj_ice_strans *ice_st,
                                pj_ice_strans_op op,
                                pj_status_t status);
static void ice_on_new_candidate(pj_ice_strans *ice_st,
                                 const pj_ice_sess_cand *cand,
                                 pj_bool_t last);

static void destroy_sess(struct test_sess *sess, unsigned wait_msec);

#if USE_IPV6

static pj_bool_t enable_ipv6_test()
{
    pj_sockaddr addr;
    pj_bool_t retval = PJ_TRUE;
    if (pj_gethostip(pj_AF_INET6(), &addr) == PJ_SUCCESS) {
        const pj_in6_addr *a = &addr.ipv6.sin6_addr;
        if (a->s6_addr[0] == 0xFE && (a->s6_addr[1] & 0xC0) == 0x80) {
            retval = PJ_FALSE;
            PJ_LOG(3,(THIS_FILE, INDENT "Skipping IPv6 test due to link-local "
                     "address"));
        }
    } else {
        retval = PJ_FALSE;
        PJ_LOG(3,(THIS_FILE, INDENT "Skipping IPv6 test due to fail getting "
                 "IPv6 address"));
    }
    return retval;
}

#endif

static void set_stun_turn_cfg(struct ice_ept *ept, 
                              pj_ice_strans_cfg *ice_cfg, 
                              char *serverip,
                              pj_uint16_t stun_server_port,
                              pj_uint16_t turn_server_port,
                              pj_bool_t use_ipv6) 
{        
    if (ept->cfg.enable_stun & YES) {
        unsigned stun_idx = ice_cfg->stun_tp_cnt++;
        pj_ice_strans_stun_cfg_default(&ice_cfg->stun_tp[stun_idx]);

        if ((ept->cfg.enable_stun & SRV) == SRV) {
            ice_cfg->stun_tp[stun_idx].server = pj_str(SRV_DOMAIN);
        } else {
            ice_cfg->stun_tp[stun_idx].server = pj_str(serverip);
        }
        ice_cfg->stun_tp[stun_idx].port = stun_server_port;

        ice_cfg->stun_tp[stun_idx].af = GET_AF(use_ipv6);
        /* Host candidates come from this entry when it is set, so the
         * host settings below must be mirrored here.
         */
        ice_cfg->stun_tp[stun_idx].loop_addr = (ept->cfg.enable_host != 0);
        if (ept->cfg.enable_host == 0)
            ice_cfg->stun_tp[stun_idx].max_host_cands = 0;
    }
    ice_cfg->stun.af = GET_AF(use_ipv6);
    if (ept->cfg.enable_host == 0) {    
        ice_cfg->stun.max_host_cands = 0;
    } else {
        //ice_cfg.stun.no_host_cands = PJ_FALSE;        
        ice_cfg->stun.loop_addr = PJ_TRUE;
    }

    if (ept->cfg.enable_turn & YES) {
        unsigned turn_idx = ice_cfg->turn_tp_cnt++;     
        pj_ice_strans_turn_cfg_default(&ice_cfg->turn_tp[turn_idx]);

        if ((ept->cfg.enable_turn & SRV) == SRV) {
            ice_cfg->turn_tp[turn_idx].server = pj_str(SRV_DOMAIN);
        } else {
            ice_cfg->turn_tp[turn_idx].server = pj_str(serverip);
        }
        ice_cfg->turn_tp[turn_idx].port = turn_server_port;
        ice_cfg->turn_tp[turn_idx].conn_type = PJ_TURN_TP_UDP;
        ice_cfg->turn_tp[turn_idx].auth_cred.type = PJ_STUN_AUTH_CRED_STATIC;
        ice_cfg->turn_tp[turn_idx].auth_cred.data.static_cred.realm =
            pj_str(SRV_DOMAIN);
        if (ept->cfg.client_flag & WRONG_TURN)
            ice_cfg->turn_tp[turn_idx].auth_cred.data.static_cred.username =
            pj_str("xxx");
        else
            ice_cfg->turn_tp[turn_idx].auth_cred.data.static_cred.username =
            pj_str(TURN_USERNAME);

        ice_cfg->turn_tp[turn_idx].auth_cred.data.static_cred.data_type =
            PJ_STUN_PASSWD_PLAIN;
        ice_cfg->turn_tp[turn_idx].auth_cred.data.static_cred.data =
            pj_str(TURN_PASSWD);
        
        ice_cfg->turn_tp[turn_idx].af = GET_AF(use_ipv6);
    }    
}

/* Create ICE stream transport */
static int create_ice_strans(struct test_sess *test_sess,
                             struct ice_ept *ept,                            
                             pj_ice_strans **p_ice)
{
    pj_ice_strans *ice;
    pj_ice_strans_cb ice_cb;
    pj_ice_strans_cfg ice_cfg;
    pj_sockaddr hostip;
    char serveripv4[PJ_INET6_ADDRSTRLEN];
    char serveripv6[PJ_INET6_ADDRSTRLEN];
    unsigned flag = (ept->cfg.client_flag)?ept->cfg.client_flag:CLIENT_IPV4;

    PJ_TEST_SUCCESS(pj_gethostip(pj_AF_INET(), &hostip), NULL, return -1030);

    pj_sockaddr_print(&hostip, serveripv4, sizeof(serveripv4), 0);

    if (flag & CLIENT_IPV6) {
        PJ_TEST_SUCCESS(pj_gethostip(pj_AF_INET6(), &hostip),
                        NULL, return -1031);

        pj_sockaddr_print(&hostip, serveripv6, sizeof(serveripv6), 0);
    }

    /* Init callback structure */
    pj_bzero(&ice_cb, sizeof(ice_cb));
    ice_cb.on_rx_data = &ice_on_rx_data;
    ice_cb.on_ice_complete = &ice_on_ice_complete;
    ice_cb.on_new_candidate = &ice_on_new_candidate;

    /* Init ICE stream transport configuration structure */
    pj_ice_strans_cfg_default(&ice_cfg);
    ice_cfg.opt.trickle = ept->cfg.trickle;
    pj_memcpy(&ice_cfg.stun_cfg, test_sess->stun_cfg, sizeof(pj_stun_config));
    if ((ept->cfg.enable_stun & SRV)==SRV || (ept->cfg.enable_turn & SRV)==SRV)
        ice_cfg.resolver = test_sess->resolver;

    /* Assertion in pj_stun_sock_start() if default_port is zero*/
#define OR(val1,val2)   (val1? val1 : val2)

    if (flag & CLIENT_IPV4) {
        set_stun_turn_cfg(ept, &ice_cfg, serveripv4,
                          OR(test_sess->server1->stun_server_port,
                             test_sess->silent_port[0]),
                          OR(test_sess->server1->turn_server_port,
                             test_sess->silent_port[0]),
                          PJ_FALSE);
    }

    if (flag & CLIENT_IPV6) {
        set_stun_turn_cfg(ept, &ice_cfg, serveripv6,
                          OR(test_sess->server2->stun_server_port,
                             test_sess->silent_port[1]),
                          OR(test_sess->server2->turn_server_port,
                             test_sess->silent_port[1]),
                          PJ_TRUE);
    }
#undef OR

    /* Create ICE stream transport */
    PJ_TEST_SUCCESS(pj_ice_strans_create(NULL, &ice_cfg, ept->cfg.comp_cnt,
                                         (void*)ept, &ice_cb, &ice),
                    NULL, return -1040);

    pj_create_unique_string(test_sess->pool, &ept->ufrag);
    pj_create_unique_string(test_sess->pool, &ept->pass);

    /* Looks alright */
    *p_ice = ice;
    return 0;
}

/* Bind a socket that is never read. A fixed port instead may belong to
 * another test's server, which answers.
 */
static pj_status_t create_silent_sock(int af, pj_sock_t *sock,
                                      pj_uint16_t *port)
{
    pj_sockaddr addr;
    int addr_len = sizeof(addr);
    pj_status_t status;

    status = pj_sock_socket(af, pj_SOCK_DGRAM(), 0, sock);
    if (status != PJ_SUCCESS)
        return status;

    pj_sockaddr_init(af, &addr, NULL, 0);
    status = pj_sock_bind(*sock, &addr, pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(*sock, &addr, &addr_len);
    if (status != PJ_SUCCESS) {
        pj_sock_close(*sock);
        *sock = PJ_INVALID_SOCKET;
        return status;
    }

    *port = pj_sockaddr_get_port(&addr);
    return PJ_SUCCESS;
}

/* Create test session */
static int create_sess(pj_stun_config *stun_cfg,
                       unsigned server_flag,
                       struct test_cfg *caller_cfg,
                       struct test_cfg *callee_cfg,
                       struct sess_param *test_param,
                       struct test_sess **p_sess)
{
    pj_pool_t *pool;
    struct test_sess *sess;
    pj_str_t ns_ip;
    pj_uint16_t ns_port;
    unsigned flags;
    int rc;

    /* Create session structure */
    pool = pj_pool_create(stun_cfg->pf, "testsess", 512, 512, NULL);
    sess = PJ_POOL_ZALLOC_T(pool, struct test_sess);
    sess->pool = pool;
    sess->stun_cfg = stun_cfg;
    sess->param = test_param;
    sess->silent_sock[0] = sess->silent_sock[1] = PJ_INVALID_SOCKET;

    pj_memcpy(&sess->caller.cfg, caller_cfg, sizeof(*caller_cfg));
    sess->caller.result.init_status = sess->caller.result.nego_status = PJ_EPENDING;

    pj_memcpy(&sess->callee.cfg, callee_cfg, sizeof(*callee_cfg));
    sess->callee.result.init_status = sess->callee.result.nego_status = PJ_EPENDING;

    /* Create server */
    flags = server_flag;
    if (flags & SERVER_IPV4) {
        PJ_TEST_SUCCESS(create_test_server(stun_cfg, (flags & ~SERVER_IPV6), 
                                           SRV_DOMAIN, &sess->server1),
                        NULL, { destroy_sess(sess, 500); return -10; });
    }

    if (flags & SERVER_IPV6) {
        PJ_TEST_SUCCESS(create_test_server(stun_cfg, (flags & ~SERVER_IPV4), 
                                           SRV_DOMAIN, &sess->server2),
                        NULL, { destroy_sess(sess, 500); return -11; });
    }

    if (flags & SERVER_IPV4) {
        PJ_TEST_SUCCESS(create_silent_sock(pj_AF_INET(), &sess->silent_sock[0],
                                           &sess->silent_port[0]),
                        NULL, { destroy_sess(sess, 500); return -12; });
    }

    if (flags & SERVER_IPV6) {
        PJ_TEST_SUCCESS(create_silent_sock(pj_AF_INET6(),
                                           &sess->silent_sock[1],
                                           &sess->silent_port[1]),
                        NULL, { destroy_sess(sess, 500); return -13; });
    }

    if (flags & SERVER_IPV4) {
        sess->server1->turn_respond_allocate =
            sess->server1->turn_respond_refresh = PJ_TRUE;
    }

    if (flags & SERVER_IPV6) {
        sess->server2->turn_respond_allocate =
            sess->server2->turn_respond_refresh = PJ_TRUE;
    }

    /* Create resolver */
    if ((sess->callee.cfg.enable_stun & SRV)==SRV || 
        (sess->callee.cfg.enable_turn & SRV)==SRV ||
        (sess->caller.cfg.enable_stun & SRV)==SRV || 
        (sess->caller.cfg.enable_turn & SRV)==SRV) 
    {
        PJ_TEST_SUCCESS(pj_dns_resolver_create(stun_cfg->pf, NULL, 0,
                                               stun_cfg->timer_heap,
                                               stun_cfg->ioqueue,
                                               &sess->resolver),
                        NULL, { destroy_sess(sess, 500); return -20; });

        if (flags & SERVER_IPV6) {
            ns_ip = pj_str("::1");
            ns_port = sess->server2->dns_server_port;
        } else {
            ns_ip = pj_str("127.0.0.1");
            ns_port = sess->server1->dns_server_port;
        }

        PJ_TEST_SUCCESS(pj_dns_resolver_set_ns(sess->resolver, 1, &ns_ip,
                                               &ns_port),
                        NULL, { destroy_sess(sess, 500); return -21; });
    }

    /* Create caller ICE stream transport */
    rc = create_ice_strans(sess, &sess->caller, &sess->caller.ice);
    if (rc != 0) {
        destroy_sess(sess, 500);
        return rc;
    }

    /* Create callee ICE stream transport */
    rc = create_ice_strans(sess, &sess->callee, &sess->callee.ice);
    if (rc != 0) {
        destroy_sess(sess, 500);
        return rc;
    }

    *p_sess = sess;
    return 0;
}

/* Destroy test session */
static void destroy_sess(struct test_sess *sess, unsigned wait_msec)
{
    unsigned i;

    if (sess->caller.ice) {
        pj_ice_strans_destroy(sess->caller.ice);
        sess->caller.ice = NULL;
    }

    if (sess->callee.ice) {
        pj_ice_strans_destroy(sess->callee.ice);
        sess->callee.ice = NULL;
    }

    sess->param->worker_quit = PJ_TRUE;
    for (i=0; i<sess->param->worker_cnt; ++i) {
        if (sess->worker_threads[i])
            pj_thread_join(sess->worker_threads[i]);
    }

    poll_events(sess->stun_cfg, wait_msec, PJ_FALSE);

    if (sess->resolver) {
        pj_dns_resolver_destroy(sess->resolver, PJ_FALSE);
        sess->resolver = NULL;
    }

    if (sess->server1) {
        destroy_test_server(sess->server1);
        sess->server1 = NULL;
    }

    if (sess->server2) {
        destroy_test_server(sess->server2);
        sess->server2 = NULL;
    }

    for (i=0; i<2; ++i) {
        if (sess->silent_sock[i] != PJ_INVALID_SOCKET) {
            pj_sock_close(sess->silent_sock[i]);
            sess->silent_sock[i] = PJ_INVALID_SOCKET;
        }
    }

    pj_pool_safe_release(&sess->pool);
}

static void ice_on_rx_data(pj_ice_strans *ice_st,
                           unsigned comp_id,
                           void *pkt, pj_size_t size,
                           const pj_sockaddr_t *src_addr,
                           unsigned src_addr_len)
{
    struct ice_ept *ept;

    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(size);
    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    ept = (struct ice_ept*) pj_ice_strans_get_user_data(ice_st);
    ept->result.rx_cnt[comp_id]++;
}


static void ice_on_ice_complete(pj_ice_strans *ice_st,
                                pj_ice_strans_op op,
                                pj_status_t status)
{
    struct ice_ept *ept;

    ept = (struct ice_ept*) pj_ice_strans_get_user_data(ice_st);
    if (!ept)
        return;

    switch (op) {
    case PJ_ICE_STRANS_OP_INIT:
        ept->result.init_status = status;
        if (status != PJ_SUCCESS && (ept->cfg.client_flag & DEL_ON_ERR)) {
            pj_ice_strans_destroy(ice_st);
            ept->ice = NULL;
        }
        break;
    case PJ_ICE_STRANS_OP_NEGOTIATION:
        ept->result.nego_status = status;
        break;
    case PJ_ICE_STRANS_OP_KEEP_ALIVE:
        /* keep alive failed? */
        break;
    default:
        pj_assert(!"Unknown op");
    }
}

static void ice_on_new_candidate(pj_ice_strans *ice_st,
                                 const pj_ice_sess_cand *cand,
                                 pj_bool_t last)
{
    struct ice_ept *ept;
    char buf1[PJ_INET6_ADDRSTRLEN+10];
    char buf2[PJ_INET6_ADDRSTRLEN+10];

    ept = (struct ice_ept*) pj_ice_strans_get_user_data(ice_st);
    if (!ept)
        return;

    ept->last_cand = last;

    if (cand) {
        PJ_LOG(4,(THIS_FILE, INDENT "%p: discovered a new candidate "
                  "comp=%d, type=%s, addr=%s, baseaddr=%s, end=%d",
                  ept->ice, cand->comp_id,
                  pj_ice_get_cand_type_name(cand->type),
                  pj_sockaddr_print(&cand->addr, buf1, sizeof(buf1), 3),
                  pj_sockaddr_print(&cand->base_addr, buf2, sizeof(buf2), 3),
                  last));
    } else if (ept->ice && last) {
        PJ_LOG(4,(THIS_FILE, INDENT "%p: end of candidate", ept->ice));
    }
}

/* Start ICE negotiation on the endpoint, based on parameter from
 * the other endpoint.
 */
static pj_status_t start_ice(struct ice_ept *ept, const struct ice_ept *remote)
{
    pj_ice_sess_cand rcand[32];
    unsigned rcand_cnt = 0;
    pj_status_t status;

    /* Enum remote candidates */
    if (ept->cfg.trickle == PJ_ICE_SESS_TRICKLE_DISABLED) {
        unsigned i;
        for (i=0; i<remote->cfg.comp_cnt; ++i) {
            unsigned cnt = PJ_ARRAY_SIZE(rcand) - rcand_cnt;
            PJ_TEST_SUCCESS((status=pj_ice_strans_enum_cands(remote->ice, i+1, &cnt,
                                                     rcand+rcand_cnt)),
                            NULL, return status);
            rcand_cnt += cnt;
        }
    }

    PJ_TEST_EQ((status=pj_ice_strans_start_ice(ept->ice, &remote->ufrag,
                                       &remote->pass,
                                       rcand_cnt, rcand)),
               ept->cfg.expected.start_status, NULL,
               {return status==PJ_SUCCESS? PJ_EINVALIDOP : status; });

    return status;
}


/* Check that the pair in both agents are matched */
static int check_pair(const struct ice_ept *ept1, const struct ice_ept *ept2,
                      int start_err)
{
    unsigned i, min_cnt, max_cnt;

    if (ept1->cfg.comp_cnt < ept2->cfg.comp_cnt) {
        min_cnt = ept1->cfg.comp_cnt;
        max_cnt = ept2->cfg.comp_cnt;
    } else {
        min_cnt = ept2->cfg.comp_cnt;
        max_cnt = ept1->cfg.comp_cnt;
    }

    /* Must have valid pair for common components */
    for (i=0; i<min_cnt; ++i) {
        const pj_ice_sess_check *c1;
        const pj_ice_sess_check *c2;

        c1 = pj_ice_strans_get_valid_pair(ept1->ice, i+1);
        if (c1 == NULL) {
            PJ_LOG(3,(THIS_FILE, INDENT "err: unable to get valid pair for ice1 "
                          "component %d", i+1));
            return start_err - 2;
        }

        c2 = pj_ice_strans_get_valid_pair(ept2->ice, i+1);
        if (c2 == NULL) {
            PJ_LOG(3,(THIS_FILE, INDENT "err: unable to get valid pair for ice2 "
                          "component %d", i+1));
            return start_err - 4;
        }

        if (pj_sockaddr_cmp(&c1->rcand->addr, &c2->lcand->addr) != 0) {
            PJ_LOG(3,(THIS_FILE, INDENT "err: candidate pair does not match "
                          "for component %d", i+1));
            return start_err - 6;
        }
    }

    /* Extra components must not have valid pair */
    for (; i<max_cnt; ++i) {
        if (ept1->cfg.comp_cnt>i &&
            pj_ice_strans_get_valid_pair(ept1->ice, i+1) != NULL)
        {
            PJ_LOG(3,(THIS_FILE, INDENT "err: ice1 shouldn't have valid pair "
                          "for component %d", i+1));
            return start_err - 8;
        }
        if (ept2->cfg.comp_cnt>i &&
            pj_ice_strans_get_valid_pair(ept2->ice, i+1) != NULL)
        {
            PJ_LOG(3,(THIS_FILE, INDENT "err: ice2 shouldn't have valid pair "
                          "for component %d", i+1));
            return start_err - 9;
        }
    }

    return 0;
}


#define WAIT_UNTIL(timeout,expr, RC)  { \
                                pj_time_val t0, t; \
                                pj_gettimeofday(&t0); \
                                RC = -1; \
                                for (;;) { \
                                    poll_events(stun_cfg, 10, PJ_FALSE); \
                                    pj_gettimeofday(&t); \
                                    if (expr) { \
                                        RC = PJ_SUCCESS; \
                                        break; \
                                    } \
                                    PJ_TIME_VAL_SUB(t, t0); \
                                    if ((unsigned)PJ_TIME_VAL_MSEC(t) >= (timeout)) \
                                        break; \
                                } \
                            }

int worker_thread_proc(void *data)
{
    pj_status_t rc;
    struct test_sess *sess = (struct test_sess *) data;
    pj_stun_config *stun_cfg = sess->stun_cfg;

    /* Wait until negotiation is complete on both endpoints */
#define ALL_DONE    (sess->param->worker_quit || \
                        (sess->caller.result.nego_status!=PJ_EPENDING && \
                         sess->callee.result.nego_status!=PJ_EPENDING))
    WAIT_UNTIL(sess->param->worker_timeout, ALL_DONE, rc);
    PJ_UNUSED_ARG(rc);
    return 0;
}

static int perform_test2(const char *title,
                         pj_stun_config *stun_cfg,
                         unsigned server_flag,
                         struct test_cfg *caller_cfg,
                         struct test_cfg *callee_cfg,
                         struct sess_param *test_param)
{
    pjlib_state pjlib_state;
    struct test_sess *sess;
    unsigned i;
    int rc;
    char add_title1[16];
    char add_title2[16];
    pj_bool_t client_mix_test = ((callee_cfg->client_flag &
                                 (CLIENT_IPV4+CLIENT_IPV6)) !=
                                 (caller_cfg->client_flag &
                                 (CLIENT_IPV4+CLIENT_IPV6)));

    pj_ansi_snprintf(add_title1, sizeof(add_title1), "%s%s%s",
            (server_flag & SERVER_IPV4)?"IPv4":"", 
            ((server_flag & SERVER_IPV4)&&(server_flag & SERVER_IPV6))?"+":"",
            (server_flag & SERVER_IPV6)?"IPv6":"");
    
    pj_ansi_snprintf(add_title2, sizeof(add_title2), "%s",
                     client_mix_test?"Mix test":"");

    PJ_LOG(3,(THIS_FILE, INDENT "%s (%s) %s", title, add_title1, add_title2));

    capture_pjlib_state(stun_cfg, &pjlib_state);

    rc = create_sess(stun_cfg, server_flag, caller_cfg, callee_cfg, test_param,
                     &sess);
    if (rc != 0)
        return rc;

#define ALL_READY   (sess->caller.result.init_status!=PJ_EPENDING && \
                     sess->callee.result.init_status!=PJ_EPENDING)

    /* Wait until both ICE transports are initialized */
    WAIT_UNTIL(30000, ALL_READY, rc);

    if (!ALL_READY) {
        PJ_LOG(3,(THIS_FILE, INDENT "err: init timed-out"));
        destroy_sess(sess, 500);
        return -100;
    }

    if (sess->caller.result.init_status != sess->caller.cfg.expected.init_status) {
        app_perror(INDENT "err: caller init", sess->caller.result.init_status);
        destroy_sess(sess, 500);
        return -102;
    }
    if (sess->callee.result.init_status != sess->callee.cfg.expected.init_status) {
        app_perror(INDENT "err: callee init", sess->callee.result.init_status);
        destroy_sess(sess, 500);
        return -104;
    }

    /* Failure condition */
    if (sess->caller.result.init_status != PJ_SUCCESS ||
        sess->callee.result.init_status != PJ_SUCCESS)
    {
        // rc = 0;
        goto on_return;
    }
    /* Init ICE on caller */
    rc = pj_ice_strans_init_ice(sess->caller.ice, sess->caller.cfg.role,
                                &sess->caller.ufrag, &sess->caller.pass);
    if (rc != PJ_SUCCESS) {
        app_perror(INDENT "err: caller pj_ice_strans_init_ice()", rc);
        destroy_sess(sess, 500);
        return -106;
    }

    /* Init ICE on callee */
    rc = pj_ice_strans_init_ice(sess->callee.ice, sess->callee.cfg.role,
                                &sess->callee.ufrag, &sess->callee.pass);
    if (rc != PJ_SUCCESS) {
        app_perror(INDENT "err: callee pj_ice_strans_init_ice()", rc);
        destroy_sess(sess, 500);
        return -110;
    }
    /* Start ICE on callee */
    rc = start_ice(&sess->callee, &sess->caller);
    if (rc != PJ_SUCCESS) {
        int retval = (rc == sess->callee.cfg.expected.start_status)?0:-120;
        destroy_sess(sess, 500);        
        return retval;
    }
    /* Wait for callee's answer_delay */
    poll_events(stun_cfg, sess->callee.cfg.answer_delay, PJ_FALSE);
    /* Start ICE on caller */
    rc = start_ice(&sess->caller, &sess->callee);
    if (rc != PJ_SUCCESS) {
        int retval = (rc == sess->caller.cfg.expected.start_status)?0:-130;
        destroy_sess(sess, 500);
        return retval;
    }

    for (i=0; i<sess->param->worker_cnt; ++i) {
        pj_status_t status;

        status = pj_thread_create(sess->pool, "worker_thread",
                                  worker_thread_proc, sess, 0, 0,
                                  &sess->worker_threads[i]);
        if (status != PJ_SUCCESS) {
            PJ_LOG(3,(THIS_FILE, INDENT "err: create thread"));
            destroy_sess(sess, 500);
            return -135;
        }
    }

    if (sess->param->destroy_after_create)
        goto on_destroy;

    if (sess->param->destroy_after_one_done) {
        while (sess->caller.result.init_status==PJ_EPENDING &&
               sess->callee.result.init_status==PJ_EPENDING)
        {
            if (sess->param->worker_cnt)
                pj_thread_sleep(0);
            else
                poll_events(stun_cfg, 0, PJ_FALSE);
        }
        goto on_destroy;
    }

    WAIT_UNTIL(30000, ALL_DONE, rc);
    if (!ALL_DONE) {
        PJ_LOG(3,(THIS_FILE, INDENT "err: negotiation timed-out"));
        destroy_sess(sess, 500);
        return -140;
    }

    if (sess->caller.result.nego_status != sess->caller.cfg.expected.nego_status) {
        app_perror(INDENT "err: caller negotiation failed", sess->caller.result.nego_status);
        destroy_sess(sess, 500);
        return -150;
    }

    if (sess->callee.result.nego_status != sess->callee.cfg.expected.nego_status) {
        app_perror(INDENT "err: callee negotiation failed", sess->callee.result.nego_status);
        destroy_sess(sess, 500);
        return -160;
    }

    /* Verify that both agents have agreed on the same pair */
    rc = check_pair(&sess->caller, &sess->callee, -170);
    if (rc != 0) {
        destroy_sess(sess, 500);
        return rc;
    }
    rc = check_pair(&sess->callee, &sess->caller, -180);
    if (rc != 0) {
        destroy_sess(sess, 500);
        return rc;
    }

    /* Looks like everything is okay */
on_destroy:

    /* Destroy ICE stream transports first to let it de-allocate
     * TURN relay (otherwise there'll be timer/memory leak, unless
     * we wait for long time in the last poll_events() below).
     */
    if (sess->caller.ice) {
        pj_ice_strans_destroy(sess->caller.ice);
        sess->caller.ice = NULL;
    }

    if (sess->callee.ice) {
        pj_ice_strans_destroy(sess->callee.ice);
        sess->callee.ice = NULL;
    }

on_return:
    /* Wait.. */
    poll_events(stun_cfg, 200, PJ_FALSE);

    /* Now destroy everything */
    destroy_sess(sess, 500);

    /* Flush events */
    poll_events(stun_cfg, 100, PJ_FALSE);

    rc = check_pjlib_state(stun_cfg, &pjlib_state);
    if (rc != 0) {
        return rc;
    }

    return rc;
}

static void set_client_server_flag(unsigned server_flag,
                                   unsigned caller_flag,
                                   unsigned callee_flag,
                                   unsigned *res_server_flag,
                                   unsigned *res_caller_flag,
                                   unsigned *res_callee_flag)
{
    enum {
        RST_CLT_FLAG = CLIENT_IPV4+CLIENT_IPV6,
        RST_SRV_FLAG = SERVER_IPV4+SERVER_IPV6
    };

    *res_server_flag = (*res_server_flag & ~RST_SRV_FLAG) | server_flag;
    *res_caller_flag = (*res_caller_flag & ~RST_CLT_FLAG) | caller_flag;
    *res_callee_flag = (*res_callee_flag & ~RST_CLT_FLAG) | callee_flag;
}

static int perform_test(const char *title,
                        pj_stun_config *stun_cfg,
                        unsigned server_flag,
                        struct test_cfg *caller_cfg,
                        struct test_cfg *callee_cfg)
{
    struct sess_param test_param;
    int rc;
    int expected_caller_start_ice = caller_cfg->expected.start_status;
    int expected_callee_start_ice = callee_cfg->expected.start_status;

    set_client_server_flag(SERVER_IPV4, CLIENT_IPV4, CLIENT_IPV4,
                           &server_flag, &caller_cfg->client_flag, 
                           &callee_cfg->client_flag);


    pj_bzero(&test_param, sizeof(test_param));

    rc = perform_test2(title, stun_cfg, server_flag, caller_cfg,
                       callee_cfg, &test_param);

#if USE_IPV6
    if (enable_ipv6_test()) {

        /* Test for IPV6. */
        if (rc == PJ_SUCCESS) {
            pj_bzero(&test_param, sizeof(test_param));
            set_client_server_flag(SERVER_IPV6, CLIENT_IPV6, CLIENT_IPV6,
                                   &server_flag, &caller_cfg->client_flag,
                                   &callee_cfg->client_flag);

            rc = perform_test2(title, stun_cfg, server_flag, caller_cfg,
                               callee_cfg, &test_param);
        }

        /* Test for IPV4+IPV6. */
        if (rc == PJ_SUCCESS) {
            pj_bzero(&test_param, sizeof(test_param));
            set_client_server_flag(SERVER_IPV4+SERVER_IPV6,
                                   CLIENT_IPV4+CLIENT_IPV6,
                                   CLIENT_IPV4+CLIENT_IPV6,
                                   &server_flag,
                                   &caller_cfg->client_flag,
                                   &callee_cfg->client_flag);

            rc = perform_test2(title, stun_cfg, server_flag, caller_cfg,
                               callee_cfg, &test_param);
        }

        /* Test controller(IPV4) vs controlled(IPV6). */
        if (rc == PJ_SUCCESS) {
            pj_bzero(&test_param, sizeof(test_param));
            set_client_server_flag(SERVER_IPV4+SERVER_IPV6,
                                   CLIENT_IPV4,
                                   CLIENT_IPV6,
                                   &server_flag,
                                   &caller_cfg->client_flag,
                                   &callee_cfg->client_flag);
            caller_cfg->expected.start_status = PJ_ENOTFOUND;
            callee_cfg->expected.start_status = PJ_ENOTFOUND;

            rc = perform_test2(title, stun_cfg, server_flag, caller_cfg,
                               callee_cfg, &test_param);
        }
    }
#endif
    callee_cfg->expected.start_status = expected_callee_start_ice;
    caller_cfg->expected.start_status = expected_caller_start_ice;

    return rc;
}

#define ROLE1   PJ_ICE_SESS_ROLE_CONTROLLED
#define ROLE2   PJ_ICE_SESS_ROLE_CONTROLLING

int ice_test(void *p)
{
    unsigned test_id = (unsigned)(uintptr_t)p;
    app_sess_t app_sess;
    unsigned i;
    int rc;
    struct sess_cfg_t {
        const char      *title;
        unsigned         server_flag;
        struct test_cfg  ua1;
        struct test_cfg  ua2;
    } sess_cfg[ICE_TEST_ARRAY_COUNT] =
    {
        /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
        {
            "hosts candidates only",
            0x1FFF,
            {ROLE1, 1,      YES,    NO,     NO,     NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2, 1,      YES,    NO,     NO,     NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        },
        {
            "host and srflxes",
            0x1FFF,
            {ROLE1, 1,      YES,    YES,    NO,     NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2, 1,      YES,    YES,    NO,     NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        },
        {
            "host vs relay",
            0x1FFF,
            {ROLE1, 1,      YES,    NO,    NO,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2, 1,      NO,     NO,    YES,     NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        },
        {
            "relay vs host",
            0x1FFF,
            {ROLE1, 1,      NO,     NO,   YES,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2, 1,     YES,     NO,    NO,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        },
        {
            "relay vs relay",
            0x1FFF,
            {ROLE1, 1,      NO,     NO,   YES,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2, 1,      NO,     NO,   YES,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        },
        {
            "all candidates",
            0x1FFF,
            {ROLE1, 1,     YES,    YES,   YES,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2, 1,     YES,    YES,   YES,      NO,     0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        },
    };

    assert(test_id < ICE_TEST_START_ARRAY+PJ_ARRAY_SIZE(sess_cfg));

    rc = create_stun_config(&app_sess);
    if (rc != PJ_SUCCESS)
        return -7;

    /* Simple test first with host candidate */
    if (test_id==ICE_TEST_BASIC_HOST) {
        struct sess_cfg_t cfg =
        {
            "Basic with host candidates",
            0x0,
            /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
            {ROLE1,     1,      YES,     NO,        NO,     0,      0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2,     1,      YES,     NO,        NO,     0,      0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        };

        rc = perform_test(cfg.title, &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;

        cfg.ua1.comp_cnt = 2;
        cfg.ua2.comp_cnt = 2;
        rc = perform_test("Basic with host candidates, 2 components",
                          &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;
    }

    /* Simple test first with srflx candidate */
    if (test_id==ICE_TEST_BASIC_SRFLX) {
        struct sess_cfg_t cfg =
        {
            "Basic with srflx candidates",
            0xFFFF,
            /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
            {ROLE1,     1,      YES,    YES,        NO,     0,      0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2,     1,      YES,    YES,        NO,     0,      0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        };

        rc = perform_test(cfg.title, &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;

        cfg.ua1.comp_cnt = 2;
        cfg.ua2.comp_cnt = 2;

        rc = perform_test("Basic with srflx candidates, 2 components",
                          &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;
    }

    /* Simple test with relay candidate */
    if (test_id==ICE_TEST_BASIC_RELAY) {
        struct sess_cfg_t cfg =
        {
            "Basic with relay candidates",
            0xFFFF,
            /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
            {ROLE1,     1,       NO,     NO,      YES,      0,      0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
            {ROLE2,     1,       NO,     NO,      YES,      0,      0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
        };

        rc = perform_test(cfg.title, &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;

        cfg.ua1.comp_cnt = 2;
        cfg.ua2.comp_cnt = 2;

        rc = perform_test("Basic with relay candidates, 2 components",
                          &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;
    }

    /* Failure test with STUN resolution */
    if (test_id==ICE_TEST_STUN_RES_FAIL) {
        struct sess_cfg_t cfg =
        {
            "STUN resolution failure",
            0x0,
            /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
            {ROLE1,     2,       NO,    YES,        NO,     0,      0,      0,      0, {PJ_SUCCESS, PJNATH_ESTUNTIMEDOUT, -1}},
            {ROLE2,     2,       NO,    YES,        NO,     0,      0,      0,      0, {PJ_SUCCESS, PJNATH_ESTUNTIMEDOUT, -1}}
        };

        rc = perform_test(cfg.title, &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;

        cfg.ua1.client_flag |= DEL_ON_ERR;
        cfg.ua2.client_flag |= DEL_ON_ERR;

        rc = perform_test("STUN resolution failure with destroy on callback",
                          &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;
    }

    /* Failure test with TURN resolution */
    if (test_id==ICE_TEST_TURN_ALLOC_FAIL) {
        struct sess_cfg_t cfg =
        {
            "TURN allocation failure",
            0xFFFF,
            /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
            {ROLE1,     2,       NO,    NO,     YES, WRONG_TURN,    0,      0,      0, {PJ_SUCCESS, PJ_STATUS_FROM_STUN_CODE(401), -1}},
            {ROLE2,     2,       NO,    NO,     YES, WRONG_TURN,    0,      0,      0, {PJ_SUCCESS, PJ_STATUS_FROM_STUN_CODE(401), -1}}
        };

        rc = perform_test(cfg.title, &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;

        cfg.ua1.client_flag |= DEL_ON_ERR;
        cfg.ua2.client_flag |= DEL_ON_ERR;

        rc = perform_test("TURN allocation failure with destroy on callback",
                          &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;
    }


    /* STUN failure, testing TURN deallocation */
    if (test_id==ICE_TEST_STUN_FAIL_TURN_DEALLOC) {
        struct sess_cfg_t cfg =
        {
            "STUN failure, testing TURN deallocation",
            0xFFFF & (~(CREATE_STUN_SERVER)),
            /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
            {ROLE1,     1,       YES,    YES,   YES,    0,    0,            0,      0, {PJ_SUCCESS, PJNATH_ESTUNTIMEDOUT, -1}},
            {ROLE2,     1,       YES,    YES,   YES,    0,    0,            0,      0, {PJ_SUCCESS, PJNATH_ESTUNTIMEDOUT, -1}}
        };

        rc = perform_test(cfg.title, &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;

        cfg.ua1.client_flag |= DEL_ON_ERR;
        cfg.ua2.client_flag |= DEL_ON_ERR;

        rc = perform_test("STUN failure, testing TURN deallocation (cb)",
                          &app_sess.stun_cfg, cfg.server_flag,
                          &cfg.ua1, &cfg.ua2);
        if (rc != 0)
            goto on_return;
    }

    rc = 0;
    if (test_id >= ICE_TEST_START_ARRAY) {
        struct sess_cfg_t *cfg;
        unsigned delay[] = { 50, 2000 };
        unsigned d;

        i = test_id - ICE_TEST_START_ARRAY;
        cfg = &sess_cfg[i];

        PJ_LOG(3,(THIS_FILE, "  %s", cfg->title));

        /* For each test item, test with various answer delay */
        for (d=0; d<PJ_ARRAY_SIZE(delay); ++d) {
            struct role_t {
                pj_ice_sess_role        ua1;
                pj_ice_sess_role        ua2;
            } role[] =
            {
                { ROLE1, ROLE2},
                { ROLE2, ROLE1},
                { ROLE1, ROLE1},
                { ROLE2, ROLE2}
            };
            unsigned j;

            cfg->ua1.answer_delay = delay[d];
            cfg->ua2.answer_delay = delay[d];

            /* For each test item, test with role conflict scenarios */
            for (j=0; j<PJ_ARRAY_SIZE(role); ++j) {
                unsigned k1;

                cfg->ua1.role = role[j].ua1;
                cfg->ua2.role = role[j].ua2;

                /* For each test item, test with different number of components */
                for (k1=1; k1<=2; ++k1) {
                    unsigned k2;

                    cfg->ua1.comp_cnt = k1;

                    for (k2=1; k2<=2; ++k2) {
                        char title[120];

                        pj_ansi_snprintf(title, sizeof(title),
                                "%s/%s, %dms answer delay, %d vs %d components",
                                pj_ice_sess_role_name(role[j].ua1),
                                pj_ice_sess_role_name(role[j].ua2),
                                delay[d], k1, k2);

                        cfg->ua2.comp_cnt = k2;
                        rc = perform_test(title, &app_sess.stun_cfg, cfg->server_flag,
                                          &cfg->ua1, &cfg->ua2);
                        if (rc != 0)
                            goto on_return;
                    }
                }
            }
        }
    }

on_return:
    destroy_stun_config(&app_sess);
    return rc;
}

int ice_one_conc_test(pj_stun_config *stun_cfg, int err_quit)
{
    struct sess_cfg_t {
        const char      *title;
        unsigned         server_flag;
        struct test_cfg  ua1;
        struct test_cfg  ua2;
    } cfg =
    {
        "Concurrency test",
        0x1FFF,
        /*  Role    comp#   host?   stun?   turn?   flag?  ans_del snd_del des_del */
        {ROLE1, 1,      YES,     YES,       YES,    CLIENT_IPV4,    0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
        {ROLE2, 1,      YES,     YES,       YES,    CLIENT_IPV4,    0,      0,      0, {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
    };
    struct sess_param test_param;
    int rc;


    /* test a: destroy as soon as nego starts */
    cfg.title = "    ice test a: immediate destroy";
    pj_bzero(&test_param, sizeof(test_param));
    test_param.worker_cnt = PJ_HAS_THREADS ? 4 : 0;
    test_param.worker_timeout = 1000;
    test_param.destroy_after_create = PJ_TRUE;

    rc = perform_test2(cfg.title, stun_cfg, cfg.server_flag,
                       &cfg.ua1, &cfg.ua2, &test_param);
    if (rc != 0 && err_quit)
        return rc;

    /* test b: destroy as soon as one is done */
    cfg.title = "    ice test b: destroy after 1 success";
    test_param.destroy_after_create = PJ_FALSE;
    test_param.destroy_after_one_done = PJ_TRUE;

    rc = perform_test2(cfg.title, stun_cfg, cfg.server_flag,
                       &cfg.ua1, &cfg.ua2, &test_param);
    if (rc != 0 && err_quit)
        return rc;

    /* test c: normal */
    cfg.title = "    ice test c: normal flow";
    pj_bzero(&test_param, sizeof(test_param));
    test_param.worker_cnt = PJ_HAS_THREADS ? 4 : 0;
    test_param.worker_timeout = 1000;

    rc = perform_test2(cfg.title, stun_cfg, cfg.server_flag,
                       &cfg.ua1, &cfg.ua2, &test_param);
    if (rc != 0 && err_quit)
        return rc;

    return 0;
}

int ice_conc_test(void)
{
    const unsigned LOOP = 20;
    app_sess_t app_sess;
    unsigned i;
    int rc;

    rc = create_stun_config(&app_sess);
    if (rc != PJ_SUCCESS) {
        return -7;
    }

    for (i = 0; i < LOOP; i++) {
        PJ_LOG(3,(THIS_FILE, INDENT "Test %d of %d", i+1, LOOP));
        rc = ice_one_conc_test(&app_sess.stun_cfg, PJ_TRUE);
        if (rc)
            break;
    }

    /* Avoid compiler warning */
    goto on_return;

on_return:
    destroy_stun_config(&app_sess);

    return rc;
}

struct timer_data
{
    struct test_sess    *sess;
    unsigned             caller_last_cand_cnt[PJ_ICE_MAX_COMP];
    unsigned             callee_last_cand_cnt[PJ_ICE_MAX_COMP];
};


/* Timer callback to check & signal new candidates */
static void timer_new_cand(pj_timer_heap_t *th, pj_timer_entry *te)
{
    struct timer_data *data = (struct timer_data*)te->user_data;
    struct test_sess *sess = data->sess;
    struct ice_ept *caller = &sess->caller;
    struct ice_ept *callee = &sess->callee;
    pj_bool_t caller_last_cand, callee_last_cand;
    unsigned i, ncomp;
    pj_status_t rc;

    /* ICE transport may have been destroyed */
    if (!caller->ice || !callee->ice)
        return;

    caller_last_cand = caller->last_cand;
    callee_last_cand = callee->last_cand;
    //PJ_LOG(3,(THIS_FILE, INDENT "End-of-cand status: caller=%d callee=%d",
    //          caller_last_cand, callee_last_cand));

    ncomp = PJ_MIN(caller->cfg.comp_cnt, callee->cfg.comp_cnt);
    for (i = 0; i < ncomp; ++i) {
        pj_ice_sess_cand cand[PJ_ICE_ST_MAX_CAND];
        unsigned j, cnt;

        /* Check caller candidates */
        cnt = PJ_ICE_ST_MAX_CAND;
        rc = pj_ice_strans_enum_cands(caller->ice, i+1, &cnt, cand);
        if (rc != PJ_SUCCESS) {
            app_perror(INDENT "err: caller pj_ice_strans_enum_cands()", rc);
            continue;
        }

        if (cnt > data->caller_last_cand_cnt[i]) {
            unsigned new_cnt = cnt - data->caller_last_cand_cnt[i];

            /* Update remote with new candidates */
            rc = pj_ice_strans_update_check_list(callee->ice,
                                                 &caller->ufrag,
                                                 &caller->pass,
                                                 new_cnt, &cand[cnt - new_cnt],
                                                 caller_last_cand && (i==ncomp-1));
            if (rc != PJ_SUCCESS) {
                app_perror(INDENT "err: callee pj_ice_strans_update_check_list()", rc);
                continue;
            }

            data->caller_last_cand_cnt[i] = cnt;
            PJ_LOG(4,(THIS_FILE, INDENT "Updated callee with %d new candidates %s",
                      new_cnt, (caller_last_cand?"(last)":"")));

            for (j = 0; j < new_cnt; ++j) {
                pj_ice_sess_cand *c = &cand[cnt - new_cnt + j];
                char buf1[PJ_INET6_ADDRSTRLEN+10];
                char buf2[PJ_INET6_ADDRSTRLEN+10];
                PJ_LOG(4,(THIS_FILE, INDENT
                          "%d: comp=%d, type=%s, addr=%s, baseaddr=%s",
                          j+1, c->comp_id,
                          pj_ice_get_cand_type_name(c->type),
                          pj_sockaddr_print(&c->addr, buf1, sizeof(buf1), 3),
                          pj_sockaddr_print(&c->base_addr, buf2, sizeof(buf2), 3)
                          ));
            }
        }

        /* Check callee candidates */
        cnt = PJ_ICE_ST_MAX_CAND;
        rc = pj_ice_strans_enum_cands(callee->ice, i+1, &cnt, cand);
        if (rc != PJ_SUCCESS) {
            app_perror(INDENT "err: caller pj_ice_strans_enum_cands()", rc);
            continue;
        }

        if (cnt > data->callee_last_cand_cnt[i]) {
            unsigned new_cnt = cnt - data->callee_last_cand_cnt[i];

            /* Update remote with new candidates */
            rc = pj_ice_strans_update_check_list(caller->ice,
                                                 &callee->ufrag,
                                                 &callee->pass,
                                                 new_cnt, &cand[cnt - new_cnt],
                                                 callee_last_cand && (i==ncomp-1));
            if (rc != PJ_SUCCESS) {
                app_perror(INDENT "err: caller pj_ice_strans_update_check_list()", rc);
                continue;
            }

            data->callee_last_cand_cnt[i] = cnt;
            PJ_LOG(4,(THIS_FILE, INDENT "Updated caller with %d new candidates %s",
                      new_cnt, (callee_last_cand?"(last)":"")));

            for (j = 0; j < new_cnt; ++j) {
                pj_ice_sess_cand *c = &cand[cnt - new_cnt + j];
                char buf1[PJ_INET6_ADDRSTRLEN+10];
                char buf2[PJ_INET6_ADDRSTRLEN+10];
                PJ_LOG(4,(THIS_FILE, INDENT
                          "%d: comp=%d, type=%s, addr=%s, baseaddr=%s",
                          j+1, c->comp_id,
                          pj_ice_get_cand_type_name(c->type),
                          pj_sockaddr_print(&c->addr, buf1, sizeof(buf1), 3),
                          pj_sockaddr_print(&c->base_addr, buf2, sizeof(buf2), 3)
                          ));
            }
        }
    }

    if (!caller_last_cand || !callee_last_cand) {
        /* Reschedule until all candidates are gathered */
        pj_time_val timeout = {0, 10};
        pj_time_val_normalize(&timeout);
        pj_timer_heap_schedule(th, te, &timeout);
        //PJ_LOG(3,(THIS_FILE, INDENT "Rescheduled new candidate check"));
    }
}


static int perform_trickle_test(const char *title,
                                pj_stun_config *stun_cfg,
                                unsigned server_flag,
                                struct test_cfg *caller_cfg,
                                struct test_cfg *callee_cfg,
                                struct sess_param *test_param)
{
    pjlib_state pjlib_state;
    struct test_sess *sess;
    struct timer_data timer_data;
    pj_timer_entry te_new_cand;
    int rc;

    PJ_LOG(3,(THIS_FILE, "%s, %d vs %d components",
              title, caller_cfg->comp_cnt, callee_cfg->comp_cnt));

    capture_pjlib_state(stun_cfg, &pjlib_state);

    rc = create_sess(stun_cfg, server_flag, caller_cfg, callee_cfg,
                     test_param, &sess);
    if (rc != 0)
        return rc;

    /* Init ICE on caller */
    rc = pj_ice_strans_init_ice(sess->caller.ice, sess->caller.cfg.role,
                                &sess->caller.ufrag, &sess->caller.pass);
    if (rc != PJ_SUCCESS) {
        app_perror(INDENT "err: caller pj_ice_strans_init_ice()", rc);
        rc = -100;
        goto on_return;
    }

    /* Init ICE on callee */
    rc = pj_ice_strans_init_ice(sess->callee.ice, sess->callee.cfg.role,
                                &sess->callee.ufrag, &sess->callee.pass);
    if (rc != PJ_SUCCESS) {
        app_perror(INDENT "err: callee pj_ice_strans_init_ice()", rc);
        rc = -110;
        goto on_return;
    }

    /* Start ICE on callee */
    rc = start_ice(&sess->callee, &sess->caller);
    if (rc != PJ_SUCCESS) {
        int retval = (rc == sess->callee.cfg.expected.start_status)?0:-120;
        rc = retval;
        goto on_return;
    }

    /* Start ICE on caller */
    rc = start_ice(&sess->caller, &sess->callee);
    if (rc != PJ_SUCCESS) {
        int retval = (rc == sess->caller.cfg.expected.start_status)?0:-130;
        rc = retval;
        goto on_return;
    }

    /* Start polling new candidate */
    //if (!sess->caller.last_cand || !sess->callee.last_cand)
    {
        pj_time_val timeout = {0, 10};

        pj_bzero(&timer_data, sizeof(timer_data));
        timer_data.sess = sess;

        pj_time_val_normalize(&timeout);
        pj_timer_entry_init(&te_new_cand, 0, &timer_data, &timer_new_cand);
        pj_timer_heap_schedule(stun_cfg->timer_heap, &te_new_cand, &timeout);
    }

    WAIT_UNTIL(30000, ALL_DONE, rc);
    if (!ALL_DONE) {
        PJ_LOG(3,(THIS_FILE, INDENT "err: negotiation timed-out"));
        rc = -140;
        goto on_return;
    }

    if (rc != 0)
        goto on_return;

    if (sess->caller.result.nego_status != sess->caller.cfg.expected.nego_status) {
        app_perror(INDENT "err: caller negotiation failed", sess->caller.result.nego_status);
        rc = -150;
        goto on_return;
    }

    if (sess->callee.result.nego_status != sess->callee.cfg.expected.nego_status) {
        app_perror(INDENT "err: callee negotiation failed", sess->callee.result.nego_status);
        rc = -160;
        goto on_return;
    }

    /* Verify that both agents have agreed on the same pair */
    rc = check_pair(&sess->caller, &sess->callee, -170);
    if (rc != 0) {
        goto on_return;
    }
    rc = check_pair(&sess->callee, &sess->caller, -180);
    if (rc != 0) {
        goto on_return;
    }

    /* Looks like everything is okay */

    /* Destroy ICE stream transports first to let it de-allocate
     * TURN relay (otherwise there'll be timer/memory leak, unless
     * we wait for long time in the last poll_events() below).
     */
    if (sess->caller.ice) {
        pj_ice_strans_destroy(sess->caller.ice);
        sess->caller.ice = NULL;
    }

    if (sess->callee.ice) {
        pj_ice_strans_destroy(sess->callee.ice);
        sess->callee.ice = NULL;
    }

on_return:
    /* Wait.. */
    poll_events(stun_cfg, 200, PJ_FALSE);

    /* Now destroy everything */
    destroy_sess(sess, 500);

    /* Flush events */
    poll_events(stun_cfg, 100, PJ_FALSE);

    if (rc == 0)
        rc = check_pjlib_state(stun_cfg, &pjlib_state);

    return rc;
}


/* Simple trickle ICE test */
int trickle_ice_test(void)
{
    app_sess_t app_sess;
    struct sess_param test_param;
    unsigned i;
    int rc;

    struct sess_cfg_t {
        const char      *title;
        unsigned         server_flag;
        struct test_cfg  ua1;
        struct test_cfg  ua2;
    } cfg[] = {
    {
        "With host-only",
        0x1FFF,
        /*Role  comp# host? stun? turn? flag?        ans_del snd_del des_del */
        {ROLE1, 1,    YES,  NO,   NO,   CLIENT_IPV4, 0,      0,      0,      {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
        {ROLE2, 1,    YES,  NO,   NO,   CLIENT_IPV4, 0,      0,      0,      {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
    },
    {
        "With turn-only",
        0x1FFF,
        /*Role  comp# host? stun? turn? flag?        ans_del snd_del des_del */
        {ROLE1, 1,    NO,   NO,   YES,  CLIENT_IPV4, 0,      0,      0,      {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
        {ROLE2, 1,    NO,   NO,   YES,  CLIENT_IPV4, 0,      0,      0,      {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
    },
    {
        /* STUN candidates will be pruned */
        "With host+turn",
        0x1FFF,
        /*Role  comp# host? stun? turn? flag?        ans_del snd_del des_del */
        {ROLE1, 1,    YES,  YES,  YES,  CLIENT_IPV4, 0,      0,      0,      {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}},
        {ROLE2, 1,    YES,  YES,  YES,  CLIENT_IPV4, 0,      0,      0,      {PJ_SUCCESS, PJ_SUCCESS, PJ_SUCCESS}}
    }};

    PJ_LOG(3,(THIS_FILE, "Trickle ICE"));
    pj_log_push_indent();

    rc = create_stun_config(&app_sess);
    if (rc != PJ_SUCCESS) {
        pj_log_pop_indent();
        return -10;
    }

    for (i = 0; i < PJ_ARRAY_SIZE(cfg) && !rc; ++i) {
        unsigned c1, c2;
        cfg[i].ua1.trickle = PJ_ICE_SESS_TRICKLE_FULL;
        cfg[i].ua2.trickle = PJ_ICE_SESS_TRICKLE_FULL;
        for (c1 = 1; c1 <= 2 && !rc; ++c1) {
            for (c2 = 1; c2 <= 2 && !rc; ++c2) {
                pj_bzero(&test_param, sizeof(test_param));
                cfg[i].ua1.comp_cnt = c1;
                cfg[i].ua2.comp_cnt = c2;
                rc = perform_trickle_test(cfg[i].title,
                                          &app_sess.stun_cfg,
                                          cfg[i].server_flag,
                                          &cfg[i].ua1,
                                          &cfg[i].ua2,
                                          &test_param);
            }
        }
    }

    destroy_stun_config(&app_sess);
    pj_log_pop_indent();

    return rc;
}


/*****************************************************************************
 * Test for issue #4978: an agent must not fail ICE immediately when all of
 * its own connectivity checks complete without a valid pair. This happens
 * when the checks cannot even be sent (e.g. the remote candidate address is
 * unreachable from this host and the send fails with EPERM), while the remote
 * agent can still reach this agent and create a (peer-reflexive) valid pair
 * via incoming checks.
 *
 * These tests drive raw, transport-agnostic pj_ice_sess instances and route
 * their packets through an in-memory queue. Sends to a designated "bogon"
 * address fail synchronously, simulating EPERM.
 */
#define WVP_TP_ID       1
#define WVP_BOGON_IP    "192.168.1.162"
#define WVP_BOGON_PORT  49130

struct wvp_sess;

/* A queued packet pending delivery to a destination session. */
struct wvp_pkt
{
    PJ_DECL_LIST_MEMBER(struct wvp_pkt);
    struct wvp_sess *dst;
    unsigned         comp_id;
    unsigned         transport_id;
    pj_sockaddr      src_addr;
    int              src_len;
    pj_size_t        len;
    pj_uint8_t       data[800];
};

struct wvp_test
{
    pj_stun_config  *stun_cfg;
    pj_pool_t       *pool;
    struct wvp_pkt   txq;       /* List head of queued packets.         */
    pj_sockaddr      bogon;     /* "Unreachable" address (sends fail).  */
    pj_bool_t        shim_err;  /* Set if shim hit an unexpected packet.*/
    struct wvp_sess *caller;
    struct wvp_sess *callee;
};

struct wvp_sess
{
    struct wvp_test *test;
    pj_ice_sess     *ice;
    pj_sockaddr      addr;      /* This session's transport address.    */
    pj_str_t         ufrag;
    pj_str_t         pass;
    pj_bool_t        completed;
    pj_status_t      status;
};

static struct wvp_sess *wvp_find_dst(struct wvp_test *t,
                                     const pj_sockaddr_t *addr)
{
    if (t->caller && pj_sockaddr_cmp(addr, &t->caller->addr) == 0)
        return t->caller;
    if (t->callee && pj_sockaddr_cmp(addr, &t->callee->addr) == 0)
        return t->callee;
    return NULL;
}

static pj_status_t wvp_on_tx_pkt(pj_ice_sess *ice, unsigned comp_id,
                                 unsigned transport_id,
                                 const void *pkt, pj_size_t size,
                                 const pj_sockaddr_t *dst_addr,
                                 unsigned dst_addr_len)
{
    struct wvp_sess *src = (struct wvp_sess*) ice->user_data;
    struct wvp_test *t = src->test;
    struct wvp_sess *dst;
    struct wvp_pkt *p;

    PJ_UNUSED_ARG(dst_addr_len);

    /* Sends to the bogon address fail synchronously, as if the local route
     * to it is prohibited (EPERM).
     */
    if (pj_sockaddr_cmp(dst_addr, &t->bogon) == 0)
        return PJ_STATUS_FROM_OS(120); /* arbitrary non-success send error */

    /* An unknown destination or an oversized packet is not expected in this
     * controlled setup; flag it and fail the send so the test fails loudly
     * instead of silently masking the problem.
     */
    dst = wvp_find_dst(t, dst_addr);
    if (dst == NULL || size > sizeof(p->data)) {
        t->shim_err = PJ_TRUE;
        return PJ_EINVAL;
    }

    /* Enqueue a copy for delivery from the poll loop. */
    p = PJ_POOL_ZALLOC_T(t->pool, struct wvp_pkt);
    p->dst = dst;
    p->comp_id = comp_id;
    p->transport_id = transport_id;
    pj_sockaddr_cp(&p->src_addr, &src->addr);
    p->src_len = pj_sockaddr_get_len(&src->addr);
    p->len = size;
    pj_memcpy(p->data, pkt, size);
    pj_list_push_back(&t->txq, p);

    return PJ_SUCCESS;
}

static void wvp_on_ice_complete(pj_ice_sess *ice, pj_status_t status)
{
    struct wvp_sess *s = (struct wvp_sess*) ice->user_data;
    s->completed = PJ_TRUE;
    s->status = status;
}

static void wvp_on_rx_data(pj_ice_sess *ice, unsigned comp_id,
                           unsigned transport_id, void *pkt, pj_size_t size,
                           const pj_sockaddr_t *src_addr,
                           unsigned src_addr_len)
{
    PJ_UNUSED_ARG(ice); PJ_UNUSED_ARG(comp_id); PJ_UNUSED_ARG(transport_id);
    PJ_UNUSED_ARG(pkt); PJ_UNUSED_ARG(size);
    PJ_UNUSED_ARG(src_addr); PJ_UNUSED_ARG(src_addr_len);
}

/* Poll the timer heap and deliver queued packets for the given duration. */
static void wvp_poll(struct wvp_test *t, unsigned msec)
{
    pj_time_val stop, now;

    pj_gettimeofday(&stop);
    stop.msec += msec;
    pj_time_val_normalize(&stop);

    for (;;) {
        unsigned guard = 0;

        pj_timer_heap_poll(t->stun_cfg->timer_heap, NULL);

        while (!pj_list_empty(&t->txq) && ++guard < 1000) {
            struct wvp_pkt *p = t->txq.next;
            pj_list_erase(p);
            pj_ice_sess_on_rx_pkt(p->dst->ice, p->comp_id, p->transport_id,
                                  p->data, p->len, &p->src_addr, p->src_len);
        }

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, stop))
            break;
        pj_thread_sleep(1);
    }
}

/* Create a raw ICE session with a single host candidate. Pass
 * wait_pair_timeout == -2 to keep the default (do not override the option).
 */
static pj_status_t wvp_create_sess(struct wvp_test *t, struct wvp_sess *s,
                                   const char *name, pj_ice_sess_role role,
                                   pj_uint16_t port, int wait_pair_timeout)
{
    pj_ice_sess_cb cb;
    pj_ice_sess_options opt;
    pj_str_t loopback, fnd;
    unsigned cand_id;
    pj_status_t status;

    pj_bzero(&cb, sizeof(cb));
    cb.on_tx_pkt = &wvp_on_tx_pkt;
    cb.on_ice_complete = &wvp_on_ice_complete;
    cb.on_rx_data = &wvp_on_rx_data;

    s->test = t;
    s->completed = PJ_FALSE;
    s->status = PJ_EUNKNOWN;
    s->ufrag = pj_str((char*)(role==PJ_ICE_SESS_ROLE_CONTROLLING ?
                              "Lcaller0" : "Lcallee0"));
    s->pass  = pj_str((char*)"0123456789012345678901"); /* >=22 chars */

    loopback = pj_str((char*)"127.0.0.1");
    pj_sockaddr_init(pj_AF_INET(), &s->addr, &loopback, port);

    status = pj_ice_sess_create(t->stun_cfg, name, role, 1, &cb,
                                &s->ufrag, &s->pass, NULL, &s->ice);
    if (status != PJ_SUCCESS)
        return status;

    s->ice->user_data = s;

    if (wait_pair_timeout != -2) {
        pj_ice_sess_get_options(s->ice, &opt);
        opt.wait_valid_pair_timeout = wait_pair_timeout;
        pj_ice_sess_set_options(s->ice, &opt);
    }

    /* Add a single host candidate at this session's address. */
    fnd = pj_str((char*)"Hhost");
    status = pj_ice_sess_add_cand(s->ice, 1, WVP_TP_ID,
                                  PJ_ICE_CAND_TYPE_HOST, 65535, &fnd,
                                  &s->addr, &s->addr, &s->addr,
                                  pj_sockaddr_get_len(&s->addr), &cand_id);
    return status;
}

/* Build a remote host candidate at the given address. */
static void wvp_init_rcand(pj_ice_sess_cand *c, const pj_sockaddr *addr)
{
    pj_bzero(c, sizeof(*c));
    c->type = PJ_ICE_CAND_TYPE_HOST;
    c->comp_id = 1;
    c->transport_id = WVP_TP_ID;
    c->local_pref = 65535;
    c->foundation = pj_str((char*)"Hrhost");
    c->prio = 1862270975;       /* a valid host-candidate priority */
    pj_sockaddr_cp(&c->addr, addr);
    pj_sockaddr_cp(&c->base_addr, addr);
}

int ice_wait_valid_pair_test(void)
{
    app_sess_t app_sess;
    pj_str_t bogon_ip;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE wait-valid-pair (#4978)"));
    pj_log_push_indent();

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return -10;
    }
    bogon_ip = pj_str((char*)WVP_BOGON_IP);

    /* --- Sub-test 1: recovery via incoming check ---
     * Callee's own checks (to the bogon) all fail to send, but the caller can
     * reach the callee, so the callee should form a peer-reflexive valid pair
     * and complete successfully instead of failing immediately.
     */
    {
        struct wvp_test t;
        struct wvp_sess caller, callee;
        pj_ice_sess_cand rcand;
        unsigned i;

        PJ_LOG(3,(THIS_FILE, INDENT "recovery: callee's checks fail to send "
                  "but caller reaches callee"));

        pj_bzero(&t, sizeof(t));
        pj_bzero(&caller, sizeof(caller));
        pj_bzero(&callee, sizeof(callee));
        t.stun_cfg = &app_sess.stun_cfg;
        t.pool = app_sess.pool;
        pj_list_init(&t.txq);
        pj_sockaddr_init(pj_AF_INET(), &t.bogon, &bogon_ip, WVP_BOGON_PORT);
        t.caller = &caller;
        t.callee = &callee;

        if ((rc=wvp_create_sess(&t, &caller, "wvpUA1",
                                PJ_ICE_SESS_ROLE_CONTROLLING, 34101, -2))) {
            rc = -20; goto s1_done;
        }
        if ((rc=wvp_create_sess(&t, &callee, "wvpUA2",
                                PJ_ICE_SESS_ROLE_CONTROLLED, 34102, -2))) {
            rc = -21; goto s1_done;
        }

        /* Caller's remote candidate is the callee's real (reachable) addr. */
        wvp_init_rcand(&rcand, &callee.addr);
        if (pj_ice_sess_create_check_list(caller.ice, &callee.ufrag,
                                          &callee.pass, 1, &rcand)) {
            rc = -22; goto s1_done;
        }
        /* Callee's remote candidate is the unreachable bogon. */
        wvp_init_rcand(&rcand, &t.bogon);
        if (pj_ice_sess_create_check_list(callee.ice, &caller.ufrag,
                                          &caller.pass, 1, &rcand)) {
            rc = -23; goto s1_done;
        }

        pj_ice_sess_start_check(caller.ice);
        pj_ice_sess_start_check(callee.ice);

        for (i=0; i<80 && !(caller.completed && callee.completed); ++i)
            wvp_poll(&t, 100);

        if (!callee.completed) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: callee did not complete"));
            rc = -25; goto s1_done;
        }
        if (callee.status != PJ_SUCCESS) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: callee failed to recover, "
                      "status=%d", callee.status));
            rc = -26; goto s1_done;
        }
        /* The controlling side must complete successfully too. */
        if (!caller.completed || caller.status != PJ_SUCCESS) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: caller did not complete "
                      "successfully, completed=%d status=%d",
                      caller.completed, caller.status));
            rc = -27; goto s1_done;
        }
        if (t.shim_err) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: transport shim saw an "
                      "unexpected packet"));
            rc = -28; goto s1_done;
        }
        PJ_LOG(3,(THIS_FILE, INDENT "ok: callee recovered via incoming check"));

    s1_done:
        if (caller.ice) pj_ice_sess_destroy(caller.ice);
        if (callee.ice) pj_ice_sess_destroy(callee.ice);
        pj_list_init(&t.txq);
        if (rc) goto on_return;
    }

    /* --- Sub-test 2: bounded failure on timeout ---
     * Callee's checks fail to send and nobody reaches it. It must not fail
     * immediately (grace timer), but must eventually fail after the timeout.
     */
    {
        struct wvp_test t;
        struct wvp_sess callee;
        pj_ice_sess_cand rcand;
        unsigned i;

        PJ_LOG(3,(THIS_FILE, INDENT "timeout: no peer, fail after grace "
                  "period (500ms)"));

        pj_bzero(&t, sizeof(t));
        pj_bzero(&callee, sizeof(callee));
        t.stun_cfg = &app_sess.stun_cfg;
        t.pool = app_sess.pool;
        pj_list_init(&t.txq);
        pj_sockaddr_init(pj_AF_INET(), &t.bogon, &bogon_ip, WVP_BOGON_PORT);
        t.callee = &callee;

        if ((rc=wvp_create_sess(&t, &callee, "wvpUA3",
                                PJ_ICE_SESS_ROLE_CONTROLLED, 34103, 500))) {
            rc = -30; goto s2_done;
        }
        wvp_init_rcand(&rcand, &t.bogon);
        if (pj_ice_sess_create_check_list(callee.ice, &callee.ufrag,
                                          &callee.pass, 1, &rcand)) {
            rc = -31; goto s2_done;
        }

        pj_ice_sess_start_check(callee.ice);

        /* Within the grace period the agent must NOT have failed yet. */
        wvp_poll(&t, 200);
        if (callee.completed) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: failed during grace period "
                      "(status=%d)", callee.status));
            rc = -32; goto s2_done;
        }

        /* After the grace period it must fail. */
        for (i=0; i<10 && !callee.completed; ++i)
            wvp_poll(&t, 100);
        if (!callee.completed) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: did not fail after grace"));
            rc = -33; goto s2_done;
        }
        if (callee.status == PJ_SUCCESS) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: unexpected success"));
            rc = -34; goto s2_done;
        }
        if (t.shim_err) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: transport shim saw an "
                      "unexpected packet"));
            rc = -35; goto s2_done;
        }
        PJ_LOG(3,(THIS_FILE, INDENT "ok: deferred then failed on timeout"));

    s2_done:
        if (callee.ice) pj_ice_sess_destroy(callee.ice);
        pj_list_init(&t.txq);
        if (rc) goto on_return;
    }

    /* --- Sub-test 3: disabled grace (-1) restores immediate failure --- */
    {
        struct wvp_test t;
        struct wvp_sess callee;
        pj_ice_sess_cand rcand;
        unsigned i;

        PJ_LOG(3,(THIS_FILE, INDENT "disabled: timeout=-1 fails immediately"));

        pj_bzero(&t, sizeof(t));
        pj_bzero(&callee, sizeof(callee));
        t.stun_cfg = &app_sess.stun_cfg;
        t.pool = app_sess.pool;
        pj_list_init(&t.txq);
        pj_sockaddr_init(pj_AF_INET(), &t.bogon, &bogon_ip, WVP_BOGON_PORT);
        t.callee = &callee;

        if ((rc=wvp_create_sess(&t, &callee, "wvpUA4",
                                PJ_ICE_SESS_ROLE_CONTROLLED, 34104, -1))) {
            rc = -40; goto s3_done;
        }
        wvp_init_rcand(&rcand, &t.bogon);
        if (pj_ice_sess_create_check_list(callee.ice, &callee.ufrag,
                                          &callee.pass, 1, &rcand)) {
            rc = -41; goto s3_done;
        }

        pj_ice_sess_start_check(callee.ice);

        /* Should fail almost immediately (well within the 500ms that would
         * apply if the grace timer were active).
         */
        for (i=0; i<5 && !callee.completed; ++i)
            wvp_poll(&t, 20);
        if (!callee.completed) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: did not fail immediately"));
            rc = -42; goto s3_done;
        }
        if (callee.status == PJ_SUCCESS) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: unexpected success"));
            rc = -43; goto s3_done;
        }
        if (t.shim_err) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: transport shim saw an "
                      "unexpected packet"));
            rc = -44; goto s3_done;
        }
        PJ_LOG(3,(THIS_FILE, INDENT "ok: failed immediately when disabled"));

    s3_done:
        if (callee.ice) pj_ice_sess_destroy(callee.ice);
        pj_list_init(&t.txq);
        if (rc) goto on_return;
    }

on_return:
    destroy_stun_config(&app_sess);
    pj_log_pop_indent();

    return rc;
}

/*****************************************************************************
 * The remote agent chooses the XOR-MAPPED-ADDRESS of its responses. When
 * every check succeeds the valid list is full, and a response to the
 * nominated check with a new mapped address adds a peer-reflexive pair that
 * no longer fits in the valid list.
 */
#define VFULL_LCAND     2
#define VFULL_RCAND     16

struct vfull_pkt
{
    PJ_DECL_LIST_MEMBER(struct vfull_pkt);
    pj_ice_sess     *dst;
    unsigned         comp_id;
    unsigned         transport_id;
    pj_sockaddr      src_addr;
    pj_size_t        len;
    pj_uint8_t       data[800];
};

struct vfull_test
{
    pj_pool_t       *pool;
    pj_ice_sess     *victim;
    pj_ice_sess     *peer;
    pj_sockaddr      laddr[VFULL_LCAND];
    pj_sockaddr      raddr[VFULL_RCAND];
    pj_sockaddr      fake[8];
    unsigned         fake_tp[8];
    unsigned         fake_cnt;
    pj_uint8_t       tsx_id[PJ_ICE_MAX_CHECKS*2][12];
    unsigned         tsx_dst[PJ_ICE_MAX_CHECKS*2];
    unsigned         tsx_cnt;
    pj_bool_t        completed;
    pj_bool_t        shim_err;
    struct vfull_pkt txq;
    /* Delivered packets, reused: the test exchanges a few thousand */
    struct vfull_pkt freeq;
    pj_pool_t       *scratch;
};

static void vfull_queue(struct vfull_test *t, pj_ice_sess *dst,
                        unsigned comp_id, unsigned tp_id,
                        const pj_sockaddr *src, const void *pkt,
                        pj_size_t size)
{
    struct vfull_pkt *p;

    if (size > sizeof(p->data)) {
        t->shim_err = PJ_TRUE;
        return;
    }
    if (!pj_list_empty(&t->freeq)) {
        p = t->freeq.next;
        pj_list_erase(p);
        pj_bzero(p, sizeof(*p));
    } else {
        p = PJ_POOL_ZALLOC_T(t->pool, struct vfull_pkt);
    }
    p->dst = dst;
    p->comp_id = comp_id;
    p->transport_id = tp_id;
    pj_sockaddr_cp(&p->src_addr, src);
    p->len = size;
    pj_memcpy(p->data, pkt, size);
    pj_list_push_back(&t->txq, p);
}

static pj_bool_t vfull_is_nomination(struct vfull_test *t, const void *pkt,
                                     pj_size_t size)
{
    pj_stun_msg *msg;
    pj_bool_t nominated = PJ_FALSE;

    if (pj_stun_msg_decode(t->scratch, (const pj_uint8_t*)pkt, size,
                           PJ_STUN_IS_DATAGRAM, &msg, NULL,
                           NULL) == PJ_SUCCESS)
    {
        nominated = PJ_STUN_IS_REQUEST(msg->hdr.type) &&
                    pj_stun_msg_find_attr(msg, PJ_STUN_ATTR_USE_CANDIDATE,
                                          0) != NULL;
    }
    pj_pool_reset(t->scratch);
    return nominated;
}

static pj_status_t vfull_on_tx_pkt(pj_ice_sess *ice, unsigned comp_id,
                                   unsigned transport_id,
                                   const void *pkt, pj_size_t size,
                                   const pj_sockaddr_t *dst_addr,
                                   unsigned dst_addr_len)
{
    struct vfull_test *t = (struct vfull_test*) ice->user_data;
    unsigned i;

    PJ_UNUSED_ARG(dst_addr_len);

    if (ice == t->victim) {
        const pj_sockaddr *src;

        if (transport_id < 1 || transport_id > VFULL_LCAND) {
            t->shim_err = PJ_TRUE;
            return PJ_EINVAL;
        }
        src = &t->laddr[transport_id-1];

        /* Answer the nominated check with a new mapped address */
        if (vfull_is_nomination(t, pkt, size) &&
            t->fake_cnt < PJ_ARRAY_SIZE(t->fake))
        {
            pj_str_t ip = pj_str((char*)"10.0.0.1");
            pj_sockaddr_init(pj_AF_INET(), &t->fake[t->fake_cnt], &ip,
                             (pj_uint16_t)(40000 + t->fake_cnt));
            t->fake_tp[t->fake_cnt] = transport_id;
            src = &t->fake[t->fake_cnt++];
        }

        for (i=0; i<VFULL_RCAND; ++i) {
            if (pj_sockaddr_cmp(dst_addr, &t->raddr[i]) == 0) {
                unsigned j;

                /* Remember where the request went, to answer from there */
                for (j=0; size >= 20 && j<t->tsx_cnt; ++j) {
                    if (pj_memcmp(t->tsx_id[j], (const pj_uint8_t*)pkt + 8,
                                  12) == 0)
                    {
                        break;
                    }
                }
                if (size >= 20 && j == t->tsx_cnt &&
                    t->tsx_cnt < PJ_ARRAY_SIZE(t->tsx_id))
                {
                    pj_memcpy(t->tsx_id[t->tsx_cnt],
                              (const pj_uint8_t*)pkt + 8, 12);
                    t->tsx_dst[t->tsx_cnt++] = i;
                }
                vfull_queue(t, t->peer, comp_id, 1, src, pkt, size);
                return PJ_SUCCESS;
            }
        }
    } else {
        const pj_sockaddr *src = &t->raddr[0];

        for (i=0; size >= 20 && i<t->tsx_cnt; ++i) {
            if (pj_memcmp(t->tsx_id[i], (const pj_uint8_t*)pkt + 8,
                          12) == 0)
            {
                src = &t->raddr[t->tsx_dst[i]];
                break;
            }
        }

        for (i=0; i<VFULL_LCAND; ++i) {
            if (pj_sockaddr_cmp(dst_addr, &t->laddr[i]) == 0) {
                vfull_queue(t, t->victim, comp_id, i+1, src, pkt, size);
                return PJ_SUCCESS;
            }
        }
        for (i=0; i<t->fake_cnt; ++i) {
            if (pj_sockaddr_cmp(dst_addr, &t->fake[i]) == 0) {
                vfull_queue(t, t->victim, comp_id, t->fake_tp[i], src,
                            pkt, size);
                return PJ_SUCCESS;
            }
        }
    }

    t->shim_err = PJ_TRUE;
    return PJ_EINVAL;
}

static void vfull_on_ice_complete(pj_ice_sess *ice, pj_status_t status)
{
    struct vfull_test *t = (struct vfull_test*) ice->user_data;
    PJ_UNUSED_ARG(status);
    if (ice == t->victim)
        t->completed = PJ_TRUE;
}

static void vfull_poll(struct vfull_test *t, pj_stun_config *stun_cfg,
                       unsigned msec)
{
    pj_time_val stop, now;

    pj_gettimeofday(&stop);
    stop.msec += msec;
    pj_time_val_normalize(&stop);

    for (;;) {
        struct vfull_pkt *p, *next;
        pj_bool_t hold = PJ_FALSE;
        unsigned i;

        pj_timer_heap_poll(stun_cfg->timer_heap, NULL);

        /* The peer holds its responses until every check has been sent,
         * so that all of them succeed before nomination starts.
         */
        for (i=0; i<t->victim->clist.count; ++i) {
            if (t->victim->clist.checks[i].state <
                PJ_ICE_SESS_CHECK_STATE_IN_PROGRESS)
            {
                hold = PJ_TRUE;
                break;
            }
        }

        for (p=t->txq.next; p!=&t->txq; p=next) {
            next = p->next;
            if (hold && p->dst == t->victim)
                continue;
            pj_list_erase(p);
            pj_ice_sess_on_rx_pkt(p->dst, p->comp_id, p->transport_id,
                                  p->data, p->len, &p->src_addr,
                                  pj_sockaddr_get_len(&p->src_addr));
            pj_list_push_back(&t->freeq, p);
        }

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, stop))
            break;
        pj_thread_sleep(1);
    }
}

int ice_valid_list_full_test(void)
{
    app_sess_t app_sess;
    struct vfull_test t;
    pj_ice_sess_cb cb;
    pj_ice_sess_options opt;
    pj_ice_sess_cand rcand[VFULL_LCAND > VFULL_RCAND ?
                           VFULL_LCAND : VFULL_RCAND];
    pj_str_t vufrag, vpass, pufrag, ppass, ip, fnd;
    unsigned i, cand_id;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE valid list full"));
    pj_log_push_indent();

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return -10;
    }

    pj_bzero(&t, sizeof(t));
    t.pool = app_sess.pool;
    pj_list_init(&t.txq);
    pj_list_init(&t.freeq);
    t.scratch = pj_pool_create(&app_sess.cp.factory, "vfull", 1024, 1024,
                               NULL);
    if (t.scratch == NULL) {
        rc = -11; goto on_return;
    }

    pj_bzero(&cb, sizeof(cb));
    cb.on_tx_pkt = &vfull_on_tx_pkt;
    cb.on_ice_complete = &vfull_on_ice_complete;
    cb.on_rx_data = &wvp_on_rx_data;

    vufrag = pj_str((char*)"vfullUA1");
    pufrag = pj_str((char*)"vfullUA2");
    vpass = ppass = pj_str((char*)"0123456789012345678901");
    ip = pj_str((char*)"127.0.0.1");

    status = pj_ice_sess_create(&app_sess.stun_cfg, "vfullUA1",
                                PJ_ICE_SESS_ROLE_CONTROLLING, 1, &cb,
                                &vufrag, &vpass, NULL, &t.victim);
    if (status != PJ_SUCCESS) {
        rc = -20; goto on_return;
    }
    t.victim->user_data = &t;

    /* Regular nomination, as used against an ICE lite peer */
    pj_ice_sess_get_options(t.victim, &opt);
    opt.aggressive = PJ_FALSE;
    pj_ice_sess_set_options(t.victim, &opt);

    status = pj_ice_sess_create(&app_sess.stun_cfg, "vfullUA2",
                                PJ_ICE_SESS_ROLE_CONTROLLED, 1, &cb,
                                &pufrag, &ppass, NULL, &t.peer);
    if (status != PJ_SUCCESS) {
        rc = -21; goto on_return;
    }
    t.peer->user_data = &t;

    fnd = pj_str((char*)"Hhost");
    for (i=0; i<VFULL_LCAND; ++i) {
        pj_sockaddr_init(pj_AF_INET(), &t.laddr[i], &ip,
                         (pj_uint16_t)(34201 + i));
        status = pj_ice_sess_add_cand(t.victim, 1, i+1,
                                      PJ_ICE_CAND_TYPE_HOST,
                                      (pj_uint16_t)(65535 - i), &fnd,
                                      &t.laddr[i], &t.laddr[i], &t.laddr[i],
                                      pj_sockaddr_get_len(&t.laddr[i]),
                                      &cand_id);
        if (status != PJ_SUCCESS) {
            rc = -22; goto on_return;
        }
    }
    for (i=0; i<VFULL_RCAND; ++i) {
        pj_sockaddr_init(pj_AF_INET(), &t.raddr[i], &ip,
                         (pj_uint16_t)(34301 + i));
        status = pj_ice_sess_add_cand(t.peer, 1, 1,
                                      PJ_ICE_CAND_TYPE_HOST,
                                      (pj_uint16_t)(65535 - i), &fnd,
                                      &t.raddr[i], &t.raddr[i], &t.raddr[i],
                                      pj_sockaddr_get_len(&t.raddr[i]),
                                      &cand_id);
        if (status != PJ_SUCCESS) {
            rc = -23; goto on_return;
        }
        rcand[i] = t.peer->lcand[cand_id];
    }

    if (pj_ice_sess_create_check_list(t.victim, &pufrag, &ppass,
                                      VFULL_RCAND, rcand))
    {
        rc = -24; goto on_return;
    }
    for (i=0; i<VFULL_LCAND; ++i)
        rcand[i] = t.victim->lcand[i];
    if (pj_ice_sess_create_check_list(t.peer, &vufrag, &vpass,
                                      VFULL_LCAND, rcand))
    {
        rc = -25; goto on_return;
    }

    if (t.victim->clist.count != PJ_ICE_MAX_CHECKS) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: expecting %d checks, got %d",
                  PJ_ICE_MAX_CHECKS, t.victim->clist.count));
        rc = -26; goto on_return;
    }

    pj_ice_sess_start_check(t.victim);

    for (i=0; i<50 && !t.completed; ++i)
        vfull_poll(&t, &app_sess.stun_cfg, 100);

    if (t.victim->valid_list.count > PJ_ICE_MAX_CHECKS) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: valid list overflow, count=%d",
                  t.victim->valid_list.count));
        rc = -27; goto on_return;
    }
    if (t.fake_cnt == 0) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: nominated check not sent"));
        rc = -28; goto on_return;
    }
    if (t.shim_err) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: transport shim saw an "
                  "unexpected packet"));
        rc = -29; goto on_return;
    }

on_return:
    if (t.victim) pj_ice_sess_destroy(t.victim);
    if (t.peer) pj_ice_sess_destroy(t.peer);
    pj_list_init(&t.txq);
    if (t.scratch) pj_pool_release(t.scratch);
    destroy_stun_config(&app_sess);
    pj_log_pop_indent();

    return rc;
}


/*****************************************************************************
 * Regular nomination with two host candidates sharing one transport.
 * Scenario 0: the pair of the higher priority host candidate gets no
 * response, so only the other pair succeeds. Only that pair may be sent
 * with USE-CANDIDATE, and ICE must complete with it.
 * Scenario 1: nomination starts at the first valid pair and the nominated
 * check gets no response. ICE must fail even though the other pair is
 * never checked. If a slow runner sends the other pair before nomination
 * starts, the run is inconclusive and is repeated.
 * With a short nomination window enabled, leave one check outstanding.
 * Only a direct pair with no better check pending may be nominated early.
 */
enum stnom_scenario
{
    STNOM_SHARED,
    STNOM_LOST_NOMINATION,
    STNOM_DIRECT,
    STNOM_DIRECT_PRFLX,
    STNOM_BETTER_PENDING,
    STNOM_LOCAL_RELAY,
    STNOM_REMOTE_RELAY,
    STNOM_RELAY_PRFLX,
    STNOM_REMOTE_PRFLX,
    STNOM_LATE_PRFLX,
    STNOM_COUNT
};

struct stnom_test
{
    pj_pool_t       *pool;
    pj_pool_t       *scratch;
    pj_ice_sess     *victim;
    pj_ice_sess     *peer;
    pj_sockaddr      laddr[2];
    pj_sockaddr      raddr;
    pj_sockaddr      srflx;
    pj_bool_t        answer_srflx;
    unsigned         drop_lcand;
    pj_bool_t        drop_nom;
    unsigned         nom_cnt;
    unsigned         wrong_nom_cnt;
    unsigned         unchecked_cnt;
    pj_bool_t        raced;
    pj_bool_t        completed;
    pj_status_t      ice_status;
    pj_bool_t        shim_err;
    struct vfull_pkt txq;
    struct vfull_pkt freeq;
};

static void stnom_queue(struct stnom_test *t, pj_ice_sess *dst,
                        const pj_sockaddr *src, const void *pkt,
                        pj_size_t size)
{
    struct vfull_pkt *p;

    if (size > sizeof(p->data)) {
        t->shim_err = PJ_TRUE;
        return;
    }
    if (!pj_list_empty(&t->freeq)) {
        p = t->freeq.next;
        pj_list_erase(p);
        pj_bzero(p, sizeof(*p));
    } else {
        p = PJ_POOL_ZALLOC_T(t->pool, struct vfull_pkt);
    }
    p->dst = dst;
    p->comp_id = 1;
    p->transport_id = 1;
    pj_sockaddr_cp(&p->src_addr, src);
    p->len = size;
    pj_memcpy(p->data, pkt, size);
    pj_list_push_back(&t->txq, p);
}

static pj_status_t stnom_on_tx_pkt(pj_ice_sess *ice, unsigned comp_id,
                                   unsigned transport_id,
                                   const void *pkt, pj_size_t size,
                                   const pj_sockaddr_t *dst_addr,
                                   unsigned dst_addr_len)
{
    struct stnom_test *t = (struct stnom_test*) ice->user_data;
    unsigned i;

    PJ_UNUSED_ARG(comp_id);
    PJ_UNUSED_ARG(dst_addr_len);

    if (transport_id != 1 || size < 20) {
        t->shim_err = PJ_TRUE;
        return PJ_EINVAL;
    }

    if (ice == t->peer) {
        /* In the late case only the first response comes from the
         * advertised address. The peer's own check uses a new source.
         */
        const pj_sockaddr *src = t->answer_srflx ? &t->srflx : &t->raddr;
        stnom_queue(t, t->victim, src, pkt, size);
        t->answer_srflx = PJ_FALSE;
        return PJ_SUCCESS;
    }

    if (t->srflx.addr.sa_family &&
        pj_sockaddr_cmp(dst_addr, &t->srflx) == 0)
    {
        if (!t->answer_srflx)
            return PJ_SUCCESS;
    } else if (pj_sockaddr_cmp(dst_addr, &t->raddr) != 0) {
        t->shim_err = PJ_TRUE;
        return PJ_EINVAL;
    }

    /* Find the check sending this request, if any */
    for (i=0; i<ice->clist.count; ++i) {
        pj_ice_sess_check *c = &ice->clist.checks[i];
        if (c->tdata && pj_memcmp(c->tdata->msg->hdr.tsx_id,
                                  (const pj_uint8_t*)pkt + 8, 12) == 0)
        {
            pj_bool_t nom = PJ_FALSE;
            pj_stun_msg *msg;

            if (pj_stun_msg_decode(t->scratch, (const pj_uint8_t*)pkt, size,
                                   PJ_STUN_IS_DATAGRAM, &msg, NULL,
                                   NULL) == PJ_SUCCESS)
            {
                nom = pj_stun_msg_find_attr(msg, PJ_STUN_ATTR_USE_CANDIDATE,
                                            0) != NULL;
            }
            pj_pool_reset(t->scratch);

            if (nom) {
                ++t->nom_cnt;
                if (c->lcand == &ice->lcand[t->drop_lcand])
                    ++t->wrong_nom_cnt;
                if (t->drop_nom)
                    return PJ_SUCCESS;
            }
            if (c->lcand == &ice->lcand[t->drop_lcand]) {
                if (t->nom_cnt == 0)
                    t->raced = PJ_TRUE;
                return PJ_SUCCESS;
            }
            break;
        }
    }

    /* Sending from address 0 on base 1 yields a local PRFLX. */
    stnom_queue(t, t->peer, &t->laddr[0], pkt, size);
    return PJ_SUCCESS;
}

static void stnom_on_ice_complete(pj_ice_sess *ice, pj_status_t status)
{
    struct stnom_test *t = (struct stnom_test*) ice->user_data;
    unsigned i;

    if (ice != t->victim)
        return;

    t->completed = PJ_TRUE;
    t->ice_status = status;
    for (i=0; i<ice->clist.count; ++i) {
        if (ice->clist.checks[i].state < PJ_ICE_SESS_CHECK_STATE_IN_PROGRESS)
            ++t->unchecked_cnt;
    }
}

static void stnom_poll(struct stnom_test *t, pj_stun_config *stun_cfg,
                       unsigned msec)
{
    pj_time_val stop, now;

    pj_gettimeofday(&stop);
    stop.msec += msec;
    pj_time_val_normalize(&stop);

    do {
        struct vfull_pkt *p;

        pj_timer_heap_poll(stun_cfg->timer_heap, NULL);

        while (!pj_list_empty(&t->txq)) {
            p = t->txq.next;
            pj_list_erase(p);
            pj_ice_sess_on_rx_pkt(p->dst, p->comp_id, p->transport_id,
                                  p->data, p->len, &p->src_addr,
                                  pj_sockaddr_get_len(&p->src_addr));
            pj_list_push_back(&t->freeq, p);
        }

        pj_thread_sleep(1);
        pj_gettimeofday(&now);
    } while (!t->completed && PJ_TIME_VAL_LT(now, stop));
}

static int stnom_run(unsigned scenario)
{
    app_sess_t app_sess;
    struct stnom_test t;
    pj_ice_sess_cb cb;
    pj_ice_sess_options opt;
    pj_ice_sess_cand rcand[2];
    const pj_ice_sess_check *best;
    pj_ice_cand_type local_type[2] = { PJ_ICE_CAND_TYPE_HOST,
                                       PJ_ICE_CAND_TYPE_HOST };
    pj_ice_cand_type remote_type = PJ_ICE_CAND_TYPE_HOST;
    pj_str_t vufrag, vpass, pufrag, ppass, ip, fnd;
    unsigned i, cand_id;
    pj_status_t status;
    int rc = 0;

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS)
        return -10;

    pj_bzero(&t, sizeof(t));
    t.pool = app_sess.pool;
    pj_list_init(&t.txq);
    pj_list_init(&t.freeq);
    t.scratch = pj_pool_create(&app_sess.cp.factory, "stnom", 1024, 1024,
                               NULL);
    if (t.scratch == NULL) {
        rc = -11; goto on_return;
    }

    if (scenario >= STNOM_DIRECT) {
        /* Keep both the ordinary window and the unanswered transaction
         * well beyond the observation period, independent of STUN RTO.
         */
        app_sess.stun_cfg.rto_msec = 30000;
        t.drop_lcand = (scenario == STNOM_BETTER_PENDING ||
                        scenario == STNOM_DIRECT_PRFLX ||
                        scenario == STNOM_RELAY_PRFLX) ? 0 : 1;
        if (scenario == STNOM_LOCAL_RELAY || scenario == STNOM_RELAY_PRFLX)
            local_type[0] = local_type[1] = PJ_ICE_CAND_TYPE_RELAYED;
        else if (scenario == STNOM_DIRECT_PRFLX) {
            /* A silent relay sharing only the transport is unrelated. */
            local_type[0] = PJ_ICE_CAND_TYPE_RELAYED;
        }
        if (scenario == STNOM_REMOTE_RELAY)
            remote_type = PJ_ICE_CAND_TYPE_RELAYED;
    } else if (scenario == STNOM_LOST_NOMINATION) {
        /* Shorten the nominated check timeout */
        app_sess.stun_cfg.rto_msec = 20;
        t.drop_nom = PJ_TRUE;
        t.drop_lcand = 1;
    } else {
        t.drop_lcand = 0;
    }

    pj_bzero(&cb, sizeof(cb));
    cb.on_tx_pkt = &stnom_on_tx_pkt;
    cb.on_ice_complete = &stnom_on_ice_complete;
    cb.on_rx_data = &wvp_on_rx_data;

    vufrag = pj_str((char*)"stnomUA1");
    pufrag = pj_str((char*)"stnomUA2");
    vpass = ppass = pj_str((char*)"0123456789012345678901");
    ip = pj_str((char*)"127.0.0.1");

    status = pj_ice_sess_create(&app_sess.stun_cfg, "stnomUA1",
                                PJ_ICE_SESS_ROLE_CONTROLLING, 1, &cb,
                                &vufrag, &vpass, NULL, &t.victim);
    if (status != PJ_SUCCESS) {
        rc = -20; goto on_return;
    }
    t.victim->user_data = &t;

    pj_ice_sess_get_options(t.victim, &opt);
    opt.aggressive = PJ_FALSE;
    if (scenario == STNOM_LOST_NOMINATION)
        opt.nominated_check_delay = 0;
    else if (scenario >= STNOM_DIRECT)
        opt.nominated_check_delay = 30000;
    pj_ice_sess_set_options(t.victim, &opt);

    status = pj_ice_sess_create(&app_sess.stun_cfg, "stnomUA2",
                                PJ_ICE_SESS_ROLE_CONTROLLED, 1, &cb,
                                &pufrag, &ppass, NULL, &t.peer);
    if (status != PJ_SUCCESS) {
        rc = -21; goto on_return;
    }
    t.peer->user_data = &t;

    /* Two candidates with different base addresses, one transport */
    for (i=0; i<2; ++i) {
        char f[8];

        pj_ansi_snprintf(f, sizeof(f), "H%d", i);
        fnd = pj_str(f);
        pj_sockaddr_init(pj_AF_INET(), &t.laddr[i], &ip,
                         (pj_uint16_t)(34401 + i));
        status = pj_ice_sess_add_cand(t.victim, 1, 1, local_type[i],
                                      (pj_uint16_t)(65535 - i), &fnd,
                                      &t.laddr[i], &t.laddr[i], &t.laddr[i],
                                      pj_sockaddr_get_len(&t.laddr[i]),
                                      &cand_id);
        if (status != PJ_SUCCESS || cand_id != i) {
            rc = -22; goto on_return;
        }
    }

    fnd = pj_str((char*)"R");
    pj_sockaddr_init(pj_AF_INET(), &t.raddr, &ip, 34501);
    status = pj_ice_sess_add_cand(t.peer, 1, 1, remote_type,
                                  65535, &fnd, &t.raddr, &t.raddr, &t.raddr,
                                  pj_sockaddr_get_len(&t.raddr), &cand_id);
    if (status != PJ_SUCCESS) {
        rc = -23; goto on_return;
    }
    if (scenario == STNOM_REMOTE_PRFLX || scenario == STNOM_LATE_PRFLX) {
        /* Signal only a lower-priority SRFLX. The check from raddr
         * must create a remote PRFLX via the triggered check path.
         */
        fnd = pj_str((char*)"S");
        if (pj_sockaddr_init(pj_AF_INET(), &t.srflx, &ip, 34502) ||
            pj_ice_sess_add_cand(t.peer, 1, 1, PJ_ICE_CAND_TYPE_SRFLX,
                                 65535, &fnd, &t.srflx, &t.raddr, &t.raddr,
                                 pj_sockaddr_get_len(&t.srflx), &cand_id))
        {
            rc = -26; goto on_return;
        }
        t.answer_srflx = scenario == STNOM_LATE_PRFLX;
    }
    rcand[0] = t.peer->lcand[cand_id];

    if (pj_ice_sess_create_check_list(t.victim, &pufrag, &ppass, 1, rcand)) {
        rc = -24; goto on_return;
    }
    rcand[0] = t.victim->lcand[0];
    rcand[1] = t.victim->lcand[1];
    if (pj_ice_sess_create_check_list(t.peer, &vufrag, &vpass, 2, rcand)) {
        rc = -25; goto on_return;
    }

    if (pj_ice_sess_start_check(t.victim) ||
        (scenario == STNOM_REMOTE_PRFLX && pj_ice_sess_start_check(t.peer)))
    {
        rc = -27; goto on_return;
    }
    stnom_poll(&t, &app_sess.stun_cfg, scenario >= STNOM_DIRECT ? 2000 : 15000);

    if (t.shim_err) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: transport shim saw an "
                  "unexpected packet"));
        rc = -30; goto on_return;
    }
    best = t.victim->comp[0].valid_check;
    if (scenario == STNOM_DIRECT_PRFLX || scenario == STNOM_RELAY_PRFLX) {
        if (!best || best->lcand->type != PJ_ICE_CAND_TYPE_PRFLX ||
            pj_sockaddr_cmp(&best->lcand->base_addr, &t.laddr[1]) != 0)
        {
            PJ_LOG(1,(THIS_FILE, INDENT "err: expected local PRFLX"));
            rc = -38; goto on_return;
        }
    }
    if (scenario == STNOM_REMOTE_PRFLX || scenario == STNOM_LATE_PRFLX) {
        if (!best || best->rcand->type != PJ_ICE_CAND_TYPE_PRFLX ||
            best->rcand->prio <= t.victim->rcand[0].prio ||
            (scenario == STNOM_LATE_PRFLX && t.victim->valid_list.count < 2))
        {
            PJ_LOG(1,(THIS_FILE, INDENT "err: expected remote PRFLX"));
            rc = -39; goto on_return;
        }
    }
    if (scenario >= STNOM_BETTER_PENDING) {
        if (!best || t.nom_cnt || t.completed ||
            !pj_timer_entry_running(&t.victim->timer))
        {
            PJ_LOG(1,(THIS_FILE, INDENT "err: expected regular nomination "
                      "to remain pending in scenario %u", scenario));
            rc = -37;
        }
        goto on_return;
    }
    if (!t.completed) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: ICE did not complete"));
        rc = -31; goto on_return;
    }
    if (t.nom_cnt == 0) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: nominated check not sent"));
        rc = -32; goto on_return;
    }
    if (t.wrong_nom_cnt) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: wrong pair nominated %d time(s)",
                  t.wrong_nom_cnt));
        rc = -33; goto on_return;
    }

    if (scenario != STNOM_LOST_NOMINATION) {
        if (t.ice_status != PJ_SUCCESS ||
            !t.victim->comp[0].nominated_check ||
            pj_sockaddr_cmp(&t.victim->comp[0].nominated_check->lcand->
                            base_addr, &t.laddr[1-t.drop_lcand]) != 0)
        {
            PJ_LOG(1,(THIS_FILE, INDENT "err: expecting success with the "
                      "responsive candidate"));
            rc = -34; goto on_return;
        }
    } else {
        if (t.ice_status != PJNATH_EICEFAILED) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: expecting EICEFAILED, got %d",
                      t.ice_status));
            rc = -35; goto on_return;
        }
        if (t.unchecked_cnt == 0) {
            if (t.raced) {
                /* Inconclusive, the caller retries */
                rc = 1; goto on_return;
            }
            PJ_LOG(1,(THIS_FILE, INDENT "err: expecting an unchecked pair"));
            rc = -36; goto on_return;
        }
    }

on_return:
    if (t.victim) pj_ice_sess_destroy(t.victim);
    if (t.peer) pj_ice_sess_destroy(t.peer);
    pj_list_init(&t.txq);
    if (t.scratch) pj_pool_release(t.scratch);
    destroy_stun_config(&app_sess);

    return rc;
}

int ice_shared_tp_nom_test(void)
{
    unsigned i, count = STNOM_DIRECT;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE regular nomination with shared transport"));
    pj_log_push_indent();

#if PJ_ICE_DIRECT_NOMINATION_DELAY > 0 && PJ_ICE_DIRECT_NOMINATION_DELAY <= 1000
    count = STNOM_COUNT;
#endif
    for (i=0; i<count && rc==0; ++i) {
        unsigned retry = 0;

        while ((rc = stnom_run(i)) == 1 && ++retry < 5) {
            PJ_LOG(3,(THIS_FILE, INDENT "scenario %d: other pair checked "
                      "before nomination, retrying", i));
        }
        if (rc == 1) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: scenario %d inconclusive", i));
            rc = -40;
        }
        if (rc)
            rc = rc*10 - (int)i;
    }

    pj_log_pop_indent();
    return rc;
}


/*****************************************************************************
 * The application may stop the ICE session while pj_ice_sess_on_rx_pkt() is
 * delivering application data without the lock held, as ICE stream transport
 * does in pj_ice_strans_stop_ice() followed by pj_ice_strans_init_ice(),
 * which releases the detached session's pool. pj_ice_sess_on_rx_pkt() must
 * not touch the session once the callback returns.
 */
struct rxstop_sess
{
    pj_ice_sess         *ice;
    pj_grp_lock_handler  handler;
    unsigned             rx_cnt;
};

static pj_status_t rxstop_on_tx_pkt(pj_ice_sess *ice, unsigned comp_id,
                                    unsigned transport_id,
                                    const void *pkt, pj_size_t size,
                                    const pj_sockaddr_t *dst_addr,
                                    unsigned dst_addr_len)
{
    PJ_UNUSED_ARG(ice); PJ_UNUSED_ARG(comp_id); PJ_UNUSED_ARG(transport_id);
    PJ_UNUSED_ARG(pkt); PJ_UNUSED_ARG(size);
    PJ_UNUSED_ARG(dst_addr); PJ_UNUSED_ARG(dst_addr_len);
    return PJ_SUCCESS;
}

static void rxstop_on_ice_complete(pj_ice_sess *ice, pj_status_t status)
{
    PJ_UNUSED_ARG(ice); PJ_UNUSED_ARG(status);
}

static void rxstop_on_rx_data(pj_ice_sess *ice, unsigned comp_id,
                              unsigned transport_id, void *pkt,
                              pj_size_t size, const pj_sockaddr_t *src_addr,
                              unsigned src_addr_len)
{
    struct rxstop_sess *s = (struct rxstop_sess*) ice->user_data;

    PJ_UNUSED_ARG(comp_id); PJ_UNUSED_ARG(transport_id);
    PJ_UNUSED_ARG(pkt); PJ_UNUSED_ARG(size);
    PJ_UNUSED_ARG(src_addr); PJ_UNUSED_ARG(src_addr_len);

    ++s->rx_cnt;

    /* Same steps as pj_ice_strans_stop_ice() + pj_ice_strans_init_ice() */
    pj_ice_sess_detach_grp_lock(ice, &s->handler);
    pj_ice_sess_destroy(ice);
    (*s->handler)(ice);
    s->ice = NULL;
}

int ice_rx_data_stop_test(void)
{
    app_sess_t app_sess;
    pj_pool_t *pool = NULL;
    pj_grp_lock_t *grp_lock = NULL;
    struct rxstop_sess s;
    pj_ice_sess_cb cb;
    pj_ice_sess_options opt;
    pj_str_t ufrag, pass, loopback, fnd;
    pj_sockaddr addr, src;
    unsigned cand_id;
    char pkt[] = "not a STUN message";
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE session stopped in on_rx_data callback"));
    pj_log_push_indent();

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return -10;
    }

    pj_bzero(&s, sizeof(s));
    pj_bzero(&cb, sizeof(cb));
    cb.on_tx_pkt = &rxstop_on_tx_pkt;
    cb.on_ice_complete = &rxstop_on_ice_complete;
    cb.on_rx_data = &rxstop_on_rx_data;

    /* The group lock outlives the session, as in ICE stream transport */
    pool = pj_pool_create(app_sess.stun_cfg.pf, "rxstop", 512, 512, NULL);
    if (!pool) { rc = -20; goto on_return; }
    if (pj_grp_lock_create(pool, NULL, &grp_lock) != PJ_SUCCESS) {
        rc = -21; goto on_return;
    }
    pj_grp_lock_add_ref(grp_lock);

    ufrag = pj_str((char*)"Lrxstop0");
    pass  = pj_str((char*)"0123456789012345678901");
    loopback = pj_str((char*)"127.0.0.1");
    pj_sockaddr_init(pj_AF_INET(), &addr, &loopback, 34111);
    pj_sockaddr_init(pj_AF_INET(), &src, &loopback, 34112);

    status = pj_ice_sess_create(&app_sess.stun_cfg, "rxstop",
                                PJ_ICE_SESS_ROLE_CONTROLLED, 1, &cb,
                                &ufrag, &pass, grp_lock, &s.ice);
    if (status != PJ_SUCCESS) { rc = -22; goto on_return; }
    s.ice->user_data = &s;

    /* No connectivity checks are done here, accept data from any source */
    pj_ice_sess_get_options(s.ice, &opt);
    opt.check_src_addr = PJ_FALSE;
    pj_ice_sess_set_options(s.ice, &opt);

    fnd = pj_str((char*)"Hhost");
    status = pj_ice_sess_add_cand(s.ice, 1, WVP_TP_ID, PJ_ICE_CAND_TYPE_HOST,
                                  65535, &fnd, &addr, &addr, &addr,
                                  pj_sockaddr_get_len(&addr), &cand_id);
    if (status != PJ_SUCCESS) { rc = -23; goto on_return; }

    /* With trickle ICE, a transport may receive data before its candidate is
     * added. It must be ignored.
     */
    status = pj_ice_sess_on_rx_pkt(s.ice, 1, WVP_TP_ID + 1, pkt, sizeof(pkt),
                                   &src, pj_sockaddr_get_len(&src));
    if (status == PJ_SUCCESS || s.rx_cnt != 0) { rc = -26; goto on_return; }

    status = pj_ice_sess_on_rx_pkt(s.ice, 1, WVP_TP_ID, pkt, sizeof(pkt),
                                   &src, pj_sockaddr_get_len(&src));
    if (status != PJ_SUCCESS) { rc = -24; goto on_return; }
    if (s.rx_cnt != 1) { rc = -25; goto on_return; }

on_return:
    if (s.ice)
        pj_ice_sess_destroy(s.ice);
    if (grp_lock)
        pj_grp_lock_dec_ref(grp_lock);
    if (pool)
        pj_pool_release(pool);
    destroy_stun_config(&app_sess);
    pj_log_pop_indent();

    return rc;
}


/*
 * A STUN keep-alive failure after initialization must be reported as
 * PJ_ICE_STRANS_OP_KEEP_ALIVE (#5334).
 */
struct ka_fail_ept
{
    unsigned     init_cnt;
    pj_status_t  init_status;
    unsigned     ka_cnt;
    pj_status_t  ka_status;
};

static void ka_fail_on_ice_complete(pj_ice_strans *ice_st,
                                    pj_ice_strans_op op,
                                    pj_status_t status)
{
    struct ka_fail_ept *e;

    e = (struct ka_fail_ept*) pj_ice_strans_get_user_data(ice_st);
    if (op == PJ_ICE_STRANS_OP_INIT) {
        ++e->init_cnt;
        e->init_status = status;
    } else if (op == PJ_ICE_STRANS_OP_KEEP_ALIVE) {
        ++e->ka_cnt;
        e->ka_status = status;
    }
}

int ice_stun_ka_fail_test(void)
{
    enum { KA_INTERVAL = 1, WAIT_SEC = KA_INTERVAL + 15 };
    app_sess_t app_sess;
    test_server *srv = NULL;
    pj_ice_strans *ice = NULL;
    pj_ice_strans_cb cb;
    pj_ice_strans_cfg cfg;
    struct ka_fail_ept e;
    pj_ice_sess_cand def_cand;
    pj_time_val now, deadline;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE STUN keep-alive failure (#5334)"));
    pj_log_push_indent();

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return -10;
    }

    status = create_test_server(&app_sess.stun_cfg,
                                CREATE_STUN_SERVER | SERVER_IPV4,
                                SRV_DOMAIN, &srv);
    if (status != PJ_SUCCESS) { rc = -20; goto on_return; }

    pj_bzero(&e, sizeof(e));
    pj_bzero(&cb, sizeof(cb));
    cb.on_ice_complete = &ka_fail_on_ice_complete;

    /* The srflx address is loopback, so it is not a duplicate of a host
     * candidate.
     */
    pj_ice_strans_cfg_default(&cfg);
    pj_memcpy(&cfg.stun_cfg, &app_sess.stun_cfg, sizeof(pj_stun_config));
    cfg.stun_tp_cnt = 1;
    pj_ice_strans_stun_cfg_default(&cfg.stun_tp[0]);
    cfg.stun_tp[0].server = pj_str((char*)"127.0.0.1");
    cfg.stun_tp[0].port = srv->stun_server_port;
    cfg.stun_tp[0].cfg.ka_interval = KA_INTERVAL;

    status = pj_ice_strans_create(NULL, &cfg, 1, &e, &cb, &ice);
    if (status != PJ_SUCCESS) { rc = -30; goto on_return; }

    pj_gettimeofday(&deadline);
    deadline.sec += 5;
    do {
        poll_events(&app_sess.stun_cfg, 50, PJ_FALSE);
        pj_gettimeofday(&now);
    } while (e.init_cnt == 0 && PJ_TIME_VAL_LT(now, deadline));

    if (e.init_cnt != 1 || e.init_status != PJ_SUCCESS) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: init_cnt=%d init_status=%d",
                  e.init_cnt, e.init_status));
        rc = -40; goto on_return;
    }

    /* Let a keep-alive succeed, then stop answering */
    poll_events(&app_sess.stun_cfg, (KA_INTERVAL * 1000) + 500, PJ_FALSE);
    srv->stun_no_respond = PJ_TRUE;

    pj_gettimeofday(&deadline);
    deadline.sec += WAIT_SEC;
    do {
        poll_events(&app_sess.stun_cfg, 50, PJ_FALSE);
        pj_gettimeofday(&now);
    } while (e.ka_cnt == 0 && PJ_TIME_VAL_LT(now, deadline));

    if (e.ka_cnt == 0 || e.ka_status == PJ_SUCCESS) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: keep-alive failure not reported "
                  "(ka_cnt=%d)", e.ka_cnt));
        rc = -50; goto on_return;
    }
    if (e.init_cnt != 1) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: init reported %d times",
                  e.init_cnt));
        rc = -60; goto on_return;
    }

    /* The srflx candidate is usable again once the server answers */
    srv->stun_no_respond = PJ_FALSE;

    pj_gettimeofday(&deadline);
    deadline.sec += WAIT_SEC;
    do {
        poll_events(&app_sess.stun_cfg, 50, PJ_FALSE);
        pj_ice_strans_get_def_cand(ice, 1, &def_cand);
        pj_gettimeofday(&now);
    } while (def_cand.status != PJ_SUCCESS && PJ_TIME_VAL_LT(now, deadline));

    if (def_cand.type != PJ_ICE_CAND_TYPE_SRFLX ||
        def_cand.status != PJ_SUCCESS)
    {
        PJ_LOG(1,(THIS_FILE, INDENT "err: srflx not restored (type=%s "
                  "status=%d)", pj_ice_get_cand_type_name(def_cand.type),
                  def_cand.status));
        rc = -70; goto on_return;
    }

on_return:
    if (ice)
        pj_ice_strans_destroy(ice);
    poll_events(&app_sess.stun_cfg, 200, PJ_FALSE);
    if (srv)
        destroy_test_server(srv);
    destroy_stun_config(&app_sess);
    pj_log_pop_indent();

    return rc;
}


/*
 * The timers of an ICE session, including the trickle ICE end-of-candidates
 * one, must be cancelled when the session is stopped: on ICE restart its
 * memory is released while the ICE stream transport is still alive.
 */
int ice_trickle_restart_test(void)
{
    app_sess_t app_sess;
    pj_ice_strans *ice = NULL;
    pj_ice_strans_cb cb;
    pj_ice_strans_cfg cfg;
    pj_str_t rem_ufrag = pj_str((char*)"remufrag");
    pj_str_t rem_pwd = pj_str((char*)"rempassword0123456789a");
    pj_size_t timer_cnt;
    pj_status_t status;
    unsigned i;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "Trickle ICE restart"));
    pj_log_push_indent();

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return -10;
    }

    pj_bzero(&cb, sizeof(cb));
    pj_ice_strans_cfg_default(&cfg);
    pj_memcpy(&cfg.stun_cfg, &app_sess.stun_cfg, sizeof(pj_stun_config));
    cfg.opt.trickle = PJ_ICE_SESS_TRICKLE_FULL;
    cfg.stun_tp_cnt = 1;
    pj_ice_strans_stun_cfg_default(&cfg.stun_tp[0]);

    status = pj_ice_strans_create(NULL, &cfg, 1, NULL, &cb, &ice);
    if (status != PJ_SUCCESS) { rc = -20; goto on_return; }

    /* No event is polled in this loop, so only the ICE session changes the
     * number of timers.
     */
    timer_cnt = pj_timer_heap_count(app_sess.stun_cfg.timer_heap);
    for (i = 0; i < 2; ++i) {
        pj_size_t cnt;

        status = pj_ice_strans_init_ice(ice, PJ_ICE_SESS_ROLE_CONTROLLED,
                                        NULL, NULL);
        if (status != PJ_SUCCESS) { rc = -30; goto on_return; }

        /* No remote candidate yet, more will be trickled */
        status = pj_ice_strans_start_ice(ice, &rem_ufrag, &rem_pwd, 0, NULL);
        if (status != PJ_SUCCESS) { rc = -40; goto on_return; }

        cnt = pj_timer_heap_count(app_sess.stun_cfg.timer_heap);
        if (cnt <= timer_cnt) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: no ICE session timer"));
            rc = -50; goto on_return;
        }

        status = pj_ice_strans_stop_ice(ice);
        if (status != PJ_SUCCESS) { rc = -60; goto on_return; }

        cnt = pj_timer_heap_count(app_sess.stun_cfg.timer_heap);
        if (cnt != timer_cnt) {
            PJ_LOG(1,(THIS_FILE, INDENT "err: %d timer(s) left after ICE "
                      "is stopped", (int)(cnt - timer_cnt)));
            rc = -70; goto on_return;
        }
    }

on_return:
    if (ice)
        pj_ice_strans_destroy(ice);
    poll_events(&app_sess.stun_cfg, 500, PJ_FALSE);
    destroy_stun_config(&app_sess);
    pj_log_pop_indent();
    return rc;
}


/*****************************************************************************
 * USE-CANDIDATE from the peer with regular nomination and two components.
 * Scenario 0: the agent is controlling and the peer's requests for
 * component 1 carry USE-CANDIDATE. They must be ignored, and the agent
 * must nominate both components itself.
 * Scenario 1: the agent is controlled when component 1 is nominated, then
 * switches to controlling on the peer's ICE-CONTROLLED. The nomination is
 * kept, and only component 2 is nominated by the agent.
 */
struct ucrole_test
{
    pj_pool_t       *scratch;
    pj_ice_sess     *victim;
    pj_ice_sess     *peer;
    unsigned         scenario;
    pj_sockaddr      vaddr[2];
    pj_sockaddr      paddr[2];
    pj_str_t         key;
    unsigned         injected;
    unsigned         vnom[2];
    pj_bool_t        completed;
    pj_status_t      ice_status;
    pj_bool_t        shim_err;
    struct vfull_pkt txq;
    struct vfull_pkt freeq;
    pj_pool_t       *pool;
};

/* Rewrite a request from the peer, return the new length or 0 */
static pj_size_t ucrole_rewrite(struct ucrole_test *t, unsigned comp_id,
                                const void *pkt, pj_size_t size,
                                pj_uint8_t *buf, pj_size_t buf_size)
{
    pj_stun_msg *msg;
    pj_stun_empty_attr *uc;
    pj_stun_attr_hdr *role;
    pj_size_t len = 0;
    unsigned i;

    if (pj_stun_msg_decode(t->scratch, (const pj_uint8_t*)pkt, size,
                           PJ_STUN_IS_DATAGRAM, &msg, NULL, NULL) ||
        msg->hdr.type != PJ_STUN_BINDING_REQUEST)
    {
        goto on_return;
    }

    if (comp_id == 2) {
        /* Claim to be controlled, the agent has the higher tie-breaker */
        if (t->scenario == 0)
            goto on_return;
        role = pj_stun_msg_find_attr(msg, PJ_STUN_ATTR_ICE_CONTROLLING, 0);
        if (role)
            role->type = PJ_STUN_ATTR_ICE_CONTROLLED;
    } else {
        if (pj_stun_msg_find_attr(msg, PJ_STUN_ATTR_USE_CANDIDATE, 0) ||
            msg->attr_count >= PJ_STUN_MAX_ATTR ||
            pj_stun_empty_attr_create(t->scratch,
                                      PJ_STUN_ATTR_USE_CANDIDATE, &uc))
        {
            goto on_return;
        }
        for (i=0; i<msg->attr_count; ++i) {
            if (msg->attr[i]->type == PJ_STUN_ATTR_MESSAGE_INTEGRITY)
                break;
        }
        pj_memmove(&msg->attr[i+1], &msg->attr[i],
                   (msg->attr_count - i) * sizeof(msg->attr[0]));
        msg->attr[i] = &uc->hdr;
        ++msg->attr_count;
        ++t->injected;
    }

    if (pj_stun_msg_encode(msg, buf, buf_size, 0, &t->key, &len))
        len = 0;

on_return:
    pj_pool_reset(t->scratch);
    return len;
}

static pj_status_t ucrole_on_tx_pkt(pj_ice_sess *ice, unsigned comp_id,
                                    unsigned transport_id,
                                    const void *pkt, pj_size_t size,
                                    const pj_sockaddr_t *dst_addr,
                                    unsigned dst_addr_len)
{
    struct ucrole_test *t = (struct ucrole_test*) ice->user_data;
    pj_uint8_t buf[sizeof(t->txq.data)];
    struct vfull_pkt *p;

    PJ_UNUSED_ARG(dst_addr);
    PJ_UNUSED_ARG(dst_addr_len);

    if (transport_id != 1 || comp_id < 1 || comp_id > 2 || size < 20 ||
        size > sizeof(p->data))
    {
        t->shim_err = PJ_TRUE;
        return PJ_EINVAL;
    }

    if (ice == t->peer) {
        pj_size_t len = ucrole_rewrite(t, comp_id, pkt, size, buf,
                                       sizeof(buf));
        if (len) {
            pkt = buf;
            size = len;
        }
    } else {
        pj_stun_msg *msg;

        if (pj_stun_msg_decode(t->scratch, (const pj_uint8_t*)pkt, size,
                               PJ_STUN_IS_DATAGRAM, &msg, NULL,
                               NULL) == PJ_SUCCESS &&
            pj_stun_msg_find_attr(msg, PJ_STUN_ATTR_USE_CANDIDATE, 0))
        {
            ++t->vnom[comp_id-1];
        }
        pj_pool_reset(t->scratch);
    }

    if (!pj_list_empty(&t->freeq)) {
        p = t->freeq.next;
        pj_list_erase(p);
        pj_bzero(p, sizeof(*p));
    } else {
        p = PJ_POOL_ZALLOC_T(t->pool, struct vfull_pkt);
    }
    p->dst = (ice == t->peer) ? t->victim : t->peer;
    p->comp_id = comp_id;
    p->transport_id = 1;
    pj_sockaddr_cp(&p->src_addr, (ice == t->peer) ? &t->paddr[comp_id-1] :
                                                    &t->vaddr[comp_id-1]);
    p->len = size;
    pj_memcpy(p->data, pkt, size);
    pj_list_push_back(&t->txq, p);
    return PJ_SUCCESS;
}

static void ucrole_on_ice_complete(pj_ice_sess *ice, pj_status_t status)
{
    struct ucrole_test *t = (struct ucrole_test*) ice->user_data;

    if (ice == t->victim) {
        t->completed = PJ_TRUE;
        t->ice_status = status;
    }
}

static int ucrole_run(unsigned scenario)
{
    app_sess_t app_sess;
    struct ucrole_test t;
    pj_ice_sess_cb cb;
    pj_ice_sess_options opt;
    pj_ice_sess_cand rcand[2];
    pj_str_t vufrag, pufrag, pass, ip, fnd;
    pj_time_val stop, now;
    unsigned i, cand_id;
    pj_status_t status;
    int rc = 0;

    status = create_stun_config(&app_sess);
    if (status != PJ_SUCCESS)
        return -10;

    pj_bzero(&t, sizeof(t));
    t.pool = app_sess.pool;
    t.scenario = scenario;
    pj_list_init(&t.txq);
    pj_list_init(&t.freeq);
    t.scratch = pj_pool_create(&app_sess.cp.factory, "ucrole", 1024, 1024,
                               NULL);
    if (t.scratch == NULL) {
        rc = -11; goto on_return;
    }

    pj_bzero(&cb, sizeof(cb));
    cb.on_tx_pkt = &ucrole_on_tx_pkt;
    cb.on_ice_complete = &ucrole_on_ice_complete;
    cb.on_rx_data = &wvp_on_rx_data;

    vufrag = pj_str((char*)"ucroleUA1");
    pufrag = pj_str((char*)"ucroleUA2");
    t.key = pass = pj_str((char*)"0123456789012345678901");
    ip = pj_str((char*)"127.0.0.1");
    fnd = pj_str((char*)"H");

    status = pj_ice_sess_create(&app_sess.stun_cfg, "ucroleUA1",
                                scenario == 0 ? PJ_ICE_SESS_ROLE_CONTROLLING :
                                                PJ_ICE_SESS_ROLE_CONTROLLED,
                                2, &cb, &vufrag, &pass, NULL, &t.victim);
    if (status != PJ_SUCCESS) {
        rc = -20; goto on_return;
    }
    t.victim->user_data = &t;
    t.victim->tie_breaker.u32.hi = 0xFFFFFFFF;

    status = pj_ice_sess_create(&app_sess.stun_cfg, "ucroleUA2",
                                scenario == 0 ? PJ_ICE_SESS_ROLE_CONTROLLED :
                                                PJ_ICE_SESS_ROLE_CONTROLLING,
                                2, &cb, &pufrag, &pass, NULL, &t.peer);
    if (status != PJ_SUCCESS) {
        rc = -21; goto on_return;
    }
    t.peer->user_data = &t;
    t.peer->tie_breaker.u32.hi = 0;

    pj_ice_sess_get_options(t.victim, &opt);
    opt.aggressive = PJ_FALSE;
    pj_ice_sess_set_options(t.victim, &opt);
    pj_ice_sess_set_options(t.peer, &opt);

    for (i=0; i<2; ++i) {
        pj_sockaddr_init(pj_AF_INET(), &t.vaddr[i], &ip,
                         (pj_uint16_t)(34601 + i));
        pj_sockaddr_init(pj_AF_INET(), &t.paddr[i], &ip,
                         (pj_uint16_t)(34701 + i));
        status = pj_ice_sess_add_cand(t.victim, i+1, 1,
                                      PJ_ICE_CAND_TYPE_HOST, 65535, &fnd,
                                      &t.vaddr[i], &t.vaddr[i], NULL,
                                      pj_sockaddr_get_len(&t.vaddr[i]),
                                      &cand_id);
        if (status != PJ_SUCCESS) {
            rc = -22; goto on_return;
        }
        status = pj_ice_sess_add_cand(t.peer, i+1, 1,
                                      PJ_ICE_CAND_TYPE_HOST, 65535, &fnd,
                                      &t.paddr[i], &t.paddr[i], NULL,
                                      pj_sockaddr_get_len(&t.paddr[i]),
                                      &cand_id);
        if (status != PJ_SUCCESS) {
            rc = -23; goto on_return;
        }
    }

    pj_memcpy(rcand, t.peer->lcand, sizeof(rcand));
    if (pj_ice_sess_create_check_list(t.victim, &pufrag, &pass, 2, rcand)) {
        rc = -24; goto on_return;
    }
    pj_memcpy(rcand, t.victim->lcand, sizeof(rcand));
    if (pj_ice_sess_create_check_list(t.peer, &vufrag, &pass, 2, rcand)) {
        rc = -25; goto on_return;
    }

    if (pj_ice_sess_start_check(t.victim)) {
        rc = -26; goto on_return;
    }

    pj_gettimeofday(&stop);
    stop.sec += 5;
    do {
        struct vfull_pkt *p;

        pj_timer_heap_poll(app_sess.stun_cfg.timer_heap, NULL);
        while (!pj_list_empty(&t.txq)) {
            p = t.txq.next;
            pj_list_erase(p);
            pj_ice_sess_on_rx_pkt(p->dst, p->comp_id, p->transport_id,
                                  p->data, p->len, &p->src_addr,
                                  pj_sockaddr_get_len(&p->src_addr));
            pj_list_push_back(&t.freeq, p);
        }
        pj_thread_sleep(1);
        pj_gettimeofday(&now);
    } while (!t.completed && PJ_TIME_VAL_LT(now, stop));

    if (t.shim_err) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: transport shim error"));
        rc = -30; goto on_return;
    }
    if (t.injected == 0) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: no USE-CANDIDATE was injected"));
        rc = -31; goto on_return;
    }
    if (!t.completed || t.ice_status != PJ_SUCCESS ||
        t.victim->role != PJ_ICE_SESS_ROLE_CONTROLLING ||
        !t.victim->comp[0].nominated_check ||
        !t.victim->comp[1].nominated_check)
    {
        PJ_LOG(1,(THIS_FILE, INDENT "err: ICE did not complete as "
                  "controlling agent (completed=%d status=%d)",
                  t.completed, t.ice_status));
        rc = -32; goto on_return;
    }
    if (t.vnom[1] == 0 || (scenario == 0) != (t.vnom[0] != 0)) {
        PJ_LOG(1,(THIS_FILE, INDENT "err: unexpected nominations sent: "
                  "comp1=%d comp2=%d", t.vnom[0], t.vnom[1]));
        rc = -33; goto on_return;
    }

on_return:
    if (t.victim) pj_ice_sess_destroy(t.victim);
    if (t.peer) pj_ice_sess_destroy(t.peer);
    pj_list_init(&t.txq);
    if (t.scratch) pj_pool_release(t.scratch);
    destroy_stun_config(&app_sess);

    return rc;
}

int ice_use_cand_role_test(void)
{
    unsigned i;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE USE-CANDIDATE and agent role"));
    pj_log_push_indent();

    for (i=0; i<2 && rc==0; ++i) {
        rc = ucrole_run(i);
        if (rc)
            PJ_LOG(1,(THIS_FILE, INDENT "err: scenario %u failed", i));
    }

    pj_log_pop_indent();
    return rc;
}


/*
 * A check for component 2 arrives before the answer, and the answer then has
 * component 1 only. The check must be ignored when the checks start.
 */
struct early_comp_test
{
    pj_ice_sess *peer;
    char         pkt[1500];
    pj_size_t    pkt_len;       /* Check of the peer for component 2 */
};

static pj_status_t early_comp_on_tx_pkt(pj_ice_sess *ice, unsigned comp_id,
                                        unsigned transport_id,
                                        const void *pkt, pj_size_t size,
                                        const pj_sockaddr_t *dst_addr,
                                        unsigned dst_addr_len)
{
    struct early_comp_test *t = (struct early_comp_test*) ice->user_data;

    PJ_UNUSED_ARG(transport_id);
    PJ_UNUSED_ARG(dst_addr);
    PJ_UNUSED_ARG(dst_addr_len);

    if (ice == t->peer && comp_id == 2 && t->pkt_len == 0 &&
        size <= sizeof(t->pkt))
    {
        pj_memcpy(t->pkt, pkt, size);
        t->pkt_len = size;
    }
    return PJ_SUCCESS;
}

static void early_comp_on_ice_complete(pj_ice_sess *ice, pj_status_t status)
{
    PJ_UNUSED_ARG(ice);
    PJ_UNUSED_ARG(status);
}

int ice_early_check_comp_test(void)
{
    app_sess_t app_sess;
    struct early_comp_test t;
    pj_ice_sess *victim = NULL;
    pj_ice_sess_cb cb;
    pj_ice_sess_cand rcand[2];
    pj_sockaddr vaddr[2], paddr[2];
    pj_str_t vufrag, pufrag, pass, ip;
    pj_str_t fnd[2];
    pj_time_val stop, now;
    unsigned i, cand_id;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "ICE early check for a component not in the answer"));
    pj_log_push_indent();

    PJ_TEST_SUCCESS(create_stun_config(&app_sess), NULL,
                    { pj_log_pop_indent(); return -10; });

    pj_bzero(&t, sizeof(t));
    pj_bzero(&cb, sizeof(cb));
    cb.on_tx_pkt = &early_comp_on_tx_pkt;
    cb.on_ice_complete = &early_comp_on_ice_complete;
    cb.on_rx_data = &wvp_on_rx_data;

    vufrag = pj_str((char*)"earlyUA1");
    pufrag = pj_str((char*)"earlyUA2");
    pass = pj_str((char*)"0123456789012345678901");
    ip = pj_str((char*)"127.0.0.1");
    /* Different foundations, so that both components are checked at once */
    fnd[0] = pj_str((char*)"H1");
    fnd[1] = pj_str((char*)"H2");

    PJ_TEST_SUCCESS(pj_ice_sess_create(&app_sess.stun_cfg, "earlyUA1",
                                       PJ_ICE_SESS_ROLE_CONTROLLING, 2, &cb,
                                       &vufrag, &pass, NULL, &victim),
                    NULL, { rc = -20; goto on_return; });
    victim->user_data = &t;
    PJ_TEST_SUCCESS(pj_ice_sess_create(&app_sess.stun_cfg, "earlyUA2",
                                       PJ_ICE_SESS_ROLE_CONTROLLED, 2, &cb,
                                       &pufrag, &pass, NULL, &t.peer),
                    NULL, { rc = -21; goto on_return; });
    t.peer->user_data = &t;

    for (i=0; i<2; ++i) {
        pj_sockaddr_init(pj_AF_INET(), &vaddr[i], &ip,
                         (pj_uint16_t)(34801 + i));
        pj_sockaddr_init(pj_AF_INET(), &paddr[i], &ip,
                         (pj_uint16_t)(34901 + i));
        PJ_TEST_SUCCESS(pj_ice_sess_add_cand(victim, i+1, 1,
                                             PJ_ICE_CAND_TYPE_HOST, 65535,
                                             &fnd[i], &vaddr[i], &vaddr[i],
                                             NULL,
                                             pj_sockaddr_get_len(&vaddr[i]),
                                             &cand_id),
                        NULL, { rc = -22; goto on_return; });
        PJ_TEST_SUCCESS(pj_ice_sess_add_cand(t.peer, i+1, 1,
                                             PJ_ICE_CAND_TYPE_HOST, 65535,
                                             &fnd[i], &paddr[i], &paddr[i],
                                             NULL,
                                             pj_sockaddr_get_len(&paddr[i]),
                                             &cand_id),
                        NULL, { rc = -23; goto on_return; });
    }

    /* The peer has the offer and starts its checks */
    pj_memcpy(rcand, victim->lcand, sizeof(rcand));
    PJ_TEST_SUCCESS(pj_ice_sess_create_check_list(t.peer, &vufrag, &pass, 2,
                                                  rcand),
                    NULL, { rc = -30; goto on_return; });
    PJ_TEST_SUCCESS(pj_ice_sess_start_check(t.peer), NULL,
                    { rc = -31; goto on_return; });
    pj_gettimeofday(&stop);
    stop.sec += 5;
    do {
        pj_timer_heap_poll(app_sess.stun_cfg.timer_heap, NULL);
        pj_thread_sleep(1);
        pj_gettimeofday(&now);
    } while (t.pkt_len == 0 && PJ_TIME_VAL_LT(now, stop));
    PJ_TEST_GT(t.pkt_len, 0, "no check for component 2",
               { rc = -32; goto on_return; });

    PJ_TEST_SUCCESS(pj_ice_sess_on_rx_pkt(victim, 2, 1, t.pkt, t.pkt_len,
                                          &paddr[1],
                                          pj_sockaddr_get_len(&paddr[1])),
                    NULL, { rc = -40; goto on_return; });
    PJ_TEST_TRUE(!pj_list_empty(&victim->early_check), "check is not saved",
                 { rc = -41; goto on_return; });

    /* The answer has component 1 only */
    pj_memcpy(rcand, t.peer->lcand, sizeof(rcand));
    PJ_TEST_SUCCESS(pj_ice_sess_create_check_list(victim, &pufrag, &pass, 1,
                                                  rcand),
                    NULL, { rc = -50; goto on_return; });
    PJ_TEST_EQ(victim->comp_cnt, 1, NULL, { rc = -51; goto on_return; });
    PJ_TEST_SUCCESS(pj_ice_sess_start_check(victim), NULL,
                    { rc = -52; goto on_return; });
    PJ_TEST_EQ(victim->clist.count, 1, "check added for component 2",
               { rc = -53; goto on_return; });

on_return:
    if (victim)
        pj_ice_sess_destroy(victim);
    if (t.peer)
        pj_ice_sess_destroy(t.peer);
    destroy_stun_config(&app_sess);
    pj_log_pop_indent();
    return rc;
}
