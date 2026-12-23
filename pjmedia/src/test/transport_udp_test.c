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
#define EARLY_PACKETS   8
#define EARLY_PAYLOAD   'e'
#define LATE_PAYLOAD    'l'
#define WAIT_MSEC       1000


typedef struct rx_state
{
    pj_sem_t *rtp_sem;
    pj_sem_t *rtcp_sem;
} rx_state;

static void on_rx(pj_sem_t *sem, void *pkt, pj_ssize_t size)
{
    if (size > 0 && *(char*)pkt == LATE_PAYLOAD)
        pj_sem_post(sem);
}

static void on_rx_rtp(void *user_data, void *pkt, pj_ssize_t size)
{
    on_rx(((rx_state*)user_data)->rtp_sem, pkt, size);
}

static void on_rx_rtcp(void *user_data, void *pkt, pj_ssize_t size)
{
    on_rx(((rx_state*)user_data)->rtcp_sem, pkt, size);
}

static pj_status_t send_packet(pj_sock_t sock, const pj_sockaddr *dst,
                               char payload)
{
    char pkt[32];
    pj_ssize_t size = sizeof(pkt);

    pj_memset(pkt, payload, sizeof(pkt));
    return pj_sock_sendto(sock, pkt, &size, 0, dst, pj_sockaddr_get_len(dst));
}

static pj_bool_t wait_packet(pj_sem_t *sem)
{
    unsigned i;

    for (i = 0; i < WAIT_MSEC; ++i) {
        if (pj_sem_trywait(sem) == PJ_SUCCESS)
            return PJ_TRUE;
        pj_thread_sleep(1);
    }
    return PJ_FALSE;
}

/* Packets that reach the sockets before media_start() must not stop the
 * transport from receiving the ones that come after it.
 */
static int start_with_early_packets(pjmedia_endpt *endpt, pj_sock_t sock,
                                    rx_state *state)
{
    pj_str_t addr = pj_str("127.0.0.1");
    pjmedia_transport *tp = NULL;
    pjmedia_transport_info info;
    pj_status_t status = PJ_EUNKNOWN;
    unsigned i;
    int rc = 0;

    for (i = 0; i < 20 && status != PJ_SUCCESS; ++i) {
        int port = 40000 + (pj_rand() % 10000) * 2;
        status = pjmedia_transport_udp_create2(endpt, "udptest", &addr, port,
                                               0, &tp);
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

    for (i = 0; i < EARLY_PACKETS; ++i) {
        PJ_TEST_SUCCESS(send_packet(sock, &info.sock_info.rtp_addr_name,
                                    EARLY_PAYLOAD),
                        NULL, {rc = 40; goto on_detach;});
        PJ_TEST_SUCCESS(send_packet(sock, &info.sock_info.rtcp_addr_name,
                                    EARLY_PAYLOAD),
                        NULL, {rc = 50; goto on_detach;});
    }

    PJ_TEST_SUCCESS(pjmedia_transport_media_start(tp, NULL, NULL, NULL, 0),
                    NULL, {rc = 60; goto on_detach;});

    PJ_TEST_SUCCESS(send_packet(sock, &info.sock_info.rtp_addr_name,
                                LATE_PAYLOAD),
                    NULL, {rc = 70; goto on_detach;});
    PJ_TEST_SUCCESS(send_packet(sock, &info.sock_info.rtcp_addr_name,
                                LATE_PAYLOAD),
                    NULL, {rc = 80; goto on_detach;});

    PJ_TEST_TRUE(wait_packet(state->rtp_sem), "no RTP after media_start()",
                 {rc = 90; goto on_detach;});
    PJ_TEST_TRUE(wait_packet(state->rtcp_sem), "no RTCP after media_start()",
                 {rc = 100; goto on_detach;});

on_detach:
    pjmedia_transport_detach(tp, state);
on_return:
    pjmedia_transport_close(tp);
    return rc;
}

int transport_udp_test(void)
{
    pjmedia_endpt *endpt = NULL;
    pj_pool_t *pool = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    rx_state state;
    unsigned i;
    int rc = 0;

    pj_bzero(&state, sizeof(state));

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 1, &endpt), NULL,
                    return 1);
    PJ_TEST_NOT_NULL(pool = pj_pool_create(mem, THIS_FILE, 1000, 1000, NULL),
                     NULL, {rc = 2; goto on_return;});
    PJ_TEST_SUCCESS(pj_sem_create(pool, "rtp", 0, 1, &state.rtp_sem), NULL,
                    {rc = 3; goto on_return;});
    PJ_TEST_SUCCESS(pj_sem_create(pool, "rtcp", 0, 1, &state.rtcp_sem), NULL,
                    {rc = 4; goto on_return;});
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, {rc = 5; goto on_return;});

    for (i = 0; i < START_COUNT && rc == 0; ++i)
        rc = start_with_early_packets(endpt, sock, &state);

    if (rc != 0)
        PJ_LOG(3,(THIS_FILE, "  failed at start %u of %u", i, START_COUNT));

on_return:
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (state.rtcp_sem)
        pj_sem_destroy(state.rtcp_sem);
    if (state.rtp_sem)
        pj_sem_destroy(state.rtp_sem);
    if (pool)
        pj_pool_release(pool);
    pjmedia_endpt_destroy2(endpt);

    return rc;
}


#else


int transport_udp_test(void)
{
    return 0;
}


#endif
