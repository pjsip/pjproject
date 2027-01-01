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
 * \page page_pjlib_ioqueue_tcp_test Test: I/O Queue (TCP)
 *
 * This file provides implementation to test the
 * functionality of the I/O queue when TCP socket is used.
 *
 *
 * This file is <b>pjlib-test/ioq_tcp.c</b>
 *
 * \include pjlib-test/ioq_tcp.c
 */


#if INCLUDE_TCP_IOQUEUE_TEST

#include <pjlib.h>

#if PJ_HAS_TCP

#define THIS_FILE           "test_tcp"
#define LOOP                100
#define BUF_MIN_SIZE        32
#define BUF_MAX_SIZE        2048
#define SOCK_INACTIVE_MIN   (4-2)
#define SOCK_INACTIVE_MAX   (PJ_IOQUEUE_MAX_HANDLES - 2)
#define POOL_SIZE           (2*BUF_MAX_SIZE + SOCK_INACTIVE_MAX*128 + 2048)

static pj_ssize_t            callback_read_size,
                             callback_write_size,
                             callback_accept_status,
                             callback_connect_status;
static unsigned              callback_call_count;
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
    callback_call_count++;
}

static void on_ioqueue_write(pj_ioqueue_key_t *key, 
                             pj_ioqueue_op_key_t *op_key,
                             pj_ssize_t bytes_written)
{
    callback_write_key = key;
    callback_write_op = op_key;
    callback_write_size = bytes_written;
    callback_call_count++;
}

static void on_ioqueue_accept(pj_ioqueue_key_t *key, 
                              pj_ioqueue_op_key_t *op_key,
                              pj_sock_t sock, 
                              int status)
{
    if (sock == PJ_INVALID_SOCKET) {

        if (status != PJ_SUCCESS) {
            /* Ignore. Could be blocking error */
            app_perror(".....warning: received error in on_ioqueue_accept() callback",
                       status);
        } else {
            callback_accept_status = -61;
            PJ_LOG(3,("", "..... on_ioqueue_accept() callback was given "
                          "invalid socket and status is %d", status));
        }
    } else {
        pj_sockaddr addr;
        int client_addr_len;

        client_addr_len = sizeof(addr);
        status = pj_sock_getsockname(sock, &addr, &client_addr_len);
        if (status != PJ_SUCCESS) {
            app_perror("...ERROR in pj_sock_getsockname()", status);
        }

        callback_accept_key = key;
        callback_accept_op = op_key;
        callback_accept_status = status;
        callback_call_count++;
    }
}

/* Check that the connect callback doesn't hold the key's group lock, which
 * deadlocks when another thread holds an upper layer lock and waits for it.
 */
#define CHECK_CONNECT_LOCK  (PJ_HAS_THREADS && PJ_IOQUEUE_CALLBACK_NO_LOCK)

#if CHECK_CONNECT_LOCK
static pj_pool_t            *connect_lock_pool;
static pj_grp_lock_t        *connect_grp_lock;
/* -1: not checked, 0: not held, 1: held */
static int                   connect_lock_held;

static int connect_trylock_thread(void *arg)
{
    pj_grp_lock_t *grp_lock = (pj_grp_lock_t*)arg;

    if (pj_grp_lock_tryacquire(grp_lock) == PJ_SUCCESS) {
        pj_grp_lock_release(grp_lock);
        connect_lock_held = 0;
    } else {
        connect_lock_held = 1;
    }
    return 0;
}
#endif

static void on_ioqueue_connect(pj_ioqueue_key_t *key, int status)
{
    callback_connect_key = key;
    callback_connect_status = status;
    callback_call_count++;

#if CHECK_CONNECT_LOCK
    if (connect_grp_lock) {
        pj_thread_t *thread;

        if (pj_thread_create(connect_lock_pool, "connect_trylock",
                             &connect_trylock_thread, connect_grp_lock,
                             0, 0, &thread) == PJ_SUCCESS)
        {
            pj_thread_join(thread);
            pj_thread_destroy(thread);
        }
    }
#endif
}

static pj_ioqueue_callback test_cb = 
{
    &on_ioqueue_read,
    &on_ioqueue_write,
    &on_ioqueue_accept,
    &on_ioqueue_connect,
};

static int send_recv_test(pj_ioqueue_t *ioque,
                          pj_ioqueue_key_t *skey,
                          pj_ioqueue_key_t *ckey,
                          void *send_buf,
                          void *recv_buf,
                          pj_ssize_t bufsize,
                          pj_timestamp *t_elapsed)
{
    pj_status_t status;
    pj_ssize_t bytes;
    pj_time_val timeout;
    pj_timestamp t1, t2;
    int i, pending_op = 0;
    pj_ioqueue_op_key_t read_op, write_op;

    // Init operation keys.
    pj_ioqueue_op_key_init(&read_op, sizeof(read_op));
    pj_ioqueue_op_key_init(&write_op, sizeof(write_op));

    // Start reading on the server side.
    bytes = bufsize;
    status = pj_ioqueue_recv(skey, &read_op, recv_buf, &bytes, 0);
    if (status != PJ_SUCCESS && status != PJ_EPENDING) {
        app_perror("...pj_ioqueue_recv error", status);
        return -100;
    }
    
    if (status == PJ_EPENDING)
        ++pending_op;
    else {
        /* Does not expect to return error or immediate data. */
        return -115;
    }

    // Randomize send buffer.
    pj_create_random_string((char*)send_buf, bufsize);

    // Starts send on the client side.
    bytes = bufsize;
    status = pj_ioqueue_send(ckey, &write_op, send_buf, &bytes, 0);
    if (status != PJ_SUCCESS && status != PJ_EPENDING) {
        return -120;
    }
    if (status == PJ_EPENDING) {
        ++pending_op;
    }

    // Begin time.
    pj_get_timestamp(&t1);

    // Reset indicators
    callback_read_size = callback_write_size = 0;
    callback_read_key = callback_write_key = NULL;
    callback_read_op = callback_write_op = NULL;

    // Poll the queue until we've got completion event in the server side.
    status = 0;
    while (pending_op > 0) {
        timeout.sec = 1; timeout.msec = 0;
#ifdef PJ_SYMBIAN
        PJ_UNUSED_ARG(ioque);
        status = pj_symbianos_poll(-1, 1000);
#else
        status = pj_ioqueue_poll(ioque, &timeout);
#endif
        if (status > 0) {
            if (callback_read_size) {
                if (callback_read_size != bufsize)
                    return -160;
                if (callback_read_key != skey)
                    return -161;
                if (callback_read_op != &read_op)
                    return -162;
            }
            if (callback_write_size) {
                if (callback_write_key != ckey)
                    return -163;
                if (callback_write_op != &write_op)
                    return -164;
            }
            pending_op -= status;
        }
        if (status == 0) {
            PJ_LOG(3,("", "...error: timed out"));
        }
        if (status < 0) {
            return -170;
        }
    }

    // Pending op is zero.
    // Subsequent poll should yield zero too.
    for (i=0; i<10; ++i) {
        timeout.sec = 0;
        timeout.msec = 50;
#ifdef PJ_SYMBIAN
        status = pj_symbianos_poll(-1, 1);
#else
        status = pj_ioqueue_poll(ioque, &timeout);
#endif
        if (status != 0)
            return -173;
    }

    // End time.
    pj_get_timestamp(&t2);
    t_elapsed->u32.lo += (t2.u32.lo - t1.u32.lo);

    // Compare recv buffer with send buffer.
    if (pj_memcmp(send_buf, recv_buf, bufsize) != 0) {
        return -180;
    }

    // Success
    return 0;
}


/*
 * Compliance test for success scenario.
 */
static int compliance_test_0(const pj_ioqueue_cfg *cfg)
{
    pj_sock_t ssock=-1, csock0=-1, csock1=-1;
    pj_sockaddr_in addr, client_addr, rmt_addr;
    int client_addr_len;
    pj_pool_t *pool = NULL;
    char *send_buf, *recv_buf;
    pj_ioqueue_t *ioque = NULL;
    pj_ioqueue_key_t *skey=NULL, *ckey0=NULL, *ckey1=NULL;
    pj_ioqueue_op_key_t accept_op;
    int bufsize = BUF_MIN_SIZE;
    int status = -1;
    int pending_op = 0;
    pj_timestamp t_elapsed;
    pj_str_t s;
    pj_status_t rc;

    // Create pool.
    pool = pj_pool_create(mem, NULL, POOL_SIZE, 4000, NULL);

    // Allocate buffers for send and receive.
    send_buf = (char*)pj_pool_alloc(pool, bufsize);
    recv_buf = (char*)pj_pool_alloc(pool, bufsize);

    // Create server socket and client socket for connecting
    rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &ssock);
    if (rc != PJ_SUCCESS) {
        app_perror("...error creating socket", rc);
        status=-1; goto on_error;
    }

    rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &csock1);
    if (rc != PJ_SUCCESS) {
        app_perror("...error creating socket", rc);
        status=-1; goto on_error;
    }

    // Bind server socket.
    pj_sockaddr_in_init(&addr, 0, 0);
    if ((rc=pj_sock_bind(ssock, &addr, sizeof(addr))) != 0 ) {
        app_perror("...bind error", rc);
        status=-10; goto on_error;
    }

    // Get server address.
    client_addr_len = sizeof(addr);
    rc = pj_sock_getsockname(ssock, &addr, &client_addr_len);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_sock_getsockname()", rc);
        status=-15; goto on_error;
    }
    addr.sin_addr = pj_inet_addr(pj_cstr(&s, "127.0.0.1"));

    // Create I/O Queue.
    rc = pj_ioqueue_create2(pool, PJ_IOQUEUE_MAX_HANDLES, cfg, &ioque);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_ioqueue_create()", rc);
        status=-20; goto on_error;
    }

    // Init operation key.
    pj_ioqueue_op_key_init(&accept_op, sizeof(accept_op));

    // Register server socket and client socket.
    rc = pj_ioqueue_register_sock(pool, ioque, ssock, NULL, &test_cb, &skey);
    if (rc == PJ_SUCCESS)
        rc = pj_ioqueue_register_sock(pool, ioque, csock1, NULL, &test_cb, 
                                      &ckey1);
    else
        ckey1 = NULL;
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_ioqueue_register_sock()", rc);
        status=-23; goto on_error;
    }

    // Server socket listen().
    if (pj_sock_listen(ssock, 5)) {
        app_perror("...ERROR in pj_sock_listen()", rc);
        status=-25; goto on_error;
    }

    // Server socket accept()
    client_addr_len = sizeof(pj_sockaddr_in);
    status = pj_ioqueue_accept(skey, &accept_op, &csock0, 
                               &client_addr, &rmt_addr, &client_addr_len);
    if (status != PJ_EPENDING) {
        app_perror("...ERROR in pj_ioqueue_accept()", rc);
        status=-30; goto on_error;
    }
    if (status==PJ_EPENDING) {
        ++pending_op;
    }

    // Client socket connect()
    status = pj_ioqueue_connect(ckey1, &addr, sizeof(addr));
    if (status!=PJ_SUCCESS && status != PJ_EPENDING) {
        app_perror("...ERROR in pj_ioqueue_connect()", rc);
        status=-40; goto on_error;
    }
    if (status==PJ_EPENDING) {
        ++pending_op;
    }

    // Poll until connected
    callback_read_size = callback_write_size = 0;
    callback_accept_status = callback_connect_status = -2;
    callback_call_count = 0;

    callback_read_key = callback_write_key = 
        callback_accept_key = callback_connect_key = NULL;
    callback_accept_op = callback_read_op = callback_write_op = NULL;

    while (pending_op) {
        pj_time_val timeout = {1, 0};

#ifdef PJ_SYMBIAN
        callback_call_count = 0;
        pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
        status = callback_call_count;
#else
        status = pj_ioqueue_poll(ioque, &timeout);
#endif
        if (status > 0) {
            if (callback_accept_status != -2) {
                if (callback_accept_status != 0) {
                    status=-41; goto on_error;
                }
                if (callback_accept_key != skey) {
                    status=-42; goto on_error;
                }
                if (callback_accept_op != &accept_op) {
                    status=-43; goto on_error;
                }
                callback_accept_status = -2;
            }

            if (callback_connect_status != -2) {
                if (callback_connect_status != 0) {
                    status=-50; goto on_error;
                }
                if (callback_connect_key != ckey1) {
                    status=-51; goto on_error;
                }
                callback_connect_status = -2;
            }

            if (status > pending_op) {
                PJ_LOG(3,(THIS_FILE,
                          "...error: pj_ioqueue_poll() returned %d "
                          "(only expecting %d)",
                          status, pending_op));
                return -52;
            }
            pending_op -= status;
        }
    }

    // There's no pending operation.
    // When we poll the ioqueue, there must not be events.
    if (pending_op == 0) {
        unsigned i;

        for (i=0; i<10; ++i) {
            pj_time_val timeout = {0, 50};
#ifdef PJ_SYMBIAN
            status = pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
#else
            status = pj_ioqueue_poll(ioque, &timeout);
#endif
            if (status != 0) {
                status=-60; goto on_error;
            }
        }
    }

    // Check accepted socket.
    if (csock0 == PJ_INVALID_SOCKET) {
        status = -69;
        app_perror("...accept() error", pj_get_os_error());
        goto on_error;
    }

    // Register newly accepted socket.
    rc = pj_ioqueue_register_sock(pool, ioque, csock0, NULL, 
                                  &test_cb, &ckey0);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_ioqueue_register_sock", rc);
        status = -70;
        goto on_error;
    }

    // Test send and receive.
    t_elapsed.u32.lo = 0;
    status = send_recv_test(ioque, ckey0, ckey1, send_buf, 
                            recv_buf, bufsize, &t_elapsed);
    if (status != 0) {
        goto on_error;
    }

    // Success
    status = 0;

on_error:
    if (skey != NULL)
        pj_ioqueue_unregister(skey);
    else if (ssock != PJ_INVALID_SOCKET)
        pj_sock_close(ssock);
    
    if (ckey1 != NULL)
        pj_ioqueue_unregister(ckey1);
    else if (csock1 != PJ_INVALID_SOCKET)
        pj_sock_close(csock1);
    
    if (ckey0 != NULL)
        pj_ioqueue_unregister(ckey0);
    else if (csock0 != PJ_INVALID_SOCKET)
        pj_sock_close(csock0);
    
    if (ioque != NULL)
        pj_ioqueue_destroy(ioque);
    pj_pool_release(pool);
    return status;

}

/*
 * Compliance test for failed scenario.
 * In this case, the client connects to a non-existant service.
 */
static int compliance_test_1(const pj_ioqueue_cfg *cfg)
{
    pj_sock_t csock1=PJ_INVALID_SOCKET;
    pj_sock_t ssock=PJ_INVALID_SOCKET;
    pj_sockaddr_in addr;
    int addr_len;
    pj_uint16_t port;
    pj_pool_t *pool = NULL;
    pj_ioqueue_t *ioque = NULL;
    pj_ioqueue_key_t *ckey1 = NULL;
    pj_grp_lock_t *grp_lock = NULL;
    int status = -1;
    int pending_op = 0;
    pj_str_t s;
    pj_status_t rc;

    // Create pool.
    pool = pj_pool_create(mem, NULL, POOL_SIZE, 4000, NULL);

    // Create I/O Queue.
    rc = pj_ioqueue_create2(pool, PJ_IOQUEUE_MAX_HANDLES, cfg, &ioque);
    if (!ioque) {
        status=-20; goto on_error;
    }

#if CHECK_CONNECT_LOCK
    rc = pj_grp_lock_create(pool, NULL, &grp_lock);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_grp_lock_create()", rc);
        status=-22; goto on_error;
    }
    pj_grp_lock_add_ref(grp_lock);
#endif

    // Create client socket
    rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &csock1);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_sock_socket()", rc);
        status=-1; goto on_error;
    }

    /* A fixed port may be in use by a test running in parallel. Bind the
     * client so that it can't connect to itself, then connect to a free
     * port that differs from the client's. The port must not stay bound,
     * macOS doesn't refuse connections to a bound, non-listening socket.
     */
    rc = pj_sock_bind_in(csock1, 0, 0);
    if (rc == PJ_SUCCESS)
        rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &ssock);
    if (rc == PJ_SUCCESS)
        rc = pj_sock_bind_in(ssock, 0, 0);
    if (rc == PJ_SUCCESS) {
        addr_len = sizeof(addr);
        rc = pj_sock_getsockname(ssock, &addr, &addr_len);
    }
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in getting a free port", rc);
        status=-21; goto on_error;
    }
    port = pj_sockaddr_in_get_port(&addr);
    pj_sock_close(ssock);
    ssock = PJ_INVALID_SOCKET;
    pj_sockaddr_in_init(&addr, pj_cstr(&s, "127.0.0.1"), port);

    // Register client socket.
    rc = pj_ioqueue_register_sock2(pool, ioque, csock1, grp_lock, NULL,
                                   &test_cb, &ckey1);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_ioqueue_register_sock2()", rc);
        status=-23; goto on_error;
    }

#if CHECK_CONNECT_LOCK
    connect_lock_pool = pool;
    connect_grp_lock = grp_lock;
    connect_lock_held = -1;
#endif

    // Client socket connect()
    status = pj_ioqueue_connect(ckey1, &addr, sizeof(addr));
    if (status==PJ_SUCCESS) {
        // unexpectedly success!
        status = -30;
        goto on_error;
    }
    if (status != PJ_EPENDING) {
        // success
    } else {
        ++pending_op;
    }

    callback_connect_status = -2;
    callback_connect_key = NULL;

    // Poll until we've got result
    while (pending_op) {
        pj_time_val timeout = {1, 0};

#ifdef PJ_SYMBIAN
        callback_call_count = 0;
        pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
        status = callback_call_count;
#else
        status = pj_ioqueue_poll(ioque, &timeout);
#endif
        if (status > 0) {
            if (callback_connect_key==ckey1) {
                if (callback_connect_status == 0) {
                    // unexpectedly connected!
                    status = -50;
                    goto on_error;
                }
#if CHECK_CONNECT_LOCK
                if (connect_lock_held != 0) {
                    PJ_LOG(3,(THIS_FILE, "...error: connect callback %s",
                              connect_lock_held == 1 ?
                              "holds the key's group lock" :
                              "lock check failed"));
                    status = -51;
                    goto on_error;
                }
#endif
            }

            if (status > pending_op) {
                PJ_LOG(3,(THIS_FILE,
                          "...error: pj_ioqueue_poll() returned %d "
                          "(only expecting %d)",
                          status, pending_op));
                status = -552;
                goto on_error;
            }

            pending_op -= status;
            if (pending_op == 0) {
                status = 0;
            }
        }
    }

    // There's no pending operation.
    // When we poll the ioqueue, there must not be events.
    if (pending_op == 0) {
        unsigned i;

        for (i=0; i<10; ++i) {
            pj_time_val timeout = {0, 50};
#ifdef PJ_SYMBIAN
            status = pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
#else
            status = pj_ioqueue_poll(ioque, &timeout);
#endif
            if (status != 0) {
                status=-60; goto on_error;
            }
        }
    }

    // Success
    status = 0;

on_error:
#if CHECK_CONNECT_LOCK
    connect_grp_lock = NULL;
    connect_lock_pool = NULL;
#endif
    if (ckey1 != NULL)
        pj_ioqueue_unregister(ckey1);
    else if (csock1 != PJ_INVALID_SOCKET)
        pj_sock_close(csock1);
    if (ssock != PJ_INVALID_SOCKET)
        pj_sock_close(ssock);

    /* The IOCP key is only freed once its group lock is destroyed */
    if (grp_lock)
        pj_grp_lock_dec_ref(grp_lock);
    if (ioque != NULL)
        pj_ioqueue_destroy(ioque);
    pj_pool_release(pool);
    return status;
}


/*
 * Repeated connect/accept on the same listener socket.
 */
static int compliance_test_2(const pj_ioqueue_cfg *cfg)
{
#if defined(PJ_SYMBIAN) && PJ_SYMBIAN!=0
    enum { MAX_PAIR = 1, TEST_LOOP = 2 };
#else
    enum { MAX_PAIR = 4, TEST_LOOP = 2 };
#endif

    struct listener
    {
        pj_sock_t            sock;
        pj_ioqueue_key_t    *key;
        pj_sockaddr_in       addr;
        int                  addr_len;
    } listener;

    struct server
    {
        pj_sock_t            sock;
        pj_ioqueue_key_t    *key;
        pj_sockaddr_in       local_addr;
        pj_sockaddr_in       rem_addr;
        int                  rem_addr_len;
        pj_ioqueue_op_key_t  accept_op;
    } server[MAX_PAIR];

    struct client
    {
        pj_sock_t            sock;
        pj_ioqueue_key_t    *key;
    } client[MAX_PAIR];

    pj_pool_t *pool = NULL;
    char *send_buf, *recv_buf;
    pj_ioqueue_t *ioque = NULL;
    unsigned i, bufsize = BUF_MIN_SIZE;
    int status;
    int test_loop, pending_op = 0;
    pj_timestamp t_elapsed;
    pj_str_t s;
    pj_status_t rc;

    listener.sock = PJ_INVALID_SOCKET;
    listener.key = NULL;
    
    for (i=0; i<MAX_PAIR; ++i) {
        server[i].sock = PJ_INVALID_SOCKET;
        server[i].key = NULL;
    }
    
    for (i=0; i<MAX_PAIR; ++i) {
        client[i].sock = PJ_INVALID_SOCKET;
        client[i].key = NULL;   
    }
    
    // Create pool.
    pool = pj_pool_create(mem, NULL, POOL_SIZE, 4000, NULL);


    // Create I/O Queue.
    rc = pj_ioqueue_create2(pool, PJ_IOQUEUE_MAX_HANDLES, cfg, &ioque);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_ioqueue_create()", rc);
        return -10;
    }


    // Allocate buffers for send and receive.
    send_buf = (char*)pj_pool_alloc(pool, bufsize);
    recv_buf = (char*)pj_pool_alloc(pool, bufsize);

    // Create listener socket
    rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &listener.sock);
    if (rc != PJ_SUCCESS) {
        app_perror("...error creating socket", rc);
        status=-20; goto on_error;
    }

    // Bind listener socket.
    pj_sockaddr_in_init(&listener.addr, 0, 0);
    if ((rc=pj_sock_bind(listener.sock, &listener.addr, sizeof(listener.addr))) != 0 ) {
        app_perror("...bind error", rc);
        status=-30; goto on_error;
    }

    // Get listener address.
    listener.addr_len = sizeof(listener.addr);
    rc = pj_sock_getsockname(listener.sock, &listener.addr, &listener.addr_len);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR in pj_sock_getsockname()", rc);
        status=-40; goto on_error;
    }
    listener.addr.sin_addr = pj_inet_addr(pj_cstr(&s, "127.0.0.1"));


    // Register listener socket.
    rc = pj_ioqueue_register_sock(pool, ioque, listener.sock, NULL, &test_cb, 
                                  &listener.key);
    if (rc != PJ_SUCCESS) {
        app_perror("...ERROR", rc);
        status=-50; goto on_error;
    }


    // Listener socket listen().
    if (pj_sock_listen(listener.sock, 5)) {
        app_perror("...ERROR in pj_sock_listen()", rc);
        status=-60; goto on_error;
    }


    for (test_loop=0; test_loop < TEST_LOOP; ++test_loop) {
        // Client connect and server accept.
        for (i=0; i<MAX_PAIR; ++i) {
            rc = pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &client[i].sock);
            if (rc != PJ_SUCCESS) {
                app_perror("...error creating socket", rc);
                status=-70; goto on_error;
            }

            rc = pj_ioqueue_register_sock(pool, ioque, client[i].sock, NULL, 
                                          &test_cb, &client[i].key);
            if (rc != PJ_SUCCESS) {
                app_perror("...error ", rc);
                status=-80; goto on_error;
            }

            // Server socket accept()
            pj_ioqueue_op_key_init(&server[i].accept_op, 
                                   sizeof(server[i].accept_op));
            server[i].rem_addr_len = sizeof(pj_sockaddr_in);
            status = pj_ioqueue_accept(listener.key, &server[i].accept_op, 
                                       &server[i].sock, &server[i].local_addr, 
                                       &server[i].rem_addr, 
                                       &server[i].rem_addr_len);
            if (status!=PJ_SUCCESS && status != PJ_EPENDING) {
                app_perror("...ERROR in pj_ioqueue_accept()", rc);
                status=-90; goto on_error;
            }
            if (status==PJ_EPENDING) {
                ++pending_op;
            }


            // Client socket connect()
            status = pj_ioqueue_connect(client[i].key, &listener.addr, 
                                        sizeof(listener.addr));
            if (status!=PJ_SUCCESS && status != PJ_EPENDING) {
                app_perror("...ERROR in pj_ioqueue_connect()", rc);
                status=-100; goto on_error;
            }
            if (status==PJ_EPENDING) {
                ++pending_op;
            }

            // Poll until connection of this pair established
            while (pending_op) {
                pj_time_val timeout = {1, 0};

#ifdef PJ_SYMBIAN
                status = pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
#else
                status = pj_ioqueue_poll(ioque, &timeout);
#endif
                if (status > 0) {
                    if (status > pending_op) {
                        PJ_LOG(3,(THIS_FILE,
                                  "...error: pj_ioqueue_poll() returned %d "
                                  "(only expecting %d)",
                                  status, pending_op));
                        return -110;
                    }
                    pending_op -= status;

                    if (pending_op == 0) {
                        status = 0;
                    }
                }
            }
        }

        // There's no pending operation.
        // When we poll the ioqueue, there must not be events.
        if (pending_op == 0) {
            for (i=0; i<10; ++i) {
                pj_time_val timeout = {0, 50};
#ifdef PJ_SYMBIAN
                status = pj_symbianos_poll(-1, PJ_TIME_VAL_MSEC(timeout));
#else
                status = pj_ioqueue_poll(ioque, &timeout);
#endif
                if (status != 0) {
                    status=-120; goto on_error;
                }
            }
        }

        for (i=0; i<MAX_PAIR; ++i) {
            // Check server socket.
            if (server[i].sock == PJ_INVALID_SOCKET) {
                status = -130;
                app_perror("...accept() error", pj_get_os_error());
                goto on_error;
            }

            // Check addresses
            if (server[i].local_addr.sin_family != pj_AF_INET() ||
                server[i].local_addr.sin_addr.s_addr == 0 ||
                server[i].local_addr.sin_port == 0)
            {
                app_perror("...ERROR address not set", rc);
                status = -140;
                goto on_error;
            }

            if (server[i].rem_addr.sin_family != pj_AF_INET() ||
                server[i].rem_addr.sin_addr.s_addr == 0 ||
                server[i].rem_addr.sin_port == 0)
            {
                app_perror("...ERROR address not set", rc);
                status = -150;
                goto on_error;
            }


            // Register newly accepted socket.
            rc = pj_ioqueue_register_sock(pool, ioque, server[i].sock, NULL,
                                          &test_cb, &server[i].key);
            if (rc != PJ_SUCCESS) {
                app_perror("...ERROR in pj_ioqueue_register_sock", rc);
                status = -160;
                goto on_error;
            }

            // Test send and receive.
            t_elapsed.u32.lo = 0;
            status = send_recv_test(ioque, server[i].key, client[i].key, 
                                    send_buf, recv_buf, bufsize, &t_elapsed);
            if (status != 0) {
                goto on_error;
            }
        }

        // Success
        status = 0;

        for (i=0; i<MAX_PAIR; ++i) {
            if (server[i].key != NULL) {
                pj_ioqueue_unregister(server[i].key);
                server[i].key = NULL;
                server[i].sock = PJ_INVALID_SOCKET;
            } else if (server[i].sock != PJ_INVALID_SOCKET) {
                pj_sock_close(server[i].sock);
                server[i].sock = PJ_INVALID_SOCKET;
            }

            if (client[i].key != NULL) {
                pj_ioqueue_unregister(client[i].key);
                client[i].key = NULL;
                client[i].sock = PJ_INVALID_SOCKET;
            } else if (client[i].sock != PJ_INVALID_SOCKET) {
                pj_sock_close(client[i].sock);
                client[i].sock = PJ_INVALID_SOCKET;
            }
        }
    }

    status = 0;

on_error:
    for (i=0; i<MAX_PAIR; ++i) {
        if (server[i].key != NULL) {
            pj_ioqueue_unregister(server[i].key);
            server[i].key = NULL;
            server[i].sock = PJ_INVALID_SOCKET;
        } else if (server[i].sock != PJ_INVALID_SOCKET) {
            pj_sock_close(server[i].sock);
            server[i].sock = PJ_INVALID_SOCKET;
        }

        if (client[i].key != NULL) {
            pj_ioqueue_unregister(client[i].key);
            client[i].key = NULL;
            client[i].sock = PJ_INVALID_SOCKET;
        } else if (client[i].sock != PJ_INVALID_SOCKET) {
            pj_sock_close(client[i].sock);
            client[i].sock = PJ_INVALID_SOCKET;
        }
    }

    if (listener.key) {
        pj_ioqueue_unregister(listener.key);
        listener.key = NULL;
    } else if (listener.sock != PJ_INVALID_SOCKET) {
        pj_sock_close(listener.sock);
        listener.sock = PJ_INVALID_SOCKET;
    }

    if (ioque != NULL)
        pj_ioqueue_destroy(ioque);
    pj_pool_release(pool);
    return status;

}


#define TEST_SELECT_CONNECT_ORDER \
    (PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_SELECT && PJ_HAS_THREADS && \
     PJ_HAS_EVENT_OBJ && !PJ_IOQUEUE_FAST_TRACK && \
     PJ_IOQUEUE_MAX_EVENTS_IN_SINGLE_POLL == 1 && PJ_IOQUEUE_MAX_HANDLES > 1)

#if TEST_SELECT_CONNECT_ORDER

struct select_connect_test
{
    pj_ioqueue_t *ioqueue;
    pj_ioqueue_key_t *client_key;
    pj_sockaddr_in address;
    pj_event_t *poll_done;
    pj_status_t connect_status;
    int poll_result;
    unsigned event_count;
    char events[3];
};

static void record_connect_event(struct select_connect_test *test, char event)
{
    if (test->event_count < PJ_ARRAY_SIZE(test->events))
        test->events[test->event_count] = event;
    ++test->event_count;
}

static void select_on_connect(pj_ioqueue_key_t *key, pj_status_t status)
{
    struct select_connect_test *test = pj_ioqueue_get_user_data(key);

    record_connect_event(test, status == PJ_SUCCESS ? 'C' : 'E');
}

static void select_on_read(pj_ioqueue_key_t *key, pj_ioqueue_op_key_t *op_key,
                           pj_ssize_t bytes_read)
{
    struct select_connect_test *test = pj_ioqueue_get_user_data(key);
    char event = key == test->client_key ? 'R' : 'N';

    PJ_UNUSED_ARG(op_key);
    record_connect_event(test, bytes_read == 1 ? event : 'E');
}

static int select_start_connect(void *arg)
{
    struct select_connect_test *test = arg;

    test->connect_status = pj_ioqueue_connect(test->client_key, &test->address,
                                              sizeof(test->address));
    return 0;
}

static int select_poll_locked_key(void *arg)
{
    const pj_time_val timeout = {2, 0};
    struct select_connect_test *test = arg;

    test->poll_result = pj_ioqueue_poll(test->ioqueue, &timeout);
    return pj_event_set(test->poll_done);
}

static pj_bool_t select_wait_ready(pj_sock_t sock, pj_bool_t writable)
{
    const pj_time_val timeout = {2, 0};
    pj_fd_set_t read_fds, write_fds;

    PJ_FD_ZERO(&read_fds);
    PJ_FD_SET(sock, &read_fds);
    if (pj_sock_select((int)(sock + 1), &read_fds, NULL, NULL, &timeout) != 1)
        return PJ_FALSE;
    if (!writable)
        return PJ_TRUE;

    /* A writable socket must not cut short the wait for incoming data. */
    PJ_FD_ZERO(&write_fds);
    PJ_FD_SET(sock, &write_fds);
    return pj_sock_select((int)(sock + 1), NULL, &write_fds, NULL,
                          &timeout) == 1;
}

static int select_connect_order_test(pj_bool_t defer_read)
{
    const pj_str_t loopback = pj_str("127.0.0.1");
    const pj_time_val timeout = {2, 0};
    const char *expected = defer_read ? "CR" : "NCR";
    const char *description = defer_read ? "connect before deferred read" :
                                          "advance past pending connect";
    const char sent = 'x';
    const pj_ioqueue_callback cb = { &select_on_read, NULL, NULL,
                                     &select_on_connect };
    struct select_connect_test test;
    pj_pool_t *pool = pj_pool_create(mem, "select_connect", 4096, 4096, NULL);
    pj_ioqueue_key_t *key, *next_key = NULL;
    pj_ioqueue_op_key_t read_op, write_op, next_read_op;
    pj_sock_t listener = PJ_INVALID_SOCKET, peer = PJ_INVALID_SOCKET;
    pj_sock_t client = PJ_INVALID_SOCKET, next_sock = PJ_INVALID_SOCKET;
    pj_sock_t next_peer = PJ_INVALID_SOCKET;
    pj_thread_t *connector = NULL, *poller = NULL;
    pj_bool_t client_locked = PJ_FALSE;
    pj_ssize_t size = 1;
    int addr_len = sizeof(test.address), result = -1;
    char received = 0, next_received = 0;
    unsigned i;

    PJ_LOG(3, (THIS_FILE, "..select TCP: %s", description));
    pj_bzero(&test, sizeof(test));
    PJ_TEST_NOT_NULL(pool, NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 2, &test.ioqueue), NULL,
                    goto cleanup);
    PJ_TEST_SUCCESS(pj_event_create(pool, "poll_done", PJ_FALSE, PJ_FALSE,
                                    &test.poll_done), NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_sockaddr_in_init(&test.address, &loopback, 0), NULL,
                    goto cleanup);
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                   &listener), NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_sock_bind(listener, &test.address, addr_len), NULL,
                    goto cleanup);
    PJ_TEST_SUCCESS(pj_sock_getsockname(listener, &test.address, &addr_len),
                    NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_sock_listen(listener, 1), NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0, &client),
                    NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_ioqueue_register_sock(pool, test.ioqueue, client, &test,
                                             &cb, &key), NULL,
                    goto cleanup);
    test.client_key = key;
    pj_ioqueue_op_key_init(&read_op, sizeof(read_op));
    PJ_TEST_EQ(pj_ioqueue_recv(test.client_key, &read_op, &received, &size,
                               PJ_IOQUEUE_ALWAYS_ASYNC), PJ_EPENDING, NULL,
               goto cleanup);

    if (defer_read) {
        pj_ioqueue_op_key_init(&write_op, sizeof(write_op));
        size = 1;
        PJ_TEST_EQ(pj_ioqueue_send(test.client_key, &write_op, &sent, &size, 0),
                   PJ_EPENDING, "queue a write before connecting",
                   goto cleanup);
    } else {
        PJ_TEST_SUCCESS(app_socketpair(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                       &next_sock, &next_peer), NULL,
                        goto cleanup);
        PJ_TEST_SUCCESS(pj_ioqueue_register_sock(pool, test.ioqueue, next_sock,
                                                 &test, &cb, &key), NULL,
                        goto cleanup);
        next_key = key;
        pj_ioqueue_op_key_init(&next_read_op, sizeof(next_read_op));
        size = 1;
        PJ_TEST_EQ(pj_ioqueue_recv(next_key, &next_read_op, &next_received,
                                   &size, PJ_IOQUEUE_ALWAYS_ASYNC), PJ_EPENDING,
                   NULL, goto cleanup);
        select_start_connect(&test);
        PJ_TEST_TRUE(test.connect_status == PJ_EPENDING ||
                     test.connect_status == PJ_SUCCESS, NULL, goto cleanup);
    }

    PJ_TEST_SUCCESS(pj_ioqueue_lock_key(test.client_key), NULL, goto cleanup);
    client_locked = PJ_TRUE;
    if (defer_read) {
        /* The native connection can complete while the connector waits to
         * mark the key as connecting. Poll the queued write in that window
         * to defer the read without dispatching either event.
         */
        PJ_TEST_SUCCESS(pj_thread_create(pool, "tcp_connect",
                                         &select_start_connect, &test, 0, 0,
                                         &connector), NULL, goto cleanup);
    }
    PJ_TEST_TRUE(select_wait_ready(listener, PJ_FALSE), "listener ready",
                 goto cleanup);
    PJ_TEST_SUCCESS(pj_sock_accept(listener, &peer, NULL, NULL), NULL,
                    goto cleanup);
    size = 1;
    PJ_TEST_SUCCESS(pj_sock_send(peer, &sent, &size, 0), NULL, goto cleanup);
    PJ_TEST_EQ(size, 1, NULL, goto cleanup);
    PJ_TEST_TRUE(select_wait_ready(client, PJ_TRUE), "client read/write ready",
                 goto cleanup);

    PJ_TEST_SUCCESS(pj_thread_create(pool, "tcp_poll", &select_poll_locked_key,
                                     &test, 0, 0, &poller), NULL, goto cleanup);
    PJ_TEST_SUCCESS(pj_event_timedwait(test.poll_done, 5000), "locked poll",
                    goto cleanup);
    PJ_TEST_EQ(test.poll_result, 0, "locked key must not dispatch",
               goto cleanup);
    PJ_TEST_SUCCESS(pj_ioqueue_unlock_key(test.client_key), NULL, goto cleanup);
    client_locked = PJ_FALSE;

    if (connector) {
        PJ_TEST_SUCCESS(pj_thread_join(connector), NULL, goto cleanup);
        pj_thread_destroy(connector);
        connector = NULL;
    }
    if (test.connect_status == PJ_SUCCESS) {
        PJ_LOG(3, (THIS_FILE, "..select TCP: synchronous connect, skipping %s",
                   description));
        result = 0;
        goto cleanup;
    }
    PJ_TEST_EQ(test.connect_status, PJ_EPENDING, "connect is pending",
               goto cleanup);

    if (!defer_read) {
        /* Make the next key ready after the blocked connect reached the
         * budget boundary, so the next poll checks where the scan resumed.
         */
        size = 1;
        PJ_TEST_SUCCESS(pj_sock_send(next_peer, &sent, &size, 0), NULL,
                        goto cleanup);
        PJ_TEST_EQ(size, 1, NULL, goto cleanup);
        PJ_TEST_TRUE(select_wait_ready(next_sock, PJ_FALSE), "next key ready",
                     goto cleanup);
    }

    for (i = 0; expected[i]; ++i) {
        PJ_TEST_EQ(pj_ioqueue_poll(test.ioqueue, &timeout), 1, description,
                   goto cleanup);
        PJ_TEST_EQ(test.event_count, i + 1, description, goto cleanup);
        PJ_TEST_EQ(test.events[i], expected[i], description, goto cleanup);
    }
    PJ_TEST_EQ(received, sent, "client payload", goto cleanup);
    if (!defer_read)
        PJ_TEST_EQ(next_received, sent, "next key payload", goto cleanup);
    result = 0;

cleanup:
    if (client_locked)
        pj_ioqueue_unlock_key(test.client_key);
    if (poller) {
        pj_thread_join(poller);
        pj_thread_destroy(poller);
    }
    if (connector) {
        pj_thread_join(connector);
        pj_thread_destroy(connector);
    }
    if (test.client_key)
        pj_ioqueue_unregister(test.client_key);
    else if (client != PJ_INVALID_SOCKET)
        pj_sock_close(client);
    if (next_key)
        pj_ioqueue_unregister(next_key);
    else if (next_sock != PJ_INVALID_SOCKET)
        pj_sock_close(next_sock);
    if (next_peer != PJ_INVALID_SOCKET)
        pj_sock_close(next_peer);
    if (peer != PJ_INVALID_SOCKET)
        pj_sock_close(peer);
    if (listener != PJ_INVALID_SOCKET)
        pj_sock_close(listener);
    if (test.ioqueue)
        pj_ioqueue_destroy(test.ioqueue);
    if (test.poll_done)
        pj_event_destroy(test.poll_done);
    if (pool)
        pj_pool_release(pool);
    return result;
}

#endif


#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_IOCP
/*
 * Destroy an ioqueue while keys are still connecting. The event objects of
 * these connects must be closed as well.
 */
static int connect_destroy_round(const pj_sockaddr_in *addr, unsigned count)
{
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_ioqueue_callback cb;
    unsigned i;
    int rc = 0;

    pool = pj_pool_create(mem, "conndestroy", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -690);
    pj_bzero(&cb, sizeof(cb));
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, count, &ioqueue), NULL,
                    { rc = -691; goto on_return; });

    for (i = 0; i < count; ++i) {
        pj_ioqueue_key_t *key;
        pj_sock_t sock;
        pj_status_t status;

        PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                       &sock),
                        NULL, { rc = -692; goto on_return; });
        status = pj_ioqueue_register_sock(pool, ioqueue, sock, NULL, &cb,
                                          &key);
        if (status != PJ_SUCCESS)
            pj_sock_close(sock);
        PJ_TEST_SUCCESS(status, NULL, { rc = -693; goto on_return; });
        PJ_TEST_EQ(pj_ioqueue_connect(key, addr, sizeof(*addr)), PJ_EPENDING,
                   NULL, { rc = -694; goto on_return; });
    }

on_return:
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return rc;
}

/* Counts the handles of the process, so no other test may run meanwhile */
int tcp_ioqueue_destroy_test(void)
{
    enum { CONNECT_CNT = 50 };
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_sock_t server = PJ_INVALID_SOCKET;
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    DWORD before, after;
    int i, rc = 0;

    /* This port is bound only, so it refuses the connects */
    pj_sockaddr_in_init(&addr, &loopback, 0);
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                   &server),
                    NULL, return -695);
    PJ_TEST_SUCCESS(pj_sock_bind(server, &addr, sizeof(addr)), NULL,
                    { rc = -696; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_getsockname(server, &addr, &addr_len), NULL,
                    { rc = -697; goto on_return; });

    /* The first round may open handles that the system keeps */
    for (i = 0; i < 2; ++i) {
        PJ_TEST_TRUE(GetProcessHandleCount(GetCurrentProcess(), &before),
                     NULL, { rc = -698; goto on_return; });
        rc = connect_destroy_round(&addr, CONNECT_CNT);
        if (rc != 0)
            goto on_return;
    }
    PJ_TEST_TRUE(GetProcessHandleCount(GetCurrentProcess(), &after), NULL,
                 { rc = -699; goto on_return; });
    PJ_TEST_LT(after, before + CONNECT_CNT/2, "event handles are leaked",
               rc = -700);

on_return:
    pj_sock_close(server);
    return rc;
}
#endif


static int tcp_ioqueue_test_impl(const pj_ioqueue_cfg *cfg)
{
    int status;
    char title[64];

    pj_ansi_snprintf(title, sizeof(title), "%s (concur:%d, epoll_flags:0x%x)",
                     pj_ioqueue_name(), cfg->default_concurrency,
                     cfg->epoll_flags);

    PJ_LOG(3, (THIS_FILE, "..%s compliance test 0 (success scenario)",
               title));
    if ((status=compliance_test_0(cfg)) != 0) {
        PJ_LOG(1, (THIS_FILE, "....FAILED (status=%d)\n", status));
        return status;
    }
    PJ_LOG(3, (THIS_FILE, "..%s compliance test 1 (failed scenario)",
               title));
    if ((status=compliance_test_1(cfg)) != 0) {
        PJ_LOG(1, (THIS_FILE, "....FAILED (status=%d)\n", status));
        return status;
    }

    PJ_LOG(3, (THIS_FILE, "..%s compliance test 2 (repeated accept)",
               title));
    if ((status=compliance_test_2(cfg)) != 0) {
        PJ_LOG(1, (THIS_FILE, "....FAILED (status=%d)\n", status));
        return status;
    }

    return 0;
}

#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_IOCP
/*
 * A socket is unregistered after its connect() has completed, but before the
 * completion has been polled. The next connect() must still report its own
 * result.
 */
static void unreg_connect_cb(pj_ioqueue_key_t *key, pj_status_t status)
{
    *(pj_status_t*)pj_ioqueue_get_user_data(key) = status;
}

static int unreg_connect_test(void)
{
    enum { TIMEOUT_MSEC = 10000, CONNREFUSED = 10061 /* WSAECONNREFUSED */ };
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_pool_t *pool;
    pj_ioqueue_t *ioqueue = NULL;
    pj_ioqueue_callback cb;
    /* One port accepts connections. The other one is bound only, so it
     * refuses them.
     */
    pj_sock_t server[2] = { PJ_INVALID_SOCKET, PJ_INVALID_SOCKET };
    pj_status_t result[2] = { PJ_EPENDING, PJ_EPENDING };
    pj_timestamp start, now;
    int i, rc = 0;

    PJ_LOG(3,(THIS_FILE, "..testing connect after unregistering a socket"));

    pool = pj_pool_create(mem, "unregconn", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -2000);
    pj_bzero(&cb, sizeof(cb));
    cb.on_connect_complete = &unreg_connect_cb;
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, 2, &ioqueue), NULL,
                    { rc = -2010; goto on_return; });

    for (i = 0; i < 2; ++i) {
        pj_sockaddr_in addr;
        int addr_len = sizeof(addr);
        pj_ioqueue_key_t *key;
        pj_sock_t sock;
        pj_status_t status;

        pj_sockaddr_in_init(&addr, &loopback, 0);
        PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                       &server[i]),
                        NULL, { rc = -2020; goto on_return; });
        PJ_TEST_SUCCESS(pj_sock_bind(server[i], &addr, sizeof(addr)),
                        NULL, { rc = -2030; goto on_return; });
        PJ_TEST_SUCCESS(pj_sock_getsockname(server[i], &addr, &addr_len),
                        NULL, { rc = -2040; goto on_return; });
        if (i == 0) {
            PJ_TEST_SUCCESS(pj_sock_listen(server[i], 5), NULL,
                            { rc = -2050; goto on_return; });
        }

        PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_STREAM(), 0,
                                       &sock),
                        NULL, { rc = -2060; goto on_return; });
        status = pj_ioqueue_register_sock(pool, ioqueue, sock, &result[i],
                                          &cb, &key);
        if (status != PJ_SUCCESS)
            pj_sock_close(sock);
        PJ_TEST_SUCCESS(status, NULL, { rc = -2070; goto on_return; });

        status = pj_ioqueue_connect(key, &addr, sizeof(addr));
        /* Only a pending connect uses an event */
        PJ_TEST_EQ(status, PJ_EPENDING, "connect is not pending",
                   { rc = -2072; goto on_return; });

        pj_get_timestamp(&start);
        if (i == 0) {
            WSANETWORKEVENTS events;

            /* Wait until the event is set, but do not poll the ioqueue. A
             * writable socket would not be enough, the event can follow a
             * little later. Without an event object, this call does not
             * reset the event.
             */
            for (;;) {
                pj_bzero(&events, sizeof(events));
                PJ_TEST_EQ(WSAEnumNetworkEvents(sock, NULL, &events), 0, NULL,
                           { rc = -2074; goto on_return; });
                if (events.lNetworkEvents & FD_CONNECT)
                    break;
                pj_get_timestamp(&now);
                PJ_TEST_LT(pj_elapsed_msec(&start, &now), TIMEOUT_MSEC,
                           "first connect does not complete",
                           { rc = -2076; goto on_return; });
                pj_thread_sleep(1);
            }
            PJ_TEST_EQ(result[0], PJ_EPENDING, "unexpected callback",
                       { rc = -2078; goto on_return; });
        } else {
            do {
                pj_time_val delay = { 0, 10 };
                pj_ioqueue_poll(ioqueue, &delay);
                pj_get_timestamp(&now);
            } while (result[i] == PJ_EPENDING &&
                     pj_elapsed_msec(&start, &now) < TIMEOUT_MSEC);
        }
        pj_ioqueue_unregister(key);
    }

    PJ_TEST_EQ(result[1], PJ_STATUS_FROM_OS(CONNREFUSED),
               "wrong connect status", rc = -2080);

on_return:
    for (i = 0; i < 2; ++i) {
        if (server[i] != PJ_INVALID_SOCKET)
            pj_sock_close(server[i]);
    }
    if (ioqueue)
        pj_ioqueue_destroy(ioqueue);
    pj_pool_release(pool);
    return rc;
}
#endif

int tcp_ioqueue_test()
{
    pj_ioqueue_epoll_flag epoll_flags[] = {
        PJ_IOQUEUE_EPOLL_AUTO,
#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_EPOLL
        PJ_IOQUEUE_EPOLL_EXCLUSIVE,
        PJ_IOQUEUE_EPOLL_ONESHOT,
        0
#endif
    };
    pj_bool_t concurs[] = { PJ_TRUE, PJ_FALSE };
    int i, rc;

#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_IOCP
    if ((rc=unreg_connect_test()) != 0)
        return rc;
#endif

#if TEST_SELECT_CONNECT_ORDER
    rc = select_connect_order_test(PJ_TRUE);
    if (rc != 0)
        return rc;
    rc = select_connect_order_test(PJ_FALSE);
    if (rc != 0)
        return rc;
#endif

    for (i=0; i<(int)PJ_ARRAY_SIZE(epoll_flags); ++i) {
        pj_ioqueue_cfg cfg;

        pj_ioqueue_cfg_default(&cfg);
        cfg.epoll_flags = epoll_flags[i];

        PJ_LOG(3, (THIS_FILE, "..%s TCP compliance test, epoll_flags=0x%x",
                   pj_ioqueue_name(), cfg.epoll_flags));

        rc = tcp_ioqueue_test_impl(&cfg);
        if (rc != 0)
            return rc;
    }

    for (i=0; i<(int)PJ_ARRAY_SIZE(concurs); ++i) {
        pj_ioqueue_cfg cfg;

        pj_ioqueue_cfg_default(&cfg);
        cfg.default_concurrency = concurs[i];

        PJ_LOG(3, (THIS_FILE, "..%s TCP compliance test, concurrency=%d",
                   pj_ioqueue_name(), cfg.default_concurrency));

        rc = tcp_ioqueue_test_impl(&cfg);
        if (rc != 0)
            return rc;
    }

    return 0;
}

#endif  /* PJ_HAS_TCP */


#else
/* To prevent warning about "translation unit is empty"
 * when this test is disabled. 
 */
int dummy_uiq_tcp;
#endif  /* INCLUDE_TCP_IOQUEUE_TEST */


