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
#include <pj/compat/socket.h>
#include <stdlib.h>

#define THIS_FILE   "transport_udp_test.c"

static pj_status_t multi_transport_test(pjsip_transport *tp[], unsigned max_tp)
{
#define ERR(rc__)   { rc=rc__; goto on_return; }
    int rc;
    unsigned i, num_tp=0;
    pj_str_t s;
    pjsip_transport *other_udp_tp = NULL, *udp_tp = NULL;
    pj_sockaddr_in rem_addr;    
    pjsip_tpselector tp_sel;

    /* Check if an UDP transport has been registered by other part of
     * pjsip-test */
    pj_sockaddr_in_init(&rem_addr, pj_cstr(&s, "1.1.1.1"), 80);
    pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_UDP,
                                      &rem_addr, sizeof(rem_addr),
                                      NULL, &other_udp_tp);

    for (i=num_tp; i<max_tp; ++i) {
        pj_sockaddr_in addr;

        pj_sockaddr_in_init(&addr, NULL, (pj_uint16_t)(TEST_UDP_PORT+i));

        /* Start UDP transport. */
        PJ_TEST_SUCCESS(pjsip_udp_transport_start( endpt, &addr, NULL, 1, &udp_tp),
                        NULL, ERR(-110));

        /* UDP transport must have initial reference counter set to 1. */
        PJ_TEST_EQ(pj_atomic_get(udp_tp->ref_cnt), 1, NULL, ERR(-120));

        tp[num_tp++] = udp_tp;
    }

    for (i = 0; i < num_tp; ++i) {
        PJ_TEST_EQ(pj_atomic_get(tp[i]->ref_cnt), 1, NULL, ERR(-130));

        /* Test basic transport attributes */
        rc = generic_transport_test(udp_tp);
        if (rc != 0)
            goto on_return;
    }

    /* Acquire transport test without selector. */
    pj_sockaddr_in_init(&rem_addr, pj_cstr(&s, "1.1.1.1"), 80);
    PJ_TEST_SUCCESS(pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_UDP,
                                           &rem_addr, sizeof(rem_addr),
                                           NULL, &udp_tp),
                    NULL, ERR(-140));

    for (i = 0; i < num_tp; ++i) {
        if (udp_tp == tp[i]) {
            break;
        }
    }
    PJ_TEST_TRUE(i<num_tp || udp_tp==other_udp_tp, NULL, ERR(-150));

    pjsip_transport_dec_ref(udp_tp);

    if (udp_tp == other_udp_tp) {
        PJ_TEST_GT(pj_atomic_get(udp_tp->ref_cnt), 1, NULL, ERR(-160));
    } else {
        PJ_TEST_EQ(pj_atomic_get(udp_tp->ref_cnt), 1, NULL, ERR(-165));
    }

    /* Acquire transport test with selector. */
    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_TRANSPORT;
    tp_sel.u.transport = tp[num_tp-1];
    pj_sockaddr_in_init(&rem_addr, pj_cstr(&s, "1.1.1.1"), 80);
    PJ_TEST_SUCCESS( pjsip_endpt_acquire_transport(endpt, PJSIP_TRANSPORT_UDP,
                                           &rem_addr, sizeof(rem_addr),
                                           &tp_sel, &udp_tp),
                     NULL, ERR(-170));

    PJ_TEST_EQ(udp_tp, tp[num_tp-1], NULL, ERR(-180));

    pjsip_transport_dec_ref(udp_tp);

    PJ_TEST_EQ(pj_atomic_get(udp_tp->ref_cnt), 1, NULL, ERR(-190));

    rc = 0;

on_return:
    if (other_udp_tp) {
        pjsip_transport_dec_ref(other_udp_tp);
    }
    if (rc != 0) {
        for (i=0; i<num_tp; ++i) {
            pjsip_transport_dec_ref(tp[i]);
        }
    }

    return rc;
#undef ERR
}

/*
 * UDP transport test.
 */
int transport_udp_test(void)
{
    enum { SEND_RECV_LOOP = 8 };
    enum { NUM_TP = 4 };
    pjsip_transport *tp[NUM_TP], *udp_tp;
    char target[32];
    pj_status_t status;
    int rtt[SEND_RECV_LOOP], min_rtt;
    int i, pkt_lost;

    status = multi_transport_test(&tp[0], NUM_TP);
    if (status != PJ_SUCCESS)
        return status;

    /* Basic transport's send/receive loopback test, from tp[0] to tp[1]. */
    pj_ansi_snprintf(target, sizeof(target), "127.0.0.1:%d",
                     tp[1]->local_name.port);
    for (i=0; i<SEND_RECV_LOOP; ++i) {
        status = transport_send_recv_test(PJSIP_TRANSPORT_UDP, tp[0], 
                                          target, &rtt[i]);
        if (status != 0)
            return status;
    }

    min_rtt = 0xFFFFFFF;
    for (i=0; i<SEND_RECV_LOOP; ++i)
        if (rtt[i] < min_rtt) min_rtt = rtt[i];

    report_ival("udp-rtt-usec", min_rtt, "usec",
                "Best UDP transport round trip time, in microseconds "
                "(time from sending request until response is received. "
                "Tests were performed on local machine only)");


    /* Multi-threaded round-trip test. */
    status = transport_rt_test(PJSIP_TRANSPORT_UDP, tp[0], target,
                               &pkt_lost);
    if (status != 0)
        return status;

    if (pkt_lost != 0)
        PJ_LOG(3,(THIS_FILE, "   note: %d packet(s) was lost", pkt_lost));

    for (i = 0; i < NUM_TP; ++i) {
        udp_tp = tp[i];

        /* Check again that reference counter is 1. */
        if (pj_atomic_get(udp_tp->ref_cnt) != 1)
            return -80;

        /* Destroy this transport. */
        pjsip_transport_dec_ref(udp_tp);
        status = pjsip_transport_destroy(udp_tp);
        if (status != PJ_SUCCESS)
            return -90;
    }

    /* Flush events. */
    PJ_LOG(3,(THIS_FILE, "   Flushing events, 1 second..."));
    flush_events(1000);

    /* Done */
    return 0;
}

/*
 * A datagram longer than PJSIP_MAX_PKT_LEN is cut short by the socket, and
 * must not be processed as if it were complete: the request is answered with
 * 513 Message Too Large. One that exactly fills the buffer is accepted when
 * its Content-Length shows it is complete.
 *
 * The request is sent from a plain socket because a pjsip_tx_data buffer is
 * itself capped at PJSIP_MAX_PKT_LEN.
 */
#if PJSIP_MAX_PKT_LEN <= 8192

#define RXOVF_CALL_ID   "udp-rxovf-"

static pj_bool_t rxovf_on_rx_request(pjsip_rx_data *rdata)
{
    const pj_str_t prefix = { RXOVF_CALL_ID, sizeof(RXOVF_CALL_ID) - 1 };
    pj_str_t cid = rdata->msg_info.cid->id;

    if (cid.slen < prefix.slen || pj_strncmp(&cid, &prefix, prefix.slen))
        return PJ_FALSE;

    pjsip_endpt_respond_stateless(endpt, rdata, 200, NULL, NULL, NULL);
    return PJ_TRUE;
}

static pjsip_module rxovf_mod =
{
    NULL, NULL,                         /* prev and next        */
    { "UDP-RX-Overflow-Test", 20},      /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER-1,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &rxovf_on_rx_request,               /* on_rx_request()      */
};

/* Send a request of total_len bytes and check the status line of the
 * response.
 */
static int rxovf_send(pj_pool_t *pool, pj_sock_t sock,
                      const pj_sockaddr_in *dst, const char *id,
                      pj_bool_t with_clen, pj_size_t total_len,
                      const char *expected)
{
    enum { TIMEOUT_MSEC = 5000 };
    char *req;
    char reply[512];
    char clen[32];
    pj_size_t body_len = 0;
    pj_ssize_t sent;
    pj_time_val deadline, now;
    int i, len = 0;

    PJ_LOG(3,(THIS_FILE, "  %u byte datagram, %s Content-Length: "
                         "expecting \"%s\"",
              (unsigned)total_len, with_clen ? "with" : "no", expected));

    req = (char*) pj_pool_alloc(pool, total_len + 1);

    /* Content-Length's digit count changes the header size, so repeat until
     * header and body add up to total_len.
     */
    for (i = 0; ; ++i) {
        clen[0] = '\0';
        if (with_clen) {
            pj_ansi_snprintf(clen, sizeof(clen), "Content-Length: %u\r\n",
                             (unsigned)body_len);
        }
        len = pj_ansi_snprintf(req, total_len + 1,
                    "NOTIFY sip:rxovf@127.0.0.1 SIP/2.0\r\n"
                    "Via: SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK-%s;rport\r\n"
                    "Max-Forwards: 70\r\n"
                    "From: <sip:tester@127.0.0.1>;tag=rxovf\r\n"
                    "To: <sip:rxovf@127.0.0.1>\r\n"
                    "Call-ID: " RXOVF_CALL_ID "%s\r\n"
                    "CSeq: 1 NOTIFY\r\n"
                    "Event: dialog\r\n"
                    "Subscription-State: active;expires=60\r\n"
                    "Content-Type: text/plain\r\n"
                    "%s"
                    "\r\n",
                    id, id, clen);
        PJ_TEST_TRUE(len > 0 && (pj_size_t)len < total_len, NULL,
                     return -310);
        if ((pj_size_t)len + body_len == total_len)
            break;
        PJ_TEST_LT(i, 3, NULL, return -320);
        body_len = total_len - len;
    }
    pj_memset(req + len, 'x', body_len);

    sent = (pj_ssize_t)total_len;
    PJ_TEST_SUCCESS(pj_sock_sendto(sock, req, &sent, 0, dst, sizeof(*dst)),
                    NULL, return -330);
    PJ_TEST_EQ(sent, (pj_ssize_t)total_len, NULL, return -340);

    pj_gettimeofday(&deadline);
    deadline.msec += TIMEOUT_MSEC;
    pj_time_val_normalize(&deadline);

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
            received = sizeof(reply) - 1;
            PJ_TEST_SUCCESS(pj_sock_recv(sock, reply, &received, 0),
                            NULL, return -350);
            reply[received > 0 ? received : 0] = '\0';
            break;
        }

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, deadline)) {
            PJ_LOG(3,(THIS_FILE, "   error: no response to the request"));
            return -360;
        }
    }

    if (pj_ansi_strncmp(reply, expected, pj_ansi_strlen(expected)) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: expected a \"%s\" status line, got "
                             "\"%.32s\"", expected, reply));
        return -370;
    }

    return 0;
}

/* Send n_tiny datagrams too small to be processed, then an oversized request
 * and a normal one, all before the endpoint polls, so that the transport's
 * read loop meets the oversized datagram at read n_tiny + 1: a pending read,
 * an immediate one (where Winsock fails with WSAEMSGSIZE), or the one forced
 * async past MAX_IMMEDIATE_PACKET (50). Either way the oversized request must
 * get exactly one 513, and the transport must go on to answer the normal one.
 */
static int rxovf_burst(pj_pool_t *pool, pj_sock_t sock,
                       const pj_sockaddr_in *dst, unsigned n_tiny)
{
    enum { TIMEOUT_MSEC = 5000, LINGER_MSEC = 300 };
    const char *fmt =
        "NOTIFY sip:rxovf@127.0.0.1 SIP/2.0\r\n"
        "Via: SIP/2.0/UDP 127.0.0.1:5060;branch=z9hG4bK-burst-%s-%u;rport\r\n"
        "Max-Forwards: 70\r\n"
        "From: <sip:tester@127.0.0.1>;tag=rxovf\r\n"
        "To: <sip:rxovf@127.0.0.1>\r\n"
        "Call-ID: " RXOVF_CALL_ID "burst-%s-%u\r\n"
        "CSeq: 1 NOTIFY\r\n"
        "Event: dialog\r\n"
        "Subscription-State: active;expires=60\r\n"
        "Content-Type: text/plain\r\n"
        "\r\n";
    const pj_size_t big_len = PJSIP_MAX_PKT_LEN + 200;
    char *big;
    char small[512];
    char reply[2048];
    int len, small_len;
    pj_ssize_t sent;
    unsigned i, n_513 = 0, n_200 = 0, n_other = 0;
    pj_bool_t lingering = PJ_FALSE;
    pj_time_val deadline, now;

    PJ_LOG(3,(THIS_FILE, "  burst: %u tiny datagrams, then an oversized and "
                         "a normal request", n_tiny));

    big = (char*) pj_pool_alloc(pool, big_len + 1);
    len = pj_ansi_snprintf(big, big_len + 1, fmt, "big", n_tiny,
                           "big", n_tiny);
    PJ_TEST_TRUE(len > 0 && (pj_size_t)len < big_len, NULL, return -410);
    pj_memset(big + len, 'x', big_len - len);

    small_len = pj_ansi_snprintf(small, sizeof(small), fmt, "small", n_tiny,
                                 "small", n_tiny);
    PJ_TEST_TRUE(small_len > 0 && small_len < (int)sizeof(small), NULL,
                 return -420);

    for (i = 0; i < n_tiny; ++i) {
        sent = 4;
        PJ_TEST_SUCCESS(pj_sock_sendto(sock, "\r\n\r\n", &sent, 0, dst,
                                       sizeof(*dst)),
                        NULL, return -430);
    }
    sent = (pj_ssize_t)big_len;
    PJ_TEST_SUCCESS(pj_sock_sendto(sock, big, &sent, 0, dst, sizeof(*dst)),
                    NULL, return -440);
    sent = small_len;
    PJ_TEST_SUCCESS(pj_sock_sendto(sock, small, &sent, 0, dst, sizeof(*dst)),
                    NULL, return -450);

    pj_gettimeofday(&deadline);
    deadline.msec += TIMEOUT_MSEC;
    pj_time_val_normalize(&deadline);

    for (;;) {
        flush_events(10);

        /* Drain every response that has arrived */
        for (;;) {
            pj_fd_set_t rset;
            pj_time_val zero = { 0, 0 };
            pj_ssize_t received;

            PJ_FD_ZERO(&rset);
            PJ_FD_SET(sock, &rset);
            if (pj_sock_select((int)sock + 1, &rset, NULL, NULL, &zero) <= 0 ||
                !PJ_FD_ISSET(sock, &rset))
            {
                break;
            }
            received = sizeof(reply) - 1;
            PJ_TEST_SUCCESS(pj_sock_recv(sock, reply, &received, 0),
                            NULL, return -460);
            reply[received > 0 ? received : 0] = '\0';
            if (pj_ansi_strncmp(reply, "SIP/2.0 513", 11) == 0)
                ++n_513;
            else if (pj_ansi_strncmp(reply, "SIP/2.0 200", 11) == 0)
                ++n_200;
            else
                ++n_other;
        }

        pj_gettimeofday(&now);
        if (!lingering && n_513 && n_200) {
            /* Both answered: wait a little longer for any duplicate */
            deadline = now;
            deadline.msec += LINGER_MSEC;
            pj_time_val_normalize(&deadline);
            lingering = PJ_TRUE;
        } else if (PJ_TIME_VAL_GTE(now, deadline)) {
            break;
        }
    }

    if (n_513 != 1 || n_200 != 1 || n_other != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: got %u 513, %u 200 and %u other "
                             "responses, expected one 513 and one 200",
                  n_513, n_200, n_other));
        return -470;
    }

    return 0;
}

int transport_udp_rx_overflow_test(void)
{
    /* Tiny datagrams before the oversized one: 0 puts it on a pending read,
     * 1-50 on an immediate read, 51 on the read forced async past
     * MAX_IMMEDIATE_PACKET, 52-53 on an immediate read once that completes.
     */
    static const unsigned burst_tiny[] = { 0, 1, 2, 49, 50, 51, 52, 53 };
    const char *OK = "SIP/2.0 200";
    const char *TOO_LARGE = "SIP/2.0 513";
    pj_pool_t *pool;
    pjsip_transport *tp = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in dst;
    pj_str_t s;
    pj_bool_t mod_registered = PJ_FALSE;
    unsigned i;
    int rc = 0;

    pool = pjsip_endpt_create_pool(endpt, "udprxovf", 2 * PJSIP_MAX_PKT_LEN,
                                   PJSIP_MAX_PKT_LEN);
    PJ_TEST_NOT_NULL(pool, NULL, return -5);

    PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, NULL, NULL, 1, &tp),
                    NULL, {rc = -10; goto on_return;});
    PJ_TEST_SUCCESS(pjsip_endpt_register_module(endpt, &rxovf_mod),
                    NULL, {rc = -20; goto on_return;});
    mod_registered = PJ_TRUE;
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, {rc = -30; goto on_return;});
    PJ_TEST_SUCCESS(pj_sockaddr_in_init(&dst, pj_cstr(&s, "127.0.0.1"),
                                        (pj_uint16_t)tp->local_name.port),
                    NULL, {rc = -40; goto on_return;});

    /* Fills the buffer, and Content-Length shows it is complete */
    rc = rxovf_send(pool, sock, &dst, "full-clen", PJ_TRUE,
                    PJSIP_MAX_PKT_LEN, OK);
    if (rc != 0)
        goto on_return;

    /* Fits, so no Content-Length is needed */
    rc = rxovf_send(pool, sock, &dst, "fit-noclen", PJ_FALSE,
                    PJSIP_MAX_PKT_LEN - 1, OK);
    if (rc != 0)
        goto on_return;

    /* Cut short, Content-Length shows the body is incomplete */
    rc = rxovf_send(pool, sock, &dst, "cut-clen", PJ_TRUE,
                    PJSIP_MAX_PKT_LEN + 200, TOO_LARGE);
    if (rc != 0)
        goto on_return;

    /* Cut short, and nothing shows that it is complete */
    rc = rxovf_send(pool, sock, &dst, "cut-noclen", PJ_FALSE,
                    PJSIP_MAX_PKT_LEN + 200, TOO_LARGE);
    if (rc != 0)
        goto on_return;

    /* The oversized datagram at and around the immediate-read limit */
    for (i = 0; i < PJ_ARRAY_SIZE(burst_tiny); ++i) {
        rc = rxovf_burst(pool, sock, &dst, burst_tiny[i]);
        if (rc != 0)
            goto on_return;
    }

on_return:
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (mod_registered)
        pjsip_endpt_unregister_module(endpt, &rxovf_mod);
    if (tp) {
        pjsip_transport_dec_ref(tp);
        pjsip_transport_destroy(tp);
    }
    flush_events(100);
    pjsip_endpt_release_pool(endpt, pool);
    return rc;
}

#else   /* PJSIP_MAX_PKT_LEN <= 8192 */

int transport_udp_rx_overflow_test(void)
{
    /* The oversized datagram may exceed what a socket can send */
    PJ_LOG(3,(THIS_FILE, "  skipped, PJSIP_MAX_PKT_LEN is too large"));
    return 0;
}

#endif  /* PJSIP_MAX_PKT_LEN <= 8192 */

#if PJ_HAS_THREADS

#define RESTART_TEST_PORT   (TEST_UDP_PORT + 20)

#if defined(PJ_WIN32) && PJ_WIN32!=0
#   define RESTART_ADDR_IN_USE  PJ_STATUS_FROM_OS(WSAEADDRINUSE)
#else
#   define RESTART_ADDR_IN_USE  PJ_STATUS_FROM_OS(EADDRINUSE)
#endif

/* Each restart takes a new ioqueue key, freed only after
 * PJ_IOQUEUE_KEY_FREE_DELAY: more loops, here or in EARLY_LOOP, can run out
 * of keys.
 */
enum { RESTART_THREADS = 2, RESTART_LOOP = 12, RESTART_RETRY = 50 };

static struct restart_test
{
    pjsip_transport *tp;
    pj_sockaddr      bind_addr;
    pj_sock_t        flood_sock;
    pj_atomic_t     *quit;
    pj_atomic_t     *early_rx_cnt;
    pj_status_t      status[RESTART_THREADS];
} rt;

static int restart_poll_thread(void *arg)
{
    pj_atomic_t *quit = (pj_atomic_t*)arg;

    while (!pj_atomic_get(quit)) {
        pj_time_val timeout = {0, 1};
        pjsip_endpt_handle_events(endpt, &timeout);
    }
    return 0;
}

static int restart_flood_thread(void *arg)
{
    pj_sockaddr_in dst;
    pj_str_t s;

    PJ_UNUSED_ARG(arg);
    (void)pj_sockaddr_in_init(&dst, pj_cstr(&s, "127.0.0.1"),
                              RESTART_TEST_PORT);
    while (!pj_atomic_get(rt.quit)) {
        pj_ssize_t len = 4;
        (void)pj_sock_sendto(rt.flood_sock, "\r\n\r\n", &len, 0, &dst,
                             sizeof(dst));
        pj_thread_sleep(1);
    }
    return 0;
}

/* Restart the transport, retrying while the port is still in use: on some
 * platforms the old socket keeps the port until the thread polling the
 * ioqueue returns from select().
 */
static pj_status_t restart_tp(void)
{
    pj_status_t status;
    int i = 0;

    for (;;) {
        status = pjsip_udp_transport_restart2(rt.tp,
                                        PJSIP_UDP_TRANSPORT_DESTROY_SOCKET,
                                        PJ_INVALID_SOCKET, &rt.bind_addr,
                                        NULL);
        if (status != RESTART_ADDR_IN_USE || ++i == RESTART_RETRY)
            break;
        pj_thread_sleep(2);
    }
    return status;
}

static int restart_thread(void *arg)
{
    unsigned idx = (unsigned)(pj_ssize_t)arg;
    int i;

    for (i = 0; i < RESTART_LOOP; ++i) {
        pj_status_t status = restart_tp();

        if (status != PJ_SUCCESS && rt.status[idx] == PJ_SUCCESS)
            rt.status[idx] = status;
        pj_thread_sleep(1);
    }
    return 0;
}

/* With several reads, the first ones complete while the restart is still
 * starting the others.
 */
enum { EARLY_LOOP = 2, EARLY_PACKETS = 16, EARLY_TIMEOUT_MSEC = 5000 };

static void early_on_rx_newlines(pjsip_tp_dropped_data *data)
{
    PJ_UNUSED_ARG(data);
    pj_atomic_inc(rt.early_rx_cnt);
}

/* Send packets from the flood socket that early_on_rx_newlines() counts */
static pj_status_t early_send(const pj_sockaddr_t *addr, int addr_len)
{
    char pkt[64];
    int i;

    pj_atomic_set(rt.early_rx_cnt, 0);
    pj_memset(pkt, '\n', sizeof(pkt));
    for (i = 0; i < EARLY_PACKETS; ++i) {
        pj_ssize_t len = sizeof(pkt);
        pj_status_t status = pj_sock_sendto(rt.flood_sock, pkt, &len, 0,
                                            addr, addr_len);
        if (status != PJ_SUCCESS)
            return status;
    }
    return PJ_SUCCESS;
}

static pj_bool_t early_wait(void)
{
    pj_time_val now, deadline;

    pj_gettickcount(&deadline);
    deadline.msec += EARLY_TIMEOUT_MSEC;
    pj_time_val_normalize(&deadline);
    do {
        if (pj_atomic_get(rt.early_rx_cnt) == EARLY_PACKETS)
            return PJ_TRUE;
        pj_thread_sleep(1);
        pj_gettickcount(&now);
    } while (PJ_TIME_VAL_LT(now, deadline));

    PJ_LOG(3,(THIS_FILE, "   error: received %d of %d packets",
              (int)pj_atomic_get(rt.early_rx_cnt), EARLY_PACKETS));
    return PJ_FALSE;
}

/* Restart the transport with a socket that already has packets queued, and
 * check that all of them are received: a read that completes without being
 * processed is not started again either.
 */
static int restart_with_early_packets(pjsip_transport *tp)
{
    pj_sock_t sock;
    pj_sockaddr_in addr;
    pj_str_t s;
    int addr_len = sizeof(addr);

    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, return -80);
    (void)pj_sockaddr_in_init(&addr, pj_cstr(&s, "127.0.0.1"), 0);
    PJ_TEST_SUCCESS(pj_sock_bind(sock, &addr, sizeof(addr)), NULL,
                    {pj_sock_close(sock); return -81;});
    PJ_TEST_SUCCESS(pj_sock_getsockname(sock, &addr, &addr_len), NULL,
                    {pj_sock_close(sock); return -82;});

    PJ_TEST_SUCCESS(early_send(&addr, addr_len), NULL,
                    {pj_sock_close(sock); return -83;});

    /* This takes over the socket */
    PJ_TEST_SUCCESS(pjsip_udp_transport_restart2(tp,
                                        PJSIP_UDP_TRANSPORT_DESTROY_SOCKET,
                                        sock, NULL, NULL),
                    NULL, return -84);

    return early_wait() ? 0 : -85;
}

static int restart_early_packet_test(void)
{
    pjsip_tpmgr *tpmgr = pjsip_endpt_get_tpmgr(endpt);
    pjsip_transport *tp;
    int i, rc = 0;

    PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, NULL, NULL,
                                              EARLY_PACKETS, &tp),
                    NULL, return -75);
    pjsip_tpmgr_set_drop_data_cb(tpmgr, &early_on_rx_newlines);

    for (i = 0; i < EARLY_LOOP && rc == 0; ++i)
        rc = restart_with_early_packets(tp);

    pjsip_tpmgr_set_drop_data_cb(tpmgr, NULL);
    pjsip_transport_dec_ref(tp);
    pjsip_transport_destroy(tp);
    return rc;
}

/* Polling from several threads with several reads makes the read callbacks
 * overlap.
 */
enum {
    BUSY_THREADS = 4, BUSY_READS = 8, BUSY_LOOP = 8, BUSY_PACKETS = 20000,
    BUSY_TIMEOUT_MSEC = 60000
};

static struct busy_test
{
    pjsip_transport *tp;
    pj_sockaddr      bind_addr;
    pj_atomic_t     *quit;
} br;

/* A restart that never returns still uses the transport, so the test suite
 * can not go on: report it and abort instead.
 */
static int busy_watchdog_thread(void *arg)
{
    pj_time_val now, deadline;

    PJ_UNUSED_ARG(arg);

    pj_gettickcount(&deadline);
    deadline.msec += BUSY_TIMEOUT_MSEC;
    pj_time_val_normalize(&deadline);
    while (!pj_atomic_get(br.quit)) {
        pj_thread_sleep(10);
        pj_gettickcount(&now);
        if (PJ_TIME_VAL_GTE(now, deadline)) {
            PJ_LOG(1,(THIS_FILE, "   error: UDP transport restart does not "
                                 "return, aborting"));
            abort();
        }
    }
    return 0;
}

static int busy_restart(void)
{
    PJ_TEST_SUCCESS(pjsip_udp_transport_restart2(br.tp,
                                        PJSIP_UDP_TRANSPORT_DESTROY_SOCKET,
                                        PJ_INVALID_SOCKET, &br.bind_addr,
                                        NULL),
                    NULL, return -96);

    /* The new reads must work */
    PJ_TEST_SUCCESS(early_send(&br.tp->local_addr, br.tp->addr_len), NULL,
                    return -97);
    return early_wait() ? 0 : -98;
}

static int restart_busy_test(void)
{
    pjsip_tpmgr *tpmgr = pjsip_endpt_get_tpmgr(endpt);
    pj_pool_t *pool;
    pj_thread_t *poll_th[BUSY_THREADS], *watchdog_th = NULL;
    pj_str_t s;
    unsigned i, th_cnt = 0;
    int loop, rc = 0;

    pj_bzero(&br, sizeof(br));
    pool = pjsip_endpt_create_pool(endpt, "udprbusy", 512, 512);
    PJ_TEST_NOT_NULL(pool, NULL, return -90);
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &br.quit), NULL,
                    {rc = -91; goto on_return;});
    (void)pj_sockaddr_init(pj_AF_INET(), &br.bind_addr,
                           pj_cstr(&s, "127.0.0.1"), 0);
    PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, &br.bind_addr.ipv4, NULL,
                                              BUSY_READS, &br.tp),
                    NULL, {rc = -92; goto on_return;});

    for (i = 0; i < BUSY_THREADS; ++i) {
        PJ_TEST_SUCCESS(pj_thread_create(pool, "udprpoll",
                                         &restart_poll_thread, br.quit, 0, 0,
                                         &poll_th[th_cnt]),
                        NULL, {rc = -93; goto on_return;});
        ++th_cnt;
    }

    PJ_TEST_SUCCESS(pj_thread_create(pool, "udprwatch",
                                     &busy_watchdog_thread, NULL, 0, 0,
                                     &watchdog_th),
                    NULL, {rc = -94; goto on_return;});

    pjsip_tpmgr_set_drop_data_cb(tpmgr, &early_on_rx_newlines);
    for (loop = 0; loop < BUSY_LOOP && rc == 0; ++loop) {
        for (i = 0; i < BUSY_PACKETS; ++i) {
            pj_ssize_t len = 4;
            (void)pj_sock_sendto(rt.flood_sock, "\r\n\r\n", &len, 0,
                                 &br.tp->local_addr, br.tp->addr_len);
        }
        rc = busy_restart();
    }

on_return:
    if (br.quit)
        pj_atomic_set(br.quit, 1);
    for (i = 0; i < th_cnt; ++i) {
        pj_thread_join(poll_th[i]);
        pj_thread_destroy(poll_th[i]);
    }
    if (watchdog_th) {
        pj_thread_join(watchdog_th);
        pj_thread_destroy(watchdog_th);
    }
    pjsip_tpmgr_set_drop_data_cb(tpmgr, NULL);
    if (br.tp) {
        pjsip_transport_dec_ref(br.tp);
        pjsip_transport_destroy(br.tp);
    }
    if (br.quit)
        pj_atomic_destroy(br.quit);
    pj_pool_release(pool);
    return rc;
}

/*
 * Restarting a UDP transport from several threads at once while it
 * receives packets, with packets queued before the restart, and
 * while several threads are in the read callback.
 */
int transport_udp_restart_test(void)
{
    pj_pool_t *pool;
    pj_thread_t *poll_th = NULL, *flood_th = NULL;
    pj_thread_t *th[RESTART_THREADS];
    char host_port[32];
    unsigned i, th_cnt = 0;
    int rtt, rc = 0;
    pj_status_t status;

    pj_bzero(&rt, sizeof(rt));
    rt.flood_sock = PJ_INVALID_SOCKET;
    pool = pjsip_endpt_create_pool(endpt, "udprestart", 512, 512);
    PJ_TEST_NOT_NULL(pool, NULL, return -10);

    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &rt.quit), NULL,
                    {rc = -15; goto on_return;});
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &rt.early_rx_cnt), NULL,
                    {rc = -16; goto on_return;});
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &rt.flood_sock),
                    NULL, {rc = -17; goto on_return;});

    (void)pj_sockaddr_init(pj_AF_INET(), &rt.bind_addr, NULL,
                           RESTART_TEST_PORT);
    PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, &rt.bind_addr.ipv4, NULL,
                                              1, &rt.tp),
                    NULL, {rc = -20; goto on_return;});

    PJ_TEST_SUCCESS(pj_thread_create(pool, "udprpoll", &restart_poll_thread,
                                     rt.quit, 0, 0, &poll_th),
                    NULL, {rc = -30; goto on_return;});
    PJ_TEST_SUCCESS(pj_thread_create(pool, "udprflood", &restart_flood_thread,
                                     NULL, 0, 0, &flood_th),
                    NULL, {rc = -40; goto on_return;});

    for (i = 0; i < RESTART_THREADS; ++i) {
        PJ_TEST_SUCCESS(pj_thread_create(pool, "udprestart", &restart_thread,
                                         (void*)(pj_ssize_t)i, 0, 0,
                                         &th[th_cnt]),
                        NULL, {rc = -50; goto on_return;});
        ++th_cnt;
    }

on_return:
    for (i = 0; i < th_cnt; ++i) {
        pj_thread_join(th[i]);
        pj_thread_destroy(th[i]);
        if (rc == 0)
            PJ_TEST_SUCCESS(rt.status[i], NULL, rc = -55);
    }

    /* A restart must still succeed after the concurrent ones */
    if (rc == 0 && rt.tp) {
        PJ_TEST_SUCCESS(restart_tp(), NULL, rc = -60);
    }

    if (rc == 0)
        rc = restart_early_packet_test();

    if (rt.quit)
        pj_atomic_set(rt.quit, 1);
    if (flood_th) {
        pj_thread_join(flood_th);
        pj_thread_destroy(flood_th);
    }
    if (poll_th) {
        pj_thread_join(poll_th);
        pj_thread_destroy(poll_th);
    }

    /* And the transport must still receive */
    if (rc == 0) {
        pj_ansi_snprintf(host_port, sizeof(host_port), "127.0.0.1:%d",
                         RESTART_TEST_PORT);
        PJ_TEST_EQ(transport_send_recv_test(PJSIP_TRANSPORT_UDP, rt.tp,
                                            host_port, &rtt), 0,
                   NULL, rc = -65);
    }

    if (rt.tp) {
        pjsip_transport_dec_ref(rt.tp);
        status = pjsip_transport_destroy(rt.tp);
        if (rc == 0 && status != PJ_SUCCESS)
            rc = -70;
    }

    /* Get back the ioqueue keys of the restarts above */
    flush_events(PJ_IOQUEUE_KEY_FREE_DELAY + 100);
    if (rc == 0)
        rc = restart_busy_test();

    if (rt.flood_sock != PJ_INVALID_SOCKET)
        pj_sock_close(rt.flood_sock);
    if (rt.quit)
        pj_atomic_destroy(rt.quit);
    if (rt.early_rx_cnt)
        pj_atomic_destroy(rt.early_rx_cnt);
    pj_pool_release(pool);
    return rc;
}


/*
 * The state callback of pjsip_transport_shutdown2() and
 * pjsip_tpmgr_shutdown_all() runs without the manager and transport locks, as
 * it may take locks (e.g. PJSUA_LOCK) that other threads hold while calling
 * into the transport manager. The transport must still stay alive until the
 * callback returns.
 */
static struct shutdown_cb_test
{
    pjsip_transport             *tp;
    pjsip_transport             *tp2;
    pjsip_tp_state_callback      old_cb;
    pjsip_tp_state_listener_key *key;
    pj_pool_t                   *pool;
    pj_thread_t                 *thread;
    pj_atomic_t                 *done;
    pj_bool_t                    called;
    pj_bool_t                    blocked;
    pj_bool_t                    destroyed;
    pj_bool_t                    destroyed_in_cb;
    pj_bool_t                    destroyed2;
    pj_bool_t                    destroyed2_in_cb;
} sct;

static void sct_listener(pjsip_transport *tp, pjsip_transport_state state,
                         const pjsip_transport_state_info *info)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(state);
    PJ_UNUSED_ARG(info);
}

/* Take the manager and transport locks, then let due timers run */
static int sct_thread(void *arg)
{
    unsigned i;

    PJ_UNUSED_ARG(arg);

    pjsip_tpmgr_get_transport_count(pjsip_endpt_get_tpmgr(endpt));
    pjsip_transport_remove_state_listener(sct.tp, sct.key, &sct);

    /* Destroys the transport now if the caller holds no reference to it */
    pjsip_transport_add_ref(sct.tp);
    pjsip_transport_dec_ref(sct.tp);

    for (i = 0; i < 10; ++i) {
        pj_time_val delay = {0, 10};
        pjsip_endpt_handle_events(endpt, &delay);
    }

    pj_atomic_set(sct.done, 1);
    return 0;
}

static void sct_on_state(pjsip_transport *tp, pjsip_transport_state state,
                         const pjsip_transport_state_info *info)
{
    unsigned i;

    if (sct.old_cb)
        (*sct.old_cb)(tp, state, info);

    if (tp == sct.tp2 && state == PJSIP_TP_STATE_DESTROY)
        sct.destroyed2 = PJ_TRUE;
    if (tp != sct.tp)
        return;

    if (state == PJSIP_TP_STATE_DESTROY) {
        sct.destroyed = PJ_TRUE;
        return;
    }
    if (state != PJSIP_TP_STATE_DISCONNECTED)
        return;

    sct.called = PJ_TRUE;

    /* Only the list of shutdown_all() keeps this one valid afterwards */
    if (sct.tp2)
        pjsip_transport_shutdown2(sct.tp2, PJ_TRUE);

    if (pj_thread_create(sct.pool, "sct", &sct_thread, NULL, 0, 0,
                         &sct.thread) != PJ_SUCCESS)
    {
        return;
    }

    /* Bounded wait, so that a held lock fails the test instead of hanging */
    for (i = 0; i < 500 && !pj_atomic_get(sct.done); ++i)
        pj_thread_sleep(10);

    sct.blocked = !pj_atomic_get(sct.done);
    sct.destroyed_in_cb = sct.destroyed;
    sct.destroyed2_in_cb = sct.destroyed2;
}

/* Shut down with shutdown_all() or with shutdown2() */
static int sct_run(pj_bool_t all)
{
    pjsip_tpmgr *tpmgr = pjsip_endpt_get_tpmgr(endpt);
    pj_sockaddr_in addr;
    pj_status_t status;
    int rc = 0;

    pj_bzero(&sct, sizeof(sct));
    sct.pool = pjsip_endpt_create_pool(endpt, "sct", 1000, 1000);
    PJ_TEST_NOT_NULL(sct.pool, NULL, return -200);
    PJ_TEST_SUCCESS(pj_atomic_create(sct.pool, 0, &sct.done), NULL,
                    { rc = -210; goto on_return; });

    pj_sockaddr_in_init(&addr, NULL, 0);
    PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, &addr, NULL, 1, &sct.tp),
                    NULL, { rc = -220; goto on_return; });
    PJ_TEST_SUCCESS(pjsip_transport_add_state_listener(sct.tp, &sct_listener,
                                                       &sct, &sct.key),
                    NULL, { rc = -230; goto on_return; });

    /* Started second, so that shutdown_all() gets to it after sct.tp */
    if (all) {
        pj_sockaddr_in_init(&addr, NULL, 0);
        PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, &addr, NULL, 1,
                                                  &sct.tp2),
                        NULL, { rc = -235; goto on_return; });
    }

    sct.old_cb = pjsip_tpmgr_get_state_cb(tpmgr);
    pjsip_tpmgr_set_state_cb(tpmgr, &sct_on_state);

    if (all) {
        pjsip_tpmgr_shutdown_param prm;

        pjsip_tpmgr_shutdown_param_default(&prm);
        status = pjsip_tpmgr_shutdown_all(tpmgr, &prm);
    } else {
        status = pjsip_transport_shutdown2(sct.tp, PJ_TRUE);
    }

    if (sct.thread) {
        pj_thread_join(sct.thread);
        pj_thread_destroy(sct.thread);
    }
    flush_events(500);
    pjsip_tpmgr_set_state_cb(tpmgr, sct.old_cb);

    PJ_TEST_SUCCESS(status, NULL, rc = -240);
    PJ_TEST_TRUE(sct.called && sct.thread, NULL, rc = -250);
    PJ_TEST_TRUE(!sct.blocked, "lock held during state callback", rc = -260);
    PJ_TEST_TRUE(!sct.destroyed_in_cb, "destroyed during state callback",
                 rc = -270);
    PJ_TEST_TRUE(sct.destroyed, "not destroyed afterwards", rc = -280);
    PJ_TEST_TRUE(!sct.destroyed2_in_cb, "listed transport destroyed",
                 rc = -290);
    PJ_TEST_TRUE(!all || sct.destroyed2, "second one not destroyed",
                 rc = -295);

on_return:
    if (sct.done)
        pj_atomic_destroy(sct.done);
    pj_pool_release(sct.pool);
    return rc;
}

int transport_udp_shutdown_cb_test(void)
{
    int rc;

    rc = sct_run(PJ_FALSE);
    if (rc != 0)
        return rc;

    rc = sct_run(PJ_TRUE);
    return rc? rc - 100 : 0;
}

#endif  /* PJ_HAS_THREADS */
