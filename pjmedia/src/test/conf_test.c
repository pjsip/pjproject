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
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307 USA
 */
#include "test.h"
#include <pjmedia/conference.h>
#include <pjmedia/config.h>
#include <pjmedia/null_port.h>
#include <pjmedia/errno.h>
#include <pj/pool.h>
#include <pj/log.h>
#include <pj/os.h>

#define THIS_FILE   "conf_test.c"

#define CLOCK_RATE  16000
#define CHANNELS    1
#define SPF         (CLOCK_RATE/100)   /* 10ms */
#define BPS         16

/* A different clock rate to exercise the resampler/buffer rebuild path.
 * A cross-rate replace needs sample-rate conversion, so those steps only run
 * when a resample implementation is compiled in.
 */
#define ALT_RATE    8000
#define ALT_SPF     (ALT_RATE/100)

#if PJMEDIA_RESAMPLE_IMP != PJMEDIA_RESAMPLE_NONE
#  define HAS_RESAMPLE  1
#else
#  define HAS_RESAMPLE  0
#endif

/* Distinctive level and mute settings applied to the replaced slot, to verify
 * per-slot state survives detach/replace. */
#define TEST_LEVEL  42

/* Monotonic timestamp for the clock, advancing every tick like a real clock
 * source. Static so it stays monotonic across all pump() calls. */
static pj_uint64_t g_pump_ts;

/* Drive the conference clock so queued (async) operations are processed. */
static pj_status_t pump(pjmedia_port *master, unsigned n)
{
    pj_int16_t buf[SPF];
    pjmedia_frame f;
    unsigned i;
    pj_status_t status;

    for (i = 0; i < n; ++i) {
        pj_bzero(&f, sizeof(f));
        f.type = PJMEDIA_FRAME_TYPE_AUDIO;
        f.buf = buf;
        f.size = sizeof(buf);
        f.timestamp.u64 = g_pump_ts;
        status = pjmedia_port_get_frame(master, &f);
        if (status != PJ_SUCCESS)
            return status;
        g_pump_ts += SPF;
    }
    return PJ_SUCCESS;
}

/* Assert slot1 still transmits to slot2, slot2 kept its rx level + tx mute,
 * and the port attached to slot2 has the expected clock rate (0 = don't check,
 * e.g. right after a detach when no port is attached).
 */
static int check_state(pjmedia_conf *conf, unsigned slot1, unsigned slot2,
                       unsigned exp_rate, const char *stage)
{
    pjmedia_conf_port_info info;
    pj_status_t status;

    status = pjmedia_conf_get_port_info(conf, slot1, &info);
    if (status != PJ_SUCCESS) return -1;
    if (info.listener_cnt != 1 || info.listener_slots[0] != slot2) {
        PJ_LOG(1,(THIS_FILE, "   %s: connection not preserved", stage));
        return -2;
    }

    status = pjmedia_conf_get_port_info(conf, slot2, &info);
    if (status != PJ_SUCCESS) return -3;
    if (info.slot != slot2) return -4;
    if (info.rx_adj_level != TEST_LEVEL) {
        PJ_LOG(1,(THIS_FILE, "   %s: rx level not preserved", stage));
        return -5;
    }
    if (info.tx_setting != PJMEDIA_PORT_MUTE) {
        PJ_LOG(1,(THIS_FILE, "   %s: tx mute not preserved", stage));
        return -6;
    }
    /* get_port_info() reports PJMEDIA_FORMAT_INVALID exactly when no port is
     * attached, so the format id tells detached from attached regardless of
     * clock rate (which is slot metadata that survives a detach). exp_rate==0
     * means "expect detached"; otherwise a port must be attached at exp_rate.
     * This catches a replace that silently left the slot detached - which the
     * clock-rate check alone cannot, since a same-format swap does not change
     * the metadata rate.
     */
    if (exp_rate == 0) {
        if (info.format.id != PJMEDIA_FORMAT_INVALID) {
            PJ_LOG(1,(THIS_FILE, "   %s: slot not detached", stage));
            return -8;
        }
    } else {
        if (info.format.id == PJMEDIA_FORMAT_INVALID) {
            PJ_LOG(1,(THIS_FILE, "   %s: replace did not attach a port", stage));
            return -9;
        }
        if (info.clock_rate != exp_rate) {
            PJ_LOG(1,(THIS_FILE, "   %s: attached port rate %d != expected %d",
                      stage, info.clock_rate, exp_rate));
            return -7;
        }
    }
    return 0;
}

/* The bridge parameters shared by the tests, with an explicit worker_threads
 * count (see conf_test() for the modes exercised).
 */
static void conf_param(pjmedia_conf_param *param, unsigned worker_threads)
{
    pjmedia_conf_param_default(param);
    param->max_slots = 8;
    param->sampling_rate = CLOCK_RATE;
    param->channel_count = CHANNELS;
    param->samples_per_frame = SPF;
    param->bits_per_sample = BPS;
    param->options = PJMEDIA_CONF_NO_DEVICE;
    param->worker_threads = worker_threads;
}

/*
 * Verify that pjmedia_conf_detach_port()/pjmedia_conf_replace_port() preserve
 * the slot id, its connections, and its level/mute settings across a port swap
 * (both the same-format pointer-swap and the format-changing rebuild paths).
 *
 * Returns 0 on success, 1 if the backend does not support the APIs (skipped),
 * or a negative error code on failure.
 */
static int detach_replace_test(unsigned worker_threads)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master, *p1 = NULL, *p2 = NULL, *p2b = NULL;
    unsigned slot1 = 0, slot2 = 0;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf detach/replace preserves slot state"));

    pool = pj_pool_create(mem, "conf_test", 4000, 4000, NULL);
    if (!pool) return -5;

    conf_param(&param, worker_threads);
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -10; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);

    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS, &p1);
    if (status != PJ_SUCCESS) { rc = -20; goto on_return; }
    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS, &p2);
    if (status != PJ_SUCCESS) { rc = -21; goto on_return; }

    status = pjmedia_conf_add_port(conf, pool, p1, NULL, &slot1);
    if (status != PJ_SUCCESS) { rc = -30; goto on_return; }
    status = pjmedia_conf_add_port(conf, pool, p2, NULL, &slot2);
    if (status != PJ_SUCCESS) { rc = -31; goto on_return; }
    pump(master, 2);

    /* slot1 -> slot2; apply a distinctive rx level and tx mute on slot2 (the
     * slot that will be detached/replaced), so the checks are meaningful. */
    status = pjmedia_conf_connect_port(conf, slot1, slot2, 0);
    if (status != PJ_SUCCESS) { rc = -40; goto on_return; }
    status = pjmedia_conf_adjust_rx_level(conf, slot2, TEST_LEVEL);
    if (status != PJ_SUCCESS) { rc = -41; goto on_return; }
    status = pjmedia_conf_configure_port(conf, slot2, PJMEDIA_PORT_MUTE,
                                         PJMEDIA_PORT_ENABLE);
    if (status != PJ_SUCCESS) { rc = -42; goto on_return; }
    pump(master, 2);

    /* Detach slot2. If the backend doesn't support it (e.g. switchboard),
     * skip the test rather than fail. */
    status = pjmedia_conf_detach_port(conf, slot2);
    if (status == PJ_ENOTSUP) {
        PJ_LOG(3,(THIS_FILE, "  detach/replace not supported by this backend"
                             " - skipped"));
        rc = 1;
        goto on_return;
    }
    if (status != PJ_SUCCESS) { rc = -60; goto on_return; }
    pump(master, 2);

    /* Connection to a detached slot must survive. */
    if ((rc = check_state(conf, slot1, slot2, 0, "after-detach")) != 0)
        goto on_return;

    /* Replace with the same format (pure pointer-swap path). */
    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS, &p2b);
    if (status != PJ_SUCCESS) { rc = -70; goto on_return; }
    status = pjmedia_conf_replace_port(conf, pool, slot2, p2b);
    if (status != PJ_SUCCESS) { rc = -71; goto on_return; }
    pump(master, 3);
    if ((rc = check_state(conf, slot1, slot2, CLOCK_RATE, "after-replace-same-fmt")) != 0)
        goto on_return;

#if HAS_RESAMPLE
    /* Replace with a DIFFERENT clock rate to exercise the resampler/buffer
     * rebuild path. Needs sample-rate conversion, so resample-capable only. */
    {
        pjmedia_port *p2c = NULL;

        status = pjmedia_conf_detach_port(conf, slot2);
        if (status != PJ_SUCCESS) { rc = -75; goto on_return; }
        pump(master, 2);
        status = pjmedia_null_port_create(pool, ALT_RATE, CHANNELS, ALT_SPF,
                                          BPS, &p2c);
        if (status != PJ_SUCCESS) { rc = -76; goto on_return; }
        status = pjmedia_conf_replace_port(conf, pool, slot2, p2c);
        if (status != PJ_SUCCESS) { rc = -77; goto on_return; }
        pump(master, 5);
        if ((rc = check_state(conf, slot1, slot2, ALT_RATE,
                              "after-replace-diff-fmt")) != 0)
            goto on_return;
    }

    /* Repeatedly replace with alternating rates to exercise the switchable
     * buffer-pool reset path (which reclaims a generation only from the third
     * format change onward) and let ASan catch any leak/use-after-free. State
     * must survive every cycle. */
    {
        unsigned i;
        for (i = 0; i < 6; ++i) {
            unsigned r = (i & 1) ? CLOCK_RATE : ALT_RATE;
            unsigned spf = r / 100;
            pjmedia_port *pn = NULL;

            status = pjmedia_conf_detach_port(conf, slot2);
            if (status != PJ_SUCCESS) { rc = -80; goto on_return; }
            pump(master, 2);
            status = pjmedia_null_port_create(pool, r, CHANNELS, spf, BPS, &pn);
            if (status != PJ_SUCCESS) { rc = -81; goto on_return; }
            status = pjmedia_conf_replace_port(conf, pool, slot2, pn);
            if (status != PJ_SUCCESS) { rc = -82; goto on_return; }
            pump(master, 5);
            if ((rc = check_state(conf, slot1, slot2, r, "after-replace-loop"))!=0)
                goto on_return;
        }
        /* The last iteration (i=5) leaves slot2 attached at CLOCK_RATE, ready
         * for the rate-independent tests below. */
    }
#endif  /* HAS_RESAMPLE */

    /* Replace an ATTACHED (non-NULL) port directly, without a preceding
     * detach: op_replace_port() must detach the current port itself. */
    {
        pjmedia_port *pd1 = NULL;

        status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                          &pd1);
        if (status != PJ_SUCCESS) { rc = -90; goto on_return; }
        status = pjmedia_conf_replace_port(conf, pool, slot2, pd1);
        if (status != PJ_SUCCESS) { rc = -91; goto on_return; }
        pump(master, 3);
        if ((rc = check_state(conf, slot1, slot2, CLOCK_RATE, "direct-replace-same"))!=0)
            goto on_return;

#if HAS_RESAMPLE
        {
            pjmedia_port *pd2 = NULL;

            status = pjmedia_null_port_create(pool, ALT_RATE, CHANNELS, ALT_SPF,
                                              BPS, &pd2);
            if (status != PJ_SUCCESS) { rc = -92; goto on_return; }
            status = pjmedia_conf_replace_port(conf, pool, slot2, pd2);
            if (status != PJ_SUCCESS) { rc = -93; goto on_return; }
            pump(master, 5);
            if ((rc = check_state(conf, slot1, slot2, ALT_RATE,
                                  "direct-replace-diff")) != 0)
                goto on_return;

            /* Restore base rate for the capability-change test below. */
            status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF,
                                              BPS, &pd1);
            if (status != PJ_SUCCESS) { rc = -94; goto on_return; }
            status = pjmedia_conf_replace_port(conf, pool, slot2, pd1);
            if (status != PJ_SUCCESS) { rc = -95; goto on_return; }
            pump(master, 3);
        }
#endif  /* HAS_RESAMPLE */
    }

    /* Capability-changing replace: swap slot2 for a source-only port (no
     * put_frame), then back to a sink-capable port. On the parallel backend
     * this exercises the active_listener reconciliation (remove then re-add);
     * on the serial backend it is just two more replaces. State must survive
     * and ASan must stay clean. */
    {
        pjmedia_port *psrc = NULL, *psink = NULL;

        status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                          &psrc);
        if (status != PJ_SUCCESS) { rc = -100; goto on_return; }
        psrc->put_frame = NULL;      /* make it source-only (player-like) */
        status = pjmedia_conf_replace_port(conf, pool, slot2, psrc);
        if (status != PJ_SUCCESS) { rc = -101; goto on_return; }
        pump(master, 4);
        if ((rc = check_state(conf, slot1, slot2, CLOCK_RATE,
                              "replace-source-only")) != 0)
            goto on_return;

        status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                          &psink);
        if (status != PJ_SUCCESS) { rc = -102; goto on_return; }
        status = pjmedia_conf_replace_port(conf, pool, slot2, psink);
        if (status != PJ_SUCCESS) { rc = -103; goto on_return; }
        pump(master, 4);
        if ((rc = check_state(conf, slot1, slot2, CLOCK_RATE,
                              "replace-sink-again")) != 0)
            goto on_return;
    }

on_return:
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}

/*
 * An instrumented port that counts get_frame()/put_frame() calls, so the test
 * can prove that frames actually reach the NEW port after a replace (metadata
 * checks alone cannot tell a new attached port from a stale one).
 */
typedef struct test_port {
    pjmedia_port  base;
    unsigned      get_cnt;
    unsigned      put_cnt;
    pj_int32_t    put_peak;     /* max |sample| ever received via put_frame */
} test_port;

static pj_status_t tp_get_frame(pjmedia_port *this_port, pjmedia_frame *frame)
{
    test_port *tp = (test_port*)this_port;
    tp->get_cnt++;
    /* Produce audio so the bridge has something to mix and deliver. */
    frame->type = PJMEDIA_FRAME_TYPE_AUDIO;
    if (frame->buf && frame->size)
        pj_memset(frame->buf, 1, (pj_size_t)frame->size);
    return PJ_SUCCESS;
}

static pj_status_t tp_put_frame(pjmedia_port *this_port, pjmedia_frame *frame)
{
    test_port *tp = (test_port*)this_port;
    tp->put_cnt++;

    /* Track the signal level, so a test can tell a delivered frame that
     * carries audio from one that carries silence. */
    if (frame->type == PJMEDIA_FRAME_TYPE_AUDIO && frame->buf) {
        pj_int16_t *p = (pj_int16_t*)frame->buf;
        unsigned i, n = (unsigned)(frame->size / sizeof(pj_int16_t));
        for (i = 0; i < n; ++i) {
            pj_int32_t v = p[i] < 0 ? -(pj_int32_t)p[i] : (pj_int32_t)p[i];
            if (v > tp->put_peak)
                tp->put_peak = v;
        }
    }
    return PJ_SUCCESS;
}

/* Create a counting port. has_put=PJ_FALSE makes it source-only (no put_frame),
 * as a media player would be. */
static test_port *create_test_port(pj_pool_t *pool, unsigned rate,
                                    unsigned spf, pj_bool_t has_put)
{
    test_port *tp = PJ_POOL_ZALLOC_T(pool, test_port);
    pj_str_t name = pj_str((char*)"tp");

    if (!tp) return NULL;
    pjmedia_port_info_init(&tp->base.info, &name,
                           PJMEDIA_SIG_CLASS_PORT_AUD('t','p'),
                           rate, CHANNELS, BPS, spf);
    tp->base.get_frame = &tp_get_frame;
    tp->base.put_frame = has_put ? &tp_put_frame : NULL;
    return tp;
}

/*
 * Verify that after a replace, frames are actually delivered to the NEW port
 * (not the old one), and that the parallel backend's active_listener
 * reconciliation restores delivery after a source-only -> sink swap.
 *
 * Returns 0 on success, 1 if unsupported (skipped), negative on failure.
 */
static int flow_test(unsigned worker_threads)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master;
    test_port *src, *b1, *b2, *b3, *s;
    unsigned slot_src = 0, slot_b = 0, base;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf replace delivers frames to the new port"));

    pool = pj_pool_create(mem, "conf_flow", 4000, 4000, NULL);
    if (!pool) return -200;

    conf_param(&param, worker_threads);
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -201; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);

    /* src is a bidirectional port used as the transmitter (it just produces
     * audio via get_frame); b1 is the sink whose put_frame we count. */
    src = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    b1  = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    if (!src || !b1) { rc = -202; goto on_return; }

    status = pjmedia_conf_add_port(conf, pool, &src->base, NULL, &slot_src);
    if (status != PJ_SUCCESS) { rc = -203; goto on_return; }
    status = pjmedia_conf_add_port(conf, pool, &b1->base, NULL, &slot_b);
    if (status != PJ_SUCCESS) { rc = -204; goto on_return; }
    status = pjmedia_conf_connect_port(conf, slot_src, slot_b, 0);
    if (status != PJ_SUCCESS) { rc = -205; goto on_return; }
    pump(master, 5);

    /* Probe support (switchboard has none) before asserting anything. */
    status = pjmedia_conf_detach_port(conf, slot_b);
    if (status == PJ_ENOTSUP) { rc = 1; goto on_return; }
    if (status != PJ_SUCCESS) { rc = -206; goto on_return; }
    pump(master, 3);

    /* Replace with a fresh sink; frames must reach the NEW port and stop
     * reaching the old one. */
    b2 = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    if (!b2) { rc = -207; goto on_return; }
    base = b1->put_cnt;
    status = pjmedia_conf_replace_port(conf, pool, slot_b, &b2->base);
    if (status != PJ_SUCCESS) { rc = -208; goto on_return; }
    pump(master, 6);
    if (b2->put_cnt == 0) {
        PJ_LOG(1,(THIS_FILE, "   new port not receiving after replace"));
        rc = -209; goto on_return;
    }
    if (b1->put_cnt != base) {
        PJ_LOG(1,(THIS_FILE, "   old port still receiving after replace"));
        rc = -210; goto on_return;
    }

    /* Self-replace (slot's own attached port): must not leak (ASan) and must
     * keep delivering. */
    base = b2->put_cnt;
    status = pjmedia_conf_replace_port(conf, pool, slot_b, &b2->base);
    if (status != PJ_SUCCESS) { rc = -211; goto on_return; }
    pump(master, 6);
    if (b2->put_cnt <= base) {
        PJ_LOG(1,(THIS_FILE, "   self-replace stopped delivery"));
        rc = -212; goto on_return;
    }

    /* Swap to a source-only port then back to a sink: on the parallel backend
     * this removes then re-adds the slot in active_listener[]. Delivery to the
     * final sink proves the re-add worked (the silent failure direction). */
    s = create_test_port(pool, CLOCK_RATE, SPF, PJ_FALSE); /* no put_frame */
    if (!s) { rc = -213; goto on_return; }
    status = pjmedia_conf_replace_port(conf, pool, slot_b, &s->base);
    if (status != PJ_SUCCESS) { rc = -214; goto on_return; }
    pump(master, 4);
    if (s->put_cnt != 0) {
        PJ_LOG(1,(THIS_FILE, "   source-only port received a put_frame"));
        rc = -215; goto on_return;
    }

    b3 = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    if (!b3) { rc = -216; goto on_return; }
    status = pjmedia_conf_replace_port(conf, pool, slot_b, &b3->base);
    if (status != PJ_SUCCESS) { rc = -217; goto on_return; }
    pump(master, 6);
    if (b3->put_cnt == 0) {
        PJ_LOG(1,(THIS_FILE, "   delivery not restored after sink re-attach"));
        rc = -218; goto on_return;
    }

on_return:
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}

/*
 * Verify that the master/sound port (slot 0) is mixed into its listeners.
 *
 * Slot 0 is a passive port created with no attached pjmedia_port: its captured
 * audio is fed into a delay buffer by put_frame() and read back from that
 * buffer by the mixing loop. A read-path guard that skips any slot whose
 * ->port is NULL therefore silences the whole capture direction - the sink
 * keeps receiving correctly paced frames, but they carry only silence.
 *
 * Returns 0 on success, negative on failure.
 */
static int master_capture_test(unsigned worker_threads)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master;
    test_port *sink;
    unsigned slot_sink = 0, i;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf mixes the master/sound port capture"));

    pool = pj_pool_create(mem, "conf_cap", 4000, 4000, NULL);
    if (!pool) return -300;

    conf_param(&param, worker_threads);
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -301; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);

    sink = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    if (!sink) { rc = -302; goto on_return; }

    status = pjmedia_conf_add_port(conf, pool, &sink->base, NULL, &slot_sink);
    if (status != PJ_SUCCESS) { rc = -303; goto on_return; }

    /* Slot 0 (master/sound port) transmits to the sink. */
    status = pjmedia_conf_connect_port(conf, 0, slot_sink, 0);
    if (status != PJ_SUCCESS) { rc = -304; goto on_return; }

    /* Feed captured audio into slot 0 and run the clock. Several iterations,
     * since the delay buffer needs to learn before it returns frames. */
    for (i = 0; i < 32; ++i) {
        pj_int16_t buf[SPF];
        pjmedia_frame f;
        unsigned j;

        for (j = 0; j < SPF; ++j)
            buf[j] = (pj_int16_t)(2000 + j);

        pj_bzero(&f, sizeof(f));
        f.type = PJMEDIA_FRAME_TYPE_AUDIO;
        f.buf = buf;
        f.size = sizeof(buf);
        f.timestamp.u64 = g_pump_ts;

        status = pjmedia_port_put_frame(master, &f);
        if (status != PJ_SUCCESS) { rc = -305; goto on_return; }

        status = pump(master, 1);
        if (status != PJ_SUCCESS) { rc = -306; goto on_return; }
    }

    if (sink->put_cnt == 0) {
        PJ_LOG(1,(THIS_FILE, "   sink received no frame from slot 0"));
        rc = -307; goto on_return;
    }
    if (sink->put_peak == 0) {
        PJ_LOG(1,(THIS_FILE, "   slot 0 capture is silent at the listener "
                             "(delivered %d frames, all zero)",
                             sink->put_cnt));
        rc = -308; goto on_return;
    }

on_return:
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}

#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
/* Run one bridge tick with the given clock timestamp. */
static pj_status_t tick_at(pjmedia_port *master, pj_uint64_t ts)
{
    pj_int16_t buf[SPF];
    pjmedia_frame f;

    pj_bzero(&f, sizeof(f));
    f.type = PJMEDIA_FRAME_TYPE_AUDIO;
    f.buf = buf;
    f.size = sizeof(buf);
    f.timestamp.u64 = ts;
    return pjmedia_port_get_frame(master, &f);
}

/*
 * A new clock source (e.g. a reopened sound or null device) restarts the
 * frame timestamps from zero. The first frame mixed into a sink under the new
 * clock may then carry the timestamp of the last frame mixed under the old
 * one, and must still replace, not add to, the sink's previous mix. A sink
 * with no transmitter at that timestamp must not get its previous mix again.
 */
static int clock_restart_test(unsigned src_cnt, unsigned worker_threads)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master;
    test_port *src[2], *sink;
    unsigned slot_src[2], slot_sink, i;
    /* tp_get_frame() fills the frame with 0x01 bytes */
    const pj_int32_t expected = 0x0101 * (pj_int32_t)src_cnt;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf clock restart with %u transmitter(s)",
               src_cnt));

    pool = pj_pool_create(mem, "conf_clk", 4000, 4000, NULL);
    if (!pool) return -600;

    conf_param(&param, worker_threads);
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -601; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);

    sink = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    if (!sink) { rc = -602; goto on_return; }
    status = pjmedia_conf_add_port(conf, pool, &sink->base, NULL, &slot_sink);
    if (status != PJ_SUCCESS) { rc = -603; goto on_return; }
    for (i = 0; i < src_cnt; ++i) {
        src[i] = create_test_port(pool, CLOCK_RATE, SPF, PJ_FALSE);
        if (!src[i]) { rc = -604; goto on_return; }
        status = pjmedia_conf_add_port(conf, pool, &src[i]->base, NULL,
                                       &slot_src[i]);
        if (status != PJ_SUCCESS) { rc = -605; goto on_return; }
    }

    /* Old clock: connect, mix once at SPF, then disconnect */
    for (i = 0; i < src_cnt; ++i) {
        status = pjmedia_conf_connect_port(conf, slot_src[i], slot_sink, 0);
        if (status != PJ_SUCCESS) { rc = -606; goto on_return; }
    }
    if (tick_at(master, 0) != PJ_SUCCESS) { rc = -607; goto on_return; }
    for (i = 0; i < src_cnt; ++i) {
        status = pjmedia_conf_disconnect_port(conf, slot_src[i], slot_sink);
        if (status != PJ_SUCCESS) { rc = -608; goto on_return; }
    }
    if (tick_at(master, SPF) != PJ_SUCCESS ||
        tick_at(master, 2 * SPF) != PJ_SUCCESS)
    {
        rc = -609; goto on_return;
    }

    /* New clock, no transmitter: the sink has nothing to get at SPF */
    sink->put_peak = 0;
    if (tick_at(master, 0) != PJ_SUCCESS ||
        tick_at(master, SPF) != PJ_SUCCESS)
    {
        rc = -614; goto on_return;
    }
    if (sink->put_peak != 0) {
        PJ_LOG(1, (THIS_FILE, "   sink level %d after clock restart with no "
                   "transmitter", sink->put_peak));
        rc = -615; goto on_return;
    }

    /* Another new clock: reconnect, the first mix is again at SPF */
    for (i = 0; i < src_cnt; ++i) {
        status = pjmedia_conf_connect_port(conf, slot_src[i], slot_sink, 0);
        if (status != PJ_SUCCESS) { rc = -610; goto on_return; }
    }
    if (tick_at(master, 0) != PJ_SUCCESS) { rc = -611; goto on_return; }
    sink->put_peak = 0;
    if (tick_at(master, SPF) != PJ_SUCCESS) { rc = -612; goto on_return; }

    if (sink->put_peak != expected) {
        PJ_LOG(1, (THIS_FILE, "   sink level %d after clock restart, "
                   "expected %d", sink->put_peak, expected));
        rc = -613; goto on_return;
    }

on_return:
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}
#endif

/*
 * Verify that a parallel bridge whose worker threads are given a priority
 * still mixes correctly. Whether the priority is actually applied is platform
 * and privilege dependent (e.g. on Linux raising it needs CAP_SYS_NICE), so
 * this only asserts that the bridge keeps delivering frames, which is what a
 * broken priority setting would take down. On the non-parallel backends the
 * setting is simply ignored.
 */
static int worker_prio_test(void)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master;
    test_port *src, *sink;
    unsigned slot_src = 0, slot_sink = 0;
    int rc = 0, prio;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf worker threads with a priority set"));

    pool = pj_pool_create(mem, "conf_prio", 4000, 4000, NULL);
    if (!pool) return -400;

    /* A priority only applies to worker threads, so this test keeps its own
     * worker_threads=2 instead of following conf_test()'s modes. */
    conf_param(&param, 2);

    /* On an unprivileged POSIX host pj_thread_get_prio_max() reports the
     * SCHED_OTHER maximum, i.e. zero, which the bridge reads as "leave the
     * OS default" and the new path would not run at all. Fall back to a
     * nonzero value so it is still exercised: setting it is expected to fail
     * there, which must be logged and otherwise harmless.
     */
    prio = pj_thread_get_prio_max(pj_thread_this());
    param.worker_thread_prio = (prio > 0)? prio : 1;

    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -401; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);

    src  = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    sink = create_test_port(pool, CLOCK_RATE, SPF, PJ_TRUE);
    if (!src || !sink) { rc = -402; goto on_return; }

    status = pjmedia_conf_add_port(conf, pool, &src->base, NULL, &slot_src);
    if (status != PJ_SUCCESS) { rc = -403; goto on_return; }
    status = pjmedia_conf_add_port(conf, pool, &sink->base, NULL, &slot_sink);
    if (status != PJ_SUCCESS) { rc = -404; goto on_return; }
    status = pjmedia_conf_connect_port(conf, slot_src, slot_sink, 0);
    if (status != PJ_SUCCESS) { rc = -405; goto on_return; }

    status = pump(master, 20);
    if (status != PJ_SUCCESS) { rc = -406; goto on_return; }

    if (sink->put_cnt == 0) {
        PJ_LOG(1,(THIS_FILE, "   no frame delivered by the worker threads"));
        rc = -407;
    }

on_return:
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}


#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
/* The operation callbacks delivered by the bridge, and how many of them
 * carried the bridge and the user data it was created with.
 */
typedef struct op_record
{
    pjmedia_conf       *conf;
    unsigned            count;
    unsigned            ok_cnt;
    pjmedia_conf_op_type types[8];
    pj_status_t         statuses[8];
} op_record;

static op_record g_ops;
static int g_op_user_data;

static void record_op(const pjmedia_conf_op_info *info)
{
    if (g_ops.count < PJ_ARRAY_SIZE(g_ops.types)) {
        g_ops.types[g_ops.count] = info->op_type;
        g_ops.statuses[g_ops.count] = info->status;
    }
    if (info->conf == g_ops.conf && info->user_data == &g_op_user_data)
        ++g_ops.ok_cnt;
    ++g_ops.count;
}

static void reset_ops(pjmedia_conf *conf)
{
    pj_bzero(&g_ops, sizeof(g_ops));
    g_ops.conf = conf;
}

typedef struct remove_retry
{
    pjmedia_conf       *conf;
    const pjmedia_port *port;
    const pjmedia_port *stale_port;
    unsigned            slot;
    unsigned            notifications;
    pj_status_t         status;
    pj_status_t         completion_status;
} remove_retry;

static void retry_remove(void *data)
{
    remove_retry *retry = (remove_retry *)data;
    pjmedia_conf_remove_port_param prm;

    if (retry->conf) {
        pjmedia_conf_remove_port_param_default(&prm);
        prm.port = retry->port;
        retry->status = pjmedia_conf_remove_port2(retry->conf, retry->slot,
                                                 &prm);
    }
}

static void retry_remove_on_op(const pjmedia_conf_op_info *info)
{
    remove_retry *retry = (remove_retry *)info->user_data;

    ++retry->notifications;
    if (info->op_type == PJMEDIA_CONF_OP_ADD_PORT &&
        info->status == PJ_ECANCELLED &&
        info->op_param.add_port.port == retry->slot)
    {
        retry_remove(retry);
        if (pjmedia_conf_set_op_cb(info->conf, NULL) != PJ_SUCCESS)
            retry->status = PJ_EBUG;
    } else if (info->op_type == PJMEDIA_CONF_OP_REPLACE_PORT &&
               info->status == PJ_SUCCESS &&
               info->op_param.replace_port.port == retry->slot)
    {
        if (retry->status == PJ_EPENDING) {
            retry_remove(retry);
        } else {
            pjmedia_conf_remove_port_param prm;

            pjmedia_conf_remove_port_param_default(&prm);
            prm.port = retry->stale_port;
            retry->completion_status = pjmedia_conf_remove_port2(
                                                retry->conf, retry->slot, &prm);
        }
    }
}

/* Every operation callback carries pjmedia_conf_param::user_data: the
 * queued operations, the cancelled operations and the synchronous removal
 * of a port whose add-op is still queued, and the removals on destroy.
 */
static int op_user_data_test(unsigned worker_threads)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master, *p1 = NULL, *p2 = NULL;
    unsigned slot1 = 0, slot2 = 0;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf op callback user data"));

    pool = pj_pool_create(mem, "conf_op_ud", 4000, 4000, NULL);
    if (!pool) return -500;

    conf_param(&param, worker_threads);
    param.user_data = &g_op_user_data;
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -501; goto on_return; }
    status = pjmedia_conf_set_op_cb(conf, &record_op);
    if (status != PJ_SUCCESS) { rc = -502; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);

    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                      &p1);
    if (status != PJ_SUCCESS) { rc = -503; goto on_return; }
    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                      &p2);
    if (status != PJ_SUCCESS) { rc = -504; goto on_return; }

    status = pjmedia_conf_add_port(conf, pool, p1, NULL, &slot1);
    if (status != PJ_SUCCESS) { rc = -505; goto on_return; }
    status = pjmedia_conf_add_port(conf, pool, p2, NULL, &slot2);
    if (status != PJ_SUCCESS) { rc = -506; goto on_return; }
    status = pjmedia_conf_connect_port(conf, slot1, slot2, 0);
    if (status != PJ_SUCCESS) { rc = -507; goto on_return; }

    /* No clock tick yet, so removing slot1 cancels its queued add-op and
     * connect-op, and removes it synchronously.
     */
    reset_ops(conf);
    status = pjmedia_conf_remove_port(conf, slot1);
    if (status != PJ_SUCCESS) { rc = -510; goto on_return; }
    if (g_ops.count != 3 ||
        g_ops.types[0] != PJMEDIA_CONF_OP_ADD_PORT ||
        g_ops.statuses[0] != PJ_ECANCELLED ||
        g_ops.types[1] != PJMEDIA_CONF_OP_CONNECT_PORTS ||
        g_ops.statuses[1] != PJ_ECANCELLED ||
        g_ops.types[2] != PJMEDIA_CONF_OP_REMOVE_PORT ||
        g_ops.statuses[2] != PJ_SUCCESS)
    {
        PJ_LOG(1, (THIS_FILE, "   sync removal: unexpected %u callbacks",
                   g_ops.count));
        rc = -511; goto on_return;
    }
    if (g_ops.ok_cnt != g_ops.count) { rc = -512; goto on_return; }

    /* The add-op of slot2 is completed by the clock */
    reset_ops(conf);
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -520; goto on_return; }
    if (g_ops.count != 1 ||
        g_ops.types[0] != PJMEDIA_CONF_OP_ADD_PORT ||
        g_ops.statuses[0] != PJ_SUCCESS)
    {
        PJ_LOG(1, (THIS_FILE, "   queued op: unexpected %u callbacks",
                   g_ops.count));
        rc = -521; goto on_return;
    }
    if (g_ops.ok_cnt != g_ops.count) { rc = -522; goto on_return; }

    /* Destroying the bridge removes the remaining ports */
    reset_ops(conf);
    pjmedia_conf_destroy(conf);
    conf = NULL;
    if (g_ops.count == 0) { rc = -525; goto on_return; }
    if (g_ops.ok_cnt != g_ops.count) { rc = -526; goto on_return; }

on_return:
    if (rc != 0 && g_ops.ok_cnt != g_ops.count) {
        PJ_LOG(1, (THIS_FILE, "   only %u of %u callbacks carried the bridge "
                   "and its user data", g_ops.ok_cnt, g_ops.count));
    }
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}
#endif


/* Check expected-port removal across slot reuse and pending port changes.
 */
static int remove_port2_test(unsigned worker_threads)
{
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pjmedia_conf_remove_port_param remove_param;
    pjmedia_conf_port_info info;
    pjmedia_port *master, *old_port = NULL, *new_port = NULL;
    pjmedia_port *repl_port = NULL, *owned_port;
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    remove_retry retry = { 0 }, in_flight = { 0 };
#endif
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND && HAS_RESAMPLE
    pjmedia_port *bad_port = NULL;
#endif
    unsigned old_slot = 0, new_slot = 0, port_cnt;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf remove port with parameters"));

    pool = pj_pool_create(mem, "conf_own", 4000, 4000, NULL);
    if (!pool) return -900;

    conf_param(&param, worker_threads);
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    param.user_data = &retry;
#endif
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -901; goto on_return; }
    master = pjmedia_conf_get_master_port(conf);
    remove_param.port = master;
    pjmedia_conf_remove_port_param_default(&remove_param);

    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                      &old_port);
    if (status != PJ_SUCCESS) { rc = -902; goto on_return; }
    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                      &new_port);
    if (status != PJ_SUCCESS) { rc = -903; goto on_return; }
    status = pjmedia_null_port_create(pool, CLOCK_RATE, CHANNELS, SPF, BPS,
                                      &repl_port);
    if (status != PJ_SUCCESS) { rc = -918; goto on_return; }

#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    retry.conf = conf;
    retry.port = old_port;
    retry.status = PJ_EPENDING;
    status = pjmedia_conf_set_op_cb(conf, &retry_remove_on_op);
    if (status != PJ_SUCCESS) { rc = -938; goto on_return; }
#endif
    status = pjmedia_conf_add_port(conf, pool, old_port, NULL, &old_slot);
    if (status != PJ_SUCCESS) { rc = -904; goto on_return; }
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    retry.slot = old_slot;
    status = pjmedia_conf_connect_port(conf, old_slot, 0, 0);
    if (status != PJ_SUCCESS) { rc = -942; goto on_return; }
#endif

    /* Remove the port before its add operation completes, then reuse the slot. */
    if (remove_param.port != NULL) { rc = -923; goto on_return; }
    status = pjmedia_conf_remove_port2(conf, old_slot, &remove_param);
    if (status != PJ_SUCCESS) { rc = -906; goto on_return; }
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    if (retry.status != PJ_ENOTFOUND) { rc = -905; goto on_return; }
    if (retry.notifications != 1) { rc = -943; goto on_return; }
#endif
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -907; goto on_return; }
    status = pjmedia_conf_add_port(conf, pool, new_port, NULL, &new_slot);
    if (status != PJ_SUCCESS) { rc = -908; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -909; goto on_return; }
    if (new_slot != old_slot) {
        PJ_LOG(1, (THIS_FILE, "   slot %u was not reused (got %u)",
                   old_slot, new_slot));
        rc = -910; goto on_return;
    }
    port_cnt = pjmedia_conf_get_port_count(conf);

    remove_param.port = old_port;
    status = pjmedia_conf_remove_port2(conf, old_slot, &remove_param);
    if (status != PJ_ENOTFOUND) { rc = -911; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -912; goto on_return; }
    if (pjmedia_conf_get_port_info(conf, new_slot, &info) != PJ_SUCCESS ||
        pjmedia_conf_get_port_count(conf) != port_cnt)
    {
        PJ_LOG(1, (THIS_FILE, "   the stale owner removed the new port"));
        rc = -913; goto on_return;
    }
    owned_port = new_port;

#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    /* Check retries before the swaps, between callbacks, and during a swap. */
    retry.port = old_port;
    retry.stale_port = new_port;
    retry.slot = new_slot;
    retry.status = PJ_EPENDING;
    retry.completion_status = PJ_EPENDING;
    status = pjmedia_conf_set_op_cb(conf, &retry_remove_on_op);
    if (status != PJ_SUCCESS) { rc = -944; goto on_return; }
    status = pjmedia_conf_replace_port(conf, pool, new_slot, old_port);
    if (status != PJ_SUCCESS) { rc = -919; goto on_return; }
    status = pjmedia_conf_replace_port(conf, pool, new_slot, repl_port);
    if (status != PJ_SUCCESS) { rc = -939; goto on_return; }
    in_flight.conf = conf;
    in_flight.port = repl_port;
    in_flight.slot = new_slot;
    in_flight.status = PJ_EPENDING;
    status = pj_grp_lock_add_handler(old_port->grp_lock, NULL,
                                     &in_flight, &retry_remove);
    if (status != PJ_SUCCESS) { rc = -940; goto on_return; }
    pjmedia_port_destroy(old_port);
    old_port = NULL;
    remove_param.port = new_port;
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_EBUSY) { rc = -920; goto on_return; }
    remove_param.port = repl_port;
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_EBUSY) { rc = -930; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -921; goto on_return; }
    if (retry.status != PJ_EBUSY || in_flight.status != PJ_EBUSY) {
        rc = -941; goto on_return;
    }
    if (retry.completion_status != PJ_ENOTFOUND) {
        rc = -945; goto on_return;
    }
    if (pjmedia_conf_get_port_count(conf) != port_cnt) {
        PJ_LOG(1, (THIS_FILE, "   the replaced owner removed the new port"));
        rc = -922; goto on_return;
    }
    owned_port = repl_port;

    remove_param.port = new_port;
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_ENOTFOUND) { rc = -931; goto on_return; }

    status = pjmedia_conf_detach_port(conf, new_slot);
    if (status != PJ_SUCCESS) { rc = -932; goto on_return; }
    remove_param.port = owned_port;
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_EBUSY) { rc = -933; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -934; goto on_return; }
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_ENOTFOUND) { rc = -935; goto on_return; }
    status = pjmedia_conf_replace_port(conf, pool, new_slot, owned_port);
    if (status != PJ_SUCCESS) { rc = -936; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -937; goto on_return; }

#if HAS_RESAMPLE
    /* A 10 ms frame at 11025 Hz requires a fractional sample count. */
    status = pjmedia_null_port_create(pool, 11025, CHANNELS, 110, BPS,
                                      &bad_port);
    if (status != PJ_SUCCESS) { rc = -924; goto on_return; }
    status = pjmedia_conf_set_op_cb(conf, &record_op);
    if (status != PJ_SUCCESS) { rc = -925; goto on_return; }
    reset_ops(conf);
    status = pjmedia_conf_replace_port(conf, pool, new_slot, bad_port);
    if (status != PJ_SUCCESS) { rc = -926; goto on_return; }
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_EBUSY) { rc = -927; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -928; goto on_return; }
    if (g_ops.count != 1 || g_ops.types[0] != PJMEDIA_CONF_OP_REPLACE_PORT ||
        g_ops.statuses[0] != PJMEDIA_ENOTCOMPATIBLE)
    {
        rc = -929; goto on_return;
    }
#endif
#endif

    /* The owner of the slot removes its port, but only once */
    remove_param.port = owned_port;
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_SUCCESS) { rc = -914; goto on_return; }
    status = pjmedia_conf_remove_port2(conf, new_slot, &remove_param);
    if (status != PJ_ENOTFOUND) { rc = -915; goto on_return; }
    status = pump(master, 1);
    if (status != PJ_SUCCESS) { rc = -916; goto on_return; }
    if (pjmedia_conf_get_port_info(conf, new_slot, &info) == PJ_SUCCESS) {
        rc = -917; goto on_return;
    }

on_return:
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    in_flight.conf = NULL;
#endif
    if (conf)
        pjmedia_conf_destroy(conf);
    /* Null ports have their own pools, which the test pool does not free */
    if (old_port)
        pjmedia_port_destroy(old_port);
    if (new_port)
        pjmedia_port_destroy(new_port);
    if (repl_port)
        pjmedia_port_destroy(repl_port);
#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND && HAS_RESAMPLE
    if (bad_port)
        pjmedia_port_destroy(bad_port);
#endif
    if (pool)
        pj_pool_release(pool);
    return rc;
}


static pj_bool_t g_master_glck_destroyed;

static void on_master_glck_destroy(void *arg)
{
    PJ_UNUSED_ARG(arg);
    g_master_glck_destroyed = PJ_TRUE;
}

/*
 * Verify that the group lock the master port gets from another component is
 * released once that component has let go of it and the bridge is destroyed
 * (#5543). Rounds:
 *  0: splitcomb channel, bridge destroyed with pjmedia_conf_destroy()
 *  1: splitcomb channel, bridge destroyed by destroying its master port
 *  2: added to and removed from another bridge, pjmedia_conf_destroy(). Not
 *     on the switch board, which gives ports added to it no group lock.
 */
static int master_grp_lock_test(unsigned worker_threads)
{
    static const char *round_name[] = {
        "splitcomb, pjmedia_conf_destroy",
        "splitcomb, pjmedia_port_destroy",
        "other bridge, pjmedia_conf_destroy"
    };
#if PJMEDIA_CONF_BACKEND == PJMEDIA_CONF_SWITCH_BOARD_BACKEND
    const unsigned rounds = 2;
#else
    const unsigned rounds = 3;
#endif
    pj_pool_t *pool = NULL;
    pjmedia_conf *conf = NULL, *conf2 = NULL;
    pjmedia_conf_param param;
    pjmedia_port *master, *sc = NULL;
    unsigned i, slot = 0;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  conf master port group lock release"));

    pool = pj_pool_create(mem, "conf_glck", 4000, 4000, NULL);
    if (!pool) return -500;

    for (i = 0; i < rounds; ++i) {
        conf_param(&param, worker_threads);
        status = pjmedia_conf_create2(pool, &param, &conf);
        if (status != PJ_SUCCESS) { rc = -501; goto on_return; }
        master = pjmedia_conf_get_master_port(conf);

        if (i < 2) {
            status = pjmedia_splitcomb_create(pool, CLOCK_RATE, 2, SPF * 2,
                                              BPS, 0, &sc);
            if (status != PJ_SUCCESS) { rc = -502; goto on_return; }
            status = pjmedia_splitcomb_set_channel(sc, 0, 0, master);
        } else {
            status = pjmedia_conf_create2(pool, &param, &conf2);
            if (status != PJ_SUCCESS) { rc = -507; goto on_return; }
            status = pjmedia_conf_add_port(conf2, pool, master, NULL, &slot);
        }
        if (status != PJ_SUCCESS || !master->grp_lock) {
            rc = -503; goto on_return;
        }

        g_master_glck_destroyed = PJ_FALSE;
        status = pj_grp_lock_add_handler(master->grp_lock, NULL, NULL,
                                         &on_master_glck_destroy);
        if (status != PJ_SUCCESS) { rc = -504; goto on_return; }

        if (sc) {
            pjmedia_port_destroy(sc);
            sc = NULL;
        } else {
            /* Removal completes on the other bridge's next clock tick */
            status = pjmedia_conf_remove_port(conf2, slot);
            if (status == PJ_SUCCESS)
                status = pump(pjmedia_conf_get_master_port(conf2), 2);
            if (status != PJ_SUCCESS) { rc = -508; goto on_return; }
        }
        if (g_master_glck_destroyed) {
            PJ_LOG(1,(THIS_FILE, "   group lock released while the bridge "
                                 "still owns the master port (%s)",
                      round_name[i]));
            /* The group lock handler has destroyed the bridge */
            conf = NULL;
            rc = -505; goto on_return;
        }

        if (i == 1)
            pjmedia_port_destroy(master);
        else
            pjmedia_conf_destroy(conf);
        conf = NULL;

        if (!g_master_glck_destroyed) {
            PJ_LOG(1,(THIS_FILE, "   master port group lock leaked (%s)",
                      round_name[i]));
            rc = -506; goto on_return;
        }

        if (conf2) {
            pjmedia_conf_destroy(conf2);
            conf2 = NULL;
        }
    }

on_return:
    if (sc)
        pjmedia_port_destroy(sc);
    /* Before conf, as it may still hold conf's master port */
    if (conf2)
        pjmedia_conf_destroy(conf2);
    if (conf)
        pjmedia_conf_destroy(conf);
    if (pool)
        pj_pool_release(pool);
    return rc;
}

#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND && PJ_HAS_THREADS

typedef struct race_clock
{
    pjmedia_port        *master;
    volatile pj_bool_t   quit;
    pj_status_t          status;
} race_clock;

static int race_clock_thread(void *arg)
{
    race_clock *clk = (race_clock*)arg;
    pj_uint64_t ts = 0;

    while (!clk->quit && clk->status == PJ_SUCCESS) {
        clk->status = tick_at(clk->master, ts);
        ts += SPF;
    }
    return 0;
}

/*
 * Remove a port whose add-op is still queued while the clock thread adds
 * another port. Such a port is removed from the calling thread, which must
 * not depend on the states that the clock thread is updating.
 */
static int remove_new_port_race_test(unsigned worker_threads)
{
    enum { DURATION = 1000 };
    pj_pool_t *pool = NULL, *port_pool = NULL, *prev_pool = NULL;
    pjmedia_conf *conf = NULL;
    pjmedia_conf_param param;
    pj_thread_t *thread = NULL;
    race_clock clk;
    pj_timestamp t0, t1;
    unsigned rounds = 0, wait, i;
    int rc = 0;
    pj_status_t status;

    pool = pj_pool_create(mem, "conf_race", 4000, 4000, NULL);
    if (!pool) return -1400;

    conf_param(&param, worker_threads);
    status = pjmedia_conf_create2(pool, &param, &conf);
    if (status != PJ_SUCCESS) { rc = -1401; goto on_return; }

    pj_bzero(&clk, sizeof(clk));
    clk.master = pjmedia_conf_get_master_port(conf);
    status = pj_thread_create(pool, "conf_race", &race_clock_thread, &clk,
                              0, 0, &thread);
    if (status != PJ_SUCCESS) { rc = -1402; goto on_return; }

    pj_get_timestamp(&t0);
    do {
        pjmedia_port *port[2];
        unsigned slot[2];

        port_pool = pj_pool_create(mem, "conf_race_p", 1000, 1000, NULL);
        if (!port_pool) { rc = -1403; goto on_return; }

        for (i = 0; i < 2; ++i) {
            status = pjmedia_null_port_create(port_pool, CLOCK_RATE, CHANNELS,
                                              SPF, BPS, &port[i]);
            if (status != PJ_SUCCESS) { rc = -1404; goto on_return; }
            status = pjmedia_conf_add_port(conf, port_pool, port[i], NULL,
                                           &slot[i]);
            if (status != PJ_SUCCESS) { rc = -1405; goto on_return; }
        }

        for (i = 2; i > 0; --i) {
            status = pjmedia_conf_remove_port(conf, slot[i-1]);
            if (status != PJ_SUCCESS) { rc = -1406; goto on_return; }
            pjmedia_port_destroy(port[i-1]);
        }

        /* Only the master port is left */
        for (wait = 0; pjmedia_conf_get_port_count(conf) != 1; ++wait) {
            if (wait == 10000) { rc = -1407; goto on_return; }
            pj_thread_sleep(wait < 1000 ? 0 : 1);
        }

        /* The ports of the previous round are no longer in use */
        if (prev_pool)
            pj_pool_release(prev_pool);
        prev_pool = port_pool;
        port_pool = NULL;

        ++rounds;
        pj_get_timestamp(&t1);
    } while (pj_elapsed_msec(&t0, &t1) < DURATION);

    PJ_LOG(3, (THIS_FILE, "  conf remove new port race: %u rounds", rounds));

on_return:
    if (thread) {
        clk.quit = PJ_TRUE;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
        if (rc == 0 && clk.status != PJ_SUCCESS)
            rc = -1408;
    }
    if (conf)
        pjmedia_conf_destroy(conf);
    if (port_pool)
        pj_pool_release(port_pool);
    if (prev_pool)
        pj_pool_release(prev_pool);
    if (pool)
        pj_pool_release(pool);
    return rc;
}
#endif


int conf_test(void)
{
    int rc;
    unsigned i;

#if PJMEDIA_CONF_BACKEND == PJMEDIA_CONF_PARALLEL_BRIDGE_BACKEND
    /* 0 mixes sequentially in the get_frame() thread - the configuration
     * iOS and Android builds get. The second value is the default worker
     * count pjmedia_conf_create() uses (PJMEDIA_CONF_THREADS-1), or 2 on
     * builds whose default leaves fewer workers. The serial and switchboard
     * backends have no worker threads and ignore the setting.
     */
    static const unsigned worker_threads[] = {
        0, PJMEDIA_CONF_THREADS > 2 ? PJMEDIA_CONF_THREADS-1 : 2
    };
#else
    static const unsigned worker_threads[] = { 0 };
#endif

    for (i = 0; i < PJ_ARRAY_SIZE(worker_threads); ++i) {
        PJ_LOG(3, (THIS_FILE, "conf bridge tests, worker_threads=%u",
                   worker_threads[i]));

        /* Runs on every backend: it does not depend on detach/replace
         * support, which the probes below may skip out of. */
        rc = master_capture_test(worker_threads[i]);
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf master capture test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }

        rc = remove_port2_test(worker_threads[i]);
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf remove port2 test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }

        rc = master_grp_lock_test(worker_threads[i]);
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf master grp lock test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }

#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND
        rc = clock_restart_test(1, worker_threads[i]);
        if (rc == 0)
            rc = clock_restart_test(2, worker_threads[i]);
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf clock restart test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }

        rc = op_user_data_test(worker_threads[i]);
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf op user data test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }
#endif

#if PJMEDIA_CONF_BACKEND != PJMEDIA_CONF_SWITCH_BOARD_BACKEND && PJ_HAS_THREADS
        rc = remove_new_port_race_test(worker_threads[i]);
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf remove new port race test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }
#endif

        rc = detach_replace_test(worker_threads[i]);
        if (rc == 1) {
            /* Skipped (backend unsupported) - treat as pass. */
            return 0;
        }
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf detach/replace test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }

        rc = flow_test(worker_threads[i]);
        if (rc == 1)
            return 0;   /* unsupported backend - skip */
        if (rc != 0) {
            PJ_LOG(1,(THIS_FILE, "  conf replace flow test failed"
                              " (rc=%d, worker_threads=%u)",
                      rc, worker_threads[i]));
            return rc;
        }
    }

    rc = worker_prio_test();
    if (rc != 0) {
        PJ_LOG(1,(THIS_FILE, "  conf worker prio test failed (rc=%d)", rc));
        return rc;
    }
    return 0;
}
