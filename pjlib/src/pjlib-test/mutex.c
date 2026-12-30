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
#include <pjlib.h>

#if INCLUDE_MUTEX_TEST

#undef TRACE_
//#define TRACE_(x)   PJ_LOG(3,x)
#define TRACE_(x)

/* Test witn non-recursive mutex. */
static int simple_mutex_test(pj_pool_t *pool)
{
    pj_status_t rc;
    pj_mutex_t *mutex;

    PJ_LOG(3,("", "...testing simple mutex"));
    
    /* Create mutex. */
    TRACE_(("", "....create mutex"));
    rc = pj_mutex_create( pool, "", PJ_MUTEX_SIMPLE, &mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_mutex_create", rc);
        return -10;
    }

    /* Normal lock/unlock cycle. */
    TRACE_(("", "....lock mutex"));
    rc = pj_mutex_lock(mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_mutex_lock", rc);
        return -20;
    }
    TRACE_(("", "....unlock mutex"));
    rc = pj_mutex_unlock(mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_mutex_unlock", rc);
        return -30;
    }
    
    /* Lock again. */
    TRACE_(("", "....lock mutex"));
    rc = pj_mutex_lock(mutex);
    if (rc != PJ_SUCCESS) return -40;

    /* Try-lock should fail. It should not deadlocked. */
    TRACE_(("", "....trylock mutex"));
    rc = pj_mutex_trylock(mutex);
    if (rc == PJ_SUCCESS)
        PJ_LOG(3,("", "...info: looks like simple mutex is recursive"));

    /* Unlock and done. */
    TRACE_(("", "....unlock mutex"));
    rc = pj_mutex_unlock(mutex);
    if (rc != PJ_SUCCESS) return -50;

    TRACE_(("", "....destroy mutex"));
    rc = pj_mutex_destroy(mutex);
    if (rc != PJ_SUCCESS) return -60;

    TRACE_(("", "....done"));
    return PJ_SUCCESS;
}


/* Test with recursive mutex. */
static int recursive_mutex_test(pj_pool_t *pool)
{
    pj_status_t rc;
    pj_mutex_t *mutex;

    PJ_LOG(3,("", "...testing recursive mutex"));

    /* Create mutex. */
    TRACE_(("", "....create mutex"));
    rc = pj_mutex_create( pool, "", PJ_MUTEX_RECURSE, &mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_mutex_create", rc);
        return -10;
    }

    /* Normal lock/unlock cycle. */
    TRACE_(("", "....lock mutex"));
    rc = pj_mutex_lock(mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_mutex_lock", rc);
        return -20;
    }
    TRACE_(("", "....unlock mutex"));
    rc = pj_mutex_unlock(mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: pj_mutex_unlock", rc);
        return -30;
    }
    
    /* Lock again. */
    TRACE_(("", "....lock mutex"));
    rc = pj_mutex_lock(mutex);
    if (rc != PJ_SUCCESS) return -40;

    /* Try-lock should NOT fail. . */
    TRACE_(("", "....trylock mutex"));
    rc = pj_mutex_trylock(mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: recursive mutex is not recursive!", rc);
        return -40;
    }

    /* Locking again should not fail. */
    TRACE_(("", "....lock mutex"));
    rc = pj_mutex_lock(mutex);
    if (rc != PJ_SUCCESS) {
        app_perror("...error: recursive mutex is not recursive!", rc);
        return -45;
    }

    /* Unlock several times and done. */
    TRACE_(("", "....unlock mutex 3x"));
    rc = pj_mutex_unlock(mutex);
    if (rc != PJ_SUCCESS) return -50;
    rc = pj_mutex_unlock(mutex);
    if (rc != PJ_SUCCESS) return -51;
    rc = pj_mutex_unlock(mutex);
    if (rc != PJ_SUCCESS) return -52;

    TRACE_(("", "....destroy mutex"));
    rc = pj_mutex_destroy(mutex);
    if (rc != PJ_SUCCESS) return -60;

    TRACE_(("", "....done"));
    return PJ_SUCCESS;
}

#if PJ_HAS_SEMAPHORE
static int semaphore_test(pj_pool_t *pool)
{
    pj_sem_t *sem;
    pj_status_t status;

    PJ_LOG(3,("", "...testing semaphore"));

    status = pj_sem_create(pool, NULL, 0, 1, &sem);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_sem_create()", status);
        return -151;
    }

    status = pj_sem_post(sem);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_sem_post()", status);
        pj_sem_destroy(sem);
        return -153;
    }

    status = pj_sem_trywait(sem);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_sem_trywait()", status);
        pj_sem_destroy(sem);
        return -156;
    }

    status = pj_sem_post(sem);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_sem_post()", status);
        pj_sem_destroy(sem);
        return -159;
    }

    status = pj_sem_wait(sem);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_sem_wait()", status);
        pj_sem_destroy(sem);
        return -161;
    }

    status = pj_sem_destroy(sem);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_sem_destroy()", status);
        return -163;
    }

    return 0;
}
#endif  /* PJ_HAS_SEMAPHORE */


#if defined(PJ_HAS_EVENT_OBJ) && PJ_HAS_EVENT_OBJ != 0

/* Signal the event after a short delay, to release the waiter in
 * event_test() before its timeout expires.
 */
static int event_setter_thread(void *arg)
{
    pj_event_t *event = (pj_event_t*)arg;

    pj_thread_sleep(100);
    pj_event_set(event);

    return 0;
}

static int event_test(pj_pool_t *pool)
{
    pj_event_t *event;
    pj_thread_t *thread;
    pj_timestamp t0, t1;
    unsigned msec;
    pj_status_t status;

    PJ_LOG(3,("", "...testing event"));

    status = pj_event_create(pool, NULL, PJ_TRUE, PJ_FALSE, &event);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_event_create()", status);
        return -171;
    }

    /* Timed wait on an unsignaled event must time out. */
    pj_get_timestamp(&t0);
    status = pj_event_timedwait(event, 500);
    pj_get_timestamp(&t1);
    if (status != PJ_ETIMEDOUT) {
        app_perror("...error: pj_event_timedwait() did not time out", status);
        pj_event_destroy(event);
        return -173;
    }
    msec = pj_elapsed_msec(&t0, &t1);
    if (msec < 400) {
        PJ_LOG(3,("", "...error: pj_event_timedwait() returned too early "
                      "(%d msec)", msec));
        pj_event_destroy(event);
        return -175;
    }

    /* Timed wait must be released as soon as the event is signaled. */
    status = pj_thread_create(pool, "evt", &event_setter_thread, event,
                              0, 0, &thread);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_thread_create()", status);
        pj_event_destroy(event);
        return -177;
    }

    pj_get_timestamp(&t0);
    status = pj_event_timedwait(event, 30000);
    pj_get_timestamp(&t1);
    pj_thread_join(thread);
    pj_thread_destroy(thread);

    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_event_timedwait()", status);
        pj_event_destroy(event);
        return -179;
    }
    msec = pj_elapsed_msec(&t0, &t1);
    if (msec > 10000) {
        PJ_LOG(3,("", "...error: pj_event_timedwait() was not released by "
                      "pj_event_set() (%d msec)", msec));
        pj_event_destroy(event);
        return -181;
    }

    /* The event is manual reset, so it is still signaled. */
    status = pj_event_timedwait(event, 0);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_event_timedwait() with zero timeout",
                   status);
        pj_event_destroy(event);
        return -183;
    }

    /* A zero timeout on an unsignaled event only polls it. */
    pj_event_reset(event);
    status = pj_event_timedwait(event, 0);
    if (status != PJ_ETIMEDOUT) {
        app_perror("...error: pj_event_timedwait() with zero timeout did "
                   "not time out", status);
        pj_event_destroy(event);
        return -185;
    }

    status = pj_event_destroy(event);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_event_destroy()", status);
        return -187;
    }

    return 0;
}
#endif  /* PJ_HAS_EVENT_OBJ */


struct rwmutex_test_data
{
    pj_rwmutex_t    *mutex;
    pj_atomic_t     *reading;       /* Reader has locked            */
    pj_atomic_t     *writing;       /* Writer is about to lock      */
    pj_atomic_t     *done;          /* Number of finished threads   */
};

static int rwmutex_reader_thread(void *arg)
{
    struct rwmutex_test_data *d = (struct rwmutex_test_data*)arg;

    pj_rwmutex_lock_read(d->mutex);
    pj_atomic_set(d->reading, 1);

    /* Let the writer wait for the mutex, then lock it again */
    while (pj_atomic_get(d->writing) == 0)
        pj_thread_sleep(10);
    pj_thread_sleep(300);
    pj_rwmutex_lock_read(d->mutex);

    pj_rwmutex_unlock_read(d->mutex);
    pj_rwmutex_unlock_read(d->mutex);
    pj_atomic_inc(d->done);
    return 0;
}

static int rwmutex_writer_thread(void *arg)
{
    struct rwmutex_test_data *d = (struct rwmutex_test_data*)arg;

    pj_atomic_set(d->writing, 1);
    pj_rwmutex_lock_write(d->mutex);
    pj_rwmutex_unlock_write(d->mutex);
    pj_atomic_inc(d->done);
    return 0;
}

/* A reader must be able to lock again while a writer is waiting. */
static int rwmutex_test(pj_pool_t *pool)
{
    struct rwmutex_test_data *d;
    pj_thread_t *reader = NULL, *writer = NULL;
    pj_status_t status;
    unsigned i;
    int rc = 0;

    PJ_LOG(3,("", "...testing rwmutex"));

    d = PJ_POOL_ZALLOC_T(pool, struct rwmutex_test_data);
    status = pj_rwmutex_create(pool, NULL, &d->mutex);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_rwmutex_create()", status);
        return -201;
    }
    if (pj_atomic_create(pool, 0, &d->reading) != PJ_SUCCESS ||
        pj_atomic_create(pool, 0, &d->writing) != PJ_SUCCESS ||
        pj_atomic_create(pool, 0, &d->done) != PJ_SUCCESS)
    {
        rc = -203;
        goto on_return;
    }

    status = pj_thread_create(pool, "rwreader", &rwmutex_reader_thread, d,
                              0, 0, &reader);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_thread_create()", status);
        rc = -205;
        goto on_return;
    }

    /* The writer must find the mutex locked */
    while (pj_atomic_get(d->reading) == 0)
        pj_thread_sleep(10);

    status = pj_thread_create(pool, "rwwriter", &rwmutex_writer_thread, d,
                              0, 0, &writer);
    if (status != PJ_SUCCESS) {
        app_perror("...error: pj_thread_create()", status);
        /* Let the reader finish */
        pj_atomic_set(d->writing, 1);
        rc = -207;
        goto on_return;
    }

    for (i = 0; i < 1000 && pj_atomic_get(d->done) < 2; ++i)
        pj_thread_sleep(10);
    if (pj_atomic_get(d->done) < 2) {
        /* Don't join or clean up, the threads are stuck */
        PJ_LOG(3,("", "...error: reader deadlocks with a waiting writer"));
        return -209;
    }

on_return:
    if (reader) {
        pj_thread_join(reader);
        pj_thread_destroy(reader);
    }
    if (writer) {
        pj_thread_join(writer);
        pj_thread_destroy(writer);
    }
    if (d->reading)
        pj_atomic_destroy(d->reading);
    if (d->writing)
        pj_atomic_destroy(d->writing);
    if (d->done)
        pj_atomic_destroy(d->done);

    status = pj_rwmutex_destroy(d->mutex);
    if (status != PJ_SUCCESS && rc == 0) {
        app_perror("...error: pj_rwmutex_destroy()", status);
        rc = -211;
    }

    return rc;
}


int mutex_test(void)
{
    pj_pool_t *pool;
    int rc;

    pool = pj_pool_create(mem, "", 4000, 4000, NULL);

    rc = simple_mutex_test(pool);
    if (rc != 0)
        return rc;

    rc = recursive_mutex_test(pool);
    if (rc != 0)
        return rc;

    rc = rwmutex_test(pool);
    if (rc != 0)
        return rc;

#if PJ_HAS_SEMAPHORE
    rc = semaphore_test(pool);
    if (rc != 0)
        return rc;
#endif

#if defined(PJ_HAS_EVENT_OBJ) && PJ_HAS_EVENT_OBJ != 0
    rc = event_test(pool);
    if (rc != 0)
        return rc;
#endif

    pj_pool_release(pool);

    return 0;
}

#else
int dummy_mutex_test;
#endif

