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

#define SRV_DOMAIN      "pjsip.lab.domain"
#define CERT_CA_FILE    "../../pjlib/build/cacert.pem"
#define KA_INTERVAL     50
#define THIS_FILE       "turn_sock_test.c"

struct test_result
{
    unsigned    state_called;
    unsigned    rx_data_cnt;
    pj_status_t last_status;
    unsigned    conn_status_cnt;
    pj_status_t last_conn_status;
    pj_uint32_t last_conn_id;
    pj_sockaddr last_conn_peer;
};

struct test_session
{
    pj_pool_t           *pool;
    pj_stun_config      *stun_cfg;
    pj_turn_sock        *turn_sock;
    pj_dns_resolver     *resolver;
    test_server         *test_srv;

    pj_bool_t            destroy_called;
    int                  destroy_on_state;
    pj_bool_t            destroy_on_rx_data;
    pj_bool_t            destroy_on_conn_status;
    struct test_result   result;
};

struct test_session_cfg
{
    struct {
        pj_bool_t       enable_dns_srv;
        int             destroy_on_state;
        pj_bool_t       tls_verify_server;
        const char     *tls_ca_file;
        pj_bool_t       peer_tcp;
    } client;

    struct {
        pj_uint32_t     flags;
        pj_bool_t       respond_allocate;
        pj_bool_t       respond_refresh;
    } srv;
};

static void turn_on_rx_data(pj_turn_sock *turn_sock,
                            void *pkt,
                            unsigned pkt_len,
                            const pj_sockaddr_t *peer_addr,
                            unsigned addr_len);
static void turn_on_state(pj_turn_sock *turn_sock, 
                          pj_turn_state_t old_state,
                          pj_turn_state_t new_state);
static void turn_on_connection_status(pj_turn_sock *turn_sock,
                                      pj_status_t status,
                                      pj_uint32_t conn_id,
                                      const pj_sockaddr_t *peer_addr,
                                      unsigned addr_len);

static void destroy_session(struct test_session *sess)
{
    if (sess->resolver) {
        pj_dns_resolver_destroy(sess->resolver, PJ_TRUE);
        sess->resolver = NULL;
    }

    if (sess->turn_sock) {
        if (!sess->destroy_called) {
            sess->destroy_called = PJ_TRUE;
            pj_turn_sock_destroy(sess->turn_sock);
        }
        sess->turn_sock = NULL;
    }

    if (sess->test_srv) {
        destroy_test_server(sess->test_srv);
        sess->test_srv = NULL;
    }

    if (sess->pool) {
        pj_pool_release(sess->pool);
    }
}

pj_turn_tp_type get_turn_tp_type(pj_uint32_t flag) {
    if (flag & TURN_TCP) {
        return PJ_TURN_TP_TCP;
    } else if (flag & TURN_TLS) {
        return PJ_TURN_TP_TLS;
    } 
    return PJ_TURN_TP_UDP;
}

static int create_test_session(pj_stun_config  *stun_cfg,
                               const struct test_session_cfg *cfg,
                               struct test_session **p_sess)
{
    struct test_session *sess;
    pj_pool_t *pool;
    pj_turn_sock_cb turn_sock_cb;
    pj_turn_sock_cfg turn_sock_cfg;
    pj_turn_alloc_param alloc_param;
    pj_stun_auth_cred cred;
    pj_status_t status;
    pj_bool_t use_ipv6 = cfg->srv.flags & SERVER_IPV6;
    pj_turn_tp_type tp_type = get_turn_tp_type(cfg->srv.flags);

    /* Create client */
    pool = pj_pool_create(mem, "turnclient", 512, 512, NULL);
    sess = PJ_POOL_ZALLOC_T(pool, struct test_session);
    sess->pool = pool;
    sess->stun_cfg = stun_cfg;
    sess->destroy_on_state = cfg->client.destroy_on_state;

    pj_bzero(&turn_sock_cb, sizeof(turn_sock_cb));
    turn_sock_cb.on_rx_data = &turn_on_rx_data;
    turn_sock_cb.on_state = &turn_on_state;
    turn_sock_cb.on_connection_status = &turn_on_connection_status;

    pj_turn_sock_cfg_default(&turn_sock_cfg);
#if USE_TLS
    turn_sock_cfg.tls_cfg.verify_server = cfg->client.tls_verify_server;
    if (cfg->client.tls_ca_file)
        turn_sock_cfg.tls_cfg.ca_list_file = pj_str((char*)
                                                    cfg->client.tls_ca_file);
#endif

    status = pj_turn_sock_create(sess->stun_cfg,
                                 GET_AF(use_ipv6),
                                 tp_type, 
                                 &turn_sock_cb, 
                                 &turn_sock_cfg,
                                 sess, 
                                 &sess->turn_sock);
    if (status != PJ_SUCCESS) {
        destroy_session(sess);
        return -20;
    }

    /* Create test server */
    status = create_test_server(sess->stun_cfg, cfg->srv.flags, SRV_DOMAIN, 
                                &sess->test_srv);
    if (status != PJ_SUCCESS) {
        destroy_session(sess);
        return -30;
    }

    sess->test_srv->turn_respond_allocate = cfg->srv.respond_allocate;
    sess->test_srv->turn_respond_refresh = cfg->srv.respond_refresh;

    /* Create client resolver */
    status = pj_dns_resolver_create(mem, "resolver", 0, sess->stun_cfg->timer_heap,
                                    sess->stun_cfg->ioqueue, &sess->resolver);
    if (status != PJ_SUCCESS) {
        destroy_session(sess);
        return -40;

    } else {
        pj_str_t dns_srv = use_ipv6?pj_str("::1") : pj_str("127.0.0.1");
        pj_uint16_t dns_srv_port = sess->test_srv->dns_server_port;
        status = pj_dns_resolver_set_ns(sess->resolver, 1, &dns_srv, &dns_srv_port);

        if (status != PJ_SUCCESS) {
            destroy_session(sess);
            return -50;
        }
    }

    /* Init TURN credential */
    pj_bzero(&cred, sizeof(cred));
    cred.type = PJ_STUN_AUTH_CRED_STATIC;
    cred.data.static_cred.realm = pj_str(SRV_DOMAIN);
    cred.data.static_cred.username = pj_str(TURN_USERNAME);
    cred.data.static_cred.data_type = PJ_STUN_PASSWD_PLAIN;
    cred.data.static_cred.data = pj_str(TURN_PASSWD);

    /* Init TURN allocate parameter */
    pj_turn_alloc_param_default(&alloc_param);
    alloc_param.ka_interval = KA_INTERVAL;
    if (cfg->client.peer_tcp)
        alloc_param.peer_conn_type = PJ_TURN_TP_TCP;

    /* Start the client */
    if (cfg->client.enable_dns_srv) {
        /* Use DNS SRV to resolve server, may fallback to DNS A */
        pj_str_t domain = pj_str(SRV_DOMAIN);
        status = pj_turn_sock_alloc(sess->turn_sock, &domain,
                                    sess->test_srv->turn_server_port,
                                    sess->resolver, &cred, &alloc_param);

    } else {
        /* Explicitly specify server address */
        pj_str_t host = use_ipv6?pj_str("::1") : pj_str("127.0.0.1");
        status = pj_turn_sock_alloc(sess->turn_sock, &host,
                                    sess->test_srv->turn_server_port,
                                    NULL, &cred, &alloc_param);

    }

    if (status != PJ_SUCCESS) {
        if (cfg->client.destroy_on_state >= PJ_TURN_STATE_READY) {
            destroy_session(sess);
            return -70;
        }
    }

    *p_sess = sess;
    return 0;
}


static void turn_on_rx_data(pj_turn_sock *turn_sock,
                            void *pkt,
                            unsigned pkt_len,
                            const pj_sockaddr_t *peer_addr,
                            unsigned addr_len)
{
    struct test_session *sess;

    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(pkt_len);
    PJ_UNUSED_ARG(peer_addr);
    PJ_UNUSED_ARG(addr_len);

    sess = (struct test_session*) pj_turn_sock_get_user_data(turn_sock);
    if (sess == NULL)
        return;

    sess->result.rx_data_cnt++;

    if (sess->destroy_on_rx_data && !sess->destroy_called) {
        sess->destroy_called = PJ_TRUE;
        pj_turn_sock_destroy(turn_sock);
    }
}


static void turn_on_state(pj_turn_sock *turn_sock, 
                          pj_turn_state_t old_state,
                          pj_turn_state_t new_state)
{
    struct test_session *sess;
    unsigned i, mask;

    PJ_UNUSED_ARG(old_state);

    sess = (struct test_session*) pj_turn_sock_get_user_data(turn_sock);
    if (sess == NULL)
        return;

    /* This state must not be called before */
    pj_assert((sess->result.state_called & (1<<new_state)) == 0);

    /* new_state must be greater than old_state */
    pj_assert(new_state > old_state);

    /* must not call any greater state before */
    mask = 0;
    for (i=new_state+1; i<31; ++i) mask |= (1 << i);

    pj_assert((sess->result.state_called & mask) == 0);

    sess->result.state_called |= (1 << new_state);

    if ((int)new_state >= sess->destroy_on_state && !sess->destroy_called) {
        sess->destroy_called = PJ_TRUE;
        pj_turn_sock_destroy(turn_sock);
    }

    if (new_state >= PJ_TURN_STATE_DESTROYING) {
        pj_turn_session_info info;

        if (pj_turn_sock_get_info(turn_sock, &info) == PJ_SUCCESS)
            sess->result.last_status = info.last_status;

        pj_turn_sock_set_user_data(sess->turn_sock, NULL);
        sess->turn_sock = NULL;
    }
}


static void turn_on_connection_status(pj_turn_sock *turn_sock,
                                      pj_status_t status,
                                      pj_uint32_t conn_id,
                                      const pj_sockaddr_t *peer_addr,
                                      unsigned addr_len)
{
    struct test_session *sess;

    PJ_UNUSED_ARG(addr_len);

    sess = (struct test_session*) pj_turn_sock_get_user_data(turn_sock);
    if (sess == NULL)
        return;

    sess->result.conn_status_cnt++;
    sess->result.last_conn_status = status;
    sess->result.last_conn_id = conn_id;
    pj_sockaddr_cp(&sess->result.last_conn_peer, peer_addr);

    if (sess->destroy_on_conn_status && !sess->destroy_called) {
        sess->destroy_called = PJ_TRUE;
        pj_turn_sock_destroy(turn_sock);
    }
}


/////////////////////////////////////////////////////////////////////

static void set_server_flag(struct test_session_cfg *test_cfg, 
                            pj_bool_t use_ipv6,
                            pj_turn_tp_type tp_type)
{
    pj_uint32_t flag = TURN_UDP;
    test_cfg->srv.flags &= ~(SERVER_IPV4+SERVER_IPV6+
                             TURN_UDP+TURN_TCP+TURN_TLS);    
    switch (tp_type) {
        case PJ_TURN_TP_TCP:
            flag = TURN_TCP;
            break;
        case PJ_TURN_TP_TLS:
            flag = TURN_TLS;
            break;
        default:
            break;
    }
    test_cfg->srv.flags |= ((use_ipv6)?SERVER_IPV6:SERVER_IPV4)+flag;
}

static int state_progression_test(pj_stun_config  *stun_cfg, 
                                  pj_bool_t use_ipv6,
                                  pj_turn_tp_type tp_type)
{
    struct test_session_cfg test_cfg = 
    {
        {   /* Client cfg */                    
            PJ_TRUE,        /* DNS SRV */       
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    struct test_session *sess;
    unsigned i;
    int rc = 0;

    PJ_LOG(3,("", "  state progression tests - (%s) (%s)",
              use_ipv6?"IPv6":"IPv4",
              (tp_type==PJ_TURN_TP_UDP)?"UDP":
                (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));
    
    set_server_flag(&test_cfg, use_ipv6, tp_type);
    for (i=0; i<=1; ++i) {
        enum { TIMEOUT = 60 };
        pjlib_state pjlib_state;
        pj_turn_session_info info;
        struct test_result result;
        pj_time_val tstart;

        PJ_LOG(3,("", "   %s DNS SRV resolution",
                      (i==0? "without" : "with")));

        capture_pjlib_state(stun_cfg, &pjlib_state);

        test_cfg.client.enable_dns_srv = i;

        rc = create_test_session(stun_cfg, &test_cfg, &sess);
        if (rc != 0)
            return rc;

        pj_bzero(&info, sizeof(info));

        /* Wait until state is READY */
        pj_gettimeofday(&tstart);
        while (sess->turn_sock) {
            pj_time_val now;

            poll_events(stun_cfg, 10, PJ_FALSE);
            if (sess->turn_sock == NULL) {
                break;
            }
            rc = pj_turn_sock_get_info(sess->turn_sock, &info);
            if (rc!=PJ_SUCCESS)
                break;

            if (info.state >= PJ_TURN_STATE_READY)
                break;

            pj_gettimeofday(&now);
            if (now.sec - tstart.sec > TIMEOUT) {
                PJ_LOG(3,("", "    timed-out"));
                break;
            }
        }

        if (info.state != PJ_TURN_STATE_READY) {
            PJ_LOG(3,("", "    error: state is not READY"));
            destroy_session(sess);
            return -130;
        }

        /* Deallocate */
        pj_turn_sock_destroy(sess->turn_sock);

        /* Wait for couple of seconds.
         * We can't poll the session info since the session may have
         * been destroyed
         */
        poll_events(stun_cfg, 2000, PJ_FALSE);
        sess->turn_sock = NULL;
        pj_memcpy(&result, &sess->result, sizeof(result));
        destroy_session(sess);

        /* Check the result */
        if ((result.state_called & (1<<PJ_TURN_STATE_RESOLVING)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_RESOLVING is not called"));
            return -140;
        }

        if ((result.state_called & (1<<PJ_TURN_STATE_RESOLVED)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_RESOLVED is not called"));
            return -150;
        }

        if ((result.state_called & (1<<PJ_TURN_STATE_ALLOCATING)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_ALLOCATING is not called"));
            return -155;
        }

        if ((result.state_called & (1<<PJ_TURN_STATE_READY)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_READY is not called"));
            return -160;
        }

        if ((result.state_called & (1<<PJ_TURN_STATE_DEALLOCATING)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_DEALLOCATING is not called"));
            return -170;
        }

        if ((result.state_called & (1<<PJ_TURN_STATE_DEALLOCATED)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_DEALLOCATED is not called"));
            return -180;
        }

        if ((result.state_called & (1<<PJ_TURN_STATE_DESTROYING)) == 0) {
            PJ_LOG(3,("", "    error: PJ_TURN_STATE_DESTROYING is not called"));
            return -190;
        }

        poll_events(stun_cfg, 500, PJ_FALSE);
        rc = check_pjlib_state(stun_cfg, &pjlib_state);
        if (rc != 0) {
            PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
            return rc;
        }
    }

    if (use_ipv6)
        rc = state_progression_test(stun_cfg, 0, tp_type);

    return rc;
}


#if USE_TLS && (PJ_SSL_SOCK_IMP != PJ_SSL_SOCK_IMP_SCHANNEL)
/* The test server certificate is self-signed with subjectAltName of
 * "sip.pjsip.lab", "pjsip.lab", and "127.0.0.1", so it does not identify
 * SRV_DOMAIN.
 */
static int tls_verify_server_test(pj_stun_config *stun_cfg)
{
    static const struct {
        const char  *title;
        pj_bool_t    dns_srv;
        pj_bool_t    verify;
        const char  *ca_file;
        pj_bool_t    expect_ready;
    } tests[] = {
        { "trusted, name matches", PJ_FALSE, PJ_TRUE, CERT_CA_FILE, PJ_TRUE },
        { "untrusted", PJ_FALSE, PJ_TRUE, NULL, PJ_FALSE },
        { "trusted, name mismatch", PJ_TRUE, PJ_TRUE, CERT_CA_FILE, PJ_FALSE },
        { "name mismatch, not enforced", PJ_TRUE, PJ_FALSE, CERT_CA_FILE,
          PJ_TRUE },
    };
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    unsigned i;

    PJ_LOG(3,("", "  TLS server verification tests"));

    set_server_flag(&test_cfg, PJ_FALSE, PJ_TURN_TP_TLS);
    for (i = 0; i < PJ_ARRAY_SIZE(tests); ++i) {
        enum { TIMEOUT = 60 };
        struct test_session *sess;
        struct test_result result;
        pj_turn_session_info info;
        pj_time_val tstart;
        int rc;

#if (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_MBEDTLS)
        /* With a CA, this backend verifies and aborts the handshake itself,
         * even when verification is not enforced.
         */
        if (tests[i].ca_file && !tests[i].verify)
            continue;
#endif

        PJ_LOG(3,("", "   %s", tests[i].title));

        test_cfg.client.enable_dns_srv = tests[i].dns_srv;
        test_cfg.client.tls_verify_server = tests[i].verify;
        test_cfg.client.tls_ca_file = tests[i].ca_file;

        rc = create_test_session(stun_cfg, &test_cfg, &sess);
        if (rc != 0)
            return rc;

        pj_bzero(&info, sizeof(info));
        pj_gettimeofday(&tstart);
        while (sess->turn_sock) {
            pj_time_val now;

            poll_events(stun_cfg, 10, PJ_FALSE);
            if (sess->turn_sock == NULL ||
                pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS ||
                info.state >= PJ_TURN_STATE_READY)
            {
                break;
            }

            pj_gettimeofday(&now);
            if (now.sec - tstart.sec > TIMEOUT) {
                PJ_LOG(3,("", "    timed-out"));
                break;
            }
        }

        if (sess->turn_sock)
            pj_turn_sock_destroy(sess->turn_sock);
        poll_events(stun_cfg, 500, PJ_FALSE);
        sess->turn_sock = NULL;
        pj_memcpy(&result, &sess->result, sizeof(result));
        destroy_session(sess);

        if (tests[i].expect_ready) {
            if ((result.state_called & (1<<PJ_TURN_STATE_READY)) == 0) {
                PJ_LOG(3,("", "    error: PJ_TURN_STATE_READY is not called"));
                return -300;
            }
        } else {
            pj_bool_t status_ok;

            if (result.state_called & (1<<PJ_TURN_STATE_READY)) {
                PJ_LOG(3,("", "    error: PJ_TURN_STATE_READY is called"));
                return -310;
            }

            status_ok = (result.last_status == PJNATH_ETURNTLSCERTVERIF);
#if (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_MBEDTLS)
            if (tests[i].ca_file && result.last_status != PJ_SUCCESS)
                status_ok = PJ_TRUE;
#endif
            if (!status_ok) {
                PJ_PERROR(3,("", result.last_status,
                             "    error: unexpected last status"));
                return -320;
            }
        }
    }

    return 0;
}
#endif

/////////////////////////////////////////////////////////////////////

static int destroy_test(pj_stun_config  *stun_cfg,
                        pj_bool_t with_dns_srv,
                        pj_bool_t in_callback,
                        pj_bool_t use_ipv6,
                        pj_turn_tp_type tp_type)
{
    struct test_session_cfg test_cfg = 
    {
        {   /* Client cfg */        
            PJ_TRUE,        /* DNS SRV */   
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    struct test_session *sess;
    int target_state;
    int rc;

    PJ_LOG(3,("", "  destroy test %s %s (%s)",
                  (in_callback? "in callback" : ""),
                  (with_dns_srv? "with DNS srv" : ""),
                  (tp_type==PJ_TURN_TP_UDP)?"UDP":
                    (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    test_cfg.client.enable_dns_srv = with_dns_srv;
    set_server_flag(&test_cfg, use_ipv6, tp_type);    

    for (target_state=PJ_TURN_STATE_RESOLVING; target_state<=PJ_TURN_STATE_READY; ++target_state) {
        enum { TIMEOUT = 60 };
        pjlib_state pjlib_state;
        pj_turn_session_info info;
        pj_time_val tstart;

        capture_pjlib_state(stun_cfg, &pjlib_state);

        PJ_LOG(3,("", "   %s", pj_turn_state_name((pj_turn_state_t)target_state)));

        if (in_callback)
            test_cfg.client.destroy_on_state = target_state;

        rc = create_test_session(stun_cfg, &test_cfg, &sess);
        if (rc != 0)
            return rc;

        if (in_callback) {
            pj_gettimeofday(&tstart);
            rc = 0;
            while (sess->turn_sock) {
                pj_time_val now;

                poll_events(stun_cfg, 100, PJ_FALSE);

                pj_gettimeofday(&now);
                if (now.sec - tstart.sec > TIMEOUT) {
                    rc = -7;
                    break;
                }
            }

        } else {
            pj_gettimeofday(&tstart);
            rc = 0;
            while (sess->turn_sock) {
                pj_time_val now;

                poll_events(stun_cfg, 1, PJ_FALSE);

                pj_turn_sock_get_info(sess->turn_sock, &info);

                if ((int)info.state >= target_state) {
                    pj_turn_sock_destroy(sess->turn_sock);
                    break;
                }

                pj_gettimeofday(&now);
                if (now.sec - tstart.sec > TIMEOUT) {
                    rc = -8;
                    break;
                }
            }
        }


        if (rc != 0) {
            PJ_LOG(3,("", "    error: timeout"));
            return rc;
        }

        poll_events(stun_cfg, 1000, PJ_FALSE);
        destroy_session(sess);

        rc = check_pjlib_state(stun_cfg, &pjlib_state);
        if (rc != 0) {
            PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
            return rc;
        }
    }

    return 0;
}


/////////////////////////////////////////////////////////////////////

/* Verify that a single read carrying the deallocation response followed by
 * another packet does not crash. Processing the response destroys the TURN
 * session synchronously and clears turn_sock->sess, so the next iteration of
 * the packet loop in on_data_read() must not use it.
 */
static int dealloc_multi_pkt_test(pj_stun_config *stun_cfg,
                                  pj_bool_t use_ipv6,
                                  pj_turn_tp_type tp_type)
{
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    enum { TIMEOUT = 60 };
    pjlib_state pjlib_state;
    pj_turn_session_info info;
    struct test_session *sess;
    pj_sockaddr peer_addr;
    pj_time_val tstart;
    struct test_result result;
    int rc;

    PJ_LOG(3,("", "  deallocation with trailing packet test (%s) (%s)",
              use_ipv6?"IPv6":"IPv4",
              (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    set_server_flag(&test_cfg, use_ipv6, tp_type);
    capture_pjlib_state(stun_cfg, &pjlib_state);

    rc = create_test_session(stun_cfg, &test_cfg, &sess);
    if (rc != 0)
        return rc;

    /* Wait until state is READY */
    pj_bzero(&info, sizeof(info));
    pj_gettimeofday(&tstart);
    while (sess->turn_sock) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);
        if (sess->turn_sock == NULL)
            break;

        if (pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS)
            break;

        if (info.state >= PJ_TURN_STATE_READY)
            break;

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > TIMEOUT)
            break;
    }

    if (info.state != PJ_TURN_STATE_READY) {
        PJ_LOG(3,("", "    error: state is not READY"));
        destroy_session(sess);
        return -200;
    }

    /* Bind the channel that the trailing ChannelData packet will use, so
     * that it would actually reach on_rx_data() if it were processed.
     */
    pj_sockaddr_init(GET_AF(use_ipv6), &peer_addr, NULL, 1234);
    if (use_ipv6)
        peer_addr.ipv6.sin6_addr.s6_addr[15] = 1;
    else
        peer_addr.ipv4.sin_addr.s_addr = pj_htonl(0x7f000001);

    rc = pj_turn_sock_bind_channel(sess->turn_sock, &peer_addr,
                                   pj_sockaddr_get_len(&peer_addr));
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to bind channel"));
        destroy_session(sess);
        return -205;
    }
    poll_events(stun_cfg, 1000, PJ_FALSE);

    /* Make the server coalesce a ChannelData packet with the response to
     * the Refresh with LIFETIME=0 that pj_turn_sock_destroy() triggers.
     */
    sess->test_srv->turn_append_data_on_dealloc = PJ_TRUE;

    pj_turn_sock_destroy(sess->turn_sock);
    poll_events(stun_cfg, 2000, PJ_FALSE);
    sess->turn_sock = NULL;
    pj_memcpy(&result, &sess->result, sizeof(result));
    destroy_session(sess);

    if ((result.state_called & (1<<PJ_TURN_STATE_DESTROYING)) == 0) {
        PJ_LOG(3,("", "    error: PJ_TURN_STATE_DESTROYING is not called"));
        return -210;
    }

    /* The trailing packet arrives after the session is gone, so it must be
     * dropped rather than reported to the application.
     */
    if (result.rx_data_cnt != 0) {
        PJ_LOG(3,("", "    error: trailing packet was not dropped"));
        return -220;
    }

    poll_events(stun_cfg, 500, PJ_FALSE);
    rc = check_pjlib_state(stun_cfg, &pjlib_state);
    if (rc != 0) {
        PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
        return rc;
    }

    return 0;
}


/////////////////////////////////////////////////////////////////////

static pj_status_t chdata_on_send_pkt(pj_turn_session *sess,
                                      const pj_uint8_t *pkt,
                                      unsigned pkt_len,
                                      const pj_sockaddr_t *dst_addr,
                                      unsigned addr_len)
{
    PJ_UNUSED_ARG(sess);
    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(pkt_len);
    PJ_UNUSED_ARG(dst_addr);
    PJ_UNUSED_ARG(addr_len);
    return PJ_SUCCESS;
}

/* A ChannelData message is padded to a multiple of four bytes and the padding
 * is not counted in its length field, so a stream read that stops inside the
 * padding does not hold a complete message yet. Verify that the session then
 * asks for the rest instead of reporting more bytes consumed than it was
 * given, which would drop the padding and leave the parser out of step with
 * the sender for the rest of the connection.
 */
static int chdata_padding_test(pj_stun_config *stun_cfg,
                               pj_turn_tp_type tp_type)
{
    pj_turn_session_cb cb;
    pj_turn_session *sess = NULL;
    pj_turn_session_on_rx_pkt_param prm;
    pj_uint8_t pkt[12];
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,("", "  ChannelData padding test (%s)",
              (tp_type==PJ_TURN_TP_UDP)?"UDP":
                (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    pj_bzero(&cb, sizeof(cb));
    cb.on_send_pkt = &chdata_on_send_pkt;

    status = pj_turn_session_create(stun_cfg, "chdata", pj_AF_INET(),
                                    tp_type, NULL, &cb, 0, NULL, &sess);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create TURN session", status);
        return -400;
    }

    /* Channel 0x4000 with a five byte payload, so the padded message is
     * twelve bytes long. Feed the first nine of them, i.e. everything but
     * the three padding bytes.
     */
    pj_bzero(pkt, sizeof(pkt));
    pkt[0] = 0x40;
    pkt[1] = 0x00;
    pkt[2] = 0x00;
    pkt[3] = 0x05;

    pj_bzero(&prm, sizeof(prm));
    prm.pkt = pkt;
    prm.pkt_len = 9;
    prm.parsed_len = prm.pkt_len;
    pj_turn_session_on_rx_pkt2(sess, &prm);

    if (tp_type == PJ_TURN_TP_UDP) {
        /* The padding is optional over a datagram, so the message is whole
         * and no more than the datagram itself may be consumed.
         */
        if (prm.parsed_len != 9) {
            PJ_LOG(3,("", "    error: %u of 9 bytes reported as parsed",
                      (unsigned)prm.parsed_len));
            rc = -410;
            goto on_return;
        }
    } else if (prm.parsed_len != 0) {
        PJ_LOG(3,("", "    error: incomplete ChannelData reported as %u of "
                      "9 bytes parsed", (unsigned)prm.parsed_len));
        rc = -420;
        goto on_return;
    }

    /* With the padding there too the whole message is consumed at once. */
    prm.pkt_len = sizeof(pkt);
    prm.parsed_len = prm.pkt_len;
    pj_turn_session_on_rx_pkt2(sess, &prm);

    if (prm.parsed_len != sizeof(pkt)) {
        PJ_LOG(3,("", "    error: %u of %u bytes reported as parsed",
                  (unsigned)prm.parsed_len, (unsigned)sizeof(pkt)));
        rc = -430;
    }

on_return:
    pj_turn_session_destroy(sess, PJ_SUCCESS);
    poll_events(stun_cfg, 100, PJ_FALSE);
    return rc;
}


/////////////////////////////////////////////////////////////////////

/* The number of bytes consumed was reported back to the caller only when the
 * session accepted the message, so a ChannelData the session rejects, such as
 * one on a channel that was never bound, left the caller's own guess standing
 * and whatever followed it in the buffer was discarded. On a stream that puts
 * the parser out of step with the sender for the rest of the connection.
 */
static int chdata_rejected_test(pj_stun_config *stun_cfg,
                                pj_turn_tp_type tp_type)
{
    pj_turn_session_cb cb;
    pj_turn_session *sess = NULL;
    pj_uint8_t pkt[16];
    pj_size_t parsed_len;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,("", "  ChannelData rejected message test (%s)",
              (tp_type==PJ_TURN_TP_UDP)?"UDP":
                (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    pj_bzero(&cb, sizeof(cb));
    cb.on_send_pkt = &chdata_on_send_pkt;

    status = pj_turn_session_create(stun_cfg, "chdata", pj_AF_INET(),
                                    tp_type, NULL, &cb, 0, NULL, &sess);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create TURN session", status);
        return -440;
    }

    /* Channel 0x4000 was never bound, so its twelve byte message is rejected.
     * The four bytes behind it are the start of the next one.
     */
    pj_bzero(pkt, sizeof(pkt));
    pkt[0] = 0x40;
    pkt[1] = 0x00;
    pkt[2] = 0x00;
    pkt[3] = 0x05;

    parsed_len = sizeof(pkt);
    status = pj_turn_session_on_rx_pkt(sess, pkt, sizeof(pkt), &parsed_len);

    if (status != PJ_ENOTFOUND) {
        PJ_PERROR(3,("", status,
                     "    error: expected PJ_ENOTFOUND, status is"));
        rc = -450;
        goto on_return;
    }

    if (parsed_len != 12) {
        PJ_LOG(3,("", "    error: %u of %u bytes reported as parsed",
                  (unsigned)parsed_len, (unsigned)sizeof(pkt)));
        rc = -460;
    }

on_return:
    pj_turn_session_destroy(sess, PJ_SUCCESS);
    poll_events(stun_cfg, 100, PJ_FALSE);
    return rc;
}


/////////////////////////////////////////////////////////////////////

/* A ChannelData that arrives split inside its four byte padding is not a
 * complete message yet, so a stream client has to hold on to it and wait for
 * the rest. The server sends the first nine of the twelve bytes, and then the
 * padding followed by another complete ChannelData, each piece after a
 * ChannelData of our own so that it lands in a read of its own. Both messages
 * must reach the application.
 */
static int chdata_split_pad_test(pj_stun_config *stun_cfg,
                                 pj_bool_t use_ipv6,
                                 pj_turn_tp_type tp_type)
{
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    enum { TIMEOUT = 60 };
    pjlib_state pjlib_state;
    pj_turn_session_info info;
    struct test_session *sess;
    struct test_result result;
    pj_sockaddr peer_addr;
    pj_time_val tstart;
    int rc;

    PJ_LOG(3,("", "  ChannelData split padding test (%s) (%s)",
              use_ipv6?"IPv6":"IPv4",
              (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    set_server_flag(&test_cfg, use_ipv6, tp_type);
    capture_pjlib_state(stun_cfg, &pjlib_state);

    rc = create_test_session(stun_cfg, &test_cfg, &sess);
    if (rc != 0)
        return rc;

    /* Wait until state is READY */
    pj_bzero(&info, sizeof(info));
    pj_gettimeofday(&tstart);
    while (sess->turn_sock) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);
        if (sess->turn_sock == NULL)
            break;

        if (pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS)
            break;

        if (info.state >= PJ_TURN_STATE_READY)
            break;

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > TIMEOUT)
            break;
    }

    if (info.state != PJ_TURN_STATE_READY) {
        PJ_LOG(3,("", "    error: state is not READY"));
        destroy_session(sess);
        return -500;
    }

    pj_sockaddr_init(GET_AF(use_ipv6), &peer_addr, NULL, 1234);
    if (use_ipv6)
        peer_addr.ipv6.sin6_addr.s6_addr[15] = 1;
    else
        peer_addr.ipv4.sin_addr.s_addr = pj_htonl(0x7f000001);

    /* Install the permission up front, so that the data sent below goes out
     * as a lone ChannelData with no CreatePermission exchange in between.
     */
    rc = pj_turn_sock_set_perm(sess->turn_sock, 1, &peer_addr, 0);
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to set permission"));
        destroy_session(sess);
        return -505;
    }
    poll_events(stun_cfg, 1000, PJ_FALSE);

    rc = pj_turn_sock_bind_channel(sess->turn_sock, &peer_addr,
                                   pj_sockaddr_get_len(&peer_addr));
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to bind channel"));
        destroy_session(sess);
        return -510;
    }
    poll_events(stun_cfg, 1000, PJ_FALSE);

    /* Each ChannelData we relay is the server's cue to send the next piece
     * of the split one back.
     */
    sess->test_srv->turn_split_pad_on_data = PJ_TRUE;

    pj_turn_sock_sendto(sess->turn_sock, (const pj_uint8_t*)"ping", 4,
                        &peer_addr, pj_sockaddr_get_len(&peer_addr));
    poll_events(stun_cfg, 1000, PJ_FALSE);

    pj_turn_sock_sendto(sess->turn_sock, (const pj_uint8_t*)"pong", 4,
                        &peer_addr, pj_sockaddr_get_len(&peer_addr));
    poll_events(stun_cfg, 1000, PJ_FALSE);

    /* Let the deallocation run its course before the session goes away, or
     * the state callback lands on a released pool.
     */
    pj_turn_sock_destroy(sess->turn_sock);
    poll_events(stun_cfg, 2000, PJ_FALSE);
    sess->turn_sock = NULL;
    pj_memcpy(&result, &sess->result, sizeof(result));
    destroy_session(sess);

    if (result.rx_data_cnt != 2) {
        PJ_LOG(3,("", "    error: %u of 2 ChannelData packets received",
                  result.rx_data_cnt));
        return -520;
    }

    poll_events(stun_cfg, 500, PJ_FALSE);
    rc = check_pjlib_state(stun_cfg, &pjlib_state);
    if (rc != 0) {
        PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
        return rc;
    }

    return 0;
}


/////////////////////////////////////////////////////////////////////

/* A ChannelData whose framed length is larger than the read buffer can never
 * arrive in full, so holding its fragment back would fill the buffer up and
 * stall the connection for good. The session must give up on it with
 * PJ_ETOOBIG instead of waiting.
 */
static int chdata_oversized_test(pj_stun_config *stun_cfg,
                                 pj_bool_t use_ipv6,
                                 pj_turn_tp_type tp_type)
{
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    enum { TIMEOUT = 60 };
    pjlib_state pjlib_state;
    pj_turn_session_info info;
    struct test_session *sess;
    struct test_result result;
    pj_sockaddr peer_addr;
    pj_time_val tstart;
    int rc;

    PJ_LOG(3,("", "  ChannelData oversized test (%s) (%s)",
              use_ipv6?"IPv6":"IPv4",
              (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    set_server_flag(&test_cfg, use_ipv6, tp_type);
    capture_pjlib_state(stun_cfg, &pjlib_state);

    rc = create_test_session(stun_cfg, &test_cfg, &sess);
    if (rc != 0)
        return rc;

    /* Wait until state is READY */
    pj_bzero(&info, sizeof(info));
    pj_gettimeofday(&tstart);
    while (sess->turn_sock) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);
        if (sess->turn_sock == NULL)
            break;

        if (pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS)
            break;

        if (info.state >= PJ_TURN_STATE_READY)
            break;

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > TIMEOUT)
            break;
    }

    if (info.state != PJ_TURN_STATE_READY) {
        PJ_LOG(3,("", "    error: state is not READY"));
        destroy_session(sess);
        return -600;
    }

    pj_sockaddr_init(GET_AF(use_ipv6), &peer_addr, NULL, 1234);
    if (use_ipv6)
        peer_addr.ipv6.sin6_addr.s6_addr[15] = 1;
    else
        peer_addr.ipv4.sin_addr.s_addr = pj_htonl(0x7f000001);

    rc = pj_turn_sock_set_perm(sess->turn_sock, 1, &peer_addr, 0);
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to set permission"));
        destroy_session(sess);
        return -605;
    }
    poll_events(stun_cfg, 1000, PJ_FALSE);

    rc = pj_turn_sock_bind_channel(sess->turn_sock, &peer_addr,
                                   pj_sockaddr_get_len(&peer_addr));
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to bind channel"));
        destroy_session(sess);
        return -610;
    }
    poll_events(stun_cfg, 1000, PJ_FALSE);

    /* The ChannelData we relay is the server's cue to announce one that is
     * too large for us to ever receive.
     */
    sess->test_srv->turn_oversized_on_data = PJ_TRUE;

    pj_turn_sock_sendto(sess->turn_sock, (const pj_uint8_t*)"ping", 4,
                        &peer_addr, pj_sockaddr_get_len(&peer_addr));
    poll_events(stun_cfg, 2000, PJ_FALSE);

    if (sess->turn_sock)
        pj_turn_sock_destroy(sess->turn_sock);
    poll_events(stun_cfg, 2000, PJ_FALSE);
    sess->turn_sock = NULL;
    pj_memcpy(&result, &sess->result, sizeof(result));
    destroy_session(sess);

    if ((result.state_called & (1<<PJ_TURN_STATE_DESTROYING)) == 0) {
        PJ_LOG(3,("", "    error: PJ_TURN_STATE_DESTROYING is not called"));
        return -620;
    }

    if (result.last_status != PJ_ETOOBIG) {
        PJ_PERROR(3,("", result.last_status,
                     "    error: expected PJ_ETOOBIG, last status is"));
        return -630;
    }

    poll_events(stun_cfg, 500, PJ_FALSE);
    rc = check_pjlib_state(stun_cfg, &pjlib_state);
    if (rc != 0) {
        PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
        return rc;
    }

    return 0;
}


/////////////////////////////////////////////////////////////////////

/* Verify that destroying the socket from on_rx_data() stops any further data
 * from being reported to the application. Destroying an allocated session is
 * graceful, so turn_sock->sess stays set and packets keep being parsed until
 * the deallocation completes, which means the session alone cannot tell us
 * whether the application still wants the data.
 */
static int destroy_in_rx_data_test(pj_stun_config *stun_cfg,
                                   pj_bool_t use_ipv6,
                                   pj_turn_tp_type tp_type,
                                   pj_bool_t split)
{
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    enum { TIMEOUT = 60 };
    pjlib_state pjlib_state;
    pj_turn_session_info info;
    struct test_session *sess;
    pj_sockaddr peer_addr;
    pj_time_val tstart;
    struct test_result result;
    int rc;

    PJ_LOG(3,("", "  destroy in on_rx_data test, %s (%s) (%s)",
              split? "split send" : "single send",
              use_ipv6?"IPv6":"IPv4",
              (tp_type==PJ_TURN_TP_TCP)?"TCP":"TLS"));

    set_server_flag(&test_cfg, use_ipv6, tp_type);
    capture_pjlib_state(stun_cfg, &pjlib_state);

    rc = create_test_session(stun_cfg, &test_cfg, &sess);
    if (rc != 0)
        return rc;

    /* Wait until state is READY */
    pj_bzero(&info, sizeof(info));
    pj_gettimeofday(&tstart);
    while (sess->turn_sock) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);
        if (sess->turn_sock == NULL)
            break;

        if (pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS)
            break;

        if (info.state >= PJ_TURN_STATE_READY)
            break;

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > TIMEOUT)
            break;
    }

    if (info.state != PJ_TURN_STATE_READY) {
        PJ_LOG(3,("", "    error: state is not READY"));
        destroy_session(sess);
        return -230;
    }

    /* The server sends two ChannelData packets along with the ChannelBind
     * response, and we destroy the socket while handling the first one. In
     * split mode the second one is sent separately, so that it is likely to
     * arrive in a later read, which the delivery check must cover too.
     */
    sess->destroy_on_rx_data = PJ_TRUE;
    sess->test_srv->turn_append_data_on_chbind = PJ_TRUE;
    sess->test_srv->turn_split_data_on_chbind = split;

    pj_sockaddr_init(GET_AF(use_ipv6), &peer_addr, NULL, 1234);
    if (use_ipv6)
        peer_addr.ipv6.sin6_addr.s6_addr[15] = 1;
    else
        peer_addr.ipv4.sin_addr.s_addr = pj_htonl(0x7f000001);

    rc = pj_turn_sock_bind_channel(sess->turn_sock, &peer_addr,
                                   pj_sockaddr_get_len(&peer_addr));
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to bind channel"));
        destroy_session(sess);
        return -235;
    }

    poll_events(stun_cfg, 2000, PJ_FALSE);
    sess->turn_sock = NULL;
    pj_memcpy(&result, &sess->result, sizeof(result));
    destroy_session(sess);

    /* Only the first of the two packets may be reported */
    if (result.rx_data_cnt != 1) {
        PJ_LOG(3,("", "    error: expecting 1 rx data, got %d",
                  result.rx_data_cnt));
        return -240;
    }

    /* The graceful deallocation must still have completed, which means the
     * loop kept processing the Refresh response of a shutting down socket.
     */
    if ((result.state_called & (1<<PJ_TURN_STATE_DESTROYING)) == 0) {
        PJ_LOG(3,("", "    error: PJ_TURN_STATE_DESTROYING is not called"));
        return -250;
    }

    poll_events(stun_cfg, 500, PJ_FALSE);
    rc = check_pjlib_state(stun_cfg, &pjlib_state);
    if (rc != 0) {
        PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
        return rc;
    }

    return 0;
}


/////////////////////////////////////////////////////////////////////

/* ConnectionBind result (RFC 6062) is reported, and the data connection
 * may be released while its read is being handled. With stale_nonce, the
 * request is retried after a 438 and the retry times out.
 */
static int conn_bind_test(pj_stun_config *stun_cfg,
                          pj_bool_t use_ipv6,
                          pj_bool_t accept_bind,
                          pj_bool_t stale_nonce)
{
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF,         /* Destroy on state */
            PJ_FALSE,       /* TLS verify server */
            NULL,           /* TLS CA file */
            PJ_TRUE         /* TCP peer connection */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    enum { TIMEOUT = 60 };
    pj_turn_session_info info;
    struct test_session *sess;
    pj_sockaddr peer_addr, connect_addr;
    pj_time_val tstart;
    int rc;

    PJ_LOG(3,("", "  ConnectionBind %s test (%s)",
              stale_nonce? "stale nonce" : (accept_bind?"success":"failure"),
              use_ipv6?"IPv6":"IPv4"));

    set_server_flag(&test_cfg, use_ipv6, PJ_TURN_TP_TCP);

    rc = create_test_session(stun_cfg, &test_cfg, &sess);
    if (rc != 0)
        return rc;

    sess->test_srv->turn_respond_connect = PJ_TRUE;
    sess->test_srv->turn_accept_conn_bind = accept_bind;
    sess->test_srv->turn_stale_conn_bind = stale_nonce;
    sess->destroy_on_conn_status = accept_bind;

    /* Wait until state is READY */
    pj_bzero(&info, sizeof(info));
    pj_gettimeofday(&tstart);
    while (sess->turn_sock) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);
        if (sess->turn_sock == NULL)
            break;

        if (pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS)
            break;

        if (info.state >= PJ_TURN_STATE_READY)
            break;

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > TIMEOUT)
            break;
    }

    if (info.state != PJ_TURN_STATE_READY) {
        PJ_LOG(3,("", "    error: state is not READY"));
        destroy_session(sess);
        return -300;
    }

    pj_sockaddr_init(GET_AF(use_ipv6), &peer_addr, NULL, 1234);
    if (use_ipv6)
        peer_addr.ipv6.sin6_addr.s6_addr[15] = 1;
    else
        peer_addr.ipv4.sin_addr.s_addr = pj_htonl(0x7f000001);

    rc = pj_turn_sock_connect(sess->turn_sock, &peer_addr,
                              pj_sockaddr_get_len(&peer_addr));
    if (rc != PJ_SUCCESS) {
        PJ_LOG(3,("", "    error: unable to connect to peer"));
        destroy_session(sess);
        return -310;
    }

    /* The caller may reuse its peer address once connect returns */
    pj_sockaddr_cp(&connect_addr, &peer_addr);
    pj_sockaddr_set_port(&peer_addr, 4321);

    /* Connect succeeds, then the server answers the data connection's
     * ConnectionBind.
     */
    pj_gettimeofday(&tstart);
    while (sess->result.conn_status_cnt == 0) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > 5)
            break;
    }

    if (sess->result.conn_status_cnt != 1 ||
        (sess->result.last_conn_status == PJ_SUCCESS) != accept_bind)
    {
        PJ_LOG(3,("", "    error: expecting ConnectionBind %s, got %d "
                  "status report(s), last status %d",
                  accept_bind?"success":"failure",
                  sess->result.conn_status_cnt,
                  sess->result.last_conn_status));
        destroy_session(sess);
        return -320;
    }

    if (pj_sockaddr_cmp(&sess->result.last_conn_peer, &connect_addr) != 0) {
        char addr1[PJ_INET6_ADDRSTRLEN+10], addr2[PJ_INET6_ADDRSTRLEN+10];

        PJ_LOG(3,("", "    error: connection status for peer %s, "
                  "expecting %s",
                  pj_sockaddr_print(&sess->result.last_conn_peer, addr1,
                                    sizeof(addr1), 3),
                  pj_sockaddr_print(&connect_addr, addr2, sizeof(addr2), 3)));
        destroy_session(sess);
        return -325;
    }

    if (stale_nonce &&
        (sess->test_srv->turn_stat.rx_conn_bind_cnt != 2 ||
         sess->result.last_conn_id != 1))
    {
        PJ_LOG(3,("", "    error: expecting a retried ConnectionBind for "
                  "connection 1, got %u request(s), connection %u",
                  sess->test_srv->turn_stat.rx_conn_bind_cnt,
                  sess->result.last_conn_id));
        destroy_session(sess);
        return -330;
    }

    /* Wait for the graceful deallocation before releasing the session */
    if (!sess->destroy_called) {
        sess->destroy_called = PJ_TRUE;
        pj_turn_sock_destroy(sess->turn_sock);
    }
    pj_gettimeofday(&tstart);
    while (sess->turn_sock) {
        pj_time_val now;

        poll_events(stun_cfg, 10, PJ_FALSE);

        pj_gettimeofday(&now);
        if (now.sec - tstart.sec > TIMEOUT)
            break;
    }

    destroy_session(sess);
    poll_events(stun_cfg, 500, PJ_FALSE);
    return 0;
}


/////////////////////////////////////////////////////////////////////

/////////////////////////////////////////////////////////////////////

/* The resolver is destroyed, without notifying its queries, while the
 * TURN session is resolving the server: the session doesn't wait for a DNS
 * answer which never comes.
 */
static int resolver_gone_test(pj_stun_config *stun_cfg,
                              pj_bool_t destroy_sock_first)
{
    pj_str_t domain = pj_str("turn.example.test");
    pj_str_t ns = pj_str("127.0.0.1");
    pj_dns_resolver *resolver = NULL;
    pj_turn_sock *turn_sock = NULL;
    pj_sock_t ns_sock = PJ_INVALID_SOCKET;
    pj_turn_sock_cb turn_sock_cb;
    pj_turn_session_info info;
    pj_stun_auth_cred cred;
    pj_sockaddr_in ns_addr;
    pjlib_state pjlib_state;
    pj_uint16_t ns_port;
    int namelen = sizeof(ns_addr);
    int rc = 0;

    PJ_LOG(3,("", "  resolver destroyed while resolving test (%s first)",
                  destroy_sock_first? "socket" : "resolver"));

    capture_pjlib_state(stun_cfg, &pjlib_state);

    /* A nameserver which doesn't answer */
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &ns_sock),
                    NULL, {rc = -400; goto on_return;});
    pj_sockaddr_in_init(&ns_addr, &ns, 0);
    PJ_TEST_SUCCESS(pj_sock_bind(ns_sock, &ns_addr, sizeof(ns_addr)), NULL,
                    {rc = -401; goto on_return;});
    PJ_TEST_SUCCESS(pj_sock_getsockname(ns_sock, &ns_addr, &namelen), NULL,
                    {rc = -402; goto on_return;});
    ns_port = pj_ntohs(ns_addr.sin_port);

    PJ_TEST_SUCCESS(pj_dns_resolver_create(mem, "resolver", 0,
                                           stun_cfg->timer_heap,
                                           stun_cfg->ioqueue, &resolver),
                    NULL, {rc = -403; goto on_return;});
    PJ_TEST_SUCCESS(pj_dns_resolver_set_ns(resolver, 1, &ns, &ns_port), NULL,
                    {rc = -404; goto on_return;});

    pj_bzero(&turn_sock_cb, sizeof(turn_sock_cb));
    PJ_TEST_SUCCESS(pj_turn_sock_create(stun_cfg, pj_AF_INET(),
                                        PJ_TURN_TP_UDP, &turn_sock_cb, NULL,
                                        NULL, &turn_sock),
                    NULL, {rc = -405; goto on_return;});

    pj_bzero(&cred, sizeof(cred));
    cred.type = PJ_STUN_AUTH_CRED_STATIC;
    cred.data.static_cred.realm = pj_str(SRV_DOMAIN);
    cred.data.static_cred.username = pj_str(TURN_USERNAME);
    cred.data.static_cred.data_type = PJ_STUN_PASSWD_PLAIN;
    cred.data.static_cred.data = pj_str(TURN_PASSWD);

    PJ_TEST_SUCCESS(pj_turn_sock_alloc(turn_sock, &domain, 3478, resolver,
                                       &cred, NULL),
                    NULL, {rc = -406; goto on_return;});
    PJ_TEST_SUCCESS(pj_turn_sock_get_info(turn_sock, &info), NULL,
                    {rc = -407; goto on_return;});
    PJ_TEST_EQ(info.state, PJ_TURN_STATE_RESOLVING, NULL,
               {rc = -408; goto on_return;});

    if (destroy_sock_first) {
        pj_turn_sock_destroy(turn_sock);
        turn_sock = NULL;
    }
    pj_dns_resolver_destroy(resolver, PJ_FALSE);
    resolver = NULL;

on_return:
    if (turn_sock)
        pj_turn_sock_destroy(turn_sock);
    if (resolver)
        pj_dns_resolver_destroy(resolver, PJ_FALSE);
    poll_events(stun_cfg, 1000, PJ_FALSE);
    if (ns_sock != PJ_INVALID_SOCKET)
        pj_sock_close(ns_sock);

    if (rc == 0) {
        rc = check_pjlib_state(stun_cfg, &pjlib_state);
        if (rc != 0)
            PJ_LOG(3,("", "    error: memory/timer-heap leak detected"));
    }
    return rc;
}


/*
 * A ConnectionAttempt indication is only meaningful for TCP peers
 * (RFC 6062). One sent by anyone to the socket of a UDP allocation
 * must be ignored.
 */
static int conn_attempt_udp_test(pj_stun_config *stun_cfg,
                                 pj_bool_t use_ipv6)
{
    struct test_session_cfg test_cfg =
    {
        {   /* Client cfg */
            PJ_FALSE,       /* DNS SRV */
            0xFFFF          /* Destroy on state */
        },
        {   /* Server cfg */
            0xFFFFFFFF,     /* flags */
            PJ_TRUE,        /* respond to allocate  */
            PJ_TRUE         /* respond to refresh   */
        }
    };
    struct test_session *sess;
    pj_turn_session_info info;
    pj_pool_t *pool = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_stun_msg *msg;
    pj_sockaddr peer_addr;
    pj_uint8_t buf[128];
    pj_size_t len;
    pj_ssize_t sent;
    pj_time_val tstart, now;
    int rc;

    PJ_LOG(3,("", "  ConnectionAttempt on UDP allocation"));

    set_server_flag(&test_cfg, use_ipv6, PJ_TURN_TP_UDP);
    rc = create_test_session(stun_cfg, &test_cfg, &sess);
    if (rc != 0)
        return rc;

    pj_bzero(&info, sizeof(info));
    pj_gettimeofday(&tstart);
    do {
        poll_events(stun_cfg, 10, PJ_FALSE);
        if (!sess->turn_sock ||
            pj_turn_sock_get_info(sess->turn_sock, &info) != PJ_SUCCESS)
        {
            break;
        }
        pj_gettimeofday(&now);
    } while (info.state < PJ_TURN_STATE_READY && now.sec - tstart.sec < 60);
    PJ_TEST_EQ(info.state, PJ_TURN_STATE_READY, "allocation is not READY",
               {rc = -1310; goto on_return;});

    /* Not sent by the TURN server, and not authenticated */
    pool = pj_pool_create(mem, "connattempt", 512, 512, NULL);
    pj_sockaddr_init(GET_AF(use_ipv6), &peer_addr, NULL, 1234);
    PJ_TEST_SUCCESS(pj_stun_msg_create(pool,
                                       PJ_STUN_CONNECTION_ATTEMPT_INDICATION,
                                       PJ_STUN_MAGIC, NULL, &msg),
                    NULL, {rc = -1320; goto on_return;});
    PJ_TEST_SUCCESS(pj_stun_msg_add_uint_attr(pool, msg,
                                              PJ_STUN_ATTR_CONNECTION_ID, 1),
                    NULL, {rc = -1321; goto on_return;});
    PJ_TEST_SUCCESS(pj_stun_msg_add_sockaddr_attr(pool, msg,
                                        PJ_STUN_ATTR_XOR_PEER_ADDR, PJ_TRUE,
                                        &peer_addr,
                                        pj_sockaddr_get_len(&peer_addr)),
                    NULL, {rc = -1322; goto on_return;});
    PJ_TEST_SUCCESS(pj_stun_msg_encode(msg, buf, sizeof(buf), 0, NULL, &len),
                    NULL, {rc = -1323; goto on_return;});

    PJ_TEST_SUCCESS(pj_sock_socket(GET_AF(use_ipv6), pj_SOCK_DGRAM(), 0,
                                   &sock),
                    NULL, {rc = -1330; goto on_return;});
    sent = (pj_ssize_t)len;
    PJ_TEST_SUCCESS(pj_sock_sendto(sock, buf, &sent, 0, &info.mapped_addr,
                                   pj_sockaddr_get_len(&info.mapped_addr)),
                    NULL, {rc = -1331; goto on_return;});

    poll_events(stun_cfg, 500, PJ_FALSE);

    PJ_TEST_TRUE(sess->turn_sock != NULL, "TURN socket is gone",
                 {rc = -1340; goto on_return;});
    PJ_TEST_SUCCESS(pj_turn_sock_get_info(sess->turn_sock, &info), NULL,
                    {rc = -1341; goto on_return;});
    PJ_TEST_EQ(info.state, PJ_TURN_STATE_READY, "allocation is not READY",
               {rc = -1342; goto on_return;});
    PJ_TEST_EQ(sess->result.conn_status_cnt, 0, NULL,
               {rc = -1343; goto on_return;});

on_return:
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (pool)
        pj_pool_release(pool);
    if (sess->turn_sock) {
        sess->destroy_called = PJ_TRUE;
        pj_turn_sock_destroy(sess->turn_sock);
        poll_events(stun_cfg, 1000, PJ_FALSE);
        sess->turn_sock = NULL;
    }
    destroy_session(sess);
    return rc;
}


int turn_sock_test(void *p)
{
    unsigned n = (int)(intptr_t)p;
    app_sess_t app_sess;
    pj_turn_tp_type tp_type = PJ_TURN_TP_UDP;
    int i, rc = 0;

    if ((n == 2) && !USE_TLS)
        return 0;

    switch (n) {
    case 0:
        tp_type = PJ_TURN_TP_UDP;
        break;
    case 1:
        tp_type = PJ_TURN_TP_TCP;
        break;
    case 2:
        tp_type = PJ_TURN_TP_TLS;
        break;
    default:
        PJ_TEST_LTE(n, 2, NULL, return -1);
    }

    rc = create_stun_config(&app_sess);
    if (rc != PJ_SUCCESS) {
        return -2;
    }

    rc = chdata_padding_test(&app_sess.stun_cfg, tp_type);
    if (rc != 0)
        goto on_return;

    rc = chdata_rejected_test(&app_sess.stun_cfg, tp_type);
    if (rc != 0)
        goto on_return;

    rc = state_progression_test(&app_sess.stun_cfg, USE_IPV6, tp_type);
    if (rc != 0) 
        goto on_return;

#if USE_TLS && (PJ_SSL_SOCK_IMP != PJ_SSL_SOCK_IMP_SCHANNEL)
    if (tp_type == PJ_TURN_TP_TLS) {
        rc = tls_verify_server_test(&app_sess.stun_cfg);
        if (rc != 0)
            goto on_return;
    }
#endif

    for (i=0; i<=1; ++i) {
        int j;
        for (j=0; j<=1; ++j) {
            rc = destroy_test(&app_sess.stun_cfg, i, j, USE_IPV6, tp_type);
            if (rc != 0)
                goto on_return;
        }
    }

    if (tp_type == PJ_TURN_TP_UDP) {
        for (i=0; i<=1; ++i) {
            rc = resolver_gone_test(&app_sess.stun_cfg, i);
            if (rc != 0)
                goto on_return;
        }

        rc = conn_attempt_udp_test(&app_sess.stun_cfg, USE_IPV6);
        if (rc != 0)
            goto on_return;
    }

    /* Only stream transports can deliver more than one packet in a read */
    if (tp_type != PJ_TURN_TP_UDP) {
        rc = dealloc_multi_pkt_test(&app_sess.stun_cfg, USE_IPV6, tp_type);
        if (rc != 0)
            goto on_return;

        rc = chdata_split_pad_test(&app_sess.stun_cfg, USE_IPV6, tp_type);
        if (rc != 0)
            goto on_return;

        rc = chdata_oversized_test(&app_sess.stun_cfg, USE_IPV6, tp_type);
        if (rc != 0)
            goto on_return;

        for (i=0; i<=1; ++i) {
            rc = destroy_in_rx_data_test(&app_sess.stun_cfg, USE_IPV6,
                                         tp_type, i);
            if (rc != 0)
                goto on_return;
        }
    }

    /* TCP peer connections (RFC 6062) need TCP to the server */
    if (tp_type == PJ_TURN_TP_TCP) {
        rc = conn_bind_test(&app_sess.stun_cfg, USE_IPV6, PJ_FALSE,
                            PJ_FALSE);
        if (rc != 0)
            goto on_return;

        rc = conn_bind_test(&app_sess.stun_cfg, USE_IPV6, PJ_TRUE, PJ_FALSE);
        if (rc != 0)
            goto on_return;

        rc = conn_bind_test(&app_sess.stun_cfg, USE_IPV6, PJ_FALSE, PJ_TRUE);
        if (rc != 0)
            goto on_return;
    }

on_return:
    destroy_stun_config(&app_sess);
    return rc;
}

