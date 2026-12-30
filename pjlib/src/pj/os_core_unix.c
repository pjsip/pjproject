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
/*
 * Contributors:
 * - Thanks for Zetron, Inc. (Phil Torre, ptorre@zetron.com) for donating
 *   the RTEMS port.
 */
#ifndef _GNU_SOURCE
#   define _GNU_SOURCE
#endif
#include <pj/os.h>
#include <pj/assert.h>
#include <pj/pool.h>
#include <pj/log.h>
#include <pj/rand.h>
#include <pj/string.h>
#include <pj/guid.h>
#include <pj/except.h>
#include <pj/errno.h>
#include <pj/hash.h>

#if defined(PJ_HAS_SEMAPHORE_H) && PJ_HAS_SEMAPHORE_H != 0
#  include <semaphore.h>
#endif

#if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
#  include <dispatch/dispatch.h>
#endif

#include <unistd.h>         // getpid()
#include <errno.h>          // errno
#include <time.h>           // clock_gettime()
#if PJ_HAS_SCHED_YIELD
#  include <sched.h>        // sched_yield()
#endif

#if PJ_HAS_THREADS
#  if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L \
                                && !defined(__STDC_NO_ATOMICS__)  \
                                && (!defined(__GNUC__) || defined(__clang__) \
                                || __GNUC__ > 4 \
                                || (__GNUC__ == 4 && __GNUC_MINOR__ >= 9))
#    define HAS_STD_ATOMICS 1
#    include <stdatomic.h>
#  else
#    define EMULATE_ATOMICS 1
#  endif
#endif

/* Rule for this file: when PJ_HAS_THREADS is 0 no pthread function may be
 * called, so that the object links against a libc without pthread. Guard the
 * code, not the types -- a pthread type in a struct costs nothing here, as
 * none of those objects is ever created in that configuration.
 */
#include <pthread.h>
#if defined(PJ_HAS_PTHREAD_NP_H) && PJ_HAS_PTHREAD_NP_H != 0
#  include <pthread_np.h>
#endif
#include <pj/config.h>

#if defined(PJ_HAS_FCNTL_H) && PJ_HAS_FCNTL_H != 0
#  include <fcntl.h>
#endif

#define THIS_FILE   "os_core_unix.c"

#define SIGNATURE1  0xDEAFBEEF
#define SIGNATURE2  0xDEADC0DE

#if defined(PJ_ANDROID) && PJ_ANDROID != 0

#include <jni.h>

JavaVM *pj_jni_jvm = NULL;

#if defined(PJ_JNI_HAS_JNI_ONLOAD) && PJ_JNI_HAS_JNI_ONLOAD != 0

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    pj_jni_jvm = vm;
    
    return JNI_VERSION_1_4;
}

#endif /* PJ_JNI_HAS_JNI_ONLOAD */

#endif /* PJ_ANDROID */

struct pj_thread_t
{
    char            obj_name[PJ_MAX_OBJ_NAME];
    pthread_t       thread;
    /* Only when the thread was created with attributes; see
     * create_thread().
     */
    pthread_attr_t  attr;
    pj_bool_t       has_attr;
    pj_thread_proc *proc;
    void           *arg;
    pj_uint32_t     signature1;
    pj_uint32_t     signature2;

    pj_mutex_t     *suspended_mutex;

#if defined(PJ_OS_HAS_CHECK_STACK) && PJ_OS_HAS_CHECK_STACK!=0
    pj_uint32_t     stk_size;
    pj_uint32_t     stk_max_usage;
    char           *stk_start;
    const char     *caller_file;
    int             caller_line;
#endif
};

PJ_STATIC_ASSERT(sizeof(pj_thread_desc) >= sizeof(pj_thread_t),
                 pj_thread_desc_must_hold_pj_thread_t);

struct pj_atomic_t
{
#if HAS_STD_ATOMICS
    _Atomic pj_atomic_value_t value;
#elif EMULATE_ATOMICS
    pj_mutex_t         *mutex;
    pj_atomic_value_t   value;
#else
    pj_atomic_value_t   value;
#endif
} PJ_ALIGN_DATA_SUFFIX(8);

struct pj_mutex_t
{
    pthread_mutex_t     mutex;
    char                obj_name[PJ_MAX_OBJ_NAME];
#if PJ_DEBUG
    int                 nesting_level;
    pj_thread_t        *owner;
    char                owner_name[PJ_MAX_OBJ_NAME];
#endif
};

#if defined(PJ_HAS_SEMAPHORE) && PJ_HAS_SEMAPHORE != 0
struct pj_sem_t
{
#if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
    dispatch_semaphore_t sem;
#else
    sem_t              *sem;
#endif
    char                obj_name[PJ_MAX_OBJ_NAME];
};
#endif /* PJ_HAS_SEMAPHORE */

#if defined(PJ_HAS_EVENT_OBJ) && PJ_HAS_EVENT_OBJ != 0
/* Whether the condition variable clock can be selected. If it can, the
 * event uses a monotonic clock, so pj_event_timedwait() is immune to
 * wall clock adjustments.
 */
#if defined(_POSIX_CLOCK_SELECTION) && _POSIX_CLOCK_SELECTION > 0 && \
    defined(_POSIX_MONOTONIC_CLOCK) && _POSIX_MONOTONIC_CLOCK >= 0 && \
    defined(CLOCK_MONOTONIC)
#   define EVENT_HAS_MONOTONIC_COND     1
#else
#   define EVENT_HAS_MONOTONIC_COND     0
#endif

struct pj_event_t
{
    enum event_state {
        EV_STATE_OFF,
        EV_STATE_SET,
        EV_STATE_PULSED
    } state;

    pj_mutex_t          mutex;
    pthread_cond_t      cond;
    pj_bool_t           mono_cond;

    pj_bool_t           auto_reset;
    int                 threads_waiting;
    int                 threads_to_release;
};
#endif  /* PJ_HAS_EVENT_OBJ */

struct pj_barrier_t {
#if defined(_POSIX_BARRIERS) && _POSIX_BARRIERS >= 200112L
    /* pthread_barrier is supported. */
    pthread_barrier_t barrier;
#else
    /* pthread_barrier is not supported. */
    pj_mutex_t          mutex;
    pthread_cond_t      cond;
    unsigned            count;
    unsigned            trip_count;
    unsigned            generation;
#endif
};

/*
 * Flag and reference counter for PJLIB instance.
 */
static int initialized;

#if PJ_HAS_THREADS
    static pj_thread_desc main_thread_desc;
    static long thread_tls_id;
    static pj_mutex_t critical_section;
#else
    static pj_thread_t main_thread;
#endif

/* Thread-local storage is a slot array: static without threads, in
 * compiler TLS when PJ_THREAD_LOCAL_USE_COMPILER_TLS is set, otherwise a
 * pthread key per slot.
 */
#if !PJ_HAS_THREADS || PJ_THREAD_LOCAL_USE_COMPILER_TLS
#   define TLS_USE_PTHREAD_KEYS 0
#   define MAX_TLS          32
    /* Generation of each slot, 0 while free. A thread's value counts only
     * when set in the slot's current generation, so a freed and
     * reallocated slot reads NULL in every thread, as a new pthread key.
     */
    static unsigned tls_gen[MAX_TLS];
    static unsigned tls_gen_counter;
#   if PJ_HAS_THREADS
#       ifndef PJ_THREAD_LOCAL
#           error "PJ_THREAD_LOCAL_USE_COMPILER_TLS needs PJ_THREAD_LOCAL"
#       endif
        /* Zephyr's kernel only sets up a TLS area per thread with
         * CONFIG_THREAD_LOCAL_STORAGE; without it the array would be
         * shared by all threads. On native_sim the host libc provides it.
         */
#       if defined(__ZEPHYR__) && !defined(CONFIG_THREAD_LOCAL_STORAGE) && \
           !defined(CONFIG_ARCH_POSIX)
#           error "compiler TLS needs CONFIG_THREAD_LOCAL_STORAGE"
#       endif
        static PJ_THREAD_LOCAL void *tls[MAX_TLS];
        static PJ_THREAD_LOCAL unsigned tls_set_gen[MAX_TLS];
#   else
        static void *tls[MAX_TLS];
        static unsigned tls_set_gen[MAX_TLS];
#   endif
#else
#   define TLS_USE_PTHREAD_KEYS 1
#endif

static unsigned atexit_count;
static void (*atexit_func[32])(void);

#if PJ_HAS_THREADS
static pj_status_t init_mutex(pj_mutex_t *mutex, const char *name, int type);
#endif
/*
 * pj_init(void).
 * Init PJLIB!
 */
PJ_DEF(pj_status_t) pj_init(void)
{
    char dummy_guid[PJ_GUID_MAX_LENGTH];
    pj_str_t guid;
    pj_status_t rc;

    /* Check if PJLIB have been initialized */
    if (initialized) {
        ++initialized;
        return PJ_SUCCESS;
    }

    /* Init logging */
    pj_log_init();

#if PJ_HAS_THREADS
    /* Init this thread's TLS. */
    if ((rc=pj_thread_init()) != 0) {
        return rc;
    }

    /* Critical section. */
    if ((rc=init_mutex(&critical_section, "critsec", PJ_MUTEX_RECURSE)) != 0)
        return rc;

#else
    /* Describe the one and only thread. No TLS and no registration: with a
     * single thread, pj_thread_this() can simply return it.
     */
    pj_ansi_strxcpy(main_thread.obj_name, "main",
                    sizeof(main_thread.obj_name));
    main_thread.signature1 = SIGNATURE1;
    main_thread.signature2 = SIGNATURE2;

#  if defined(PJ_OS_HAS_CHECK_STACK) && PJ_OS_HAS_CHECK_STACK!=0
    /* Collect the stack high-water mark, but never assert on overflow: the
     * real extent of main()'s stack is not known here, so claim it is
     * unbounded, exactly as pj_thread_register() does. What remains useful
     * is pj_thread_get_stack_max_usage().
     */
    main_thread.stk_start = dummy_guid;
    main_thread.stk_size = 0xFFFFFFFFUL;
    main_thread.stk_max_usage = 0;
#  endif

#endif

    /* Initialize exception ID for the pool.
     * Must do so after critical section is configured.
     */
    rc = pj_exception_id_alloc("PJLIB/No memory", &PJ_NO_MEMORY_EXCEPTION);
    if (rc != PJ_SUCCESS)
        return rc;

    /* Init random seed. */
    /* Or probably not. Let application in charge of this */
    /* pj_srand( clock() ); */

    /* Startup GUID. */
    guid.ptr = dummy_guid;
    pj_generate_unique_string( &guid );

    /* Startup timestamp */
#if defined(PJ_HAS_HIGH_RES_TIMER) && PJ_HAS_HIGH_RES_TIMER != 0
    {
        pj_timestamp dummy_ts;
        if ((rc=pj_get_timestamp(&dummy_ts)) != 0) {
            return rc;
        }
    }
#endif

    /* Initialize the per-process hash table bucketing key while still
     * single-threaded, so the hash create/lookup paths stay lock-free.
     */
    pj_hash_init_key();

    /* Flag PJLIB as initialized */
    ++initialized;
    pj_assert(initialized == 1);

    PJ_LOG(4,(THIS_FILE, "pjlib %s for POSIX initialized",
              PJ_VERSION));

    return PJ_SUCCESS;
}

/*
 * pj_atexit()
 */
PJ_DEF(pj_status_t) pj_atexit(void (*func)(void))
{
    if (atexit_count >= PJ_ARRAY_SIZE(atexit_func))
        return PJ_ETOOMANY;

    atexit_func[atexit_count++] = func;
    return PJ_SUCCESS;
}

/*
 * pj_shutdown(void)
 */
PJ_DEF(void) pj_shutdown()
{
    int i;

    /* Only perform shutdown operation when 'initialized' reaches zero */
    pj_assert(initialized > 0);
    if (--initialized != 0)
        return;

    /* Call atexit() functions */
    for (i=atexit_count-1; i>=0; --i) {
        (*atexit_func[i])();
    }
    atexit_count = 0;

    /* Free exception ID */
    if (PJ_NO_MEMORY_EXCEPTION != -1) {
        pj_exception_id_free(PJ_NO_MEMORY_EXCEPTION);
        PJ_NO_MEMORY_EXCEPTION = -1;
    }

#if PJ_HAS_THREADS
    /* Destroy PJLIB critical section */
    pj_mutex_destroy(&critical_section);

    /* Free PJLIB TLS */
    if (thread_tls_id != -1) {
        pj_thread_local_free(thread_tls_id);
        thread_tls_id = -1;
    }

    /* Ticket #1132: Assertion when (re)starting PJLIB on different thread */
    pj_bzero(main_thread_desc, sizeof(pj_thread_desc));
#else
    /* Back to the pre-pj_init() state, so a restart starts from the same
     * zeroed descriptor as a fresh boot. Still safe for pj_thread_this()
     * to hand out: the name is empty rather than stale.
     */
    pj_bzero(&main_thread, sizeof(main_thread));
#endif

    /* Clear static variables */
    pj_errno_clear_handlers();
}


/*
 * pj_getpid(void)
 */
PJ_DEF(pj_uint32_t) pj_getpid(void)
{
    PJ_CHECK_STACK();
    return getpid();
}

/*
 * Check if this thread has been registered to PJLIB.
 */
PJ_DEF(pj_bool_t) pj_thread_is_registered(void)
{
#if PJ_HAS_THREADS
    return pj_thread_local_get(thread_tls_id) != 0;
#else
    return PJ_TRUE;
#endif
}


/* Thread priority utils for Android (via JNI as NDK does not provide it).
 * Set priority is probably not enough because it does not change the thread
 * group in scheduler.
 * Temporary solution is to call the Java API to set the thread priority.
 * A cool solution would be to port (if possible) the code from the
 * android os regarding set_sched groups.
 */
#if defined(PJ_ANDROID) && PJ_ANDROID != 0

#include <jni.h>
#include <sys/resource.h>
#include <sys/system_properties.h>

/* If you disable PJ_JNI_HAS_JNI_ONLOAD, set the JVM using this function. */
PJ_DEF(void) pj_jni_set_jvm(void *jvm)
{
    pj_jni_jvm = (JavaVM *)jvm;
}

PJ_DEF(pj_bool_t) pj_jni_attach_jvm(void **jni_env)
{
    if (!pj_jni_jvm)
        return PJ_FALSE;

    if ((*pj_jni_jvm)->GetEnv(pj_jni_jvm, jni_env, JNI_VERSION_1_4) < 0) {
        if ((*pj_jni_jvm)->AttachCurrentThread(pj_jni_jvm,
                                               (JNIEnv **)jni_env, NULL) < 0)
        {
            jni_env = NULL;
            return PJ_FALSE;
        }
        return PJ_TRUE;
    }

    return PJ_FALSE;
}

PJ_DEF(void) pj_jni_detach_jvm(pj_bool_t attached)
{
    if (!pj_jni_jvm) return;

    if (attached)
        (*pj_jni_jvm)->DetachCurrentThread(pj_jni_jvm);
}


static pj_status_t set_android_thread_priority(int priority)
{
    jclass process_class;
    jmethodID set_prio_method;
    jthrowable exc;
    pj_status_t result = PJ_SUCCESS;
    JNIEnv *jni_env = 0;
    pj_bool_t attached = pj_jni_attach_jvm((void **)&jni_env);

    if (!jni_env) return PJ_EINVALIDOP;

    /* Get pointer to the java class */
    process_class = (jclass)(*jni_env)->NewGlobalRef(jni_env,
                        (*jni_env)->FindClass(jni_env, "android/os/Process"));
    if (process_class == 0) {
        PJ_LOG(5, (THIS_FILE, "Unable to find class android.os.Process"));
        result = PJ_EIGNORED;
        goto on_return;
    }

    /* Get the id of set thread priority function */
    set_prio_method = (*jni_env)->GetStaticMethodID(jni_env, process_class,
                                                    "setThreadPriority",
                                                    "(I)V");
    if (set_prio_method == 0) {
        PJ_LOG(5, (THIS_FILE, "Unable to find setThreadPriority() method"));
        result = PJ_EIGNORED;
        goto on_return;
    }

    /* Set the thread priority */
    (*jni_env)->CallStaticVoidMethod(jni_env, process_class, set_prio_method,
                                     priority);
    exc = (*jni_env)->ExceptionOccurred(jni_env);
    if (exc) {
        (*jni_env)->ExceptionDescribe(jni_env);
        (*jni_env)->ExceptionClear(jni_env);
        PJ_LOG(4, (THIS_FILE, "Failure in setting thread priority using "
                              "Java API, fallback to setpriority()"));
        setpriority(PRIO_PROCESS, 0, priority);
    } else {
        PJ_LOG(5, (THIS_FILE, "Setting thread priority to %d successful",
                   priority));
    }

on_return:
    pj_jni_detach_jvm(attached);
    return result;
}

#endif


/*
 * Get thread priority value for the thread.
 */
PJ_DEF(int) pj_thread_get_prio(pj_thread_t *thread)
{
#if PJ_HAS_THREADS
    struct sched_param param;
    int policy;
    int rc;

    rc = pthread_getschedparam (thread->thread, &policy, &param);
    if (rc != 0)
        return -1;

    return param.sched_priority;
#else
    PJ_UNUSED_ARG(thread);
    return -1;
#endif
}

#if PJ_HAS_THREADS && (!defined(PJ_ANDROID) || PJ_ANDROID == 0)
static pj_status_t set_prio(pj_thread_t *thread, int prio, 
                            pj_bool_t max_policy)
{
    int policy;
    int rc;
    struct sched_param param;

    if (max_policy) {
        policy = SCHED_RR;
    } else {
        rc = pthread_getschedparam (thread->thread, &policy, &param);
        if (rc != 0)
            return PJ_RETURN_OS_ERROR(rc);
    }
    param.sched_priority = prio;
    rc = pthread_setschedparam(thread->thread, policy, &param);
    if (rc != 0)
        return PJ_RETURN_OS_ERROR(rc);

    return PJ_SUCCESS;    
}
#endif /* PJ_HAS_THREADS && !PJ_ANDROID */

/*
 * Set the thread priority.
 */
PJ_DEF(pj_status_t) pj_thread_set_prio(pj_thread_t *thread,  int prio)
{
#if PJ_HAS_THREADS

#if defined(PJ_ANDROID) && PJ_ANDROID != 0

    PJ_ASSERT_RETURN(thread==NULL || thread==pj_thread_this(), PJ_EINVAL);
    return set_android_thread_priority(prio);

#  else
    pj_status_t status = PJ_EUNKNOWN;

    if (prio > 0)
        status = set_prio(thread, prio, PJ_TRUE);

    if (status != PJ_SUCCESS)
        status = set_prio(thread, prio, PJ_FALSE);

    return status;
#  endif /* PJ_ANDROID */

#else
    /* Unsupported without threads, and reported through the return value
     * rather than an assertion.
     */
    PJ_UNUSED_ARG(thread);
    PJ_UNUSED_ARG(prio);
    return PJ_EINVALIDOP;
#endif
}


/*
 * Get the lowest priority value available on this system.
 */
PJ_DEF(int) pj_thread_get_prio_min(pj_thread_t *thread)
{
#if PJ_HAS_THREADS
    struct sched_param param;
    int policy;
    int rc;

    rc = pthread_getschedparam(thread->thread, &policy, &param);
    if (rc != 0)
        return -1;

#if defined(_POSIX_PRIORITY_SCHEDULING)
    return sched_get_priority_min(policy);
#elif defined __OpenBSD__
    /* Thread prio min/max are declared in OpenBSD private hdr */
    return 0;
#else
    return 0;
#endif

#else
    PJ_UNUSED_ARG(thread);
    return -1;
#endif
}


#if PJ_HAS_THREADS && defined(_POSIX_PRIORITY_SCHEDULING)
static int get_prio_max(pj_thread_t *thread)
{
    int ori_policy, policy;
    int prio;
    int rc;
    struct sched_param ori_param, param;

    rc = pthread_getschedparam (thread->thread, &ori_policy, &ori_param);
    if (rc != 0)
        return -1;
 
    policy = SCHED_RR;
    prio = sched_get_priority_max(policy);
    
    /* Make sure the priority is usable. */
    param.sched_priority = prio;

    rc = pthread_setschedparam(thread->thread, policy, &param);
    if (rc != 0)
        return sched_get_priority_max(ori_policy);
    
    /* Revert the original policy/param. */
    rc = pthread_setschedparam(thread->thread, ori_policy, &ori_param);
    return prio;
}
#endif /* PJ_HAS_THREADS */


/*
 * Get the highest priority value available on this system.
 */
PJ_DEF(int) pj_thread_get_prio_max(pj_thread_t *thread)
{
#if PJ_HAS_THREADS

#if defined(_POSIX_PRIORITY_SCHEDULING)
    return get_prio_max(thread);
#elif defined __OpenBSD__
    /* Thread prio min/max are declared in OpenBSD private hdr */
    return 31;
#else
    return 0;
#endif

#else
    PJ_UNUSED_ARG(thread);
    return -1;
#endif
}


/*
 * Get native thread handle
 */
PJ_DEF(void*) pj_thread_get_os_handle(pj_thread_t *thread)
{
    PJ_ASSERT_RETURN(thread, NULL);

#if PJ_HAS_THREADS
    return &thread->thread;
#else
    /* See pj_thread_set_prio() on why this does not assert. */
    return NULL;
#endif
}

/*
 * pj_thread_register(..)
 */
PJ_DEF(pj_status_t) pj_thread_register ( const char *cstr_thread_name,
                                         pj_thread_desc desc,
                                         pj_thread_t **ptr_thread)
{
#if PJ_HAS_THREADS
    char stack_ptr;
    pj_status_t rc;
    pj_thread_t *thread = (pj_thread_t *)desc;
    pj_str_t thread_name = pj_str((char*)cstr_thread_name);

    /* Warn if this thread has been registered before */
    if (pj_thread_local_get (thread_tls_id) != 0) {
        // 2006-02-26 bennylp:
        //  This wouldn't work in all cases!.
        //  If thread is created by external module (e.g. sound thread),
        //  thread may be reused while the pool used for the thread descriptor
        //  has been deleted by application.
        //*thread_ptr = (pj_thread_t*)pj_thread_local_get (thread_tls_id);
        //return PJ_SUCCESS;
        PJ_LOG(4,(THIS_FILE, "Info: possibly re-registering existing "
                             "thread"));
    }

    /* On the other hand, also warn if the thread descriptor buffer seem to
     * have been used to register other threads.
     */
    pj_assert(thread->signature1 != SIGNATURE1 ||
              thread->signature2 != SIGNATURE2 ||
              (thread->thread == pthread_self()));

    /* Initialize and set the thread entry. */
    pj_bzero(desc, sizeof(struct pj_thread_t));
    thread->thread = pthread_self();
    thread->signature1 = SIGNATURE1;
    thread->signature2 = SIGNATURE2;

    if (cstr_thread_name && pj_strlen(&thread_name) < sizeof(thread->obj_name)-1) {
        const char *p = pj_ansi_strchr(cstr_thread_name, '%');
        /* Only expand the "%p" object-id convention; never treat an
         * arbitrary name as a printf format string.
         */
        if (p && *(p+1)=='p' && *(p+2)=='\0')
            pj_ansi_snprintf(thread->obj_name, sizeof(thread->obj_name),
                             cstr_thread_name,
                             (void*)(pj_ssize_t)thread->thread);
        else
            pj_ansi_strxcpy(thread->obj_name, cstr_thread_name,
                            sizeof(thread->obj_name));
    } else {
        pj_ansi_snprintf(thread->obj_name, sizeof(thread->obj_name),
                         "thr%p", (void*)(pj_ssize_t)thread->thread);
    }

    rc = pj_thread_local_set(thread_tls_id, thread);
    if (rc != PJ_SUCCESS) {
        pj_bzero(desc, sizeof(struct pj_thread_t));
        return rc;
    }

#if defined(PJ_OS_HAS_CHECK_STACK) && PJ_OS_HAS_CHECK_STACK!=0
    thread->stk_start = &stack_ptr;
    thread->stk_size = 0xFFFFFFFFUL;
    thread->stk_max_usage = 0;
#else
    PJ_UNUSED_ARG(stack_ptr);
#endif

    *ptr_thread = thread;
    return PJ_SUCCESS;
#else
    /* Registration announces a thread pjlib did not create. There is no
     * such thread here, and no locking either -- pj_mutex_lock() and
     * friends compile to nothing -- so accepting one would hand out
     * unprotected access rather than report the error.
     */
    PJ_UNUSED_ARG(cstr_thread_name);
    PJ_UNUSED_ARG(desc);
    PJ_UNUSED_ARG(ptr_thread);
    pj_assert(!"pj_thread_register() called while threading is disabled!");
    return PJ_EINVALIDOP;
#endif
}

/*
 * pj_thread_init(void)
 */
pj_status_t pj_thread_init(void)
{
#if PJ_HAS_THREADS
    pj_status_t rc;
    pj_thread_t *dummy;

    rc = pj_thread_local_alloc(&thread_tls_id );
    if (rc != PJ_SUCCESS) {
        return rc;
    }
    return pj_thread_register("thr%p", main_thread_desc, &dummy);
#else
    pj_assert(!"pj_thread_init() called while threading is disabled!");
    return PJ_EINVALIDOP;
#endif
}

#if PJ_HAS_THREADS

/*
 * Set current thread display name
 * This can be useful for debugging, as the name is displayed in the thread status
 */
static void set_thread_display_name(const char *name)
{
#if (defined(PJ_LINUX) && PJ_LINUX != 0) || \
    (defined(PJ_ANDROID) && PJ_ANDROID != 0)
    char xname[16];
    // On linux, thread display name length is restricted to 16 (include '\0')
    if (pj_ansi_strlen(name) >= 16) {
        pj_memcpy(xname, name, 15);
        xname[15] = '\0';
        name = xname;
    }
#endif

#if defined(PJ_HAS_PTHREAD_SETNAME_NP) && PJ_HAS_PTHREAD_SETNAME_NP != 0
#   if defined(PJ_DARWINOS) && PJ_DARWINOS != 0
    pthread_setname_np(name);
#   else
    pthread_setname_np(pthread_self(), name);
#   endif
#elif defined(PJ_HAS_PTHREAD_SET_NAME_NP) && PJ_HAS_PTHREAD_SET_NAME_NP != 0
    pthread_set_name_np(pthread_self(), name);
#else
// #   warning "OS does not support set thread display name"
    PJ_UNUSED_ARG(name);
#endif
}

/*
 * thread_main()
 *
 * This is the main entry for all threads.
 */
static void *thread_main(void *param)
{
    pj_thread_t *rec = (pj_thread_t*)param;
    void *result;
    pj_status_t rc;

#if defined(PJ_OS_HAS_CHECK_STACK) && PJ_OS_HAS_CHECK_STACK!=0
    rec->stk_start = (char*)&rec;
#endif

    /* Store the thread. */
    rec->thread = pthread_self();

    /* Set current thread id. */
    rc = pj_thread_local_set(thread_tls_id, rec);
    if (rc != PJ_SUCCESS) {
        pj_assert(!"Thread TLS ID is not set (pj_init() error?)");
    }

    /* Check if suspension is required. */
    if (rec->suspended_mutex) {
        pj_mutex_lock(rec->suspended_mutex);
        pj_mutex_unlock(rec->suspended_mutex);
    }

    PJ_LOG(6,(rec->obj_name, "Thread started"));

    set_thread_display_name(rec->obj_name);

    /* Call user's entry! */
    result = (void*)(long)(*rec->proc)(rec->arg);

    /* Done. */
    PJ_LOG(6,(rec->obj_name, "Thread quitting"));

    return result;
}

static void destroy_thread_attr(pj_thread_t *rec)
{
    if (rec->has_attr && pthread_attr_destroy(&rec->attr) == 0)
        rec->has_attr = PJ_FALSE;
}

static pj_status_t create_thread(const char *thread_name,
                                 pj_thread_proc *proc,
                                 void *arg,
                                 pj_size_t stack_size,
                                 void *stack_addr,
                                 pj_thread_t *rec)
{
    pthread_attr_t *attr = NULL;
    int rc;
    const char *ch;

    PJ_UNUSED_ARG(stack_addr);

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(proc && rec, PJ_EINVAL);

    rec->has_attr = PJ_FALSE;

    /* Set name. */
    if (!thread_name)
        thread_name = "thr%p";

    ch = pj_ansi_strchr(thread_name, '%');
    if (ch && *(ch+1) == 'p' && *(ch+2) == '\0') {
        pj_ansi_snprintf(rec->obj_name, PJ_MAX_OBJ_NAME, thread_name, rec);
    } else {
        pj_ansi_strxcpy(rec->obj_name, thread_name, PJ_MAX_OBJ_NAME);
    }

#if defined(PJ_OS_HAS_CHECK_STACK) && PJ_OS_HAS_CHECK_STACK!=0
#   if defined(PJ_THREAD_SET_STACK_SIZE) && PJ_THREAD_SET_STACK_SIZE!=0
    rec->stk_size = stack_size ? stack_size : 0xFFFFFFFFUL;
#   else
    rec->stk_size = 0xFFFFFFFFUL;
#   endif
    rec->stk_max_usage = 0;
#endif

    /* Thread attributes are only used when there is something to set, and
     * are kept until the thread is joined or destroyed. On Zephyr,
     * pthread_attr_init() allocates the stack the thread will run on, and
     * only pthread_attr_destroy() frees it, which fails while the thread
     * is still running. A thread created without attributes gets a stack
     * of its own instead.
     */
#if defined(PJ_THREAD_SET_STACK_SIZE) && PJ_THREAD_SET_STACK_SIZE!=0
    /* Set thread's stack size if caller specified one;
     * 0 means let OS pick the default.
     */
    if (stack_size != 0) {
        pthread_attr_init(&rec->attr);
        rec->has_attr = PJ_TRUE;
        attr = &rec->attr;
        rc = pthread_attr_setstacksize(attr, stack_size);
        if (rc != 0) {
            destroy_thread_attr(rec);
            return PJ_RETURN_OS_ERROR(rc);
        }
    }
#endif  /* PJ_THREAD_SET_STACK_SIZE */


#if defined(PJ_THREAD_ALLOCATE_STACK) && PJ_THREAD_ALLOCATE_STACK!=0
    /* Allocate memory for the stack */
    PJ_ASSERT_RETURN(stack_addr, PJ_EINVAL);

    if (!attr) {
        pthread_attr_init(&rec->attr);
        rec->has_attr = PJ_TRUE;
        attr = &rec->attr;
    }
    rc = pthread_attr_setstackaddr(attr, stack_addr);
    if (rc != 0) {
        destroy_thread_attr(rec);
        return PJ_RETURN_OS_ERROR(rc);
    }
#endif  /* PJ_THREAD_ALLOCATE_STACK */


    /* Create the thread. */
    rec->proc = proc;
    rec->arg = arg;
    rc = pthread_create( &rec->thread, attr, &thread_main, rec);
    if (rc != 0) {
        destroy_thread_attr(rec);
        return PJ_RETURN_OS_ERROR(rc);
    }

    PJ_LOG(6, (rec->obj_name, "Thread created"));
    return PJ_SUCCESS;

}

#endif

/*
 * pj_thread_create(...)
 */
PJ_DEF(pj_status_t) pj_thread_create( pj_pool_t *pool,
                                      const char *thread_name,
                                      pj_thread_proc *proc,
                                      void *arg,
                                      pj_size_t stack_size,
                                      unsigned flags,
                                      pj_thread_t **ptr_thread)
{
#if PJ_HAS_THREADS
    pj_status_t status;
    pj_thread_t *rec;
    void *stack_addr = NULL;
    int rc;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(pool && proc && ptr_thread, PJ_EINVAL);

    /* Create thread record and assign name for the thread */
    rec = (struct pj_thread_t*) pj_pool_zalloc(pool, sizeof(pj_thread_t));
    PJ_ASSERT_RETURN(rec, PJ_ENOMEM);

#if defined(PJ_THREAD_ALLOCATE_STACK) && PJ_THREAD_ALLOCATE_STACK!=0
    /* When pjlib allocates the stack from the pool, 0 is not
     * meaningful; fall back to PJ_THREAD_DEFAULT_STACK_SIZE.
     */
    if (stack_size == 0)
        stack_size = PJ_THREAD_DEFAULT_STACK_SIZE;
    /* Allocate memory for the stack */
    stack_addr = pj_pool_alloc(pool, stack_size);
    PJ_ASSERT_RETURN(stack_addr, PJ_ENOMEM);
#endif  /* PJ_THREAD_ALLOCATE_STACK */

    /* Emulate suspended thread with mutex. */
    if (flags & PJ_THREAD_SUSPENDED) {
        rc = pj_mutex_create_simple(pool, NULL, &rec->suspended_mutex);
        if (rc != PJ_SUCCESS) {
            return rc;
        }

        pj_mutex_lock(rec->suspended_mutex);
    } else {
        pj_assert(rec->suspended_mutex == NULL);
    }

    status = create_thread(thread_name, proc, arg, stack_size, stack_addr, rec);
    if (status == PJ_SUCCESS) {
        /* Success! */
        *ptr_thread = rec;
    }
    return status;

#else
    pj_assert(!"Threading is disabled!");
    return PJ_EINVALIDOP;
#endif
}

PJ_DEF(pj_status_t) pj_thread_create2( const char *thread_name,
                                       pj_thread_proc *proc, 
                                       void *arg,
                                       pj_size_t stack_size, 
                                       void *stack_addr,
                                       pj_thread_t *thread )
{
#if PJ_HAS_THREADS

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(proc && thread, PJ_EINVAL);

    if (thread == pj_thread_this())
        return PJ_ECANCELLED;

    return create_thread(thread_name, proc, arg, stack_size, stack_addr, thread);

#else
    pj_assert(!"Threading is disabled!");
    return PJ_EINVALIDOP;
#endif
}

/*
 * pj_thread-get_name()
 */
PJ_DEF(const char*) pj_thread_get_name(pj_thread_t *p)
{
    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(p, "");

    return p->obj_name;
}

/*
 * pj_thread_resume()
 */
PJ_DEF(pj_status_t) pj_thread_resume(pj_thread_t *p)
{
#if PJ_HAS_THREADS
    pj_status_t rc;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(p, PJ_EINVAL);

    rc = pj_mutex_unlock(p->suspended_mutex);

    return rc;
#else
    PJ_UNUSED_ARG(p);
    pj_assert(!"No multithreading support!");
    return PJ_EINVALIDOP;
#endif
}

/*
 * pj_thread_this()
 */
PJ_DEF(pj_thread_t*) pj_thread_this(void)
{
#if PJ_HAS_THREADS
    pj_thread_t *rec = (pj_thread_t*)pj_thread_local_get(thread_tls_id);

    if (rec == NULL) {
        pj_assert(!"Calling pjlib from unknown/external thread. You must "
                   "register external threads with pj_thread_register() "
                   "before calling any pjlib functions.");
    }

    /*
     * MUST NOT check stack because this function is called
     * by PJ_CHECK_STACK() itself!!!
     *
     */

    return rec;
#else
    /* Threading is disabled: there is only ever the main thread. */
    return &main_thread;
#endif
}

/*
 * pj_thread_join()
 */
PJ_DEF(pj_status_t) pj_thread_join(pj_thread_t *p)
{
#if PJ_HAS_THREADS
    pj_thread_t *rec = (pj_thread_t *)p;
    void *ret;
    int result;

    PJ_CHECK_STACK();

    if (p == pj_thread_this())
        return PJ_ECANCELLED;

    PJ_LOG(6, (pj_thread_this()->obj_name, "Joining thread %s", p->obj_name));
    result = pthread_join( rec->thread, &ret);

    /* Calling pthread_join() on a thread that no longer exists and
     * getting back ESRCH isn't an error (in this context).
     * Thanks Phil Torre <ptorre@zetron.com>.
     */
    if (result != 0 && result != ESRCH)
        return PJ_RETURN_OS_ERROR(result);

    destroy_thread_attr(rec);
    return PJ_SUCCESS;
#else
    PJ_CHECK_STACK();
    pj_assert(!"No multithreading support!");
    return PJ_EINVALIDOP;
#endif
}

/*
 * pj_thread_unregister()
 */
PJ_DEF(pj_status_t) pj_thread_unregister()
{
#if PJ_HAS_THREADS
    pj_status_t status;
    //int result;
    pj_thread_t *rec;
    PJ_CHECK_STACK();

    rec = pj_thread_this();
    PJ_ASSERT_RETURN(rec, PJ_EBUG);
    
    if ((status = pj_thread_destroy(rec)) != PJ_SUCCESS)
        return status;
    //else if ((result = pthread_detach(rec->thread)) != 0)
    //    return PJ_RETURN_OS_ERROR(result);
    else
        return pj_thread_local_set(thread_tls_id, NULL);
#else
    pj_assert(!"No multithreading support!");
    return PJ_EINVALIDOP;
#endif
}

/*
 * pj_thread_attach()
 */
PJ_DEF(pj_status_t) pj_thread_attach(const char *cstr_thread_name,
                                     pj_thread_desc desc,
                                     pj_thread_t **thread_ptr)
{
    return pj_thread_register(cstr_thread_name, desc, thread_ptr);
}

/*
 * pj_thread_destroy()
 */
PJ_DEF(pj_status_t) pj_thread_destroy(pj_thread_t *p)
{
#if PJ_HAS_THREADS
    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(p, PJ_EINVAL);

    /* Destroy mutex used to suspend thread */
    if (p->suspended_mutex) {
        pj_mutex_destroy(p->suspended_mutex);
        p->suspended_mutex = NULL;
    }
    destroy_thread_attr(p);

    return PJ_SUCCESS;
#else
    PJ_UNUSED_ARG(p);
    pj_assert(!"No multithreading support!");
    return PJ_EINVALIDOP;
#endif
}

/*
 * pj_thread_sleep()
 */
PJ_DEF(pj_status_t) pj_thread_sleep(unsigned msec)
{
/* TODO: should change this to something like PJ_OS_HAS_NANOSLEEP */
#if defined(PJ_RTEMS) && PJ_RTEMS!=0
    enum { NANOSEC_PER_MSEC = 1000000 };
    struct timespec req;

    PJ_CHECK_STACK();
    req.tv_sec = msec / 1000;
    req.tv_nsec = (msec % 1000) * NANOSEC_PER_MSEC;

    if (nanosleep(&req, NULL) == 0)
        return PJ_SUCCESS;

    return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#else
    PJ_CHECK_STACK();

    pj_set_os_error(0);

    /* A zero duration means "give up the CPU now": without this, the loop
     * below would do nothing at all, since usleep() is never reached.
     */
    if (msec == 0) {
#if PJ_HAS_SCHED_YIELD
        /* sched_yield() is specified to return int on all platforms, so
         * unlike usleep() below its return value can be checked directly.
         */
        if (sched_yield() != 0)
            return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#else
        /* usleep() is declared void on some platforms (see the note after
         * the sleep loop below), hence the errno-based check, with the same
         * ETIMEDOUT workaround the loop below needs.
         */
        usleep(0);
        if (pj_get_native_os_error() != 0 &&
            pj_get_native_os_error() != ETIMEDOUT)
        {
            return pj_get_os_error();
        }
#endif
        return PJ_SUCCESS;
    }

    /* Sleep in sub-second chunks to avoid overflow of msec*1000 for large
     * values, and to keep each usleep() argument below 1000000, which POSIX
     * requires.
     */
    while (msec > 0) {
        unsigned chunk = (msec > 500)? 500 : msec;
        usleep(chunk * 1000);
        msec -= chunk;
    }

    /* MacOS X (reported on 10.5) seems to always set errno to ETIMEDOUT.
     * It does so because usleep() is declared to return int, and we're
     * supposed to check for errno only when usleep() returns non-zero.
     * Unfortunately, usleep() is declared to return void in other platforms
     * so it's not possible to always check for the return value (unless
     * we add a detection routine in autoconf).
     *
     * As a workaround, here we check if ETIMEDOUT is returned and
     * return successfully if it is.
     */
    if (pj_get_native_os_error() == ETIMEDOUT)
        return PJ_SUCCESS;

    return pj_get_os_error();

#endif  /* PJ_RTEMS */
}

#if defined(PJ_OS_HAS_CHECK_STACK) && PJ_OS_HAS_CHECK_STACK!=0
/*
 * pj_thread_check_stack()
 * Implementation for PJ_CHECK_STACK()
 */
PJ_DEF(void) pj_thread_check_stack(const char *file, int line)
{
    char stk_ptr;
    pj_uint32_t usage;
    pj_thread_t *thread;

    /* may be called after pj_thread_unregister() */
    if (!pj_thread_is_registered())
        return;

    thread = pj_thread_this();

    /* Calculate current usage. */
    usage = (&stk_ptr > thread->stk_start) ? &stk_ptr - thread->stk_start :
                thread->stk_start - &stk_ptr;

    /* Assert if stack usage is dangerously high. */
    pj_assert("STACK OVERFLOW!! " && (usage <= thread->stk_size - 128));

    /* Keep statistic. */
    if (usage > thread->stk_max_usage) {
        thread->stk_max_usage = usage;
        thread->caller_file = file;
        thread->caller_line = line;
    }
}

/*
 * pj_thread_get_stack_max_usage()
 */
PJ_DEF(pj_uint32_t) pj_thread_get_stack_max_usage(pj_thread_t *thread)
{
    return thread->stk_max_usage;
}

/*
 * pj_thread_get_stack_info()
 */
PJ_DEF(pj_status_t) pj_thread_get_stack_info( pj_thread_t *thread,
                                              const char **file,
                                              int *line )
{
    pj_assert(thread);

    *file = thread->caller_file;
    *line = thread->caller_line;
    return 0;
}

#endif  /* PJ_OS_HAS_CHECK_STACK */

///////////////////////////////////////////////////////////////////////////////
/*
 * pj_atomic_create()
 */
PJ_DEF(pj_status_t) pj_atomic_create( pj_pool_t *pool,
                                      pj_atomic_value_t initial,
                                      pj_atomic_t **ptr_atomic)
{
#if EMULATE_ATOMICS
    pj_status_t rc;
#endif
    pj_atomic_t *atomic_var;

    atomic_var = PJ_POOL_ZALLOC_T(pool, pj_atomic_t);

    PJ_ASSERT_RETURN(atomic_var, PJ_ENOMEM);

#if HAS_STD_ATOMICS
    atomic_init(&atomic_var->value, initial);
#elif EMULATE_ATOMICS
    rc = pj_mutex_create(pool, "atm%p", PJ_MUTEX_SIMPLE, &atomic_var->mutex);
    if (rc != PJ_SUCCESS)
        return rc;
    atomic_var->value = initial;
#else
    atomic_var->value = initial;
#endif

    *ptr_atomic = atomic_var;
    return PJ_SUCCESS;
}

/*
 * pj_atomic_destroy()
 */
PJ_DEF(pj_status_t) pj_atomic_destroy( pj_atomic_t *atomic_var )
{
#if EMULATE_ATOMICS
    pj_status_t status;
#endif

    PJ_ASSERT_RETURN(atomic_var, PJ_EINVAL);

#if EMULATE_ATOMICS
    status = pj_mutex_destroy( atomic_var->mutex );
    if (status == PJ_SUCCESS) {
        atomic_var->mutex = NULL;
    }
    return status;
#else
    return 0;
#endif
}

/*
 * pj_atomic_set()
 */
PJ_DEF(void) pj_atomic_set(pj_atomic_t *atomic_var, pj_atomic_value_t value)
{
#if EMULATE_ATOMICS
    pj_status_t status;
#endif

    PJ_CHECK_STACK();
    PJ_ASSERT_ON_FAIL(atomic_var, return);

#if HAS_STD_ATOMICS
    atomic_store(&atomic_var->value, value);
#elif EMULATE_ATOMICS
    status = pj_mutex_lock( atomic_var->mutex );
    if (status != PJ_SUCCESS) {
        return;
    }
    atomic_var->value = value;
    pj_mutex_unlock( atomic_var->mutex);
#else
    atomic_var->value = value;
#endif
}

/*
 * pj_atomic_get()
 */
PJ_DEF(pj_atomic_value_t) pj_atomic_get(pj_atomic_t *atomic_var)
{
    pj_atomic_value_t oldval;

    PJ_CHECK_STACK();

#if HAS_STD_ATOMICS
    oldval = atomic_load(&atomic_var->value);
#elif EMULATE_ATOMICS
    pj_mutex_lock( atomic_var->mutex );
    oldval = atomic_var->value;
    pj_mutex_unlock( atomic_var->mutex);
#else
    oldval = atomic_var->value;
#endif

    return oldval;
}

/*
 * pj_atomic_inc_and_get()
 */
PJ_DEF(pj_atomic_value_t) pj_atomic_inc_and_get(pj_atomic_t *atomic_var)
{
    pj_atomic_value_t new_value;

    PJ_CHECK_STACK();

#if HAS_STD_ATOMICS
    new_value = atomic_fetch_add(&atomic_var->value, 1) + 1;
#elif EMULATE_ATOMICS
    pj_mutex_lock( atomic_var->mutex );
    new_value = ++atomic_var->value;
    pj_mutex_unlock( atomic_var->mutex);
#else
    new_value = ++atomic_var->value;
#endif

    return new_value;
}
/*
 * pj_atomic_inc()
 */
PJ_DEF(void) pj_atomic_inc(pj_atomic_t *atomic_var)
{
    PJ_ASSERT_ON_FAIL(atomic_var, return);
    pj_atomic_inc_and_get(atomic_var);
}

/*
 * pj_atomic_dec_and_get()
 */
PJ_DEF(pj_atomic_value_t) pj_atomic_dec_and_get(pj_atomic_t *atomic_var)
{
    pj_atomic_value_t new_value;

    PJ_CHECK_STACK();

#if HAS_STD_ATOMICS
    new_value = atomic_fetch_sub(&atomic_var->value, 1) - 1;
#elif EMULATE_ATOMICS
    pj_mutex_lock( atomic_var->mutex );
    new_value = --atomic_var->value;
    pj_mutex_unlock( atomic_var->mutex);
#else
    new_value = --atomic_var->value;
#endif

    return new_value;
}

/*
 * pj_atomic_dec()
 */
PJ_DEF(void) pj_atomic_dec(pj_atomic_t *atomic_var)
{
    PJ_ASSERT_ON_FAIL(atomic_var, return);
    pj_atomic_dec_and_get(atomic_var);
}

/*
 * pj_atomic_add_and_get()
 */
PJ_DEF(pj_atomic_value_t) pj_atomic_add_and_get( pj_atomic_t *atomic_var,
                                                 pj_atomic_value_t value )
{
    pj_atomic_value_t new_value;

#if HAS_STD_ATOMICS
    new_value = atomic_fetch_add(&atomic_var->value, value) + value;
#elif EMULATE_ATOMICS
    pj_mutex_lock( atomic_var->mutex );
    new_value = atomic_var->value += value;
    pj_mutex_unlock( atomic_var->mutex);
#else
    new_value = atomic_var->value += value;
#endif

    return new_value;
}

/*
 * pj_atomic_add()
 */
PJ_DEF(void) pj_atomic_add( pj_atomic_t *atomic_var,
                            pj_atomic_value_t value )
{
    PJ_ASSERT_ON_FAIL(atomic_var, return);
    pj_atomic_add_and_get(atomic_var, value);
}

///////////////////////////////////////////////////////////////////////////////
#if TLS_USE_PTHREAD_KEYS
/* The pthread key is handed back to the caller as a long index. */
PJ_STATIC_ASSERT(sizeof(pthread_key_t) <= sizeof(long),
                 pthread_key_t_must_fit_in_long);
#endif

/*
 * pj_thread_local_alloc()
 */
PJ_DEF(pj_status_t) pj_thread_local_alloc(long *p_index)
{
#if TLS_USE_PTHREAD_KEYS
    pthread_key_t key;
    int rc;

    PJ_ASSERT_RETURN(p_index != NULL, PJ_EINVAL);

    if ((rc=pthread_key_create(&key, NULL)) != 0)
        return PJ_RETURN_OS_ERROR(rc);

    *p_index = key;
    return PJ_SUCCESS;
#else
    int i;

    PJ_ASSERT_RETURN(p_index != NULL, PJ_EINVAL);

    /* Before pj_init() completes there is only one thread, so no lock is
     * needed.
     */
    if (initialized)
        pj_enter_critical_section();

    for (i=0; i<MAX_TLS; ++i) {
        if (tls_gen[i] == 0)
            break;
    }
    if (i < MAX_TLS) {
        if (++tls_gen_counter == 0)
            ++tls_gen_counter;
        tls_gen[i] = tls_gen_counter;
    }

    if (initialized)
        pj_leave_critical_section();

    if (i == MAX_TLS)
        return PJ_ETOOMANY;

    *p_index = i;
    return PJ_SUCCESS;
#endif
}

/*
 * pj_thread_local_free()
 */
PJ_DEF(void) pj_thread_local_free(long index)
{
    PJ_CHECK_STACK();
#if TLS_USE_PTHREAD_KEYS
    pthread_key_delete(index);
#else
    if (index < 0 || index >= MAX_TLS)
        return;
    if (initialized)
        pj_enter_critical_section();
    tls_gen[index] = 0;
    if (initialized)
        pj_leave_critical_section();
#endif
}

/*
 * pj_thread_local_set()
 */
PJ_DEF(pj_status_t) pj_thread_local_set(long index, void *value)
{
    //Can't check stack because this function is called in the
    //beginning before main thread is initialized.
    //PJ_CHECK_STACK();
#if TLS_USE_PTHREAD_KEYS
    int rc=pthread_setspecific(index, value);
    return rc==0 ? PJ_SUCCESS : PJ_RETURN_OS_ERROR(rc);
#else
    if (index < 0 || index >= MAX_TLS)
        return PJ_EINVAL;
    tls_set_gen[index] = tls_gen[index];
    tls[index] = value;
    return PJ_SUCCESS;
#endif
}

PJ_DEF(void*) pj_thread_local_get(long index)
{
    //Can't check stack because this function is called
    //by PJ_CHECK_STACK() itself!!!
    //PJ_CHECK_STACK();
#if TLS_USE_PTHREAD_KEYS
    return pthread_getspecific(index);
#else
    /* An index freed or never allocated reads NULL, as a pthread key
     * does; after pj_shutdown() that includes pjlib's own thread index.
     */
    if (index < 0 || index >= MAX_TLS)
        return NULL;
    return tls_gen[index] && tls_set_gen[index] == tls_gen[index] ?
           tls[index] : NULL;
#endif
}

///////////////////////////////////////////////////////////////////////////////
PJ_DEF(void) pj_enter_critical_section(void)
{
#if PJ_HAS_THREADS
    pj_mutex_lock(&critical_section);
#endif
}

PJ_DEF(void) pj_leave_critical_section(void)
{
#if PJ_HAS_THREADS
    pj_mutex_unlock(&critical_section);
#endif
}


///////////////////////////////////////////////////////////////////////////////
#if defined(PJ_LINUX) && PJ_LINUX!=0
PJ_BEGIN_DECL
PJ_DECL(int) pthread_mutexattr_settype(pthread_mutexattr_t*,int);
PJ_END_DECL
#endif

#if PJ_HAS_THREADS
static pj_status_t init_mutex(pj_mutex_t *mutex, const char *name, int type)
{
    pthread_mutexattr_t attr;
    int rc;

    PJ_CHECK_STACK();

    rc = pthread_mutexattr_init(&attr);
    if (rc != 0)
        return PJ_RETURN_OS_ERROR(rc);

    if (type == PJ_MUTEX_SIMPLE) {
#if (defined(PJ_LINUX) && PJ_LINUX!=0) || \
    defined(PJ_HAS_PTHREAD_MUTEXATTR_SETTYPE)
        rc = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_NORMAL);
#elif (defined(PJ_RTEMS) && PJ_RTEMS!=0) || \
       defined(PJ_PTHREAD_MUTEXATTR_T_HAS_RECURSIVE)
        /* Nothing to do, default is simple */
#else
        rc = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_NORMAL);
#endif
    } else {
#if (defined(PJ_LINUX) && PJ_LINUX!=0) || \
     defined(PJ_HAS_PTHREAD_MUTEXATTR_SETTYPE)
        rc = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
#elif (defined(PJ_RTEMS) && PJ_RTEMS!=0) || \
       defined(PJ_PTHREAD_MUTEXATTR_T_HAS_RECURSIVE)
        // Phil Torre <ptorre@zetron.com>:
        // The RTEMS implementation of POSIX mutexes doesn't include
        // pthread_mutexattr_settype(), so what follows is a hack
        // until I get RTEMS patched to support the set/get functions.
        //
        // More info:
        //   newlib's pthread also lacks pthread_mutexattr_settype(),
        //   but it seems to have mutexattr.recursive.
        PJ_TODO(FIX_RTEMS_RECURSIVE_MUTEX_TYPE)
        attr.recursive = 1;
#else
        rc = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
#endif
    }

    if (rc != 0) {
        pthread_mutexattr_destroy(&attr);
        return PJ_RETURN_OS_ERROR(rc);
    }

    rc = pthread_mutex_init(&mutex->mutex, &attr);
    if (rc != 0) {
        pthread_mutexattr_destroy(&attr);
        return PJ_RETURN_OS_ERROR(rc);
    }

    rc = pthread_mutexattr_destroy(&attr);
    if (rc != 0) {
        pj_status_t status = PJ_RETURN_OS_ERROR(rc);
        pthread_mutex_destroy(&mutex->mutex);
        return status;
    }

#if PJ_DEBUG
    /* Set owner. */
    mutex->nesting_level = 0;
    mutex->owner = NULL;
    mutex->owner_name[0] = '\0';
#endif

    /* Set name. */
    if (!name) {
        name = "mtx%p";
    }
    {
        const char *p = strchr(name, '%');
        /* Only expand the "%p" object-id convention; never treat an
         * arbitrary name as a printf format string.
         */
        if (p && *(p+1)=='p' && *(p+2)=='\0') {
            pj_ansi_snprintf(mutex->obj_name, PJ_MAX_OBJ_NAME, name, mutex);
        } else {
            pj_ansi_strxcpy(mutex->obj_name, name, PJ_MAX_OBJ_NAME);
        }
    }

    PJ_LOG(6, (mutex->obj_name, "Mutex created"));
    return PJ_SUCCESS;
}
#endif /* PJ_HAS_THREADS */

/*
 * pj_mutex_create()
 */
PJ_DEF(pj_status_t) pj_mutex_create(pj_pool_t *pool,
                                    const char *name,
                                    int type,
                                    pj_mutex_t **ptr_mutex)
{
#if PJ_HAS_THREADS
    pj_status_t rc;
    pj_mutex_t *mutex;

    PJ_ASSERT_RETURN(pool && ptr_mutex, PJ_EINVAL);

    mutex = PJ_POOL_ALLOC_T(pool, pj_mutex_t);
    PJ_ASSERT_RETURN(mutex, PJ_ENOMEM);

    if ((rc=init_mutex(mutex, name, type)) != PJ_SUCCESS)
        return rc;

    *ptr_mutex = mutex;
    return PJ_SUCCESS;
#else /* PJ_HAS_THREADS */
    *ptr_mutex = (pj_mutex_t*)1;
    return PJ_SUCCESS;
#endif
}

/*
 * pj_mutex_create_simple()
 */
PJ_DEF(pj_status_t) pj_mutex_create_simple( pj_pool_t *pool,
                                            const char *name,
                                            pj_mutex_t **mutex )
{
    return pj_mutex_create(pool, name, PJ_MUTEX_SIMPLE, mutex);
}

/*
 * pj_mutex_create_recursive()
 */
PJ_DEF(pj_status_t) pj_mutex_create_recursive( pj_pool_t *pool,
                                               const char *name,
                                               pj_mutex_t **mutex )
{
    return pj_mutex_create(pool, name, PJ_MUTEX_RECURSE, mutex);
}

/*
 * pj_mutex_lock()
 */
PJ_DEF(pj_status_t) pj_mutex_lock(pj_mutex_t *mutex)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(mutex, PJ_EINVAL);

#if PJ_DEBUG
    PJ_LOG(6,(mutex->obj_name, "Mutex: thread %s is waiting (mutex owner=%s)",
                                pj_thread_this()->obj_name,
                                mutex->owner_name));
#else
    PJ_LOG(6,(mutex->obj_name, "Mutex: thread %s is waiting",
                                pj_thread_this()->obj_name));
#endif

    status = pthread_mutex_lock( &mutex->mutex );


#if PJ_DEBUG
    if (status == PJ_SUCCESS) {
        mutex->owner = pj_thread_this();
        pj_ansi_strxcpy(mutex->owner_name, mutex->owner->obj_name,
                        sizeof(mutex->owner_name));
        ++mutex->nesting_level;
    }

    PJ_LOG(6,(mutex->obj_name,
              (status==0 ?
                "Mutex acquired by thread %s (level=%d)" :
                "Mutex acquisition FAILED by %s (level=%d)"),
              pj_thread_this()->obj_name,
              mutex->nesting_level));
#else
    PJ_LOG(6,(mutex->obj_name,
              (status==0 ? "Mutex acquired by thread %s" : "FAILED by %s"),
              pj_thread_this()->obj_name));
#endif

    if (status == 0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(status);
#else   /* PJ_HAS_THREADS */
    pj_assert( mutex == (pj_mutex_t*)1 );
    return PJ_SUCCESS;
#endif
}

/*
 * pj_mutex_unlock()
 */
PJ_DEF(pj_status_t) pj_mutex_unlock(pj_mutex_t *mutex)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(mutex, PJ_EINVAL);

#if PJ_DEBUG
    pj_assert(mutex->owner == pj_thread_this());
    if (--mutex->nesting_level == 0) {
        mutex->owner = NULL;
        mutex->owner_name[0] = '\0';
    }

    PJ_LOG(6,(mutex->obj_name, "Mutex released by thread %s (level=%d)",
                                pj_thread_this()->obj_name,
                                mutex->nesting_level));
#else
    PJ_LOG(6,(mutex->obj_name, "Mutex released by thread %s",
                                pj_thread_this()->obj_name));
#endif

    status = pthread_mutex_unlock( &mutex->mutex );
    if (status == 0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(status);

#else /* PJ_HAS_THREADS */
    pj_assert( mutex == (pj_mutex_t*)1 );
    return PJ_SUCCESS;
#endif
}

/*
 * pj_mutex_trylock()
 */
PJ_DEF(pj_status_t) pj_mutex_trylock(pj_mutex_t *mutex)
{
#if PJ_HAS_THREADS
    int status;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(mutex, PJ_EINVAL);

    PJ_LOG(6,(mutex->obj_name, "Mutex: thread %s is trying",
                                pj_thread_this()->obj_name));

    status = pthread_mutex_trylock( &mutex->mutex );

    if (status==0) {
#if PJ_DEBUG
        mutex->owner = pj_thread_this();
        pj_ansi_strxcpy(mutex->owner_name, mutex->owner->obj_name,
                        sizeof(mutex->owner_name));
        ++mutex->nesting_level;

        PJ_LOG(6,(mutex->obj_name, "Mutex acquired by thread %s (level=%d)",
                                   pj_thread_this()->obj_name,
                                   mutex->nesting_level));
#else
        PJ_LOG(6,(mutex->obj_name, "Mutex acquired by thread %s",
                                  pj_thread_this()->obj_name));
#endif
    } else {
        PJ_LOG(6,(mutex->obj_name, "Mutex: thread %s's trylock() failed",
                                    pj_thread_this()->obj_name));
    }

    if (status==0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(status);
#else   /* PJ_HAS_THREADS */
    pj_assert( mutex == (pj_mutex_t*)1);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_mutex_destroy()
 */
PJ_DEF(pj_status_t) pj_mutex_destroy(pj_mutex_t *mutex)
{
    enum { RETRY = 4 };
    int status = 0;
#if PJ_HAS_THREADS
    unsigned retry;
#endif

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(mutex, PJ_EINVAL);

#if PJ_HAS_THREADS
    PJ_LOG(6,(mutex->obj_name, "Mutex destroyed by thread %s",
                               pj_thread_this()->obj_name));

    for (retry=0; retry<RETRY; ++retry) {
        status = pthread_mutex_destroy( &mutex->mutex );
        if (status == PJ_SUCCESS)
            break;
        else if (retry<RETRY-1 && status == EBUSY)
            pthread_mutex_unlock(&mutex->mutex);
    }

    if (status == 0)
        return PJ_SUCCESS;
    else {
        return PJ_RETURN_OS_ERROR(status);
    }
#else
    pj_assert( mutex == (pj_mutex_t*)1 );
    status = PJ_SUCCESS;
    return status;
#endif
}

#if PJ_DEBUG
PJ_DEF(pj_bool_t) pj_mutex_is_locked(pj_mutex_t *mutex)
{
#if PJ_HAS_THREADS
    return mutex->owner == pj_thread_this();
#else
    return 1;
#endif
}
#endif

///////////////////////////////////////////////////////////////////////////////
/*
 * Include Read/Write mutex emulation for POSIX platforms that lack it (e.g.
 * RTEMS). Otherwise use POSIX rwlock.
 *
 * Darwin also needs the emulation: its rwlock blocks new readers while a
 * writer is waiting, even a thread that already holds the lock for reading,
 * which then deadlocks with the writer.
 */
#if (defined(PJ_EMULATE_RWMUTEX) && PJ_EMULATE_RWMUTEX!=0) || \
    (defined(PJ_DARWINOS) && PJ_DARWINOS!=0 && PJ_HAS_THREADS)
    /* We need semaphore functionality to emulate rwmutex */
#   if !defined(PJ_HAS_SEMAPHORE) || PJ_HAS_SEMAPHORE==0
#       error "Semaphore support needs to be enabled to emulate rwmutex"
#   endif
#   include "os_rwmutex.c"
#else
struct pj_rwmutex_t
{
    pthread_rwlock_t rwlock;
};

/* PJ_HAS_THREADS==0 only. */
#define DUMMY_RWMUTEX  ((pj_rwmutex_t*)1)

PJ_DEF(pj_status_t) pj_rwmutex_create(pj_pool_t *pool, const char *name,
                                      pj_rwmutex_t **p_mutex)
{
    pj_rwmutex_t *rwm;
    pj_status_t status;

    PJ_UNUSED_ARG(name);

#if PJ_HAS_THREADS
    rwm = PJ_POOL_ALLOC_T(pool, pj_rwmutex_t);
    PJ_ASSERT_RETURN(rwm, PJ_ENOMEM);

    status = pthread_rwlock_init(&rwm->rwlock, NULL);
    if (status != 0)
        return PJ_RETURN_OS_ERROR(status);

    *p_mutex = rwm;
    return PJ_SUCCESS;
#else
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(rwm);
    PJ_UNUSED_ARG(status);
    *p_mutex = DUMMY_RWMUTEX;
    return PJ_SUCCESS;
#endif
}

/*
 * Lock the mutex for reading.
 *
 */
PJ_DEF(pj_status_t) pj_rwmutex_lock_read(pj_rwmutex_t *mutex)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    status = pthread_rwlock_rdlock(&mutex->rwlock);
    if (status != 0)
        return PJ_RETURN_OS_ERROR(status);

    return PJ_SUCCESS;
#else
    pj_assert(mutex == DUMMY_RWMUTEX);
    return PJ_SUCCESS;
#endif
}

/*
 * Lock the mutex for writing.
 *
 */
PJ_DEF(pj_status_t) pj_rwmutex_lock_write(pj_rwmutex_t *mutex)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    status = pthread_rwlock_wrlock(&mutex->rwlock);
    if (status != 0)
        return PJ_RETURN_OS_ERROR(status);

    return PJ_SUCCESS;
#else
    pj_assert(mutex == DUMMY_RWMUTEX);
    return PJ_SUCCESS;
#endif
}

/*
 * Release read lock.
 *
 */
PJ_DEF(pj_status_t) pj_rwmutex_unlock_read(pj_rwmutex_t *mutex)
{
    return pj_rwmutex_unlock_write(mutex);
}

/*
 * Release write lock.
 *
 */
PJ_DEF(pj_status_t) pj_rwmutex_unlock_write(pj_rwmutex_t *mutex)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    status = pthread_rwlock_unlock(&mutex->rwlock);
    if (status != 0)
        return PJ_RETURN_OS_ERROR(status);

    return PJ_SUCCESS;
#else
    pj_assert(mutex == DUMMY_RWMUTEX);
    return PJ_SUCCESS;
#endif
}

/*
 * Destroy reader/writer mutex.
 *
 */
PJ_DEF(pj_status_t) pj_rwmutex_destroy(pj_rwmutex_t *mutex)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    status = pthread_rwlock_destroy(&mutex->rwlock);
    if (status != 0)
        return PJ_RETURN_OS_ERROR(status);

    return PJ_SUCCESS;
#else
    pj_assert(mutex == DUMMY_RWMUTEX);
    return PJ_SUCCESS;
#endif
}

#endif  /* PJ_EMULATE_RWMUTEX */


///////////////////////////////////////////////////////////////////////////////
#if defined(PJ_HAS_SEMAPHORE) && PJ_HAS_SEMAPHORE != 0

/*
 * pj_sem_create()
 */
PJ_DEF(pj_status_t) pj_sem_create( pj_pool_t *pool,
                                   const char *name,
                                   unsigned initial,
                                   unsigned max,
                                   pj_sem_t **ptr_sem)
{
#if PJ_HAS_THREADS
    pj_sem_t *sem;
    PJ_UNUSED_ARG(max);

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(pool != NULL && ptr_sem != NULL, PJ_EINVAL);

    sem = PJ_POOL_ALLOC_T(pool, pj_sem_t);
    PJ_ASSERT_RETURN(sem, PJ_ENOMEM);

#if defined(PJ_DARWINOS) && PJ_DARWINOS!=0
#   if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
    sem->sem = dispatch_semaphore_create(initial);
    if (sem->sem == NULL)
        return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#   else
    /* MacOS X doesn't support anonymous semaphore */
    {
        char sem_name[PJ_GUID_MAX_LENGTH+1];
        pj_str_t nam;

        /* We should use SEM_NAME_LEN, but this doesn't seem to be
         * declared anywhere? The value here is just from trial and error
         * to get the longest name supported.
         */
#       define MAX_SEM_NAME_LEN 23

        /* Create a unique name for the semaphore. */
        if (PJ_GUID_STRING_LENGTH <= MAX_SEM_NAME_LEN) {
            nam.ptr = sem_name;
            pj_generate_unique_string(&nam);
            sem_name[nam.slen] = '\0';
        } else {
            pj_create_random_string(sem_name, MAX_SEM_NAME_LEN);
            sem_name[MAX_SEM_NAME_LEN] = '\0';
        }

        /* Create semaphore */
        sem->sem = sem_open(sem_name, O_CREAT|O_EXCL, S_IRUSR|S_IWUSR,
                            initial);
        if (sem->sem == SEM_FAILED)
            return PJ_RETURN_OS_ERROR(pj_get_native_os_error());

        /* And immediately release the name as we don't need it */
        sem_unlink(sem_name);
    }
#   endif
#else
    sem->sem = PJ_POOL_ALLOC_T(pool, sem_t);
    if (sem_init( sem->sem, 0, initial) != 0)
        return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#endif

    /* Set name. */
    if (!name) {
        name = "sem%p";
    }
    {
        const char *p = strchr(name, '%');
        /* Only expand the "%p" object-id convention; never treat an
         * arbitrary name as a printf format string.
         */
        if (p && *(p+1)=='p' && *(p+2)=='\0') {
            pj_ansi_snprintf(sem->obj_name, PJ_MAX_OBJ_NAME, name, sem);
        } else {
            pj_ansi_strxcpy(sem->obj_name, name, PJ_MAX_OBJ_NAME);
        }
    }

    PJ_LOG(6, (sem->obj_name, "Semaphore created"));

    *ptr_sem = sem;
    return PJ_SUCCESS;
#else
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(name);
    PJ_UNUSED_ARG(initial);
    PJ_UNUSED_ARG(max);
    *ptr_sem = (pj_sem_t*)1;
    return PJ_SUCCESS;
#endif
}

/*
 * pj_sem_wait()
 */
PJ_DEF(pj_status_t) pj_sem_wait(pj_sem_t *sem)
{
#if PJ_HAS_THREADS
    long result;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(sem, PJ_EINVAL);

    PJ_LOG(6, (sem->obj_name, "Semaphore: thread %s is waiting",
                              pj_thread_this()->obj_name));

#if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
    result = dispatch_semaphore_wait(sem->sem, DISPATCH_TIME_FOREVER);
#else
    do {
        result = sem_wait( sem->sem );
    } while (result != 0 && errno == EINTR);
#endif

    if (result == 0) {
        PJ_LOG(6, (sem->obj_name, "Semaphore acquired by thread %s",
                                  pj_thread_this()->obj_name));
    } else {
        PJ_LOG(6, (sem->obj_name, "Semaphore: thread %s FAILED to acquire",
                                  pj_thread_this()->obj_name));
    }

    if (result == 0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#else
    pj_assert( sem == (pj_sem_t*) 1 );
    return PJ_SUCCESS;
#endif
}

/*
 * pj_sem_trywait()
 */
PJ_DEF(pj_status_t) pj_sem_trywait(pj_sem_t *sem)
{
#if PJ_HAS_THREADS
    long result;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(sem, PJ_EINVAL);

#if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
    result = dispatch_semaphore_wait(sem->sem, DISPATCH_TIME_NOW);
#else
    result = sem_trywait( sem->sem );
#endif

    if (result == 0) {
        PJ_LOG(6, (sem->obj_name, "Semaphore acquired by thread %s",
                                  pj_thread_this()->obj_name));
    }
    if (result == 0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#else
    pj_assert( sem == (pj_sem_t*)1 );
    return PJ_SUCCESS;
#endif
}

/*
 * pj_sem_post()
 */
PJ_DEF(pj_status_t) pj_sem_post(pj_sem_t *sem)
{
#if PJ_HAS_THREADS
    int result;
    PJ_LOG(6, (sem->obj_name, "Semaphore released by thread %s",
                              pj_thread_this()->obj_name));
#if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
    dispatch_semaphore_signal(sem->sem);
    result = 0;
#else
    result = sem_post( sem->sem );
#endif

    if (result == 0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#else
    pj_assert( sem == (pj_sem_t*) 1);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_sem_destroy()
 */
PJ_DEF(pj_status_t) pj_sem_destroy(pj_sem_t *sem)
{
#if PJ_HAS_THREADS
    int result;

    PJ_CHECK_STACK();
    PJ_ASSERT_RETURN(sem, PJ_EINVAL);

    PJ_LOG(6, (sem->obj_name, "Semaphore destroyed by thread %s",
                              pj_thread_this()->obj_name));
#if defined(PJ_DARWINOS) && PJ_DARWINOS!=0
#   if defined(PJ_SEMAPHORE_USE_DISPATCH_SEM) && PJ_SEMAPHORE_USE_DISPATCH_SEM != 0
    dispatch_release(sem->sem);
    result = 0;
#   else
    result = sem_close( sem->sem );
#   endif
#else
    result = sem_destroy( sem->sem );
#endif

    if (result == 0)
        return PJ_SUCCESS;
    else
        return PJ_RETURN_OS_ERROR(pj_get_native_os_error());
#else
    pj_assert( sem == (pj_sem_t*) 1 );
    return PJ_SUCCESS;
#endif
}

#endif  /* PJ_HAS_SEMAPHORE */

///////////////////////////////////////////////////////////////////////////////
#if defined(PJ_HAS_EVENT_OBJ) && PJ_HAS_EVENT_OBJ != 0

/* PJ_HAS_THREADS==0 only. */
#define DUMMY_EVENT  ((pj_event_t*)1)

/*
 * pj_event_create()
 */

PJ_DEF(pj_status_t) pj_event_create(pj_pool_t *pool, const char *name,
                                    pj_bool_t manual_reset, pj_bool_t initial,
                                    pj_event_t **ptr_event)
{
#if PJ_HAS_THREADS
    pj_event_t *event;
    pj_status_t rc;
    int prc;

    event = PJ_POOL_ALLOC_T(pool, pj_event_t);
    PJ_ASSERT_RETURN(event, PJ_ENOMEM);

    rc = init_mutex(&event->mutex, name, PJ_MUTEX_SIMPLE);
    if (rc != PJ_SUCCESS)
        return rc;

    prc = 0;
    event->mono_cond = PJ_FALSE;
#if EVENT_HAS_MONOTONIC_COND
    {
        pthread_condattr_t attr;

        if (pthread_condattr_init(&attr) == 0) {
            if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0) {
                prc = pthread_cond_init(&event->cond, &attr);
                event->mono_cond = (prc == 0);
            }
            pthread_condattr_destroy(&attr);
        }
    }
#endif
    if (!event->mono_cond)
        prc = pthread_cond_init(&event->cond, 0);

    if (prc != 0) {
        pj_mutex_destroy(&event->mutex);
        return PJ_RETURN_OS_ERROR(prc);
    }

    event->auto_reset = !manual_reset;
    event->threads_waiting = 0;

    if (initial) {
        event->state = EV_STATE_SET;
        event->threads_to_release = 1;
    } else {
        event->state = EV_STATE_OFF;
        event->threads_to_release = 0;
    }

    *ptr_event = event;
    return PJ_SUCCESS;
#else
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(name);
    PJ_UNUSED_ARG(manual_reset);
    PJ_UNUSED_ARG(initial);
    *ptr_event = DUMMY_EVENT;
    return PJ_SUCCESS;
#endif
}

#if PJ_HAS_THREADS
static void event_on_one_release(pj_event_t *event)
{
    if (event->state == EV_STATE_SET) {
        if (event->auto_reset) {
            event->threads_to_release = 0;
            event->state = EV_STATE_OFF;
        } else {
            /* Manual reset remains on */
        }
    } else {
        if (event->auto_reset) {
            /* Only release one */
            event->threads_to_release = 0;
            event->state = EV_STATE_OFF;
        } else {
            event->threads_to_release--;
            pj_assert(event->threads_to_release >= 0);
            if (event->threads_to_release==0)
                event->state = EV_STATE_OFF;
        }
    }
}
#endif  /* PJ_HAS_THREADS */

/*
 * pj_event_wait()
 */
PJ_DEF(pj_status_t) pj_event_wait(pj_event_t *event)
{
#if PJ_HAS_THREADS
    pthread_mutex_lock(&event->mutex.mutex);
    event->threads_waiting++;
    while (event->state == EV_STATE_OFF)
        pthread_cond_wait(&event->cond, &event->mutex.mutex);
    event->threads_waiting--;
    event_on_one_release(event);
    pthread_mutex_unlock(&event->mutex.mutex);
    return PJ_SUCCESS;
#else
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_event_timedwait()
 */
PJ_DEF(pj_status_t) pj_event_timedwait(pj_event_t *event, unsigned timeout)
{
#if PJ_HAS_THREADS
    struct timespec abstime;
    pj_status_t status = PJ_SUCCESS;
    int prc = 0;

    PJ_ASSERT_RETURN(event, PJ_EINVAL);

    if (timeout == 0) {
        /* Report the same status as the Win32 implementation does. */
        return pj_event_trywait(event)==PJ_SUCCESS? PJ_SUCCESS : PJ_ETIMEDOUT;
    }

#if EVENT_HAS_MONOTONIC_COND
    if (event->mono_cond) {
        clock_gettime(CLOCK_MONOTONIC, &abstime);
    } else
#endif
    {
        pj_time_val tv;

        pj_gettimeofday(&tv);
        abstime.tv_sec = tv.sec;
        abstime.tv_nsec = tv.msec * 1000000;
    }
    abstime.tv_sec += timeout / 1000;
    abstime.tv_nsec += (timeout % 1000) * 1000000;
    if (abstime.tv_nsec >= 1000000000) {
        abstime.tv_sec++;
        abstime.tv_nsec -= 1000000000;
    }

    pthread_mutex_lock(&event->mutex.mutex);
    event->threads_waiting++;
    while (event->state == EV_STATE_OFF && prc == 0) {
        prc = pthread_cond_timedwait(&event->cond, &event->mutex.mutex,
                                     &abstime);
    }
    event->threads_waiting--;
    if (event->state != EV_STATE_OFF) {
        event_on_one_release(event);
    } else if (prc == ETIMEDOUT) {
        status = PJ_ETIMEDOUT;
    } else {
        status = PJ_RETURN_OS_ERROR(prc);
    }
    pthread_mutex_unlock(&event->mutex.mutex);

    return status;
#else
    PJ_UNUSED_ARG(timeout);
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_event_trywait()
 */
PJ_DEF(pj_status_t) pj_event_trywait(pj_event_t *event)
{
#if PJ_HAS_THREADS
    pj_status_t status;

    pthread_mutex_lock(&event->mutex.mutex);
    status = event->state != EV_STATE_OFF ? PJ_SUCCESS : -1;
    if (status==PJ_SUCCESS) {
        event_on_one_release(event);
    }
    pthread_mutex_unlock(&event->mutex.mutex);

    return status;
#else
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_event_set()
 */
PJ_DEF(pj_status_t) pj_event_set(pj_event_t *event)
{
#if PJ_HAS_THREADS
    pthread_mutex_lock(&event->mutex.mutex);
    event->threads_to_release = 1;
    event->state = EV_STATE_SET;
    if (event->auto_reset)
        pthread_cond_signal(&event->cond);
    else
        pthread_cond_broadcast(&event->cond);
    pthread_mutex_unlock(&event->mutex.mutex);
    return PJ_SUCCESS;
#else
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_event_pulse()
 */
PJ_DEF(pj_status_t) pj_event_pulse(pj_event_t *event)
{
#if PJ_HAS_THREADS
    pthread_mutex_lock(&event->mutex.mutex);
    if (event->threads_waiting) {
        event->threads_to_release = event->auto_reset ? 1 :
                                        event->threads_waiting;
        event->state = EV_STATE_PULSED;
        if (event->threads_to_release==1)
            pthread_cond_signal(&event->cond);
        else
            pthread_cond_broadcast(&event->cond);
    }
    pthread_mutex_unlock(&event->mutex.mutex);
    return PJ_SUCCESS;
#else
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_event_reset()
 */
PJ_DEF(pj_status_t) pj_event_reset(pj_event_t *event)
{
#if PJ_HAS_THREADS
    pthread_mutex_lock(&event->mutex.mutex);
    event->state = EV_STATE_OFF;
    event->threads_to_release = 0;
    pthread_mutex_unlock(&event->mutex.mutex);
    return PJ_SUCCESS;
#else
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}

/*
 * pj_event_destroy()
 */
PJ_DEF(pj_status_t) pj_event_destroy(pj_event_t *event)
{
#if PJ_HAS_THREADS
    pj_mutex_destroy(&event->mutex);
    pthread_cond_destroy(&event->cond);
    return PJ_SUCCESS;
#else
    pj_assert(event == DUMMY_EVENT);
    return PJ_SUCCESS;
#endif
}


#endif  /* PJ_HAS_EVENT_OBJ */

///////////////////////////////////////////////////////////////////////////////

#if defined(_POSIX_BARRIERS) && _POSIX_BARRIERS >= 200112L && PJ_HAS_THREADS
    /* pthread_barrier is supported. */

/**
 * Barrier object.
 */
PJ_DEF(pj_status_t) pj_barrier_create(pj_pool_t *pool, unsigned trip_count, pj_barrier_t **p_barrier) 
{
    pj_barrier_t *barrier;
    int rc;
    PJ_ASSERT_RETURN(pool && p_barrier, PJ_EINVAL);
    barrier = (pj_barrier_t *)pj_pool_zalloc(pool, sizeof(pj_barrier_t));
    if (barrier == NULL)
        return PJ_ENOMEM;
    rc = pthread_barrier_init(&barrier->barrier, NULL, trip_count);
    if (rc == 0)
        *p_barrier = barrier;
    return PJ_STATUS_FROM_OS(rc);
}

/**
 * Wait on the barrier.
 */
PJ_DEF(pj_int32_t) pj_barrier_wait(pj_barrier_t *barrier, pj_uint32_t flags) 
{
    int rc;

    PJ_UNUSED_ARG(flags);
    rc = pthread_barrier_wait(&barrier->barrier);
    switch (rc) {
    case 0:
        return PJ_FALSE;
    case PTHREAD_BARRIER_SERIAL_THREAD:
        return PJ_TRUE;
    default:
        return PJ_STATUS_FROM_OS(rc);
    }
}

/**
 * Destroy the barrier.
 */
PJ_DEF(pj_status_t) pj_barrier_destroy(pj_barrier_t *barrier) 
{
    int status = pthread_barrier_destroy(&barrier->barrier);
    return PJ_STATUS_FROM_OS(status);
}

#elif PJ_HAS_THREADS   /* #if _POSIX_BARRIERS */
    /* pthread_barrier is not supported; emulate it. */

/**
 * Barrier object.
 */
PJ_DEF(pj_status_t) pj_barrier_create(pj_pool_t *pool, unsigned trip_count, pj_barrier_t **p_barrier) 
{
    pj_barrier_t *barrier;
    pj_status_t status;
    int rc;

    PJ_ASSERT_RETURN(pool && p_barrier, PJ_EINVAL);
    barrier = (pj_barrier_t*)pj_pool_zalloc(pool, sizeof(pj_barrier_t));
    if (barrier == NULL)
        return PJ_ENOMEM;

    rc = pthread_cond_init(&barrier->cond, NULL);
    if ((status = PJ_STATUS_FROM_OS(rc)) == PJ_SUCCESS) {
        status = init_mutex(&barrier->mutex, "barrier%p", PJ_MUTEX_SIMPLE);
        if (status != PJ_SUCCESS) {
            rc = pthread_cond_destroy(&barrier->cond);
            pj_assert(!rc);
        } else {
            barrier->count = 0;
            barrier->trip_count = trip_count;
            *p_barrier = barrier;
        }
    }
    return status;
}

/**
 * Wait on the barrier.
 */
PJ_DEF(pj_int32_t) pj_barrier_wait(pj_barrier_t *barrier, pj_uint32_t flags) 
{
    pj_bool_t is_last = PJ_FALSE;
    int status = 0;

    PJ_UNUSED_ARG(flags);

    pthread_mutex_lock(&barrier->mutex.mutex);
    if (++barrier->count >= barrier->trip_count) {
        barrier->count = 0;
        ++barrier->generation;
        status = pthread_cond_broadcast(&barrier->cond);
        is_last = PJ_TRUE;
    } else {
        unsigned gen = barrier->generation;
        /* Loop to guard against spurious wakeups and barrier reuse: return
         * only once this generation has been released by the last waiter,
         * instead of returning on any wakeup.
         */
        while (gen == barrier->generation && status == 0)
            status = pthread_cond_wait(&barrier->cond, &barrier->mutex.mutex);
    }
    pthread_mutex_unlock(&barrier->mutex.mutex);

    return !status ? is_last : PJ_STATUS_FROM_OS(status);
}

/**
 * Destroy the barrier.
 */
PJ_DEF(pj_status_t) pj_barrier_destroy(pj_barrier_t *barrier) 
{
    int status = pthread_cond_destroy(&barrier->cond);
    pj_assert(!status);
    PJ_UNUSED_ARG(status);
    return pj_mutex_destroy(&barrier->mutex);
}

#else   /* #if _POSIX_BARRIERS */
    /* No threads, so there is nobody to synchronise with. */

/* Handle handed out when there is nobody to synchronise with. */
#define DUMMY_BARRIER  ((pj_barrier_t*)1)

/**
 * Barrier object.
 */
PJ_DEF(pj_status_t) pj_barrier_create(pj_pool_t *pool, unsigned trip_count, pj_barrier_t **p_barrier) 
{
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(trip_count);
    *p_barrier = DUMMY_BARRIER;
    return PJ_SUCCESS;
}

/**
 * Wait on the barrier.
 */
PJ_DEF(pj_int32_t) pj_barrier_wait(pj_barrier_t *barrier, pj_uint32_t flags) 
{
    PJ_UNUSED_ARG(flags);
    pj_assert(barrier == DUMMY_BARRIER);
    return PJ_TRUE;
}

/**
 * Destroy the barrier.
 */
PJ_DEF(pj_status_t) pj_barrier_destroy(pj_barrier_t *barrier) 
{
    pj_assert(barrier == DUMMY_BARRIER);
    return PJ_SUCCESS;
}

#endif  /* _POSIX_BARRIERS */



///////////////////////////////////////////////////////////////////////////////
#if defined(PJ_TERM_HAS_COLOR) && PJ_TERM_HAS_COLOR != 0
/*
 * Terminal
 */

/**
 * Set terminal color.
 */
PJ_DEF(pj_status_t) pj_term_set_color(pj_color_t color)
{
    /* put bright prefix to ansi_color */
    char ansi_color[12] = "\033[01;3";

    if (color & PJ_TERM_COLOR_BRIGHT) {
        color ^= PJ_TERM_COLOR_BRIGHT;
    } else {
        pj_ansi_strxcpy(ansi_color, "\033[00;3", sizeof(ansi_color));
    }

    switch (color) {
    case 0:
        /* black color */
        pj_ansi_strxcat(ansi_color, "0m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_R:
        /* red color */
        pj_ansi_strxcat(ansi_color, "1m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_G:
        /* green color */
        pj_ansi_strxcat(ansi_color, "2m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_B:
        /* blue color */
        pj_ansi_strxcat(ansi_color, "4m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_R | PJ_TERM_COLOR_G:
        /* yellow color */
        pj_ansi_strxcat(ansi_color, "3m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_R | PJ_TERM_COLOR_B:
        /* magenta color */
        pj_ansi_strxcat(ansi_color, "5m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_G | PJ_TERM_COLOR_B:
        /* cyan color */
        pj_ansi_strxcat(ansi_color, "6m", sizeof(ansi_color));
        break;
    case PJ_TERM_COLOR_R | PJ_TERM_COLOR_G | PJ_TERM_COLOR_B:
        /* white color */
        pj_ansi_strxcat(ansi_color, "7m", sizeof(ansi_color));
        break;
    default:
        /* default console color */
        pj_ansi_strxcpy(ansi_color, "\033[00m", sizeof(ansi_color));
        break;
    }

    fputs(ansi_color, stdout);

    return PJ_SUCCESS;
}

/**
 * Get current terminal foreground color.
 */
PJ_DEF(pj_color_t) pj_term_get_color(void)
{
    return 0;
}

#endif  /* PJ_TERM_HAS_COLOR */

#if !defined(PJ_DARWINOS) || PJ_DARWINOS == 0
/*
 * pj_run_app()
 */
PJ_DEF(int) pj_run_app(pj_main_func_ptr main_func, int argc, char *argv[],
                       unsigned flags)
{
    PJ_UNUSED_ARG(flags);
    return (*main_func)(argc, argv);
}
#endif

/*
 * Set file descriptor close-on-exec flag
 */
PJ_DEF(pj_status_t) pj_set_cloexec_flag(int fd)
{
#if defined(FD_CLOEXEC)
    int flags = fcntl(fd, F_GETFD);
    if (fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) {
        return PJ_RETURN_OS_ERROR(pj_get_native_netos_error());
    }
#endif
    return PJ_SUCCESS;
}
