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
#include <pjlib-util.h>

#if HAS_AI_PORT_TEST

#define THIS_FILE       "ai_port_test.c"
#define WS_GUID         "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"

/* Maximum number of 10 ms waits for anything that must happen */
#define MAX_WAIT        1000

/* The backends that can load the test certificate and key from files */
#define HAS_AI_PORT_TLS_TEST \
            (PJ_HAS_SSL_SOCK && \
             (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL || \
              PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_GNUTLS || \
              PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_MBEDTLS))

static struct ai_test_t
{
    pj_ioqueue_t        *ioqueue;
    pj_timer_heap_t     *timer_heap;
    pj_bool_t            destroy_in_cb;     /* Destroy port in on_event */
    pjmedia_ai_port     *connecting_port;
    volatile pj_bool_t   quit;
    volatile pj_bool_t   in_rx;             /* Backend is in on_rx_msg */
    volatile pj_bool_t   port_destroyed;    /* pjmedia_port_destroy() done */
    volatile pj_bool_t   early_destroy;     /* Backend destroyed while used */
    volatile unsigned    rx_cnt;
    volatile unsigned    event_cnt;
    volatile unsigned    destroy_cnt;
} g;


/* Backend operations */
static pj_status_t be_on_ws_connected(pjmedia_ai_backend *be, pj_websock *ws)
{
    PJ_UNUSED_ARG(be);
    PJ_UNUSED_ARG(ws);
    return PJ_SUCCESS;
}

static pj_status_t be_on_rx_msg(pjmedia_ai_backend *be, pj_pool_t *pool,
                                const void *data, pj_size_t len,
                                pj_int16_t *audio_out,
                                unsigned *sample_count,
                                pjmedia_ai_event *event,
                                const char **reply, pj_size_t *reply_len)
{
    unsigned i;

    PJ_UNUSED_ARG(be);
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(data);
    PJ_UNUSED_ARG(len);

    g.in_rx = PJ_TRUE;
    g.rx_cnt++;

    /* Let the main thread destroy the port while we are here */
    for (i = 0; !g.destroy_in_cb && !g.port_destroyed && i < MAX_WAIT; ++i)
        pj_thread_sleep(10);

    g.in_rx = PJ_FALSE;

    /* Do not touch anything if it has been released */
    if (g.early_destroy)
        return PJ_EUNKNOWN;

    *sample_count = 160;
    pj_bzero(audio_out, *sample_count * sizeof(pj_int16_t));
    event->type = PJMEDIA_AI_EVENT_RESPONSE_DONE;
    *reply = NULL;
    *reply_len = 0;
    return PJ_SUCCESS;
}

static pj_status_t be_destroy(pjmedia_ai_backend *be)
{
    PJ_UNUSED_ARG(be);
    if (g.in_rx)
        g.early_destroy = PJ_TRUE;
    g.destroy_cnt++;
    return PJ_SUCCESS;
}

static void on_event(pjmedia_ai_port *ai_port, const pjmedia_ai_event *event)
{
    if (event->type != PJMEDIA_AI_EVENT_RESPONSE_DONE)
        return;

    g.event_cnt++;
    if (g.destroy_in_cb && !g.port_destroyed) {
        g.port_destroyed = PJ_TRUE;
        pjmedia_port_destroy(pjmedia_ai_port_get_port(ai_port));
    }
}

static int worker_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);

    while (!g.quit) {
        pj_time_val delay = {0, 10};

        pj_ioqueue_poll(g.ioqueue, &delay);
        pj_timer_heap_poll(g.timer_heap, NULL);
    }
    return 0;
}

static pj_bool_t wait_readable(pj_sock_t sock)
{
    pj_time_val timeout = {MAX_WAIT / 100, 0};
    pj_fd_set_t rset;

    PJ_FD_ZERO(&rset);
    PJ_FD_SET(sock, &rset);
    return pj_sock_select((int)sock + 1, &rset, NULL, NULL, &timeout) == 1;
}

/* Accept the WebSocket client, then send two messages in one write */
static pj_status_t serve_client(pj_sock_t srv_sock, pj_sock_t *client_sock)
{
    static const char KEY_HDR[] = "Sec-WebSocket-Key: ";
    static const pj_uint8_t FRAMES[] = {0x81, 2, 'h', 'i', 0x81, 2, 'h', 'i'};
    char buf[1024];
    pj_ssize_t len = 0;
    char *key, *end;
    pj_sha1_context sha;
    pj_uint8_t hash[PJ_SHA1_DIGEST_SIZE];
    int b64_len;
    pj_status_t status;

    if (!wait_readable(srv_sock))
        return PJ_ETIMEDOUT;
    status = pj_sock_accept(srv_sock, client_sock, NULL, NULL);
    if (status != PJ_SUCCESS)
        return status;

    do {
        pj_ssize_t rx_len = sizeof(buf) - 1 - len;

        if (rx_len == 0)
            return PJ_ETOOBIG;
        if (!wait_readable(*client_sock))
            return PJ_ETIMEDOUT;
        status = pj_sock_recv(*client_sock, buf + len, &rx_len, 0);
        if (status != PJ_SUCCESS || rx_len <= 0)
            return status != PJ_SUCCESS ? status : PJ_EEOF;
        len += rx_len;
        buf[len] = '\0';
    } while (!pj_ansi_strstr(buf, "\r\n\r\n"));

    key = pj_ansi_strstr(buf, KEY_HDR);
    if (!key)
        return PJ_ENOTFOUND;
    key += sizeof(KEY_HDR) - 1;
    end = pj_ansi_strstr(key, "\r\n");

    pj_sha1_init(&sha);
    pj_sha1_update(&sha, (const pj_uint8_t*)key, end - key);
    pj_sha1_update(&sha, (const pj_uint8_t*)WS_GUID, sizeof(WS_GUID) - 1);
    pj_sha1_final(&sha, hash);

    len = pj_ansi_snprintf(buf, sizeof(buf),
                           "HTTP/1.1 101 Switching Protocols\r\n"
                           "Upgrade: websocket\r\n"
                           "Connection: Upgrade\r\n"
                           "Sec-WebSocket-Accept: ");
    b64_len = (int)(sizeof(buf) - len);
    status = pj_base64_encode(hash, sizeof(hash), buf + len, &b64_len);
    if (status != PJ_SUCCESS)
        return status;
    len += b64_len;
    pj_memcpy(buf + len, "\r\n\r\n", 4);
    len += 4;
    pj_memcpy(buf + len, FRAMES, sizeof(FRAMES));
    len += sizeof(FRAMES);

    return pj_sock_send(*client_sock, buf, &len, 0);
}

/* Destroy the port while a message is being processed, either from on_event()
 * or from another thread. The port resources must be released only after the
 * callback returns, and the second message must not be delivered.
 */
static int destroy_test(pj_bool_t destroy_in_cb)
{
    static const pjmedia_ai_backend_op be_op =
    {
        NULL, &be_on_ws_connected, NULL, &be_on_rx_msg, &be_destroy
    };
    pjmedia_ai_backend backend;
    pjmedia_ai_port_param prm;
    pjmedia_ai_port *aip;
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    pj_sock_t srv_sock = PJ_INVALID_SOCKET, client_sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    pj_str_t s;
    char url[64];
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  destroy port %s",
               destroy_in_cb ? "in on_event()" : "from another thread"));

    pj_bzero(&g, sizeof(g));
    g.destroy_in_cb = destroy_in_cb;

    pool = pj_pool_create(mem, "aiporttest", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -10);

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &g.ioqueue), NULL,
                    { rc = -20; goto on_return; });
    PJ_TEST_SUCCESS(pj_timer_heap_create(pool, 4, &g.timer_heap), NULL,
                    { rc = -30; goto on_return; });

    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                   &srv_sock),
                    NULL, { rc = -40; goto on_return; });
    pj_sockaddr_in_init(&addr, pj_cstr(&s, "127.0.0.1"), 0);
    PJ_TEST_SUCCESS(pj_sock_bind(srv_sock, &addr, sizeof(addr)), NULL,
                    { rc = -50; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_getsockname(srv_sock, &addr, &addr_len), NULL,
                    { rc = -60; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_listen(srv_sock, 1), NULL,
                    { rc = -70; goto on_return; });

    pj_bzero(&backend, sizeof(backend));
    backend.op = &be_op;
    backend.native_clock_rate = 8000;
    backend.native_channel_count = 1;
    backend.native_bits_per_sample = 16;

    pjmedia_ai_port_param_default(&prm);
    prm.ioqueue = g.ioqueue;
    prm.timer_heap = g.timer_heap;
    prm.cb.on_event = &on_event;
    prm.backend = &backend;
    PJ_TEST_SUCCESS(pjmedia_ai_port_create(pool, &prm, &aip), NULL,
                    { rc = -80; goto on_return; });

    PJ_TEST_SUCCESS(pj_thread_create(pool, "aiporttest", &worker_thread,
                                     NULL, 0, 0, &thread),
                    NULL, { rc = -90; goto on_destroy_port; });

    pj_ansi_snprintf(url, sizeof(url), "ws://127.0.0.1:%d/",
                     pj_sockaddr_in_get_port(&addr));
    PJ_TEST_SUCCESS(pjmedia_ai_port_connect(aip, pj_cstr(&s, url), NULL),
                    NULL, { rc = -100; goto on_destroy_port; });
    PJ_TEST_SUCCESS(serve_client(srv_sock, &client_sock), NULL,
                    { rc = -110; goto on_destroy_port; });

    for (i = 0; g.rx_cnt == 0 && i < MAX_WAIT; ++i)
        pj_thread_sleep(10);
    PJ_TEST_EQ(g.rx_cnt, 1U, NULL, { rc = -120; goto on_destroy_port; });

    if (!destroy_in_cb) {
        pjmedia_port_destroy(pjmedia_ai_port_get_port(aip));
        g.port_destroyed = PJ_TRUE;
    }

    for (i = 0; g.destroy_cnt == 0 && i < MAX_WAIT; ++i)
        pj_thread_sleep(10);

    g.quit = PJ_TRUE;
    pj_thread_join(thread);

    PJ_TEST_EQ(g.early_destroy, PJ_FALSE, "Released while in use",
               { rc = -130; goto on_return; });
    PJ_TEST_EQ(g.destroy_cnt, 1U, NULL, { rc = -140; goto on_return; });
    PJ_TEST_EQ(g.rx_cnt, 1U, "Message delivered after destroy",
               { rc = -150; goto on_return; });
    PJ_TEST_EQ(g.event_cnt, destroy_in_cb ? 1U : 0U, NULL,
               { rc = -160; goto on_return; });
    goto on_return;

on_destroy_port:
    /* Stop the worker first, so nothing else can destroy the port */
    g.quit = PJ_TRUE;
    if (thread)
        pj_thread_join(thread);
    if (!g.port_destroyed)
        pjmedia_port_destroy(pjmedia_ai_port_get_port(aip));

on_return:
    if (thread)
        pj_thread_destroy(thread);
    if (client_sock != PJ_INVALID_SOCKET)
        pj_sock_close(client_sock);
    if (srv_sock != PJ_INVALID_SOCKET)
        pj_sock_close(srv_sock);
    if (g.timer_heap)
        pj_timer_heap_destroy(g.timer_heap);
    if (g.ioqueue)
        pj_ioqueue_destroy(g.ioqueue);
    pj_pool_release(pool);
    return rc;
}

/* Destroy the port while it is connecting */
static pj_status_t be_prepare_connect(pjmedia_ai_backend *be, pj_pool_t *pool,
                                      const pj_str_t *auth_token,
                                      pj_websock_connect_param *cparam)
{
    PJ_UNUSED_ARG(be);
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(auth_token);
    PJ_UNUSED_ARG(cparam);

    pjmedia_port_destroy(pjmedia_ai_port_get_port(g.connecting_port));
    if (g.destroy_cnt)
        g.early_destroy = PJ_TRUE;
    return PJ_SUCCESS;
}

/* The port resources must be released only when the connect returns */
static int destroy_while_connecting_test(void)
{
    static const pjmedia_ai_backend_op be_op =
    {
        &be_prepare_connect, &be_on_ws_connected, NULL, &be_on_rx_msg,
        &be_destroy
    };
    pjmedia_ai_backend backend;
    pjmedia_ai_port_param prm;
    pj_pool_t *pool;
    pj_str_t url = pj_str("ws://127.0.0.1:9/");
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  destroy port while connecting"));

    pj_bzero(&g, sizeof(g));

    pool = pj_pool_create(mem, "aiporttest", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -10);

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 4, &g.ioqueue), NULL,
                    { rc = -20; goto on_return; });
    PJ_TEST_SUCCESS(pj_timer_heap_create(pool, 4, &g.timer_heap), NULL,
                    { rc = -30; goto on_return; });

    pj_bzero(&backend, sizeof(backend));
    backend.op = &be_op;
    backend.native_clock_rate = 8000;
    backend.native_channel_count = 1;
    backend.native_bits_per_sample = 16;

    pjmedia_ai_port_param_default(&prm);
    prm.ioqueue = g.ioqueue;
    prm.timer_heap = g.timer_heap;
    prm.cb.on_event = &on_event;
    prm.backend = &backend;
    PJ_TEST_SUCCESS(pjmedia_ai_port_create(pool, &prm, &g.connecting_port),
                    NULL, { rc = -40; goto on_return; });

    status = pjmedia_ai_port_connect(g.connecting_port, &url, NULL);

    PJ_TEST_EQ(g.early_destroy, PJ_FALSE, "Released while in use",
               { rc = -50; goto on_return; });
    PJ_TEST_EQ(status, PJ_ECANCELLED, NULL, { rc = -60; goto on_return; });
    PJ_TEST_EQ(g.destroy_cnt, 1U, NULL, { rc = -70; goto on_return; });

on_return:
    if (g.timer_heap)
        pj_timer_heap_destroy(g.timer_heap);
    if (g.ioqueue)
        pj_ioqueue_destroy(g.ioqueue);
    pj_pool_release(pool);
    return rc;
}

#if HAS_AI_PORT_TLS_TEST

/* The test certificate is for 127.0.0.1, found from pjmedia/build */
#define CERT_DIR        "../../pjlib/build/"
#define TEST_TOKEN      "test-token"

static struct ai_tls_test_t
{
    pj_pool_t           *pool;
    pj_ssl_sock_t       *acc_sock;
    char                 rx_buf[2048];
    pj_size_t            rx_len;
    volatile pj_bool_t   token_rx;
    volatile unsigned    disc_cnt;
} g_tls;

static pj_status_t tls_prepare_connect(pjmedia_ai_backend *be,
                                       pj_pool_t *pool,
                                       const pj_str_t *auth_token,
                                       pj_websock_connect_param *cparam)
{
    pj_size_t len = auth_token->slen + 8;
    char *val;

    PJ_UNUSED_ARG(be);

    val = (char*)pj_pool_alloc(pool, len);
    pj_ansi_snprintf(val, len, "Bearer %.*s",
                     (int)auth_token->slen, auth_token->ptr);
    return pj_http_headers_add_elmt2(&cparam->extra_hdr, "Authorization",
                                     val);
}

static void tls_on_event(pjmedia_ai_port *ai_port,
                         const pjmedia_ai_event *event)
{
    PJ_UNUSED_ARG(ai_port);
    if (event->type == PJMEDIA_AI_EVENT_DISCONNECTED)
        g_tls.disc_cnt++;
}

static pj_bool_t srv_on_data_read(pj_ssl_sock_t *ssock, void *data,
                                  pj_size_t size, pj_status_t status,
                                  pj_size_t *remainder)
{
    PJ_UNUSED_ARG(ssock);

    if (status == PJ_SUCCESS && size > 0) {
        size = PJ_MIN(size, sizeof(g_tls.rx_buf) - 1 - g_tls.rx_len);
        pj_memcpy(g_tls.rx_buf + g_tls.rx_len, data, size);
        g_tls.rx_len += size;
        g_tls.rx_buf[g_tls.rx_len] = '\0';
        if (pj_ansi_strstr(g_tls.rx_buf,
                           "Authorization: Bearer " TEST_TOKEN))
        {
            g_tls.token_rx = PJ_TRUE;
        }
    }
    if (remainder)
        *remainder = 0;
    return PJ_TRUE;
}

static pj_bool_t srv_on_accept_complete(pj_ssl_sock_t *ssock,
                                        pj_ssl_sock_t *newsock,
                                        const pj_sockaddr_t *src_addr,
                                        int src_addr_len,
                                        pj_status_t accept_status)
{
    pj_status_t status;

    PJ_UNUSED_ARG(ssock);
    PJ_UNUSED_ARG(src_addr);
    PJ_UNUSED_ARG(src_addr_len);

    /* pj_ssl_sock closes a socket whose handshake failed */
    if (accept_status != PJ_SUCCESS)
        return PJ_FALSE;

    g_tls.acc_sock = newsock;
    status = pj_ssl_sock_start_read(newsock, g_tls.pool, 1024, 0);
    if (status != PJ_SUCCESS)
        PJ_PERROR(1, (THIS_FILE, status, "pj_ssl_sock_start_read() error"));
    return PJ_TRUE;
}

/* By default the AI port must verify the server: with a server it cannot
 * verify, the connection fails before the request with the token is sent.
 * With the server's CA in ssl_cert, the token is sent.
 */
static int tls_verify_test(pj_bool_t with_ca)
{
    static const pjmedia_ai_backend_op be_op =
    {
        &tls_prepare_connect, &be_on_ws_connected, NULL, &be_on_rx_msg,
        &be_destroy
    };
    pj_str_t ca_file = pj_str(CERT_DIR "cacert.pem");
    pj_str_t cert_file = pj_str(CERT_DIR "cacert.pem");
    pj_str_t privkey_file = pj_str(CERT_DIR "privkey.pem");
    pj_str_t privkey_pass = pj_str("privkeypass");
    pj_str_t empty = {NULL, 0};
    pjmedia_ai_backend backend;
    pjmedia_ai_port_param prm;
    pjmedia_ai_port *aip = NULL;
    pj_ssl_sock_param sp;
    pj_ssl_sock_t *srv = NULL;
    pj_ssl_sock_info info;
    pj_ssl_cert_t *cert = NULL;
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    pj_sockaddr_in addr;
    pj_str_t s, tok;
    char url[64];
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  wss server %s",
               with_ca ? "trusted with ssl_cert" :
                         "not trusted, default settings"));

    pj_bzero(&g, sizeof(g));
    pj_bzero(&g_tls, sizeof(g_tls));

    pool = pj_pool_create(mem, "aitlstest", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -200);
    g_tls.pool = pool;

    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 8, &g.ioqueue), NULL,
                    { rc = -210; goto on_return; });
    PJ_TEST_SUCCESS(pj_timer_heap_create(pool, 8, &g.timer_heap), NULL,
                    { rc = -220; goto on_return; });

    PJ_TEST_SUCCESS(pj_ssl_cert_load_from_files(pool, &ca_file, &cert_file,
                                                &privkey_file, &privkey_pass,
                                                &cert),
                    NULL, { rc = -230; goto on_return; });
    pj_ssl_sock_param_default(&sp);
    sp.ioqueue = g.ioqueue;
    sp.timer_heap = g.timer_heap;
    sp.cb.on_accept_complete2 = &srv_on_accept_complete;
    sp.cb.on_data_read = &srv_on_data_read;
    PJ_TEST_SUCCESS(pj_ssl_sock_create(pool, &sp, &srv), NULL,
                    { rc = -240; goto on_return; });
    PJ_TEST_SUCCESS(pj_ssl_sock_set_certificate(srv, pool, cert), NULL,
                    { rc = -250; goto on_return; });
    pj_sockaddr_in_init(&addr, pj_cstr(&s, "127.0.0.1"), 0);
    PJ_TEST_SUCCESS(pj_ssl_sock_start_accept2(srv, pool, &addr,
                                              sizeof(addr), &sp),
                    NULL, { rc = -260; goto on_return; });
    PJ_TEST_SUCCESS(pj_ssl_sock_get_info(srv, &info), NULL,
                    { rc = -270; goto on_return; });

    pj_bzero(&backend, sizeof(backend));
    backend.op = &be_op;
    backend.native_clock_rate = 8000;
    backend.native_channel_count = 1;
    backend.native_bits_per_sample = 16;

    pjmedia_ai_port_param_default(&prm);
    prm.ioqueue = g.ioqueue;
    prm.timer_heap = g.timer_heap;
    prm.cb.on_event = &tls_on_event;
    prm.backend = &backend;
    if (with_ca) {
        PJ_TEST_SUCCESS(pj_ssl_cert_load_from_files(pool, &ca_file, &empty,
                                                    &empty, &empty,
                                                    &prm.ssl_cert),
                        NULL, { rc = -280; goto on_return; });
    }
    PJ_TEST_SUCCESS(pjmedia_ai_port_create(pool, &prm, &aip), NULL,
                    { rc = -290; goto on_return; });

    PJ_TEST_SUCCESS(pj_thread_create(pool, "aitlstest", &worker_thread,
                                     NULL, 0, 0, &thread),
                    NULL, { rc = -300; goto on_return; });

    pj_ansi_snprintf(url, sizeof(url), "wss://127.0.0.1:%d/",
                     pj_sockaddr_get_port(&info.local_addr));
    PJ_TEST_SUCCESS(pjmedia_ai_port_connect(aip, pj_cstr(&s, url),
                                            pj_cstr(&tok, TEST_TOKEN)),
                    NULL, { rc = -310; goto on_return; });

    for (i = 0; !g_tls.token_rx && g_tls.disc_cnt == 0 && i < MAX_WAIT; ++i)
        pj_thread_sleep(10);

    if (with_ca) {
        PJ_TEST_TRUE(g_tls.token_rx, "Token not sent to a trusted server",
                     { rc = -320; goto on_return; });
    } else {
        PJ_TEST_TRUE(!g_tls.token_rx, "Token sent to an untrusted server",
                     { rc = -330; goto on_return; });
        PJ_TEST_EQ(g_tls.disc_cnt, 1U, "Connect did not fail",
                   { rc = -340; goto on_return; });
    }

on_return:
    if (aip)
        pjmedia_port_destroy(pjmedia_ai_port_get_port(aip));
    for (i = 0; thread && g.destroy_cnt == 0 && i < MAX_WAIT; ++i)
        pj_thread_sleep(10);
    g.quit = PJ_TRUE;
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (g_tls.acc_sock)
        pj_ssl_sock_close(g_tls.acc_sock);
    if (srv)
        pj_ssl_sock_close(srv);

    /* Let the delayed close of a failed handshake run */
    for (i = 0; g.timer_heap && i < 150; ++i) {
        pj_time_val delay = {0, 10};

        pj_ioqueue_poll(g.ioqueue, &delay);
        pj_timer_heap_poll(g.timer_heap, NULL);
    }
    if (g.timer_heap)
        pj_timer_heap_destroy(g.timer_heap);
    if (g.ioqueue)
        pj_ioqueue_destroy(g.ioqueue);
    pj_pool_release(pool);
    return rc;
}

#endif  /* HAS_AI_PORT_TLS_TEST */

int ai_port_test(void)
{
    int rc;

    rc = destroy_test(PJ_FALSE);
    if (rc != 0)
        return rc;

    rc = destroy_test(PJ_TRUE);
    if (rc != 0)
        return rc - 1000;

    rc = destroy_while_connecting_test();
    if (rc != 0)
        return rc - 2000;

#if HAS_AI_PORT_TLS_TEST
    rc = tls_verify_test(PJ_FALSE);
    if (rc != 0)
        return rc - 3000;

    rc = tls_verify_test(PJ_TRUE);
    if (rc != 0)
        return rc - 4000;
#endif

    return 0;
}

#endif  /* HAS_AI_PORT_TEST */
