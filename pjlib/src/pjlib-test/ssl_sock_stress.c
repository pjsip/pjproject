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
#include "ssl_sock_test.h"

#define THIS_FILE   "ssl_sock_stress.c"


#if INCLUDE_SSLSOCK_TEST

/*
 * SSL send load test: blast many sends, verify all callbacks fire.
 * Uses small SO_SNDBUF to force async (PJ_EPENDING) send path.
 */
#define SEND_LOAD_COUNT     100
#define SEND_LOAD_PKT_LEN   512

struct send_load_state
{
    pj_pool_t          *pool;
    pj_ssl_sock_t      *accepted_ssock;
    pj_bool_t           is_server;
    pj_bool_t           echo;
    pj_status_t         err;
    pj_size_t           sent;
    pj_size_t           recv;
    pj_uint8_t          read_buf[8192];
    pj_bool_t           done;
    int                 pending_cnt;
    int                 sent_cb_cnt;
    int                 send_idx;
    int                 renego_at;
    pj_bool_t           renego_done;
    pj_ioqueue_op_key_t op_keys[SEND_LOAD_COUNT];
    char                send_data[SEND_LOAD_PKT_LEN];
};

static pj_bool_t load_on_connect_complete(pj_ssl_sock_t *ssock,
                                          pj_status_t status)
{
    struct send_load_state *st = (struct send_load_state *)
                                 pj_ssl_sock_get_user_data(ssock);
    void *read_buf[1];
    int i;

    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    /* Start reading */
    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(ssock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    /* Blast sends. When renego_at > 0, only send the first half here;
     * the second half is sent from on_data_read after renegotiation
     * completes (during polling, so handshake messages can be exchanged).
     */
    {
        int count = (st->renego_at > 0) ? st->renego_at : SEND_LOAD_COUNT;
        for (i = 0; i < count; i++) {
            pj_ssize_t len = SEND_LOAD_PKT_LEN;

            status = pj_ssl_sock_send(ssock, &st->op_keys[i],
                                      st->send_data, &len, 0);
            if (status == PJ_EPENDING || status == PJ_EBUSY) {
                st->pending_cnt++;
            } else if (status == PJ_SUCCESS) {
                st->sent += len;
            } else {
                st->err = status;
                return PJ_FALSE;
            }
            st->send_idx++;
        }
    }

    return PJ_TRUE;
}

static pj_bool_t load_on_accept_complete(pj_ssl_sock_t *ssock,
                                         pj_ssl_sock_t *newsock,
                                         const pj_sockaddr_t *src_addr,
                                         int src_addr_len,
                                         pj_status_t accept_status)
{
    struct send_load_state *parent_st = (struct send_load_state *)
                                        pj_ssl_sock_get_user_data(ssock);
    struct send_load_state *st;
    void *read_buf[1];
    pj_status_t status;

    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    if (accept_status != PJ_SUCCESS)
        return PJ_FALSE;

    st = (struct send_load_state *)pj_pool_zalloc(parent_st->pool,
                                       sizeof(struct send_load_state));
    *st = *parent_st;
    pj_ssl_sock_set_user_data(newsock, st);

    /* Track accepted socket for cleanup */
    parent_st->accepted_ssock = newsock;

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(newsock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    return PJ_TRUE;
}

static pj_bool_t load_on_data_read(pj_ssl_sock_t *ssock,
                                   void *data,
                                   pj_size_t size,
                                   pj_status_t status,
                                   pj_size_t *remainder)
{
    struct send_load_state *st = (struct send_load_state *)
                                  pj_ssl_sock_get_user_data(ssock);

    if (remainder)
        *remainder = 0;

    if (size > 0) {
        st->recv += size;

        /* Server: trigger renegotiation if configured */
        if (st->is_server && st->renego_at > 0 && !st->renego_done) {
            pj_size_t threshold = (pj_size_t)st->renego_at *
                                  SEND_LOAD_PKT_LEN;
            if (st->recv >= threshold) {
                pj_status_t s = pj_ssl_sock_renegotiate(ssock);
                if (s != PJ_SUCCESS && s != PJ_EPENDING) {
                    PJ_LOG(3, ("", "...server renegotiate: %d", s));
                }
                st->renego_done = PJ_TRUE;
            }
        }

        /* Server echoes data back */
        if (st->echo) {
            pj_ssize_t sz = (pj_ssize_t)size;
            pj_status_t s;

            s = pj_ssl_sock_send(ssock, &st->op_keys[0], data, &sz, 0);
            if (s != PJ_SUCCESS && s != PJ_EPENDING &&
                s != PJ_EBUSY)
            {
                st->err = s;
            }
        }

        /* Client: trigger renegotiation + send second half when first
         * half has been echoed back (during polling, so handshake can
         * complete via ioqueue event processing).
         */
        if (!st->is_server && st->renego_at > 0 && !st->renego_done) {
            pj_size_t threshold = (pj_size_t)st->renego_at *
                                  SEND_LOAD_PKT_LEN;
            if (st->recv >= threshold) {
                pj_status_t s;
                int i;

                s = pj_ssl_sock_renegotiate(ssock);
                if (s != PJ_SUCCESS && s != PJ_EPENDING) {
                    PJ_LOG(3, ("", "...client renegotiate: %d", s));
                    st->err = s;
                }
                st->renego_done = PJ_TRUE;

                /* Send second half */
                for (i = st->send_idx; i < SEND_LOAD_COUNT; i++) {
                    pj_ssize_t len = SEND_LOAD_PKT_LEN;

                    s = pj_ssl_sock_send(ssock, &st->op_keys[i],
                                         st->send_data, &len, 0);
                    if (s == PJ_EPENDING || s == PJ_EBUSY) {
                        st->pending_cnt++;
                    } else if (s == PJ_SUCCESS) {
                        st->sent += len;
                    } else {
                        st->err = s;
                        return PJ_FALSE;
                    }
                    st->send_idx++;
                }
            }
        }

        /* Client: check if all echoed data received */
        if (!st->is_server) {
            pj_size_t expected = (pj_size_t)st->send_idx *
                                 SEND_LOAD_PKT_LEN;
            if (st->recv >= expected)
                st->done = PJ_TRUE;
        }
    }

    if (status != PJ_SUCCESS) {
        if (status == PJ_EEOF) {
            st->done = PJ_TRUE;
        } else {
            st->err = status;
        }
    }

    if (st->err != PJ_SUCCESS || st->done)
        return PJ_FALSE;

    return PJ_TRUE;
}

static pj_bool_t load_on_data_sent(pj_ssl_sock_t *ssock,
                                   pj_ioqueue_op_key_t *op_key,
                                   pj_ssize_t sent)
{
    struct send_load_state *st = (struct send_load_state *)
                                  pj_ssl_sock_get_user_data(ssock);
    PJ_UNUSED_ARG(op_key);

    if (sent < 0) {
        st->err = (pj_status_t)-sent;
        return PJ_FALSE;
    }

    st->sent += sent;
    st->sent_cb_cnt++;
    return PJ_TRUE;
}

/* renego_at: trigger renegotiation after this many sends/packets.
 * renego_srv: PJ_TRUE = server-initiated, PJ_FALSE = client-initiated.
 */
static int send_load_test_inner(int renego_at, pj_bool_t renego_srv)
{
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_ssl_sock_t *ssock_serv = NULL;
    pj_ssl_sock_t *ssock_cli = NULL;
    pj_ssl_sock_param param;
    struct send_load_state state_serv;
    struct send_load_state state_cli;
    pj_sockaddr addr, listen_addr;

    pj_status_t status;
    int i;

    pool = pj_pool_create(mem, "ssl_load", 4096, 4096, NULL);

    pj_bzero(&state_serv, sizeof(state_serv));
    pj_bzero(&state_cli, sizeof(state_cli));

    status = pj_ioqueue_create(pool, 4, &ioqueue);
    if (status != PJ_SUCCESS) {
        app_perror("...send_load_test: ioqueue create", status);
        goto on_return;
    }

    status = pj_timer_heap_create(pool, 4, &timer);
    if (status != PJ_SUCCESS) {
        app_perror("...send_load_test: timer create", status);
        goto on_return;
    }

    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &load_on_accept_complete;
    param.cb.on_connect_complete = &load_on_connect_complete;
    param.cb.on_data_read = &load_on_data_read;
    param.cb.on_data_sent = &load_on_data_sent;
    param.ioqueue = ioqueue;
    param.timer_heap = timer;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.ciphers_num = 0;

    {
        pj_str_t tmp_st;
        pj_sockaddr_init(PJ_AF_INET, &addr,
                         pj_strset2(&tmp_st, "127.0.0.1"), 0);
    }

    /* Fill send data with repeating byte pattern. */
    for (i = 0; i < SEND_LOAD_PKT_LEN; i++)
        state_cli.send_data[i] = (char)(i & 0xFF);

    /* SERVER */
    state_serv.pool = pool;
    state_serv.echo = PJ_TRUE;
    state_serv.is_server = PJ_TRUE;
    state_serv.renego_at = renego_srv ? renego_at : 0;
    param.user_data = &state_serv;
    param.require_client_cert = PJ_FALSE;

    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "send_load_test",
                                    &ssock_serv, &listen_addr);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* CLIENT */
    param.user_data = &state_cli;
    param.require_client_cert = PJ_FALSE;

    state_cli.pool = pool;
    state_cli.echo = PJ_FALSE;
    state_cli.is_server = PJ_FALSE;
    state_cli.renego_at = renego_srv ? 0 : renego_at;

    status = pj_ssl_sock_create(pool, &param, &ssock_cli);
    if (status != PJ_SUCCESS) {
        app_perror("...send_load_test: client create", status);
        goto on_return;
    }

    status = pj_ssl_sock_start_connect(ssock_cli, pool, &addr,
                                       &listen_addr,
                                       pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS) {
        load_on_connect_complete(ssock_cli, PJ_SUCCESS);
    } else if (status != PJ_EPENDING) {
        app_perror("...send_load_test: connect", status);
        goto on_return;
    }

    /* Poll until done or error */
    {
        pj_timestamp t_start, t_now;
        pj_uint32_t elapsed;

        pj_get_timestamp(&t_start);
        while (!state_cli.err && !state_cli.done) {
            pj_time_val delay = {0, 100};
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);

            pj_get_timestamp(&t_now);
            elapsed = pj_elapsed_msec(&t_start, &t_now);
            if (elapsed > 30000) {
                PJ_LOG(1, ("", "...send_load_test TIMEOUT after 30s "
                           "(sent=%lu recv=%lu pend=%d cb=%d)",
                           (unsigned long)state_cli.sent,
                           (unsigned long)state_cli.recv,
                           state_cli.pending_cnt,
                           state_cli.sent_cb_cnt));
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    if (state_cli.err) {
        status = state_cli.err;
        app_perror("...send_load_test client error", status);
        goto on_return;
    }

    /* Verify results */
    PJ_LOG(3, ("", "...send_load_test%s: sent=%lu, recv=%lu, "
               "pending=%d, sent_cb=%d",
               renego_at ? " (renego)" : "",
               (unsigned long)state_cli.sent,
               (unsigned long)state_cli.recv,
               state_cli.pending_cnt,
               state_cli.sent_cb_cnt));

    if (state_cli.pending_cnt == 0 && !renego_at) {
        PJ_LOG(3, ("", "...NOTE: all sends completed synchronously, "
                   "async path NOT tested. Set PJ_IOQUEUE_FAST_TRACK=0 "
                   "in config_site.h to force async path."));
    }

    if (state_cli.sent_cb_cnt != state_cli.pending_cnt) {
        PJ_LOG(1, ("", "...ERROR: sent callback count (%d) != "
                   "pending count (%d)",
                   state_cli.sent_cb_cnt, state_cli.pending_cnt));
        status = PJ_EBUG;
        goto on_return;
    }

    if (state_cli.sent != (pj_size_t)SEND_LOAD_COUNT * SEND_LOAD_PKT_LEN) {
        PJ_LOG(1, ("", "...ERROR: total sent (%lu) != expected (%lu)",
                   (unsigned long)state_cli.sent,
                   (unsigned long)(SEND_LOAD_COUNT * SEND_LOAD_PKT_LEN)));
        status = PJ_EBUG;
        goto on_return;
    }

    status = PJ_SUCCESS;

on_return:
    if (ssock_cli)
        pj_ssl_sock_close(ssock_cli);
    if (state_serv.accepted_ssock)
        pj_ssl_sock_close(state_serv.accepted_ssock);
    if (ssock_serv)
        pj_ssl_sock_close(ssock_serv);

    /* Poll to drain pending events after close */
    if (ioqueue) {
        pj_time_val delay = {0, 500};
        int n = 50;
        while (n-- > 0 && pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
    }

    if (timer)
        pj_timer_heap_destroy(timer);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);

    return (status == PJ_SUCCESS) ? 0 : -1;
}

/*
 * Close under pending sends test: blast sends then immediately close socket.
 * Verifies no crash or use-after-free.
 */
struct close_pending_state
{
    pj_pool_t          *pool;
    pj_ssl_sock_t      *accepted_ssock;
    pj_bool_t           is_server;
    pj_bool_t           echo;
    pj_status_t         err;
    pj_size_t           sent;
    pj_size_t           recv;
    pj_uint8_t          read_buf[8192];
    pj_bool_t           done;
    int                 pending_cnt;
    int                 sent_cb_cnt;
    int                 err_cb_cnt;
    int                 send_idx;
    int                 renego_at;
    pj_bool_t           renego_done;
    pj_ioqueue_op_key_t op_keys[SEND_LOAD_COUNT];
    char                send_data[SEND_LOAD_PKT_LEN];
    pj_bool_t           blast_done;
};

static pj_bool_t cp_on_connect_complete(pj_ssl_sock_t *ssock,
                                        pj_status_t status)
{
    struct close_pending_state *st = (struct close_pending_state *)
                                     pj_ssl_sock_get_user_data(ssock);
    void *read_buf[1];
    pj_ssize_t len;
    int i;

    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(ssock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    /* Blast sends, with optional renegotiation mid-stream */
    for (i = 0; i < SEND_LOAD_COUNT; i++) {
        if (st->renego_at > 0 && i == st->renego_at) {
            pj_status_t s = pj_ssl_sock_renegotiate(ssock);
            if (s != PJ_SUCCESS && s != PJ_EPENDING) {
                st->err = s;
                break;
            }
        }

        len = SEND_LOAD_PKT_LEN;
        status = pj_ssl_sock_send(ssock, &st->op_keys[i],
                                  st->send_data, &len, 0);
        if (status == PJ_EPENDING) {
            st->pending_cnt++;
        } else if (status == PJ_SUCCESS) {
            st->sent += len;
        } else {
            /* Send error during blast, stop but don't fail test */
            break;
        }
        st->send_idx++;
    }

    st->blast_done = PJ_TRUE;
    return PJ_TRUE;
}

static pj_bool_t cp_on_data_read(pj_ssl_sock_t *ssock,
                                 void *data,
                                 pj_size_t size,
                                 pj_status_t status,
                                 pj_size_t *remainder)
{
    struct close_pending_state *st = (struct close_pending_state *)
                                     pj_ssl_sock_get_user_data(ssock);

    PJ_UNUSED_ARG(data);

    if (remainder)
        *remainder = 0;

    if (size > 0)
        st->recv += size;

    /* Server: just consume data, no echo needed for this test */
    if (status != PJ_SUCCESS && status != PJ_EEOF) {
        st->err = status;
        return PJ_FALSE;
    }

    return PJ_TRUE;
}

static pj_bool_t cp_on_data_sent(pj_ssl_sock_t *ssock,
                                 pj_ioqueue_op_key_t *op_key,
                                 pj_ssize_t sent)
{
    struct close_pending_state *st = (struct close_pending_state *)
                                     pj_ssl_sock_get_user_data(ssock);
    PJ_UNUSED_ARG(op_key);

    /* Tolerate errors — socket may be closing under us */
    if (sent > 0)
        st->sent += sent;
    else
        st->err_cb_cnt++;
    st->sent_cb_cnt++;

    return PJ_TRUE;
}

static int close_pending_test(void)
{
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_ssl_sock_t *ssock_serv = NULL;
    pj_ssl_sock_t *ssock_cli = NULL;
    pj_ssl_sock_param param;
    struct close_pending_state state_serv;
    struct close_pending_state state_cli;
    pj_sockaddr addr, listen_addr;

    pj_status_t status;
    int i;

    pool = pj_pool_create(mem, "ssl_closep", 8192, 4096, NULL);

    pj_bzero(&state_serv, sizeof(state_serv));
    pj_bzero(&state_cli, sizeof(state_cli));

    status = pj_ioqueue_create(pool, 4, &ioqueue);
    if (status != PJ_SUCCESS) {
        app_perror("...close_pending_test: ioqueue create", status);
        goto on_return;
    }

    status = pj_timer_heap_create(pool, 4, &timer);
    if (status != PJ_SUCCESS) {
        app_perror("...close_pending_test: timer create", status);
        goto on_return;
    }

    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &load_on_accept_complete;
    param.cb.on_connect_complete = &cp_on_connect_complete;
    param.cb.on_data_read = &cp_on_data_read;
    param.cb.on_data_sent = &cp_on_data_sent;
    param.ioqueue = ioqueue;
    param.timer_heap = timer;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.ciphers_num = 0;

    {
        pj_str_t tmp_st;
        pj_sockaddr_init(PJ_AF_INET, &addr,
                         pj_strset2(&tmp_st, "127.0.0.1"), 0);
    }

    for (i = 0; i < SEND_LOAD_PKT_LEN; i++)
        state_cli.send_data[i] = (char)(i & 0xFF);

    /* SERVER */
    state_serv.pool = pool;
    state_serv.is_server = PJ_TRUE;
    param.user_data = &state_serv;
    param.require_client_cert = PJ_FALSE;

    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "close_pending_test",
                                    &ssock_serv, &listen_addr);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* CLIENT */
    state_cli.pool = pool;
    state_cli.is_server = PJ_FALSE;
    param.user_data = &state_cli;

    status = pj_ssl_sock_create(pool, &param, &ssock_cli);
    if (status != PJ_SUCCESS) {
        app_perror("...close_pending_test: client create", status);
        goto on_return;
    }

    status = pj_ssl_sock_start_connect(ssock_cli, pool, &addr,
                                       &listen_addr,
                                       pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS) {
        cp_on_connect_complete(ssock_cli, PJ_SUCCESS);
    } else if (status != PJ_EPENDING) {
        app_perror("...close_pending_test: connect", status);
        goto on_return;
    }

    /* Poll until blast is done */
    {
        pj_timestamp t_start, t_now;
        pj_uint32_t elapsed;

        pj_get_timestamp(&t_start);
        while (!state_cli.blast_done && !state_cli.err) {
            pj_time_val delay = {0, 100};
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);

            pj_get_timestamp(&t_now);
            elapsed = pj_elapsed_msec(&t_start, &t_now);
            if (elapsed > 30000) {
                PJ_LOG(1, ("", "...close_pending_test TIMEOUT"));
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    /* Close client while sends may still be pending */
    PJ_LOG(3, ("", "...close_pending_test: closing with pending=%d "
               "sent_cb=%d", state_cli.pending_cnt,
               state_cli.sent_cb_cnt));
    pj_ssl_sock_close(ssock_cli);
    ssock_cli = NULL;

    /* Poll briefly to let server-side and async cleanup drain */
    {
        pj_time_val delay = {0, 500};
        int n = 20;
        while (n-- > 0)
            pj_ioqueue_poll(ioqueue, &delay);
    }

    PJ_LOG(3, ("", "...close_pending_test: pending=%d sent_cb=%d "
               "err_cb=%d",
               state_cli.pending_cnt, state_cli.sent_cb_cnt,
               state_cli.err_cb_cnt));

    /* Every send that returned PJ_EPENDING must get a callback:
     * either a successful completion or an error/cancel on destroy.
     */
    if (state_cli.pending_cnt > 0 &&
        state_cli.pending_cnt != state_cli.sent_cb_cnt)
    {
        PJ_LOG(1, ("", "...close_pending_test: pending=%d != sent_cb=%d "
                   "(callbacks lost on destroy!)",
                   state_cli.pending_cnt, state_cli.sent_cb_cnt));
        status = PJ_EBUG;
        goto on_return;
    }

    status = PJ_SUCCESS;

on_return:
    if (ssock_cli)
        pj_ssl_sock_close(ssock_cli);
    if (state_serv.accepted_ssock)
        pj_ssl_sock_close(state_serv.accepted_ssock);
    if (ssock_serv)
        pj_ssl_sock_close(ssock_serv);

    /* Poll to drain pending events after close */
    if (ioqueue) {
        pj_time_val delay = {0, 500};
        int n = 50;
        while (n-- > 0 && pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
    }

    if (timer)
        pj_timer_heap_destroy(timer);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);

    return (status == PJ_SUCCESS) ? 0 : -1;
}


/* Renegotiation support check — only OpenSSL and GnuTLS actually
 * support initiating renegotiation. Must use TLS 1.2 (already the
 * default for all stress tests). */
/* Client-initiated renegotiation: OpenSSL only.
 * GnuTLS does not support client-initiated renegotiation. */
#if (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL)
#   define HAS_CLIENT_RENEGO_TEST  1
#else
#   define HAS_CLIENT_RENEGO_TEST  0
#endif

/* Server-initiated renegotiation: OpenSSL and GnuTLS. */
#if (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL) || \
    (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_GNUTLS)
#   define HAS_RENEGO_TEST  1
#else
#   define HAS_RENEGO_TEST  0
#endif

/*
 * Destroy-during-renegotiation test: close socket while sends are delayed
 * due to renegotiation. Verifies on_data_sent callbacks fire with error.
 */
#if HAS_CLIENT_RENEGO_TEST
static int destroy_during_renego_test(void)
{
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_ssl_sock_t *ssock_serv = NULL;
    pj_ssl_sock_t *ssock_cli = NULL;
    pj_ssl_sock_param param;
    struct close_pending_state state_serv;
    struct close_pending_state state_cli;
    pj_sockaddr addr, listen_addr;
    pj_status_t status;
    int i;

    pool = pj_pool_create(mem, "ssl_drenego", 8192, 4096, NULL);
    pj_bzero(&state_serv, sizeof(state_serv));
    pj_bzero(&state_cli, sizeof(state_cli));

    status = pj_ioqueue_create(pool, 4, &ioqueue);
    if (status != PJ_SUCCESS) goto on_return;

    status = pj_timer_heap_create(pool, 4, &timer);
    if (status != PJ_SUCCESS) goto on_return;

    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &load_on_accept_complete;
    param.cb.on_connect_complete = &cp_on_connect_complete;
    param.cb.on_data_read = &cp_on_data_read;
    param.cb.on_data_sent = &cp_on_data_sent;
    param.ioqueue = ioqueue;
    param.timer_heap = timer;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.ciphers_num = 0;

    {
        pj_str_t tmp_st;
        pj_sockaddr_init(PJ_AF_INET, &addr,
                         pj_strset2(&tmp_st, "127.0.0.1"), 0);
    }

    for (i = 0; i < SEND_LOAD_PKT_LEN; i++)
        state_cli.send_data[i] = (char)(i & 0xFF);

    /* SERVER */
    state_serv.pool = pool;
    state_serv.is_server = PJ_TRUE;
    param.user_data = &state_serv;
    param.require_client_cert = PJ_FALSE;

    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "destroy_renego",
                                    &ssock_serv, &listen_addr);
    if (status != PJ_SUCCESS) goto on_return;

    /* CLIENT — renegotiate mid-blast so second half gets delayed */
    state_cli.pool = pool;
    state_cli.is_server = PJ_FALSE;
    state_cli.renego_at = SEND_LOAD_COUNT / 2;
    param.user_data = &state_cli;

    status = pj_ssl_sock_create(pool, &param, &ssock_cli);
    if (status != PJ_SUCCESS) goto on_return;

    status = pj_ssl_sock_start_connect(ssock_cli, pool, &addr,
                                       &listen_addr,
                                       pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS)
        cp_on_connect_complete(ssock_cli, PJ_SUCCESS);
    else if (status != PJ_EPENDING)
        goto on_return;

    /* Poll until blast is done (all sends attempted, some delayed) */
    {
        pj_timestamp t_start, t_now;
        pj_uint32_t elapsed;
        pj_get_timestamp(&t_start);
        while (!state_cli.blast_done && !state_cli.err) {
            pj_time_val delay = {0, 100};
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);
            pj_get_timestamp(&t_now);
            elapsed = pj_elapsed_msec(&t_start, &t_now);
            if (elapsed > 30000) {
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    /* Close immediately — DO NOT wait for renegotiation to complete.
     * Delayed sends in write_pending must get callbacks on destroy.
     */
    PJ_LOG(3, ("", "...destroy_renego: closing with pending=%d",
               state_cli.pending_cnt));
    pj_ssl_sock_close(ssock_cli);
    ssock_cli = NULL;

    {
        pj_time_val delay = {0, 500};
        int n = 20;
        while (n-- > 0)
            pj_ioqueue_poll(ioqueue, &delay);
    }

    PJ_LOG(3, ("", "...destroy_renego: pending=%d sent_cb=%d err_cb=%d",
               state_cli.pending_cnt, state_cli.sent_cb_cnt,
               state_cli.err_cb_cnt));

    if (state_cli.pending_cnt == 0) {
        PJ_LOG(3, ("", "...NOTE: all sends completed synchronously, "
                   "destroy callback path NOT tested"));
    }

    if (state_cli.pending_cnt != state_cli.sent_cb_cnt) {
        PJ_LOG(1, ("", "...destroy_renego: pending=%d != sent_cb=%d",
                   state_cli.pending_cnt, state_cli.sent_cb_cnt));
        status = PJ_EBUG;
        goto on_return;
    }

    if (state_cli.pending_cnt > 0 && state_cli.err_cb_cnt == 0) {
        PJ_LOG(1, ("", "...destroy_renego: pending=%d but 0 error "
                   "callbacks", state_cli.pending_cnt));
        status = PJ_EBUG;
        goto on_return;
    }

    status = PJ_SUCCESS;

on_return:
    if (ssock_cli) pj_ssl_sock_close(ssock_cli);
    if (state_serv.accepted_ssock)
        pj_ssl_sock_close(state_serv.accepted_ssock);
    if (ssock_serv) pj_ssl_sock_close(ssock_serv);

    if (ioqueue) {
        pj_time_val delay = {0, 500};
        int n = 50;
        while (n-- > 0 && pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
    }
    if (timer) pj_timer_heap_destroy(timer);
    if (ioqueue) pj_ioqueue_destroy(ioqueue);
    if (pool) pj_pool_release(pool);

    return (status == PJ_SUCCESS) ? 0 : -1;
}

struct renego_close_state
{
    pj_pool_t          *pool;
    pj_ssl_sock_t      *ssock;
    pj_ioqueue_op_key_t op_key;
    pj_bool_t           delayed;
    pj_bool_t           closed;
    pj_bool_t           cb_after_close;
};

static pj_bool_t rc_on_data_read(pj_ssl_sock_t *ssock, void *data,
                                 pj_size_t size, pj_status_t status,
                                 pj_size_t *remainder)
{
    struct renego_close_state *st = (struct renego_close_state*)
                                    pj_ssl_sock_get_user_data(ssock);

    PJ_UNUSED_ARG(data);
    PJ_UNUSED_ARG(size);
    *remainder = 0;

    if (st->closed)
        st->cb_after_close = PJ_TRUE;
    return status == PJ_SUCCESS;
}

static pj_bool_t rc_on_data_sent(pj_ssl_sock_t *ssock,
                                 pj_ioqueue_op_key_t *op_key,
                                 pj_ssize_t sent)
{
    struct renego_close_state *st = (struct renego_close_state*)
                                    pj_ssl_sock_get_user_data(ssock);

    PJ_UNUSED_ARG(op_key);
    PJ_UNUSED_ARG(sent);

    if (st->closed) {
        st->cb_after_close = PJ_TRUE;
        return PJ_FALSE;
    }
    st->closed = PJ_TRUE;
    st->ssock = NULL;
    pj_ssl_sock_close(ssock);
    return PJ_FALSE;
}

static pj_bool_t rc_on_accept(pj_ssl_sock_t *ssock, pj_ssl_sock_t *newsock,
                              const pj_sockaddr_t *src_addr,
                              int src_addr_len, pj_status_t status)
{
    struct renego_close_state *st = (struct renego_close_state*)
                                    pj_ssl_sock_get_user_data(ssock);

    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    if (status == PJ_SUCCESS) {
        st->ssock = newsock;
        pj_ssl_sock_start_read(newsock, st->pool, 1024, 0);
    }
    return PJ_TRUE;
}

static pj_bool_t rc_on_connect(pj_ssl_sock_t *ssock, pj_status_t status)
{
    struct renego_close_state *st = (struct renego_close_state*)
                                    pj_ssl_sock_get_user_data(ssock);

    if (status != PJ_SUCCESS)
        return PJ_FALSE;
    st->ssock = ssock;
    pj_ssl_sock_start_read(ssock, st->pool, 1024, 0);
    return PJ_TRUE;
}

/* Close a socket in the on_data_sent() callback of a send that has been
 * delayed by a renegotiation. Without a group lock, this destroys the socket
 * immediately. OpenSSL only, as GnuTLS does not delay the send.
 */
static int close_in_delayed_sent_test(pj_bool_t server_closes,
                                      pj_bool_t server_renego,
                                      pj_bool_t with_grp_lock)
{
    /* No pool caching, so that ASan can detect any use after free */
    pj_caching_pool cp;
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_ssl_sock_t *serv = NULL, *cli = NULL;
    pj_ssl_sock_param param;
    struct renego_close_state st_serv, st_cli;
    struct renego_close_state *closer = server_closes ? &st_serv : &st_cli;
    pj_sockaddr addr, listen_addr;
    pj_str_t loopback = pj_str("127.0.0.1");
    pj_time_val delay = {0, 10};
    pj_status_t status;
    unsigned i;
    int rc = 0;

    pj_caching_pool_init(&cp, NULL, 0);
    pool = pj_pool_create(&cp.factory, "sslrenegoclose", 4000, 4000, NULL);
    pj_bzero(&st_serv, sizeof(st_serv));
    pj_bzero(&st_cli, sizeof(st_cli));
    st_serv.pool = st_cli.pool = pool;
    pj_ioqueue_op_key_init(&closer->op_key, sizeof(closer->op_key));

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &ioqueue), NULL,
                    { rc = -1000; goto on_return; });

    pj_sockaddr_init(PJ_AF_INET, &addr, &loopback, 0);
    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &rc_on_accept;
    param.cb.on_connect_complete = &rc_on_connect;
    param.cb.on_data_read = &rc_on_data_read;
    param.cb.on_data_sent = &rc_on_data_sent;
    param.ioqueue = ioqueue;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.user_data = &st_serv;
    if (with_grp_lock) {
        PJ_TEST_SUCCESS(pj_grp_lock_create(pool, NULL, &param.grp_lock),
                        NULL, { rc = -1001; goto on_return; });
    }
    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "close_delayed_sent",
                                    &serv, &listen_addr);
    PJ_TEST_SUCCESS(status, NULL, { rc = -1002; goto on_return; });

    param.user_data = &st_cli;
    if (with_grp_lock) {
        PJ_TEST_SUCCESS(pj_grp_lock_create(pool, NULL, &param.grp_lock),
                        NULL, { rc = -1003; goto on_return; });
    }
    PJ_TEST_SUCCESS(pj_ssl_sock_create(pool, &param, &cli), NULL,
                    { rc = -1004; goto on_return; });
    status = pj_ssl_sock_start_connect(cli, pool, &addr, &listen_addr,
                                       pj_sockaddr_get_len(&addr));
    if (status != PJ_EPENDING)
        PJ_TEST_SUCCESS(status, NULL, { rc = -1005; goto on_return; });

    for (i = 0; i < 1000 && (!st_serv.ssock || !st_cli.ssock); ++i)
        pj_ioqueue_poll(ioqueue, &delay);
    PJ_TEST_TRUE(st_serv.ssock && st_cli.ssock, NULL,
                 { rc = -1006; goto on_return; });

    status = pj_ssl_sock_renegotiate(server_renego ? st_serv.ssock :
                                                     st_cli.ssock);
    if (status != PJ_EPENDING)
        PJ_TEST_SUCCESS(status, NULL, { rc = -1007; goto on_return; });

    /* Send once the closing side takes part in the renegotiation, so that
     * the send is delayed. A send that completes immediately was too early.
     */
    for (i = 0; i < 1000 && !closer->closed; ++i) {
        if (!closer->delayed) {
            pj_ssize_t len = 5;

            if (server_closes != server_renego)
                pj_ioqueue_poll(ioqueue, &delay);
            status = pj_ssl_sock_send(closer->ssock, &closer->op_key,
                                      "hello", &len, 0);
            if (status == PJ_EPENDING)
                closer->delayed = PJ_TRUE;
            else
                PJ_TEST_SUCCESS(status, NULL, { rc = -1008; goto on_return; });
        }
        pj_ioqueue_poll(ioqueue, &delay);
    }
    PJ_TEST_TRUE(closer->closed, NULL, rc = -1009);

    for (i = 0; i < 10; ++i)
        pj_ioqueue_poll(ioqueue, &delay);
    PJ_TEST_TRUE(!closer->cb_after_close, NULL, rc = -1010);

on_return:
    if (cli && !st_cli.closed)
        pj_ssl_sock_close(cli);
    if (st_serv.ssock)
        pj_ssl_sock_close(st_serv.ssock);
    if (serv)
        pj_ssl_sock_close(serv);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    pj_caching_pool_destroy(&cp);
    return rc;
}
#endif /* HAS_CLIENT_RENEGO_TEST */


/*
 * Bidirectional simultaneous load test: both sides send independent data.
 */
#define BIDIR_SEND_COUNT    100
#define BIDIR_PKT_LEN      1024

struct bidir_state
{
    pj_pool_t          *pool;
    pj_ssl_sock_t      *accepted_ssock;
    pj_bool_t           is_server;
    pj_status_t         err;
    pj_size_t           sent;
    pj_size_t           recv;
    pj_uint8_t          read_buf[8192];
    pj_bool_t           done;
    pj_bool_t           recv_done;
    int                 pending_cnt;
    int                 sent_cb_cnt;
    int                 send_idx;
    int                 renego_at;
    pj_ioqueue_op_key_t op_keys[BIDIR_SEND_COUNT];
    char                send_data[BIDIR_PKT_LEN];
    pj_size_t           expected_recv;
};

static pj_bool_t bidir_blast_sends(pj_ssl_sock_t *ssock,
                                   struct bidir_state *st)
{
    int i;

    for (i = st->send_idx; i < BIDIR_SEND_COUNT; i++) {
        pj_ssize_t len = BIDIR_PKT_LEN;
        pj_status_t s;

        /* Trigger renegotiation mid-stream if configured */
        if (st->renego_at > 0 && i == st->renego_at) {
            s = pj_ssl_sock_renegotiate(ssock);
            if (s != PJ_SUCCESS && s != PJ_EPENDING) {
                st->err = s;
                return PJ_FALSE;
            }
        }

        s = pj_ssl_sock_send(ssock, &st->op_keys[i],
                             st->send_data, &len, 0);
        if (s == PJ_EPENDING || s == PJ_EBUSY) {
            st->pending_cnt++;
        } else if (s == PJ_SUCCESS) {
            st->sent += len;
        } else {
            st->err = s;
            return PJ_FALSE;
        }
        st->send_idx++;
    }
    return PJ_TRUE;
}

static pj_bool_t bidir_on_connect_complete(pj_ssl_sock_t *ssock,
                                           pj_status_t status)
{
    struct bidir_state *st = (struct bidir_state *)
                              pj_ssl_sock_get_user_data(ssock);
    void *read_buf[1];

    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(ssock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    return bidir_blast_sends(ssock, st);
}

static pj_bool_t bidir_on_accept_complete(pj_ssl_sock_t *ssock,
                                          pj_ssl_sock_t *newsock,
                                          const pj_sockaddr_t *src_addr,
                                          int src_addr_len,
                                          pj_status_t accept_status)
{
    struct bidir_state *parent_st = (struct bidir_state *)
                                    pj_ssl_sock_get_user_data(ssock);
    struct bidir_state *st;
    void *read_buf[1];
    pj_status_t status;

    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    if (accept_status != PJ_SUCCESS)
        return PJ_FALSE;

    st = (struct bidir_state *)pj_pool_zalloc(parent_st->pool,
                                              sizeof(struct bidir_state));
    *st = *parent_st;
    st->send_idx = 0;
    st->pending_cnt = 0;
    st->sent_cb_cnt = 0;
    st->sent = 0;
    st->recv = 0;
    st->done = PJ_FALSE;
    st->err = PJ_SUCCESS;
    pj_ssl_sock_set_user_data(newsock, st);

    /* Track accepted socket for cleanup */
    parent_st->accepted_ssock = newsock;

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(newsock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    /* Server also blast-sends its own data */
    return bidir_blast_sends(newsock, st);
}

static pj_bool_t bidir_on_data_read(pj_ssl_sock_t *ssock,
                                    void *data,
                                    pj_size_t size,
                                    pj_status_t status,
                                    pj_size_t *remainder)
{
    struct bidir_state *st = (struct bidir_state *)
                              pj_ssl_sock_get_user_data(ssock);

    PJ_UNUSED_ARG(data);

    if (remainder)
        *remainder = 0;

    if (size > 0) {
        st->recv += size;
        if (st->recv >= st->expected_recv) {
            st->recv_done = PJ_TRUE;
            /* If all pending sends have completed too, we're fully done */
            if (st->pending_cnt == st->sent_cb_cnt)
                st->done = PJ_TRUE;
        }
    }

    if (status != PJ_SUCCESS) {
        if (status == PJ_EEOF)
            st->done = PJ_TRUE;
        else
            st->err = status;
    }

    if (st->err != PJ_SUCCESS || st->done)
        return PJ_FALSE;

    return PJ_TRUE;
}

static pj_bool_t bidir_on_data_sent(pj_ssl_sock_t *ssock,
                                    pj_ioqueue_op_key_t *op_key,
                                    pj_ssize_t sent)
{
    struct bidir_state *st = (struct bidir_state *)
                              pj_ssl_sock_get_user_data(ssock);
    PJ_UNUSED_ARG(op_key);

    if (sent < 0) {
        st->err = (pj_status_t)-sent;
        return PJ_FALSE;
    }

    st->sent += sent;
    st->sent_cb_cnt++;

    /* Check if all pending sends completed while recv was already done */
    if (st->recv_done && st->pending_cnt == st->sent_cb_cnt)
        st->done = PJ_TRUE;

    return PJ_TRUE;
}

static int bidir_test_inner(int renego_at)
{
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_ssl_sock_t *ssock_serv = NULL;
    pj_ssl_sock_t *ssock_cli = NULL;
    pj_ssl_sock_param param;
    struct bidir_state state_serv;
    struct bidir_state state_cli;
    pj_sockaddr addr, listen_addr;

    pj_status_t status;
    int i;

    pool = pj_pool_create(mem, "ssl_bidir", 8192, 4096, NULL);

    pj_bzero(&state_serv, sizeof(state_serv));
    pj_bzero(&state_cli, sizeof(state_cli));

    status = pj_ioqueue_create(pool, 4, &ioqueue);
    if (status != PJ_SUCCESS) {
        app_perror("...bidir_test: ioqueue create", status);
        goto on_return;
    }

    status = pj_timer_heap_create(pool, 4, &timer);
    if (status != PJ_SUCCESS) {
        app_perror("...bidir_test: timer create", status);
        goto on_return;
    }

    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &bidir_on_accept_complete;
    param.cb.on_connect_complete = &bidir_on_connect_complete;
    param.cb.on_data_read = &bidir_on_data_read;
    param.cb.on_data_sent = &bidir_on_data_sent;
    param.ioqueue = ioqueue;
    param.timer_heap = timer;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.ciphers_num = 0;

    {
        pj_str_t tmp_st;
        pj_sockaddr_init(PJ_AF_INET, &addr,
                         pj_strset2(&tmp_st, "127.0.0.1"), 0);
    }

    /* Fill send data with unique patterns per side */
    for (i = 0; i < BIDIR_PKT_LEN; i++) {
        state_serv.send_data[i] = (char)(0xAA ^ (i & 0xFF));
        state_cli.send_data[i] = (char)(0xBB ^ (i & 0xFF));
    }

    /* SERVER */
    state_serv.pool = pool;
    state_serv.is_server = PJ_TRUE;
    state_serv.expected_recv = BIDIR_SEND_COUNT * BIDIR_PKT_LEN;
    param.user_data = &state_serv;
    param.require_client_cert = PJ_FALSE;

    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "bidir_test",
                                    &ssock_serv, &listen_addr);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* CLIENT */
    state_cli.pool = pool;
    state_cli.is_server = PJ_FALSE;
    state_cli.expected_recv = BIDIR_SEND_COUNT * BIDIR_PKT_LEN;
    state_cli.renego_at = renego_at;
    param.user_data = &state_cli;

    status = pj_ssl_sock_create(pool, &param, &ssock_cli);
    if (status != PJ_SUCCESS) {
        app_perror("...bidir_test: client create", status);
        goto on_return;
    }

    status = pj_ssl_sock_start_connect(ssock_cli, pool, &addr,
                                       &listen_addr,
                                       pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS) {
        bidir_on_connect_complete(ssock_cli, PJ_SUCCESS);
    } else if (status != PJ_EPENDING) {
        app_perror("...bidir_test: connect", status);
        goto on_return;
    }

    /* Poll until client done */
    {
        pj_timestamp t_start, t_now;
        pj_uint32_t elapsed;

        pj_get_timestamp(&t_start);
        while (!state_cli.err && !state_cli.done) {
            pj_time_val delay = {0, 100};
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);

            pj_get_timestamp(&t_now);
            elapsed = pj_elapsed_msec(&t_start, &t_now);
            if (elapsed > 30000) {
                PJ_LOG(1, ("", "...bidir_test TIMEOUT after 30s"));
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    if (state_cli.err) {
        status = state_cli.err;
        app_perror("...bidir_test client error", status);
        goto on_return;
    }

    PJ_LOG(3, ("", "...bidir_test: cli sent=%lu recv=%lu "
               "pending=%d sent_cb=%d",
               (unsigned long)state_cli.sent,
               (unsigned long)state_cli.recv,
               state_cli.pending_cnt,
               state_cli.sent_cb_cnt));

    if (state_cli.recv < state_cli.expected_recv) {
        PJ_LOG(1, ("", "...bidir_test: recv=%lu < expected=%lu",
                   (unsigned long)state_cli.recv,
                   (unsigned long)state_cli.expected_recv));
        status = PJ_EINVAL;
        goto on_return;
    }

    if (state_cli.pending_cnt != state_cli.sent_cb_cnt) {
        PJ_LOG(1, ("", "...bidir_test: cli pending=%d != sent_cb=%d",
                   state_cli.pending_cnt, state_cli.sent_cb_cnt));
        status = PJ_EBUG;
        goto on_return;
    }

    status = PJ_SUCCESS;

on_return:
    if (ssock_cli)
        pj_ssl_sock_close(ssock_cli);
    if (state_serv.accepted_ssock)
        pj_ssl_sock_close(state_serv.accepted_ssock);
    if (ssock_serv)
        pj_ssl_sock_close(ssock_serv);

    /* Poll to drain pending events after close */
    if (ioqueue) {
        pj_time_val delay = {0, 500};
        int n = 50;
        while (n-- > 0 && pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
    }

    if (timer)
        pj_timer_heap_destroy(timer);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);

    return (status == PJ_SUCCESS) ? 0 : -1;
}


/*
 * Multi-threaded send load test: multiple clients with worker threads.
 * This is the closest simulation to production (multiple SIP registrations
 * over TLS with worker threads polling ioqueue).
 */
#if PJ_HAS_THREADS

#define MT_WORKER_THREADS   3
#define MT_CLIENTS          3
#define MT_SEND_COUNT       100
#define MT_SEND_PKT_LEN    512

struct mt_state
{
    pj_pool_t          *pool;
    pj_lock_t          *lock;
    pj_ssl_sock_t     **accepted_arr;
    pj_pool_t         **accepted_pools;
    int                 accepted_cnt;
    pj_bool_t           is_server;
    pj_bool_t           echo;
    pj_status_t         err;
    pj_size_t           sent;
    pj_size_t           recv;
    pj_uint8_t          read_buf[8192];
    pj_bool_t           done;
    int                 pending_cnt;
    int                 sent_cb_cnt;
    int                 send_idx;
    pj_ioqueue_op_key_t op_keys[MT_SEND_COUNT];
    char                send_data[MT_SEND_PKT_LEN];
};

struct mt_test_ctx
{
    pj_ioqueue_t       *ioqueue;
    pj_timer_heap_t    *timer;
    pj_bool_t           quit_flag;
    pj_atomic_t        *clients_done;
};

static pj_bool_t mt_on_connect_complete(pj_ssl_sock_t *ssock,
                                        pj_status_t status)
{
    struct mt_state *st = (struct mt_state *)
                           pj_ssl_sock_get_user_data(ssock);
    void *read_buf[1];
    pj_ssize_t len;
    int i;

    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(ssock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    for (i = 0; i < MT_SEND_COUNT; i++) {
        len = MT_SEND_PKT_LEN;
        status = pj_ssl_sock_send(ssock, &st->op_keys[i],
                                  st->send_data, &len, 0);
        if (status == PJ_EPENDING) {
            st->pending_cnt++;
        } else if (status == PJ_SUCCESS) {
            st->sent += len;
        } else {
            st->err = status;
            return PJ_FALSE;
        }
        st->send_idx++;
    }

    return PJ_TRUE;
}

static pj_bool_t mt_on_accept_complete(pj_ssl_sock_t *ssock,
                                       pj_ssl_sock_t *newsock,
                                       const pj_sockaddr_t *src_addr,
                                       int src_addr_len,
                                       pj_status_t accept_status)
{
    struct mt_state *parent_st = (struct mt_state *)
                                 pj_ssl_sock_get_user_data(ssock);
    struct mt_state *st;
    pj_pool_t *pool;
    void *read_buf[1];
    pj_status_t status;
    int idx;

    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    if (accept_status != PJ_SUCCESS)
        return PJ_FALSE;

    /* Accept callbacks run concurrently on the worker threads */
    pj_lock_acquire(parent_st->lock);
    idx = parent_st->accepted_cnt < MT_CLIENTS ?
          parent_st->accepted_cnt++ : -1;
    pj_lock_release(parent_st->lock);
    if (idx < 0)
        return PJ_FALSE;

    /* Track accepted socket for cleanup */
    parent_st->accepted_arr[idx] = newsock;

    /* Each accepted socket gets its own pool, the test's pool is not
     * thread safe.
     */
    pool = pj_pool_create(mem, "ssl_mt_acc", sizeof(struct mt_state) + 1024,
                          1024, NULL);
    if (!pool)
        return PJ_FALSE;
    parent_st->accepted_pools[idx] = pool;

    st = (struct mt_state *)pj_pool_zalloc(pool, sizeof(struct mt_state));
    st->pool = pool;
    st->is_server = parent_st->is_server;
    st->echo = parent_st->echo;
    pj_ssl_sock_set_user_data(newsock, st);

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(newsock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    return PJ_TRUE;
}

static pj_bool_t mt_on_data_read(pj_ssl_sock_t *ssock,
                                 void *data,
                                 pj_size_t size,
                                 pj_status_t status,
                                 pj_size_t *remainder)
{
    struct mt_state *st = (struct mt_state *)
                           pj_ssl_sock_get_user_data(ssock);

    if (remainder)
        *remainder = 0;

    if (size > 0) {
        st->recv += size;

        /* Server echoes data back */
        if (st->echo) {
            pj_ssize_t sz = (pj_ssize_t)size;
            pj_status_t s;

            s = pj_ssl_sock_send(ssock, &st->op_keys[0], data, &sz, 0);
            if (s != PJ_SUCCESS && s != PJ_EPENDING)
                st->err = s;
        }

        /* Client: check completion */
        if (!st->is_server) {
            pj_size_t expected = (pj_size_t)MT_SEND_COUNT * MT_SEND_PKT_LEN;
            if (st->recv >= expected)
                st->done = PJ_TRUE;
        }
    }

    if (status != PJ_SUCCESS) {
        if (status == PJ_EEOF)
            st->done = PJ_TRUE;
        else
            st->err = status;
    }

    if (st->err != PJ_SUCCESS || st->done)
        return PJ_FALSE;

    return PJ_TRUE;
}

static pj_bool_t mt_on_data_sent(pj_ssl_sock_t *ssock,
                                 pj_ioqueue_op_key_t *op_key,
                                 pj_ssize_t sent)
{
    struct mt_state *st = (struct mt_state *)
                           pj_ssl_sock_get_user_data(ssock);
    PJ_UNUSED_ARG(op_key);

    if (sent < 0) {
        st->err = (pj_status_t)-sent;
        return PJ_FALSE;
    }

    st->sent += sent;
    st->sent_cb_cnt++;
    return PJ_TRUE;
}

static int mt_worker_proc(void *arg)
{
    struct mt_test_ctx *ctx = (struct mt_test_ctx *)arg;

    while (!ctx->quit_flag) {
        pj_time_val delay = {0, 20};
        pj_ioqueue_poll(ctx->ioqueue, &delay);
        pj_timer_heap_poll(ctx->timer, NULL);
    }

    return 0;
}

static int mt_send_load_test(void)
{
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_ssl_sock_t *ssock_serv = NULL;
    pj_ssl_sock_t *ssock_cli[MT_CLIENTS];
    pj_ssl_sock_t *ssock_accepted[MT_CLIENTS];
    pj_pool_t *accepted_pools[MT_CLIENTS];
    pj_thread_t *threads[MT_WORKER_THREADS];
    pj_ssl_sock_param param;
    struct mt_state state_serv;
    struct mt_state state_cli[MT_CLIENTS];
    struct mt_test_ctx ctx;
    pj_sockaddr addr, listen_addr;

    pj_status_t status;
    int i;

    pj_bzero(ssock_cli, sizeof(ssock_cli));
    pj_bzero(ssock_accepted, sizeof(ssock_accepted));
    pj_bzero(accepted_pools, sizeof(accepted_pools));
    pj_bzero(threads, sizeof(threads));
    pj_bzero(&ctx, sizeof(ctx));

    pool = pj_pool_create(mem, "ssl_mt", 32000, 4096, NULL);

    pj_bzero(&state_serv, sizeof(state_serv));
    pj_bzero(state_cli, sizeof(state_cli));

    status = pj_ioqueue_create(pool, 4 + MT_CLIENTS * 2, &ioqueue);
    if (status != PJ_SUCCESS) {
        app_perror("...mt_send_load_test: ioqueue create", status);
        goto on_return;
    }

    status = pj_timer_heap_create(pool, 4 + MT_CLIENTS * 2, &timer);
    if (status != PJ_SUCCESS) {
        app_perror("...mt_send_load_test: timer create", status);
        goto on_return;
    }

    ctx.ioqueue = ioqueue;
    ctx.timer = timer;
    ctx.quit_flag = PJ_FALSE;

    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &mt_on_accept_complete;
    param.cb.on_connect_complete = &mt_on_connect_complete;
    param.cb.on_data_read = &mt_on_data_read;
    param.cb.on_data_sent = &mt_on_data_sent;
    param.ioqueue = ioqueue;
    param.timer_heap = timer;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.ciphers_num = 0;

    {
        pj_str_t tmp_st;
        pj_sockaddr_init(PJ_AF_INET, &addr,
                         pj_strset2(&tmp_st, "127.0.0.1"), 0);
    }

    /* SERVER */
    state_serv.pool = pool;
    state_serv.echo = PJ_TRUE;
    state_serv.is_server = PJ_TRUE;
    state_serv.accepted_arr = ssock_accepted;
    state_serv.accepted_pools = accepted_pools;
    state_serv.accepted_cnt = 0;
    param.user_data = &state_serv;
    param.require_client_cert = PJ_FALSE;

    status = pj_lock_create_simple_mutex(pool, "ssl_mt", &state_serv.lock);
    if (status != PJ_SUCCESS) {
        app_perror("...mt_send_load_test: lock create", status);
        goto on_return;
    }

    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "mt_send_load_test",
                                    &ssock_serv, &listen_addr);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Start worker threads */
    for (i = 0; i < MT_WORKER_THREADS; i++) {
        status = pj_thread_create(pool, "ssl_mt_w", &mt_worker_proc,
                                  &ctx, 0, 0, &threads[i]);
        if (status != PJ_SUCCESS) {
            app_perror("...mt_send_load_test: thread create", status);
            goto on_return;
        }
    }

    /* Create and connect clients */
    for (i = 0; i < MT_CLIENTS; i++) {
        int k;

        /* The connect callback runs on a worker thread and allocates
         * from this pool.
         */
        state_cli[i].pool = pj_pool_create(mem, "ssl_mt_cli", 1024, 1024,
                                           NULL);
        if (!state_cli[i].pool) {
            status = PJ_ENOMEM;
            goto on_return;
        }
        state_cli[i].is_server = PJ_FALSE;
        for (k = 0; k < MT_SEND_PKT_LEN; k++)
            state_cli[i].send_data[k] = (char)((i + k) & 0xFF);

        param.user_data = &state_cli[i];

        status = pj_ssl_sock_create(pool, &param, &ssock_cli[i]);
        if (status != PJ_SUCCESS) {
            app_perror("...mt_send_load_test: client create", status);
            goto on_return;
        }

        status = pj_ssl_sock_start_connect(ssock_cli[i], pool, &addr,
                                           &listen_addr,
                                           pj_sockaddr_get_len(&addr));
        if (status == PJ_SUCCESS) {
            mt_on_connect_complete(ssock_cli[i], PJ_SUCCESS);
        } else if (status != PJ_EPENDING) {
            app_perror("...mt_send_load_test: connect", status);
            goto on_return;
        }
    }

    /* Main thread also polls */
    {
        pj_timestamp t_start, t_now;
        pj_uint32_t elapsed;
        int all_done;

        pj_get_timestamp(&t_start);
        for (;;) {
            pj_time_val delay = {0, 100};
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);

            all_done = PJ_TRUE;
            for (i = 0; i < MT_CLIENTS; i++) {
                if (!state_cli[i].done && !state_cli[i].err) {
                    all_done = PJ_FALSE;
                    break;
                }
            }
            if (all_done)
                break;

            pj_get_timestamp(&t_now);
            elapsed = pj_elapsed_msec(&t_start, &t_now);
            if (elapsed > 60000) {
                PJ_LOG(1, ("", "...mt_send_load_test TIMEOUT after 60s"));
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    /* Stop workers */
    ctx.quit_flag = PJ_TRUE;
    for (i = 0; i < MT_WORKER_THREADS; i++) {
        if (threads[i]) {
            pj_thread_join(threads[i]);
            pj_thread_destroy(threads[i]);
            threads[i] = NULL;
        }
    }

    /* Verify */
    for (i = 0; i < MT_CLIENTS; i++) {
        pj_size_t expected = (pj_size_t)MT_SEND_COUNT * MT_SEND_PKT_LEN;

        if (state_cli[i].err) {
            PJ_LOG(1, ("", "...mt_send_load_test: client %d error", i));
            status = state_cli[i].err;
            app_perror("...mt_send_load_test: client error", status);
            goto on_return;
        }

        PJ_LOG(3, ("", "...mt_send_load_test: cli[%d] sent=%lu recv=%lu "
                   "pending=%d sent_cb=%d",
                   i,
                   (unsigned long)state_cli[i].sent,
                   (unsigned long)state_cli[i].recv,
                   state_cli[i].pending_cnt,
                   state_cli[i].sent_cb_cnt));

        if (state_cli[i].pending_cnt != state_cli[i].sent_cb_cnt) {
            PJ_LOG(1, ("", "...mt_send_load_test: cli[%d] pending=%d "
                       "!= sent_cb=%d", i,
                       state_cli[i].pending_cnt,
                       state_cli[i].sent_cb_cnt));
            status = PJ_EBUG;
            goto on_return;
        }

        if (state_cli[i].sent < expected) {
            PJ_LOG(1, ("", "...mt_send_load_test: cli[%d] sent=%lu "
                       "< expected=%lu", i,
                       (unsigned long)state_cli[i].sent,
                       (unsigned long)expected));
            status = PJ_EBUG;
            goto on_return;
        }
    }

    status = PJ_SUCCESS;

on_return:
    ctx.quit_flag = PJ_TRUE;
    for (i = 0; i < MT_WORKER_THREADS; i++) {
        if (threads[i]) {
            pj_thread_join(threads[i]);
            pj_thread_destroy(threads[i]);
        }
    }

    for (i = 0; i < MT_CLIENTS; i++) {
        if (ssock_cli[i])
            pj_ssl_sock_close(ssock_cli[i]);
    }
    for (i = 0; i < state_serv.accepted_cnt; i++) {
        if (ssock_accepted[i])
            pj_ssl_sock_close(ssock_accepted[i]);
    }
    if (ssock_serv)
        pj_ssl_sock_close(ssock_serv);

    /* Poll to drain pending events after close */
    if (ioqueue) {
        pj_time_val delay = {0, 500};
        int n = 50;
        while (n-- > 0 && pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
    }

    if (timer)
        pj_timer_heap_destroy(timer);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    for (i = 0; i < MT_CLIENTS; i++) {
        if (accepted_pools[i])
            pj_pool_release(accepted_pools[i]);
        if (state_cli[i].pool)
            pj_pool_release(state_cli[i].pool);
    }
    if (state_serv.lock)
        pj_lock_destroy(state_serv.lock);
    if (pool)
        pj_pool_release(pool);

    return (status == PJ_SUCCESS) ? 0 : -1;
}

/*
 * Concurrent send test: multiple threads blast-send on the SAME SSL socket.
 * This simulates production SIP where worker threads share a TLS transport.
 * Detects out-of-order TLS records (causes connection reset) and data
 * corruption from interleaved ssl_write_buf access.
 */
#define CS_SENDER_THREADS   3
#define CS_SENDS_PER_THREAD 30
#define CS_PKT_LEN          512

struct cs_sender_arg
{
    pj_ssl_sock_t      *ssock;
    pj_ioqueue_op_key_t op_keys[CS_SENDS_PER_THREAD];
    char                send_data[CS_PKT_LEN];
    int                 send_cnt;
    int                 pending_cnt;
    int                 sent_cb_cnt;
    pj_size_t           sent;
    pj_status_t         err;
    pj_bool_t           done;
};

struct cs_state
{
    pj_pool_t          *pool;
    pj_ssl_sock_t      *accepted_ssock;
    pj_bool_t           is_server;
    pj_bool_t           echo;
    pj_status_t         err;
    pj_size_t           sent;
    pj_size_t           recv;
    pj_uint8_t          read_buf[8192];
    pj_bool_t           done;
    int                 pending_cnt;
    int                 sent_cb_cnt;
    int                 send_idx;
    int                 renego_at;
    pj_bool_t           renego_done;
    pj_ioqueue_op_key_t send_key;
    char                send_data[CS_PKT_LEN];
    pj_size_t           expected_recv;
};

static pj_bool_t cs_on_connect_complete(pj_ssl_sock_t *ssock,
                                        pj_status_t status)
{
    struct cs_state *st = (struct cs_state *)
                           pj_ssl_sock_get_user_data(ssock);
    void *read_buf[1];

    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(ssock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    /* Sends will happen from worker threads, not here */
    st->done = PJ_FALSE;
    return PJ_TRUE;
}

static pj_bool_t cs_on_accept_complete(pj_ssl_sock_t *ssock,
                                       pj_ssl_sock_t *newsock,
                                       const pj_sockaddr_t *src_addr,
                                       int src_addr_len,
                                       pj_status_t accept_status)
{
    struct cs_state *parent_st = (struct cs_state *)
                                  pj_ssl_sock_get_user_data(ssock);
    struct cs_state *st;
    void *read_buf[1];
    pj_status_t status;

    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    if (accept_status != PJ_SUCCESS)
        return PJ_FALSE;

    st = (struct cs_state *)pj_pool_zalloc(parent_st->pool,
                                           sizeof(struct cs_state));
    *st = *parent_st;
    pj_ssl_sock_set_user_data(newsock, st);
    parent_st->accepted_ssock = newsock;

    read_buf[0] = st->read_buf;
    status = pj_ssl_sock_start_read2(newsock, st->pool,
                                     sizeof(st->read_buf),
                                     (void **)read_buf, 0);
    if (status != PJ_SUCCESS) {
        st->err = status;
        return PJ_FALSE;
    }

    return PJ_TRUE;
}

static pj_bool_t cs_on_data_read(pj_ssl_sock_t *ssock,
                                 void *data,
                                 pj_size_t size,
                                 pj_status_t status,
                                 pj_size_t *remainder)
{
    struct cs_state *st = (struct cs_state *)
                           pj_ssl_sock_get_user_data(ssock);

    if (remainder)
        *remainder = 0;

    if (size > 0) {
        st->recv += size;

        /* Server echoes data back */
        if (st->echo) {
            pj_ssize_t sz = (pj_ssize_t)size;
            pj_status_t s;

            s = pj_ssl_sock_send(ssock, &st->send_key, data, &sz, 0);
            if (s != PJ_SUCCESS && s != PJ_EPENDING && s != PJ_EBUSY)
                st->err = s;
        }

        /* Client: check completion */
        if (!st->is_server && st->recv >= st->expected_recv)
            st->done = PJ_TRUE;
    }

    if (status != PJ_SUCCESS) {
        if (status == PJ_EEOF)
            st->done = PJ_TRUE;
        else
            st->err = status;
    }

    if (st->err != PJ_SUCCESS || st->done)
        return PJ_FALSE;

    return PJ_TRUE;
}

static pj_bool_t cs_on_data_sent(pj_ssl_sock_t *ssock,
                                 pj_ioqueue_op_key_t *op_key,
                                 pj_ssize_t sent)
{
    struct cs_state *st = (struct cs_state *)
                           pj_ssl_sock_get_user_data(ssock);
    PJ_UNUSED_ARG(op_key);

    if (sent < 0) {
        st->err = (pj_status_t)-sent;
        return PJ_FALSE;
    }

    st->sent += sent;
    st->sent_cb_cnt++;
    return PJ_TRUE;
}

static int cs_sender_proc(void *arg)
{
    struct cs_sender_arg *sa = (struct cs_sender_arg *)arg;
    int i;

    for (i = 0; i < CS_SENDS_PER_THREAD; i++) {
        pj_ssize_t len = CS_PKT_LEN;
        pj_status_t status;

        status = pj_ssl_sock_send(sa->ssock, &sa->op_keys[i],
                                  sa->send_data, &len, 0);
        if (status == PJ_EPENDING || status == PJ_EBUSY) {
            sa->pending_cnt++;
        } else if (status == PJ_SUCCESS) {
            sa->sent += len;
        } else {
            PJ_LOG(3, ("", "...cs_sender[%p] send %d err=%d",
                       arg, i, status));
            sa->err = status;
            break;
        }
        sa->send_cnt++;
    }
    sa->done = PJ_TRUE;
    return 0;
}

static int concurrent_send_test(void)
{
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioqueue = NULL;
    pj_timer_heap_t *timer = NULL;
    pj_ssl_sock_t *ssock_serv = NULL;
    pj_ssl_sock_t *ssock_cli = NULL;
    pj_ssl_sock_param param;
    struct cs_state state_serv;
    struct cs_state state_cli;
    struct cs_sender_arg senders[CS_SENDER_THREADS];
    pj_thread_t *sender_threads[CS_SENDER_THREADS];
    pj_thread_t *poll_thread = NULL;
    struct mt_test_ctx poll_ctx;
    pj_sockaddr addr, listen_addr;

    pj_status_t status;
    pj_size_t total_expected;
    int i;

    pool = pj_pool_create(mem, "ssl_cs", 32000, 4096, NULL);

    pj_bzero(&state_serv, sizeof(state_serv));
    pj_bzero(&state_cli, sizeof(state_cli));
    pj_bzero(senders, sizeof(senders));
    pj_bzero(sender_threads, sizeof(sender_threads));
    pj_bzero(&poll_ctx, sizeof(poll_ctx));

    status = pj_ioqueue_create(pool, 4, &ioqueue);
    if (status != PJ_SUCCESS) {
        app_perror("...concurrent_send_test: ioqueue create", status);
        goto on_return;
    }

    status = pj_timer_heap_create(pool, 4, &timer);
    if (status != PJ_SUCCESS) {
        app_perror("...concurrent_send_test: timer create", status);
        goto on_return;
    }

    pj_ssl_sock_param_default(&param);
    param.cb.on_accept_complete2 = &cs_on_accept_complete;
    param.cb.on_connect_complete = &cs_on_connect_complete;
    param.cb.on_data_read = &cs_on_data_read;
    param.cb.on_data_sent = &cs_on_data_sent;
    param.ioqueue = ioqueue;
    param.timer_heap = timer;
    param.proto = PJ_SSL_SOCK_PROTO_TLS1_2;
    param.ciphers_num = 0;

    {
        pj_str_t tmp_st;
        pj_sockaddr_init(PJ_AF_INET, &addr,
                         pj_strset2(&tmp_st, "127.0.0.1"), 0);
    }

    total_expected = (pj_size_t)CS_SENDER_THREADS * CS_SENDS_PER_THREAD *
                     CS_PKT_LEN;

    /* SERVER */
    state_serv.pool = pool;
    state_serv.echo = PJ_TRUE;
    state_serv.is_server = PJ_TRUE;
    param.user_data = &state_serv;
    param.require_client_cert = PJ_FALSE;

    listen_addr = addr;
    status = ssl_test_create_server(pool, &param, "concurrent_send_test",
                                    &ssock_serv, &listen_addr);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* CLIENT */
    state_cli.pool = pool;
    state_cli.is_server = PJ_FALSE;
    state_cli.expected_recv = total_expected;
    param.user_data = &state_cli;

    status = pj_ssl_sock_create(pool, &param, &ssock_cli);
    if (status != PJ_SUCCESS) {
        app_perror("...concurrent_send_test: client create", status);
        goto on_return;
    }

    status = pj_ssl_sock_start_connect(ssock_cli, pool, &addr,
                                       &listen_addr,
                                       pj_sockaddr_get_len(&addr));
    if (status == PJ_SUCCESS) {
        cs_on_connect_complete(ssock_cli, PJ_SUCCESS);
    } else if (status != PJ_EPENDING) {
        app_perror("...concurrent_send_test: connect", status);
        goto on_return;
    }

    /* Poll until both the connect and accept callbacks have run, as they
     * allocate from the pool, which the poll thread must not touch.
     */
    {
        pj_ssl_sock_info info;
        pj_timestamp t_start, t_now;

        pj_get_timestamp(&t_start);
        for (;;) {
            pj_time_val delay = {0, 100};
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);

            if (state_cli.err) {
                status = state_cli.err;
                app_perror("...concurrent_send_test: connect error",
                           status);
                goto on_return;
            }

            status = pj_ssl_sock_get_info(ssock_cli, &info);
            if (status == PJ_SUCCESS && info.established &&
                state_serv.accepted_ssock)
            {
                break;
            }

            pj_get_timestamp(&t_now);
            if (pj_elapsed_msec(&t_start, &t_now) > 10000) {
                PJ_LOG(1, ("", "...concurrent_send_test: "
                           "connect TIMEOUT"));
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    /* Start poll thread */
    poll_ctx.ioqueue = ioqueue;
    poll_ctx.timer = timer;
    poll_ctx.quit_flag = PJ_FALSE;
    status = pj_thread_create(pool, "cs_poll", &mt_worker_proc,
                              &poll_ctx, 0, 0, &poll_thread);
    if (status != PJ_SUCCESS) {
        app_perror("...concurrent_send_test: poll thread create", status);
        goto on_return;
    }

    /* Launch sender threads — all send on the SAME ssock_cli */
    for (i = 0; i < CS_SENDER_THREADS; i++) {
        int k;

        senders[i].ssock = ssock_cli;
        for (k = 0; k < CS_PKT_LEN; k++)
            senders[i].send_data[k] = (char)((i + k) & 0xFF);

        status = pj_thread_create(pool, "cs_send", &cs_sender_proc,
                                  &senders[i], 0, 0, &sender_threads[i]);
        if (status != PJ_SUCCESS) {
            app_perror("...concurrent_send_test: sender create", status);
            goto on_return;
        }
    }

    /* Wait for all senders to finish */
    for (i = 0; i < CS_SENDER_THREADS; i++) {
        if (sender_threads[i]) {
            pj_thread_join(sender_threads[i]);
            pj_thread_destroy(sender_threads[i]);
            sender_threads[i] = NULL;
        }
    }

    /* Poll until client receives all echoed data or error */
    {
        pj_timestamp t_start, t_now;

        pj_get_timestamp(&t_start);
        while (!state_cli.err && !state_cli.done) {
            pj_time_val delay = {0, 100};

            /* Main thread also polls */
            pj_ioqueue_poll(ioqueue, &delay);
            pj_timer_heap_poll(timer, NULL);

            pj_get_timestamp(&t_now);
            if (pj_elapsed_msec(&t_start, &t_now) > 30000) {
                PJ_LOG(1, ("", "...concurrent_send_test TIMEOUT "
                           "(recv=%lu expected=%lu err=%d)",
                           (unsigned long)state_cli.recv,
                           (unsigned long)total_expected,
                           (int)state_cli.err));
                status = PJ_ETIMEDOUT;
                goto on_return;
            }
        }
    }

    if (state_cli.err) {
        PJ_LOG(1, ("", "...concurrent_send_test: connection error=%d "
                   "(recv=%lu/%lu) — likely out-of-order TLS records",
                   (int)state_cli.err,
                   (unsigned long)state_cli.recv,
                   (unsigned long)total_expected));
        status = state_cli.err;
        goto on_return;
    }

    /* Verify */
    {
        int total_sends = 0;
        int total_pending = 0;
        pj_size_t total_sent = 0;

        for (i = 0; i < CS_SENDER_THREADS; i++) {
            total_sends += senders[i].send_cnt;
            total_pending += senders[i].pending_cnt;
            total_sent += senders[i].sent;
            if (senders[i].err) {
                PJ_LOG(1, ("", "...sender[%d] error=%d after %d sends",
                           i, senders[i].err, senders[i].send_cnt));
                status = senders[i].err;
                goto on_return;
            }
        }

        PJ_LOG(3, ("", "...concurrent_send_test: threads=%d "
                   "total_sends=%d pending=%d sent=%lu recv=%lu/%lu",
                   CS_SENDER_THREADS, total_sends, total_pending,
                   (unsigned long)total_sent,
                   (unsigned long)state_cli.recv,
                   (unsigned long)total_expected));
    }

    status = PJ_SUCCESS;

on_return:
    poll_ctx.quit_flag = PJ_TRUE;
    if (poll_thread) {
        pj_thread_join(poll_thread);
        pj_thread_destroy(poll_thread);
    }
    for (i = 0; i < CS_SENDER_THREADS; i++) {
        if (sender_threads[i]) {
            pj_thread_join(sender_threads[i]);
            pj_thread_destroy(sender_threads[i]);
        }
    }

    if (ssock_cli)
        pj_ssl_sock_close(ssock_cli);
    if (state_serv.accepted_ssock)
        pj_ssl_sock_close(state_serv.accepted_ssock);
    if (ssock_serv)
        pj_ssl_sock_close(ssock_serv);

    if (ioqueue) {
        pj_time_val delay = {0, 500};
        int n = 50;
        while (n-- > 0 && pj_ioqueue_poll(ioqueue, &delay) > 0)
            ;
    }

    if (timer)
        pj_timer_heap_destroy(timer);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (pool)
        pj_pool_release(pool);

    return (status == PJ_SUCCESS) ? 0 : -1;
}

#endif /* PJ_HAS_THREADS */


static int send_load_test(void) { return send_load_test_inner(0, PJ_FALSE); }
static int bidir_test(void)     { return bidir_test_inner(0); }

#define RUN_SUBTEST(name, call) \
    do { \
        PJ_LOG(3,("", ".." name)); \
        ret = call; \
        if (ret != 0) { \
            PJ_LOG(1,("", "FAILED: " name " (rc=%d)", ret)); \
            return ret; \
        } \
    } while (0)

int ssl_sock_stress_test(void)
{
    int ret;

    RUN_SUBTEST("send load test", send_load_test());
    RUN_SUBTEST("close under pending sends test", close_pending_test());
    RUN_SUBTEST("bidirectional simultaneous load test", bidir_test());

#if PJ_HAS_THREADS
    RUN_SUBTEST("multi-threaded send load test", mt_send_load_test());
    RUN_SUBTEST("concurrent send (same socket) test",
                concurrent_send_test());
#endif

#if HAS_CLIENT_RENEGO_TEST
    RUN_SUBTEST("send load + client renegotiation test",
                send_load_test_inner(SEND_LOAD_COUNT / 2, PJ_FALSE));
    RUN_SUBTEST("bidirectional + renegotiation test",
                bidir_test_inner(BIDIR_SEND_COUNT / 2));
    RUN_SUBTEST("destroy during renegotiation test",
                destroy_during_renego_test());
    RUN_SUBTEST("close in on_data_sent of delayed send, client renegotiation",
                close_in_delayed_sent_test(PJ_TRUE, PJ_FALSE, PJ_FALSE));
    RUN_SUBTEST("same, closed by the client",
                close_in_delayed_sent_test(PJ_FALSE, PJ_FALSE, PJ_FALSE));
    RUN_SUBTEST("same, with group lock",
                close_in_delayed_sent_test(PJ_TRUE, PJ_FALSE, PJ_TRUE));
    RUN_SUBTEST("close in on_data_sent of delayed send, server renegotiation",
                close_in_delayed_sent_test(PJ_FALSE, PJ_TRUE, PJ_FALSE));
    RUN_SUBTEST("same, with group lock",
                close_in_delayed_sent_test(PJ_FALSE, PJ_TRUE, PJ_TRUE));
#endif

#if HAS_RENEGO_TEST
    RUN_SUBTEST("send load + server renegotiation test",
                send_load_test_inner(SEND_LOAD_COUNT / 2, PJ_TRUE));
#endif

    return 0;
}

#else   /* INCLUDE_SSLSOCK_TEST */
int dummy_ssl_sock_stress_test;
#endif  /* INCLUDE_SSLSOCK_TEST */
