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
#include <pjsip.h>
#include <pjlib.h>

#define THIS_FILE   "transport_tcp_test.c"


/*
 * TCP transport test.
 */
#if PJ_HAS_TCP

static pj_status_t multi_listener_test(pjsip_tpfactory *factory[],
                                       unsigned num_factory,
                                       pjsip_transport *tp[],
                                       unsigned *num_tp)
{
    pj_status_t status;
    unsigned i = 0;
    pjsip_transport *tcp;
    pjsip_tpfactory *tpfactory = NULL;
    pj_sockaddr_in rem_addr;
    pjsip_tpselector tp_sel;
    unsigned ntp = 0;

    for (;i<num_factory;++i)
    {
        /* Start TCP listener on arbitrary port. */
        status = pjsip_tcp_transport_start(endpt, NULL, 1, &tpfactory);
        if (status != PJ_SUCCESS) {
            app_perror("   Error: unable to start TCP transport", status);
            return -10;
        }

        factory[i] = tpfactory;
    }

    /* Get the last listener address */
    status = pj_sockaddr_in_init(&rem_addr, &tpfactory->addr_name.host,
                                 (pj_uint16_t)tpfactory->addr_name.port);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: possibly invalid TCP address name", status);
        return -11;
    }

    /* Acquire transport without selector. */
    status = pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_TCP,
                                           &rem_addr, sizeof(rem_addr),
                                           NULL, &tcp);
    if (status != PJ_SUCCESS || tcp == NULL) {
        app_perror("   Error: unable to acquire TCP transport", status);
        return -12;
    }
    tp[ntp++] = tcp;

    /* After pjsip_endpt_acquire_transport, TCP transport must have
     * reference counter 1.
     */
    if (pj_atomic_get(tcp->ref_cnt) != 1)
        return -13;

    /* Acquire with the same remote address, should return the same tp. */
    status = pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_TCP,
                                           &rem_addr, sizeof(rem_addr),
                                           NULL, &tcp);
    if (status != PJ_SUCCESS || tcp == NULL) {
        app_perror("   Error: unable to acquire TCP transport", status);
        return -14;
    }

    /* Should return existing transport. */
    if (tp[ntp-1] != tcp) {
        return -15;
    }

    /* Using the same TCP transport, it must have reference counter 2.
     */
    if (pj_atomic_get(tcp->ref_cnt) != 2)
        return -16;

    /* Decrease the reference. */
    pjsip_transport_dec_ref(tcp);

    /* Test basic transport attributes */
    status = generic_transport_test(tcp);
    if (status != PJ_SUCCESS)
        return status;

    /* Check again that reference counter is 1. */
    if (pj_atomic_get(tcp->ref_cnt) != 1)
        return -17;

    /* Acquire transport test with selector. */
    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_LISTENER;
    tp_sel.u.listener = factory[num_factory/2];
    /* Connect to another listener of ours rather than to an outside
     * address: a loopback-only host refuses the latter at once.
     */
    pj_sockaddr_in_init(&rem_addr, &factory[1]->addr_name.host,
                        (pj_uint16_t)factory[1]->addr_name.port);
    status = pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_TCP,
                                           &rem_addr, sizeof(rem_addr),
                                           &tp_sel, &tcp);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to acquire TCP transport", status);
        return -18;
    }

    /* The transport should have the same factory set on the selector. */
    if (tcp->factory != factory[num_factory/2])
        return -19;

    /* The transport should be newly created. */
    for (i = 0; i < ntp; ++i) {
        if (tp[i] == tcp) {
            break;
        }
    }
    if (i != ntp)
        return -20;

    tp[ntp++] = tcp;

    for (i = 0; i<ntp; ++i) {
        if (pj_atomic_get(tp[i]->ref_cnt) != 1)
            return -21;
    }
    *num_tp = ntp;

    return PJ_SUCCESS;
}

/*
 * Test that a failed listener restart does not unregister the factory
 * from the transport manager: occupy a port with a plain listening
 * socket, restart the listener to that port (the bind fails with
 * "address in use"), then verify that the factory is still usable
 * for creating outgoing transports.
 */
static int restart_failure_test(void)
{
    pjsip_tpfactory *tpfactory = NULL;
    pjsip_transport *tcp = NULL;
    pj_sock_t blocker = PJ_INVALID_SOCKET;
    pj_sockaddr_in blocker_addr;
    pj_sockaddr restart_addr;
    pj_sockaddr_in rem_addr;
    pj_str_t localhost = pj_str("127.0.0.1");
    pjsip_tpselector tp_sel;
    int addr_len = sizeof(blocker_addr);
    pj_status_t status;
    int ret = 0;

    /* Start TCP listener on arbitrary port. */
    status = pjsip_tcp_transport_start(endpt, NULL, 1, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to start TCP transport", status);
        return -110;
    }

    /* Occupy a port with a plain listening socket. */
    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &blocker);
    if (status != PJ_SUCCESS) {
        ret = -111;
        goto on_return;
    }
    pj_sockaddr_in_init(&blocker_addr, &localhost, 0);
    status = pj_sock_bind(blocker, &blocker_addr, sizeof(blocker_addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(blocker, &blocker_addr, &addr_len);
    if (status == PJ_SUCCESS)
        status = pj_sock_listen(blocker, 5);
    if (status != PJ_SUCCESS) {
        ret = -112;
        goto on_return;
    }

    /* Restart the listener to the occupied port, this must fail. */
    pj_sockaddr_init(pj_AF_INET(), &restart_addr, &localhost,
                     pj_ntohs(blocker_addr.sin_port));
    status = pjsip_tcp_transport_restart(tpfactory, &restart_addr, NULL);
    if (status == PJ_SUCCESS) {
        PJ_LOG(3,(THIS_FILE, "   restart to an occupied port unexpectedly "
                             "succeeded, skipping"));
        goto on_return;
    }

    /* The factory must still be registered to the transport manager and
     * usable for outgoing transports; connect to the blocker socket.
     */
    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_LISTENER;
    tp_sel.u.listener = tpfactory;
    pj_sockaddr_in_init(&rem_addr, &localhost,
                        pj_ntohs(blocker_addr.sin_port));
    status = pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_TCP,
                                           &rem_addr, sizeof(rem_addr),
                                           &tp_sel, &tcp);
    if (status != PJ_SUCCESS || tcp == NULL) {
        app_perror("   Error: factory unusable after failed restart", status);
        ret = -113;
        goto on_return;
    }

    pjsip_transport_shutdown(tcp);
    pjsip_transport_dec_ref(tcp);
    tcp = NULL;
    flush_events(500);

    /* A second restart, with the port still occupied, must fail too.
     *
     * This is the regression itself. Keyed off "the listener has no socket"
     * rather than "no listener was ever wanted", the shortcut at the top of
     * pjsip_tcp_transport_restart() is taken from here on: every later
     * restart returns PJ_SUCCESS having only republished the address, the
     * listener stays down, and nothing ever retries it. The first restart
     * above is what leaves that state behind.
     */
    status = pjsip_tcp_transport_restart(tpfactory, &restart_addr, NULL);
    if (status == PJ_SUCCESS) {
        PJ_LOG(3,(THIS_FILE, "   Error: second restart to an occupied port "
                             "reported success without restarting"));
        ret = -116;
        goto on_return;
    }

    /* The listener can be started again once the port is free. */
    pj_sock_close(blocker);
    blocker = PJ_INVALID_SOCKET;
    status = pjsip_tcp_transport_lis_start(tpfactory, &restart_addr, NULL);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to start listener after failed restart",
                   status);
        ret = -114;
        goto on_return;
    }

    /* Verify the listener really accepts connections. */
    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &blocker);
    if (status == PJ_SUCCESS) {
        pj_sockaddr_in_init(&rem_addr, &localhost,
                            (pj_uint16_t)tpfactory->addr_name.port);
        status = pj_sock_connect(blocker, &rem_addr, sizeof(rem_addr));
    }
    if (status != PJ_SUCCESS) {
        app_perror("   Error: restarted listener does not accept", status);
        ret = -115;
        goto on_return;
    }

on_return:
    if (blocker != PJ_INVALID_SOCKET)
        pj_sock_close(blocker);
    if (tpfactory)
        (*tpfactory->destroy)(tpfactory);
    flush_events(500);
    return ret;
}

/*
 * A transport created by a listener keeps the listener's published address
 * after the listener is destroyed, and no longer refers to the listener.
 */
static int listener_destroy_local_name_test(void)
{
    pjsip_tpfactory *tpfactory = NULL;
    pjsip_transport *tcp = NULL;
    pjsip_host_port a_name;
    pj_sockaddr_in rem_addr;
    pj_str_t localhost = pj_str("127.0.0.1");
    pjsip_tpselector tp_sel;
    pj_status_t status;
    int ret = 0;

    pj_bzero(&a_name, sizeof(a_name));
    a_name.host = localhost;

    status = pjsip_tcp_transport_start2(endpt, NULL, &a_name, 1, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to start TCP transport", status);
        return -120;
    }

    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_LISTENER;
    tp_sel.u.listener = tpfactory;
    pj_sockaddr_in_init(&rem_addr, &localhost,
                        (pj_uint16_t)tpfactory->addr_name.port);
    status = pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_TCP,
                                           &rem_addr, sizeof(rem_addr),
                                           &tp_sel, &tcp);
    if (status != PJ_SUCCESS || tcp == NULL) {
        app_perror("   Error: unable to acquire TCP transport", status);
        (*tpfactory->destroy)(tpfactory);
        return -121;
    }

    if (tcp->local_name.host.ptr == tpfactory->addr_name.host.ptr)
        ret = -122;

    (*tpfactory->destroy)(tpfactory);
    flush_events(500);

    if (ret == 0 && pj_strcmp(&tcp->local_name.host, &localhost) != 0)
        ret = -123;
    if (ret == 0 && tcp->factory != NULL)
        ret = -124;

    /* Once released, another thread may destroy it */
    pjsip_transport_shutdown(tcp);
    pjsip_transport_dec_ref(tcp);
    flush_events(500);
    return ret;
}

static void tp_destroyed(void *arg)
{
    pj_atomic_inc((pj_atomic_t*)arg);
}

static pj_bool_t lis_sel_done;
static pj_ssize_t lis_sel_sent;

static void lis_sel_send_cb(pjsip_send_state *st, pj_ssize_t sent,
                            pj_bool_t *cont)
{
    PJ_UNUSED_ARG(st);
    lis_sel_sent = sent;
    lis_sel_done = PJ_TRUE;
    *cont = PJ_FALSE;
}

/*
 * A request whose transport selector refers to a listener keeps the
 * listener's memory after the listener is destroyed, and isn't sent through
 * it, even when its selector is set again. The listener is freed once the
 * request is.
 */
static int listener_destroy_selector_test(void)
{
    pjsip_tpfactory *tpfactory = NULL;
    pjsip_tx_data *tdata = NULL;
    pjsip_tpselector tp_sel;
    pjsip_tpmgr_fla2_param prm;
    pjsip_host_port a_name;
    pj_str_t localhost = pj_str("127.0.0.1");
    pj_str_t target, from;
    char target_buf[64];
    pj_pool_t *pool;
    pj_atomic_t *destroyed = NULL;
    pj_status_t status;
    unsigned i;
    int ret = 0;

    pool = pjsip_endpt_create_pool(endpt, "lissel", 128, 128);
    if (!pool || pj_atomic_create(pool, 0, &destroyed) != PJ_SUCCESS)
        return -130;

    pj_bzero(&a_name, sizeof(a_name));
    a_name.host = localhost;
    status = pjsip_tcp_transport_start2(endpt, NULL, &a_name, 1, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to start TCP transport", status);
        ret = -131;
        goto on_return;
    }
    if (!tpfactory->grp_lock ||
        pj_grp_lock_add_handler(tpfactory->grp_lock, pool, destroyed,
                                &tp_destroyed) != PJ_SUCCESS)
    {
        (*tpfactory->destroy)(tpfactory);
        ret = -132;
        goto on_return;
    }

    pj_ansi_snprintf(target_buf, sizeof(target_buf),
                     "sip:127.0.0.1:%d;transport=tcp",
                     tpfactory->addr_name.port);
    target = pj_str(target_buf);
    from = pj_str("<sip:tcp-test@127.0.0.1>");
    status = pjsip_endpt_create_request(endpt, &pjsip_options_method, &target,
                                        &from, &target, NULL, NULL, -1, NULL,
                                        &tdata);
    if (status != PJ_SUCCESS) {
        (*tpfactory->destroy)(tpfactory);
        ret = -133;
        goto on_return;
    }

    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_LISTENER;
    tp_sel.u.listener = tpfactory;
    pjsip_tx_data_set_transport(tdata, &tp_sel);

    (*tpfactory->destroy)(tpfactory);
    flush_events(100);
    if (pj_atomic_get(destroyed) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: listener freed while referenced"));
        pjsip_tx_data_dec_ref(tdata);
        ret = -134;
        goto on_return;
    }

    /* Setting it again, from a copy or from the request's own selector,
     * must keep it: the request holds its last reference
     */
    tp_sel = tdata->tp_sel;
    pjsip_tx_data_set_transport(tdata, &tp_sel);
    pjsip_tx_data_set_transport(tdata, &tdata->tp_sel);
    if (pj_atomic_get(destroyed) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: listener freed by its own selector"));
        /* The request still refers to it */
        return -137;
    }

    /* Both read the listener of the selector */
    pjsip_tpmgr_fla2_param_default(&prm);
    prm.tp_type = PJSIP_TRANSPORT_TCP;
    prm.tp_sel = &tdata->tp_sel;
    pjsip_tpmgr_find_local_addr2(pjsip_endpt_get_tpmgr(endpt), tdata->pool,
                                 &prm);

    lis_sel_done = PJ_FALSE;
    lis_sel_sent = 0;
    status = pjsip_endpt_send_request_stateless(endpt, tdata, NULL,
                                                &lis_sel_send_cb);
    if (status != PJ_SUCCESS) {
        /* Failed at once, the request is still ours */
        pjsip_tx_data_dec_ref(tdata);
    } else {
        for (i = 0; i < 50 && !lis_sel_done; ++i)
            flush_events(100);
        if (!lis_sel_done || lis_sel_sent >= 0) {
            PJ_LOG(3,(THIS_FILE, "   error: request sent through a "
                                 "destroyed listener (%ld)",
                      (long)lis_sel_sent));
            ret = -135;
        }
    }
    tdata = NULL;

    /* The request is gone, so is the listener */
    for (i = 0; i < 50 && pj_atomic_get(destroyed) == 0; ++i)
        flush_events(100);
    if (pj_atomic_get(destroyed) != 1) {
        PJ_LOG(3,(THIS_FILE, "   error: listener not freed"));
        /* A late destroy may still use the pool */
        return ret ? ret : -136;
    }

on_return:
    if (destroyed)
        pj_atomic_destroy(destroyed);
    pj_pool_release(pool);
    return ret;
}

/*
 * sock_create: the listener's socket and every outgoing connection's come
 * from the application's factory, bound already; pjsip uses them as they
 * are (no bind of its own), so they keep the address and port the factory
 * chose.
 */
static unsigned sc_listener_calls, sc_conn_calls;
static pj_uint16_t sc_conn_port;
static void *sc_user_data;
static pj_bool_t sc_local_ok;
static pj_sockaddr sc_local;            /* local_addr expected */
static pj_status_t sc_fail;             /* status to fail with */
static pj_sock_t sc_fail_sock;          /* left in *sock on failure */

static pj_status_t sc_bound(int af, pj_sock_t *sock, pj_uint16_t *port)
{
    pj_str_t localhost = pj_str("127.0.0.1");
    pj_sockaddr addr;
    int addr_len = sizeof(addr);
    pj_status_t status;

    status = pj_sock_socket(af, pj_SOCK_STREAM(), 0, sock);
    if (status != PJ_SUCCESS)
        return status;
    pj_sockaddr_init(af, &addr, &localhost, 0);
    status = pj_sock_bind(*sock, &addr, pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(*sock, &addr, &addr_len);
    if (status != PJ_SUCCESS) {
        pj_sock_close(*sock);
        *sock = PJ_INVALID_SOCKET;
        return status;
    }
    if (port)
        *port = pj_sockaddr_get_port(&addr);
    return PJ_SUCCESS;
}

static pj_status_t sc_create(void *user_data, int af,
                             const pj_sockaddr *local_addr,
                             const pj_sockaddr *rem_addr, pj_sock_t *sock)
{
    sc_user_data = user_data;
    if (!local_addr || pj_sockaddr_cmp(local_addr, &sc_local) != 0)
        sc_local_ok = PJ_FALSE;
    if (sc_fail != PJ_SUCCESS) {
        /* *sock must be ignored on failure: leave a live socket there */
        if (sc_bound(af, sock, NULL) == PJ_SUCCESS)
            sc_fail_sock = *sock;
        return sc_fail;
    }
    if (!rem_addr) {
        ++sc_listener_calls;
        return sc_bound(af, sock, NULL);
    }
    ++sc_conn_calls;
    return sc_bound(af, sock, &sc_conn_port);
}

static int sock_create_test(void)
{
    pjsip_tcp_transport_cfg cfg;
    pjsip_tpfactory *tpfactory = NULL;
    pjsip_transport *tp = NULL;
    pjsip_tpselector tp_sel;
    pj_str_t localhost = pj_str("127.0.0.1");
    pj_sockaddr peer_addr, rem_addr;
    pj_sock_t peer = PJ_INVALID_SOCKET, conn = PJ_INVALID_SOCKET;
    pj_uint16_t peer_port = 0;
    int addr_len;
    unsigned i;
    pj_status_t status;
    int ret = 0;

    PJ_LOG(3,(THIS_FILE, "  sock_create test"));

    sc_listener_calls = sc_conn_calls = 0;
    sc_conn_port = 0;
    sc_user_data = NULL;
    sc_local_ok = PJ_TRUE;
    pj_sockaddr_init(pj_AF_INET(), &sc_local, &localhost, 0);
    sc_fail = PJ_SUCCESS;
    sc_fail_sock = PJ_INVALID_SOCKET;

    pjsip_tcp_transport_cfg_default(&cfg, pj_AF_INET());
    pj_sockaddr_init(pj_AF_INET(), &cfg.bind_addr, &localhost, 0);
    cfg.sock_create = &sc_create;
    cfg.sock_create_user_data = &cfg;
    status = pjsip_tcp_transport_start3(endpt, &cfg, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to start TCP transport", status);
        return -140;
    }
    if (sc_listener_calls != 1 || sc_conn_calls != 0 ||
        sc_user_data != &cfg)
    {
        PJ_LOG(3,(THIS_FILE, "   error: listener socket not from "
                             "sock_create"));
        ret = -141;
        goto on_return;
    }
    if (pj_sockaddr_get_port(&tpfactory->local_addr) == 0) {
        PJ_LOG(3,(THIS_FILE, "   error: listener has no port"));
        ret = -142;
        goto on_return;
    }

    /* A peer to connect to */
    status = sc_bound(pj_AF_INET(), &peer, &peer_port);
    if (status == PJ_SUCCESS)
        status = pj_sock_listen(peer, 1);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to create peer", status);
        ret = -143;
        goto on_return;
    }

    pj_sockaddr_init(pj_AF_INET(), &rem_addr, &localhost, peer_port);
    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_LISTENER;
    tp_sel.u.listener = tpfactory;
    status = pjsip_endpt_acquire_transport2(endpt, PJSIP_TRANSPORT_TCP,
                                            &rem_addr,
                                            pj_sockaddr_get_len(&rem_addr),
                                            &tp_sel, NULL, &tp);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to acquire TCP transport", status);
        ret = -144;
        goto on_return;
    }
    if (!sc_local_ok) {
        PJ_LOG(3,(THIS_FILE, "   error: sock_create not given the bind "
                             "address"));
        ret = -148;
        goto on_return;
    }
    if (sc_conn_calls != 1 || sc_conn_port == 0) {
        PJ_LOG(3,(THIS_FILE, "   error: connection socket not from "
                             "sock_create"));
        ret = -145;
        goto on_return;
    }

    /* The connection comes from the port the factory bound */
    for (i = 0; i < 50 && conn == PJ_INVALID_SOCKET; ++i) {
        pj_fd_set_t rset;
        pj_time_val timeout = { 0, 0 };

        flush_events(100);
        PJ_FD_ZERO(&rset);
        PJ_FD_SET(peer, &rset);
        if (pj_sock_select((int)peer + 1, &rset, NULL, NULL, &timeout) > 0) {
            addr_len = sizeof(peer_addr);
            status = pj_sock_accept(peer, &conn, &peer_addr, &addr_len);
            if (status != PJ_SUCCESS)
                conn = PJ_INVALID_SOCKET;
        }
    }
    if (conn == PJ_INVALID_SOCKET) {
        PJ_LOG(3,(THIS_FILE, "   error: no connection to the peer"));
        ret = -146;
        goto on_return;
    }
    if (pj_sockaddr_get_port(&peer_addr) != sc_conn_port) {
        PJ_LOG(3,(THIS_FILE, "   error: connection from port %d, "
                             "sock_create bound %d",
                  pj_sockaddr_get_port(&peer_addr), sc_conn_port));
        ret = -147;
        goto on_return;
    }

    /* A restart gives sock_create the new bind address */
    pj_sockaddr_init(pj_AF_INET(), &sc_local, NULL, 0);
    status = pjsip_tcp_transport_restart(tpfactory, NULL, NULL);
    if (status != PJ_SUCCESS || sc_listener_calls != 2 || !sc_local_ok) {
        app_perror("   Error: restart with sock_create", status);
        ret = -149;
        goto on_return;
    }

    /* A failing sock_create fails the listener and a new connection with
     * its status, and pjsip leaves *sock alone.
     */
    sc_fail = PJ_ENOTSUP;
    status = pjsip_tcp_transport_restart(tpfactory, NULL, NULL);
    addr_len = sizeof(peer_addr);
    if (status != PJ_ENOTSUP || sc_fail_sock == PJ_INVALID_SOCKET ||
        pj_sock_getsockname(sc_fail_sock, &peer_addr, &addr_len) !=
            PJ_SUCCESS)
    {
        app_perror("   Error: failing sock_create on restart", status);
        ret = -150;
        goto on_return;
    }
    pj_sock_close(sc_fail_sock);
    sc_fail_sock = PJ_INVALID_SOCKET;

    pjsip_transport_shutdown(tp);
    pjsip_transport_dec_ref(tp);
    tp = NULL;
    status = pjsip_endpt_acquire_transport2(endpt, PJSIP_TRANSPORT_TCP,
                                            &rem_addr,
                                            pj_sockaddr_get_len(&rem_addr),
                                            &tp_sel, NULL, &tp);
    addr_len = sizeof(peer_addr);
    if (status != PJ_ENOTSUP || sc_fail_sock == PJ_INVALID_SOCKET ||
        pj_sock_getsockname(sc_fail_sock, &peer_addr, &addr_len) !=
            PJ_SUCCESS)
    {
        app_perror("   Error: failing sock_create on connect", status);
        ret = -151;
    }

on_return:
    if (sc_fail_sock != PJ_INVALID_SOCKET)
        pj_sock_close(sc_fail_sock);
    if (tp) {
        pjsip_transport_shutdown(tp);
        pjsip_transport_dec_ref(tp);
    }
    if (tpfactory)
        (*tpfactory->destroy)(tpfactory);
    flush_events(500);
    if (conn != PJ_INVALID_SOCKET)
        pj_sock_close(conn);
    if (peer != PJ_INVALID_SOCKET)
        pj_sock_close(peer);
    return ret;
}

#if PJ_HAS_THREADS && PJ_HAS_SEMAPHORE && PJSIP_TCP_KEEP_ALIVE_RESPONSE
/*
 * Connections that arrive while the listener is being started. sock_create
 * hands out a socket that is listening already, with a thread connecting to
 * it until the start returns. Each of these connections must be either served
 * or closed, and the listener must keep accepting.
 *
 * All of the connections fit in the listen backlog, so that connecting does
 * not block when the listener stops accepting.
 */
enum { EARLY_LOOP = 8, EARLY_CONN = 5, EARLY_TIMEOUT_MSEC = 5000 };

static struct early_accept_test
{
    pj_pool_t       *pool;
    pj_atomic_t     *quit;
    pj_atomic_t     *started;
    pj_thread_t     *conn_th;
    pj_sem_t        *connected;
    pj_uint16_t      port;
    pj_sock_t        conn[EARLY_CONN + 1];
    unsigned         conn_cnt;
    pj_status_t      first_status;
} ea;

static pj_status_t early_connect(void)
{
    pj_str_t localhost = pj_str("127.0.0.1");
    pj_sockaddr_in addr;
    pj_sock_t sock;
    pj_status_t status;

    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &sock);
    if (status != PJ_SUCCESS)
        return status;
    pj_sockaddr_in_init(&addr, &localhost, ea.port);
    status = pj_sock_connect(sock, &addr, sizeof(addr));
    if (status != PJ_SUCCESS) {
        pj_sock_close(sock);
        return status;
    }
    ea.conn[ea.conn_cnt++] = sock;
    return PJ_SUCCESS;
}

static int early_conn_thread(void *arg)
{
    unsigned i;

    PJ_UNUSED_ARG(arg);
    for (i = 0; i < EARLY_CONN && !pj_atomic_get(ea.started); ++i) {
        pj_status_t status = early_connect();
        if (i == 0) {
            ea.first_status = status;
            pj_sem_post(ea.connected);
        }
    }
    return 0;
}

static int early_poll_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    while (!pj_atomic_get(ea.quit)) {
        pj_time_val timeout = { 0, 10 };
        pjsip_endpt_handle_events(endpt, &timeout);
    }
    return 0;
}

static pj_status_t early_sock_create(void *user_data, int af,
                                     const pj_sockaddr *local_addr,
                                     const pj_sockaddr *rem_addr,
                                     pj_sock_t *sock)
{
    pj_status_t status;

    PJ_UNUSED_ARG(user_data);
    PJ_UNUSED_ARG(local_addr);
    PJ_UNUSED_ARG(rem_addr);

    status = sc_bound(af, sock, &ea.port);
    if (status != PJ_SUCCESS)
        return status;
    status = pj_sock_listen(*sock, PJSIP_TCP_TRANSPORT_BACKLOG);
    if (status == PJ_SUCCESS) {
        status = pj_thread_create(ea.pool, "earlyconn", &early_conn_thread,
                                  NULL, 0, 0, &ea.conn_th);
    }
    if (status != PJ_SUCCESS) {
        pj_sock_close(*sock);
        return status;
    }
    return pj_sem_wait(ea.connected);
}

/* A served connection answers the ping, a closed one is readable too. */
static unsigned early_unhandled_conn(void)
{
    unsigned i, unhandled = 0, timeout_msec = EARLY_TIMEOUT_MSEC;

    for (i = 0; i < ea.conn_cnt; ++i) {
        pj_ssize_t len = 4;
        pj_sock_send(ea.conn[i], "\r\n\r\n", &len, 0);
    }
    for (i = 0; i < ea.conn_cnt; ++i) {
        pj_fd_set_t rset;
        pj_time_val timeout = { 0, 0 };

        timeout.msec = timeout_msec;
        pj_time_val_normalize(&timeout);
        PJ_FD_ZERO(&rset);
        PJ_FD_SET(ea.conn[i], &rset);
        if (pj_sock_select((int)ea.conn[i] + 1, &rset, NULL, NULL,
                           &timeout) <= 0)
        {
            ++unhandled;
            /* The others had their time as well */
            timeout_msec = 0;
        }
    }
    return unhandled;
}

static int early_accept_start(unsigned async_cnt)
{
    pjsip_tcp_transport_cfg cfg;
    pjsip_tpfactory *tpfactory = NULL;
    unsigned i, unhandled;
    pj_status_t status;
    int rc = 0;

    ea.conn_cnt = 0;
    ea.conn_th = NULL;
    pj_atomic_set(ea.started, 0);

    pjsip_tcp_transport_cfg_default(&cfg, pj_AF_INET());
    cfg.async_cnt = async_cnt;
    cfg.sock_create = &early_sock_create;
    status = pjsip_tcp_transport_start3(endpt, &cfg, &tpfactory);
    pj_atomic_set(ea.started, 1);
    if (ea.conn_th) {
        pj_thread_join(ea.conn_th);
        pj_thread_destroy(ea.conn_th);
    }
    PJ_TEST_SUCCESS(status, NULL, {rc = -164; goto on_return;});
    PJ_TEST_SUCCESS(ea.first_status, "no connection before the first accept",
                    {rc = -167; goto on_return;});

    /* And one after the start */
    status = early_connect();

    unhandled = early_unhandled_conn();
    if (unhandled) {
        PJ_LOG(3,(THIS_FILE, "   error: async_cnt=%d: %d of %d connections "
                             "neither served nor closed",
                  async_cnt, unhandled, ea.conn_cnt));
        rc = -166;
    }
    if (rc == 0)
        PJ_TEST_SUCCESS(status, NULL, rc = -165);

on_return:
    for (i = 0; i < ea.conn_cnt; ++i)
        pj_sock_close(ea.conn[i]);
    if (tpfactory)
        (*tpfactory->destroy)(tpfactory);
    /* Closed sockets keep their ioqueue key for this long */
    flush_events(PJ_IOQUEUE_KEY_FREE_DELAY + 100);
    return rc;
}

static int early_accept_test(void)
{
    pj_thread_t *poll_th = NULL;
    int i, rc = 0;

    PJ_LOG(3,(THIS_FILE, "  connections during listener start test"));

    pj_bzero(&ea, sizeof(ea));
    ea.pool = pjsip_endpt_create_pool(endpt, "earlyaccept", 1000, 1000);
    PJ_TEST_NOT_NULL(ea.pool, NULL, return -160);
    PJ_TEST_SUCCESS(pj_atomic_create(ea.pool, 0, &ea.quit), NULL,
                    {rc = -161; goto on_return;});
    PJ_TEST_SUCCESS(pj_atomic_create(ea.pool, 0, &ea.started), NULL,
                    {rc = -161; goto on_return;});
    PJ_TEST_SUCCESS(pj_sem_create(ea.pool, "earlyaccept", 0, 1,
                                  &ea.connected),
                    NULL, {rc = -162; goto on_return;});
    PJ_TEST_SUCCESS(pj_thread_create(ea.pool, "earlypoll", &early_poll_thread,
                                     NULL, 0, 0, &poll_th),
                    NULL, {rc = -163; goto on_return;});

    /* A single accept shows a deaf listener, several ones widen the window */
    for (i = 0; i < EARLY_LOOP && rc == 0; ++i)
        rc = early_accept_start(i % 2 ? 16 : 1);

on_return:
    if (poll_th) {
        pj_atomic_set(ea.quit, 1);
        pj_thread_join(poll_th);
        pj_thread_destroy(poll_th);
    }
    if (ea.connected)
        pj_sem_destroy(ea.connected);
    if (ea.started)
        pj_atomic_destroy(ea.started);
    if (ea.quit)
        pj_atomic_destroy(ea.quit);
    pj_pool_release(ea.pool);
    return rc;
}
#endif  /* PJ_HAS_THREADS && PJ_HAS_SEMAPHORE && ... */

int transport_tcp_test(void)
{
    enum { SEND_RECV_LOOP = 8 };
    enum { NUM_LISTENER = 4 };
    enum { NUM_TP = 8 };
    pjsip_tpfactory *tpfactory[NUM_LISTENER];
    pjsip_transport *tcp[NUM_TP];
    pj_sockaddr_in rem_addr;
    pj_status_t status;
    char host_port_param[PJSIP_MAX_URL_SIZE];
    char addr[PJ_INET_ADDRSTRLEN];
    int rtt[SEND_RECV_LOOP], min_rtt;
    int pkt_lost;
    unsigned i;
    unsigned num_listener = NUM_LISTENER;
    unsigned num_tp = NUM_TP;
    pj_pool_t *pool;
    pj_atomic_t *destroyed;

    status = restart_failure_test();
    if (status != 0)
        return status;

    status = sock_create_test();
    if (status != 0)
        return status;

#if PJ_HAS_THREADS && PJ_HAS_SEMAPHORE && PJSIP_TCP_KEEP_ALIVE_RESPONSE
    status = early_accept_test();
    if (status != 0)
        return status;
#endif

    status = listener_destroy_local_name_test();
    if (status != 0)
        return status;

    status = listener_destroy_selector_test();
    if (status != 0)
        return status;

    status = multi_listener_test(tpfactory, num_listener, tcp, &num_tp);
    if (status != PJ_SUCCESS)
        return status;

    /* Get the last listener address */
    status = pj_sockaddr_in_init(&rem_addr, &tpfactory[0]->addr_name.host,
                                 (pj_uint16_t)tpfactory[0]->addr_name.port);

    pj_ansi_snprintf(host_port_param, sizeof(host_port_param),
                    "%s:%d;transport=tcp",
                    pj_inet_ntop2(pj_AF_INET(), &rem_addr.sin_addr, addr,
                                  sizeof(addr)),
                    pj_ntohs(rem_addr.sin_port));

    /* Basic transport's send/receive loopback test. */
    for (i=0; i<SEND_RECV_LOOP; ++i) {
        status = transport_send_recv_test(PJSIP_TRANSPORT_TCP, tcp[0],
                                          host_port_param, &rtt[i]);

        if (status != 0) {
            for (i = 0; i < num_tp ; ++i) {
                pjsip_transport_dec_ref(tcp[i]);
            }
            flush_events(500);
            return -72;
        }
    }

    min_rtt = 0xFFFFFFF;
    for (i=0; i<SEND_RECV_LOOP; ++i)
        if (rtt[i] < min_rtt) min_rtt = rtt[i];

    report_ival("tcp-rtt-usec", min_rtt, "usec",
                "Best TCP transport round trip time, in microseconds "
                "(time from sending request until response is received. "
                "Tests were performed on local machine only, and after "
                "TCP socket has been established by previous test)");


    /* Multi-threaded round-trip test. */
    status = transport_rt_test(PJSIP_TRANSPORT_TCP, tcp[0], host_port_param,
                               &pkt_lost);
    if (status != 0) {
        for (i = 0; i < num_tp ; ++i) {
            pjsip_transport_dec_ref(tcp[i]);
        }
        return status;
    }

    if (pkt_lost != 0)
        PJ_LOG(3,(THIS_FILE, "   note: %d packet(s) was lost", pkt_lost));

    /* Load test */
    if ((status=transport_load_test(PJSIP_TRANSPORT_TCP,
                                    host_port_param)) != 0)
    {
        return status;
    }

    /* Check again that reference counter is still 1. */
    for (i = 0; i < num_tp; ++i) {
        if (pj_atomic_get(tcp[i]->ref_cnt) != 1)
            return -80;
    }

    pool = pjsip_endpt_create_pool(endpt, "tcptest", 128, 128);
    if (!pool || pj_atomic_create(pool, 0, &destroyed) != PJ_SUCCESS)
        return -85;

    for (i = 0; i < num_tp; ++i) {
        pj_grp_lock_add_handler(tcp[i]->grp_lock, pool, destroyed,
                                &tp_destroyed);
        /* Once released, another thread may destroy it */
        pjsip_transport_shutdown(tcp[i]);
        pjsip_transport_dec_ref(tcp[i]);
    }

    for (i = 0; i < num_listener; ++i) {
        /* Unregister factory */
        status = pjsip_tpmgr_unregister_tpfactory(pjsip_endpt_get_tpmgr(endpt),
                                                  tpfactory[i]);
        if (status != PJ_SUCCESS)
            return -95;
    }

    /* Flush events. */
    PJ_LOG(3,(THIS_FILE, "   Flushing events, 1 second..."));
    flush_events(1000);

    /* Every released transport must be destroyed */
    for (i = 0; i < 50 && pj_atomic_get(destroyed) != (pj_atomic_value_t)num_tp;
         ++i)
    {
        flush_events(100);
    }
    /* On failure the pool is kept, a late destroy may still use it */
    if (pj_atomic_get(destroyed) != (pj_atomic_value_t)num_tp)
        return -90;

    pj_atomic_destroy(destroyed);
    pj_pool_release(pool);

    /* Done */
    return 0;
}


#if PJSIP_TCP_KEEP_ALIVE_RESPONSE
/* Send raw bytes and let the server process them. */
static pj_status_t ka_send_raw(pj_sock_t sock, const void *data, pj_size_t len)
{
    pj_ssize_t sent = (pj_ssize_t)len;
    pj_status_t status;

    status = pj_sock_send(sock, data, &sent, 0);
    if (status == PJ_SUCCESS && sent != (pj_ssize_t)len)
        status = PJ_ETOOSMALL;

    /* Let the server read the data and produce any response. */
    flush_events(500);
    return status;
}

/* Receive up to buf_size bytes within timeout_ms. Returns the number of bytes
 * read, 0 on timeout (nothing received), or -1 on error.
 */
static pj_ssize_t ka_recv_timeout(pj_sock_t sock, void *buf,
                                  pj_size_t buf_size, unsigned timeout_ms)
{
    pj_fd_set_t rset;
    pj_time_val timeout;
    pj_ssize_t len;
    int n;
    pj_status_t status;

    PJ_FD_ZERO(&rset);
    PJ_FD_SET(sock, &rset);
    timeout.sec = timeout_ms / 1000;
    timeout.msec = timeout_ms % 1000;

    n = pj_sock_select((int)sock + 1, &rset, NULL, NULL, &timeout);
    if (n < 0)
        return -1;
    if (n == 0 || !PJ_FD_ISSET(sock, &rset))
        return 0;

    len = (pj_ssize_t)buf_size;
    status = pj_sock_recv(sock, buf, &len, 0);
    if (status != PJ_SUCCESS)
        return -1;
    return len;
}
#endif  /* PJSIP_TCP_KEEP_ALIVE_RESPONSE */


/*
 * TCP CRLF keep-alive response test (RFC 5626 Section 4.4.1).
 *
 * Open a raw TCP connection to a PJSIP TCP listener and verify that:
 *  1. A double-CRLF keep-alive "ping" ("\r\n\r\n") is answered with a
 *     single-CRLF "pong" ("\r\n").
 *  2. A double CRLF that is NOT at the start of the stream - here it trails
 *     other data, mimicking CRLFs that are a continuation of a previous
 *     packet rather than a keep-alive ping - is NOT answered.
 *  3. After the non-ping data, a genuine ping is still answered, i.e. the
 *     stream was not left in a bad state.
 *  4. An incomplete ping is never answered and never retained: a bare CRLF
 *     is also the "pong" a peer sends in reply to a ping of ours, so a run of
 *     them must not coalesce into a ping that nobody sent.
 *  5. A genuine ping after such a run is still answered, i.e. no residue was
 *     left behind.
 */
int transport_tcp_keep_alive_test(void)
{
#if PJSIP_TCP_KEEP_ALIVE_RESPONSE
    enum { PONG_WAIT_MSEC = 2000, NO_PONG_WAIT_MSEC = 500 };
    pjsip_tpfactory *tpfactory = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in rem_addr;
    const char ping[] = { '\r', '\n', '\r', '\n' };
    /* Non-ping data whose leading byte is not CRLF, followed by a double CRLF.
     * The double CRLF here is a continuation, not a ping, so it must be
     * ignored by the keep-alive responder. ACK, as it is never responded to.
     */
    const char not_ping[] =
                    "ACK sip:keepalive@127.0.0.1 SIP/2.0\r\n"
                    "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=z9hG4bK-ka\r\n"
                    "Max-Forwards: 70\r\n"
                    "From: <sip:tester@127.0.0.1>;tag=ka\r\n"
                    "To: <sip:keepalive@127.0.0.1>;tag=ka\r\n"
                    "Call-ID: keepalive\r\n"
                    "CSeq: 1 ACK\r\n"
                    "Content-Length: 0\r\n\r\n";
    /* What a peer sends back in reply to a ping of ours. Note that it is
     * also the first two bytes of a ping.
     */
    const char pong[] = { '\r', '\n' };
    char buf[8];
    pj_ssize_t len;
    pj_status_t status;
    int i;
    int ret = 0;

    PJ_LOG(3,(THIS_FILE, "  testing TCP CRLF keep-alive response"));

    /* Start TCP listener on arbitrary port. */
    status = pjsip_tcp_transport_start(endpt, NULL, 1, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to start TCP transport", status);
        return -200;
    }

    /* Create a raw client socket and connect to the listener. */
    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &sock);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to create socket", status);
        ret = -210;
        goto on_return;
    }

    status = pj_sockaddr_in_init(&rem_addr, &tpfactory->addr_name.host,
                                 (pj_uint16_t)tpfactory->addr_name.port);
    if (status != PJ_SUCCESS) {
        ret = -211;
        goto on_return;
    }

    status = pj_sock_connect(sock, &rem_addr, sizeof(rem_addr));
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to connect to TCP listener", status);
        ret = -212;
        goto on_return;
    }

    /* Let the server accept the connection. */
    flush_events(100);

    /* Phase 1: a plain ping must be answered with exactly one CRLF pong. */
    status = ka_send_raw(sock, ping, sizeof(ping));
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to send keep-alive ping", status);
        ret = -213;
        goto on_return;
    }
    len = ka_recv_timeout(sock, buf, sizeof(buf), PONG_WAIT_MSEC);
    if (len != 2 || buf[0] != '\r' || buf[1] != '\n') {
        PJ_LOG(3,(THIS_FILE, "   Error: expected a CRLF pong, got %d byte(s)",
                  (int)len));
        ret = -220;
        goto on_return;
    }

    /* Phase 2: a double CRLF that is not at the front of the stream must not
     * be treated as a ping, hence no pong.
     */
    status = ka_send_raw(sock, not_ping, sizeof(not_ping) - 1);
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to send non-ping data", status);
        ret = -230;
        goto on_return;
    }
    len = ka_recv_timeout(sock, buf, sizeof(buf), NO_PONG_WAIT_MSEC);
    if (len != 0) {
        PJ_LOG(3,(THIS_FILE, "   Error: got %d byte(s) response to a non-ping "
                             "double CRLF (expected none)", (int)len));
        ret = -231;
        goto on_return;
    }

    /* Phase 3: a genuine ping after the non-ping data is still answered. */
    status = ka_send_raw(sock, ping, sizeof(ping));
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to send keep-alive ping", status);
        ret = -240;
        goto on_return;
    }
    len = ka_recv_timeout(sock, buf, sizeof(buf), PONG_WAIT_MSEC);
    if (len != 2 || buf[0] != '\r' || buf[1] != '\n') {
        PJ_LOG(3,(THIS_FILE, "   Error: expected a CRLF pong, got %d byte(s)",
                  (int)len));
        ret = -241;
        goto on_return;
    }

    /* Phase 4: a bare CRLF is the first half of a ping, but it is also the
     * complete "pong" that a peer sends in reply to a ping of ours. The two
     * are indistinguishable by content, so an incomplete ping is dropped
     * rather than retained for reassembly: a retained one would join with the
     * next pong into a ping the peer never sent, and we would answer that
     * phantom ping with an unsolicited CRLF - which a server waiting for a
     * complete message eventually gives up on, closing the connection.
     *
     * Send a run of bare CRLFs, as a peer answering a series of our pings
     * does, and require silence throughout.
     */
    for (i = 0; i < 4; ++i) {
        status = ka_send_raw(sock, pong, sizeof(pong));
        if (status != PJ_SUCCESS) {
            app_perror("   Error: unable to send bare CRLF", status);
            ret = -250;
            goto on_return;
        }
        len = ka_recv_timeout(sock, buf, sizeof(buf), NO_PONG_WAIT_MSEC);
        if (len != 0) {
            PJ_LOG(3,(THIS_FILE, "   Error: got %d byte(s) for bare CRLF #%d "
                                 "(expected none)", (int)len, i+1));
            ret = -251;
            goto on_return;
        }
    }

    /* Fragmentation on an odd boundary is dropped the same way. */
    status = ka_send_raw(sock, ping, 1);                /* "\r" */
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to send ping fragment", status);
        ret = -260;
        goto on_return;
    }
    status = ka_send_raw(sock, ping + 1, 3);            /* "\n\r\n" */
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to send ping fragment", status);
        ret = -261;
        goto on_return;
    }
    len = ka_recv_timeout(sock, buf, sizeof(buf), NO_PONG_WAIT_MSEC);
    if (len != 0) {
        PJ_LOG(3,(THIS_FILE, "   Error: got %d byte(s) for a ping fragmented "
                             "on an odd boundary (expected none)", (int)len));
        ret = -262;
        goto on_return;
    }

    /* Phase 5: none of the above left a residue - a genuine ping is still
     * answered, exactly once.
     */
    status = ka_send_raw(sock, ping, sizeof(ping));
    if (status != PJ_SUCCESS) {
        app_perror("   Error: unable to send keep-alive ping", status);
        ret = -270;
        goto on_return;
    }
    len = ka_recv_timeout(sock, buf, sizeof(buf), PONG_WAIT_MSEC);
    if (len != 2 || buf[0] != '\r' || buf[1] != '\n') {
        PJ_LOG(3,(THIS_FILE, "   Error: expected a CRLF pong after incomplete "
                             "pings, got %d byte(s)", (int)len));
        ret = -271;
        goto on_return;
    }
    len = ka_recv_timeout(sock, buf, sizeof(buf), NO_PONG_WAIT_MSEC);
    if (len != 0) {
        PJ_LOG(3,(THIS_FILE, "   Error: got %d extra byte(s) after the pong "
                             "(expected none)", (int)len));
        ret = -272;
        goto on_return;
    }

    PJ_LOG(3,(THIS_FILE, "   TCP keep-alive response test OK"));

on_return:
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (tpfactory) {
        pjsip_tpmgr_unregister_tpfactory(pjsip_endpt_get_tpmgr(endpt),
                                         tpfactory);
    }
    flush_events(500);
    return ret;
#else
    PJ_LOG(3,(THIS_FILE, "  skipping TCP CRLF keep-alive response test "
                         "(PJSIP_TCP_KEEP_ALIVE_RESPONSE=0)"));
    return 0;
#endif  /* PJSIP_TCP_KEEP_ALIVE_RESPONSE */
}


/*
 * A request too large for the receive buffer must be answered with
 * 513 Message Too Large.
 *
 * A stream message is assembled in rdata->pkt_info.packet, a fixed
 * PJSIP_MAX_PKT_LEN buffer. A request bigger than that can never be completed,
 * so the transport layer discards it. Without a response the sender has no way
 * of learning why its request went unanswered; RFC 3261 section 21.5.7
 * defines 513 for exactly this case.
 *
 * The request is written straight to a socket rather than sent through PJSIP,
 * because a pjsip_tx_data buffer is itself capped at PJSIP_MAX_PKT_LEN.
 *
 * The drop data callback must only be given the bytes that were received.
 */
static pj_size_t rx_overflow_drop_len;

static void rx_overflow_on_drop(pjsip_tp_dropped_data *data)
{
    if (data->status == PJSIP_ERXOVERFLOW && data->len > rx_overflow_drop_len)
        rx_overflow_drop_len = data->len;
}

static int rx_overflow_test(const char *last_hdr_eol, const char *branch)
{
    enum { TIMEOUT_MSEC = 10000, CHUNK = 1024 };
    const char *EXPECTED = "SIP/2.0 513";
    pjsip_tpfactory *tpfactory = NULL;
    pj_pool_t *pool = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in rem_addr;
    pj_time_val deadline, now;
    pj_size_t body_len, buf_size, req_len, sent_total, reply_len;
    char *req;
    char reply[512];
    int len;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "  oversized request gets 513 Message Too Large "
                         "(header block ends %s)",
              (*last_hdr_eol == '\r')? "CRLF CRLF" : "LF CRLF"));

    body_len = PJSIP_MAX_PKT_LEN;
    buf_size = body_len + 1024;

    pool = pjsip_endpt_create_pool(endpt, "rxovf", buf_size + 1024, 1024);
    if (pool == NULL)
        return -500;

    /* Listener on an arbitrary port, and a plain socket connected to it. */
    status = pjsip_tcp_transport_start(endpt, NULL, 1, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to start TCP listener", status);
        rc = -505;
        goto on_return;
    }

    status = pj_sockaddr_in_init(&rem_addr, &tpfactory->addr_name.host,
                                 (pj_uint16_t)tpfactory->addr_name.port);
    if (status != PJ_SUCCESS) {
        app_perror("   error: invalid TCP address name", status);
        rc = -510;
        goto on_return;
    }

    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &sock);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create socket", status);
        rc = -515;
        goto on_return;
    }

    status = pj_sock_connect(sock, &rem_addr, sizeof(rem_addr));
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to connect to TCP listener", status);
        rc = -520;
        goto on_return;
    }

    /* A body of PJSIP_MAX_PKT_LEN bytes puts the request over the receive
     * buffer whatever the header block adds.
     */
    req = (char*) pj_pool_alloc(pool, buf_size);
    len = pj_ansi_snprintf(req, buf_size,
                    "NOTIFY sip:overflow@127.0.0.1 SIP/2.0\r\n"
                    "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=%s;rport\r\n"
                    "Max-Forwards: 70\r\n"
                    "From: <sip:tester@127.0.0.1>;tag=rxovf\r\n"
                    "To: <sip:overflow@127.0.0.1>\r\n"
                    "Call-ID: %s\r\n"
                    "CSeq: 1 NOTIFY\r\n"
                    "Event: dialog\r\n"
                    "Subscription-State: active;expires=60\r\n"
                    "Content-Type: text/plain\r\n"
                    "Content-Length: %u%s"
                    "\r\n",
                    branch, branch, (unsigned)body_len, last_hdr_eol);
    if (len < 0 || (pj_size_t)len + body_len > buf_size) {
        rc = -525;
        goto on_return;
    }
    pj_memset(req + len, 'x', body_len);
    req_len = (pj_size_t)len + body_len;

    rx_overflow_drop_len = 0;
    pjsip_tpmgr_set_drop_data_cb(pjsip_endpt_get_tpmgr(endpt),
                                 &rx_overflow_on_drop);

    /* Nothing else polls the endpoint from this thread, so let it drain the
     * connection between chunks instead of filling the socket buffer.
     */
    for (sent_total = 0; sent_total < req_len; ) {
        pj_ssize_t chunk = req_len - sent_total;
        if (chunk > CHUNK)
            chunk = CHUNK;

        status = pj_sock_send(sock, req + sent_total, &chunk, 0);
        if (status != PJ_SUCCESS) {
            app_perror("   error: unable to send the oversized request", status);
            rc = -530;
            goto on_return;
        }
        sent_total += chunk;
        flush_events(1);
    }

    pj_gettimeofday(&deadline);
    deadline.msec += TIMEOUT_MSEC;
    pj_time_val_normalize(&deadline);

    reply_len = 0;
    for (;;) {
        pj_fd_set_t rset;
        pj_time_val zero = { 0, 0 };
        pj_ssize_t received;

        flush_events(10);

        PJ_FD_ZERO(&rset);
        PJ_FD_SET(sock, &rset);
        if (pj_sock_select((int)sock + 1, &rset, NULL, NULL, &zero) > 0 &&
            PJ_FD_ISSET(sock, &rset))
        {
            received = (pj_ssize_t)(sizeof(reply) - 1 - reply_len);
            status = pj_sock_recv(sock, reply + reply_len, &received, 0);
            if (status != PJ_SUCCESS || received <= 0) {
                PJ_LOG(3,(THIS_FILE, "   error: the connection was closed "
                                     "after %u bytes, without a complete "
                                     "status line", (unsigned)reply_len));
                rc = -535;
                goto on_return;
            }
            reply_len += (pj_size_t)received;
            reply[reply_len] = '\0';

            /* A segment boundary may split the status line. */
            if (reply_len >= pj_ansi_strlen(EXPECTED))
                break;
        }

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, deadline)) {
            PJ_LOG(3,(THIS_FILE, "   error: the oversized request was dropped "
                                 "without any response to the sender"));
            rc = -540;
            goto on_return;
        }
    }

    if (pj_ansi_strncmp(reply, EXPECTED, pj_ansi_strlen(EXPECTED)) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: expected a \"%s\" status line, got "
                             "\"%.32s\"", EXPECTED, reply));
        rc = -545;
        goto on_return;
    }

    if (rx_overflow_drop_len == 0 ||
        rx_overflow_drop_len > PJSIP_MAX_PKT_LEN)
    {
        PJ_LOG(3,(THIS_FILE, "   error: dropped data length %u, expected "
                             "1..%u (the receive buffer)",
                  (unsigned)rx_overflow_drop_len, (unsigned)PJSIP_MAX_PKT_LEN));
        rc = -550;
        goto on_return;
    }

on_return:
    pjsip_tpmgr_set_drop_data_cb(pjsip_endpt_get_tpmgr(endpt), NULL);

    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);

    if (tpfactory) {
        flush_events(100);
        pjsip_tpmgr_unregister_tpfactory(pjsip_endpt_get_tpmgr(endpt),
                                         tpfactory);
    }

    flush_events(500);

    if (pool)
        pjsip_endpt_release_pool(endpt, pool);

    return rc;
}


/*
 * The part of an oversized request that did not fit the receive buffer must
 * not be parsed as a new message. The request embeds another one exactly
 * where the buffer ends, and a valid request follows on the same connection:
 * - when the body overflows, only the valid request must be received,
 * - when the header block overflows, the rest takes too long to arrive, or
 *   Content-Length is implausible, missing or invalid, the end of the request
 *   is unknown, so nothing more must be received and the connection must be
 *   closed.
 */
enum rx_overflow_type
{
    RX_OVERFLOW_BODY,
    RX_OVERFLOW_HDR,
    RX_OVERFLOW_CLEN,
    RX_OVERFLOW_TIMEOUT,
    RX_OVERFLOW_NO_CLEN,
    RX_OVERFLOW_BAD_CLEN
};

static volatile int rx_overflow_embedded_cnt;
static volatile int rx_overflow_next_cnt;
static volatile int rx_overflow_disc_cnt;
static volatile int rx_overflow_usable_cnt;
static pj_status_t rx_overflow_exp_status;
static unsigned rx_overflow_age_sec;
static pjsip_tpfactory *rx_overflow_factory;
static pjsip_tp_state_callback rx_overflow_old_state_cb;

/* Once reported as disconnected, the transport must not be reusable, and all
 * further input must be discarded.
 */
static void rx_overflow_on_tp_state(pjsip_transport *tp,
                                    pjsip_transport_state state,
                                    const pjsip_transport_state_info *info)
{
    if (tp->factory == rx_overflow_factory &&
        state == PJSIP_TP_STATE_DISCONNECTED &&
        info->status == rx_overflow_exp_status)
    {
        ++rx_overflow_disc_cnt;
        if (!tp->is_shutdown || tp->rx_skip_len != ~(pj_size_t)0)
            ++rx_overflow_usable_cnt;
    }
    if (rx_overflow_old_state_cb)
        (*rx_overflow_old_state_cb)(tp, state, info);
}

/* Once the discarding has started, make it look older than it is. */
static void rx_overflow_set_age(pjsip_tp_dropped_data *data)
{
    pj_timestamp freq;

    if (data->tp->factory != rx_overflow_factory || data->tp->rx_skip_len == 0)
        return;

    pj_get_timestamp_freq(&freq);
    for (; rx_overflow_age_sec > 0; --rx_overflow_age_sec)
        pj_sub_timestamp(&data->tp->rx_skip_ts, &freq);
}

static pj_bool_t rx_overflow_on_rx_request(pjsip_rx_data *rdata)
{
    const pj_str_t *call_id = &rdata->msg_info.cid->id;

    if (pj_strcmp2(call_id, "rxovf-embedded") == 0) {
        ++rx_overflow_embedded_cnt;
        return PJ_TRUE;
    }
    if (pj_strcmp2(call_id, "rxovf-next") == 0) {
        /* A wrong start of the message would give another method. */
        if (rdata->msg_info.msg->line.req.method.id == PJSIP_OPTIONS_METHOD)
            ++rx_overflow_next_cnt;
        return PJ_TRUE;
    }
    return PJ_FALSE;
}

static pjsip_module rx_overflow_mod =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-rxovf", 9 },                 /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER - 1,   /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &rx_overflow_on_rx_request,         /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    NULL,                               /* on_tx_request.       */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

/* Print the start of a request, up to but not including Content-Length. */
static int rx_overflow_print_req(char *buf, pj_size_t size, const char *id)
{
    return pj_ansi_snprintf(buf, size,
                    "OPTIONS sip:overflow@127.0.0.1 SIP/2.0\r\n"
                    "Via: SIP/2.0/TCP 127.0.0.1:5060;branch=z9hG4bK-%s\r\n"
                    "Max-Forwards: 70\r\n"
                    "From: <sip:tester@127.0.0.1>;tag=rxovf\r\n"
                    "To: <sip:overflow@127.0.0.1>\r\n"
                    "Call-ID: %s\r\n"
                    "CSeq: 1 OPTIONS\r\n", id, id);
}

static int rx_overflow_framing_test(enum rx_overflow_type type)
{
    const char *title[] = { "oversized body", "oversized header block",
                            "request with a false Content-Length",
                            "late oversized body",
                            "request without Content-Length",
                            "request with an invalid Content-Length" };
    const pj_bool_t exp_close = (type != RX_OVERFLOW_BODY);
    /* Odd chunk size, so that reads start at either half of a CRLF. */
    enum { TIMEOUT_MSEC = 10000, CHUNK = 1023, EXTRA = 4096 };
    const char *END_HDR = "Content-Length: 0\r\n\r\n";
    pjsip_tpmgr *tpmgr = pjsip_endpt_get_tpmgr(endpt);
    pjsip_tpfactory *tpfactory = NULL;
    pj_pool_t *pool = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in rem_addr;
    pj_time_val deadline, now;
    pj_size_t buf_size, len, body_start, sent_total;
    pj_bool_t closed = PJ_FALSE;
    char *buf;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "  rest of %s is not parsed as a new message",
                         title[type]));

    buf_size = PJSIP_MAX_PKT_LEN + EXTRA + 1024;
    pool = pjsip_endpt_create_pool(endpt, "rxovf", buf_size + 1024, 1024);
    if (pool == NULL)
        return -600;

    rx_overflow_embedded_cnt = rx_overflow_next_cnt = 0;
    rx_overflow_disc_cnt = rx_overflow_usable_cnt = 0;
    rx_overflow_exp_status = type == RX_OVERFLOW_NO_CLEN? PJSIP_EMISSINGHDR :
                             type == RX_OVERFLOW_BAD_CLEN? PJSIP_EINVALIDHDR :
                             PJSIP_ERXOVERFLOW;
    rx_overflow_age_sec = type == RX_OVERFLOW_TIMEOUT?
                          PJSIP_TD_TIMEOUT / 1000 + 1 :
                          PJSIP_TD_TIMEOUT / 1000 / 2;
    status = pjsip_endpt_register_module(endpt, &rx_overflow_mod);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to register module", status);
        pjsip_endpt_release_pool(endpt, pool);
        return -605;
    }

    status = pjsip_tcp_transport_start(endpt, NULL, 1, &tpfactory);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to start TCP listener", status);
        rc = -610;
        goto on_return;
    }

    rx_overflow_factory = tpfactory;
    rx_overflow_old_state_cb = pjsip_tpmgr_get_state_cb(tpmgr);
    pjsip_tpmgr_set_state_cb(tpmgr, &rx_overflow_on_tp_state);
    pjsip_tpmgr_set_drop_data_cb(tpmgr, &rx_overflow_set_age);

    status = pj_sockaddr_in_init(&rem_addr, &tpfactory->addr_name.host,
                                 (pj_uint16_t)tpfactory->addr_name.port);
    if (status == PJ_SUCCESS)
        status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &sock);
    if (status == PJ_SUCCESS)
        status = pj_sock_connect(sock, &rem_addr, sizeof(rem_addr));
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to connect to TCP listener", status);
        rc = -615;
        goto on_return;
    }

    /* The oversized request, padded up to the end of the receive buffer. */
    buf = (char*) pj_pool_alloc(pool, buf_size);
    len = rx_overflow_print_req(buf, buf_size, "rxovf-big");
    if (type == RX_OVERFLOW_HDR) {
        len += pj_ansi_snprintf(buf + len, buf_size - len, "X-Pad: ");
        body_start = 0;
    } else {
        if (type == RX_OVERFLOW_CLEN) {
            len += pj_ansi_snprintf(buf + len, buf_size - len,
                                    "Content-Length: 2000000000\r\n");
        } else if (type == RX_OVERFLOW_BAD_CLEN) {
            len += pj_ansi_snprintf(buf + len, buf_size - len,
                                    "Content-Length: 99999999999\r\n");
        } else if (type != RX_OVERFLOW_NO_CLEN) {
            len += pj_ansi_snprintf(buf + len, buf_size - len,
                                    "Content-Length: %u\r\n",
                                    (unsigned)(PJSIP_MAX_PKT_LEN + EXTRA));
        }
        len += pj_ansi_snprintf(buf + len, buf_size - len, "\r\n");
        body_start = len;
    }
    pj_memset(buf + len, 'x', PJSIP_MAX_PKT_LEN - len);
    len = PJSIP_MAX_PKT_LEN;

    /* The embedded request, as header value or as part of the body. */
    len += rx_overflow_print_req(buf + len, buf_size - len, "rxovf-embedded");
    len += pj_ansi_snprintf(buf + len, buf_size - len, "%s", END_HDR);

    /* End the body with CRLFs, which must not be taken as keep-alive. */
    if (type != RX_OVERFLOW_HDR) {
        while (len < body_start + PJSIP_MAX_PKT_LEN + EXTRA) {
            buf[len] = ((len - body_start) & 1)? '\n' : '\r';
            ++len;
        }
        buf[len - 1] = 'x';
    }

    /* The valid request. */
    len += rx_overflow_print_req(buf + len, buf_size - len, "rxovf-next");
    len += pj_ansi_snprintf(buf + len, buf_size - len, "%s", END_HDR);

    for (sent_total = 0; sent_total < len; ) {
        pj_ssize_t chunk = len - sent_total;

        if (chunk > CHUNK)
            chunk = CHUNK;

        status = pj_sock_send(sock, buf + sent_total, &chunk, 0);
        if (status != PJ_SUCCESS) {
            /* The connection may be closed already. */
            if (exp_close)
                break;
            app_perror("   error: unable to send the requests", status);
            rc = -620;
            goto on_return;
        }
        sent_total += chunk;
        flush_events(1);
    }

    pj_gettimeofday(&deadline);
    deadline.msec += TIMEOUT_MSEC;
    pj_time_val_normalize(&deadline);

    while (exp_close? !closed : rx_overflow_next_cnt == 0) {
        pj_fd_set_t rset;
        pj_time_val zero = { 0, 0 };

        flush_events(10);

        PJ_FD_ZERO(&rset);
        PJ_FD_SET(sock, &rset);
        if (!closed &&
            pj_sock_select((int)sock + 1, &rset, NULL, NULL, &zero) > 0)
        {
            char tmp[512];
            pj_ssize_t received = sizeof(tmp);

            status = pj_sock_recv(sock, tmp, &received, 0);
            closed = (status != PJ_SUCCESS || received <= 0);
        }

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, deadline))
            break;
    }

    if (rx_overflow_embedded_cnt != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: the embedded request was received"));
        rc = -625;
    } else if (rx_overflow_next_cnt != (exp_close? 0 : 1)) {
        PJ_LOG(3,(THIS_FILE, "   error: the next request was received %d "
                             "time(s)", rx_overflow_next_cnt));
        rc = -630;
    } else if (closed != exp_close) {
        PJ_LOG(3,(THIS_FILE, "   error: the connection was %sclosed",
                  closed? "" : "not "));
        rc = -635;
    } else if (rx_overflow_disc_cnt != (exp_close? 1 : 0) ||
               rx_overflow_usable_cnt != 0)
    {
        PJ_LOG(3,(THIS_FILE, "   error: %d disconnection(s) reported, %d "
                             "with a usable transport",
                  rx_overflow_disc_cnt, rx_overflow_usable_cnt));
        rc = -640;
    }

on_return:
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);

    if (tpfactory) {
        flush_events(100);
        if (rx_overflow_factory) {
            pjsip_tpmgr_set_drop_data_cb(tpmgr, NULL);
            pjsip_tpmgr_set_state_cb(tpmgr, rx_overflow_old_state_cb);
            rx_overflow_factory = NULL;
        }
        pjsip_tpmgr_unregister_tpfactory(tpmgr, tpfactory);
    }

    flush_events(500);

    pjsip_endpt_unregister_module(endpt, &rx_overflow_mod);
    pjsip_endpt_release_pool(endpt, pool);

    return rc;
}


/*
 * Both header block terminators the parser accepts: pjsip_find_msg() ends
 * the headers at "\n\r\n", so a last header line closed by a bare LF is a
 * complete header block too.
 */
int transport_rx_overflow_test(void)
{
    int i, rc;

    rc = rx_overflow_test("\r\n", "z9hG4bK-rxovf-crlf");
    if (rc != 0)
        return rc;

    rc = rx_overflow_test("\n", "z9hG4bK-rxovf-lf");
    if (rc != 0)
        return rc;

    for (i = RX_OVERFLOW_BODY; i <= RX_OVERFLOW_BAD_CLEN; ++i) {
        rc = rx_overflow_framing_test((enum rx_overflow_type)i);
        if (rc != 0)
            return rc;
    }

    return 0;
}
#else   /* PJ_HAS_TCP */
int transport_tcp_test(void)
{
    return 0;
}
int transport_tcp_keep_alive_test(void)
{
    return 0;
}
int transport_rx_overflow_test(void)
{
    return 0;
}
#endif  /* PJ_HAS_TCP */
