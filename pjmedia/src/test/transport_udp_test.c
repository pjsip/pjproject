/*
 * Copyright (C) 2026 Teluu Inc. (http://www.teluu.com)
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


#include <pjmedia.h>
#include "test.h"

#if HAS_TRANSPORT_UDP_TEST

#define THIS_FILE       "transport_udp_test.c"

/* The packets race with media_start(), so one start proves little */
#define START_COUNT     500
#define EARLY_PACKETS   3
#define EARLY_PAYLOAD   0
#define WAIT_MSEC       5000


typedef struct test_state
{
    pjmedia_endpt   *endpt;
    pj_atomic_t     *quit;
    pj_atomic_t     *rtp_start;     /* Last start that RTP arrived for */
    pj_atomic_t     *rtcp_start;    /* Last start that RTCP arrived for */
} test_state;

static void on_rx(pj_atomic_t *last_start, void *pkt, pj_ssize_t size)
{
    pj_int32_t start;

    if (size != sizeof(start))
        return;

    pj_memcpy(&start, pkt, sizeof(start));
    if (start != EARLY_PAYLOAD)
        pj_atomic_set(last_start, start);
}

static void on_rx_rtp(void *user_data, void *pkt, pj_ssize_t size)
{
    on_rx(((test_state*)user_data)->rtp_start, pkt, size);
}

static void on_rx_rtcp(void *user_data, void *pkt, pj_ssize_t size)
{
    on_rx(((test_state*)user_data)->rtcp_start, pkt, size);
}

/* Unlike the endpoint's own worker, this never sleeps in the poll, so it
 * sees the first read of media_start() as early as possible.
 */
static int poll_thread(void *arg)
{
    test_state *state = (test_state*)arg;

    while (!pj_atomic_get(state->quit)) {
        pj_time_val timeout = {0, 0};
        pj_ioqueue_poll(pjmedia_endpt_get_ioqueue(state->endpt), &timeout);
    }
    return 0;
}

static pj_status_t send_packet(pj_sock_t sock, const pj_sockaddr *dst,
                               pj_int32_t payload)
{
    pj_ssize_t size = sizeof(payload);

    return pj_sock_sendto(sock, &payload, &size, 0, dst,
                          pj_sockaddr_get_len(dst));
}

static pj_bool_t wait_packet(pj_atomic_t *last_start, pj_int32_t start)
{
    pj_time_val now, end;

    pj_gettickcount(&end);
    end.msec += WAIT_MSEC;
    pj_time_val_normalize(&end);
    do {
        if (pj_atomic_get(last_start) == start)
            return PJ_TRUE;
        pj_thread_sleep(0);
        pj_gettickcount(&now);
    } while (PJ_TIME_VAL_LT(now, end));

    return PJ_FALSE;
}

/* Packets that reach the sockets before media_start() must not stop the
 * transport from receiving the ones that come after it.
 */
static int start_with_early_packets(pjmedia_transport *tp, pj_sock_t sock,
                                    const pjmedia_sock_info *addr,
                                    test_state *state, pj_int32_t start)
{
    unsigned i;

    for (i = 0; i < EARLY_PACKETS; ++i) {
        PJ_TEST_SUCCESS(send_packet(sock, &addr->rtp_addr_name,
                                    EARLY_PAYLOAD), NULL, return 40);
        PJ_TEST_SUCCESS(send_packet(sock, &addr->rtcp_addr_name,
                                    EARLY_PAYLOAD), NULL, return 50);
    }

    PJ_TEST_SUCCESS(pjmedia_transport_media_start(tp, NULL, NULL, NULL, 0),
                    NULL, return 60);

    PJ_TEST_SUCCESS(send_packet(sock, &addr->rtp_addr_name, start),
                    NULL, return 70);
    PJ_TEST_SUCCESS(send_packet(sock, &addr->rtcp_addr_name, start),
                    NULL, return 80);

    PJ_TEST_TRUE(wait_packet(state->rtp_start, start),
                 "no RTP after media_start()", return 90);
    PJ_TEST_TRUE(wait_packet(state->rtcp_start, start),
                 "no RTCP after media_start()", return 100);

    PJ_TEST_SUCCESS(pjmedia_transport_media_stop(tp), NULL, return 110);

    return 0;
}

/* Restart one transport: the ioqueue only reuses the keys of a closed one
 * after PJ_IOQUEUE_KEY_FREE_DELAY, so new ones would soon run out of keys.
 */
static int restart_transport(test_state *state, pj_sock_t sock)
{
    pj_str_t addr = pj_str("127.0.0.1");
    pjmedia_transport *tp = NULL;
    pjmedia_transport_info info;
    pj_status_t status = PJ_EUNKNOWN;
    pj_int32_t start;
    unsigned i;
    int rc = 0;

    for (i = 0; i < 20 && status != PJ_SUCCESS; ++i) {
        int port = 40000 + (pj_rand() % 10000) * 2;
        status = pjmedia_transport_udp_create2(state->endpt, "udptest", &addr,
                                               port, 0, &tp);
    }
    PJ_TEST_SUCCESS(status, "create transport", return 10);

    pjmedia_transport_info_init(&info);
    PJ_TEST_SUCCESS(pjmedia_transport_get_info(tp, &info), NULL,
                    {rc = 20; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_transport_attach(tp, state,
                                             &info.sock_info.rtp_addr_name,
                                             &info.sock_info.rtcp_addr_name,
                                             sizeof(pj_sockaddr_in),
                                             &on_rx_rtp, &on_rx_rtcp),
                    NULL, {rc = 30; goto on_return;});

    for (start = 1; start <= START_COUNT && rc == 0; ++start) {
        rc = start_with_early_packets(tp, sock, &info.sock_info, state,
                                      start);
        if (rc != 0) {
            PJ_LOG(3,(THIS_FILE, "  failed at start %d of %d", (int)start,
                      START_COUNT));
        }
    }

    pjmedia_transport_detach(tp, state);
on_return:
    pjmedia_transport_close(tp);
    return rc;
}

/* The remote address may be IPv6 while the socket is IPv4, as an SDP can have
 * an IPv6 address of type IP4. Such an RTP address must be refused, and such
 * an RTCP address replaced with the one derived from the RTP address.
 */
static int attach_wrong_family(test_state *state)
{
    enum { PAYLOAD = START_COUNT + 1 };
    pj_str_t addr = pj_str("127.0.0.1");
    pj_str_t addr6 = pj_str("::1");
    pjmedia_transport *tp = NULL;
    pjmedia_transport_info info;
    pj_sockaddr rem6;
    pj_int32_t payload = PAYLOAD;
    pj_status_t status = PJ_EUNKNOWN;
    unsigned i;
    int rc = 0;

    PJ_TEST_SUCCESS(pj_sockaddr_init(pj_AF_INET6(), &rem6, &addr6, 4000),
                    NULL, return 200);
    for (i = 0; i < 20 && status != PJ_SUCCESS; ++i) {
        int port = 40000 + (pj_rand() % 10000) * 2;
        status = pjmedia_transport_udp_create2(state->endpt, "udptest", &addr,
                                               port, 0, &tp);
    }
    PJ_TEST_SUCCESS(status, "create transport", return 210);

    pjmedia_transport_info_init(&info);
    PJ_TEST_SUCCESS(pjmedia_transport_get_info(tp, &info), NULL,
                    {rc = 220; goto on_return;});

    status = pjmedia_transport_attach(tp, state, &rem6, &rem6,
                                      pj_sockaddr_get_len(&rem6),
                                      &on_rx_rtp, &on_rx_rtcp);
    PJ_TEST_NEQ(status, PJ_SUCCESS, "IPv6 RTP address accepted",
                {rc = 230; goto on_return;});

    PJ_TEST_SUCCESS(pjmedia_transport_attach(tp, state,
                                             &info.sock_info.rtp_addr_name,
                                             &rem6, sizeof(pj_sockaddr_in),
                                             &on_rx_rtp, &on_rx_rtcp),
                    NULL, {rc = 240; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_transport_media_start(tp, NULL, NULL, NULL, 0),
                    NULL, {rc = 250; goto on_detach;});

    /* The transport's own RTCP port follows its RTP port */
    PJ_TEST_SUCCESS(pjmedia_transport_send_rtcp(tp, &payload,
                                                sizeof(payload)),
                    NULL, {rc = 260; goto on_detach;});
    PJ_TEST_TRUE(wait_packet(state->rtcp_start, payload),
                 "RTCP not sent to the derived address",
                 {rc = 270; goto on_detach;});

on_detach:
    pjmedia_transport_media_stop(tp);
    pjmedia_transport_detach(tp, state);
on_return:
    pjmedia_transport_close(tp);
    return rc;
}

int transport_udp_test(void)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    test_state state;
    int rc = 0;

    pj_bzero(&state, sizeof(state));

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &state.endpt), NULL,
                    return 1);
    PJ_TEST_NOT_NULL(pool = pj_pool_create(mem, THIS_FILE, 1000, 1000, NULL),
                     NULL, {rc = 2; goto on_return;});
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &state.quit), NULL,
                    {rc = 3; goto on_return;});
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &state.rtp_start), NULL,
                    {rc = 4; goto on_return;});
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &state.rtcp_start), NULL,
                    {rc = 5; goto on_return;});
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, {rc = 6; goto on_return;});
    PJ_TEST_SUCCESS(pj_thread_create(pool, "udptest", &poll_thread, &state,
                                     0, 0, &thread),
                    NULL, {rc = 7; goto on_return;});

    rc = restart_transport(&state, sock);
    if (rc == 0)
        rc = attach_wrong_family(&state);

on_return:
    if (thread) {
        pj_atomic_set(state.quit, 1);
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (state.rtcp_start)
        pj_atomic_destroy(state.rtcp_start);
    if (state.rtp_start)
        pj_atomic_destroy(state.rtp_start);
    if (state.quit)
        pj_atomic_destroy(state.quit);
    if (pool)
        pj_pool_release(pool);
    pjmedia_endpt_destroy2(state.endpt);

    return rc;
}


#else


int transport_udp_test(void)
{
    return 0;
}


#endif
