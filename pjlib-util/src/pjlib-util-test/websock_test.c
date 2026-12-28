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

#include "test.h"

#if INCLUDE_WEBSOCK_TEST

#define THIS_FILE   "websock_test"

#include <pjlib.h>
#include <pjlib-util.h>

/*
 * Minimal WebSocket echo server running on a local thread.
 * Implements just enough of the WebSocket protocol to:
 *   - Accept a handshake
 *   - Echo back text/binary frames
 *   - Respond to close frames
 */

/* ======== Local echo server ======== */

#define SERVER_BUF_SIZE     8192
#define WS_GUID             "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

static struct echo_server_t
{
    pj_sock_t       sock;
    pj_uint16_t     port;
    pj_thread_t    *thread;
    pj_bool_t       quit;
    pj_pool_t      *pool;
    pj_bool_t       close_first;  /* Send Close before echoing data frames */
    pj_bool_t       check_only;   /* Check the frames instead of echoing: all
                                   * payload bytes must be the same */
    volatile pj_bool_t hold;      /* Stop reading */
    volatile pj_bool_t send_pings;/* Send two pings while on hold */
    volatile unsigned checked_cnt;/* Number of data frames checked */
    volatile unsigned bad_cnt;    /* Number of corrupted frames */
    pj_bool_t       send_masked;  /* Send masked frames (protocol violation) */
    pj_bool_t       echo_extra;   /* Follow an echo with a short frame */
    pj_bool_t       split_echo;   /* With echo_extra, split the echo */
    const pj_uint8_t *raw_reply;  /* Reply to a data frame with these bytes
                                   * instead of the echo, in raw_part_cnt
                                   * parts of raw_part_len bytes each */
    const pj_size_t *raw_part_len;
    unsigned        raw_part_cnt;
    volatile pj_bool_t raw_done;  /* The raw reply has been sent */
    pj_uint8_t     *buf;          /* The thread's buffers, too big for its
                                   * stack on a small target: 3 x
                                   * SERVER_BUF_SIZE */
} g_server;

/* Minimal Base64 encode (RFC 4648) for the server handshake */
static void b64_encode(const pj_uint8_t *in, int in_len,
                       char *out, int *out_len)
{
    pj_base64_encode(in, in_len, out, out_len);
}

/* Build the server handshake response */
static int build_server_handshake(const char *req, char *resp,
                                  int resp_size)
{
    const char *key_hdr;
    char ws_key[64];
    int key_len;
    char concat[128];
    int concat_len;
    pj_sha1_context ctx;
    pj_uint8_t hash[20];
    char accept_b64[32];
    int accept_len = sizeof(accept_b64);
    const char *key_end;

    key_hdr = strstr(req, "Sec-WebSocket-Key: ");
    if (!key_hdr) return -1;
    key_hdr += 19;
    key_end = strstr(key_hdr, "\r\n");
    if (!key_end) return -1;
    key_len = (int)(key_end - key_hdr);
    if (key_len >= (int)sizeof(ws_key)) return -1;
    pj_memcpy(ws_key, key_hdr, key_len);
    ws_key[key_len] = '\0';

    concat_len = pj_ansi_snprintf(concat, sizeof(concat), "%s%s",
                                  ws_key, WS_GUID);
    pj_sha1_init(&ctx);
    pj_sha1_update(&ctx, (pj_uint8_t*)concat, concat_len);
    pj_sha1_final(&ctx, hash);
    b64_encode(hash, 20, accept_b64, &accept_len);
    accept_b64[accept_len] = '\0';

    return pj_ansi_snprintf(resp, resp_size,
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: %s\r\n"
        "\r\n", accept_b64);
}

/* Decode a client WebSocket frame (masked).
 * Returns total consumed bytes, 0 if incomplete.
 */
static pj_size_t server_decode_frame(const pj_uint8_t *data, pj_size_t len,
                                     pj_uint8_t *opcode, pj_bool_t *fin,
                                     pj_uint8_t *payload, pj_size_t *plen)
{
    pj_size_t pos = 0;
    pj_size_t pl;
    pj_uint8_t mask[4];
    pj_size_t i;

    if (len < 2) return 0;
    *fin = (data[0] & 0x80) != 0;
    *opcode = data[0] & 0x0F;
    pl = data[1] & 0x7F;
    pos = 2;
    if (pl == 126) {
        if (len < 4) return 0;
        pl = ((pj_size_t)data[2] << 8) | data[3];
        pos = 4;
    } else if (pl == 127) {
        if (len < 10) return 0;
        pl = ((pj_size_t)data[6] << 24) | ((pj_size_t)data[7] << 16) |
             ((pj_size_t)data[8] << 8) | data[9];
        pos = 10;
    }
    /* Client frames must be masked */
    if (!(data[1] & 0x80)) return 0;
    if (len < pos + 4 + pl) return 0;
    /* Cap payload length to caller's buffer size */
    if (pl > SERVER_BUF_SIZE) return 0;
    pj_memcpy(mask, &data[pos], 4);
    pos += 4;
    for (i = 0; i < pl; ++i)
        payload[i] = data[pos + i] ^ mask[i & 3];
    *plen = pl;
    return pos + pl;
}

/* Encode a server WebSocket frame. Server frames are normally unmasked;
 * when g_server.send_masked is set the frame is masked, which a compliant
 * client must reject (used to test that rejection).
 */
static pj_size_t server_encode_frame(pj_uint8_t *buf, pj_uint8_t opcode,
                                     const pj_uint8_t *payload,
                                     pj_size_t plen)
{
    pj_size_t pos = 0;
    pj_bool_t masked = g_server.send_masked;
    pj_uint8_t mask_bit = (pj_uint8_t)(masked ? 0x80 : 0);

    buf[pos++] = (pj_uint8_t)(0x80 | opcode); /* FIN + opcode */
    if (plen < 126) {
        buf[pos++] = (pj_uint8_t)(mask_bit | plen);
    } else if (plen <= 0xFFFF) {
        buf[pos++] = (pj_uint8_t)(mask_bit | 126);
        buf[pos++] = (pj_uint8_t)((plen >> 8) & 0xFF);
        buf[pos++] = (pj_uint8_t)(plen & 0xFF);
    } else {
        buf[pos++] = (pj_uint8_t)(mask_bit | 127);
        buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0; buf[pos++] = 0;
        buf[pos++] = (pj_uint8_t)((plen >> 24) & 0xFF);
        buf[pos++] = (pj_uint8_t)((plen >> 16) & 0xFF);
        buf[pos++] = (pj_uint8_t)((plen >> 8) & 0xFF);
        buf[pos++] = (pj_uint8_t)(plen & 0xFF);
    }
    if (masked) {
        pj_uint8_t mask[4];
        pj_size_t i;
        mask[0] = 0x12; mask[1] = 0x34; mask[2] = 0x56; mask[3] = 0x78;
        pj_memcpy(&buf[pos], mask, 4);
        pos += 4;
        for (i = 0; i < plen; ++i)
            buf[pos + i] = (pj_uint8_t)(payload[i] ^ mask[i & 3]);
        return pos + plen;
    }
    if (plen > 0)
        pj_memcpy(&buf[pos], payload, plen);
    return pos + plen;
}

static int server_thread(void *p)
{
    struct echo_server_t *srv = (struct echo_server_t*)p;
    pj_uint8_t *buf = srv->buf;
    pj_uint8_t *frame_payload = srv->buf + SERVER_BUF_SIZE;
    pj_uint8_t *out_buf = srv->buf + 2 * SERVER_BUF_SIZE;

    while (!srv->quit) {
        pj_sock_t csock = PJ_INVALID_SOCKET;
        pj_ssize_t rlen;
        int rc;
        pj_fd_set_t rset;
        pj_time_val timeout;
        pj_size_t total;
        pj_bool_t handshake_done;

        /* Accept with select timeout */
        timeout.sec = 0;
        timeout.msec = 200;
        PJ_FD_ZERO(&rset);
        PJ_FD_SET(srv->sock, &rset);
        rc = pj_sock_select((int)srv->sock + 1, &rset, NULL, NULL,
                            &timeout);
        if (rc != 1 || srv->quit)
            continue;

        if (pj_sock_accept(srv->sock, &csock, NULL, NULL) != PJ_SUCCESS)
            continue;

        /* Handle one client connection */
        total = 0;
        handshake_done = PJ_FALSE;

        while (!srv->quit) {
            while (srv->hold && !srv->quit) {
                if (srv->send_pings) {
                    pj_size_t ping_len;
                    pj_ssize_t slen;

                    ping_len = server_encode_frame(out_buf, 0x9,
                                                   (pj_uint8_t*)"aaaa", 4);
                    ping_len += server_encode_frame(out_buf + ping_len, 0x9,
                                                    (pj_uint8_t*)"bbbbbbbb",
                                                    8);
                    slen = (pj_ssize_t)ping_len;
                    pj_sock_send(csock, out_buf, &slen, 0);
                    srv->send_pings = PJ_FALSE;
                }
                pj_thread_sleep(10);
            }

            timeout.sec = 5;
            timeout.msec = 0;
            PJ_FD_ZERO(&rset);
            PJ_FD_SET(csock, &rset);
            rc = pj_sock_select((int)csock + 1, &rset, NULL, NULL,
                                &timeout);
            if (rc != 1)
                break;

            rlen = SERVER_BUF_SIZE - total;
            if (pj_sock_recv(csock, buf + total, &rlen, 0) != PJ_SUCCESS
                || rlen <= 0)
            {
                break;
            }
            total += rlen;

            if (!handshake_done) {
                char resp[512];
                int resp_len;
                pj_ssize_t slen;

                /* Wait for full HTTP request */
                if (!strstr((char*)buf, "\r\n\r\n"))
                    continue;

                resp_len = build_server_handshake((char*)buf, resp,
                                                  sizeof(resp));
                if (resp_len < 0) break;
                slen = resp_len;
                pj_sock_send(csock, resp, &slen, 0);
                handshake_done = PJ_TRUE;
                total = 0;
                continue;
            }

            /* Process WebSocket frames */
            while (total > 0) {
                pj_uint8_t opcode;
                pj_bool_t fin;
                pj_size_t plen = 0;
                pj_size_t consumed;
                pj_size_t out_len;
                pj_ssize_t slen;

                consumed = server_decode_frame(buf, total, &opcode, &fin,
                                               frame_payload, &plen);
                if (consumed == 0)
                    break; /* incomplete frame */

                if (srv->check_only && opcode != 0x8) {
                    pj_size_t i;

                    for (i = 1; i < plen; ++i) {
                        if (frame_payload[i] != frame_payload[0])
                            break;
                    }
                    if (i < plen)
                        srv->bad_cnt++;
                    if (opcode == PJ_WEBSOCK_OP_BIN)
                        srv->checked_cnt++;
                } else if (opcode == 0x8) {
                    /* Close frame: echo it back and disconnect */
                    out_len = server_encode_frame(out_buf, 0x8,
                                                  frame_payload, plen);
                    slen = (pj_ssize_t)out_len;
                    pj_sock_send(csock, out_buf, &slen, 0);
                    goto client_done;
                } else if (opcode == 0x9) {
                    /* Ping: respond with pong */
                    out_len = server_encode_frame(out_buf, 0xA,
                                                  frame_payload, plen);
                    slen = (pj_ssize_t)out_len;
                    pj_sock_send(csock, out_buf, &slen, 0);
                } else if (srv->raw_part_cnt) {
                    const pj_uint8_t *rp = srv->raw_reply;
                    unsigned i;

                    /* Pause after each part so it arrives in its own read */
                    for (i = 0; i < srv->raw_part_cnt; ++i) {
                        slen = (pj_ssize_t)srv->raw_part_len[i];
                        pj_sock_send(csock, rp, &slen, 0);
                        rp += srv->raw_part_len[i];
                        pj_thread_sleep(50);
                    }
                    srv->raw_done = PJ_TRUE;
                } else {
                    pj_size_t split = 0;

                    /* Text/Binary: echo back */
                    if (srv->close_first) {
                        out_len = server_encode_frame(out_buf, 0x8,
                                                      (pj_uint8_t*)"\x03\xe8",
                                                      2);
                        slen = (pj_ssize_t)out_len;
                        pj_sock_send(csock, out_buf, &slen, 0);
                        /* The echo must arrive in a later read */
                        pj_thread_sleep(100);
                    }
                    out_len = server_encode_frame(out_buf, opcode,
                                                  frame_payload, plen);
                    if (srv->echo_extra && out_len + 3 <= SERVER_BUF_SIZE) {
                        /* Put a short frame after the echo in the same
                         * write. With split_echo, send the first half of
                         * the echo in an earlier write.
                         */
                        if (srv->split_echo) {
                            split = out_len / 2;
                            slen = (pj_ssize_t)split;
                            pj_sock_send(csock, out_buf, &slen, 0);
                            pj_thread_sleep(100);
                        }
                        out_len += server_encode_frame(out_buf + out_len,
                                                       0x1,
                                                       (const pj_uint8_t*)"x",
                                                       1);
                    }
                    slen = (pj_ssize_t)(out_len - split);
                    pj_sock_send(csock, out_buf + split, &slen, 0);
                }

                if (consumed < total)
                    pj_memmove(buf, buf + consumed, total - consumed);
                total -= consumed;
            }
        }

client_done:
        if (csock != PJ_INVALID_SOCKET)
            pj_sock_close(csock);
    }

    return 0;
}

static pj_status_t start_echo_server(void)
{
    pj_sockaddr_in addr;
    pj_status_t status;
    int addr_len;

    g_server.quit = PJ_FALSE;

    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                            &g_server.sock);
    if (status != PJ_SUCCESS) return status;

    pj_sockaddr_in_init(&addr, NULL, 0); /* bind to any port */
    status = pj_sock_bind(g_server.sock, &addr, sizeof(addr));
    if (status != PJ_SUCCESS) {
        pj_sock_close(g_server.sock);
        return status;
    }

    /* Get assigned port */
    addr_len = sizeof(addr);
    status = pj_sock_getsockname(g_server.sock, &addr, &addr_len);
    if (status != PJ_SUCCESS) {
        pj_sock_close(g_server.sock);
        return status;
    }
    g_server.port = pj_sockaddr_in_get_port(&addr);

    status = pj_sock_listen(g_server.sock, 1);
    if (status != PJ_SUCCESS) {
        pj_sock_close(g_server.sock);
        return status;
    }

    g_server.pool = pj_pool_create(mem, "srv", 512, 256, NULL);
    if (!g_server.pool) {
        pj_sock_close(g_server.sock);
        return PJ_ENOMEM;
    }

    g_server.buf = (pj_uint8_t*)pj_pool_alloc(g_server.pool,
                                              3 * SERVER_BUF_SIZE);
    status = pj_thread_create(g_server.pool, "ws_echo_srv", &server_thread,
                              &g_server, 0, 0, &g_server.thread);
    if (status != PJ_SUCCESS) {
        pj_sock_close(g_server.sock);
        pj_pool_release(g_server.pool);
        g_server.pool = NULL;
        return status;
    }

    PJ_LOG(3, (THIS_FILE, "Echo server started on port %d",
               g_server.port));
    return PJ_SUCCESS;
}

static void stop_echo_server(void)
{
    g_server.quit = PJ_TRUE;
    if (g_server.thread) {
        pj_thread_join(g_server.thread);
        pj_thread_destroy(g_server.thread);
        g_server.thread = NULL;
    }
    if (g_server.sock != PJ_INVALID_SOCKET) {
        pj_sock_close(g_server.sock);
        g_server.sock = PJ_INVALID_SOCKET;
    }
    if (g_server.pool) {
        pj_pool_release(g_server.pool);
        g_server.pool = NULL;
    }
}


/* ======== Client test state ======== */

#define MAX_RX_MSGS        16
#define MAX_MSG_SIZE        4096

typedef struct test_state_t
{
    pj_pool_t              *pool;
    pj_ioqueue_t           *ioq;
    pj_timer_heap_t        *timer;
    pj_websock             *ws;

    /* Results */
    pj_status_t             connect_status;
    pj_bool_t               connected;
    unsigned                connect_err_cnt;
    pj_bool_t               closed;
    unsigned                close_cnt;
    pj_uint16_t             close_code;
    const pj_str_t         *reconnect_url;  /* Reconnect in on_close */

    unsigned                rx_count;
    pj_websock_opcode       rx_opcode[MAX_RX_MSGS];
    pj_size_t               rx_len[MAX_RX_MSGS];
    pj_uint8_t            (*rx_data)[MAX_MSG_SIZE]; /* MAX_RX_MSGS of them,
                                                     * from the pool: 64 KB
                                                     * is too much for a
                                                     * small stack */

    pj_bool_t               destroy_on_rx;  /* Destroy ws in on_rx_msg */
    pj_bool_t               done;
} test_state_t;

/* Poll ioqueue and timer until timeout, done, or (optionally) connected */
static void poll_events_ex(test_state_t *st, unsigned timeout_ms,
                           pj_bool_t break_on_connect)
{
    pj_time_val end, now, poll_delay;

    pj_gettimeofday(&end);
    end.msec += timeout_ms;
    pj_time_val_normalize(&end);

    for (;;) {
        poll_delay.sec = 0;
        poll_delay.msec = 10;
        pj_timer_heap_poll(st->timer, NULL);
        pj_ioqueue_poll(st->ioq, &poll_delay);
        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, end) || st->done)
            break;
        if (break_on_connect && st->connected)
            break;
    }
}

/* Poll ioqueue and timer */
static void poll_events(test_state_t *st, unsigned timeout_ms)
{
    poll_events_ex(st, timeout_ms, PJ_FALSE);
}

/* Poll for the specified time and return the number of ioqueue events */
static unsigned count_events(test_state_t *st, unsigned timeout_ms)
{
    pj_time_val end, now, poll_delay;
    unsigned count = 0;

    pj_gettimeofday(&end);
    end.msec += timeout_ms;
    pj_time_val_normalize(&end);

    do {
        poll_delay.sec = 0;
        poll_delay.msec = 10;
        if (pj_ioqueue_poll(st->ioq, &poll_delay) > 0)
            ++count;
        pj_gettimeofday(&now);
    } while (PJ_TIME_VAL_LT(now, end));

    return count;
}

/* Pool factory policy that counts the bytes of the blocks it allocates */
static pj_pool_factory_policy count_policy;
static pj_ssize_t count_bytes;

static void *count_block_alloc(pj_pool_factory *factory, pj_size_t size)
{
    void *p = pj_pool_factory_default_policy.block_alloc(factory, size);

    if (p)
        count_bytes += (pj_ssize_t)size;
    return p;
}

static void count_block_free(pj_pool_factory *factory, void *blk,
                             pj_size_t size)
{
    count_bytes -= (pj_ssize_t)size;
    pj_pool_factory_default_policy.block_free(factory, blk, size);
}

/* ======== Callbacks ======== */

static void on_connect(pj_websock *ws, pj_status_t status)
{
    test_state_t *st = (test_state_t*)pj_websock_get_user_data(ws);
    st->connect_status = status;
    st->connected = (status == PJ_SUCCESS);
    if (status != PJ_SUCCESS)
        st->connect_err_cnt++;
    PJ_LOG(4, (THIS_FILE, "on_connect: status=%d", status));
}

static void on_rx_msg(pj_websock *ws, pj_websock_opcode opcode,
                      const void *data, pj_size_t len)
{
    test_state_t *st = (test_state_t*)pj_websock_get_user_data(ws);
    PJ_LOG(4, (THIS_FILE, "on_rx_msg: opcode=%d len=%lu",
               opcode, (unsigned long)len));
    if (st->rx_count < MAX_RX_MSGS) {
        unsigned idx = st->rx_count;
        st->rx_opcode[idx] = opcode;
        st->rx_len[idx] = len;
        if (len > MAX_MSG_SIZE) len = MAX_MSG_SIZE;
        pj_memcpy(st->rx_data[idx], data, len);
        st->rx_count++;
    }
    if (st->destroy_on_rx && st->ws) {
        st->ws = NULL;
        st->done = PJ_TRUE;
        pj_websock_destroy(ws);
    }
}

static void on_close(pj_websock *ws, pj_uint16_t status_code,
                     const pj_str_t *reason)
{
    test_state_t *st = (test_state_t*)pj_websock_get_user_data(ws);
    PJ_UNUSED_ARG(reason);
    st->closed = PJ_TRUE;
    st->close_cnt++;
    st->close_code = status_code;
    st->done = PJ_TRUE;
    PJ_LOG(4, (THIS_FILE, "on_close: code=%d", status_code));

    if (st->reconnect_url) {
        const pj_str_t *url = st->reconnect_url;
        pj_status_t status;

        st->reconnect_url = NULL;
        st->connected = PJ_FALSE;
        status = pj_websock_connect(ws, url, NULL);
        if (status != PJ_SUCCESS && status != PJ_EPENDING)
            PJ_PERROR(1, (THIS_FILE, status, "Reconnect in on_close failed"));
    }
}


/* ======== Test: Create / Destroy ======== */
static int test_create_destroy(void)
{
    pj_pool_t *pool;
    pj_ioqueue_t *ioq;
    pj_timer_heap_t *timer;
    pj_websock *ws = NULL;
    pj_websock_param param;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_create_destroy"));

    pool = pj_pool_create(mem, "wscrt", 4096, 1024, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -100);

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &ioq), NULL, {
        pj_pool_release(pool); return -110;
    });
    PJ_TEST_SUCCESS(pj_timer_heap_create(pool, 4, &timer), NULL, {
        pj_ioqueue_destroy(ioq); pj_pool_release(pool); return -120;
    });

    pj_websock_param_default(&param);
    PJ_TEST_EQ(param.ping_interval, PJ_WEBSOCK_DEFAULT_PING_INTERVAL,
               NULL, return -130);

    param.ioqueue = ioq;
    param.timer_heap = timer;

    status = pj_websock_create(pool, &param, &ws);
    PJ_TEST_SUCCESS(status, NULL, {
        pj_ioqueue_destroy(ioq); pj_pool_release(pool); return -140;
    });
    PJ_TEST_NOT_NULL(ws, NULL, return -150);
    PJ_TEST_EQ(pj_websock_get_state(ws), PJ_WEBSOCK_STATE_CLOSED,
               NULL, return -160);

    pj_websock_destroy(ws);
    pj_ioqueue_destroy(ioq);
    pj_timer_heap_destroy(timer);
    pj_pool_release(pool);

    return 0;
}


/* ======== Helper: setup client test state ======== */
/* ws_pool: the WebSocket's pool is created from its factory, NULL for
 * st->pool's. max_rx_msg_size: 0 for the default.
 */
static pj_status_t setup_test_state_ex(test_state_t *st, pj_pool_t *ws_pool,
                                       pj_size_t max_rx_msg_size)
{
    pj_websock_param param;
    pj_status_t status;

    pj_bzero(st, sizeof(*st));
    st->pool = pj_pool_create(mem, "wstest", 8192, 4096, NULL);
    if (!st->pool) return PJ_ENOMEM;
    st->rx_data = (pj_uint8_t (*)[MAX_MSG_SIZE])
                  pj_pool_alloc(st->pool, MAX_RX_MSGS * MAX_MSG_SIZE);
    if (!st->rx_data) return PJ_ENOMEM;

    status = pj_ioqueue_create(st->pool, 8, &st->ioq);
    if (status != PJ_SUCCESS) return status;

    status = pj_timer_heap_create(st->pool, 8, &st->timer);
    if (status != PJ_SUCCESS) return status;

    pj_websock_param_default(&param);
    param.ioqueue = st->ioq;
    param.timer_heap = st->timer;
    param.ping_interval = 0; /* disable for tests */
    param.cb.on_connect = &on_connect;
    param.cb.on_rx_msg = &on_rx_msg;
    param.cb.on_close = &on_close;
    param.user_data = st;
    if (max_rx_msg_size)
        param.max_rx_msg_size = max_rx_msg_size;

    return pj_websock_create(ws_pool ? ws_pool : st->pool, &param, &st->ws);
}

static pj_status_t setup_test_state(test_state_t *st)
{
    return setup_test_state_ex(st, NULL, 0);
}

static void teardown_test_state(test_state_t *st)
{
    if (st->ws)
        pj_websock_destroy(st->ws);
    if (st->ioq)
        pj_ioqueue_destroy(st->ioq);
    if (st->timer)
        pj_timer_heap_destroy(st->timer);
    if (st->pool)
        pj_pool_release(st->pool);
}


/* ======== Test: SSL parameters copied at create ======== */
/* pj_websock_create() used to keep the caller's pj_ssl_sock_param, which
 * pj_websock_connect() only reads when it builds the SSL socket. The
 * negotiation timeout set below is the marker: it can only reach the SSL
 * socket from a copy the WebSocket owns, since the caller's parameters are
 * wiped right after create. Without the copy the handshake against a
 * listening but silent socket never times out.
 */
static int test_ssl_param_copied(void)
{
#if PJ_HAS_SSL_SOCK
    test_state_t st;
    pj_pool_t *tmp_pool;
    pj_ssl_sock_param *ssl_param;
    pj_websock_param param;
    pj_sock_t lsock = PJ_INVALID_SOCKET;
    pj_sockaddr_in laddr;
    int addr_len;
    pj_str_t url;
    char url_buf[64];
    pj_status_t status;
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_ssl_param_copied"));

    pj_bzero(&st, sizeof(st));
    st.pool = pj_pool_create(mem, "wsslp", 4096, 1024, NULL);
    PJ_TEST_NOT_NULL(st.pool, NULL, return -700);

    PJ_TEST_SUCCESS(pj_ioqueue_create(st.pool, 4, &st.ioq), NULL,
                    { rc = -710; goto on_return; });
    PJ_TEST_SUCCESS(pj_timer_heap_create(st.pool, 4, &st.timer), NULL,
                    { rc = -720; goto on_return; });

    /* A socket that accepts the connection but never speaks TLS, so only
     * the negotiation timeout can end the handshake.
     */
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                   &lsock), NULL,
                    { rc = -730; goto on_return; });
    pj_sockaddr_in_init(&laddr, NULL, 0);
    PJ_TEST_SUCCESS(pj_sock_bind(lsock, &laddr, sizeof(laddr)), NULL,
                    { rc = -740; goto on_return; });
    addr_len = sizeof(laddr);
    PJ_TEST_SUCCESS(pj_sock_getsockname(lsock, &laddr, &addr_len), NULL,
                    { rc = -750; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_listen(lsock, 4), NULL,
                    { rc = -760; goto on_return; });

    /* The caller's parameters, as an application would have them: a
     * temporary that it drops once the WebSocket is created.
     */
    tmp_pool = pj_pool_create(mem, "wssslp", 1024, 512, NULL);
    PJ_TEST_NOT_NULL(tmp_pool, NULL, { rc = -770; goto on_return; });
    ssl_param = PJ_POOL_ALLOC_T(tmp_pool, pj_ssl_sock_param);
    pj_ssl_sock_param_default(ssl_param);
    ssl_param->timeout.sec = 0;
    ssl_param->timeout.msec = 200;

    pj_websock_param_default(&param);
    param.ioqueue = st.ioq;
    param.timer_heap = st.timer;
    param.ping_interval = 0;
    param.cb.on_connect = &on_connect;
    param.cb.on_close = &on_close;
    param.user_data = &st;
    param.ssl_param = ssl_param;

    PJ_TEST_SUCCESS(pj_websock_create(st.pool, &param, &st.ws), NULL,
                    { pj_pool_release(tmp_pool); rc = -780;
                      goto on_return; });

    pj_bzero(ssl_param, sizeof(*ssl_param));
    pj_pool_release(tmp_pool);

    pj_ansi_snprintf(url_buf, sizeof(url_buf), "wss://127.0.0.1:%d/",
                     pj_ntohs(laddr.sin_port));
    url = pj_str(url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_SUCCESS(status, NULL, { rc = -790; goto on_return; });

    /* Generous margin over the 200ms timeout for a slow CI runner */
    for (i = 0; i < 50 && st.connect_err_cnt == 0; ++i)
        poll_events(&st, 100);

    PJ_TEST_TRUE(st.connect_err_cnt > 0,
                 "SSL negotiation timeout did not fire, the WebSocket "
                 "did not keep the SSL parameters",
                 { rc = -800; goto on_return; });

on_return:
    if (lsock != PJ_INVALID_SOCKET)
        pj_sock_close(lsock);
    teardown_test_state(&st);
    return rc;
#else
    PJ_LOG(3, (THIS_FILE, "  test_ssl_param_copied SKIPPED "
               "(no SSL support)"));
    return 0;
#endif
}


/* ======== Test: Text echo (simulates JSON control messages) ======== */
static int test_text_echo(void)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    const char *json_msg = "{\"type\":\"session.create\","
                           "\"model\":\"gpt-4o-realtime\"}";
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_text_echo (JSON control message)"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -200);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/v1/realtime", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -210;
    });

    /* Wait for connection */
    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        teardown_test_state(&st); return -220;
    });

    /* Send JSON text message */
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT,
                             json_msg, pj_ansi_strlen(json_msg));
    PJ_TEST_SUCCESS(status, NULL, {
        teardown_test_state(&st); return -230;
    });

    /* Wait for echo */
    poll_events(&st, 1000);

    PJ_TEST_GTE(st.rx_count, 1U, "No message received", {
        teardown_test_state(&st); return -240;
    });
    PJ_TEST_EQ(st.rx_opcode[0], PJ_WEBSOCK_OP_TEXT,
               "Expected text frame", {
        teardown_test_state(&st); return -250;
    });
    PJ_TEST_EQ(st.rx_len[0], pj_ansi_strlen(json_msg),
               "Echo length mismatch", {
        teardown_test_state(&st); return -260;
    });
    PJ_TEST_EQ(pj_memcmp(st.rx_data[0], json_msg, st.rx_len[0]), 0,
               "Echo content mismatch", {
        teardown_test_state(&st); return -270;
    });

    /* Close */
    pj_websock_close(st.ws, 1000, NULL);
    poll_events(&st, 1000);

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: Binary echo (simulates PCM audio frames) ======== */
static int test_binary_echo(void)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    pj_uint8_t pcm_buf[960];  /* 20ms @ 24kHz mono 16-bit */
    unsigned i;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_binary_echo (PCM audio frame)"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -300);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/audio", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -310;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        teardown_test_state(&st); return -320;
    });

    /* Fill with synthetic audio (sine-like pattern) */
    for (i = 0; i < sizeof(pcm_buf); ++i) {
        pcm_buf[i] = (pj_uint8_t)(i & 0xFF);
    }

    /* Send binary audio frame */
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_BIN,
                             pcm_buf, sizeof(pcm_buf));
    PJ_TEST_SUCCESS(status, NULL, {
        teardown_test_state(&st); return -330;
    });

    poll_events(&st, 1000);

    PJ_TEST_GTE(st.rx_count, 1U, "No audio echo received", {
        teardown_test_state(&st); return -340;
    });
    PJ_TEST_EQ(st.rx_opcode[0], PJ_WEBSOCK_OP_BIN,
               "Expected binary frame", {
        teardown_test_state(&st); return -350;
    });
    PJ_TEST_EQ(st.rx_len[0], sizeof(pcm_buf),
               "Audio echo length mismatch", {
        teardown_test_state(&st); return -360;
    });
    PJ_TEST_EQ(pj_memcmp(st.rx_data[0], pcm_buf, sizeof(pcm_buf)), 0,
               "Audio echo content mismatch", {
        teardown_test_state(&st); return -370;
    });

    pj_websock_close(st.ws, 1000, NULL);
    poll_events(&st, 1000);

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: Multiple rapid sends (simulates streaming audio) ======== */
static int test_streaming(void)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    pj_uint8_t pcm_buf[480]; /* 10ms @ 24kHz mono 16-bit */
    unsigned i;
    unsigned num_frames = 5;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_streaming (%d audio frames)", num_frames));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -400);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/stream", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -410;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, NULL, {
        teardown_test_state(&st); return -420;
    });

    /* Send multiple frames with brief polls between each to allow
     * send completion (simulates real 20ms audio frame intervals). */
    for (i = 0; i < num_frames; ++i) {
        pj_memset(pcm_buf, (pj_uint8_t)i, sizeof(pcm_buf));
        status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_BIN,
                                 pcm_buf, sizeof(pcm_buf));
        PJ_TEST_SUCCESS(status, "Send failed mid-stream", {
            teardown_test_state(&st); return -430;
        });
        poll_events(&st, 20);
    }

    /* Wait for all echoes */
    poll_events(&st, 3000);

    PJ_TEST_EQ(st.rx_count, num_frames, "Not all frames echoed", {
        teardown_test_state(&st); return -440;
    });

    /* Verify each echo */
    for (i = 0; i < num_frames; ++i) {
        PJ_TEST_EQ(st.rx_opcode[i], PJ_WEBSOCK_OP_BIN, NULL, {
            teardown_test_state(&st); return -450;
        });
        PJ_TEST_EQ(st.rx_len[i], sizeof(pcm_buf), NULL, {
            teardown_test_state(&st); return -460;
        });
        /* First byte of each frame should match frame index */
        PJ_TEST_EQ(st.rx_data[i][0], (pj_uint8_t)i, NULL, {
            teardown_test_state(&st); return -470;
        });
    }

    pj_websock_close(st.ws, 1000, NULL);
    poll_events(&st, 1000);

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: Graceful close ======== */
static int test_close(void)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_close (graceful close handshake)"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -500);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/close", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -510;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, NULL, {
        teardown_test_state(&st); return -520;
    });

    /* Initiate close */
    status = pj_websock_close(st.ws, 1000, NULL);
    PJ_TEST_SUCCESS(status, NULL, {
        teardown_test_state(&st); return -530;
    });

    /* Sending while closing must fail without asserting */
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT, "x", 1);
    PJ_TEST_EQ(status, PJ_EINVALIDOP, "Send while closing", {
        teardown_test_state(&st); return -535;
    });

    poll_events(&st, 2000);

    PJ_TEST_TRUE(st.closed, "Close callback not received", {
        teardown_test_state(&st); return -540;
    });
    PJ_TEST_EQ(st.close_code, 1000, "Expected close code 1000", {
        teardown_test_state(&st); return -550;
    });
    PJ_TEST_EQ(pj_websock_get_state(st.ws), PJ_WEBSOCK_STATE_CLOSED,
               NULL, {
        teardown_test_state(&st); return -560;
    });

    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT, "x", 1);
    PJ_TEST_EQ(status, PJ_EINVALIDOP, "Send after close", {
        teardown_test_state(&st); return -570;
    });

    /* The server disconnects now, this must not keep the ioqueue busy */
    PJ_TEST_LT(count_events(&st, 300), 10U, "Busy loop after close", {
        teardown_test_state(&st); return -580;
    });

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: nothing is delivered after the peer's Close ======== */
static int test_rx_after_close(void)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_rx_after_close"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -900);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/rxclose", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -910;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        teardown_test_state(&st); return -920;
    });

    g_server.close_first = PJ_TRUE;
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT, "hello", 5);
    PJ_TEST_SUCCESS(status, NULL, {
        g_server.close_first = PJ_FALSE;
        teardown_test_state(&st); return -930;
    });

    poll_events(&st, 2000);
    count_events(&st, 500);
    g_server.close_first = PJ_FALSE;

    PJ_TEST_EQ(st.close_cnt, 1U, NULL, {
        teardown_test_state(&st); return -940;
    });
    PJ_TEST_EQ(st.rx_count, 0U, "Frame delivered after Close", {
        teardown_test_state(&st); return -950;
    });

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: reconnect, also from the on_close callback ======== */
static int test_reconnect(pj_bool_t in_callback)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_reconnect (in_callback=%d)", in_callback));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -1000);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/reconnect", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -1010;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        teardown_test_state(&st); return -1020;
    });

    if (in_callback)
        st.reconnect_url = &url;

    PJ_TEST_SUCCESS(pj_websock_close(st.ws, 1000, NULL), NULL, {
        teardown_test_state(&st); return -1030;
    });
    poll_events(&st, 2000);
    PJ_TEST_TRUE(st.closed, "Close callback not received", {
        teardown_test_state(&st); return -1040;
    });

    st.done = PJ_FALSE;
    if (!in_callback) {
        /* Let the server's disconnection arrive first */
        count_events(&st, 200);
        st.connected = PJ_FALSE;
        status = pj_websock_connect(st.ws, &url, NULL);
        PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
            teardown_test_state(&st); return -1050;
        });
    }

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "Reconnect failed", {
        teardown_test_state(&st); return -1060;
    });

    /* The old connection must not affect the new one */
    count_events(&st, 200);
    PJ_TEST_EQ(st.connect_err_cnt, 0U, NULL, {
        teardown_test_state(&st); return -1065;
    });
    PJ_TEST_EQ(st.close_cnt, 1U, NULL, {
        teardown_test_state(&st); return -1070;
    });
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT, "hello", 5);
    PJ_TEST_SUCCESS(status, NULL, {
        teardown_test_state(&st); return -1080;
    });
    count_events(&st, 500);
    PJ_TEST_EQ(st.rx_count, 1U, "No echo after reconnect", {
        teardown_test_state(&st); return -1090;
    });

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: a busy send must not corrupt the frame in flight ======== */
static int test_send_busy(void)
{
    enum { FRAME_SIZE = 4000, MAX_FRAMES = 5000 };
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    pj_uint8_t *buf;
    unsigned i, sent = 0;
    pj_status_t status = PJ_SUCCESS;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_send_busy"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -1100);
    buf = (pj_uint8_t*)pj_pool_alloc(st.pool, FRAME_SIZE);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/busy", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -1110;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        teardown_test_state(&st); return -1120;
    });

    g_server.checked_cnt = g_server.bad_cnt = 0;
    g_server.check_only = PJ_TRUE;
    g_server.hold = PJ_TRUE;

    /* Fill the socket buffers until a frame is left pending */
    for (i = 0; i < MAX_FRAMES; ++i) {
        pj_memset(buf, 'A' + (i % 26), FRAME_SIZE);
        status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_BIN, buf, FRAME_SIZE);
        if (status != PJ_SUCCESS)
            break;
        ++sent;
    }

    if (status == PJ_SUCCESS) {
        PJ_LOG(3, (THIS_FILE, "    skipped, send is never pending"));
    } else {
        PJ_TEST_EQ(status, PJ_EBUSY, NULL, { rc = -1130; goto on_return; });

        /* The same for control frames: only the first pong can be queued */
        g_server.send_pings = PJ_TRUE;
        count_events(&st, 300);
    }

    g_server.hold = PJ_FALSE;
    for (i = 0; i < 100 && g_server.checked_cnt < sent; ++i)
        count_events(&st, 100);

    PJ_TEST_EQ(g_server.checked_cnt, sent, "Frames lost",
               { rc = -1140; goto on_return; });

    /* Data sent after the stall, also follows the pong */
    PJ_TEST_SUCCESS(pj_websock_send(st.ws, PJ_WEBSOCK_OP_BIN, buf,
                                    FRAME_SIZE), NULL,
                    { rc = -1150; goto on_return; });
    ++sent;
    for (i = 0; i < 50 && g_server.checked_cnt < sent; ++i)
        count_events(&st, 100);

    PJ_TEST_EQ(g_server.checked_cnt, sent, "Frame lost after the stall",
               { rc = -1160; goto on_return; });
    PJ_TEST_EQ(g_server.bad_cnt, 0U, "Corrupted frame",
               { rc = -1170; goto on_return; });

on_return:
    g_server.hold = PJ_FALSE;
    g_server.check_only = PJ_FALSE;
    g_server.send_pings = PJ_FALSE;
    teardown_test_state(&st);
    return rc;
}


/* ======== Online tests (disabled by default) ======== */

#if INCLUDE_WEBSOCK_ONLINE_TEST

#define PUBLIC_WSS_URL  "wss://echo.websocket.org"

/**
 * Test: Public wss:// echo server.
 * Validates TLS WebSocket handshake and text+binary echo against a real
 * public server. All real-time speech AI APIs (OpenAI Realtime, Gemini Live,
 * etc.) require wss://, so this is the relevant online test.
 */
static int test_public_wss_echo(void)
{
#if PJ_HAS_SSL_SOCK
    test_state_t st;
    pj_str_t url;
    const char *json_msg = "{\"type\":\"test\",\"msg\":\"hello\"}";
    pj_uint8_t bin_buf[320]; /* 10ms @ 16kHz mono 16-bit */
    unsigned i, base_rx;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_public_wss_echo (%s)", PUBLIC_WSS_URL));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -800);

    pj_cstr(&url, PUBLIC_WSS_URL);
    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return -810;
    });

    /* Wait for TLS connection (can be slower) */
    poll_events_ex(&st, 15000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "Public wss:// connect failed", {
        teardown_test_state(&st); return -820;
    });

    /* Server may send a greeting message first, consume it */
    poll_events(&st, 2000);
    base_rx = st.rx_count;

    /* Send JSON text message (simulates AI session control) */
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT,
                             json_msg, pj_ansi_strlen(json_msg));
    PJ_TEST_SUCCESS(status, NULL, {
        teardown_test_state(&st); return -830;
    });

    poll_events(&st, 5000);
    PJ_TEST_GTE(st.rx_count, base_rx + 1,
                "No text echo from wss:// server", {
        teardown_test_state(&st); return -840;
    });
    PJ_TEST_EQ(st.rx_opcode[base_rx], PJ_WEBSOCK_OP_TEXT, NULL, {
        teardown_test_state(&st); return -850;
    });
    PJ_TEST_EQ(st.rx_len[base_rx], pj_ansi_strlen(json_msg),
               "WSS text echo length mismatch", {
        teardown_test_state(&st); return -860;
    });
    PJ_TEST_EQ(pj_memcmp(st.rx_data[base_rx], json_msg,
                          st.rx_len[base_rx]), 0,
               "WSS text echo content mismatch", {
        teardown_test_state(&st); return -870;
    });

    /* Send binary frame (simulates PCM audio) */
    for (i = 0; i < sizeof(bin_buf); ++i)
        bin_buf[i] = (pj_uint8_t)(i & 0xFF);

    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_BIN,
                             bin_buf, sizeof(bin_buf));
    PJ_TEST_SUCCESS(status, NULL, {
        teardown_test_state(&st); return -875;
    });

    poll_events(&st, 5000);
    PJ_TEST_GTE(st.rx_count, base_rx + 2,
                "No binary echo from wss:// server", {
        teardown_test_state(&st); return -876;
    });
    PJ_TEST_EQ(st.rx_opcode[base_rx + 1], PJ_WEBSOCK_OP_BIN, NULL, {
        teardown_test_state(&st); return -877;
    });
    PJ_TEST_EQ(st.rx_len[base_rx + 1], sizeof(bin_buf),
               "WSS binary echo length mismatch", {
        teardown_test_state(&st); return -878;
    });
    PJ_TEST_EQ(pj_memcmp(st.rx_data[base_rx + 1], bin_buf,
                          sizeof(bin_buf)), 0,
               "WSS binary echo content mismatch", {
        teardown_test_state(&st); return -879;
    });

    /* Graceful close */
    pj_websock_close(st.ws, 1000, NULL);
    poll_events(&st, 5000);

    PJ_TEST_TRUE(st.closed, "WSS close not received", {
        teardown_test_state(&st); return -880;
    });

    teardown_test_state(&st);
    return 0;

#else  /* PJ_HAS_SSL_SOCK */
    PJ_LOG(3, (THIS_FILE, "  test_public_wss_echo SKIPPED "
                           "(SSL not available)"));
    return 0;
#endif
}

#endif /* INCLUDE_WEBSOCK_ONLINE_TEST */


/* ======== Main entry ======== */
/* ======== Test: masked server frame is rejected (RFC 6455 5.1) ======== */
static int test_masked_frame_rejected(void)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    const char *msg = "hello";
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_masked_frame_rejected"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return -600);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/masked", g_server.port);
    pj_cstr(&url, url_buf);

    /* Make the echo server reply with masked frames. */
    g_server.send_masked = PJ_TRUE;

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        g_server.send_masked = PJ_FALSE;
        teardown_test_state(&st); return -610;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        g_server.send_masked = PJ_FALSE;
        teardown_test_state(&st); return -620;
    });

    /* Send a message; the server echoes it masked, which the client must
     * reject by failing the connection with close code 1002.
     */
    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT,
                             msg, pj_ansi_strlen(msg));
    PJ_TEST_SUCCESS(status, NULL, {
        g_server.send_masked = PJ_FALSE;
        teardown_test_state(&st); return -630;
    });

    poll_events(&st, 1000);

    g_server.send_masked = PJ_FALSE;

    /* The masked frame must not be delivered as a message... */
    PJ_TEST_EQ(st.rx_count, 0U, "Masked frame should not be delivered", {
        teardown_test_state(&st); return -640;
    });
    /* ...and the connection must have been failed with code 1002. */
    PJ_TEST_TRUE(st.closed, "Connection was not closed", {
        teardown_test_state(&st); return -650;
    });
    PJ_TEST_EQ(st.close_code, 1002, "Expected close code 1002", {
        teardown_test_state(&st); return -660;
    });

    teardown_test_state(&st);
    return 0;
}


/* ======== Test: destroy from on_rx_msg with more frames pending ======== */
static int test_destroy_in_rx_cb(pj_bool_t split)
{
    test_state_t st;
    pj_str_t url;
    char url_buf[64];
    const char *msg = "hello";
    int rc_base = split ? -750 : -700;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  test_destroy_in_rx_cb (%s)",
               split ? "partial frame" : "whole frames"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL, return rc_base);

    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/destroy", g_server.port);
    pj_cstr(&url, url_buf);

    status = pj_websock_connect(st.ws, &url, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_EPENDING, NULL, {
        teardown_test_state(&st); return rc_base - 10;
    });

    poll_events_ex(&st, 2000, PJ_TRUE);
    PJ_TEST_TRUE(st.connected, "WebSocket connect failed", {
        teardown_test_state(&st); return rc_base - 20;
    });

    /* The server puts another frame after the echo in the same write, so
     * the read that completes the echo also has that frame. With split,
     * the first half of the echo arrives in an earlier read, so the echo
     * completes in the partial-frame path. The first on_rx_msg() destroys
     * the WebSocket, so the other frame must not be delivered.
     */
    g_server.echo_extra = PJ_TRUE;
    g_server.split_echo = split;
    st.destroy_on_rx = PJ_TRUE;

    status = pj_websock_send(st.ws, PJ_WEBSOCK_OP_TEXT,
                             msg, pj_ansi_strlen(msg));
    PJ_TEST_SUCCESS(status, NULL, {
        g_server.echo_extra = g_server.split_echo = PJ_FALSE;
        teardown_test_state(&st); return rc_base - 30;
    });

    poll_events(&st, 2000);

    g_server.echo_extra = g_server.split_echo = PJ_FALSE;

    PJ_TEST_EQ(st.rx_count, 1U, "Frame delivered after destroy", {
        teardown_test_state(&st); return rc_base - 40;
    });

    teardown_test_state(&st);
    return 0;
}


/* ======== Helpers for the raw server reply tests ======== */
static int connect_test_ws(test_state_t *st, const char *path)
{
    pj_str_t url;
    char url_buf[64];
    pj_status_t status;

    pj_ansi_snprintf(url_buf, sizeof(url_buf), "ws://127.0.0.1:%d/%s",
                     g_server.port, path);
    status = pj_websock_connect(st->ws, pj_cstr(&url, url_buf), NULL);
    if (status != PJ_SUCCESS && status != PJ_EPENDING)
        return -1;

    poll_events_ex(st, 2000, PJ_TRUE);
    return st->connected ? 0 : -2;
}

/* Make the server reply to a message with raw, sent in part_cnt parts, and
 * poll until it has been sent and processed.
 */
static void send_raw_reply(test_state_t *st, const pj_uint8_t *raw,
                           const pj_size_t *part_len, unsigned part_cnt)
{
    unsigned i;

    g_server.raw_reply = raw;
    g_server.raw_part_len = part_len;
    g_server.raw_done = PJ_FALSE;
    g_server.raw_part_cnt = part_cnt;

    if (pj_websock_send(st->ws, PJ_WEBSOCK_OP_TEXT, "go", 2) == PJ_SUCCESS) {
        for (i = 0; i < 500 && !g_server.raw_done; ++i)
            poll_events(st, 10);
        poll_events(st, 200);
    }

    g_server.raw_part_cnt = 0;
}


/* ======== Test: frames over max_rx_msg_size don't leak buffers ======== */
/* Discarding a frame over max_rx_msg_size used to drop the partial-frame
 * buffer, so the next frame spanning two reads allocated another one from
 * the WebSocket's pool. Alternate the two: the short frames must arrive
 * intact and the pool must not grow by a buffer each time.
 */
#define OVS_MAX_MSG     4096
#define OVS_ROUNDS      5
#define OVS_SHORT_LEN   100
#define OVS_LONG_LEN    (OVS_MAX_MSG + 1000)

static int test_oversized_frame(void)
{
    test_state_t st;
    pj_caching_pool cp;
    pj_pool_t *ws_pool;
    pj_uint8_t *raw, *payload;
    pj_size_t part_len[OVS_ROUNDS * 4];
    pj_size_t raw_len = 0;
    pj_ssize_t mem_before;
    unsigned i, j;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_oversized_frame"));

    count_policy = pj_pool_factory_default_policy;
    count_policy.block_alloc = &count_block_alloc;
    count_policy.block_free = &count_block_free;
    count_bytes = 0;
    pj_caching_pool_init(&cp, &count_policy, 0);

    ws_pool = pj_pool_create(&cp.factory, "wsovs", 256, 256, NULL);
    PJ_TEST_NOT_NULL(ws_pool, NULL, {
        pj_caching_pool_destroy(&cp); return -1600;
    });
    PJ_TEST_SUCCESS(setup_test_state_ex(&st, ws_pool, OVS_MAX_MSG), NULL,
                    { rc = -1610; goto on_return; });
    PJ_TEST_EQ(connect_test_ws(&st, "oversized"), 0,
               "WebSocket connect failed", { rc = -1620; goto on_return; });

    /* Each round: a short frame, then one over max_rx_msg_size, each sent
     * in two parts.
     */
    payload = (pj_uint8_t*)pj_pool_alloc(st.pool, OVS_LONG_LEN);
    raw = (pj_uint8_t*)pj_pool_alloc(st.pool,
                                     OVS_ROUNDS * (OVS_LONG_LEN + 20));
    for (i = 0; i < OVS_ROUNDS; ++i) {
        pj_size_t len;

        pj_memset(payload, 'a' + i, OVS_SHORT_LEN);
        len = server_encode_frame(raw + raw_len, PJ_WEBSOCK_OP_BIN,
                                  payload, OVS_SHORT_LEN);
        part_len[i * 4] = len - OVS_SHORT_LEN / 2;
        part_len[i * 4 + 1] = OVS_SHORT_LEN / 2;
        raw_len += len;

        pj_memset(payload, 'x', OVS_LONG_LEN);
        len = server_encode_frame(raw + raw_len, PJ_WEBSOCK_OP_BIN,
                                  payload, OVS_LONG_LEN);
        part_len[i * 4 + 2] = len - OVS_MAX_MSG;
        part_len[i * 4 + 3] = OVS_MAX_MSG;
        raw_len += len;
    }

    mem_before = count_bytes;
    send_raw_reply(&st, raw, part_len, OVS_ROUNDS * 4);

    PJ_TEST_EQ(st.rx_count, OVS_ROUNDS, "Short frames not all delivered",
               { rc = -1630; goto on_return; });
    for (i = 0; i < OVS_ROUNDS; ++i) {
        PJ_TEST_EQ(st.rx_len[i], OVS_SHORT_LEN, NULL,
                   { rc = -1640; goto on_return; });
        for (j = 0; j < OVS_SHORT_LEN; ++j) {
            PJ_TEST_EQ(st.rx_data[i][j], 'a' + i, "Corrupted short frame",
                       { rc = -1650; goto on_return; });
        }
    }
    /* One partial-frame buffer, not one per round */
    PJ_TEST_LT(count_bytes - mem_before, 2 * OVS_MAX_MSG,
               "WebSocket pool grew by a buffer per oversized frame",
               { rc = -1660; goto on_return; });

on_return:
    teardown_test_state(&st);
    pj_pool_release(ws_pool);
    pj_caching_pool_destroy(&cp);
    return rc;
}


/* ======== Test: frame length over what the client can represent ======== */
/* parse_frame_header() rejected a 64-bit length with any of the upper 32
 * bits set as if the header were incomplete, so the bytes stayed in the
 * read buffer and the connection stalled. It must fail with code 1009.
 */
static int test_unsupported_length(void)
{
    static const pj_uint8_t raw[] = { 0x82, 0x7F, 0, 0, 0, 1, 0, 0, 0, 0 };
    pj_size_t part_len = sizeof(raw);
    test_state_t st;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_unsupported_length"));

    PJ_TEST_SUCCESS(setup_test_state(&st), NULL,
                    { rc = -1700; goto on_return; });
    PJ_TEST_EQ(connect_test_ws(&st, "length"), 0,
               "WebSocket connect failed", { rc = -1710; goto on_return; });

    send_raw_reply(&st, raw, &part_len, 1);

    PJ_TEST_TRUE(st.closed, "Connection was not failed",
                 { rc = -1720; goto on_return; });
    PJ_TEST_EQ(st.close_code, 1009, NULL, { rc = -1730; goto on_return; });
    PJ_TEST_EQ(st.rx_count, 0, NULL, { rc = -1740; goto on_return; });

on_return:
    teardown_test_state(&st);
    return rc;
}


/* ======== Test: max_rx_msg_size applies to a message in one frame ======= */
static int test_max_msg_size(void)
{
    enum { MAX_MSG = 1024, LONG_LEN = 2000 };
    test_state_t st;
    pj_uint8_t *raw, *payload;
    pj_size_t part_len;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_max_msg_size"));

    PJ_TEST_SUCCESS(setup_test_state_ex(&st, NULL, MAX_MSG), NULL,
                    { rc = -1800; goto on_return; });
    PJ_TEST_EQ(connect_test_ws(&st, "maxmsg"), 0,
               "WebSocket connect failed", { rc = -1810; goto on_return; });

    /* A frame over max_rx_msg_size, then a short one, in one read */
    payload = (pj_uint8_t*)pj_pool_alloc(st.pool, LONG_LEN);
    pj_memset(payload, 'x', LONG_LEN);
    raw = (pj_uint8_t*)pj_pool_alloc(st.pool, LONG_LEN + 20);
    part_len = server_encode_frame(raw, PJ_WEBSOCK_OP_TEXT, payload,
                                   LONG_LEN);
    part_len += server_encode_frame(raw + part_len, PJ_WEBSOCK_OP_TEXT,
                                    (const pj_uint8_t*)"ok", 2);

    send_raw_reply(&st, raw, &part_len, 1);

    PJ_TEST_EQ(st.rx_count, 1, "Message over max_rx_msg_size delivered",
               { rc = -1820; goto on_return; });
    PJ_TEST_EQ(st.rx_len[0], 2, NULL, { rc = -1830; goto on_return; });

on_return:
    teardown_test_state(&st);
    return rc;
}


/* ======== Test: discarded fragment drops the message ======== */
/* A fragment over max_rx_msg_size spanning reads is discarded. The
 * fragments before it must be dropped too, not joined with what follows.
 */
static int test_oversized_fragment(void)
{
    enum { MAX_MSG = 1024, LONG_LEN = 2000 };
    test_state_t st;
    pj_uint8_t *raw, *payload;
    pj_size_t part_len[3];
    pj_size_t len;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_oversized_fragment"));

    PJ_TEST_SUCCESS(setup_test_state_ex(&st, NULL, MAX_MSG), NULL,
                    { rc = -1900; goto on_return; });
    PJ_TEST_EQ(connect_test_ws(&st, "fragment"), 0,
               "WebSocket connect failed", { rc = -1910; goto on_return; });

    payload = (pj_uint8_t*)pj_pool_alloc(st.pool, LONG_LEN);
    pj_memset(payload, 'x', LONG_LEN);
    raw = (pj_uint8_t*)pj_pool_alloc(st.pool, LONG_LEN + 40);

    /* First fragment, then the start of an oversized one */
    len = server_encode_frame(raw, PJ_WEBSOCK_OP_TEXT,
                              (const pj_uint8_t*)"ab", 2);
    raw[0] &= 0x7F;
    part_len[0] = len;
    len = server_encode_frame(raw + part_len[0], PJ_WEBSOCK_OP_CONT,
                              payload, LONG_LEN);
    raw[part_len[0]] &= 0x7F;
    part_len[0] += len - LONG_LEN / 2;
    part_len[1] = LONG_LEN / 2;

    /* Last fragment, then another message */
    len = server_encode_frame(raw + part_len[0] + part_len[1],
                              PJ_WEBSOCK_OP_CONT,
                              (const pj_uint8_t*)"cd", 2);
    len += server_encode_frame(raw + part_len[0] + part_len[1] + len,
                               PJ_WEBSOCK_OP_TEXT,
                               (const pj_uint8_t*)"ok", 2);
    part_len[2] = len;

    send_raw_reply(&st, raw, part_len, 3);

    PJ_TEST_EQ(st.rx_count, 1, "Message with a discarded fragment delivered",
               { rc = -1920; goto on_return; });
    PJ_TEST_EQ(st.rx_len[0], 2, NULL, { rc = -1930; goto on_return; });
    PJ_TEST_TRUE(pj_memcmp(st.rx_data[0], "ok", 2) == 0, NULL,
                 { rc = -1940; goto on_return; });

on_return:
    teardown_test_state(&st);
    return rc;
}


/* ======== Test: destroy while another thread is connecting ======== */
typedef struct connect_thread_t
{
    pj_websock         *ws;
    pj_str_t            url;
    volatile pj_bool_t  started;
    pj_status_t         status;
} connect_thread_t;

static int connect_thread(void *p)
{
    connect_thread_t *ct = (connect_thread_t*)p;

    ct->started = PJ_TRUE;
    ct->status = pj_websock_connect(ct->ws, &ct->url, NULL);
    return 0;
}

static int test_destroy_while_connecting(void)
{
    enum { LOOP = 50 };
    pj_pool_t *pool;
    pj_ioqueue_t *ioq = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_websock_param param;
    char url_buf[64];
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  test_destroy_while_connecting"));

    pool = pj_pool_create(mem, "wsdestroy", 8192, 4096, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -1500);
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, LOOP + 4, &ioq), NULL,
                    { rc = -1510; goto on_return; });
    PJ_TEST_SUCCESS(pj_timer_heap_create(pool, 8, &timer), NULL,
                    { rc = -1520; goto on_return; });
    pj_ansi_snprintf(url_buf, sizeof(url_buf),
                     "ws://127.0.0.1:%d/destroy", g_server.port);

    pj_websock_param_default(&param);
    param.ioqueue = ioq;
    param.timer_heap = timer;

    for (i = 0; i < LOOP; ++i) {
        pj_time_val delay = {0, 0};
        pj_timestamp t1, t2;
        pj_thread_t *thread;
        connect_thread_t ct;

        pj_bzero(&ct, sizeof(ct));
        pj_cstr(&ct.url, url_buf);

        /* Keep the instance valid for the connecting thread */
        PJ_TEST_SUCCESS(pj_grp_lock_create(pool, NULL, &param.grp_lock),
                        NULL, { rc = -1530; goto on_return; });
        pj_grp_lock_add_ref(param.grp_lock);
        PJ_TEST_SUCCESS(pj_websock_create(pool, &param, &ct.ws), NULL,
                        { pj_grp_lock_dec_ref(param.grp_lock);
                          rc = -1540; goto on_return; });
        PJ_TEST_SUCCESS(pj_thread_create(pool, "wsconn", &connect_thread,
                                         &ct, 0, 0, &thread),
                        NULL, { pj_websock_destroy(ct.ws);
                                pj_grp_lock_dec_ref(param.grp_lock);
                                rc = -1550; goto on_return; });

        /* Destroy at various points of the connect */
        while (!ct.started)
            pj_thread_sleep(0);
        pj_get_timestamp(&t1);
        do {
            pj_get_timestamp(&t2);
        } while (pj_elapsed_usec(&t1, &t2) < i * 4);
        pj_websock_destroy(ct.ws);

        pj_thread_join(thread);
        pj_thread_destroy(thread);
        pj_ioqueue_poll(ioq, &delay);
        pj_grp_lock_dec_ref(param.grp_lock);

        PJ_TEST_TRUE(ct.status == PJ_SUCCESS || ct.status == PJ_ECANCELLED,
                     "connect status", { rc = -1560; goto on_return; });
    }

on_return:
    if (ioq)
        pj_ioqueue_destroy(ioq);
    if (timer)
        pj_timer_heap_destroy(timer);
    pj_pool_release(pool);
    return rc;
}


int websock_test(void)
{
    int rc;

    PJ_LOG(3, (THIS_FILE, "WebSocket test (real-time speech AI)"));

    PJ_TEST_SUCCESS(start_echo_server(), "Failed to start echo server",
                    return -10);

    rc = test_create_destroy();
    if (rc) goto on_return;

    rc = test_ssl_param_copied();
    if (rc) goto on_return;

    rc = test_text_echo();
    if (rc) goto on_return;

    rc = test_binary_echo();
    if (rc) goto on_return;

    rc = test_streaming();
    if (rc) goto on_return;

    rc = test_close();
    if (rc) goto on_return;

    rc = test_rx_after_close();
    if (rc) goto on_return;

    rc = test_reconnect(PJ_FALSE);
    if (rc) goto on_return;

    rc = test_reconnect(PJ_TRUE);
    if (rc) goto on_return;

    rc = test_send_busy();
    if (rc) goto on_return;

    rc = test_masked_frame_rejected();
    if (rc) goto on_return;

    rc = test_destroy_in_rx_cb(PJ_FALSE);
    if (rc) goto on_return;

    rc = test_destroy_in_rx_cb(PJ_TRUE);
    if (rc) goto on_return;

    rc = test_oversized_frame();
    if (rc) goto on_return;

    rc = test_unsupported_length();
    if (rc) goto on_return;

    rc = test_max_msg_size();
    if (rc) goto on_return;

    rc = test_oversized_fragment();
    if (rc) goto on_return;

    rc = test_destroy_while_connecting();
    if (rc) goto on_return;

on_return:
    stop_echo_server();

#if INCLUDE_WEBSOCK_ONLINE_TEST
    if (rc == 0) {
        PJ_LOG(3, (THIS_FILE, "Online WebSocket tests"));
        rc = test_public_wss_echo();
    }
#endif

    return rc;
}

#endif /* INCLUDE_WEBSOCK_TEST */
