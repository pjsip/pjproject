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

#if INCLUDE_STUN_TEST

#include <pjlib.h>
#include <pjlib-util.h>

#define THIS_FILE   "stun.c"

#if defined(PJ_HAS_POLL_H) && PJ_HAS_POLL_H != 0 && PJ_HAS_THREADS
#   include <fcntl.h>
#   include <sys/resource.h>
#   include <sys/select.h>
#   include <unistd.h>
#   define HAS_HIGH_FD_TEST     1
#else
#   define HAS_HIGH_FD_TEST     0
#endif

static int decode_test(void)
{
    /* Invalid message type */

    /* Short message */

    /* Long, random message */

    /* Message length in header is shorter */

    /* Message length in header is longer */

    /* Invalid magic */

    /* Attribute length is not valid */

    /* Unknown mandatory attribute type should generate error */

    /* Unknown but non-mandatory should be okay */

    /* String/binary attribute length is larger than the message */

    /* Valid message with MESSAGE-INTEGRITY */

    /* Valid message with FINGERPRINT */

    /* Valid message with MESSAGE-INTEGRITY and FINGERPRINT */

    /* Another attribute not FINGERPRINT exists after MESSAGE-INTEGRITY */

    /* Another attribute exists after FINGERPRINT */

    return 0;
}

static int decode_verify(void)
{
    /* Decode all attribute types */
    return 0;
}

static int auth_test(void)
{
    /* REALM and USERNAME is present, but MESSAGE-INTEGRITY is not present.
     * For short term, must with reply 401 without REALM.
     * For long term, must reply with 401 with REALM.
     */

    /* USERNAME is not present, server must respond with 432 (Missing
     * Username).
     */

    /* If long term credential is wanted and REALM is not present, server 
     * must respond with 434 (Missing Realm) 
     */

    /* If REALM doesn't match, server must respond with 434 (Missing Realm)
     * too, containing REALM and NONCE attribute.
     */

    /* When long term authentication is wanted and NONCE is NOT present,
     * server must respond with 435 (Missing Nonce), containing REALM and
     * NONCE attribute.
     */

    /* Simulate 438 (Stale Nonce) */
    
    /* Simulate 436 (Unknown Username) */

    /* When server wants to use short term credential, but request has
     * REALM, reject with .... ???
     */

    /* Invalid HMAC */

    /* Valid static short term, without NONCE */

    /* Valid static short term, WITH NONCE */

    /* Valid static long term (with NONCE */

    /* Valid dynamic short term (without NONCE) */

    /* Valid dynamic short term (with NONCE) */

    /* Valid dynamic long term (with NONCE) */

    return 0;
}


#if HAS_HIGH_FD_TEST

/* A STUN server on loopback, answering Binding requests with the source
 * address of the request.
 */
struct stun_srv
{
    pj_sock_t   sock;
    pj_uint16_t port;
    pj_bool_t   quit;
};

static int stun_srv_thread(void *arg)
{
    struct stun_srv *srv = (struct stun_srv*)arg;

    while (!srv->quit) {
        pj_uint8_t pkt[128];
        pj_ssize_t len = sizeof(pkt);
        pj_sockaddr_in src;
        int srclen = sizeof(src);
        pjstun_msg_hdr *hdr = (pjstun_msg_hdr*)pkt;
        pjstun_mapped_addr_attr *attr = (pjstun_mapped_addr_attr*)(hdr+1);

        if (pj_sock_recvfrom(srv->sock, pkt, &len, 0, &src, &srclen) !=
                PJ_SUCCESS || len < (pj_ssize_t)sizeof(*hdr))
        {
            continue;
        }

        /* Keep the transaction ID */
        hdr->type = pj_htons(PJSTUN_BINDING_RESPONSE);
        hdr->length = pj_htons(sizeof(*attr));
        pj_bzero(attr, sizeof(*attr));
        attr->hdr.type = pj_htons(PJSTUN_ATTR_MAPPED_ADDR);
        attr->hdr.length = pj_htons(sizeof(*attr) - sizeof(attr->hdr));
        attr->family = 1;
        attr->port = src.sin_port;
        attr->addr = src.sin_addr.s_addr;

        len = sizeof(*hdr) + sizeof(*attr);
        pj_sock_sendto(srv->sock, pkt, &len, 0, &src, srclen);
    }
    return 0;
}

/* Query the mapped addresses of an RTP/RTCP like socket pair, numbered
 * min_fd or higher.
 */
static int query_at_fd(const struct stun_srv *srv, int min_fd)
{
    pj_str_t srv_ip = pj_str("127.0.0.1");
    pj_sock_t sock[2] = { PJ_INVALID_SOCKET, PJ_INVALID_SOCKET };
    pj_sockaddr_in mapped[2];
    pjstun_setting opt;
    pj_time_val t0, t1;
    unsigned i;
    int rc = 0;

    for (i=0; i<PJ_ARRAY_SIZE(sock); ++i) {
        pj_sockaddr_in addr;
        pj_sock_t s;
        int fd;

        PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &s),
                        NULL, { rc = -10; goto on_return; });
        fd = fcntl((int)s, F_DUPFD, min_fd);
        pj_sock_close(s);
        PJ_TEST_GTE(fd, min_fd, NULL, { rc = -20; goto on_return; });
        sock[i] = fd;

        pj_sockaddr_in_init(&addr, &srv_ip, 0);
        PJ_TEST_SUCCESS(pj_sock_bind(sock[i], &addr, sizeof(addr)), NULL,
                        { rc = -30; goto on_return; });
    }

    pj_bzero(&opt, sizeof(opt));
    opt.af = pj_AF_INET();
    opt.srv1 = opt.srv2 = srv_ip;
    opt.port1 = opt.port2 = srv->port;

    pj_gettickcount(&t0);
    PJ_TEST_SUCCESS(pjstun_get_mapped_addr2(mem, &opt, PJ_ARRAY_SIZE(sock),
                                            sock, mapped),
                    "STUN query failed", { rc = -40; goto on_return; });
    pj_gettickcount(&t1);
    PJ_TIME_VAL_SUB(t1, t0);
    PJ_LOG(3,(THIS_FILE, "  sockets %d and %d: mapped in %ld ms",
              (int)sock[0], (int)sock[1], PJ_TIME_VAL_MSEC(t1)));

    for (i=0; i<PJ_ARRAY_SIZE(sock); ++i) {
        pj_sockaddr_in addr;
        int len = sizeof(addr);

        PJ_TEST_SUCCESS(pj_sock_getsockname(sock[i], &addr, &len), NULL,
                        { rc = -50; goto on_return; });
        PJ_TEST_EQ(mapped[i].sin_port, addr.sin_port, NULL,
                   { rc = -60; goto on_return; });
        PJ_TEST_EQ(mapped[i].sin_addr.s_addr, addr.sin_addr.s_addr, NULL,
                   { rc = -70; goto on_return; });
    }

on_return:
    for (i=0; i<PJ_ARRAY_SIZE(sock); ++i) {
        if (sock[i] != PJ_INVALID_SOCKET)
            pj_sock_close(sock[i]);
    }
    return rc;
}

/* The query must also work with sockets that select() can't watch, i.e.
 * numbered FD_SETSIZE or higher.
 */
static int high_fd_test(void)
{
    const int high_fd = FD_SETSIZE + 16;
    const rlim_t need = FD_SETSIZE + 64;
    struct rlimit old_lim, lim;
    pj_bool_t lim_changed = PJ_FALSE;
    struct stun_srv srv;
    pj_sockaddr_in addr;
    pj_str_t srv_ip = pj_str("127.0.0.1");
    pj_thread_t *thread = NULL;
    pj_pool_t *pool = NULL;
    int len = sizeof(addr);
    int rc = 0;

    pj_bzero(&srv, sizeof(srv));
    srv.sock = PJ_INVALID_SOCKET;

    PJ_TEST_EQ(getrlimit(RLIMIT_NOFILE, &old_lim), 0, NULL, return -100);
    if (old_lim.rlim_cur != RLIM_INFINITY && old_lim.rlim_cur < need) {
        lim = old_lim;
        lim.rlim_cur = need;
        if (setrlimit(RLIMIT_NOFILE, &lim) != 0) {
            PJ_LOG(3,(THIS_FILE, "  can't open enough descriptors, high fd "
                      "test skipped"));
            return 0;
        }
        lim_changed = PJ_TRUE;
    }

    PJ_TEST_NOT_NULL(pool = pj_pool_create(mem, "stunsrv", 1000, 1000, NULL),
                     NULL, { rc = -110; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &srv.sock),
                    NULL, { rc = -120; goto on_return; });
    /* So the thread notices quit */
    {
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 100 * 1000;
        PJ_TEST_SUCCESS(pj_sock_setsockopt(srv.sock, SOL_SOCKET, SO_RCVTIMEO,
                                           &tv, sizeof(tv)),
                        NULL, { rc = -130; goto on_return; });
    }
    pj_sockaddr_in_init(&addr, &srv_ip, 0);
    PJ_TEST_SUCCESS(pj_sock_bind(srv.sock, &addr, sizeof(addr)), NULL,
                    { rc = -140; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_getsockname(srv.sock, &addr, &len), NULL,
                    { rc = -150; goto on_return; });
    srv.port = pj_ntohs(addr.sin_port);
    PJ_TEST_SUCCESS(pj_thread_create(pool, "stunsrv", &stun_srv_thread, &srv,
                                     0, 0, &thread),
                    NULL, { rc = -160; goto on_return; });

    /* A low number first, to tell a broken test from a broken client */
    rc = query_at_fd(&srv, 0);
    if (rc == 0)
        rc = query_at_fd(&srv, high_fd);

on_return:
    if (thread) {
        srv.quit = PJ_TRUE;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (srv.sock != PJ_INVALID_SOCKET)
        pj_sock_close(srv.sock);
    if (pool)
        pj_pool_release(pool);
    if (lim_changed)
        setrlimit(RLIMIT_NOFILE, &old_lim);
    return rc;
}

#endif  /* HAS_HIGH_FD_TEST */


#if PJ_HAS_THREADS

/* A STUN server on loopback, sending stray messages before each response */
struct stray_srv
{
    pj_sock_t   sock;
    pj_bool_t   quit;
};

static int stray_srv_thread(void *arg)
{
    struct stray_srv *srv = (struct stray_srv*)arg;

    while (!srv->quit) {
        struct {
            pjstun_msg_hdr          hdr;
            pjstun_mapped_addr_attr attr;
        } pkt;
        pj_fd_set_t rset;
        pj_time_val timeout = { 0, 100 };
        pj_sockaddr_in src;
        int srclen = sizeof(src);
        pj_ssize_t len = sizeof(pkt);

        PJ_FD_ZERO(&rset);
        PJ_FD_SET(srv->sock, &rset);
        if (pj_sock_select((int)srv->sock+1, &rset, NULL, NULL,
                           &timeout) < 1)
        {
            continue;
        }

        if (pj_sock_recvfrom(srv->sock, &pkt, &len, 0, &src, &srclen) !=
                PJ_SUCCESS || len < (pj_ssize_t)sizeof(pkt.hdr))
        {
            continue;
        }

        /* Stray request, with another transaction ID */
        pkt.hdr.type = pj_htons(PJSTUN_BINDING_REQUEST);
        pkt.hdr.length = 0;
        pkt.hdr.tsx[3] ^= 0xFFFFFFFF;
        len = sizeof(pkt.hdr);
        pj_sock_sendto(srv->sock, &pkt, &len, 0, &src, srclen);

        /* Stray response, with a wrong address */
        pkt.hdr.type = pj_htons(PJSTUN_BINDING_RESPONSE);
        pkt.hdr.length = pj_htons(sizeof(pkt.attr));
        pj_bzero(&pkt.attr, sizeof(pkt.attr));
        pkt.attr.hdr.type = pj_htons(PJSTUN_ATTR_MAPPED_ADDR);
        pkt.attr.hdr.length = pj_htons(sizeof(pkt.attr) -
                                       sizeof(pkt.attr.hdr));
        pkt.attr.family = 1;
        pkt.attr.port = pj_htons(1);
        pkt.attr.addr = pj_htonl(0x01020304);
        len = sizeof(pkt);
        pj_sock_sendto(srv->sock, &pkt, &len, 0, &src, srclen);

        /* The real response */
        pkt.hdr.tsx[3] ^= 0xFFFFFFFF;
        pkt.attr.port = src.sin_port;
        pkt.attr.addr = src.sin_addr.s_addr;
        len = sizeof(pkt);
        pj_sock_sendto(srv->sock, &pkt, &len, 0, &src, srclen);
    }
    return 0;
}

/* Messages with unknown transaction ID must not fail the query */
static int stray_msg_test(void)
{
    struct stray_srv srv;
    pj_str_t srv_ip = pj_str("127.0.0.1");
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_sockaddr_in addr, mapped;
    pjstun_setting opt;
    pj_thread_t *thread = NULL;
    pj_pool_t *pool;
    int len;
    int rc = 0;

    pj_bzero(&srv, sizeof(srv));
    srv.sock = PJ_INVALID_SOCKET;

    PJ_TEST_NOT_NULL(pool = pj_pool_create(mem, "stunstray", 1000, 1000,
                                           NULL),
                     NULL, return -10);

    pj_sockaddr_in_init(&addr, &srv_ip, 0);
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &srv.sock),
                    NULL, { rc = -20; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_bind(srv.sock, &addr, sizeof(addr)), NULL,
                    { rc = -30; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, { rc = -40; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_bind(sock, &addr, sizeof(addr)), NULL,
                    { rc = -50; goto on_return; });

    len = sizeof(addr);
    PJ_TEST_SUCCESS(pj_sock_getsockname(srv.sock, &addr, &len), NULL,
                    { rc = -60; goto on_return; });
    pj_bzero(&opt, sizeof(opt));
    opt.af = pj_AF_INET();
    opt.srv1 = opt.srv2 = srv_ip;
    opt.port1 = opt.port2 = pj_ntohs(addr.sin_port);

    PJ_TEST_SUCCESS(pj_thread_create(pool, "stunstray", &stray_srv_thread,
                                     &srv, 0, 0, &thread),
                    NULL, { rc = -70; goto on_return; });

    PJ_TEST_SUCCESS(pjstun_get_mapped_addr2(mem, &opt, 1, &sock, &mapped),
                    "stray STUN message not ignored",
                    { rc = -80; goto on_return; });

    len = sizeof(addr);
    PJ_TEST_SUCCESS(pj_sock_getsockname(sock, &addr, &len), NULL,
                    { rc = -90; goto on_return; });
    PJ_TEST_EQ(mapped.sin_port, addr.sin_port, NULL,
               { rc = -100; goto on_return; });
    PJ_TEST_EQ(mapped.sin_addr.s_addr, addr.sin_addr.s_addr, NULL,
               { rc = -110; goto on_return; });

on_return:
    if (thread) {
        srv.quit = PJ_TRUE;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (srv.sock != PJ_INVALID_SOCKET)
        pj_sock_close(srv.sock);
    pj_pool_release(pool);
    return rc;
}

#endif  /* PJ_HAS_THREADS */


int stun_test(void)
{
    int rc = 0;

    decode_verify();
    decode_test();
    auth_test();
#if PJ_HAS_THREADS
    rc = stray_msg_test();
#endif
#if HAS_HIGH_FD_TEST
    if (rc == 0)
        rc = high_fd_test();
#endif
    return rc;
}

#else
/* To prevent warning about "translation unit is empty"
 * when this test is disabled.
 */
int dummy_stun_test;
#endif  /* INCLUDE_STUN_TEST */

