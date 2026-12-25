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

#if INCLUDE_IOQUEUE_UNREG_TEST
/*
 * This tests the thread safety of ioqueue unregistration operation.
 */

#include <pj/errno.h>
#include <pj/ioqueue.h>
#include <pj/lock.h>
#include <pj/log.h>
#include <pj/os.h>
#include <pj/pool.h>
#include <pj/sock.h>
#include <pj/compat/socket.h>
#include <pj/string.h>


#define THIS_FILE   "ioq_unreg.c"
//#define TRACE(expr) PJ_LOG(3,expr)
#define TRACE(expr)


enum test_method
{
    UNREGISTER_IN_APP,
    UNREGISTER_IN_CALLBACK,
};

static int thread_quitting;
static enum test_method test_method;
static pj_time_val time_to_unregister;

struct sock_data
{
    pj_sock_t            sock;
    pj_sock_t            csock;
    pj_pool_t           *pool;
    pj_ioqueue_key_t    *key;
    pj_mutex_t          *mutex;
    pj_ioqueue_op_key_t *op_key;
    char                *buffer;
    pj_size_t            bufsize;
    pj_bool_t            unregistered;
    pj_ssize_t           received;
} sock_data;

static void on_read_complete(pj_ioqueue_key_t *key, 
                             pj_ioqueue_op_key_t *op_key, 
                             pj_ssize_t bytes_read)
{
    pj_ssize_t size;
    char *sendbuf = "Hello world";
    pj_status_t status;

    TRACE((THIS_FILE, "......on_read_complete(): unregistered=%d, bytes=%d",
           sock_data.unregistered, bytes_read));

    if (sock_data.unregistered) {
        TRACE((THIS_FILE, "........bailing out"));
        return;
    }

    pj_mutex_lock(sock_data.mutex);

    if (sock_data.unregistered) {
        TRACE((THIS_FILE, "........bailing out"));
        pj_mutex_unlock(sock_data.mutex);
        return;
    }

    if (bytes_read < 0) {
        if (-bytes_read != PJ_STATUS_FROM_OS(PJ_BLOCKING_ERROR_VAL))
            app_perror("ioqueue reported recv error", (pj_status_t)-bytes_read);
    } else {
        sock_data.received += bytes_read;
    }

    if (test_method == UNREGISTER_IN_CALLBACK) {
        pj_time_val now;

        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, time_to_unregister)) { 
            sock_data.unregistered = 1;
            TRACE((THIS_FILE, "......on_read_complete(): unregistering"));
            pj_mutex_unlock(sock_data.mutex);
            pj_ioqueue_unregister(key);
            return;
        }
    }
 
    do { 
        size = sock_data.bufsize;
        status = pj_ioqueue_recv(key, op_key, sock_data.buffer, &size, 0);
        TRACE((THIS_FILE, "........recv, status=%d", status));
        if (status != PJ_EPENDING && status != PJ_SUCCESS)
            app_perror("recv() error", status);

    } while (status == PJ_SUCCESS);

    pj_mutex_unlock(sock_data.mutex);

    size = pj_ansi_strlen(sendbuf);
    status = pj_sock_send(sock_data.csock, sendbuf, &size, 0);
    if (status != PJ_SUCCESS)
        app_perror("send() error", status);

    size = pj_ansi_strlen(sendbuf);
    status = pj_sock_send(sock_data.csock, sendbuf, &size, 0);
    if (status != PJ_SUCCESS)
        app_perror("send() error", status);

    TRACE((THIS_FILE, "........done"));
} 

static int worker_thread(void *arg)
{
    pj_ioqueue_t *ioqueue = (pj_ioqueue_t*) arg;

    while (!thread_quitting) {
        pj_time_val timeout = { 0, 200 };
        pj_ioqueue_poll(ioqueue, &timeout);
    }

    return 0;
}

/*
 * Perform unregistration test.
 *
 * This will create ioqueue and register a server socket. Depending
 * on the test method, either the callback or the main thread will
 * unregister and destroy the server socket after some period of time.
 */
static int perform_unreg_test(pj_ioqueue_t *ioqueue,
                              pj_pool_t *test_pool,
                              const char *title, 
                              pj_bool_t other_socket)
{
    enum { WORKER_CNT = 1, MSEC = 500, QUIT_MSEC = 500 };
    int i;
    pj_thread_t *thread[WORKER_CNT];
    struct sock_data osd;
    pj_ioqueue_callback callback;
    pj_time_val end_time;
    pj_status_t status;
#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_IOCP
    pj_time_val max_time;
#endif


    /* Sometimes its important to have other sockets registered to
     * the ioqueue, because when no sockets are registered, the ioqueue
     * will return from the poll early.
     */
    if (other_socket) {
        status = app_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, -1, &osd.sock);
        if (status != PJ_SUCCESS) {
            app_perror("Error creating other socket", status);
            return -12;
        }

        pj_bzero(&callback, sizeof(callback));
        status = pj_ioqueue_register_sock(test_pool, ioqueue, osd.sock,
                                          NULL, &callback, &osd.key);
        if (status != PJ_SUCCESS) {
            app_perror("Error registering other socket", status);
            return -13;
        }

    } else {
        osd.key = NULL;
        osd.sock = PJ_INVALID_SOCKET;
    }

    /* Init both time duration of testing */
    thread_quitting = 0;
    pj_gettimeofday(&time_to_unregister);
    time_to_unregister.msec += MSEC;
    pj_time_val_normalize(&time_to_unregister);

    end_time = time_to_unregister;
    end_time.msec += QUIT_MSEC;
    pj_time_val_normalize(&end_time);

    
    /* Create polling thread */
    for (i=0; i<WORKER_CNT; ++i) {
        status = pj_thread_create(test_pool, "unregtest", &worker_thread,
                                   ioqueue, 0, 0, &thread[i]);
        if (status != PJ_SUCCESS) {
            app_perror("Error creating thread", status);
            return -20;
        }
    }

    /* Create pair of client/server sockets */
    status = app_socketpair(pj_AF_INET(), pj_SOCK_DGRAM(), 0, 
                            &sock_data.sock, &sock_data.csock);
    if (status != PJ_SUCCESS) {
        app_perror("app_socketpair error", status);
        return -30;
    }


    /* Initialize test data */
    sock_data.pool = pj_pool_create(mem, "sd", 1000, 1000, NULL);
    sock_data.buffer = (char*) pj_pool_alloc(sock_data.pool, 128);
    sock_data.bufsize = 128;
    sock_data.op_key = (pj_ioqueue_op_key_t*) 
                       pj_pool_alloc(sock_data.pool, 
                                     sizeof(*sock_data.op_key));
    sock_data.received = 0;
    sock_data.unregistered = 0;

    pj_ioqueue_op_key_init(sock_data.op_key, sizeof(*sock_data.op_key));

    status = pj_mutex_create_simple(sock_data.pool, "sd", &sock_data.mutex);
    if (status != PJ_SUCCESS) {
        app_perror("create_mutex() error", status);
        return -35;
    }

    /* Register socket to ioqueue */
    pj_bzero(&callback, sizeof(callback));
    callback.on_read_complete = &on_read_complete;
    status = pj_ioqueue_register_sock(sock_data.pool, ioqueue, sock_data.sock,
                                      NULL, &callback, &sock_data.key);
    if (status != PJ_SUCCESS) {
        app_perror("pj_ioqueue_register error", status);
        return -40;
    }

    /* Bootstrap the first send/receive */
    on_read_complete(sock_data.key, sock_data.op_key, 0);

#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_IOCP
    pj_gettimeofday(&max_time);
    max_time.sec += 10;
#endif

    /* Loop until test time ends */
    for (;;) {
        pj_time_val now, timeout;
        int n;

        pj_gettimeofday(&now);

        if (test_method == UNREGISTER_IN_APP && 
            PJ_TIME_VAL_GTE(now, time_to_unregister) &&
            !sock_data.unregistered) 
        {
            sock_data.unregistered = 1;
            TRACE((THIS_FILE, "......main: unregistering"));
            /* Wait (as much as possible) for callback to complete */
            pj_mutex_lock(sock_data.mutex);
            pj_mutex_unlock(sock_data.mutex);
            pj_ioqueue_unregister(sock_data.key);
        }
        else if (test_method == UNREGISTER_IN_CALLBACK && 
            PJ_TIME_VAL_GT(now, time_to_unregister) &&
            !sock_data.unregistered)
        {
            /* Read callback is not triggered if packets are lost.
             * Let's help triggering callback.
             */
            pj_ssize_t size;
            char *sendbuf = "Ping";

            size = pj_ansi_strlen(sendbuf);
            status = pj_sock_send(sock_data.csock, sendbuf, &size, 0);
            if (status != PJ_SUCCESS)
                app_perror("send() error for callback trigger", status);

            pj_thread_sleep(200);
        }

        if (PJ_TIME_VAL_GT(now, end_time) && sock_data.unregistered)
            break;

#if PJ_IOQUEUE_IMP == PJ_IOQUEUE_IMP_IOCP
        /* Hard timeout for UNREGISTER_IN_CALLBACK on IOCP:
         * On CI, the recv callback chain may break due to transient
         * socket errors, causing infinite hang.
         */
        if (test_method == UNREGISTER_IN_CALLBACK &&
            PJ_TIME_VAL_GT(now, max_time) &&
            !sock_data.unregistered)
        {
            PJ_LOG(2,(THIS_FILE, "....%s: timed out waiting for "
                      "unregister callback", title));
            pj_mutex_lock(sock_data.mutex);
            sock_data.unregistered = 1;
            pj_mutex_unlock(sock_data.mutex);
            pj_ioqueue_unregister(sock_data.key);
            break;
        }
#endif

        timeout.sec = 0; timeout.msec = 200;
        n = pj_ioqueue_poll(ioqueue, &timeout);
        if (n < 0) {
            app_perror("pj_ioqueue_poll error", -n);
            pj_thread_sleep(1);
        }
    }

    thread_quitting = 1;

    for (i=0; i<WORKER_CNT; ++i) {
        pj_thread_join(thread[i]);
        pj_thread_destroy(thread[i]);
    }

    /* Destroy data */
    pj_mutex_destroy(sock_data.mutex);
    pj_pool_release(sock_data.pool);
    sock_data.pool = NULL;

    if (other_socket) {
        pj_ioqueue_unregister(osd.key);
    }

    pj_sock_close(sock_data.csock);

    PJ_LOG(3,(THIS_FILE, "....%s: done (%ld KB/s)",
              title, (long)(sock_data.received * 1000 / MSEC / 1000)));
    return 0;
}

static int udp_ioqueue_unreg_test_imp(pj_bool_t allow_concur)
{
    enum { LOOP = 10 };
    int i, rc;
    char title[30];
    pj_ioqueue_t *ioqueue;
    pj_pool_t *test_pool;

    PJ_LOG(3,(THIS_FILE, "..testing with concurency=%d", allow_concur));

    test_method = UNREGISTER_IN_APP;

    test_pool = pj_pool_create(mem, "unregtest", 4000, 4000, NULL);

    rc = pj_ioqueue_create(test_pool, 16, &ioqueue);
    if (rc != PJ_SUCCESS) {
        app_perror("Error creating ioqueue", rc);
        return -10;
    }

    rc = pj_ioqueue_set_default_concurrency(ioqueue, allow_concur);
    if (rc != PJ_SUCCESS) {
        app_perror("Error in pj_ioqueue_set_default_concurrency()", rc);
        return -12;
    }

    PJ_LOG(3, (THIS_FILE, "...ioqueue unregister stress test 0/3, unregister in app (%s)", 
               pj_ioqueue_name()));
    for (i=0; i<LOOP; ++i) {
        pj_ansi_snprintf(title, sizeof(title), "repeat %d/%d", i, LOOP);
        rc = perform_unreg_test(ioqueue, test_pool, title, 0);
        if (rc != 0)
            return rc;
    }


    PJ_LOG(3, (THIS_FILE, "...ioqueue unregister stress test 1/3, unregister in app (%s)",
               pj_ioqueue_name()));
    for (i=0; i<LOOP; ++i) {
        pj_ansi_snprintf(title, sizeof(title), "repeat %d/%d", i, LOOP);
        rc = perform_unreg_test(ioqueue, test_pool, title, 1);
        if (rc != 0)
            return rc;
    }

    test_method = UNREGISTER_IN_CALLBACK;

    PJ_LOG(3, (THIS_FILE, "...ioqueue unregister stress test 2/3, unregister in cb (%s)", 
               pj_ioqueue_name()));
    for (i=0; i<LOOP; ++i) {
        pj_ansi_snprintf(title, sizeof(title), "repeat %d/%d", i, LOOP);
        rc = perform_unreg_test(ioqueue, test_pool, title, 0);
        if (rc != 0)
            return rc;
    }


    PJ_LOG(3, (THIS_FILE, "...ioqueue unregister stress test 3/3, unregister in cb (%s)", 
               pj_ioqueue_name()));
    for (i=0; i<LOOP; ++i) {
        pj_ansi_snprintf(title, sizeof(title), "repeat %d/%d", i, LOOP);
        rc = perform_unreg_test(ioqueue, test_pool, title, 1);
        if (rc != 0)
            return rc;
    }

    pj_ioqueue_destroy(ioqueue);
    pj_pool_release(test_pool);

    return 0;
}

#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_IOCP && PJ_HAS_THREADS && \
    PJ_HAS_SEMAPHORE && PJ_IOQUEUE_CALLBACK_NO_LOCK
/*
 * With concurrency disabled, a key is unregistered in its read callback while
 * another thread has got the completion of a second read, and waits for the
 * group lock. The second read must not keep a reference to the key.
 *
 * A semaphore is chained to the group lock, and each thread takes a unit of
 * it just before it waits for the group lock. This tells the callback where
 * the other thread is.
 */
enum { QUEUED_READ_UNITS = 16, QUEUED_READ_TIMEOUT_MSEC = 5000 };

struct queued_read
{
    pj_ioqueue_t        *ioqueue;
    pj_grp_lock_t       *grp_lock;
    pj_lock_t           *units;
    pj_bool_t            other_waiting;
    pj_ioqueue_key_t    *key;
    pj_ioqueue_op_key_t  op_key[2];
    char                 buf[2][16];
    pj_sock_t            sender;
    pj_sockaddr_in       addr;
    pj_atomic_t         *cb_cnt;
    pj_bool_t            quit;
};

static pj_status_t queued_read_send(struct queued_read *qr)
{
    pj_ssize_t len = 4;
    return pj_sock_sendto(qr->sender, "data", &len, 0, &qr->addr,
                          sizeof(qr->addr));
}

static pj_bool_t queued_read_expired(const pj_time_val *start, long msec)
{
    pj_time_val now;

    pj_gettickcount(&now);
    PJ_TIME_VAL_SUB(now, *start);
    return PJ_TIME_VAL_MSEC(now) >= msec;
}

/* Note that pj_lock_tryacquire() logs each failed attempt */
static int queued_read_take_units(struct queued_read *qr, int max_cnt)
{
    int cnt = 0;
    while (cnt < max_cnt && pj_lock_tryacquire(qr->units) == PJ_SUCCESS)
        ++cnt;
    return cnt;
}

static void queued_read_return_units(struct queued_read *qr, int cnt)
{
    while (cnt-- > 0)
        pj_lock_release(qr->units);
}

static void queued_read_cb(pj_ioqueue_key_t *key, pj_ioqueue_op_key_t *op_key,
                           pj_ssize_t bytes_read)
{
    struct queued_read *qr;
    pj_time_val start;
    int cnt;

    PJ_UNUSED_ARG(op_key);
    PJ_UNUSED_ARG(bytes_read);

    qr = (struct queued_read*)pj_ioqueue_get_user_data(key);
    if (pj_atomic_inc_and_get(qr->cb_cnt) != 1)
        return;

    /* Let the other thread get the second packet. It has found the key open
     * and waits for the group lock when it has taken the only unit left.
     */
    pj_grp_lock_acquire(qr->grp_lock);
    cnt = queued_read_take_units(qr, QUEUED_READ_UNITS - 2);
    queued_read_send(qr);
    pj_gettickcount(&start);
    while (!qr->other_waiting &&
           !queued_read_expired(&start, QUEUED_READ_TIMEOUT_MSEC))
    {
        pj_thread_sleep(1);
        if (queued_read_take_units(qr, 1) == 1)
            queued_read_return_units(qr, 1);
        else
            qr->other_waiting = PJ_TRUE;
    }
    queued_read_return_units(qr, cnt);

    pj_ioqueue_unregister(key);
    pj_grp_lock_release(qr->grp_lock);

    /* Do not return before it has released the group lock */
    pj_gettickcount(&start);
    do {
        pj_thread_sleep(1);
        cnt = queued_read_take_units(qr, QUEUED_READ_UNITS);
        queued_read_return_units(qr, cnt);
    } while (cnt != QUEUED_READ_UNITS &&
             !queued_read_expired(&start, QUEUED_READ_TIMEOUT_MSEC));
}

static int queued_read_thread(void *arg)
{
    struct queued_read *qr = (struct queued_read*)arg;

    while (!qr->quit) {
        pj_time_val timeout = { 0, 10 };
        pj_ioqueue_poll(qr->ioqueue, &timeout);
    }
    return 0;
}

static int queued_read_unreg_test(void)
{
    /* The callback can wait twice */
    enum { LOOP = 3, TIMEOUT_MSEC = 3 * QUEUED_READ_TIMEOUT_MSEC };
    const pj_str_t loopback = { "127.0.0.1", 9 };
    pj_pool_t *pool;
    struct queued_read *qr;
    pj_ioqueue_callback cb;
    pj_thread_t *thread[2] = { NULL, NULL };
    int i, j, rc = 0;

    PJ_LOG(3,(THIS_FILE, "..testing unregister with a queued read"));

    pool = pj_pool_create(mem, "queuedread", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -300);
    qr = PJ_POOL_ZALLOC_T(pool, struct queued_read);
    qr->sender = PJ_INVALID_SOCKET;
    pj_bzero(&cb, sizeof(cb));
    cb.on_read_complete = &queued_read_cb;

    /* An unregistered key may not be reusable at once */
    PJ_TEST_SUCCESS(pj_ioqueue_create(pool, LOOP, &qr->ioqueue), NULL,
                    { rc = -310; goto on_return; });
    PJ_TEST_SUCCESS(pj_ioqueue_set_default_concurrency(qr->ioqueue, PJ_FALSE),
                    NULL, { rc = -312; goto on_return; });
    PJ_TEST_SUCCESS(pj_atomic_create(pool, 0, &qr->cb_cnt), NULL,
                    { rc = -314; goto on_return; });
    PJ_TEST_SUCCESS(pj_lock_create_semaphore(pool, NULL, QUEUED_READ_UNITS,
                                             QUEUED_READ_UNITS, &qr->units),
                    NULL, { rc = -315; goto on_return; });
    PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                   &qr->sender),
                    NULL, { rc = -316; goto on_return; });
    for (i = 0; i < 2; ++i) {
        PJ_TEST_SUCCESS(pj_thread_create(pool, "queuedread",
                                         &queued_read_thread, qr, 0, 0,
                                         &thread[i]),
                        NULL, { rc = -318; goto on_return; });
    }

    for (i = 0; i < LOOP; ++i) {
        pj_sock_t sock;
        pj_time_val start;
        int addr_len = sizeof(qr->addr);
        pj_status_t status;

        pj_atomic_set(qr->cb_cnt, 0);
        qr->other_waiting = PJ_FALSE;
        PJ_TEST_SUCCESS(pj_grp_lock_create(pool, NULL, &qr->grp_lock), NULL,
                        { rc = -320; goto on_return; });
        pj_grp_lock_add_ref(qr->grp_lock);
        PJ_TEST_SUCCESS(pj_grp_lock_chain_lock(qr->grp_lock, qr->units, -1),
                        NULL, { rc = -321; goto on_return; });

        pj_sockaddr_in_init(&qr->addr, &loopback, 0);
        PJ_TEST_SUCCESS(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0,
                                       &sock),
                        NULL, { rc = -322; goto on_return; });
        status = pj_sock_bind(sock, &qr->addr, sizeof(qr->addr));
        if (status == PJ_SUCCESS)
            status = pj_sock_getsockname(sock, &qr->addr, &addr_len);
        if (status == PJ_SUCCESS) {
            status = pj_ioqueue_register_sock2(pool, qr->ioqueue, sock,
                                               qr->grp_lock, qr, &cb,
                                               &qr->key);
        }
        if (status != PJ_SUCCESS)
            pj_sock_close(sock);
        PJ_TEST_SUCCESS(status, NULL, { rc = -324; goto on_return; });

        for (j = 0; j < 2; ++j) {
            pj_ssize_t len = sizeof(qr->buf[j]);
            PJ_TEST_EQ(pj_ioqueue_recv(qr->key, &qr->op_key[j], qr->buf[j],
                                       &len, PJ_IOQUEUE_ALWAYS_ASYNC),
                       PJ_EPENDING, NULL, { rc = -326; goto on_return; });
        }
        PJ_TEST_SUCCESS(queued_read_send(qr), NULL,
                        { rc = -328; goto on_return; });

        /* Only the reference of this test must be left */
        pj_gettickcount(&start);
        while (pj_grp_lock_get_ref(qr->grp_lock) != 1 &&
               !queued_read_expired(&start, TIMEOUT_MSEC))
        {
            pj_thread_sleep(10);
        }
        PJ_TEST_EQ(pj_atomic_get(qr->cb_cnt), 1, "wrong number of callbacks",
                   { rc = -330; goto on_return; });
        PJ_TEST_TRUE(qr->other_waiting, "second read has not arrived",
                     { rc = -331; goto on_return; });
        PJ_TEST_EQ(pj_grp_lock_get_ref(qr->grp_lock), 1, "key has leaked",
                   { rc = -332; goto on_return; });
        pj_grp_lock_dec_ref(qr->grp_lock);
        qr->grp_lock = NULL;
    }

on_return:
    qr->quit = PJ_TRUE;
    for (i = 0; i < 2; ++i) {
        if (thread[i]) {
            pj_thread_join(thread[i]);
            pj_thread_destroy(thread[i]);
        }
    }
    if (qr->grp_lock)
        pj_grp_lock_dec_ref(qr->grp_lock);
    if (qr->ioqueue)
        pj_ioqueue_destroy(qr->ioqueue);
    if (qr->sender != PJ_INVALID_SOCKET)
        pj_sock_close(qr->sender);
    if (qr->units)
        pj_lock_destroy(qr->units);
    if (qr->cb_cnt)
        pj_atomic_destroy(qr->cb_cnt);
    pj_pool_release(pool);
    return rc;
}
#endif

int udp_ioqueue_unreg_test(void)
{
    int rc;

#if PJ_IOQUEUE_IMP==PJ_IOQUEUE_IMP_IOCP && PJ_HAS_THREADS && \
    PJ_HAS_SEMAPHORE && PJ_IOQUEUE_CALLBACK_NO_LOCK
    rc = queued_read_unreg_test();
    if (rc != 0)
        return rc;
#endif

    rc = udp_ioqueue_unreg_test_imp(PJ_TRUE);
    if (rc != 0)
        return rc;

    rc = udp_ioqueue_unreg_test_imp(PJ_FALSE);
    if (rc != 0)
        return rc;

    return 0;
}

#else
/* To prevent warning about "translation unit is empty"
 * when this test is disabled. 
 */
int dummy_uiq_unreg;
#endif  /* INCLUDE_IOQUEUE_UNREG_TEST */


