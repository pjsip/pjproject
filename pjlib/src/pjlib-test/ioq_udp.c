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


/**
 * \page page_pjlib_ioqueue_udp_test Test: I/O Queue (UDP)
 *
 * This file provides implementation to test the
 * functionality of the I/O queue when UDP socket is used.
 *
 *
 * This file is <b>pjlib-test/ioq_udp.c</b>
 *
 * \include pjlib-test/ioq_udp.c
 */


#if INCLUDE_UDP_IOQUEUE_TEST

#include <pjlib.h>

#include <pj/compat/socket.h>

#define THIS_FILE           "test_udp"
#define LOOP                2
///#define LOOP             2
#define BUF_MIN_SIZE        32
#define BUF_MAX_SIZE        2048
#define SOCK_INACTIVE_MIN   (1)
#define SOCK_INACTIVE_MAX   (PJ_IOQUEUE_MAX_HANDLES - 2)
#define POOL_SIZE           (2*BUF_MAX_SIZE + SOCK_INACTIVE_MAX*128 + 2048)

#undef TRACE_
#define TRACE_(msg)         PJ_LOG(3,(THIS_FILE,"....." msg))

#if 0
#  define TRACE__(args)     PJ_LOG(3,args)
#else
#  define TRACE__(args)
#endif


static pj_ssize_t            callback_read_size,
                             callback_write_size,
                             callback_accept_status,
                             callback_connect_status;
static pj_ioqueue_key_t     *callback_read_key,
                            *callback_write_key,
                            *callback_accept_key,
                            *callback_connect_key;
static pj_ioqueue_op_key_t  *callback_read_op,
                            *callback_write_op,
                            *callback_accept_op;

static void on_ioqueue_read(pj_ioqueue_key_t *key, 
                            pj_ioqueue_op_key_t *op_key,
                            pj_ssize_t bytes_read)
{
    callback_read_key = key;
    callback_read_op = op_key;
    callback_read_size = bytes_read;
    TRACE__((THIS_FILE, "     callback_read_key = %p, bytes=%d", 
             key, bytes_read));
}

static void on_ioqueue_write(pj_ioqueue_key_t *key, 
                             pj_ioqueue_op_key_t *op_key,
                             pj_ssize_t bytes_written)
{
    callback_write_key = key;
    callback_write_op = op_key;
    callback_write_size = bytes_written;
}

static void on_ioqueue_accept(pj_ioqueue_key_t *key, 
                              pj_ioqueue_op_key_t *op_key,
                              pj_sock_t sock, int status)
{
    PJ_UNUSED_ARG(sock);
    callback_accept_key = key;
    callback_accept_op = op_key;
    callback_accept_status = status;
}

static void on_ioqueue_connect(pj_ioqueue_key_t *key, int status)
{
    callback_connect_key = key;
    callback_connect_status = status;
}

static pj_ioqueue_callback test_cb = 
{
    &on_ioqueue_read,
    &on_ioqueue_write,
    &on_ioqueue_accept,
    &on_ioqueue_connect,
};

#if defined(PJ_WIN32) || defined(PJ_WIN64)
#  define S_ADDR S_un.S_addr
#else
#  define S_ADDR s_addr
#endif

/*
 * compliance_test()
 * To test that the basic IOQueue functionality works. It will just exchange
 * data between two sockets.
 */ 
static int compliance_test(const pj_ioqueue_cfg *cfg)
{
    pj_sock_t ssock=-1, csock=-1;
    pj_sockaddr_in addr, dst_addr;
    int addrlen;
    unsigned short port;
    pj_pool_t *pool = NULL;
    char *send_buf, *recv_buf;
    pj_ioqueue_t *ioque = NULL;
    pj_ioqueue_key_t *skey = NULL, *ckey = NULL;
    pj_ioqueue_op_key_t read_op, write_op;
    int bufsize = BUF_MIN_SIZE;
    pj_ssize_t bytes;
    int status = -1;
    pj_str_t temp;
    pj_bool_t send_pending, recv_pending;
    pj_status_t rc;
    pj_str_t ioque_name;
    pj_str_t ioqueue_type;

    pj_set_os_error(PJ_SUCCESS);

    // Create pool.
    pool = pj_pool_create(mem, NULL, POOL_SIZE, 4000, NULL);

    // Allocate buffers for send and receive.
    send_buf = (char*)pj_pool_alloc(pool, bufsize);
    recv_buf = (char*)pj_pool_alloc(pool, bufsize);

    // Allocate sockets for sending and receiving.
    TRACE_("creating sockets...");
    rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &ssock);
    if (rc==PJ_SUCCESS)
        rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &csock);
    else
        csock = PJ_INVALID_SOCKET;
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_sock_socket()", rc);
        status=-1; goto on_error;
    }

    // Bind server socket.
    TRACE_("bind socket...");
    pj_bzero(&addr, sizeof(addr));
    addr.sin_family = pj_AF_INET();
    if (pj_sock_bind(ssock, &addr, sizeof(addr))) {
        status=-10; goto on_error;
    }

    // Get address
    addrlen = sizeof(addr);
    PJ_TEST_SUCCESS(pj_sock_getsockname(ssock, &addr, &addrlen), NULL,
                    {status=-15; goto on_error;});
    port = pj_sockaddr_get_port(&addr);

    // Create I/O Queue.
    TRACE_("create ioqueue...");
    rc = pj_ioqueue_create2(pool, PJ_IOQUEUE_MAX_HANDLES, cfg, &ioque);
    if (rc != PJ_SUCCESS) {
        status=-20; goto on_error;
    }

    ioque_name = pj_str((char*)pj_ioqueue_name());
    if (pj_strncmp(&ioque_name, pj_cstr(&ioqueue_type, "epoll"), 5) == 0 ||
        pj_strncmp(&ioque_name, pj_cstr(&ioqueue_type, "kqueue"), 6) == 0 ||
        pj_strncmp(&ioque_name, pj_cstr(&ioqueue_type, "iocp"), 4) == 0) {
      if (pj_ioqueue_get_os_handle(ioque) == NULL) {
        PJ_LOG(1,(
          THIS_FILE,
          "...pj_ioqueue_os_handle() unexpectedly returned NULL"
        ));
        status=-21; goto on_error;
      }
    }

    // Register server and client socket.
    // We put this after inactivity socket, hopefully this can represent the
    // worst waiting time.
    TRACE_("registering first sockets...");
    rc = pj_ioqueue_register_sock(pool, ioque, ssock, NULL, 
                                  &test_cb, &skey);
    if (rc != PJ_SUCCESS) {
        app_perror("...error(10): ioqueue_register error", rc);
        status=-25; goto on_error;
    }
    TRACE_("registering second sockets...");
    rc = pj_ioqueue_register_sock( pool, ioque, csock, NULL, 
                                   &test_cb, &ckey);
    if (rc != PJ_SUCCESS) {
        app_perror("...error(11): ioqueue_register error", rc);
        status=-26; goto on_error;
    }

    // Randomize send_buf.
    pj_create_random_string(send_buf, bufsize);

    // Init operation keys.
    pj_ioqueue_op_key_init(&read_op, sizeof(read_op));
    pj_ioqueue_op_key_init(&write_op, sizeof(write_op));

    // Register reading from ioqueue.
    TRACE_("start recvfrom...");
    pj_bzero(&addr, sizeof(addr));
    addrlen = sizeof(addr);
    bytes = bufsize;
    rc = pj_ioqueue_recvfrom(skey, &read_op, recv_buf, &bytes, 0,
                             &addr, &addrlen);
    if (rc != PJ_SUCCESS && rc != PJ_EPENDING) {
        app_perror("...error: pj_ioqueue_recvfrom", rc);
        status=-28; goto on_error;
    } else if (rc == PJ_EPENDING) {
        recv_pending = 1;
        PJ_LOG(3, (THIS_FILE, 
                   "......ok: recvfrom returned pending"));
    } else {
        PJ_LOG(3, (THIS_FILE, 
                   "......error: recvfrom returned immediate ok!"));
        status=-29; goto on_error;
    }

    // Set destination address to send the packet.
    TRACE_("set destination address...");
    temp = pj_str("127.0.0.1");
    if ((rc=pj_sockaddr_in_init(&dst_addr, &temp, port)) != 0) {
        app_perror("...error: unable to resolve 127.0.0.1", rc);
        status=-290; goto on_error;
    }

    // Write must return the number of bytes.
    TRACE_("start sendto...");
    bytes = bufsize;
    rc = pj_ioqueue_sendto(ckey, &write_op, send_buf, &bytes, 0, &dst_addr, 
                           sizeof(dst_addr));
    if (rc != PJ_SUCCESS && rc != PJ_EPENDING) {
        app_perror("...error: pj_ioqueue_sendto", rc);
        status=-30; goto on_error;
    } else if (rc == PJ_EPENDING) {
        send_pending = 1;
        PJ_LOG(3, (THIS_FILE, 
                   "......ok: sendto returned pending"));
    } else {
        send_pending = 0;
        PJ_LOG(3, (THIS_FILE, 
                   "......ok: sendto returned immediate success"));
    }

    // reset callback variables.
    callback_read_size = callback_write_size = 0;
    callback_accept_status = callback_connect_status = -2;
    callback_read_key = callback_write_key = 
        callback_accept_key = callback_connect_key = NULL;
    callback_read_op = callback_write_op = NULL;

    // Poll if pending.
    while (send_pending || recv_pending) {
        int ret;
        pj_time_val timeout = { 5, 0 };

        TRACE_("poll...");
#ifdef PJ_SYMBIAN
        ret = pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
#else
        ret = pj_ioqueue_poll(ioque, &timeout);
#endif

        if (ret == 0) {
            PJ_LOG(1,(THIS_FILE, "...ERROR: timed out..."));
            status=-45; goto on_error;
        } else if (ret < 0) {
            app_perror("...ERROR in ioqueue_poll()", -ret);
            status=-50; goto on_error;
        }

        if (callback_read_key != NULL) {
            if (callback_read_size != bufsize) {
                status=-61; goto on_error;
            }
            if (callback_read_key != skey) {
                status=-65; goto on_error;
            }
            if (callback_read_op != &read_op) {
                status=-66; goto on_error;
            }

            if (pj_memcmp(send_buf, recv_buf, bufsize) != 0) {
                status=-67; goto on_error;
            }
            if (addrlen != sizeof(pj_sockaddr_in)) {
                status=-68; goto on_error;
            }
            if (addr.sin_family != pj_AF_INET()) {
                status=-69; goto on_error;
            }


            recv_pending = 0;
        } 

        if (callback_write_key != NULL) {
            if (callback_write_size != bufsize) {
                status=-73; goto on_error;
            }
            if (callback_write_key != ckey) {
                status=-75; goto on_error;
            }
            if (callback_write_op != &write_op) {
                status=-76; goto on_error;
            }

            send_pending = 0;
        }
    } 
    
    // Success
    status = 0;

on_error:
    if (skey)
        pj_ioqueue_unregister(skey);
    else if (ssock != -1)
        pj_sock_close(ssock);
    
    if (ckey)
        pj_ioqueue_unregister(ckey);
    else if (csock != -1)
        pj_sock_close(csock);
    
    if (ioque != NULL)
        pj_ioqueue_destroy(ioque);
    pj_pool_release(pool);
    return status;

}


static void on_read_complete(pj_ioqueue_key_t *key, 
                             pj_ioqueue_op_key_t *op_key, 
                             pj_ssize_t bytes_read)
{
    unsigned *p_packet_cnt = (unsigned*) pj_ioqueue_get_user_data(key);

    PJ_UNUSED_ARG(op_key);
    PJ_UNUSED_ARG(bytes_read);

    (*p_packet_cnt)++;
}

/*
 * unregister_test()
 * Check if callback is still called after socket has been unregistered or 
 * closed.
 */ 
static int unregister_test(const pj_ioqueue_cfg *cfg)
{
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue;
    pj_sock_t ssock;
    pj_sock_t rsock, rsock2;
    int i, addrlen;
    pj_sockaddr_in addr;
    pj_ioqueue_key_t *key, *key2;
    pj_ioqueue_op_key_t opkey;
    pj_ioqueue_callback cb;
    unsigned packet_cnt;
    char sendbuf[10], recvbuf[10];
    void *user_data2 = (void*)(long)2;
    pj_ssize_t bytes;
    pj_time_val timeout;
    pj_status_t status;

    pool = pj_pool_create(mem, "test", 4000, 4000, NULL);
    if (!pool) {
        app_perror("Unable to create pool", PJ_ENOMEM);
        return -100;
    }

    status = pj_ioqueue_create2(pool, 1, cfg, &ioqueue);
    if (status != PJ_SUCCESS) {
        app_perror("Error creating ioqueue", status);
        return -110;
    }

    /* Create sender socket */
    status = app_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, -1, &ssock);
    if (status != PJ_SUCCESS) {
        app_perror("Error initializing socket", status);
        return -120;
    }

    /* Create receiver socket. */
    status = app_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, -1, &rsock);
    if (status != PJ_SUCCESS) {
        app_perror("Error initializing socket", status);
        return -130;
    }

    /* Register rsock to ioqueue. */
    pj_bzero(&cb, sizeof(cb));
    cb.on_read_complete = &on_read_complete;
    packet_cnt = 0;
    status = pj_ioqueue_register_sock(pool, ioqueue, rsock, &packet_cnt,
                                      &cb, &key);
    if (status != PJ_SUCCESS) {
        app_perror("Error registering to ioqueue", status);
        return -140;
    }

    /* Init operation key. */
    pj_ioqueue_op_key_init(&opkey, sizeof(opkey));

    /* Start reading. */
    bytes = sizeof(recvbuf);
    status = pj_ioqueue_recv( key, &opkey, recvbuf, &bytes, 0);
    if (status != PJ_EPENDING) {
        app_perror("Expecting PJ_EPENDING, but got this", status);
        return -150;
    }

    /* Init destination address. */
    addrlen = sizeof(addr);
    status = pj_sock_getsockname(rsock, &addr, &addrlen);
    if (status != PJ_SUCCESS) {
        app_perror("getsockname error", status);
        return -160;
    }

    /* Override address with 127.0.0.1, since getsockname will return
     * zero in the address field.
     */
    addr.sin_addr = pj_inet_addr2("127.0.0.1");

    /* Init buffer to send */
    pj_ansi_strxcpy(sendbuf, "Hello0123", sizeof(sendbuf));

    /* Send one packet. */
    bytes = sizeof(sendbuf);
    status = pj_sock_sendto(ssock, sendbuf, &bytes, 0,
                            &addr, sizeof(addr));

    if (status != PJ_SUCCESS) {
        app_perror("sendto error", status);
        return -170;
    }

    /* Check if packet is received. */
    timeout.sec = 1; timeout.msec = 0;
#ifdef PJ_SYMBIAN
    pj_symbianos_poll(-1, 1000);
#else
    pj_ioqueue_poll(ioqueue, &timeout);
#endif

    if (packet_cnt != 1) {
        return -180;
    }

    /* Just to make sure things are settled.. */
    pj_thread_sleep(100);

    /* Start reading again. */
    bytes = sizeof(recvbuf);
    status = pj_ioqueue_recv( key, &opkey, recvbuf, &bytes, 0);
    if (status != PJ_EPENDING) {
        app_perror("Expecting PJ_EPENDING, but got this", status);
        return -190;
    }

    /* Reset packet counter */
    packet_cnt = 0;

    /* Send one packet. */
    bytes = sizeof(sendbuf);
    status = pj_sock_sendto(ssock, sendbuf, &bytes, 0,
                            &addr, sizeof(addr));

    if (status != PJ_SUCCESS) {
        app_perror("sendto error", status);
        return -200;
    }

    /* Now unregister and close socket. */
    status = pj_ioqueue_unregister(key);
    if (status != PJ_SUCCESS) {
        app_perror("pj_ioqueue_unregister error", status);
        return -201;
    }

    /* Poll ioqueue. */
    for (i=0; i<10; ++i) {
#ifdef PJ_SYMBIAN
        pj_symbianos_poll(-1, 100);
#else
        timeout.sec = 0; timeout.msec = 100;
        pj_ioqueue_poll(ioqueue, &timeout);
#endif
    }

    /* Must NOT receive any packets after socket is closed! */
    if (packet_cnt > 0) {
        PJ_LOG(3,(THIS_FILE, "....errror: not expecting to receive packet "
                             "after socket has been closed"));
        return -210;
    }

    /* Now unregister again, immediately and after PJ_IOQUEUE_KEY_FREE_DELAY.
     * It should return error, and most importantly, it must not crash.. */
    for (i=0; i<2; ++i) {
        status = pj_ioqueue_unregister(key);
        /*
         * as it turns out, double unregistration returns PJ_SUCCESS
        if (status == PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE,
                   "Expecting pj_ioqueue_unregister() error (i=%d)", i));
            return -220;
        }
        */
        pj_thread_sleep(PJ_IOQUEUE_KEY_FREE_DELAY + 100);
    }

    /*
     * Second stage of the test. Register another socket. Then unregister using
     * the previous key.
     */
    status = app_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, -1, &rsock2);
    if (status != PJ_SUCCESS) {
        app_perror("Error initializing socket (2)", status);
        return -330;
    }

    /* Register rsock to ioqueue. */
    status = pj_ioqueue_register_sock(pool, ioqueue, rsock2, user_data2,
                                      &cb, &key2);
    if (status != PJ_SUCCESS) {
        app_perror("Error registering to ioqueue (2)", status);
        return -340;
    }


    /* We shouldn't be able to unregister using the first key. Or should we?
     *
     * So basically we're simulating buggy application that is unregistering
     * an old key.
     *
     * With current ioqueue implementation, it will return success because
     * "key" is the same as "key2" (because ioueue's max_handles is 1 and due to
     * PJ_IOQUEUE_HAS_SAFE_UNREG in ioqueue). But what is the expected status
     * anyway? Should it return an error? Ideally, I think so. But since we
     * can't do that, I'm putting this as an INFO to remind us about this
     * behavior.
     */
    status = pj_ioqueue_unregister(key);
    if (status == PJ_SUCCESS) {
        PJ_LOG(3,(THIS_FILE, "....info: unregistering dead key was successful"));
    }

    /* Success */
    pj_sock_close(ssock);
    pj_ioqueue_destroy(ioqueue);

    pj_pool_release(pool);

    return 0;
}


/*
 * Testing with many handles.
 * This will just test registering PJ_IOQUEUE_MAX_HANDLES count
 * of sockets to the ioqueue.
 */
static int many_handles_test(const pj_ioqueue_cfg *cfg)
{
    enum { MAX = PJ_IOQUEUE_MAX_HANDLES };
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue;
    pj_sock_t *sock;
    pj_ioqueue_key_t **key;
    pj_status_t rc;
    int count, i; /* must be signed */

    PJ_LOG(3,(THIS_FILE,"...testing with so many handles"));

    pool = pj_pool_create(mem, NULL, 4000, 4000, NULL);
    if (!pool)
        return PJ_ENOMEM;

    key = (pj_ioqueue_key_t**) 
          pj_pool_alloc(pool, MAX*sizeof(pj_ioqueue_key_t*));
    sock = (pj_sock_t*) pj_pool_alloc(pool, MAX*sizeof(pj_sock_t));
    
    /* Create IOQueue */
    rc = pj_ioqueue_create2(pool, MAX, cfg, &ioqueue);
    if (rc != PJ_SUCCESS || ioqueue == NULL) {
        app_perror("...error in pj_ioqueue_create", rc);
        return -10;
    }

    /* Register as many sockets. */
    for (count=0; count<MAX; ++count) {
        sock[count] = PJ_INVALID_SOCKET;
        rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock[count]);
        if (rc != PJ_SUCCESS || sock[count] == PJ_INVALID_SOCKET) {
            PJ_LOG(3,(THIS_FILE, "....unable to create %d-th socket, rc=%d", 
                                 count, rc));
            break;
        }
        key[count] = NULL;
        rc = pj_ioqueue_register_sock(pool, ioqueue, sock[count],
                                      NULL, &test_cb, &key[count]);
        if (rc != PJ_SUCCESS || key[count] == NULL) {
            PJ_LOG(3,(THIS_FILE, "....unable to register %d-th socket, rc=%d", 
                                 count, rc));
            return -30;
        }
    }

    /* Test complete. */

    /* Now deregister and close all handles. */ 

    /* NOTE for RTEMS:
     *  It seems that the order of close(sock) is pretty important here.
     *  If we close the sockets with the same order as when they were created,
     *  RTEMS doesn't seem to reuse the sockets, thus next socket created
     *  will have descriptor higher than the last socket created.
     *  If we close the sockets in the reverse order, then the descriptor will
     *  get reused.
     *  This used to cause problem with select ioqueue, since the ioqueue
     *  always gives FD_SETSIZE for the first select() argument. This ioqueue
     *  behavior can be changed with setting PJ_SELECT_NEEDS_NFDS macro.
     */
    for (i=count-1; i>=0; --i) {
    ///for (i=0; i<count; ++i) {
        rc = pj_ioqueue_unregister(key[i]);
        if (rc != PJ_SUCCESS) {
            app_perror("...error in pj_ioqueue_unregister", rc);
        }
    }

    rc = pj_ioqueue_destroy(ioqueue);
    if (rc != PJ_SUCCESS) {
        app_perror("...error in pj_ioqueue_destroy", rc);
    }
    
    pj_pool_release(pool);

    PJ_LOG(3,(THIS_FILE,"....many_handles_test() ok"));

    return 0;
}

/*
 * Register and unregister more sockets than the ioqueue has handles, all with
 * the same long-lived group lock. The keys must be reusable while the group
 * lock is still alive.
 */
typedef struct shared_lock_data
{
    pj_ioqueue_op_key_t read_op;
    char                buf[16];
    unsigned            recv_cnt;
} shared_lock_data;

static void shared_lock_on_read(pj_ioqueue_key_t *key,
                                pj_ioqueue_op_key_t *op_key,
                                pj_ssize_t bytes_read)
{
    shared_lock_data *data = (shared_lock_data*)pj_ioqueue_get_user_data(key);

    PJ_UNUSED_ARG(op_key);
    if (bytes_read > 0)
        ++data->recv_cnt;
}

static int shared_grp_lock_test(const pj_ioqueue_cfg *cfg)
{
    enum { MAX_HANDLES = 2, LOOP_CNT = 3 * MAX_HANDLES,
           REF_CNT = 1 + LOOP_CNT,
           TIMEOUT_MSEC = PJ_IOQUEUE_KEY_FREE_DELAY + 10000 };
    const pj_time_val poll_delay = { 0, 10 };
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_grp_lock_t *grp_lock = NULL;
    pj_ioqueue_key_t *key = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET, send_sock = PJ_INVALID_SOCKET;
    pj_ioqueue_callback cb;
    pj_timestamp start, now;
    int i, rc = 0;

    PJ_LOG(3,(THIS_FILE, "...testing keys sharing a group lock"));

    pool = pj_pool_create(mem, "sharedlock", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -400);
    PJ_TEST_SUCCESS(pj_ioqueue_create2(pool, MAX_HANDLES, cfg, &ioqueue),
                    NULL, { rc = -410; goto on_return; });
    PJ_TEST_SUCCESS(pj_grp_lock_create(pool, NULL, &grp_lock),
                    NULL, { rc = -420; goto on_return; });
    /* Spare references, to report surplus releases instead of crashing */
    for (i = 0; i < REF_CNT; ++i)
        pj_grp_lock_add_ref(grp_lock);
    /* Zephyr drops packets that a socket sends to itself */
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &send_sock),
                    NULL, { rc = -425; goto on_return; });

    pj_bzero(&cb, sizeof(cb));
    cb.on_read_complete = &shared_lock_on_read;

    for (i = 0; i < LOOP_CNT; ++i) {
        shared_lock_data *data = PJ_POOL_ZALLOC_T(pool, shared_lock_data);
        pj_sockaddr_in addr;
        int addr_len = sizeof(addr);
        pj_ssize_t len;
        pj_status_t status;

        PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                       &sock),
                        NULL, { rc = -430; goto on_return; });
        PJ_TEST_SUCCESS(pj_sockaddr_in_init(&addr, &loopback, 0),
                        NULL, { rc = -431; goto on_return; });
        PJ_TEST_SUCCESS(pj_sock_bind(sock, &addr, sizeof(addr)),
                        NULL, { rc = -432; goto on_return; });
        PJ_TEST_SUCCESS(pj_sock_getsockname(sock, &addr, &addr_len),
                        NULL, { rc = -433; goto on_return; });

        /* All keys are waiting for PJ_IOQUEUE_KEY_FREE_DELAY, and some
         * backends assert when there is no free key.
         */
        if (i && i % MAX_HANDLES == 0) {
            pj_get_timestamp(&start);
            do {
                pj_ioqueue_poll(ioqueue, &poll_delay);
                pj_get_timestamp(&now);
            } while (pj_elapsed_msec(&start, &now) <
                     PJ_IOQUEUE_KEY_FREE_DELAY + 100);
        }

        /* The delay may start late, when a cancelled read is polled */
        pj_get_timestamp(&start);
        for (;;) {
            status = pj_ioqueue_register_sock2(pool, ioqueue, sock, grp_lock,
                                               data, &cb, &key);
            pj_get_timestamp(&now);
            if (status != PJ_ETOOMANY ||
                pj_elapsed_msec(&start, &now) > TIMEOUT_MSEC)
            {
                break;
            }
            pj_ioqueue_poll(ioqueue, &poll_delay);
        }
        if (status != PJ_SUCCESS) {
            key = NULL;
            PJ_PERROR(1,(THIS_FILE, status, "....registration %d failed", i));
            rc = -440;
            goto on_return;
        }

        /* The key must work */
        len = sizeof(data->buf);
        PJ_TEST_EQ(pj_ioqueue_recv(key, &data->read_op, data->buf, &len,
                                   PJ_IOQUEUE_ALWAYS_ASYNC),
                   PJ_EPENDING, NULL, { rc = -450; goto on_return; });
        len = 5;
        PJ_TEST_SUCCESS(pj_sock_sendto(send_sock, "hello", &len, 0, &addr,
                                       sizeof(addr)),
                        NULL, { rc = -451; goto on_return; });
        pj_get_timestamp(&start);
        do {
            pj_ioqueue_poll(ioqueue, &poll_delay);
            pj_get_timestamp(&now);
        } while (!data->recv_cnt &&
                 pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);
        PJ_TEST_EQ(data->recv_cnt, 1, NULL, { rc = -452; goto on_return; });

        /* Unregister with a pending read */
        len = sizeof(data->buf);
        PJ_TEST_EQ(pj_ioqueue_recv(key, &data->read_op, data->buf, &len,
                                   PJ_IOQUEUE_ALWAYS_ASYNC),
                   PJ_EPENDING, NULL, { rc = -460; goto on_return; });
        if (i % 2) {
            PJ_TEST_SUCCESS(pj_ioqueue_post_completion(key, &data->read_op,
                                                       1),
                            NULL, { rc = -461; goto on_return; });
            pj_get_timestamp(&start);
            do {
                pj_ioqueue_poll(ioqueue, &poll_delay);
                pj_get_timestamp(&now);
            } while (data->recv_cnt < 2 &&
                     pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);
            PJ_TEST_EQ(data->recv_cnt, 2, NULL,
                       { rc = -463; goto on_return; });
        }
        PJ_TEST_SUCCESS(pj_ioqueue_unregister(key), NULL,
                        { rc = -462; goto on_return; });
        key = NULL;
        sock = PJ_INVALID_SOCKET;
    }

    /* The keys must not hold the group lock */
    pj_get_timestamp(&start);
    do {
        pj_ioqueue_poll(ioqueue, &poll_delay);
        pj_get_timestamp(&now);
    } while (pj_grp_lock_get_ref(grp_lock) != REF_CNT &&
             pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);
    PJ_TEST_EQ(pj_grp_lock_get_ref(grp_lock), REF_CNT, NULL, rc = -470);

on_return:
    if (key)
        pj_ioqueue_unregister(key);
    else if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (send_sock != PJ_INVALID_SOCKET)
        pj_sock_close(send_sock);
    /* The group lock may outlive the ioqueue */
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    if (grp_lock) {
        for (i = 0; i < REF_CNT; ++i) {
            if (pj_grp_lock_dec_ref(grp_lock) == PJ_EGONE)
                break;
        }
    }
    pj_pool_release(pool);
    return rc;
}

/*
 * A posted completion replaces the pending operation: its callback is called
 * once with the posted status, and the operation must not take the next
 * packet or write to its buffer.
 */
typedef struct post_completion_data
{
    unsigned    cnt;
    pj_ssize_t  bytes_read;
} post_completion_data;

static void post_completion_on_read(pj_ioqueue_key_t *key,
                                    pj_ioqueue_op_key_t *op_key,
                                    pj_ssize_t bytes_read)
{
    post_completion_data *data =
                        (post_completion_data*)pj_ioqueue_get_user_data(key);

    PJ_UNUSED_ARG(op_key);
    ++data->cnt;
    data->bytes_read = bytes_read;
}

/* Poll until the callback has been called cnt times, and a bit longer to see
 * whether it is called too often.
 */
static void post_completion_poll(pj_ioqueue_t *ioqueue,
                                 const post_completion_data *data,
                                 unsigned cnt)
{
    enum { TIMEOUT_MSEC = 5000, LINGER_MSEC = 100 };
    const pj_time_val delay = { 0, 10 };
    pj_timestamp start, now;

    pj_get_timestamp(&start);
    do {
        pj_ioqueue_poll(ioqueue, &delay);
        pj_get_timestamp(&now);
    } while (data->cnt < cnt &&
             pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);

    start = now;
    do {
        pj_ioqueue_poll(ioqueue, &delay);
        pj_get_timestamp(&now);
    } while (pj_elapsed_msec(&start, &now) < LINGER_MSEC);
}

static int post_completion_test(const pj_ioqueue_cfg *cfg)
{
    enum { LOOP_CNT = 3 };
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_ioqueue_key_t *key = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET, send_sock = PJ_INVALID_SOCKET;
    pj_ioqueue_callback cb;
    pj_ioqueue_op_key_t op_key;
    post_completion_data data;
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    char old_buf[16], new_buf[16];
    pj_ssize_t len;
    int i, rc = 0;

    PJ_LOG(3,(THIS_FILE, "...testing posted completion"));

    pool = pj_pool_create(mem, "postcomp", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -500);
    PJ_TEST_SUCCESS(pj_ioqueue_create2(pool, 2, cfg, &ioqueue),
                    NULL, { rc = -510; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, { rc = -520; goto on_return; });
    PJ_TEST_SUCCESS(pj_sockaddr_in_init(&addr, &loopback, 0),
                    NULL, { rc = -521; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_bind(sock, &addr, sizeof(addr)),
                    NULL, { rc = -522; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_getsockname(sock, &addr, &addr_len),
                    NULL, { rc = -523; goto on_return; });
    /* Zephyr drops packets that a socket sends to itself */
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &send_sock),
                    NULL, { rc = -524; goto on_return; });

    pj_bzero(&cb, sizeof(cb));
    cb.on_read_complete = &post_completion_on_read;
    PJ_TEST_SUCCESS(pj_ioqueue_register_sock(pool, ioqueue, sock, &data, &cb,
                                             &key),
                    NULL, { rc = -530; goto on_return; });
    pj_ioqueue_op_key_init(&op_key, sizeof(op_key));

    for (i = 0; i < LOOP_CNT; ++i) {
        pj_bzero(&data, sizeof(data));
        pj_bzero(old_buf, sizeof(old_buf));
        pj_bzero(new_buf, sizeof(new_buf));

        len = sizeof(old_buf);
        PJ_TEST_EQ(pj_ioqueue_recv(key, &op_key, old_buf, &len,
                                   PJ_IOQUEUE_ALWAYS_ASYNC),
                   PJ_EPENDING, NULL, { rc = -550; goto on_return; });
        PJ_TEST_SUCCESS(pj_ioqueue_post_completion(key, &op_key,
                                                   -PJ_ECANCELLED),
                        NULL, { rc = -551; goto on_return; });

        /* The op key can be used again at once */
        len = sizeof(new_buf);
        PJ_TEST_EQ(pj_ioqueue_recv(key, &op_key, new_buf, &len,
                                   PJ_IOQUEUE_ALWAYS_ASYNC),
                   PJ_EPENDING, NULL, { rc = -560; goto on_return; });

        post_completion_poll(ioqueue, &data, 1);
        PJ_TEST_EQ(data.cnt, 1, NULL,
                   { rc = -570; goto on_return; });
        PJ_TEST_EQ(data.bytes_read, -PJ_ECANCELLED, NULL,
                   { rc = -571; goto on_return; });

        len = 5;
        PJ_TEST_SUCCESS(pj_sock_sendto(send_sock, "hello", &len, 0, &addr,
                                       sizeof(addr)),
                        NULL, { rc = -580; goto on_return; });
        post_completion_poll(ioqueue, &data, 2);
        PJ_TEST_EQ(data.cnt, 2, NULL,
                   { rc = -581; goto on_return; });
        PJ_TEST_EQ(data.bytes_read, 5, NULL,
                   { rc = -582; goto on_return; });
        PJ_TEST_EQ(old_buf[0], 0, NULL, { rc = -583; goto on_return; });
        PJ_TEST_EQ(pj_memcmp(new_buf, "hello", 5), 0, NULL,
                   { rc = -584; goto on_return; });

        /* The completed op is not pending any more */
        PJ_TEST_EQ(pj_ioqueue_post_completion(key, &op_key, -PJ_ECANCELLED),
                   PJ_EINVALIDOP, NULL, { rc = -590; goto on_return; });
    }

on_return:
    if (key)
        pj_ioqueue_unregister(key);
    else if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (send_sock != PJ_INVALID_SOCKET)
        pj_sock_close(send_sock);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return rc;
}

/*
 * A posted completion must release the operation when the key has no callback
 * for it. Otherwise the key can not be used again after unregistering it.
 */
static int post_no_callback_test(const pj_ioqueue_cfg *cfg)
{
    enum { LOOP_CNT = 2, TIMEOUT_MSEC = PJ_IOQUEUE_KEY_FREE_DELAY + 5000 };
    const pj_time_val poll_delay = { 0, 10 };
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_ioqueue_callback cb;
    int i, rc = 0;

    PJ_LOG(3,(THIS_FILE, "...testing posted completion without callback"));

    pool = pj_pool_create(mem, "postnocb", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -660);
    PJ_TEST_SUCCESS(pj_ioqueue_create2(pool, 1, cfg, &ioqueue),
                    NULL, { rc = -661; goto on_return; });
    pj_bzero(&cb, sizeof(cb));

    for (i = 0; i < LOOP_CNT && rc == 0; ++i) {
        pj_sock_t sock;
        pj_ioqueue_key_t *key;
        pj_ioqueue_op_key_t op_key;
        pj_timestamp start, now;
        pj_status_t status;
        char buf[16];
        pj_ssize_t len = sizeof(buf);

        PJ_TEST_SUCCESS(app_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, 0,
                                   &sock),
                        NULL, { rc = -662; goto on_return; });

        /* The only key is waiting for PJ_IOQUEUE_KEY_FREE_DELAY, and some
         * backends assert when there is no free key.
         */
        if (i) {
            pj_get_timestamp(&start);
            do {
                pj_ioqueue_poll(ioqueue, &poll_delay);
                pj_get_timestamp(&now);
            } while (pj_elapsed_msec(&start, &now) <
                     PJ_IOQUEUE_KEY_FREE_DELAY + 100);
        }

        /* The delay may start late, when a cancelled read is polled */
        pj_get_timestamp(&start);
        do {
            status = pj_ioqueue_register_sock(pool, ioqueue, sock, NULL, &cb,
                                              &key);
            if (status != PJ_ETOOMANY)
                break;
            pj_ioqueue_poll(ioqueue, &poll_delay);
            pj_get_timestamp(&now);
        } while (pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);
        if (status != PJ_SUCCESS)
            pj_sock_close(sock);
        PJ_TEST_SUCCESS(status, "key is not released",
                        { rc = -663; goto on_return; });

        /* The IOCP ioqueue does not take this from the configuration */
        PJ_TEST_SUCCESS(pj_ioqueue_set_concurrency(key,
                                                   cfg->default_concurrency),
                        NULL, rc = -666);

        pj_ioqueue_op_key_init(&op_key, sizeof(op_key));
        PJ_TEST_EQ(pj_ioqueue_recv(key, &op_key, buf, &len,
                                   PJ_IOQUEUE_ALWAYS_ASYNC),
                   PJ_EPENDING, NULL, rc = -664);
        if (rc == 0) {
            PJ_TEST_SUCCESS(pj_ioqueue_post_completion(key, &op_key,
                                                       -PJ_ECANCELLED),
                            NULL, rc = -665);
        }
        pj_ioqueue_unregister(key);
    }

on_return:
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return rc;
}

#if PJ_HAS_THREADS
/*
 * Posted completions with the IOCP ioqueue, where the system completes the
 * operations, while packets arrive and other callbacks are running.
 */
enum { POST_RACE_PKT_SIZE = 60000 };

typedef struct post_race_data
{
    pj_ioqueue_t        *ioqueue;
    pj_ioqueue_key_t    *key;
    pj_ioqueue_op_key_t  op_key[2];
    pj_sockaddr_in       addr;
    pj_sock_t            send_sock;
    char                *send_buf;
    volatile char       *recv_end;      /* Last byte of the read buffer */
    volatile pj_bool_t   quit;
    volatile unsigned    send_cnt, sent_cnt;

    /* Set by the callback */
    volatile unsigned    cnt;
    volatile pj_bool_t   in_callback, overlapped;
    volatile pj_ssize_t  last_status;
    char                 end_byte;
    pj_bool_t            do_sleep, do_post;
    pj_status_t          post_status;
    unsigned             post_cnt;
} post_race_data;

static void post_race_on_read(pj_ioqueue_key_t *key,
                              pj_ioqueue_op_key_t *op_key,
                              pj_ssize_t bytes_read)
{
    post_race_data *data = (post_race_data*)pj_ioqueue_get_user_data(key);

    if (data->recv_end)
        data->end_byte = *data->recv_end;
    if (data->in_callback)
        data->overlapped = PJ_TRUE;
    data->last_status = bytes_read;
    ++data->cnt;

    if (bytes_read < 0)
        return;

    if (data->do_sleep) {
        data->in_callback = PJ_TRUE;
        pj_thread_sleep(200);
        data->in_callback = PJ_FALSE;
    }
    if (data->do_post) {
        pj_ioqueue_op_key_t *other = &data->op_key[op_key == data->op_key];

        data->post_status = pj_ioqueue_post_completion(key, other,
                                                       -PJ_ECANCELLED);
        data->post_cnt = data->cnt;
    }
}

static void post_race_spin(unsigned usec)
{
    pj_timestamp start, now;

    pj_get_timestamp(&start);
    do {
        pj_get_timestamp(&now);
    } while (pj_elapsed_usec(&start, &now) < usec);
}

static int post_race_send_thread(void *arg)
{
    post_race_data *data = (post_race_data*)arg;

    while (!data->quit) {
        pj_ssize_t len = POST_RACE_PKT_SIZE;

        if (data->sent_cnt == data->send_cnt)
            continue;

        pj_sock_sendto(data->send_sock, data->send_buf, &len, 0, &data->addr,
                       sizeof(data->addr));
        ++data->sent_cnt;
    }
    return 0;
}

static int post_race_poll_thread(void *arg)
{
    post_race_data *data = (post_race_data*)arg;

    while (!data->quit) {
        const pj_time_val delay = { 0, 10 };
        pj_ioqueue_poll(data->ioqueue, &delay);
    }
    return 0;
}

static pj_status_t post_race_create_key(pj_pool_t *pool, post_race_data *data)
{
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_ioqueue_callback cb;
    pj_sock_t sock;
    int addr_len = sizeof(data->addr);
    pj_status_t status;

    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock);
    if (status != PJ_SUCCESS)
        return status;

    pj_sockaddr_in_init(&data->addr, &loopback, 0);
    status = pj_sock_bind(sock, &data->addr, sizeof(data->addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(sock, &data->addr, &addr_len);
    if (status == PJ_SUCCESS) {
        pj_bzero(&cb, sizeof(cb));
        cb.on_read_complete = &post_race_on_read;
        status = pj_ioqueue_register_sock(pool, data->ioqueue, sock, data,
                                          &cb, &data->key);
    }
    if (status != PJ_SUCCESS)
        pj_sock_close(sock);
    return status;
}

static int post_completion_race_test(const pj_ioqueue_cfg *cfg)
{
    enum { RACE_MSEC = 1000, WAIT_MSEC = 5000 };
    pj_pool_t *pool;
    post_race_data *data, *other;
    pj_thread_t *thread = NULL;
    pj_timestamp start, now;
    pj_time_val zero = { 0, 0 };
    char *buf, small_buf[2][16];
    pj_ssize_t len;
    unsigned i, late_cnt = 0;
    int sndbuf = 1024 * 1024, rc = 0;

    if (pj_ansi_strcmp(pj_ioqueue_name(), "iocp"))
        return 0;

    PJ_LOG(3,(THIS_FILE, "...testing posted completion races"));

    pool = pj_pool_create(mem, "postrace", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -600);
    data = PJ_POOL_ZALLOC_T(pool, post_race_data);
    other = PJ_POOL_ZALLOC_T(pool, post_race_data);
    data->send_sock = PJ_INVALID_SOCKET;
    buf = (char*)pj_pool_zalloc(pool, POST_RACE_PKT_SIZE);
    data->recv_end = &buf[POST_RACE_PKT_SIZE-1];
    data->send_buf = (char*)pj_pool_alloc(pool, POST_RACE_PKT_SIZE);
    pj_memset(data->send_buf, 'x', POST_RACE_PKT_SIZE);

    PJ_TEST_SUCCESS(pj_ioqueue_create2(pool, 2, cfg, &data->ioqueue),
                    NULL, { rc = -601; goto on_return; });
    other->ioqueue = data->ioqueue;
    PJ_TEST_SUCCESS(post_race_create_key(pool, data),
                    NULL, { rc = -602; goto on_return; });
    PJ_TEST_SUCCESS(post_race_create_key(pool, other),
                    NULL, { rc = -603; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &data->send_sock),
                    NULL, { rc = -604; goto on_return; });
    pj_sock_setsockopt(data->send_sock, pj_SOL_SOCKET(), pj_SO_SNDBUF(),
                       &sndbuf, sizeof(sndbuf));

    /* A completed operation of another key that has not been polled yet must
     * not get lost.
     */
    len = sizeof(small_buf[0]);
    PJ_TEST_EQ(pj_ioqueue_recv(other->key, &other->op_key[0], small_buf[0],
                               &len, PJ_IOQUEUE_ALWAYS_ASYNC),
               PJ_EPENDING, NULL, { rc = -610; goto on_return; });
    len = 5;
    PJ_TEST_SUCCESS(pj_sock_sendto(data->send_sock, "hello", &len, 0,
                                   &other->addr, sizeof(other->addr)),
                    NULL, { rc = -611; goto on_return; });
    pj_thread_sleep(50);

    /* The buffer must not be written any more after the callback */
    PJ_TEST_SUCCESS(pj_thread_create(pool, "postrace", &post_race_send_thread,
                                     data, 0, 0, &thread),
                    NULL, { rc = -620; goto on_return; });
    pj_get_timestamp(&start);
    i = 0;
    do {
        pj_status_t status;

        /* Read until nothing is left from the previous round */
        while (data->sent_cnt != data->send_cnt)
            ;
        do {
            len = POST_RACE_PKT_SIZE;
            status = pj_ioqueue_recv(data->key, &data->op_key[0], buf, &len,
                                     0);
        } while (status == PJ_SUCCESS);
        PJ_TEST_EQ(status, PJ_EPENDING, NULL, { rc = -621; goto on_return; });

        /* Cancel the read while the system is copying the packet */
        *data->recv_end = 0;
        ++data->send_cnt;
        post_race_spin(i % 60);
        PJ_TEST_SUCCESS(pj_ioqueue_post_completion(data->key,
                                                   &data->op_key[0],
                                                   -PJ_ECANCELLED),
                        NULL, { rc = -622; goto on_return; });
        ++i;
        PJ_TEST_EQ(data->cnt, i, NULL, { rc = -623; goto on_return; });
        PJ_TEST_EQ(data->last_status, -PJ_ECANCELLED, NULL,
                   { rc = -624; goto on_return; });

        post_race_spin(50);
        if (*data->recv_end != data->end_byte)
            ++late_cnt;
        pj_get_timestamp(&now);
    } while (pj_elapsed_msec(&start, &now) < RACE_MSEC);
    PJ_TEST_EQ(late_cnt, 0, "buffer written after the callback",
               { rc = -625; goto on_return; });

    data->quit = PJ_TRUE;
    pj_thread_join(thread);
    pj_thread_destroy(thread);
    thread = NULL;
    data->quit = PJ_FALSE;

    for (i = 0; i < 100 && other->cnt == 0; ++i)
        pj_ioqueue_poll(data->ioqueue, &zero);
    PJ_TEST_EQ(other->cnt, 1, NULL, { rc = -630; goto on_return; });
    PJ_TEST_EQ(other->last_status, 5, NULL, { rc = -631; goto on_return; });

    /* With concurrency disabled, the callback must not be called while
     * another thread is in a callback (first round), but it may be called
     * from the callback (second round).
     */
    PJ_TEST_SUCCESS(pj_ioqueue_set_concurrency(other->key, PJ_FALSE),
                    NULL, { rc = -640; goto on_return; });
    PJ_TEST_SUCCESS(pj_thread_create(pool, "postrace", &post_race_poll_thread,
                                     data, 0, 0, &thread),
                    NULL, { rc = -641; goto on_return; });
    for (i = 0; i < 2; ++i) {
        unsigned j;

        other->cnt = 0;
        other->do_sleep = (i == 0);
        other->do_post = (i == 1);
        for (j = 0; j < 2; ++j) {
            len = sizeof(small_buf[j]);
            PJ_TEST_EQ(pj_ioqueue_recv(other->key, &other->op_key[j],
                                       small_buf[j], &len,
                                       PJ_IOQUEUE_ALWAYS_ASYNC),
                       PJ_EPENDING, NULL, { rc = -642; goto on_return; });
        }
        len = 5;
        PJ_TEST_SUCCESS(pj_sock_sendto(data->send_sock, "hello", &len, 0,
                                       &other->addr, sizeof(other->addr)),
                        NULL, { rc = -643; goto on_return; });

        if (i == 0) {
            /* The system uses the first operation for the packet */
            for (j = 0; j < WAIT_MSEC && !other->in_callback; ++j)
                pj_thread_sleep(1);
            PJ_TEST_SUCCESS(pj_ioqueue_post_completion(other->key,
                                                       &other->op_key[1],
                                                       -PJ_ECANCELLED),
                            NULL, { rc = -644; goto on_return; });
        }
        for (j = 0; j < WAIT_MSEC && other->cnt < 2; ++j)
            pj_thread_sleep(1);
        pj_thread_sleep(20);

        PJ_TEST_EQ(other->cnt, 2, NULL, { rc = -645; goto on_return; });
        PJ_TEST_EQ(other->last_status, -PJ_ECANCELLED, NULL,
                   { rc = -646; goto on_return; });
        PJ_TEST_EQ(other->overlapped, PJ_FALSE, "callbacks overlapped",
                   { rc = -647; goto on_return; });
    }
    PJ_TEST_SUCCESS(other->post_status, NULL, { rc = -650; goto on_return; });
    PJ_TEST_EQ(other->post_cnt, 2, NULL, { rc = -651; goto on_return; });

on_return:
    if (thread) {
        data->quit = PJ_TRUE;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (data->key)
        pj_ioqueue_unregister(data->key);
    if (other->key)
        pj_ioqueue_unregister(other->key);
    if (data->send_sock != PJ_INVALID_SOCKET)
        pj_sock_close(data->send_sock);
    if (data->ioqueue)
        pj_ioqueue_destroy(data->ioqueue);
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJ_HAS_THREADS */

/* parallel_recv_test() needs a stream socket pair, so it is only
 * available when TCP is enabled.
 */
#if PJ_HAS_THREADS && PJ_HAS_TCP
typedef struct parallel_recv_data
{
    unsigned   buffer;
    pj_ssize_t len;
} parallel_recv_data;


static void on_read_complete2(pj_ioqueue_key_t *key,
                             pj_ioqueue_op_key_t *op_key,
                             pj_ssize_t bytes_read)
{
    unsigned *p_packet_cnt = (unsigned*) pj_ioqueue_get_user_data(key);
    parallel_recv_data *ud = (parallel_recv_data*)op_key->user_data;

    if (bytes_read < 0) {
        pj_status_t status = (pj_status_t)-bytes_read;

        if (status==PJ_STATUS_FROM_OS(PJ_BLOCKING_ERROR_VAL)) {
            TRACE__((THIS_FILE, "......recv() fail with status=%d, retrying",
                     status));
            ud->len = bytes_read = sizeof(ud->buffer);
            status = pj_ioqueue_recv(key, op_key, &ud->buffer, &ud->len, 0);
            if (status == PJ_EPENDING)
                return;
        }

        if (status != PJ_SUCCESS) {
            PJ_PERROR(3,(THIS_FILE, status, "......status=%d", status));
            return;
        }
    }
    assert (bytes_read==sizeof(unsigned));
    if (ud->buffer != *p_packet_cnt) {
        PJ_LOG(1,(THIS_FILE, "......error: invalid packet sequence "
                             "(expecting %d, got %d)",
                             *p_packet_cnt, ud->buffer));
    } else {
        TRACE__((THIS_FILE, "......recv() sequence %d", ud->buffer));
    }

    (*p_packet_cnt)++;
}

typedef struct parallel_thread_data
{
    pj_ioqueue_t *ioqueue;
    pj_bool_t    quit_flag;
    unsigned id, timeout, wakeup_cnt, event_cnt, err_cnt;
} parallel_thread_data;

static int parallel_worker_thread(void *p)
{
    parallel_thread_data *arg = (parallel_thread_data*)p;
    pj_time_val t_end;

    pj_gettickcount(&t_end);
    t_end.sec += arg->timeout;

    while (!arg->quit_flag) {
        pj_time_val timeout = {0, 0};
        int rc;

        timeout.sec = arg->timeout;
        rc = pj_ioqueue_poll(arg->ioqueue, &timeout);
        if (rc >= 1) {
            assert(rc==1); /* we should receive packet one by one! */
            TRACE__((THIS_FILE, "......thread %d got event (total=%d)",
                     arg->id, arg->wakeup_cnt));
            ++arg->wakeup_cnt;
            arg->event_cnt += rc;
        } else if (rc == 0) {
            if (!arg->quit_flag) {
                TRACE__((THIS_FILE, "......thread %d wakeup, no event (total=%d)",
                         arg->id, arg->wakeup_cnt));
                ++arg->wakeup_cnt;
            }
        } else if (rc < 0) {
            TRACE__((THIS_FILE, "......thread %d got error", arg->id));
            ++arg->wakeup_cnt;
            ++arg->err_cnt;
        }
    }

    return 0;
}

/*
 * Parallel recv test. Test this scenario:
 * - create socket
 * - spawn N ioqueue_recv() operations on N threads
 * - repeat N times:
 *    - send one packet to the socket
 *    - on recv callback, do not re-invoke ioqueue_recv()
 * Expected result: we should receive N packets
 */
static int parallel_recv_test(const pj_ioqueue_cfg *cfg)
{
    pj_pool_t *pool;
    pj_sock_t ssock = PJ_INVALID_SOCKET, csock = PJ_INVALID_SOCKET;
    pj_ioqueue_t *ioqueue = NULL;
    pj_ioqueue_key_t *skey = NULL;
    pj_ioqueue_callback cb;
    enum {
        ASYNC_CNT = 16,
        /* Polling threads: one per operation, where there is room for them */
        THREAD_CNT = PJTEST_RAM_SCALE(160, 4, ASYNC_CNT),
        PKT_SIZE = 16,
        SEND_DELAY_MSECS = 250,
        TIMEOUT_SECS = (SEND_DELAY_MSECS*ASYNC_CNT/1000)+2,
    };
    typedef int packet_t;
    pj_thread_t *threads[THREAD_CNT];
    parallel_thread_data thread_datas[THREAD_CNT], threads_total;
    pj_ioqueue_op_key_t recv_ops[ASYNC_CNT];
    parallel_recv_data recv_datas[ASYNC_CNT];
    unsigned i, async_send = 0, recv_packet_count = 0;
    int retcode;

    pool = pj_pool_create(mem, "test", 4000, 4000, NULL);
    if (!pool) {
        app_perror("Unable to create pool", PJ_ENOMEM);
        return -1100;
    }
    pj_bzero(threads, sizeof(threads));
    pj_bzero(thread_datas, sizeof(thread_datas));

    CHECK(-1110, app_socketpair(pj_AF_INET(), pj_SOCK_STREAM(), 0,
          &ssock, &csock));
    CHECK(-1120, pj_ioqueue_create2(pool, 2, cfg, &ioqueue));

    pj_bzero(&cb, sizeof(cb));
    cb.on_read_complete = &on_read_complete2;
    CHECK(-1130, pj_ioqueue_register_sock(pool, ioqueue, ssock, &recv_packet_count,
                                         &cb, &skey));

    /* spawn parallel recv()s */
    pj_bzero(recv_datas, sizeof(recv_datas));
    for (i=0; i<ASYNC_CNT; ++i) {
        pj_ioqueue_op_key_init(&recv_ops[i], sizeof(pj_ioqueue_op_key_t));
        recv_ops[i].user_data = &recv_datas[i];
        recv_datas[i].len = sizeof(packet_t);
        CHECK(-1140, pj_ioqueue_recv(skey, &recv_ops[i], &recv_datas[i].buffer,
                                    &recv_datas[i].len, 0));
    }

    /* spawn polling threads */
    for (i=0; i<THREAD_CNT; ++i) {
        parallel_thread_data *arg = &thread_datas[i];
        arg->ioqueue = ioqueue;
        arg->id = i;
        arg->timeout = TIMEOUT_SECS;

        CHECK(-1150, pj_thread_create(pool, "parallel_thread",
                                     parallel_worker_thread, arg,
                                     0, 0,&threads[i]));
    }

    /* now slowly send packet one by one. Let's hope the OS doesn't drop
     * our packet, since it's UDP
     */
    pj_thread_sleep(100); /* allow thread to start */
    for (i=0; i<ASYNC_CNT; ++i) {
        packet_t send_buf = i;
        pj_ssize_t len = sizeof(send_buf);
        pj_status_t status;

        pj_thread_sleep((i>0)*SEND_DELAY_MSECS);
        TRACE__((THIS_FILE, "....sending"));
        status = pj_sock_send(csock, &send_buf, &len, 0);
        if (status==PJ_EPENDING) {
            ++async_send;
            TRACE__((THIS_FILE, "......(was async sent)"));
        } else if (status != PJ_SUCCESS) {
            PJ_PERROR(1,(THIS_FILE, status, "......send error"));
            retcode = -1160;
            goto on_return;
        }
    }

    /* Signal threads that it's done */
    for (i=0; i<THREAD_CNT; ++i) {
        parallel_thread_data *arg = &thread_datas[i];
        arg->quit_flag = 1;
    }

    /* Wait until all threads quits */
    for (i=0; i<THREAD_CNT; ++i) {
        CHECK(-1170, pj_thread_join(threads[i]));
        CHECK(-1180, pj_thread_destroy(threads[i]));
        threads[i] = NULL;
    }

    /* Display thread statistics */
    PJ_LOG(3,(THIS_FILE, "....Threads statistics:"));
    PJ_LOG(3,(THIS_FILE, "      ============================="));
    PJ_LOG(3,(THIS_FILE, "      Thread Wakeups Events  Errors"));
    PJ_LOG(3,(THIS_FILE, "      ============================="));
    pj_bzero(&threads_total, sizeof(threads_total));
    for (i=0; i<THREAD_CNT; ++i) {
        parallel_thread_data *arg = &thread_datas[i];

        threads_total.wakeup_cnt += arg->wakeup_cnt;
        threads_total.event_cnt += arg->event_cnt;
        threads_total.err_cnt += arg->err_cnt;

        PJ_LOG(3,(THIS_FILE, "   %6d  %6d  %6d  %6d",
                  arg->id, arg->wakeup_cnt, arg->event_cnt, arg->err_cnt));
    }

    retcode = 0;

    /* Analyze results */
    //assert(threads_total.event_cnt == recv_packet_count);
    if (recv_packet_count != ASYNC_CNT) {
        PJ_LOG(1,(THIS_FILE, "....error: rx packet count is %d (expecting %d)",
                  recv_packet_count, ASYNC_CNT));
        retcode = -1190;
    }
    if (threads_total.wakeup_cnt > ASYNC_CNT+async_send) {
        PJ_LOG(3,(THIS_FILE, "....info: total wakeup count is %d "
                             "(the perfect count is %d). This shows that "
                             "threads are woken up without getting any events",
                  threads_total.wakeup_cnt, ASYNC_CNT+async_send));
    }
    if (threads_total.err_cnt > 0) {
        PJ_LOG(3,(THIS_FILE, "....info: total error count is %d "
                             "(it should be 0)",
                  threads_total.err_cnt));
    }

    if (retcode==0)
        PJ_LOG(3,(THIS_FILE, "....success"));

on_return:
    /* On failure, the threads created so far still poll the ioqueue */
    for (i=0; i<THREAD_CNT; ++i)
        thread_datas[i].quit_flag = 1;
    for (i=0; i<THREAD_CNT; ++i) {
        if (threads[i]) {
            pj_thread_join(threads[i]);
            pj_thread_destroy(threads[i]);
        }
    }
    if (skey)
        pj_ioqueue_unregister(skey);
    if (csock != PJ_INVALID_SOCKET)
        pj_sock_close(csock);
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return retcode;
}

#endif /* PJ_HAS_THREADS && PJ_HAS_TCP */

/*
 * Multi-operation test.
 */

/*
 * Benchmarking IOQueue
 */
static int bench_test(const pj_ioqueue_cfg *cfg, int bufsize,
                      int inactive_sock_count)
{
    pj_sock_t ssock=-1, csock=-1;
    pj_sockaddr_in addr;
    unsigned short port;
    pj_pool_t *pool = NULL;
    pj_sock_t *inactive_sock=NULL;
    pj_ioqueue_op_key_t *inactive_read_op;
    char *send_buf, *recv_buf;
    pj_ioqueue_t *ioque = NULL;
    pj_ioqueue_key_t *skey, *ckey, *keys[SOCK_INACTIVE_MAX+2];
    pj_timestamp t1, t2, t_elapsed;
    int rc=0, i;    /* i must be signed */
    pj_str_t temp;

    TRACE__((THIS_FILE, "   bench test %d", inactive_sock_count));

    // Create pool.
    pool = pj_pool_create(mem, NULL, POOL_SIZE, 4000, NULL);

    // Allocate buffers for send and receive.
    send_buf = (char*)pj_pool_alloc(pool, bufsize);
    recv_buf = (char*)pj_pool_alloc(pool, bufsize);

    // Allocate sockets for sending and receiving.
    rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &ssock);
    if (rc == PJ_SUCCESS) {
        rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &csock);
    } else
        csock = PJ_INVALID_SOCKET;
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_sock_socket()", rc);
        goto on_error;
    }

    // Bind server socket.
    pj_bzero(&addr, sizeof(addr));
    addr.sin_family = pj_AF_INET();
    PJ_TEST_SUCCESS(pj_sock_bind(ssock, &addr, sizeof(addr)), NULL,
                    goto on_error);

    // Get bound port
    i = sizeof(addr);
    PJ_TEST_SUCCESS(pj_sock_getsockname(ssock, &addr, &i), NULL,
                    goto on_error);
    port = pj_sockaddr_get_port(&addr);

    pj_assert(inactive_sock_count+2 <= PJ_IOQUEUE_MAX_HANDLES);

    // Create I/O Queue.
    rc = pj_ioqueue_create2(pool, PJ_IOQUEUE_MAX_HANDLES, cfg, &ioque);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_ioqueue_create()", rc);
        goto on_error;
    }

    // Allocate inactive sockets, and bind them to some arbitrary address.
    // Then register them to the I/O queue, and start a read operation.
    inactive_sock = (pj_sock_t*)pj_pool_alloc(pool, 
                                    inactive_sock_count*sizeof(pj_sock_t));
    inactive_read_op = (pj_ioqueue_op_key_t*)pj_pool_alloc(pool,
                              inactive_sock_count*sizeof(pj_ioqueue_op_key_t));
    pj_bzero(&addr, sizeof(addr));
    addr.sin_family = pj_AF_INET();
    for (i=0; i<inactive_sock_count; ++i) {
        pj_ssize_t bytes;

        rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &inactive_sock[i]);
        if (rc != PJ_SUCCESS || inactive_sock[i] < 0) {
            app_perror("...error: pj_sock_socket()", rc);
            goto on_error;
        }
        if ((rc=pj_sock_bind(inactive_sock[i], &addr, sizeof(addr))) != 0) {
            pj_sock_close(inactive_sock[i]);
            inactive_sock[i] = PJ_INVALID_SOCKET;
            app_perror("...error: pj_sock_bind()", rc);
            goto on_error;
        }
        rc = pj_ioqueue_register_sock(pool, ioque, inactive_sock[i], 
                                      NULL, &test_cb, &keys[i]);
        if (rc != PJ_SUCCESS) {
            pj_sock_close(inactive_sock[i]);
            inactive_sock[i] = PJ_INVALID_SOCKET;
            app_perror("...error(1): pj_ioqueue_register_sock()", rc);
            PJ_LOG(3,(THIS_FILE, "....i=%d", i));
            goto on_error;
        }
        bytes = bufsize;
        pj_ioqueue_op_key_init(&inactive_read_op[i],
                               sizeof(inactive_read_op[i]));
        rc = pj_ioqueue_recv(keys[i], &inactive_read_op[i], recv_buf, &bytes, 0);
        if (rc != PJ_EPENDING) {
            pj_sock_close(inactive_sock[i]);
            inactive_sock[i] = PJ_INVALID_SOCKET;
            app_perror("...error: pj_ioqueue_read()", rc);
            goto on_error;
        }
    }

    // Register server and client socket.
    // We put this after inactivity socket, hopefully this can represent the
    // worst waiting time.
    rc = pj_ioqueue_register_sock(pool, ioque, ssock, NULL, 
                                  &test_cb, &skey);
    if (rc != PJ_SUCCESS) {
        app_perror("...error(2): pj_ioqueue_register_sock()", rc);
        goto on_error;
    }

    rc = pj_ioqueue_register_sock(pool, ioque, csock, NULL, 
                                  &test_cb, &ckey);
    if (rc != PJ_SUCCESS) {
        app_perror("...error(3): pj_ioqueue_register_sock()", rc);
        goto on_error;
    }

    // Set destination address to send the packet.
    pj_sockaddr_in_init(&addr, pj_cstr(&temp, "127.0.0.1"), port);

    // Test loop.
    t_elapsed.u64 = 0;
    for (i=0; i<LOOP; ++i) {
        pj_ssize_t bytes;
        pj_ioqueue_op_key_t read_op, write_op;

        // Randomize send buffer.
        pj_create_random_string(send_buf, bufsize);

        // Init operation keys.
        pj_ioqueue_op_key_init(&read_op, sizeof(read_op));
        pj_ioqueue_op_key_init(&write_op, sizeof(write_op));

        // Start reading on the server side.
        bytes = bufsize;
        rc = pj_ioqueue_recv(skey, &read_op, recv_buf, &bytes, 0);
        if (rc != PJ_EPENDING) {
            app_perror("...error: pj_ioqueue_read()", rc);
            break;
        }

        // Starts send on the client side.
        bytes = bufsize;
        rc = pj_ioqueue_sendto(ckey, &write_op, send_buf, &bytes, 0,
                               &addr, sizeof(addr));
        if (rc != PJ_SUCCESS && rc != PJ_EPENDING) {
            app_perror("...error: pj_ioqueue_write()", rc);
            break;
        }
        if (rc == PJ_SUCCESS) {
            if (bytes < 0) {
                app_perror("...error: pj_ioqueue_sendto()",(pj_status_t)-bytes);
                break;
            }
        }

        // Begin time.
        pj_get_timestamp(&t1);

        // Poll the queue until we've got completion event in the server side.
        callback_read_key = NULL;
        callback_read_size = 0;
        TRACE__((THIS_FILE, "     waiting for key = %p", skey));
        do {
            pj_time_val timeout = { 1, 0 };
#ifdef PJ_SYMBIAN
            rc = pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
#else
            rc = pj_ioqueue_poll(ioque, &timeout);
#endif
            TRACE__((THIS_FILE, "     poll rc=%d", rc));
        } while (rc >= 0 && callback_read_key != skey);

        // End time.
        pj_get_timestamp(&t2);
        t_elapsed.u64 += (t2.u64 - t1.u64);

        if (rc < 0) {
            app_perror("   error: pj_ioqueue_poll", -rc);
            break;
        }

        // Compare recv buffer with send buffer.
        if (callback_read_size != bufsize || 
            pj_memcmp(send_buf, recv_buf, bufsize)) 
        {
            rc = -10;
            PJ_LOG(3,(THIS_FILE, "   error: size/buffer mismatch"));
            break;
        }

        // Poll until all events are exhausted, before we start the next loop.
        do {
            pj_time_val timeout = { 0, 10 };
#ifdef PJ_SYMBIAN
            PJ_UNUSED_ARG(timeout);
            rc = pj_symbianos_poll(-1, 100);
#else       
            rc = pj_ioqueue_poll(ioque, &timeout);
#endif
        } while (rc>0);

        rc = 0;
    }

    // Print results
    if (rc == 0) {
        pj_timestamp tzero;
        pj_uint32_t usec_delay;

        tzero.u32.hi = tzero.u32.lo = 0;
        usec_delay = pj_elapsed_usec( &tzero, &t_elapsed);

        PJ_LOG(3, (THIS_FILE, "...%10d %15d  % 9d", 
                   bufsize, inactive_sock_count, usec_delay));

    } else {
        PJ_LOG(2, (THIS_FILE, "...ERROR rc=%d (buf:%d, fds:%d)", 
                              rc, bufsize, inactive_sock_count+2));
    }

    // Cleaning up.
    for (i=inactive_sock_count-1; i>=0; --i) {
        pj_ioqueue_unregister(keys[i]);
    }

    pj_ioqueue_unregister(skey);
    pj_ioqueue_unregister(ckey);


    pj_ioqueue_destroy(ioque);
    pj_pool_release( pool);
    return rc;

on_error:
    PJ_PERROR(1,(THIS_FILE, pj_get_netos_error(), "...ERROR"));
    if (ssock >= 0)
        pj_sock_close(ssock);
    if (csock >= 0)
        pj_sock_close(csock);
    for (i=0; i<inactive_sock_count && inactive_sock && 
              inactive_sock[i]!=PJ_INVALID_SOCKET; ++i) 
    {
        pj_sock_close(inactive_sock[i]);
    }
    if (ioque != NULL)
        pj_ioqueue_destroy(ioque);
    pj_pool_release( pool);
    return -1;
}


#define TEST_SELECT_READ_FAIRNESS \
    (PJ_IOQUEUE_MAX_HANDLES > PJ_IOQUEUE_MAX_EVENTS_IN_SINGLE_POLL)
#define TEST_SELECT_MIXED_FAIRNESS \
    (!PJ_IOQUEUE_FAST_TRACK && PJ_IOQUEUE_MAX_HANDLES > 1 && \
     PJ_IOQUEUE_MAX_HANDLES >= PJ_IOQUEUE_MAX_EVENTS_IN_SINGLE_POLL)

#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_SELECT && \
    (TEST_SELECT_READ_FAIRNESS || TEST_SELECT_MIXED_FAIRNESS)

typedef struct fair_poll_socket
{
    pj_sock_t fd;
    pj_ioqueue_key_t *key;
    pj_ioqueue_op_key_t read_op;
    pj_status_t rearm_status;
    unsigned reads, writes;
    char data;
} fair_poll_socket;

static void fair_poll_read(pj_ioqueue_key_t *key, pj_ioqueue_op_key_t *op_key,
                           pj_ssize_t bytes_read)
{
    fair_poll_socket *sock = (fair_poll_socket*)pj_ioqueue_get_user_data(key);
    pj_ssize_t size = sizeof(sock->data);

    if (bytes_read == sizeof(sock->data))
        ++sock->reads;
    sock->rearm_status = pj_ioqueue_recv(key, op_key, &sock->data, &size,
                                         PJ_IOQUEUE_ALWAYS_ASYNC);
}

static void fair_poll_write(pj_ioqueue_key_t *key, pj_ioqueue_op_key_t *op_key,
                            pj_ssize_t bytes_written)
{
    fair_poll_socket *sock = (fair_poll_socket*)pj_ioqueue_get_user_data(key);

    PJ_UNUSED_ARG(op_key);
    if (bytes_written == sizeof(sock->data))
        ++sock->writes;
}

static pj_bool_t fair_poll_wait_readable(const fair_poll_socket *sockets,
                                         int socket_count, unsigned packets)
{
    const pj_time_val wait = {2, 0};
    pj_time_val deadline;
    int i;

    if (pj_gettickcount(&deadline) != PJ_SUCCESS)
        return PJ_FALSE;
    PJ_TIME_VAL_ADD(deadline, wait);

    for (i = 0; i < socket_count; ++i) {
        pj_fd_set_t read_fds;
        pj_time_val now, timeout = deadline;

        if (sockets[i].reads == packets)
            continue;
        if (pj_gettickcount(&now) != PJ_SUCCESS)
            return PJ_FALSE;
        PJ_TIME_VAL_SUB(timeout, now);
        if (timeout.sec < 0)
            return PJ_FALSE;

        PJ_FD_ZERO(&read_fds);
        PJ_FD_SET(sockets[i].fd, &read_fds);
        if (pj_sock_select((int)(sockets[i].fd + 1), &read_fds, NULL, NULL,
                           &timeout) != 1) {
            return PJ_FALSE;
        }
    }
    return PJ_TRUE;
}

static int fair_poll_test(const pj_ioqueue_cfg *cfg, pj_bool_t mixed_events)
{
    enum { POLL_BUDGET = PJ_IOQUEUE_MAX_EVENTS_IN_SINGLE_POLL };
    enum { MAX_SOCKETS = POLL_BUDGET + 1, PACKETS = 2 };
    const pj_bool_t single_event = mixed_events && POLL_BUDGET == 1;
    const int socket_count = mixed_events && !single_event ?
                             POLL_BUDGET : MAX_SOCKETS;
    const int poll_count = single_event ? PACKETS + 1 : PACKETS;
    const int duplex_socket = single_event ? 0 : socket_count - 1;
    const pj_str_t loopback = pj_str("127.0.0.1");
    const pj_time_val poll_timeout = {0, 100};
    pj_pool_t *pool = pj_pool_create(mem, "fair_poll", 4096, 4096, NULL);
    pj_ioqueue_t *ioqueue = NULL;
    pj_sock_t sender = PJ_INVALID_SOCKET;
    pj_sock_t receiver = PJ_INVALID_SOCKET;
    fair_poll_socket *sockets;
    pj_sockaddr_in sender_address;
    int sender_address_size = sizeof(sender_address);
    pj_ioqueue_op_key_t write_ops[PACKETS];
    const char write_data = 0;
    pj_ioqueue_callback callback;
    int i, packet, result = -1;

    if (!pool)
        return result;

    sockets = (fair_poll_socket*)pj_pool_calloc(pool, socket_count,
                                                sizeof(*sockets));
    if (!sockets || pj_ioqueue_create2(pool, socket_count, cfg, &ioqueue) !=
                    PJ_SUCCESS)
        goto cleanup;

    if (pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sender) != PJ_SUCCESS)
        goto cleanup;

    if (mixed_events &&
        (pj_sockaddr_in_init(&sender_address, &loopback, 0) != PJ_SUCCESS ||
         pj_sock_bind(sender, &sender_address, sender_address_size) !=
         PJ_SUCCESS ||
         pj_sock_getsockname(sender, &sender_address, &sender_address_size) !=
         PJ_SUCCESS)) {
        goto cleanup;
    }

    pj_bzero(&callback, sizeof(callback));
    callback.on_read_complete = &fair_poll_read;
    callback.on_write_complete = &fair_poll_write;

    for (i = 0; i < socket_count; ++i) {
        pj_sockaddr_in address;
        pj_ioqueue_key_t *key;
        int address_size = sizeof(address);
        fair_poll_socket *sock = &sockets[i];
        pj_ssize_t size = sizeof(sock->data);

        if (pj_sockaddr_in_init(&address, &loopback, 0) != PJ_SUCCESS ||
            pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &receiver) !=
            PJ_SUCCESS ||
            pj_sock_bind(receiver, &address, address_size) != PJ_SUCCESS ||
            pj_sock_getsockname(receiver, &address, &address_size) !=
            PJ_SUCCESS ||
            pj_ioqueue_register_sock(pool, ioqueue, receiver, sock, &callback,
                                     &key) != PJ_SUCCESS) {
            goto cleanup;
        }

        sock->fd = receiver;
        sock->key = key;
        receiver = PJ_INVALID_SOCKET;
        pj_ioqueue_op_key_init(&sock->read_op, sizeof(sock->read_op));
        sock->rearm_status = pj_ioqueue_recv(sock->key, &sock->read_op,
                                             &sock->data, &size,
                                             PJ_IOQUEUE_ALWAYS_ASYNC);
        if (sock->rearm_status != PJ_EPENDING)
            goto cleanup;

        /* Keep the same sockets ready even after the first poll. */
        for (packet = 0; packet < PACKETS; ++packet) {
            size = sizeof(sock->data);
            if (pj_sock_sendto(sender, &sock->data, &size, 0, &address,
                               address_size) != PJ_SUCCESS) {
                goto cleanup;
            }
        }
    }

    if (mixed_events) {
        /* At budget one, start with the duplex socket to verify that the
         * scans also reach the next key after resuming the duplex read.
         */
        for (packet = 0; packet < PACKETS; ++packet) {
            pj_ssize_t size = sizeof(write_data);

            pj_ioqueue_op_key_init(&write_ops[packet], sizeof(write_ops[0]));
            if (pj_ioqueue_sendto(sockets[duplex_socket].key,
                                  &write_ops[packet], &write_data, &size, 0,
                                  &sender_address, sender_address_size) !=
                PJ_EPENDING) {
                goto cleanup;
            }
        }
    }

    for (i = 0; i < poll_count; ++i) {
        int polled;

        if (!fair_poll_wait_readable(sockets, socket_count, PACKETS)) {
            PJ_LOG(1, (THIS_FILE, "test datagrams did not arrive"));
            goto cleanup;
        }
        polled = pj_ioqueue_poll(ioqueue, &poll_timeout);
        if (polled != POLL_BUDGET) {
            PJ_LOG(1, (THIS_FILE, "expected %d events, got %d",
                       POLL_BUDGET, polled));
            goto cleanup;
        }
    }

    for (i = 0; i < socket_count; ++i) {
        if (sockets[i].reads == 0 || sockets[i].rearm_status != PJ_EPENDING) {
            PJ_LOG(1, (THIS_FILE, "%s: ready socket %d of %d not serviced",
                       mixed_events ? "mixed" : "read-only",
                       i + 1, socket_count));
            goto cleanup;
        }
    }
    if (mixed_events && sockets[duplex_socket].writes == 0) {
        PJ_LOG(1, (THIS_FILE, "ready socket %d did not complete a write",
                   duplex_socket + 1));
        goto cleanup;
    }
    result = 0;

cleanup:
    if (receiver != PJ_INVALID_SOCKET)
        pj_sock_close(receiver);
    if (sender != PJ_INVALID_SOCKET)
        pj_sock_close(sender);
    if (sockets) {
        for (i = 0; i < socket_count; ++i) {
            if (sockets[i].key)
                pj_ioqueue_unregister(sockets[i].key);
        }
    }
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return result;
}

#endif

#if PJ_HAS_THREADS
/*
 * The concurrency in the configuration must apply to a new key. Two threads
 * poll two completed reads, and the first callback waits for the second one.
 */
typedef struct cfg_concurrency_data
{
    pj_ioqueue_t        *ioqueue;
    pj_atomic_t         *cb_cnt;
    unsigned             wait_msec;
    pj_bool_t            overlapped;
    volatile pj_bool_t   quit;
} cfg_concurrency_data;

static void cfg_concurrency_on_read(pj_ioqueue_key_t *key,
                                    pj_ioqueue_op_key_t *op_key,
                                    pj_ssize_t bytes_read)
{
    cfg_concurrency_data *data;
    pj_timestamp start, now;

    PJ_UNUSED_ARG(op_key);
    PJ_UNUSED_ARG(bytes_read);

    data = (cfg_concurrency_data*)pj_ioqueue_get_user_data(key);
    if (pj_atomic_inc_and_get(data->cb_cnt) != 1)
        return;

    pj_get_timestamp(&start);
    do {
        pj_thread_sleep(1);
        data->overlapped = (pj_atomic_get(data->cb_cnt) > 1);
        pj_get_timestamp(&now);
    } while (!data->overlapped &&
             pj_elapsed_msec(&start, &now) < data->wait_msec);
}

static int cfg_concurrency_thread(void *arg)
{
    cfg_concurrency_data *data = (cfg_concurrency_data*)arg;

    while (!data->quit) {
        const pj_time_val delay = { 0, 10 };
        pj_ioqueue_poll(data->ioqueue, &delay);
    }
    return 0;
}

static int cfg_concurrency_test(const pj_ioqueue_cfg *cfg)
{
    enum { READ_CNT = 2, TIMEOUT_MSEC = 10000, NO_OVERLAP_MSEC = 300 };
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_pool_t *pool;
    pj_ioqueue_key_t *key = NULL;
    pj_sock_t sock = PJ_INVALID_SOCKET, send_sock = PJ_INVALID_SOCKET;
    pj_ioqueue_callback cb;
    pj_ioqueue_op_key_t op_key[READ_CNT];
    cfg_concurrency_data data;
    pj_thread_t *thread[2] = { NULL, NULL };
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    char buf[READ_CNT][16];
    pj_timestamp start, now;
    int i, rc = 0;

    PJ_LOG(3,(THIS_FILE, "...testing concurrency from the configuration"));

    pj_bzero(&data, sizeof(data));
    data.wait_msec = NO_OVERLAP_MSEC;
#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_IOCP
    if (cfg->default_concurrency)
        data.wait_msec = TIMEOUT_MSEC / 2;
#endif

    pool = pj_pool_create(mem, "cfgconcur", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -670);
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &data.cb_cnt), NULL,
                    { rc = -671; goto on_return; });
    PJ_TEST_SUCCESS(pj_ioqueue_create2(pool, 1, cfg, &data.ioqueue), NULL,
                    { rc = -672; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock),
                    NULL, { rc = -673; goto on_return; });
    pj_sockaddr_in_init(&addr, &loopback, 0);
    PJ_TEST_SUCCESS(pj_sock_bind(sock, &addr, sizeof(addr)), NULL,
                    { rc = -674; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_getsockname(sock, &addr, &addr_len), NULL,
                    { rc = -675; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &send_sock),
                    NULL, { rc = -676; goto on_return; });

    pj_bzero(&cb, sizeof(cb));
    cb.on_read_complete = &cfg_concurrency_on_read;
    PJ_TEST_SUCCESS(pj_ioqueue_register_sock(pool, data.ioqueue, sock, &data,
                                             &cb, &key),
                    NULL, { rc = -677; goto on_return; });

    for (i = 0; i < READ_CNT; ++i) {
        pj_ssize_t len = sizeof(buf[i]);

        pj_ioqueue_op_key_init(&op_key[i], sizeof(op_key[i]));
        PJ_TEST_EQ(pj_ioqueue_recv(key, &op_key[i], buf[i], &len,
                                   PJ_IOQUEUE_ALWAYS_ASYNC),
                   PJ_EPENDING, NULL, { rc = -678; goto on_return; });
    }
    for (i = 0; i < READ_CNT; ++i) {
        pj_ssize_t len = 4;

        PJ_TEST_SUCCESS(pj_sock_sendto(send_sock, "data", &len, 0, &addr,
                                       sizeof(addr)),
                        NULL, { rc = -679; goto on_return; });
    }
    for (i = 0; i < (int)PJ_ARRAY_SIZE(thread); ++i) {
        PJ_TEST_SUCCESS(pj_thread_create(pool, "cfgconcur",
                                         &cfg_concurrency_thread, &data, 0, 0,
                                         &thread[i]),
                        NULL, { rc = -680; goto on_return; });
    }

    pj_get_timestamp(&start);
    do {
        pj_thread_sleep(10);
        pj_get_timestamp(&now);
    } while (pj_atomic_get(data.cb_cnt) < READ_CNT &&
             pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);

on_return:
    data.quit = PJ_TRUE;
    for (i = 0; i < (int)PJ_ARRAY_SIZE(thread); ++i) {
        if (thread[i]) {
            pj_thread_join(thread[i]);
            pj_thread_destroy(thread[i]);
        }
    }
    if (rc == 0) {
        PJ_TEST_EQ(pj_atomic_get(data.cb_cnt), READ_CNT, NULL, rc = -681);
    }
    if (rc == 0 && !cfg->default_concurrency) {
        PJ_TEST_EQ(data.overlapped, PJ_FALSE,
                   "callbacks overlap with concurrency disabled", rc = -682);
    }
#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_IOCP
    /* Other backends need not poll the second read during the callback */
    if (rc == 0 && cfg->default_concurrency) {
        PJ_TEST_EQ(data.overlapped, PJ_TRUE,
                   "callbacks do not overlap with concurrency enabled",
                   rc = -683);
    }
#endif
    if (key)
        pj_ioqueue_unregister(key);
    else if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (send_sock != PJ_INVALID_SOCKET)
        pj_sock_close(send_sock);
    if (data.ioqueue)
        pj_ioqueue_destroy(data.ioqueue);
    if (data.cb_cnt)
        pj_atomic_destroy(data.cb_cnt);
    pj_pool_release(pool);
    return rc;
}
#endif

static int udp_ioqueue_test_imp(const pj_ioqueue_cfg *cfg)
{
    int status;
    int bufsize, sock_count;
    char title[64];

    pj_ansi_snprintf(title, sizeof(title), "%s (concur:%d, epoll_flags:0x%x)",
                     pj_ioqueue_name(), cfg->default_concurrency,
                     cfg->epoll_flags);

    //goto pass1;
    PJ_LOG(3, (THIS_FILE, "...compliance test (%s)", title));
    if ((status=compliance_test(cfg)) != 0) {
        return status;
    }
    PJ_LOG(3, (THIS_FILE, "....compliance test ok"));


    PJ_LOG(3, (THIS_FILE, "...unregister test (%s)", title));
    if ((status=unregister_test(cfg)) != 0) {
        return status;
    }
    PJ_LOG(3, (THIS_FILE, "....unregister test ok"));

#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_SELECT
#   if TEST_SELECT_READ_FAIRNESS
    if ((status = fair_poll_test(cfg, PJ_FALSE)) != 0)
        return status;
#   endif
#   if TEST_SELECT_MIXED_FAIRNESS
    if ((status = fair_poll_test(cfg, PJ_TRUE)) != 0)
        return status;
#   endif
#endif

    if ((status=many_handles_test(cfg)) != 0) {
        return status;
    }

    if ((status=shared_grp_lock_test(cfg)) != 0) {
        return status;
    }

    if ((status=post_completion_test(cfg)) != 0) {
        return status;
    }

    if ((status=post_no_callback_test(cfg)) != 0) {
        return status;
    }

#if PJ_HAS_THREADS
    if ((status=post_completion_race_test(cfg)) != 0) {
        return status;
    }

    if ((status=cfg_concurrency_test(cfg)) != 0) {
        return status;
    }
#endif
    
    //return 0;

    PJ_LOG(4, (THIS_FILE, "...benchmarking different buffer size:"));
    PJ_LOG(4, (THIS_FILE, "... note: buf=bytes sent, fds=# of fds, "
                          "elapsed=in timer ticks"));

//pass1:
    PJ_LOG(3, (THIS_FILE, "...Benchmarking poll times for %s:", title));
    PJ_LOG(3, (THIS_FILE, "...====================================="));
    PJ_LOG(3, (THIS_FILE, "...Buf.size   #inactive-socks  Time/poll"));
    PJ_LOG(3, (THIS_FILE, "... (bytes)                    (nanosec)"));
    PJ_LOG(3, (THIS_FILE, "...====================================="));

    //goto pass2;

    for (bufsize=BUF_MIN_SIZE; bufsize <= BUF_MAX_SIZE; bufsize *= 2) {
        if ((status=bench_test(cfg, bufsize, SOCK_INACTIVE_MIN)) != 0)
            return status;
    }
//pass2:
    bufsize = 512;
    for (sock_count=SOCK_INACTIVE_MIN+2; 
         sock_count<=SOCK_INACTIVE_MAX+2; 
         sock_count *= 2) 
    {
        //PJ_LOG(3,(THIS_FILE, "...testing with %d fds", sock_count));
        if ((status=bench_test(cfg, bufsize, sock_count-2)) != 0)
            return status;
    }
    return 0;
}

int udp_ioqueue_test()
{
    pj_ioqueue_epoll_flag epoll_flags[] = {
#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_EPOLL
        PJ_IOQUEUE_EPOLL_AUTO,
        PJ_IOQUEUE_EPOLL_EXCLUSIVE,
        PJ_IOQUEUE_EPOLL_ONESHOT,
        0,
#else
        PJ_IOQUEUE_EPOLL_AUTO,
#endif
    };
    pj_bool_t concurs[] = { PJ_TRUE, PJ_FALSE };
    int i, rc;

    for (i=0; i<(int)PJ_ARRAY_SIZE(epoll_flags); ++i) {
        pj_ioqueue_cfg cfg;

        pj_ioqueue_cfg_default(&cfg);
        cfg.epoll_flags = epoll_flags[i];

        PJ_LOG(3, (THIS_FILE, "..%s UDP compliance test, epoll_flags=0x%x",
                   pj_ioqueue_name(), cfg.epoll_flags));

        rc = udp_ioqueue_test_imp(&cfg);
        if (rc) return rc;

    }

    for (i=0; i<(int)PJ_ARRAY_SIZE(concurs); ++i) {
        pj_ioqueue_cfg cfg;

        pj_ioqueue_cfg_default(&cfg);
        cfg.default_concurrency = concurs[i];

        PJ_LOG(3, (THIS_FILE, "..%s UDP compliance test, concurrency=%d",
                   pj_ioqueue_name(), cfg.default_concurrency));

        rc = udp_ioqueue_test_imp(&cfg);
        if (rc) return rc;
    }

#if PJ_HAS_THREADS && PJ_HAS_TCP
    for (i=0; i<(int)PJ_ARRAY_SIZE(epoll_flags); ++i) {
        pj_ioqueue_cfg cfg;

        pj_ioqueue_cfg_default(&cfg);
        cfg.epoll_flags = epoll_flags[i];

        PJ_LOG(3, (THIS_FILE, "..%s UDP parallel compliance test, epoll_flags=0x%x",
                   pj_ioqueue_name(), cfg.epoll_flags));

        rc = parallel_recv_test(&cfg);
        if (rc) return rc;

    }
#endif

    return 0;
}

#else
/* To prevent warning about "translation unit is empty"
 * when this test is disabled. 
 */
int dummy_uiq_udp;
#endif  /* INCLUDE_UDP_IOQUEUE_TEST */


