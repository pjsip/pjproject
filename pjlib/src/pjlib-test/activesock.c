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

/**
 * \page page_pjlib_activesock_test Test: Active Socket
 *
 * This file is <b>pjlib-test/activesock.c</b>
 *
 * \include pjlib-test/activesock.c
 */

#if INCLUDE_ACTIVESOCK_TEST

#define THIS_FILE   "activesock.c"

#define ERR(r__)  { ret=r__; goto on_return; }

/*******************************************************************
 * Simple UDP echo server.
 */
struct udp_echo_srv
{
    pj_activesock_t     *asock;
    pj_bool_t            echo_enabled;
    pj_uint16_t          port;
    pj_ioqueue_op_key_t  send_key;
    pj_status_t          status;
    unsigned             rx_cnt;
    unsigned             rx_err_cnt, tx_err_cnt;
};

static void udp_echo_err(const char *title, pj_status_t status)
{
    char errmsg[PJ_ERR_MSG_SIZE];

    pj_strerror(status, errmsg, sizeof(errmsg));
    PJ_LOG(3,(THIS_FILE, "   error: %s: %s", title, errmsg));
}

static pj_bool_t udp_echo_srv_on_data_recvfrom(pj_activesock_t *asock,
                                               void *data,
                                               pj_size_t size,
                                               const pj_sockaddr_t *src_addr,
                                               int addr_len,
                                               pj_status_t status)
{
    struct udp_echo_srv *srv;
    pj_ssize_t sent;


    srv = (struct udp_echo_srv*) pj_activesock_get_user_data(asock);

    if (status != PJ_SUCCESS) {
        srv->status = status;
        srv->rx_err_cnt++;
        udp_echo_err("recvfrom() callback", status);
        return PJ_TRUE;
    }

    srv->rx_cnt++;

    /* Send back if echo is enabled */
    if (srv->echo_enabled) {
        sent = size;
        srv->status = pj_activesock_sendto(asock, &srv->send_key, data, 
                                           &sent, 0,
                                           src_addr, addr_len);
        if (srv->status != PJ_SUCCESS && srv->status != PJ_EPENDING) {
            srv->tx_err_cnt++;
            udp_echo_err("sendto()", srv->status);
        }
    }

    return PJ_TRUE;
}


static pj_status_t udp_echo_srv_create(pj_pool_t *pool,
                                       pj_ioqueue_t *ioqueue,
                                       pj_bool_t enable_echo,
                                       struct udp_echo_srv **p_srv)
{
    struct udp_echo_srv *srv;
    pj_sockaddr addr;
    pj_activesock_cb activesock_cb;
    pj_status_t status;

    srv = PJ_POOL_ZALLOC_T(pool, struct udp_echo_srv);
    srv->echo_enabled = enable_echo;

    pj_sockaddr_in_init(&addr.ipv4, NULL, 0);

    pj_bzero(&activesock_cb, sizeof(activesock_cb));
    activesock_cb.on_data_recvfrom = &udp_echo_srv_on_data_recvfrom;

    status = pj_activesock_create_udp(pool, &addr, NULL, ioqueue, &activesock_cb, 
                                      srv, &srv->asock, &addr);
    if (status != PJ_SUCCESS) {
        udp_echo_err("pj_activesock_create()", status);
        return status;
    }

    srv->port = pj_ntohs(addr.ipv4.sin_port);

    pj_ioqueue_op_key_init(&srv->send_key, sizeof(srv->send_key));

    status = pj_activesock_start_recvfrom(srv->asock, pool, 32, 0);
    if (status != PJ_SUCCESS) {
        pj_activesock_close(srv->asock);
        udp_echo_err("pj_activesock_start_recvfrom()", status);
        return status;
    }


    *p_srv = srv;
    return PJ_SUCCESS;
}

static void udp_echo_srv_destroy(struct udp_echo_srv *srv)
{
    pj_activesock_close(srv->asock);
}

/*******************************************************************
 * UDP ping pong test (send packet back and forth between two UDP echo
 * servers.
 */
/* was udp_ping_pong_test(void) */
static int activesock_test0(void)
{
    pj_ioqueue_t *ioqueue = NULL;
    pj_pool_t *pool = NULL;
    struct udp_echo_srv *srv1=NULL, *srv2=NULL;
    pj_bool_t need_send = PJ_TRUE;
    unsigned data = 0;
    int count, ret;
    pj_status_t status;

    pool = pj_pool_create(mem, "pingpong", 512, 512, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -10);

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &ioqueue), NULL, ERR(-20))
    PJ_TEST_SUCCESS(udp_echo_srv_create(pool, ioqueue, PJ_TRUE, &srv1), 
                    NULL, ERR(-30));
    PJ_TEST_SUCCESS(udp_echo_srv_create(pool, ioqueue, PJ_TRUE, &srv2),
                    NULL, ERR(-40));

    /* initiate the first send */
    for (count=0; count<1000; ++count) {
        unsigned last_rx1, last_rx2;
        unsigned i;

        if (need_send) {
            pj_str_t loopback;
            pj_sockaddr_in addr;
            pj_ssize_t sent;

            ++data;

            sent = sizeof(data);
            loopback = pj_str("127.0.0.1");
            pj_sockaddr_in_init(&addr, &loopback, srv2->port);
            status = pj_activesock_sendto(srv1->asock, &srv1->send_key,
                                          &data, &sent, 0,
                                          &addr, sizeof(addr));
            PJ_TEST_TRUE(status==PJ_SUCCESS || status==PJ_EPENDING,
                         "pj_activesock_sendto()", ERR(-50));

            need_send = PJ_FALSE;
        }

        last_rx1 = srv1->rx_cnt;
        last_rx2 = srv2->rx_cnt;

        for (i=0; i<10 && last_rx1 == srv1->rx_cnt && last_rx2 == srv2->rx_cnt; ++i) {
            pj_time_val delay = {0, 10};
#ifdef PJ_SYMBIAN
            PJ_UNUSED_ARG(delay);
            pj_symbianos_poll(-1, 100);
#else
            pj_ioqueue_poll(ioqueue, &delay);
#endif
        }

        PJ_TEST_EQ(srv1->rx_err_cnt+srv1->tx_err_cnt, 0, NULL, ERR(-60));
        PJ_TEST_EQ(srv2->rx_err_cnt+srv2->tx_err_cnt, 0, NULL, ERR(-62));
        PJ_TEST_TRUE(last_rx1 != srv1->rx_cnt || last_rx2 != srv2->rx_cnt,
                     "timeout/packets have been lost", ERR(-70));
    }

    ret = 0;

on_return:
    if (srv2)
        udp_echo_srv_destroy(srv2);
    if (srv1)
        udp_echo_srv_destroy(srv1);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);
    
    return ret;
}



#if PJ_HAS_TCP

#define SIGNATURE   0xdeadbeef
struct tcp_pkt
{
    pj_uint32_t signature;
    pj_uint32_t seq;
    char        fill[513];
};

struct tcp_state
{
    pj_bool_t   err;
    pj_bool_t   sent;
    pj_uint32_t next_recv_seq;
    pj_uint8_t  pkt[600];
};

struct send_key
{
    pj_ioqueue_op_key_t op_key;
};


static pj_bool_t tcp_on_data_read(pj_activesock_t *asock,
                                  void *data,
                                  pj_size_t size,
                                  pj_status_t status,
                                  pj_size_t *remainder)
{
    struct tcp_state *st = (struct tcp_state*) pj_activesock_get_user_data(asock);
    char *next = (char*) data;

    if (status != PJ_SUCCESS && status != PJ_EPENDING) {
        PJ_LOG(1,("", "   err: status=%d", status));
        st->err = PJ_TRUE;
        return PJ_FALSE;
    }

    while (size >= sizeof(struct tcp_pkt)) {
        struct tcp_pkt *tcp_pkt = (struct tcp_pkt*) next;

        if (tcp_pkt->signature != SIGNATURE) {
            PJ_LOG(1,("", "   err: invalid signature at seq=%d", 
                          st->next_recv_seq));
            st->err = PJ_TRUE;
            return PJ_FALSE;
        }
        if (tcp_pkt->seq != st->next_recv_seq) {
            PJ_LOG(1,("", "   err: wrong sequence"));
            st->err = PJ_TRUE;
            return PJ_FALSE;
        }

        st->next_recv_seq++;
        next += sizeof(struct tcp_pkt);
        size -= sizeof(struct tcp_pkt);
    }

    if (size) {
        pj_memmove(data, next, size);
        *remainder = size;
    }

    return PJ_TRUE;
}

static pj_bool_t tcp_on_data_sent(pj_activesock_t *asock,
                                  pj_ioqueue_op_key_t *op_key,
                                  pj_ssize_t sent)
{
    struct tcp_state *st=(struct tcp_state*)pj_activesock_get_user_data(asock);

    PJ_UNUSED_ARG(op_key);

    st->sent = 1;

    if (sent < 1) {
        st->err = PJ_TRUE;
        return PJ_FALSE;
    }

    return PJ_TRUE;
}

/* was tcp_perf_test() */
static int activesock_test1(void)
{
    enum { COUNT=10000 };
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_sock_t sock1=PJ_INVALID_SOCKET, sock2=PJ_INVALID_SOCKET;
    pj_activesock_t *asock1 = NULL, *asock2 = NULL;
    pj_activesock_cb cb;
    struct tcp_state *state1, *state2;
    unsigned i;
    int ret = 0;
    pj_status_t status = PJ_SUCCESS;

    pool = pj_pool_create(mem, "activesock_test1", 256, 256, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -10);

    PJ_TEST_SUCCESS( app_socketpair(pj_AF_INET(), pj_SOCK_STREAM(), 0, &sock1,
                                    &sock2),
                     NULL, ERR(-100));
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &ioqueue),
                    NULL, ERR(-110));

    pj_bzero(&cb, sizeof(cb));
    cb.on_data_read = &tcp_on_data_read;
    cb.on_data_sent = &tcp_on_data_sent;

    state1 = PJ_POOL_ZALLOC_T(pool, struct tcp_state);
    PJ_TEST_SUCCESS(pj_activesock_create(pool, sock1, pj_SOCK_STREAM(), 
                                         NULL, ioqueue, &cb, state1, &asock1),
                    NULL, ERR(-120));

    state2 = PJ_POOL_ZALLOC_T(pool, struct tcp_state);
    PJ_TEST_SUCCESS(pj_activesock_create(pool, sock2, pj_SOCK_STREAM(), NULL,
                                         ioqueue, &cb, state2, &asock2),
                    NULL, ERR(-130));
    PJ_TEST_SUCCESS(pj_activesock_start_read(asock1, pool, 1000, 0),
                    NULL, ERR(-140));

    /* Send packet as quickly as possible */
    for (i=0; i<COUNT && !state1->err && !state2->err; ++i) {
        struct tcp_pkt *pkt;
        struct send_key send_key[2], *op_key;
        pj_ssize_t len;

        pkt = (struct tcp_pkt*)state2->pkt;
        pkt->signature = SIGNATURE;
        pkt->seq = i;
        pj_memset(pkt->fill, 'a', sizeof(pkt->fill));

        op_key = &send_key[i%2];
        pj_ioqueue_op_key_init(&op_key->op_key, sizeof(*op_key));

        state2->sent = PJ_FALSE;
        len = sizeof(*pkt);
        status = pj_activesock_send(asock2, &op_key->op_key, pkt, &len, 0);
        if (status == PJ_EPENDING) {
            do {
#if PJ_SYMBIAN
                pj_symbianos_poll(-1, -1);
#else
                pj_ioqueue_poll(ioqueue, NULL);
#endif
            } while (!state2->sent);
        } else {
#if PJ_SYMBIAN
                /* The Symbian socket always returns PJ_SUCCESS for TCP send,
                 * eventhough the remote end hasn't received the data yet.
                 * If we continue sending, eventually send() will block,
                 * possibly because the send buffer is full. So we need to
                 * poll the ioqueue periodically, to let receiver gets the 
                 * data.
                 */
                pj_symbianos_poll(-1, 0);
#endif
                PJ_TEST_SUCCESS(status, "send error", ERR(-180));
                if (status == PJ_SUCCESS) {
                    PJ_TEST_EQ(len, sizeof(*pkt), 
                               "shouldn't report partial sent", ERR(-190));
                }
        }

#ifndef PJ_SYMBIAN
        for (;;) {
            pj_time_val timeout = {0, 10};
            if (pj_ioqueue_poll(ioqueue, &timeout) < 1)
                break;
        }
#endif

    }

    /* Wait until everything has been sent/received */
    if (state1->next_recv_seq < COUNT) {
#ifdef PJ_SYMBIAN
        while (pj_symbianos_poll(-1, 1000) == PJ_TRUE)
            ;
#else
        pj_time_val delay = {0, 100};
        while (pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
#endif
    }

    if (status == PJ_EPENDING)
        status = PJ_SUCCESS;

    /* this should not happen. non-success should have been dealt with */
    PJ_TEST_SUCCESS(status, NULL, ERR(-182));
    
    PJ_TEST_EQ(state1->err, 0, NULL, ERR(-183));
    PJ_TEST_EQ(state2->err, 0, NULL, ERR(-186));
    PJ_TEST_EQ(state1->next_recv_seq, COUNT, 
               "not all packets are received", ERR(-195));

on_return:
    if (asock2)
        pj_activesock_close(asock2);
    if (asock1)
        pj_activesock_close(asock1);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);

    return ret;
}

/*
 * Test that send callbacks are invoked even after activesock is closed.
 * This verifies the fix for #4864/#4878 where pending write callbacks
 * were silently dropped, leaking tdata references in upper layers.
 */
struct close_test_state
{
    int cb_count;
};

static pj_bool_t close_test_on_data_sent(pj_activesock_t *asock,
                                         pj_ioqueue_op_key_t *op_key,
                                         pj_ssize_t sent)
{
    struct close_test_state *st;

    PJ_UNUSED_ARG(op_key);
    PJ_UNUSED_ARG(sent);

    st = (struct close_test_state*)pj_activesock_get_user_data(asock);
    if (st)
        st->cb_count++;

    return PJ_TRUE;
}

static int activesock_close_send_cb_test(void)
{
    enum { COUNT = 100 };
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_sock_t sock1 = PJ_INVALID_SOCKET, sock2 = PJ_INVALID_SOCKET;
    pj_activesock_t *asock1 = NULL, *asock2 = NULL;
    pj_activesock_cb cb;
    struct close_test_state state;
    struct send_key op_keys[COUNT];
    pj_time_val delay = {0, 100};
    int pending_count = 0;
    unsigned i;
    int ret = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "..activesock close with pending send CB test"));

    pool = pj_pool_create(mem, "close_send_cb", 256, 256, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -500);

    PJ_TEST_SUCCESS(app_socketpair(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                   &sock1, &sock2),
                    NULL, ERR(-510));
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &ioqueue),
                    NULL, ERR(-520));

    pj_bzero(&cb, sizeof(cb));
    cb.on_data_sent = &close_test_on_data_sent;

    pj_bzero(&state, sizeof(state));
    PJ_TEST_SUCCESS(pj_activesock_create(pool, sock2, pj_SOCK_STREAM(),
                                         NULL, ioqueue, &cb, &state,
                                         &asock2),
                    NULL, ERR(-530));

    /* Create asock1 just to keep sock1 alive (peer side) */
    PJ_TEST_SUCCESS(pj_activesock_create(pool, sock1, pj_SOCK_STREAM(),
                                         NULL, ioqueue, &cb, NULL, &asock1),
                    NULL, ERR(-535));

    /* Shrink send buffer so fast-track fails quickly, forcing sends
     * through the async ioqueue path.
     */
    {
        int sndbuf = 1024;
        pj_sock_setsockopt(sock2, pj_SOL_SOCKET(), pj_SO_SNDBUF(),
                           &sndbuf, sizeof(sndbuf));
    }

    /* Send multiple packets without polling, they should queue up */
    for (i = 0; i < COUNT; ++i) {
        struct tcp_pkt pkt;
        pj_ssize_t len;

        pkt.signature = SIGNATURE;
        pkt.seq = i;
        pj_memset(pkt.fill, 'a', sizeof(pkt.fill));

        pj_ioqueue_op_key_init(&op_keys[i].op_key,
                               sizeof(op_keys[i]));

        len = sizeof(pkt);
        status = pj_activesock_send(asock2, &op_keys[i].op_key,
                                    &pkt, &len, 0);
        if (status == PJ_EPENDING) {
            pending_count++;
        } else if (status != PJ_SUCCESS) {
            break;
        }
    }

    /* Close the activesock while sends are pending. The send callbacks
     * MUST still be invoked so upper layers can free resources.
     */
    pj_activesock_close(asock2);
    asock2 = NULL;

    /* Poll to process any remaining ioqueue events. On IOCP, each
     * cancelled overlapped op needs a separate poll to dequeue from
     * the completion port. Poll until all callbacks received or
     * timeout (~20s worst case, but early-break when done).
     */
    for (i = 0; i < 200; ++i) {
        pj_ioqueue_poll(ioqueue, &delay);
        if (state.cb_count >= pending_count && pending_count > 0)
            break;
    }

    PJ_LOG(3, (THIS_FILE, "...pending=%d, callbacks=%d",
               pending_count, state.cb_count));

    if (pending_count == 0) {
        /* All sends completed synchronously (fast-track succeeded).
         * The async drain path is not exercised in this run. To force
         * async path, set PJ_IOQUEUE_FAST_TRACK=0 in config_site.h.
         */
        PJ_LOG(3, (THIS_FILE, "...async path not exercised, skipping"));
    } else {
        /* All pending sends must have received a callback */
        PJ_TEST_GTE(state.cb_count, pending_count,
                    "not all pending send callbacks were invoked",
                    ERR(-540));
    }

on_return:
    if (asock2)
        pj_activesock_close(asock2);
    if (asock1)
        pj_activesock_close(asock1);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);

    return ret;
}

/*
 * Close the active socket while an accepted connection is on its way to the
 * application. The connection must be closed if the application does not get
 * it any more, and must stay open if the application has got it.
 */
struct accept_close_test
{
    pj_pool_t           *pool;
    pj_ioqueue_t        *ioqueue;
    pj_activesock_t     *asock;
    pj_sock_t            client;
    pj_sock_t            new_sock;
    int                  cb_count;
    volatile pj_bool_t   quit;

    /* The ioqueue may keep these until the active socket is closed */
    pj_ioqueue_op_key_t  send_key;
    char                 send_data;
};

typedef pj_bool_t accept_close_cb(pj_activesock_t *asock, pj_sock_t newsock,
                                  const pj_sockaddr_t *src_addr,
                                  int src_addr_len);

/* Create the active socket and connect a client, without polling */
static pj_status_t accept_close_init(struct accept_close_test *st,
                                     pj_activesock_cfg *cfg,
                                     accept_close_cb *on_accept)
{
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_sock_t listener = PJ_INVALID_SOCKET;
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    pj_activesock_cb cb;
    pj_status_t status;

    pj_bzero(st, sizeof(*st));
    st->client = st->new_sock = PJ_INVALID_SOCKET;
    pj_bzero(&cb, sizeof(cb));
    cb.on_accept_complete = on_accept;
    pj_sockaddr_in_init(&addr, &loopback, 0);

    st->pool = pj_pool_create(mem, "close_accept", 512, 512, NULL);
    if (!st->pool)
        return PJ_ENOMEM;

    status = pj_ioqueue_create(st->pool, 4, &st->ioqueue);
    if (status == PJ_SUCCESS)
        status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &listener);
    if (status != PJ_SUCCESS)
        return status;

    status = pj_sock_bind(listener, &addr, sizeof(addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(listener, &addr, &addr_len);
    if (status == PJ_SUCCESS)
        status = pj_sock_listen(listener, 5);
    if (status == PJ_SUCCESS)
        status = pj_activesock_create(st->pool, listener, pj_SOCK_STREAM(),
                                      cfg, st->ioqueue, &cb, st, &st->asock);
    if (status != PJ_SUCCESS) {
        pj_sock_close(listener);
        return status;
    }

    status = pj_activesock_start_accept(st->asock, st->pool);
    if (status == PJ_SUCCESS)
        status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                &st->client);
    if (status == PJ_SUCCESS)
        status = pj_sock_connect(st->client, &addr, sizeof(addr));
    return status;
}

static void accept_close_destroy(struct accept_close_test *st)
{
    if (st->asock)
        pj_activesock_close(st->asock);
    if (st->client != PJ_INVALID_SOCKET)
        pj_sock_close(st->client);
    if (st->new_sock != PJ_INVALID_SOCKET)
        pj_sock_close(st->new_sock);
    if (st->ioqueue)
        pj_ioqueue_destroy(st->ioqueue);
    if (st->pool)
        pj_pool_release(st->pool);
}

static pj_bool_t accept_close_on_accept(pj_activesock_t *asock,
                                        pj_sock_t newsock,
                                        const pj_sockaddr_t *src_addr,
                                        int src_addr_len)
{
    struct accept_close_test *st;

    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    st = (struct accept_close_test*)pj_activesock_get_user_data(asock);
    st->cb_count++;
    st->new_sock = newsock;
    pj_activesock_close(asock);
    st->asock = NULL;

    return PJ_TRUE;
}

/* The application keeps its connection when it closes the active socket */
static int activesock_close_in_accept_test(void)
{
    const pj_time_val delay = { 0, 100 };
    struct accept_close_test state;
    pj_sockaddr_in addr;
    int i, addr_len = sizeof(addr), ret = 0;

    PJ_LOG(3, (THIS_FILE, "..activesock close in accept CB test"));

    PJ_TEST_SUCCESS(accept_close_init(&state, NULL, &accept_close_on_accept),
                    NULL, ERR(-600));
    for (i = 0; i < 100 && state.cb_count == 0; ++i)
        pj_ioqueue_poll(state.ioqueue, &delay);
    PJ_TEST_EQ(state.cb_count, 1, "wrong number of callbacks", ERR(-601));
    PJ_TEST_SUCCESS(pj_sock_getpeername(state.new_sock, &addr, &addr_len),
                    "connection of the application has been closed",
                    ERR(-602));

on_return:
    accept_close_destroy(&state);
    return ret;
}

#if PJ_HAS_THREADS
/* Nothing is sent, so the client gets readable when it is disconnected */
static pj_bool_t accept_close_is_closed(pj_sock_t client, long timeout_sec)
{
    pj_time_val timeout = { 0, 0 };
    pj_fd_set_t rset;

    timeout.sec = timeout_sec;
    PJ_FD_ZERO(&rset);
    PJ_FD_SET(client, &rset);
    return pj_sock_select((int)client+1, &rset, NULL, NULL, &timeout) == 1;
}

static int accept_close_thread(void *arg)
{
    struct accept_close_test *st = (struct accept_close_test*)arg;

    pj_activesock_close(st->asock);
    return 0;
}

/* Sending fails with PJ_EINVALIDOP as soon as the closing has begun */
static pj_bool_t accept_close_wait_shutdown(struct accept_close_test *st)
{
    unsigned i;

    pj_ioqueue_op_key_init(&st->send_key, sizeof(st->send_key));
    for (i = 0; i < 1000; ++i) {
        pj_ssize_t len = sizeof(st->send_data);

        if (pj_activesock_send(st->asock, &st->send_key, &st->send_data, &len,
                               0) == PJ_EINVALIDOP)
        {
            return PJ_TRUE;
        }
        pj_thread_sleep(10);
    }
    return PJ_FALSE;
}

/* The accept completes after another thread has begun the closing */
static int activesock_close_before_accept_test(void)
{
    const pj_time_val delay = { 0, 100 };
    struct accept_close_test state;
    pj_activesock_cfg cfg;
    pj_pool_t *pool;
    pj_grp_lock_t *grp_lock = NULL;
    pj_thread_t *thread = NULL;
    pj_bool_t closed = PJ_FALSE;
    int i, ret = 0;

    PJ_LOG(3, (THIS_FILE, "..activesock close before accept CB test"));

    pool = pj_pool_create(mem, "close_accept_lock", 512, 512, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -610);
    PJ_TEST_SUCCESS(pj_grp_lock_create(pool, NULL, &grp_lock), NULL,
                    { pj_pool_release(pool); return -611; });
    pj_grp_lock_add_ref(grp_lock);

    /* This lock stops the other thread inside pj_activesock_close() */
    pj_grp_lock_acquire(grp_lock);

    pj_activesock_cfg_default(&cfg);
    cfg.grp_lock = grp_lock;
    PJ_TEST_SUCCESS(accept_close_init(&state, &cfg, &accept_close_on_accept),
                    NULL, ERR(-612));
    PJ_TEST_SUCCESS(pj_thread_create(pool, "close", &accept_close_thread,
                                     &state, 0, 0, &thread),
                    NULL, ERR(-613));
    PJ_TEST_TRUE(accept_close_wait_shutdown(&state),
                 "active socket is not being closed", ERR(-614));

    /* The listener is still open, so only the accept can close the client */
    for (i = 0; i < 100 && !closed && state.cb_count == 0; ++i) {
        pj_ioqueue_poll(state.ioqueue, &delay);
        closed = accept_close_is_closed(state.client, 0);
    }
    PJ_TEST_EQ(state.cb_count, 0, "callback after closing", ERR(-615));
    PJ_TEST_TRUE(closed, "accepted connection is still open", ERR(-616));

on_return:
    pj_grp_lock_release(grp_lock);
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
        state.asock = NULL;
    }
    pj_grp_lock_dec_ref(grp_lock);
    accept_close_destroy(&state);
    pj_pool_release(pool);
    return ret;
}

static pj_bool_t accept_close_race_on_accept(pj_activesock_t *asock,
                                             pj_sock_t newsock,
                                             const pj_sockaddr_t *src_addr,
                                             int src_addr_len)
{
    PJ_UNUSED_ARG(asock);
    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    pj_sock_close(newsock);
    return PJ_TRUE;
}

static int accept_close_poll_thread(void *arg)
{
    struct accept_close_test *st = (struct accept_close_test*)arg;
    const pj_time_val delay = { 0, 10 };

    while (!st->quit)
        pj_ioqueue_poll(st->ioqueue, &delay);
    return 0;
}

/* Close while another thread reports the accept, with concurrency allowed.
 * This hits the critical moments reliably only if PJ_RACE_ME is enabled.
 */
static int activesock_close_accept_race_test(void)
{
    enum { ROUND_CNT = 100, STEP_CNT = 50, STEP_USEC = 25 };
    pj_activesock_cfg cfg;
    int n, ret = 0;

    PJ_LOG(3, (THIS_FILE, "..activesock close and accept race test"));

    if (pj_ansi_strcmp(pj_ioqueue_name(), "iocp") == 0) {
        /* The IOCP ioqueue itself still leaks a connection in this race */
        PJ_LOG(3, (THIS_FILE, "...skipped with IOCP"));
        return 0;
    }
    if (!PJTEST_TIME_PASSES_WHEN_BUSY) {
        /* The wait below would never end */
        PJ_LOG(3, (THIS_FILE, "...skipped, the clock stops while busy"));
        return 0;
    }

    pj_activesock_cfg_default(&cfg);
    cfg.whole_data = PJ_FALSE;
    cfg.concurrency = PJ_TRUE;

    for (n = 0; n < ROUND_CNT && ret == 0; ++n) {
        struct accept_close_test state;
        pj_thread_t *thread = NULL;
        pj_timestamp start, now;
        unsigned step = n % STEP_CNT;

        PJ_TEST_SUCCESS(accept_close_init(&state, &cfg,
                                          &accept_close_race_on_accept),
                        NULL, ERR(-620));
        PJ_TEST_SUCCESS(pj_thread_create(state.pool, "poll",
                                         &accept_close_poll_thread, &state,
                                         0, 0, &thread),
                        NULL, ERR(-621));

        /* Vary the moment of the closing, sleeping is too coarse for this */
        pj_get_timestamp(&start);
        do {
            pj_get_timestamp(&now);
        } while (pj_elapsed_usec(&start, &now) < step * step * STEP_USEC);
        pj_activesock_close(state.asock);
        PJ_TEST_TRUE(accept_close_is_closed(state.client, 5),
                     "connection is still open", ERR(-622));

on_return:
        if (thread) {
            state.quit = PJ_TRUE;
            pj_thread_join(thread);
            pj_thread_destroy(thread);
        }
        accept_close_destroy(&state);
    }
    return ret;
}
#endif  /* PJ_HAS_THREADS */


/* Operations on a closed active socket must fail gracefully, as it may be
 * closed by another thread while it is still used in a callback.
 */
static int activesock_closed_op_test(void)
{
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_activesock_t *asock = NULL;
    pj_activesock_cb cb;
    pj_ioqueue_op_key_t op_key;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in addr;
    pj_str_t loopback = pj_str("127.0.0.1");
    pj_ssize_t len;
    char buf[16];
    void *readbuf[1];
    int rc = 0;

    pool = pj_pool_create(mem, "asockclosed", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -300);
    pj_bzero(&cb, sizeof(cb));
    pj_ioqueue_op_key_init(&op_key, sizeof(op_key));
    pj_sockaddr_in_init(&addr, &loopback, 9);
    readbuf[0] = buf;

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &ioqueue), NULL,
                    { rc = -310; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &sock),
                    NULL, { rc = -320; goto on_return; });
    PJ_TEST_SUCCESS(pj_activesock_create(pool, sock, pj_SOCK_STREAM(), NULL,
                                         ioqueue, &cb, NULL, &asock),
                    NULL, { pj_sock_close(sock);
                            rc = -330; goto on_return; });
    PJ_TEST_SUCCESS(pj_activesock_close(asock), NULL,
                    { rc = -340; goto on_return; });

    PJ_TEST_EQ(pj_activesock_start_connect(asock, pool, &addr, sizeof(addr)),
               PJ_EINVALIDOP, NULL, { rc = -350; goto on_return; });
    PJ_TEST_EQ(pj_activesock_start_read2(asock, pool, sizeof(buf), readbuf,
                                         0),
               PJ_EINVALIDOP, NULL, { rc = -360; goto on_return; });
    PJ_TEST_EQ(pj_activesock_start_recvfrom2(asock, pool, sizeof(buf),
                                             readbuf, 0),
               PJ_EINVALIDOP, NULL, { rc = -370; goto on_return; });
    len = sizeof(buf);
    PJ_TEST_EQ(pj_activesock_send(asock, &op_key, buf, &len, 0),
               PJ_EINVALIDOP, NULL, { rc = -380; goto on_return; });

on_return:
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return rc;
}

#endif  /* PJ_HAS_TCP */

int activesock_test(void)
{
    int rc;
    if ((rc=activesock_test0()) != 0)
        return rc;

#if PJ_HAS_TCP
    if ((rc=activesock_test1()) != 0)
        return rc;

    if ((rc=activesock_close_send_cb_test()) != 0)
        return rc;

    if ((rc=activesock_close_in_accept_test()) != 0)
        return rc;

#if PJ_HAS_THREADS
    if ((rc=activesock_close_before_accept_test()) != 0)
        return rc;

    if ((rc=activesock_close_accept_race_test()) != 0)
        return rc;
#endif

    if ((rc=activesock_closed_op_test()) != 0)
        return rc;
#endif

    return 0;
}

#else   /* INCLUDE_ACTIVESOCK_TEST */
/* To prevent warning about "translation unit is empty"
 * when this test is disabled. 
 */
int dummy_active_sock_test;
#endif  /* INCLUDE_ACTIVESOCK_TEST */

