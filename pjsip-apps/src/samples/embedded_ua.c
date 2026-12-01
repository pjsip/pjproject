/*
 * Copyright (C) 2008-2026 Teluu Inc. (http://www.teluu.com)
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


/**
 * embedded_ua.c
 *
 * A SIP user agent built directly on pjsip and pjmedia, i.e. without
 * pjsua-lib, and without any console input, so that it can be ported to
 * constrained targets. Controllable via MESSAGE requests.
 * Everything is configured by compile time macros.
 *
 * Features:
 *
 *  Signaling
 *  - SIP user agent (RFC 3261), both making and receiving calls.
 *  - Optional registration, with refresh, retry and un-registration.
 *  - Digest authentication, answering 401/407 on REGISTER and INVITE.
 *  - Multiple concurrent calls (4 by default); any beyond get 486, as
 *    does a call while the heap is too low for it.
 *  - Incoming calls answered automatically, with 180 then 200.
 *  - Reliable provisional responses with PRACK (RFC 3262).
 *  - Mid-call offer/answer in re-INVITE and UPDATE (RFC 3311).
 *  - Call hold and resume; while held the UA stops sending.
 *  - Mid-call codec change between the registered codecs.
 *  - SIP MESSAGE (RFC 3428), answered statefully.
 *  - Advertises Allow/Supported, so method-filtering registrars keep it.
 *
 *  Media
 *  - RTP/RTCP (RFC 3550), with RTCP reports and quality statistics.
 *  - SDP offer/answer (RFC 3264), including RFC 3605 a=rtcp.
 *  - G.711 (PCMU and PCMA) or G.722 wideband.
 *  - RFC 4733 telephone-events (DTMF).
 *  - Adaptive jitter buffer.
 *  - Packet loss concealment.
 *  - Voice activity detection with silence suppression.
 *  - ptime negotiation, capping requests above one 20 ms frame.
 *  - RTP validation: sequence, SSRC, duplicate and out-of-order checks.
 *  - Media clock paced by ptime, catching up gradually after a delay.
 *  - Media on its own thread when available, unaffected by SIP work.
 *  - Audio loopback: the far end hears itself, with no sound device.
 *
 *  Security
 *  - Optional SIP over TLS 1.2/1.3.
 *  - Optional SDES-SRTP (RFC 4568), required on every call when enabled.
 *  - SRTP suites: AES-CM-128/256 with HMAC-SHA1-80/32.
 *  - With SRTP: offers without it get 488; keys renegotiated on re-INVITE.
 *  - With SRTP: media is authenticated and replay-protected.
 *
 *  NAT and network
 *  - rport (RFC 3581) for symmetric response routing.
 *  - Symmetric RTP: follows the peer's actual source address.
 *  - With TLS: incoming requests can reuse the registration connection.
 *  - With TLS: keep-alives hold the connection and NAT bindings open.
 *  - With TLS: re-registers over a new connection when the old one drops.
 *  - Transactions learn of transport failures instead of timing out.
 *
 *  Robustness
 *  - Calls without usable media are ended, not left connected.
 *  - A failed re-INVITE keeps the current media.
 *  - Graceful exit: BYE to every call and un-REGISTER, with a timeout.
 *
 *  Embedded
 *  - Single-threaded with no pthread dependency, or with a media thread.
 *  - No sound device, filesystem or console needed.
 *  - Works without a TCP stack, with SIP over UDP alone.
 *  - SIP/media stack needs no heap: pools over a pluggable allocator.
 *  - Low idle CPU: the SIP loop sleeps up to a second at a time.
 *  - Built on pjsip and pjmedia only, without pjsua-lib.
 *  - Portable ANSI C in a single source file.
 *
 *  Development
 *  - Controlled by SIP MESSAGE: "call <uri>", "mem" (pool usage, and the
 *    C heap on Zephyr with CONFIG_SYS_HEAP_RUNTIME_STATS; needs
 *    PJ_LOG_MAX_LEVEL >= 3) and "quit".
 *  - Full SIP message trace.
 *  - A startup failure exits with a code identifying the failing step.
 *  - Builds with GNU make, CMake and Visual Studio.
 *
 * Limitations, mostly deliberate for a test application:
 *  - The TLS server certificate is not verified.
 *  - With no certificate of its own, the TLS transport cannot take new
 *    inbound connections: incoming requests rely on the registrar reusing
 *    the registration connection; SIP Outbound (RFC 5626) isn't implemented.
 *  - MESSAGE commands are unauthenticated.
 *  - SDES keys show in full SIP logs, and cross the wire in clear text
 *    unless SIP runs over TLS.
 *  - The server address and credentials are compile-time constants.
 */

/* Include all headers. */
#include <pjsip.h>
#include <pjmedia.h>
#include <pjmedia-codec.h>
#include <pjsip_ua.h>
#include <pjlib-util.h>
#include <pjlib.h>

#include <stdlib.h>

#define THIS_FILE           "embedded_ua.c"

/* Values for CONFIG_EMBUA_SIP_TRANSPORT. */
#define SIP_UDP             1
#define SIP_TLS             2

/* Values for CONFIG_EMBUA_AUDIO_CODEC. */
#define CODEC_G711          1
#define CODEC_G722          2

/* The CONFIG_EMBUA_ settings below pick what gets built in. Each follows
 * what the libraries provide by default, and each can be set from the build,
 * e.g. -DCONFIG_EMBUA_USE_SRTP=0. On Zephyr they are the sample's Kconfig
 * options, which always define them, so the defaults here apply elsewhere.
 */
#if defined(EMBUA_AUDIO_CODEC) || defined(EMBUA_USE_SRTP) || \
    defined(EMBUA_SIP_TRANSPORT) || defined(EMBUA_USE_MEDIA_THREAD) || \
    defined(EMBUA_USE_REGISTRATION)
#  error The EMBUA_ settings are now CONFIG_EMBUA_, e.g. CONFIG_EMBUA_USE_SRTP
#endif

/* Audio codec: G.711 (PCMU and PCMA) or G.722. */
#ifndef CONFIG_EMBUA_AUDIO_CODEC
#  if PJMEDIA_HAS_G711_CODEC
#    define CONFIG_EMBUA_AUDIO_CODEC        CODEC_G711
#  elif PJMEDIA_HAS_G722_CODEC
#    define CONFIG_EMBUA_AUDIO_CODEC        CODEC_G722
#  else
#    define CONFIG_EMBUA_AUDIO_CODEC        0   /* none: see main() */
#  endif
#endif

#if CONFIG_EMBUA_AUDIO_CODEC==CODEC_G711 && !PJMEDIA_HAS_G711_CODEC
#  error CONFIG_EMBUA_AUDIO_CODEC is G.711 but PJMEDIA_HAS_G711_CODEC is disabled
#elif CONFIG_EMBUA_AUDIO_CODEC==CODEC_G722 && !PJMEDIA_HAS_G722_CODEC
#  error CONFIG_EMBUA_AUDIO_CODEC is G.722 but PJMEDIA_HAS_G722_CODEC is disabled
#elif CONFIG_EMBUA_AUDIO_CODEC!=CODEC_G711 && \
      CONFIG_EMBUA_AUDIO_CODEC!=CODEC_G722 && CONFIG_EMBUA_AUDIO_CODEC!=0
#  error CONFIG_EMBUA_AUDIO_CODEC must be CODEC_G711, CODEC_G722 or 0
#endif

/* Mandatory SDES-SRTP, or plain RTP when 0. */
#ifndef CONFIG_EMBUA_USE_SRTP
#  if PJMEDIA_HAS_SRTP && PJMEDIA_SRTP_HAS_SDES
#    define CONFIG_EMBUA_USE_SRTP           1
#  else
#    define CONFIG_EMBUA_USE_SRTP           0
#  endif
#endif

#if CONFIG_EMBUA_USE_SRTP && (!PJMEDIA_HAS_SRTP || !PJMEDIA_SRTP_HAS_SDES)
#  error CONFIG_EMBUA_USE_SRTP requires PJMEDIA_HAS_SRTP and PJMEDIA_SRTP_HAS_SDES
#endif

/* SIP transport, SIP_UDP or SIP_TLS. TLS runs over TCP, so it also needs
 * PJ_HAS_TCP.
 */
#ifndef CONFIG_EMBUA_SIP_TRANSPORT
#  if PJSIP_HAS_TLS_TRANSPORT && PJ_HAS_TCP
#    define CONFIG_EMBUA_SIP_TRANSPORT      SIP_TLS
#  else
#    define CONFIG_EMBUA_SIP_TRANSPORT      SIP_UDP
#  endif
#endif

#if CONFIG_EMBUA_SIP_TRANSPORT==SIP_TLS
#  if !PJSIP_HAS_TLS_TRANSPORT || !PJ_HAS_TCP
#    error SIP_TLS requires PJSIP_HAS_TLS_TRANSPORT and PJ_HAS_TCP
#  endif
#  define SIP_PORT                  55061
#  define SIP_TRANSPORT_PARAM       ";transport=tls"
#elif CONFIG_EMBUA_SIP_TRANSPORT==SIP_UDP
#  define SIP_PORT                  55060
#  define SIP_TRANSPORT_PARAM       ""
#else
#  error CONFIG_EMBUA_SIP_TRANSPORT must be SIP_UDP or SIP_TLS
#endif

/* Run the media from its own thread, which polls pjmedia's ioqueue, so that
 * neither incoming RTP nor the media clock waits for the main thread.
 */
#ifndef CONFIG_EMBUA_USE_MEDIA_THREAD
#  if PJ_HAS_THREADS
#    define CONFIG_EMBUA_USE_MEDIA_THREAD   1
#  else
#    define CONFIG_EMBUA_USE_MEDIA_THREAD   0
#  endif
#endif

#if CONFIG_EMBUA_USE_MEDIA_THREAD && !PJ_HAS_THREADS
#  error CONFIG_EMBUA_USE_MEDIA_THREAD requires PJ_HAS_THREADS
#endif

/* Register to CONFIG_EMBUA_SIP_SERVER_IP. With 0 the UA is reached at its
 * own address.
 */
#ifndef CONFIG_EMBUA_USE_REGISTRATION
#  define CONFIG_EMBUA_USE_REGISTRATION     1
#endif

/* Jitter buffer size in milliseconds, the most audio it holds. Its memory
 * comes out of each call's stream pool, which is why the Zephyr Kconfig
 * defaults to 200 ms; elsewhere -1 leaves it to pjmedia's default.
 */
#ifndef CONFIG_EMBUA_JB_SIZE
#  define CONFIG_EMBUA_JB_SIZE              (-1)
#endif

/* The free heap a new call needs, in bytes; with less, the call is refused
 * (see create_call()). Only where heap_free() can tell; 0 disables it.
 */
#ifndef CONFIG_EMBUA_CALL_MIN_MEM
#  define CONFIG_EMBUA_CALL_MIN_MEM         (64*1024)
#endif

/* Run-time log level. Each line goes out from the thread that logs it, so
 * 4 and above (every SIP message in full) stall the media on a slow console,
 * which is why the Zephyr Kconfig defaults to 3.
 */
#ifndef CONFIG_EMBUA_LOG_LEVEL
#  define CONFIG_EMBUA_LOG_LEVEL            5
#endif

/* The SIP server and the account, as quoted strings. */
#ifndef CONFIG_EMBUA_SIP_SERVER_IP
#  define CONFIG_EMBUA_SIP_SERVER_IP        "192.168.0.7"
#endif
#ifndef CONFIG_EMBUA_USERNAME
#  define CONFIG_EMBUA_USERNAME             "bob"
#endif
#ifndef CONFIG_EMBUA_PASSWORD
#  define CONFIG_EMBUA_PASSWORD             "secret"
#endif

#if CONFIG_EMBUA_AUDIO_CODEC

#define RTP_START_PORT      44000
#define MAX_CALLS           4

/* PCM loopback buffer size; worst case is G.722, 16 kHz mono 20 ms. */
#if CONFIG_EMBUA_AUDIO_CODEC==CODEC_G711
#  define MAX_FRAME_SAMPLES   160
#  define CODEC_CLOCK_RATE    8000
#else
#  define MAX_FRAME_SAMPLES   320
#  define CODEC_CLOCK_RATE    16000
#endif

/* One frame time, in milliseconds, for the configured codec. The clock is
 * paced per call from the negotiated ptime; this is only the fallback used
 * while no call has media.
 */
#define FRAME_PTIME_MSEC    (MAX_FRAME_SAMPLES * 1000 / CODEC_CLOCK_RATE)

/* Requested registration expiration, in seconds. */
#define SIP_REG_TIMEOUT     (5*60)

/* Delay before retrying a registration that failed or lost its connection. */
#define SIP_REG_RETRY_TIMEOUT   10

/* How long to wait, at most, for the BYE and un-REGISTER transactions to
 * complete before exiting anyway.
 */
#define SIP_SHUTDOWN_TIMEOUT    5

/* Place this many calls to ourselves at start-up, hang them up SELF_CALL_SECS
 * later and report the heap and how many of the legs ran media: a footprint
 * check that needs no peer, for -DEMBUA_SELF_CALLS=2. UDP builds only, and
 * each call takes two of the MAX_CALLS slots. Zephyr drops a datagram whose
 * two endpoints are identical, so the calls leave from a second port,
 * SIP_PORT + 1.
 */
#ifndef EMBUA_SELF_CALLS
#  define EMBUA_SELF_CALLS      0
#endif
#if EMBUA_SELF_CALLS
#  if CONFIG_EMBUA_SIP_TRANSPORT != SIP_UDP
#    error EMBUA_SELF_CALLS needs the UDP transport
#  endif
#  if EMBUA_SELF_CALLS * 2 > MAX_CALLS
#    error EMBUA_SELF_CALLS: each call takes two of the MAX_CALLS slots
#  endif
#  define SELF_CALL_SECS        5
#endif

/* Longest the main loop blocks; SIP timers wake it earlier anyway. */
#define MAX_POLL_MSEC       1000

/* Longest the media clock waits when no call has a frame due. With a media
 * thread, one frame: a transport added while it polls is only seen next poll.
 */
#if CONFIG_EMBUA_USE_MEDIA_THREAD
#  define MEDIA_IDLE_POLL_MSEC  FRAME_PTIME_MSEC
#else
#  define MEDIA_IDLE_POLL_MSEC  MAX_POLL_MSEC
#endif

/* Gap between overdue frames while the media clock catches up. */
#define MEDIA_CATCHUP_MSEC  2

#define SIP_SERVER_IP       CONFIG_EMBUA_SIP_SERVER_IP
#define SIP_REGISTRAR       "sip:" SIP_SERVER_IP SIP_TRANSPORT_PARAM
#define SIP_AOR             "sip:" AUTH_USERNAME "@" SIP_SERVER_IP
#define AUTH_USERNAME       CONFIG_EMBUA_USERNAME
#define AUTH_PASSWD         CONFIG_EMBUA_PASSWORD


static struct global_t {
    pj_bool_t             complete;
    pjsip_endpoint       *endpt;
    pj_caching_pool       cp;
    pjmedia_endpt        *med_endpt;
    pjmedia_event_mgr    *event_mgr;
    pj_pool_t            *pool;
    char                  contact_buf[80];
    pj_str_t              contact;   /* our Contact URI, built at init */
#if CONFIG_EMBUA_USE_REGISTRATION
    pjsip_regc           *regc;
    pj_time_val           reg_due;   /* next REGISTER, {0,0} if none due */
    pj_bool_t             unregistering; /* un-REGISTER is in flight  */
    pjsip_tp_state_callback prev_tp_state_cb; /* pjsip's own, chained */
#endif
#if CONFIG_EMBUA_USE_MEDIA_THREAD
    pj_thread_t          *media_thread;
    pj_mutex_t           *media_lock;  /* guards the media clock state */
    volatile pj_bool_t    media_quit;
#endif
#if EMBUA_SELF_CALLS
    pjsip_tpselector      self_sel;    /* the calls' own transport */
    pj_time_val           self_hangup; /* when to end them, {0,0} if done */
    pj_bool_t             self_done;   /* heap reported */
    unsigned              self_media;  /* legs whose media started */
#endif
} g;

/* Serialise the media clock against the SIP thread, which arms and tears
 * down streams from the INVITE callbacks. Only the med_port/med_stream pair
 * needs it: the ioqueue is polled outside the lock, so closing a transport
 * never waits for a thread that is blocked here.
 */
#if CONFIG_EMBUA_USE_MEDIA_THREAD
#  define MEDIA_LOCK()      do { if (g.media_lock) \
                                     pj_mutex_lock(g.media_lock); } while (0)
#  define MEDIA_UNLOCK()    do { if (g.media_lock) \
                                     pj_mutex_unlock(g.media_lock); } while (0)
#else
#  define MEDIA_LOCK()      do {} while (0)
#  define MEDIA_UNLOCK()    do {} while (0)
#endif

static struct call_t
{
    pj_pool_t               *pool;
    pjsip_inv_session       *inv;
    pjmedia_stream          *med_stream;

    /* Media clock, driven by media_poll(). med_port is the stream's port,
     * and is NULL exactly when the call has no media.
     */
    pjmedia_port            *med_port;
    unsigned                 samples_per_frame;
    pj_uint32_t              ts_per_frame; /* one ptime, in timestamp units */
    pj_timestamp             next_tick;    /* when the next frame is due   */

    pjmedia_transport_info  med_tpinfo;
    pjmedia_transport       *med_transport;
    pjmedia_sock_info       med_sock_info;

    pj_bool_t                end_pending;  /* media failed, end the call */
} g_calls[MAX_CALLS];

/* MESSAGE method (RFC 3428) */
static const pjsip_method message_method =
{
    PJSIP_OTHER_METHOD,
    { "MESSAGE", 7 }
};

static void call_on_media_update( pjsip_inv_session *inv, pj_status_t status);
static void call_on_state_changed( pjsip_inv_session *inv, pjsip_event *e);
static void call_on_forked(pjsip_inv_session *inv, pjsip_event *e);
static void call_on_rx_offer(pjsip_inv_session *inv,
                             const pjmedia_sdp_session *offer);
static pj_bool_t on_rx_request( pjsip_rx_data *rdata );
static void deinit_call(struct call_t *call);
static void clear_call(struct call_t *call);
static void hangup_call(struct call_t *call, int code);
#if CONFIG_EMBUA_USE_REGISTRATION
static void send_unregister(void);
#endif
static unsigned media_poll(void);
static unsigned active_calls(void);
#if EMBUA_SELF_CALLS
static pj_status_t make_call(const pj_str_t *dst_uri);
#endif
#if CONFIG_EMBUA_USE_MEDIA_THREAD
static int media_thread_proc(void *arg);
#endif


static pjsip_module mod_embedded_ua =
{
    NULL, NULL,                     /* prev, next.              */
    { "mod-embedded-ua", 15 },      /* Name.                    */
    -1,                             /* Id                       */
    PJSIP_MOD_PRIORITY_APPLICATION, /* Priority                 */
    NULL,                           /* load()                   */
    NULL,                           /* start()                  */
    NULL,                           /* stop()                   */
    NULL,                           /* unload()                 */
    &on_rx_request,                 /* on_rx_request()          */
    NULL,                           /* on_rx_response()         */
    NULL,                           /* on_tx_request.           */
    NULL,                           /* on_tx_response()         */
    NULL,                           /* on_tsx_state()           */
};


static pj_bool_t logging_on_rx_msg(pjsip_rx_data *rdata)
{
    PJ_LOG(4,(THIS_FILE, "RX %d bytes %s from %s %s:%d:\n"
                         "%.*s\n"
                         "--end msg--",
                         rdata->msg_info.len,
                         pjsip_rx_data_get_info(rdata),
                         rdata->tp_info.transport->type_name,
                         rdata->pkt_info.src_name,
                         rdata->pkt_info.src_port,
                         (int)rdata->msg_info.len,
                         rdata->msg_info.msg_buf));
    return PJ_FALSE;
}

static pj_status_t logging_on_tx_msg(pjsip_tx_data *tdata)
{
    PJ_LOG(4,(THIS_FILE, "TX %ld bytes %s to %s %s:%d:\n"
                         "%.*s\n"
                         "--end msg--",
                         (long)(tdata->buf.cur - tdata->buf.start),
                         pjsip_tx_data_get_info(tdata),
                         tdata->tp_info.transport->type_name,
                         tdata->tp_info.dst_name,
                         tdata->tp_info.dst_port,
                         (int)(tdata->buf.cur - tdata->buf.start),
                         tdata->buf.start));
    return PJ_SUCCESS;
}

/* The module instance. */
static pjsip_module msg_logger =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-msg-log", 13 },              /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TRANSPORT_LAYER-1,/* Priority            */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &logging_on_rx_msg,                 /* on_rx_request()      */
    &logging_on_rx_msg,                 /* on_rx_response()     */
    &logging_on_tx_msg,                 /* on_tx_request.       */
    &logging_on_tx_msg,                 /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */

};

#define CHKS(expr, ret)  if ((expr)!=PJ_SUCCESS) app_exit(ret);

static int app_perror( const char *sender, const char *title,
                       pj_status_t status)
{
    char errmsg[PJ_ERR_MSG_SIZE];

    pj_strerror(status, errmsg, sizeof(errmsg));

    PJ_LOG(3,(sender, "%s: %s [code=%d]", title, errmsg, status));
    return 1;
}

#ifdef __ZEPHYR__
#include <zephyr/sys/printk.h>
static void log_printk(int level, const char *data, int len)
{
    PJ_UNUSED_ARG(level);
    PJ_UNUSED_ARG(len);
    printk("%s", data);
}
#endif

/* The C heap the pools (and the libraries' own allocations) come from.
 * Zephyr's libc keeps statistics when CONFIG_SYS_HEAP_RUNTIME_STATS is set;
 * the getter is not declared in any header.
 */
#if defined(__ZEPHYR__) && defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
#include <zephyr/sys/mem_stats.h>
int malloc_runtime_stats_get(struct sys_memory_stats *stats);
#  if CONFIG_HEAP_MEM_POOL_SIZE > 0
/* The kernel heap, where pthread stacks come from in the threaded build. */
#  include <zephyr/kernel.h>
extern struct k_heap _system_heap;
#  endif
#endif /* __ZEPHYR__ */

/* Free bytes in the heap the pools come from, or -1 where the platform
 * cannot tell: the one function to port for the check in create_call().
 */
static long heap_free(void)
{
#if defined(__ZEPHYR__) && defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
    struct sys_memory_stats st;

    if (malloc_runtime_stats_get(&st) == 0)
        return (long)st.free_bytes;
#endif
    return -1;
}

static void dump_heap(void)
{
#if defined(__ZEPHYR__) && defined(CONFIG_SYS_HEAP_RUNTIME_STATS)
    struct sys_memory_stats st;

    if (malloc_runtime_stats_get(&st) == 0) {
        PJ_LOG(3,(THIS_FILE, "C heap: %u used, %u peak, %u free",
                  (unsigned)st.allocated_bytes,
                  (unsigned)st.max_allocated_bytes,
                  (unsigned)st.free_bytes));
    }
#  if CONFIG_HEAP_MEM_POOL_SIZE > 0
    if (sys_heap_runtime_stats_get(&_system_heap.heap, &st) == 0) {
        PJ_LOG(3,(THIS_FILE, "Kernel heap: %u used, %u peak, %u free",
                  (unsigned)st.allocated_bytes,
                  (unsigned)st.max_allocated_bytes,
                  (unsigned)st.free_bytes));
    }
#  endif
#endif  /* __ZEPHYR__ */
}

static void deinit(void)
{
    int i;

#if CONFIG_EMBUA_USE_MEDIA_THREAD
    /* Stop the media thread before anything it touches goes away. */
    if (g.media_thread) {
        g.media_quit = PJ_TRUE;
        pj_thread_join(g.media_thread);
        pj_thread_destroy(g.media_thread);
        g.media_thread = NULL;
    }
#endif

    for (i=0; i<MAX_CALLS; ++i)
        deinit_call(&g_calls[i]);

#if CONFIG_EMBUA_USE_MEDIA_THREAD
    if (g.media_lock) {
        pj_mutex_destroy(g.media_lock);
        g.media_lock = NULL;
    }
#endif

#if CONFIG_EMBUA_USE_REGISTRATION
    if (g.regc) {
        pjsip_regc_destroy(g.regc);
    }
#endif

    if (g.event_mgr) {
        pjmedia_event_mgr_destroy(g.event_mgr);
        g.event_mgr = NULL;
    }

#if CONFIG_EMBUA_AUDIO_CODEC==CODEC_G711
    pjmedia_codec_g711_deinit();
#else
    pjmedia_codec_g722_deinit();
#endif

    if (g.med_endpt) {
        pjmedia_endpt_destroy(g.med_endpt);
    }

    if (g.endpt) {
        pjsip_endpt_destroy(g.endpt);
    }

    if (g.pool) {
        pj_pool_release(g.pool);
    }

    pj_caching_pool_destroy(&g.cp);
    pj_bzero(&g, sizeof(g));
    pj_bzero(g_calls, sizeof(g_calls));

    pj_shutdown();
}

static void app_exit(int ret)
{
    PJ_LOG(1,(THIS_FILE, "Error: %d", ret));
    deinit();
    exit(ret);
}

/* Disconnect all active calls, drop the registration, and ask the main loop
 * to stop. The requests sent here are answered during the shutdown loop in
 * main(), which is what actually ends the application.
 */
static void app_quit(void)
{
    int i;

    PJ_LOG(3,(THIS_FILE, "Quitting.."));

    for (i=0; i<MAX_CALLS; ++i) {
        if (g_calls[i].inv)
            hangup_call(&g_calls[i], PJSIP_SC_DECLINE);
    }

#if CONFIG_EMBUA_USE_REGISTRATION
    /* Drop our binding, so that the registrar does not keep routing calls to
     * an endpoint that is gone until the registration expires.
     */
    send_unregister();
#endif

    g.complete = PJ_TRUE;
}

/* Digest credential, shared by the registration and the outgoing calls. */
static void init_cred(pjsip_cred_info *cred)
{
    pj_bzero(cred, sizeof(*cred));
    cred->realm = pj_str("*");
    cred->scheme = pj_str("digest");
    cred->username = pj_str(AUTH_USERNAME);
    cred->data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
    cred->data = pj_str(AUTH_PASSWD);
}

#if CONFIG_EMBUA_USE_REGISTRATION
/* Ask the main loop to send a REGISTER in \a delay seconds. */
static void schedule_register(unsigned delay)
{
    pj_gettimeofday(&g.reg_due);
    g.reg_due.sec += delay;
    PJ_LOG(3,(THIS_FILE, "REGISTER scheduled in %u second(s)", delay));
}

/* Send REGISTER now. Once it succeeds, pjsip_regc refreshes the registration
 * by itself, so this is only used for the first attempt and for retries.
 */
static void send_register(void)
{
    pjsip_tx_data *tdata;
    pj_status_t status;

    pj_bzero(&g.reg_due, sizeof(g.reg_due));

    status = pjsip_regc_register(g.regc, PJ_TRUE, &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_regc_send(g.regc, tdata);

    if (status != PJ_SUCCESS) {
        app_perror(THIS_FILE, "Unable to send REGISTER", status);
        schedule_register(SIP_REG_RETRY_TIMEOUT);
    }
}

/* Send un-REGISTER, i.e. a REGISTER with Expires:0, and cancel any pending
 * registration work. pjsip_regc_unregister() also cancels the refresh timer,
 * so no new REGISTER can follow this one.
 */
static void send_unregister(void)
{
    pjsip_tx_data *tdata;
    pj_status_t status;

    pj_bzero(&g.reg_due, sizeof(g.reg_due));

    if (g.regc == NULL)
        return;

    status = pjsip_regc_unregister(g.regc, &tdata);
    if (status == PJ_SUCCESS) {
        /* Set before sending: pjsip_regc_send() may invoke regc_cb() from
         * within the call, e.g. when the request cannot be sent at all.
         */
        g.unregistering = PJ_TRUE;
        status = pjsip_regc_send(g.regc, tdata);
    }

    if (status != PJ_SUCCESS) {
        /* pjsip_regc_send() does not guarantee a callback when it fails, so
         * clear the flag here rather than waiting for one.
         */
        g.unregistering = PJ_FALSE;
        app_perror(THIS_FILE, "Unable to send un-REGISTER", status);
    } else {
        PJ_LOG(3,(THIS_FILE, "Unregistering.."));
    }
}

static void regc_cb(struct pjsip_regc_cbparam *param)
{
    /* Final response to the un-REGISTER sent by app_quit(). Whether or not
     * the registrar accepted it, this is as far as we can get, so release
     * the shutdown loop instead of scheduling a retry.
     */
    if (g.unregistering) {
        PJ_LOG(3,(THIS_FILE, "Un-REGISTER status: %d", param->code));
        g.unregistering = PJ_FALSE;
        return;
    }

    /* On success pjsip_regc schedules the refresh itself. On failure it does
     * not, so come back later rather than staying unregistered forever.
     */
    if (param->code/100 == 2) {
        PJ_LOG(3,(THIS_FILE, "REGISTER status: %d, expires in %u second(s)",
                  param->code, param->expiration));
    } else {
        PJ_LOG(3,(THIS_FILE, "REGISTER status: %d", param->code));
        schedule_register(SIP_REG_RETRY_TIMEOUT);
    }
}

/* Global transport state notification.
 *
 * pjsip_regc holds a reference to the transport that carries the
 * registration, which is what keeps a TCP/TLS connection from being closed
 * by PJSIP_TRANSPORT_IDLE_TIME between two REGISTERs. When the connection is
 * closed from the network side that reference must be released, and we need
 * a new registration to establish a new connection.
 */
static void on_tp_state_changed(pjsip_transport *tp,
                                pjsip_transport_state state,
                                const pjsip_transport_state_info *info)
{
    pjsip_regc_info reg_info;

    /* The transport manager's own callback notifies the transactions using
     * this transport, so it must keep seeing every event.
     */
    if (g.prev_tp_state_cb)
        (*g.prev_tp_state_cb)(tp, state, info);

    /* Shutting down: the registration is being dropped on purpose, and a
     * transport going away now must not schedule a new REGISTER.
     */
    if (g.complete || g.unregistering)
        return;

    if (state != PJSIP_TP_STATE_DISCONNECTED &&
        state != PJSIP_TP_STATE_SHUTDOWN)
    {
        return;
    }

    if (g.regc == NULL)
        return;

    if (pjsip_regc_get_info(g.regc, &reg_info) != PJ_SUCCESS ||
        reg_info.transport != tp)
    {
        return;
    }

    PJ_LOG(3,(THIS_FILE, "Registration transport %s is down", tp->obj_name));

    /* Release first: pjsip_transport_shutdown() below notifies this callback
     * again, and by then the registration no longer refers to this transport.
     */
    pjsip_regc_release_transport(g.regc);

    /* Make sure the transport manager will not hand this transport out
     * again, so that the next REGISTER opens a new connection.
     */
    pjsip_transport_shutdown(tp);

    /* This callback can run with the transport manager locked, so only
     * schedule the REGISTER here and let the main loop send it.
     */
    schedule_register(SIP_REG_RETRY_TIMEOUT);
}
#endif  /* CONFIG_EMBUA_USE_REGISTRATION */

/* Build our Contact URI into g.contact, once: the address is fixed for the
 * life of the process.
 */
static pj_status_t create_contact(void)
{
    pj_sockaddr hostaddr;
    char hostip[PJ_INET_ADDRSTRLEN];
    pj_status_t status;

    if ((status=pj_gethostip(PJ_AF_INET, &hostaddr)) != PJ_SUCCESS)
        return status;

    pj_sockaddr_print(&hostaddr, hostip, sizeof(hostip), 2);
    pj_ansi_snprintf(g.contact_buf, sizeof(g.contact_buf),
                     "<sip:%s@%s:%d%s>", AUTH_USERNAME, hostip, SIP_PORT,
                     SIP_TRANSPORT_PARAM);
    g.contact = pj_str(g.contact_buf);
    return PJ_SUCCESS;
}

static void init(void)
{
    pj_sockaddr addr;
    pjsip_inv_callback inv_cb;
#if CONFIG_EMBUA_SIP_TRANSPORT==SIP_TLS
    pjsip_tls_setting tls_setting;
#endif

#ifdef __ZEPHYR__
    pj_log_set_log_func(log_printk);
#endif

    /* Nothing to clean up yet, and deinit() needs the caching pool. */
    if (pj_init() != PJ_SUCCESS)
        exit(10);
    pj_caching_pool_init(&g.cp, &pj_pool_factory_default_policy, 0);

    pj_log_set_level(CONFIG_EMBUA_LOG_LEVEL);
    CHKS(pjlib_util_init(), 20);

    g.pool = pj_pool_create(&g.cp.factory, "app%p", 1000, 1000, NULL);

    /* Create global endpoint: */
    {
        const pj_str_t *hostname;
        const char *endpt_name;

        hostname = pj_gethostname();
        endpt_name = hostname->ptr;

        CHKS( pjsip_endpt_create(&g.cp.factory, endpt_name,  &g.endpt), 30);
    }

#if CONFIG_EMBUA_USE_REGISTRATION
    g.prev_tp_state_cb =
        pjsip_tpmgr_get_state_cb(pjsip_endpt_get_tpmgr(g.endpt));
    CHKS( pjsip_tpmgr_set_state_cb(pjsip_endpt_get_tpmgr(g.endpt),
                                   &on_tp_state_changed), 35);
#endif

    pj_sockaddr_init(PJ_AF_INET, &addr, NULL, (pj_uint16_t)SIP_PORT);
#if CONFIG_EMBUA_SIP_TRANSPORT==SIP_TLS
    pjsip_tls_setting_default(&tls_setting);
    CHKS( pjsip_tls_transport_start2(g.endpt, &tls_setting, &addr, NULL, 1,
                                     NULL), 50);
#else
    CHKS( pjsip_udp_transport_start( g.endpt, &addr.ipv4, NULL, 1, NULL), 40);
#endif

    CHKS( pjsip_tsx_layer_init_module(g.endpt), 60 );
    CHKS( pjsip_ua_init_module( g.endpt, NULL ), 70 );

    /* Init invite session module. */
    pj_bzero(&inv_cb, sizeof(inv_cb));
    inv_cb.on_state_changed = &call_on_state_changed;
    inv_cb.on_new_session = &call_on_forked;
    inv_cb.on_media_update = &call_on_media_update;
    inv_cb.on_rx_offer = &call_on_rx_offer;
    CHKS( pjsip_inv_usage_init(g.endpt, &inv_cb), 80 );

    /* pjsip_inv_create_uac() attaches a 100rel handler unconditionally. */
    CHKS( pjsip_100rel_init_module(g.endpt), 85 );

    CHKS( pjsip_endpt_register_module( g.endpt, &mod_embedded_ua), 90 );
    CHKS( pjsip_endpt_register_module( g.endpt, &msg_logger), 100 );

    /* We accept MESSAGE, so advertise it in Allow. A registrar that filters
     * contacts by method (e.g. Kamailio's registrar with method_filtering=1)
     * drops our binding when routing an inbound MESSAGE otherwise.
     */
    CHKS( pjsip_endpt_add_capability( g.endpt, &mod_embedded_ua, PJSIP_H_ALLOW,
                                      NULL, 1, &message_method.name), 105 );

#if CONFIG_EMBUA_USE_MEDIA_THREAD
    /* Give pjmedia its own ioqueue and no worker thread of its own: the
     * media thread created below polls that ioqueue itself, so incoming RTP
     * and the media clock are serviced by the same thread and neither has
     * to wait for the SIP thread.
     */
    CHKS( pjmedia_endpt_create(&g.cp.factory, NULL, 0, &g.med_endpt), 110);
#else
    /* No media worker thread: the media transports are polled by the SIP
     * endpoint's ioqueue, from pjsip_endpt_handle_events() in main().
     */
    CHKS( pjmedia_endpt_create(&g.cp.factory,
                               pjsip_endpt_get_ioqueue(g.endpt),
                               0, &g.med_endpt), 110);
#endif

#if CONFIG_EMBUA_AUDIO_CODEC==CODEC_G711
    CHKS( pjmedia_codec_g711_init(g.med_endpt), 130);
#else
    CHKS( pjmedia_codec_g722_init(g.med_endpt), 140);
#endif

    /* Likewise no event worker thread: the stream's RTCP feedback events,
     * which it posts, are then delivered from the thread that publishes
     * them (see PJMEDIA_EVENT_MGR_NO_THREAD).
     */
    CHKS( pjmedia_event_mgr_create(g.pool, PJMEDIA_EVENT_MGR_NO_THREAD,
                                   &g.event_mgr), 150);

#if CONFIG_EMBUA_USE_MEDIA_THREAD
    /* Start the media before registering: the first REGISTER can block the
     * main thread in a name lookup or a TLS handshake.
     */
    CHKS( pj_mutex_create_recursive(g.pool, "media", &g.media_lock), 160);
    CHKS( pj_thread_create(g.pool, "media", &media_thread_proc, NULL,
                           0, 0, &g.media_thread), 170);
#endif

    CHKS( create_contact(), 190);

#if CONFIG_EMBUA_USE_REGISTRATION
    {
        pj_str_t registrar_uri = pj_str(SIP_REGISTRAR);
        pj_str_t aor = pj_str(SIP_AOR);
        pjsip_cred_info cred;

        CHKS( pjsip_regc_create(g.endpt, NULL, &regc_cb, &g.regc), 200);
        CHKS( pjsip_regc_init(g.regc, &registrar_uri, &aor, &aor, 1,
                              &g.contact, SIP_REG_TIMEOUT), 220);

        init_cred(&cred);
        CHKS( pjsip_regc_set_credentials(g.regc, 1, &cred), 230);

        send_register();
    }
#endif

#if EMBUA_SELF_CALLS
    {
        pjsip_transport *tp;
        pj_str_t uri;
        int i;

        pj_sockaddr_init(PJ_AF_INET, &addr, NULL, (pj_uint16_t)(SIP_PORT+1));
        CHKS( pjsip_udp_transport_start(g.endpt, &addr.ipv4, NULL, 1, &tp),
              45);
        g.self_sel.type = PJSIP_TPSELECTOR_TRANSPORT;
        g.self_sel.u.transport = tp;

        /* Our Contact, without its angle brackets */
        uri.ptr = g.contact_buf + 1;
        uri.slen = g.contact.slen - 2;
        for (i=0; i<EMBUA_SELF_CALLS; ++i)
            make_call(&uri);

        pj_gettimeofday(&g.self_hangup);
        g.self_hangup.sec += SELF_CALL_SECS;
    }
#endif
}



/* End the calls whose media could not be set up. call_on_media_update()
 * only marks them, because it can run inside on_rx_request() while the
 * INVITE is still being answered, and ending the session there would pull
 * the call out from under it.
 */
static void end_failed_calls(void)
{
    unsigned i;

    for (i=0; i<MAX_CALLS; ++i) {
        struct call_t *call = &g_calls[i];

        if (!call->end_pending || call->inv == NULL)
            continue;

        call->end_pending = PJ_FALSE;
        PJ_LOG(3,(THIS_FILE, "Call %d has no media, ending it", (int)i));
        hangup_call(call, PJSIP_SC_NOT_ACCEPTABLE_HERE);
    }
}

/* Number of call slots in use. */
static unsigned active_calls(void)
{
    unsigned i, n = 0;

    for (i=0; i<MAX_CALLS; ++i) {
        if (g_calls[i].pool != NULL)
            ++n;
    }
    return n;
}

/* Has everything app_quit() started finished? A call slot is freed by
 * deinit_call() when its INVITE session reaches DISCONNECTED, i.e. once the
 * BYE (or CANCEL) transaction is over.
 */
static pj_bool_t shutdown_complete(void)
{
#if CONFIG_EMBUA_USE_REGISTRATION
    if (g.unregistering)
        return PJ_FALSE;
#endif
    return active_calls() == 0;
}

int main(void)
{
    pj_time_val deadline;

    init();

    /* Loop until the application is asked to quit */
    for (;!g.complete;) {
        pj_time_val timeout;

        timeout.sec = 0;
#if CONFIG_EMBUA_USE_MEDIA_THREAD
        /* The media thread paces itself; nothing here needs a short block. */
        timeout.msec = MAX_POLL_MSEC;
#else
        /* Media first: it decides how long we may block below. */
        timeout.msec = media_poll();
#endif
        /* handle_events() passes it on to the ioqueue as it is */
        pj_time_val_normalize(&timeout);

        pjsip_endpt_handle_events(g.endpt, &timeout);

        end_failed_calls();

#if CONFIG_EMBUA_USE_REGISTRATION
        /* Send a REGISTER if one is due. Doing it here rather than from a
         * callback keeps it out of the transport manager's lock.
         */
        if (g.reg_due.sec) {
            pj_time_val now;

            pj_gettimeofday(&now);
            if (PJ_TIME_VAL_GTE(now, g.reg_due))
                send_register();
        }
#endif

#if EMBUA_SELF_CALLS
        if (g.self_hangup.sec) {
            pj_time_val now;
            int i;

            pj_gettimeofday(&now);
            if (PJ_TIME_VAL_GTE(now, g.self_hangup)) {
                pj_bzero(&g.self_hangup, sizeof(g.self_hangup));
                for (i=0; i<MAX_CALLS; ++i) {
                    if (g_calls[i].inv && g_calls[i].inv->role == PJSIP_ROLE_UAC)
                        hangup_call(&g_calls[i], PJSIP_SC_DECLINE);
                }
            }
        } else if (!g.self_done && active_calls() == 0) {
            g.self_done = PJ_TRUE;
            dump_heap();
            PJ_LOG(3,(THIS_FILE, "Self calls done: media ran on %u of %u "
                      "legs", g.self_media, 2 * EMBUA_SELF_CALLS));
        }
#endif
    }

    /* Let the BYE and un-REGISTER transactions complete, but do not hang
     * here if the peers or the registrar never answer.
     */
    pj_gettimeofday(&deadline);
    deadline.sec += SIP_SHUTDOWN_TIMEOUT;
    for (;;) {
        pj_time_val now, timeout;

        if (shutdown_complete())
            break;

        timeout.sec = 0;
#if CONFIG_EMBUA_USE_MEDIA_THREAD
        timeout.msec = MAX_POLL_MSEC;
#else
        timeout.msec = media_poll();
#endif
        pj_time_val_normalize(&timeout);

        pjsip_endpt_handle_events(g.endpt, &timeout);
        pj_gettimeofday(&now);
        if (PJ_TIME_VAL_GTE(now, deadline)) {
            PJ_LOG(3,(THIS_FILE, "Timed out waiting for shutdown to "
                                 "complete"));
            break;
        }
    }

    deinit();
    return 0;
}

/* Stop the media clock and destroy the audio stream, keeping the media
 * transport so that it can be reused, e.g. by a re-INVITE.
 */
static void stop_media(struct call_t *call)
{
    MEDIA_LOCK();

    /* Clear first: media_poll() skips the call as soon as this is NULL, and
     * the port belongs to the stream destroyed just below.
     */
    call->med_port = NULL;

    if (call->med_stream) {
        pjmedia_stream_destroy(call->med_stream);
        call->med_stream = NULL;
    }

    MEDIA_UNLOCK();
}

/* Release everything owned by the call and free its slot. */
static void deinit_call(struct call_t *call)
{
    if (call->pool == NULL)
        return;

    stop_media(call);

    if (call->med_transport) {
        pjmedia_transport_media_stop(call->med_transport);
        pjmedia_transport_close(call->med_transport);
        call->med_transport = NULL;
    }

    if (call->inv) {
        call->inv->mod_data[mod_embedded_ua.id] = NULL;
        call->inv = NULL;
    }

    pj_pool_release(call->pool);
    call->pool = NULL;
}

/* Abandon a call whose INVITE session could not be set up, without
 * notification. Detach it first: terminating destroys the dialog, and the
 * session with it, when nothing else holds them.
 */
static void clear_call(struct call_t *call)
{
    pjsip_inv_session *inv = call->inv;

    if (inv) {
        inv->mod_data[mod_embedded_ua.id] = NULL;
        call->inv = NULL;
        pjsip_inv_terminate(inv, PJSIP_SC_INTERNAL_SERVER_ERROR, PJ_FALSE);
    }
    deinit_call(call);
}

/* End a call: code is the final response to an incoming call not yet
 * answered; any other call is cancelled or sent a BYE.
 */
static void hangup_call(struct call_t *call, int code)
{
    pjsip_tx_data *tdata;

    if (pjsip_inv_end_session(call->inv, code, NULL, &tdata) == PJ_SUCCESS &&
        tdata)
    {
        pjsip_inv_send_msg(call->inv, tdata);
    }
}

/* Set up a call, for both the UAC and the UAS side: take a free call slot,
 * create the media transport, and build our local SDP. rem_sdp is the offer
 * we are answering, or NULL when the local SDP is an offer.
 */
static pj_status_t create_call(const pjmedia_sdp_session *rem_sdp,
                               struct call_t **p_call,
                               pjmedia_sdp_session **p_sdp)
{
    struct call_t *call = NULL;
#if CONFIG_EMBUA_USE_SRTP
    pjmedia_srtp_setting srtp_opt;
#endif
    pjmedia_transport *udp_tp;
    pjmedia_sdp_session *sdp;
    long avail;
    int i;
    pj_status_t status;

    for (i=0; i<MAX_CALLS; ++i) {
        if (g_calls[i].pool == NULL) {
            call = &g_calls[i];
            break;
        }
    }
    if (call == NULL)
        return PJ_ETOOMANY;

    /* Refuse the call now if the heap is too low for it: a pool that
     * cannot grow while the call is set up throws an exception that
     * nothing on that path handles.
     */
    avail = heap_free();
    if (avail >= 0 && avail < CONFIG_EMBUA_CALL_MIN_MEM) {
        PJ_LOG(3,(THIS_FILE, "Call refused: %ld bytes of heap free, a call "
                  "needs %d", avail, (int)CONFIG_EMBUA_CALL_MIN_MEM));
        return PJ_ENOMEM;
    }

    pj_bzero(call, sizeof(*call));
    call->pool = pj_pool_create(&g.cp.factory, "call%p", 512, 512, NULL);
    if (call->pool == NULL)
        return PJ_ENOMEM;

    /* One RTP/RTCP port pair per call slot. */
    status = pjmedia_transport_udp_create(g.med_endpt, NULL,
                                          RTP_START_PORT + i*2, 0, &udp_tp);
    if (status != PJ_SUCCESS)
        goto on_error;

#if CONFIG_EMBUA_USE_SRTP
    /* Wrap it in SDES-SRTP. The SRTP transport takes ownership of the UDP
     * transport, so closing the former closes both.
     */
    pjmedia_srtp_setting_default(&srtp_opt);
    srtp_opt.close_member_tp = PJ_TRUE;
    srtp_opt.use = PJMEDIA_SRTP_MANDATORY;
    srtp_opt.keying_count = 1;
    srtp_opt.keying[0] = PJMEDIA_SRTP_KEYING_SDES;

    status = pjmedia_transport_srtp_create(g.med_endpt, udp_tp, &srtp_opt,
                                           &call->med_transport);
    if (status != PJ_SUCCESS) {
        pjmedia_transport_close(udp_tp);
        goto on_error;
    }
#else
    /* Plain RTP/AVP. */
    call->med_transport = udp_tp;
#endif

    pjmedia_transport_info_init(&call->med_tpinfo);
    pjmedia_transport_get_info(call->med_transport, &call->med_tpinfo);
    pj_memcpy(&call->med_sock_info, &call->med_tpinfo.sock_info,
              sizeof(pjmedia_sock_info));

    status = pjmedia_endpt_create_sdp(g.med_endpt, call->pool, 1,
                                      &call->med_sock_info, &sdp);
    if (status != PJ_SUCCESS)
        goto on_error;

    /* Let the transport put its a=crypto (and RTP/SAVP) into our SDP. */
    status = pjmedia_transport_media_create(call->med_transport, call->pool,
                                            0, rem_sdp, 0);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = pjmedia_transport_encode_sdp(call->med_transport, call->pool,
                                          sdp, rem_sdp, 0);
    if (status != PJ_SUCCESS)
        goto on_error;

    *p_call = call;
    *p_sdp = sdp;
    return PJ_SUCCESS;

on_error:
    deinit_call(call);
    return status;
}

/* Callback when INVITE session state has changed. */
static void call_on_state_changed( pjsip_inv_session *inv,
                                   pjsip_event *e)
{
    struct call_t *call = (struct call_t*)inv->mod_data[mod_embedded_ua.id];
    PJ_UNUSED_ARG(e);

    if (call == NULL)
        return;

    if (inv->state == PJSIP_INV_STATE_DISCONNECTED) {
        PJ_LOG(3,(THIS_FILE, "Call %d DISCONNECTED [reason=%d (%s)]",
                  (int)(call - g_calls), inv->cause,
                  pjsip_get_status_text(inv->cause)->ptr));
        deinit_call(call);
    } else {
        PJ_LOG(3,(THIS_FILE, "Call state changed to %s",
                  pjsip_inv_state_name(inv->state)));
    }
}

/* This callback is called when dialog has forked. */
static void call_on_forked(pjsip_inv_session *inv, pjsip_event *e)
{
    /* To be done... */
    PJ_UNUSED_ARG(inv);
    PJ_UNUSED_ARG(e);
}

/* Answer a new offer on an established call, e.g. hold or a session
 * refresh. The stream itself is rebuilt in call_on_media_update() once the
 * negotiation completes.
 */
static void call_on_rx_offer(pjsip_inv_session *inv,
                             const pjmedia_sdp_session *offer)
{
    struct call_t *call = (struct call_t*)inv->mod_data[mod_embedded_ua.id];
    pjmedia_sdp_session *answer;
    pj_status_t status;

    if (call == NULL)
        return;

    status = pjmedia_endpt_create_sdp(g.med_endpt, inv->pool_prov, 1,
                                      &call->med_sock_info, &answer);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_create(call->med_transport,
                                                inv->pool_prov, 0, offer, 0);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(call->med_transport,
                                              inv->pool_prov, answer, offer,
                                              0);
    if (status == PJ_SUCCESS)
        status = pjsip_inv_set_sdp_answer(inv, answer);

    if (status != PJ_SUCCESS)
        app_perror(THIS_FILE, "Unable to answer the new offer", status);
}

/* Place an outgoing call to the given URI. */
static pj_status_t make_call(const pj_str_t *dst_uri)
{
    struct call_t *call = NULL;
    pjsip_dialog *dlg = NULL;
    pjmedia_sdp_session *local_sdp;
    pjsip_tx_data *tdata;
    pj_str_t local_uri = pj_str(SIP_AOR);
    pjsip_cred_info cred;
    pj_status_t status;

    status = create_call(NULL, &call, &local_sdp);
    if (status != PJ_SUCCESS) {
        app_perror(THIS_FILE, "Unable to create call", status);
        return status;
    }

    status = pjsip_dlg_create_uac(pjsip_ua_instance(), &local_uri,
                                  &g.contact, dst_uri, NULL, &dlg);
    if (status != PJ_SUCCESS)
        goto on_error;

    /* The PBX will normally challenge our INVITE. */
    init_cred(&cred);
    status = pjsip_auth_clt_set_credentials(&dlg->auth_sess, 1, &cred);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = pjsip_inv_create_uac(dlg, local_sdp, PJSIP_INV_SUPPORT_100REL,
                                  &call->inv);
    if (status != PJ_SUCCESS)
        goto on_error;

#if EMBUA_SELF_CALLS
    /* Only now: a dialog without a session is destroyed when unlocked */
    pjsip_dlg_set_transport(dlg, &g.self_sel);
#endif

    /* The INVITE session owns the dialog now, and may destroy it before a
     * failed pjsip_inv_send_msg() returns.
     */
    dlg = NULL;

    call->inv->mod_data[mod_embedded_ua.id] = call;

    status = pjsip_inv_invite(call->inv, &tdata);
    if (status != PJ_SUCCESS)
        goto on_error;

    status = pjsip_inv_send_msg(call->inv, tdata);
    if (status != PJ_SUCCESS)
        goto on_error;

    PJ_LOG(3,(THIS_FILE, "Calling %.*s", (int)dst_uri->slen, dst_uri->ptr));
    return PJ_SUCCESS;

on_error:
    app_perror(THIS_FILE, "Unable to make call", status);
    if (!call->inv && dlg)
        pjsip_dlg_terminate(dlg);
    clear_call(call);
    return status;
}

/* Handle an incoming MESSAGE. The commands understood are "call <uri>",
 * e.g. "call sip:alice@192.168.0.2", which places an outgoing call, "mem",
 * which dumps memory usage, and "quit", which shuts the application down.
 */
static void handle_message(pjsip_rx_data *rdata)
{
    static const pj_str_t CMD_CALL = { "call", 4 };
    static const pj_str_t CMD_QUIT = { "quit", 4 };
    static const pj_str_t CMD_MEM  = { "mem", 3 };
    pjsip_msg_body *body = rdata->msg_info.msg->body;
    char uri_buf[PJSIP_MAX_URL_SIZE];
    pj_str_t text, uri;

    /* Accept the MESSAGE regardless of what it contains. This must be
     * stateful: the transaction then absorbs any retransmission, which
     * would otherwise be processed again and place a second call. Without
     * a transaction nothing would absorb it, so do not act on it either.
     */
    if (pjsip_endpt_respond(g.endpt, NULL, rdata, PJSIP_SC_OK, NULL,
                            NULL, NULL, NULL) != PJ_SUCCESS)
    {
        return;
    }

    if (body == NULL || body->len == 0)
        return;

    text.ptr = (char*)body->data;
    text.slen = body->len;
    pj_strtrim(&text);

    /* "quit": shut the application down. */
    if (pj_stricmp(&text, &CMD_QUIT) == 0) {
        app_quit();
        return;
    }

    /* "mem": dump the caching pool, i.e. every live pool with its used size
     * and capacity, and the C heap where known. Needs PJ_LOG_MAX_LEVEL >= 3,
     * since cpool_dump_status() compiles to nothing below that.
     */
    if (pj_stricmp(&text, &CMD_MEM) == 0) {
        pj_pool_factory_dump(&g.cp.factory, PJ_TRUE);
        dump_heap();
        return;
    }

    /* "call <uri>": place an outgoing call to <uri>. */
    if (text.slen <= CMD_CALL.slen ||
        pj_strnicmp(&text, &CMD_CALL, CMD_CALL.slen) != 0 ||
        !pj_isspace(text.ptr[CMD_CALL.slen]))
    {
        PJ_LOG(3,(THIS_FILE, "Ignoring MESSAGE body '%.*s'",
                  (int)text.slen, text.ptr));
        return;
    }

    uri.ptr = text.ptr + CMD_CALL.slen;
    uri.slen = text.slen - CMD_CALL.slen;
    pj_strtrim(&uri);

    if (uri.slen == 0 || uri.slen >= (pj_ssize_t)sizeof(uri_buf)) {
        PJ_LOG(3,(THIS_FILE, "Ignoring MESSAGE: bad call URI"));
        return;
    }

    pj_memcpy(uri_buf, uri.ptr, uri.slen);
    uri_buf[uri.slen] = '\0';

    uri = pj_str(uri_buf);
    make_call(&uri);
}

/*
 * Callback when incoming requests outside any transactions and any
 * dialogs are received. We're interested in incoming INVITE, which we
 * answer, and in incoming MESSAGE, which may ask us to place a call.
 * Any other request is rejected with 400 response.
 */
static pj_bool_t on_rx_request( pjsip_rx_data *rdata )
{
#define RESPOND_ERR(sc) {status_code = sc; goto on_error; }
    struct call_t *call = NULL;
    pjsip_status_code status_code;
    pjsip_dialog *dlg = NULL;
    pjmedia_sdp_session *local_sdp;
    const pjmedia_sdp_session *rem_sdp;
    pjsip_tx_data *tdata = NULL;
    unsigned options = PJSIP_INV_SUPPORT_100REL;
    pj_status_t status;

    if (pjsip_method_cmp(&rdata->msg_info.msg->line.req.method,
                         &message_method) == 0)
    {
        handle_message(rdata);
        return PJ_TRUE;
    }

    /* Respond (statelessly) any non-INVITE requests with 400 */
    if (rdata->msg_info.msg->line.req.method.id != PJSIP_INVITE_METHOD) {
        if (rdata->msg_info.msg->line.req.method.id != PJSIP_ACK_METHOD)
            RESPOND_ERR(PJSIP_SC_BAD_REQUEST);
        return PJ_TRUE;
    }

    /* The remote offer, or NULL if this INVITE carries no SDP. */
    rem_sdp = pjsip_rdata_get_sdp_info(rdata)->sdp;

    status = create_call(rem_sdp, &call, &local_sdp);
    if (status == PJ_ETOOMANY || status == PJ_ENOMEM) {
        RESPOND_ERR(PJSIP_SC_BUSY_HERE);
    } else if (status != PJ_SUCCESS) {
        /* Typically the offer is not SRTP capable. */
        app_perror(THIS_FILE, "Unable to accept call", status);
        RESPOND_ERR(PJSIP_SC_NOT_ACCEPTABLE_HERE);
    }

    status = pjsip_inv_verify_request(rdata, &options, local_sdp, NULL,
                                      g.endpt, &tdata);
    if (status != PJ_SUCCESS) {
        deinit_call(call);
        /* The response is only there for a SIP-level rejection. */
        if (tdata) {
            pjsip_endpt_send_response2(g.endpt, rdata, tdata, NULL, NULL);
        } else {
            pjsip_endpt_respond_stateless(g.endpt, rdata,
                                          PJSIP_SC_INTERNAL_SERVER_ERROR,
                                          NULL, NULL, NULL);
        }
        return PJ_TRUE;
    }

    status = pjsip_dlg_create_uas_and_inc_lock( pjsip_ua_instance(), rdata,
                                                &g.contact, &dlg);
    if (status != PJ_SUCCESS)
        RESPOND_ERR(PJSIP_SC_INTERNAL_SERVER_ERROR);

    status = pjsip_inv_create_uas( dlg, rdata, local_sdp, options,
                                   &call->inv);
    if (status != PJ_SUCCESS)
        RESPOND_ERR(PJSIP_SC_INTERNAL_SERVER_ERROR);

    call->inv->mod_data[mod_embedded_ua.id] = call;

    /* Invite session has been created, decrement & release dialog lock. */
    pjsip_dlg_dec_lock(dlg);
    dlg = NULL;

    status = pjsip_inv_initial_answer(call->inv, rdata, PJSIP_SC_RINGING,
                                      NULL, NULL, &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_inv_send_msg(call->inv, tdata);

    if (status == PJ_SUCCESS)
        status = pjsip_inv_answer( call->inv, PJSIP_SC_OK, NULL,
                                   NULL, &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_inv_send_msg(call->inv, tdata);

    if (status != PJ_SUCCESS) {
        pjsip_transaction *tsx = call->inv->invite_tsx;

        app_perror(THIS_FILE, "Unable to answer call", status);
        /* Else the caller retransmits the INVITE until it times out. */
        if (tsx && tsx->status_code < 200) {
            pjsip_dlg_respond(call->inv->dlg, rdata,
                              PJSIP_SC_INTERNAL_SERVER_ERROR,
                              NULL, NULL, NULL);
        }
        clear_call(call);
    }

    return PJ_TRUE;

on_error:
    if (dlg != NULL)
        pjsip_dlg_dec_lock(dlg);
    if (call != NULL)
        deinit_call(call);
    pjsip_endpt_respond( g.endpt, NULL, rdata, status_code, NULL,
                         NULL, NULL, NULL);
    return PJ_TRUE;
#undef RESPOND_ERR
}

/* Media clock: loop back one frame for every call that is due. Returns how
 * long the caller may block before the next frame is due.
 */
static unsigned media_poll(void)
{
    pj_int16_t frame_buf[MAX_FRAME_SAMPLES];
    unsigned delay = MEDIA_IDLE_POLL_MSEC;
    pj_timestamp now;
    int i;

    pj_get_timestamp(&now);

    MEDIA_LOCK();

    for (i=0; i<MAX_CALLS; ++i) {
        struct call_t *call = &g_calls[i];
        unsigned msec;

        if (call->med_port == NULL)
            continue;

        if (pj_cmp_timestamp(&now, &call->next_tick) >= 0) {
            pjmedia_frame frame;

            frame.buf = frame_buf;
            frame.size = call->samples_per_frame * 2;
            frame.type = PJMEDIA_FRAME_TYPE_AUDIO;

            if (pjmedia_port_get_frame(call->med_port, &frame) != PJ_SUCCESS)
            {
                frame.type = PJMEDIA_FRAME_TYPE_NONE;
                frame.size = 0;
            }

            pjmedia_port_put_frame(call->med_port, &frame);

            /* Next frame one ptime later, without accumulating drift. */
            pj_add_timestamp32(&call->next_tick, call->ts_per_frame);
        }

        /* Still overdue after this frame: the loop fell behind, so come back
         * shortly for the next one.
         */
        msec = (pj_cmp_timestamp(&now, &call->next_tick) < 0)?
                (pj_elapsed_usec(&now, &call->next_tick) + 999) / 1000 :
                MEDIA_CATCHUP_MSEC;
        if (msec < delay)
            delay = msec;
    }

    MEDIA_UNLOCK();

    return delay;
}

#if CONFIG_EMBUA_USE_MEDIA_THREAD
/* Runs the media clock and receives RTP, so a busy SIP thread cannot stall
 * the audio.
 */
static int media_thread_proc(void *arg)
{
    pj_ioqueue_t *ioqueue = pjmedia_endpt_get_ioqueue(g.med_endpt);

    PJ_UNUSED_ARG(arg);

    PJ_LOG(3,(THIS_FILE, "Media thread started, polling every %d ms when idle",
              MEDIA_IDLE_POLL_MSEC));

    while (!g.media_quit) {
        pj_time_val timeout;

        timeout.sec = 0;
        timeout.msec = media_poll();
        pj_time_val_normalize(&timeout);

        pj_ioqueue_poll(ioqueue, &timeout);
    }

    return 0;
}
#endif

/* Callback after SDP negotiation */
static void call_on_media_update( pjsip_inv_session *inv,
                                  pj_status_t status)
{
    struct call_t *call = (struct call_t*) inv->mod_data[mod_embedded_ua.id];
    pjmedia_stream_info stream_info;
    const pjmedia_sdp_session *local_sdp;
    const pjmedia_sdp_session *remote_sdp;
    unsigned samples_per_frame, ptime, codec_spf;
    pjmedia_codec_param *param;
    pjmedia_port *port;
    pj_timestamp freq;

    if (call == NULL)
        return;

    /* A failed re-INVITE keeps the previous media. With no media yet this
     * was the initial offer/answer, so the call is ended.
     */
    if (status != PJ_SUCCESS) {
        app_perror(THIS_FILE, "SDP negotiation has failed", status);
        if (call->med_port == NULL)
            call->end_pending = PJ_TRUE;
        return;
    }

    /* This may be a re-INVITE, so drop the previous stream first. From here
     * on a failure leaves the call without media, so it is ended.
     */
    stop_media(call);

    /* Get local and remote SDP.
     * We need both SDPs to create a media session.
     */
    status = pjmedia_sdp_neg_get_active_local(inv->neg, &local_sdp);
    if (status != PJ_SUCCESS) {
        app_perror(THIS_FILE, "Unable to get local SDP", status);
        goto on_error;
    }

    status = pjmedia_sdp_neg_get_active_remote(inv->neg, &remote_sdp);
    if (status != PJ_SUCCESS) {
        app_perror(THIS_FILE, "Unable to get remote SDP", status);
        goto on_error;
    }

    /* Activate SRTP with the keys that have just been negotiated. */
    status = pjmedia_transport_media_start(call->med_transport, inv->pool_prov,
                                           local_sdp, remote_sdp, 0);
    if (status != PJ_SUCCESS) {
        app_perror( THIS_FILE, "pjmedia_transport_media_start() error", status);
        goto on_error;
    }

    /* Create stream info based on the media audio SDP. */
    status = pjmedia_stream_info_from_sdp(&stream_info, inv->pool_prov,
                                          g.med_endpt,
                                          local_sdp, remote_sdp, 0);
    if (status != PJ_SUCCESS) {
        app_perror(THIS_FILE,"pjmedia_stream_info_from_sdp() error",status);
        goto on_error;
    }

    stream_info.jb_max = CONFIG_EMBUA_JB_SIZE;

    /* The loopback buffer holds one 20 ms frame. A remote a=ptime above
     * that would enlarge the stream's frame past it, so cap the frames per
     * packet: ptime is only a preference.
     */
    /* No codec parameters: the media line was rejected, e.g. port 0 in a
     * re-INVITE removing the audio, so there is no stream to run.
     */
    param = stream_info.param;
    if (param == NULL) {
        PJ_LOG(3,(THIS_FILE, "Call %d has no active media line",
                  (int)(call - g_calls)));
        goto on_error;
    }

    codec_spf = param->info.clock_rate * param->info.channel_cnt *
                param->info.frm_ptime /
                PJ_MAX(param->info.frm_ptime_denum, 1) / 1000;
    if (codec_spf && param->setting.frm_per_pkt * codec_spf > MAX_FRAME_SAMPLES)
    {
        param->setting.frm_per_pkt =
                (pj_uint8_t)PJ_MAX(MAX_FRAME_SAMPLES / codec_spf, 1);
    }

    /* Create new audio media stream, passing the stream info, and also the
     * media transport that we created earlier.
     */
    status = pjmedia_stream_create(g.med_endpt, NULL, &stream_info,
                                   call->med_transport, NULL,
                                   &call->med_stream);
    if (status != PJ_SUCCESS) {
        app_perror( THIS_FILE, "pjmedia_stream_create() error", status);
        goto on_error;
    }

    /* Start the audio stream */
    status = pjmedia_stream_start(call->med_stream);
    if (status != PJ_SUCCESS) {
        app_perror( THIS_FILE, "pjmedia_stream_start() error", status);
        goto on_error;
    }

    /* Arm the media clock. Setting med_port last is what makes media_poll()
     * start servicing this call.
     */
    status = pjmedia_stream_get_port(call->med_stream, &port);
    if (status != PJ_SUCCESS) {
        app_perror( THIS_FILE, "pjmedia_stream_get_port() error", status);
        goto on_error;
    }

    samples_per_frame = PJMEDIA_PIA_SPF(&port->info);
    ptime = PJMEDIA_PIA_PTIME(&port->info);
    if (samples_per_frame > MAX_FRAME_SAMPLES || ptime == 0) {
        PJ_LOG(1,(THIS_FILE, "Call %d unsupported frame: %u samples/%u ms",
                  (int)(call - g_calls), samples_per_frame, ptime));
        goto on_error;
    }

    MEDIA_LOCK();

    pj_get_timestamp_freq(&freq);
    call->samples_per_frame = samples_per_frame;
    call->ts_per_frame = (pj_uint32_t)(freq.u64 * ptime / 1000);
    pj_get_timestamp(&call->next_tick);
    call->med_port = port;

    MEDIA_UNLOCK();

    PJ_LOG(3,(THIS_FILE, "Call %d media started (%u samples/%u ms)",
              (int)(call - g_calls), samples_per_frame, ptime));
#if EMBUA_SELF_CALLS
    ++g.self_media;
#endif
    return;

on_error:
    call->end_pending = PJ_TRUE;
}

#else   /* CONFIG_EMBUA_AUDIO_CODEC */

#include <stdio.h>

int main(void)
{
    puts("Error: embedded_ua needs G.711 or G.722 "
         "(PJMEDIA_HAS_G711_CODEC or PJMEDIA_HAS_G722_CODEC)");
    return 1;
}

#endif  /* CONFIG_EMBUA_AUDIO_CODEC */
