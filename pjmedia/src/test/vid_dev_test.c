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
#include <pjmedia-audiodev/audiodev.h>
#include <pjmedia-codec/ffmpeg_vid_codecs.h>
#include <pjmedia/vid_codec.h>
#include <pjmedia_videodev.h>


#if defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)


#define THIS_FILE       "vid_dev_test.c"
#define LOOP_DURATION   2

/* Name of a capture device streaming the test pattern below, e.g. a
 * v4l2loopback device in CI. If set, the test fails unless that device
 * delivers the pattern.
 */
#ifndef PJMEDIA_TEST_VID_PATTERN_DEV
#   define PJMEDIA_TEST_VID_PATTERN_DEV ""
#endif

/* The pattern is YUY2 with eight horizontal bars, in reverse order in the
 * right half. The YUV values must match tests/videodev/vid_pattern.py,
 * which generates the pattern.
 */
#define PATTERN_W       640
#define PATTERN_H       480
#define PATTERN_FPS     30
#define PATTERN_FRAMES  30
#define PATTERN_TIMEOUT 10
#define PATTERN_TOL     2

static const pj_uint8_t pattern_yuv[8][3] =
{
    { 29, 184, 119},    /* RGB   0,  0,128 */
    { 49, 109, 184},    /* RGB 128,  0,  0 */
    { 74, 221, 166},    /* RGB 128,  0,255 */
    {105, 203,  63},    /* RGB   0,128,255 */
    {146,  53, 193},    /* RGB 255,128,  0 */
    {171, 165, 175},    /* RGB 255,128,255 */
    {202, 147,  72},    /* RGB 128,255,255 */
    {223,  72, 137}     /* RGB 255,255,128 */
};

static pj_bool_t is_quitting = PJ_FALSE;

static const char *vid_dir_name(pjmedia_dir dir)
{
    switch (dir) {
    case PJMEDIA_DIR_CAPTURE:
        return "capture";
    case PJMEDIA_DIR_RENDER:
        return "render";
    case PJMEDIA_DIR_CAPTURE_RENDER:
        return "capture & render";
    default:
        return "unknown";
    }
}

static int enum_devs(void)
{
    unsigned i, dev_cnt;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, " Enum video devices:"));
    dev_cnt = pjmedia_vid_dev_count();
    for (i = 0; i < dev_cnt; ++i) {
        pjmedia_vid_dev_info di;
        status = pjmedia_vid_dev_get_info(i, &di);
        if (status == PJ_SUCCESS) {
            unsigned j;

            PJ_LOG(3, (THIS_FILE, " %3d: %s (%s) - %s", i, di.name, di.driver,
                       vid_dir_name(di.dir)));

            PJ_LOG(3,(THIS_FILE, "      Supported formats:"));
            for (j=0; j<di.fmt_cnt; ++j) {
                const pjmedia_video_format_info *vfi;

                vfi = pjmedia_get_video_format_info(NULL, di.fmt[j].id);
                PJ_LOG(3,(THIS_FILE, "       %s",
                          (vfi ? vfi->name : "unknown")));
            }
        }
    }

    return PJ_SUCCESS;
}

static pj_status_t vid_event_cb(pjmedia_event *event,
                                void *user_data)
{
    pj_atomic_t *dev_err = (pj_atomic_t*)user_data;

    if (event->type == PJMEDIA_EVENT_WND_CLOSED)
        is_quitting = PJ_TRUE;
    else if (event->type == PJMEDIA_EVENT_VID_DEV_ERROR)
        pj_atomic_set(dev_err, event->data.vid_dev_err.status);

    return PJ_SUCCESS;
}

static int capture_render_loopback(int cap_dev_id, int rend_dev_id,
                                   const pjmedia_format *fmt)
{
    pj_pool_t *pool;
    pjmedia_vid_port *capture=NULL, *renderer=NULL;
    pjmedia_vid_dev_info cdi, rdi;
    pjmedia_vid_port_param param;
    pjmedia_video_format_detail *vfd;
    pj_atomic_t *dev_err = NULL;
    pj_status_t status, flush_status;
    int rc = 0, i;

    pool = pj_pool_create(mem, "vidloop", 1000, 1000, NULL);

    status = pj_atomic_create(pool, PJ_SUCCESS, &dev_err);
    if (status != PJ_SUCCESS) {
        rc = 80; goto on_return;
    }

    status = pjmedia_vid_dev_get_info(cap_dev_id, &cdi);
    if (status != PJ_SUCCESS) {
        rc = 85; goto on_return;
    }

    status = pjmedia_vid_dev_get_info(rend_dev_id, &rdi);
    if (status != PJ_SUCCESS) {
        rc = 90; goto on_return;
    }

    PJ_LOG(3,(THIS_FILE,
              "  %s (%s) ===> %s (%s)\t%s\t%dx%d\t@%d:%d fps",
              cdi.name, cdi.driver, rdi.name, rdi.driver,
              pjmedia_get_video_format_info(NULL, fmt->id)->name,
              fmt->det.vid.size.w, fmt->det.vid.size.h,
              fmt->det.vid.fps.num, fmt->det.vid.fps.denum));

    pjmedia_vid_port_param_default(&param);

    /* Create capture, set it to active (master) */
    status = pjmedia_vid_dev_default_param(pool, cap_dev_id,
                                           &param.vidparam);
    if (status != PJ_SUCCESS) {
        rc = 100; goto on_return;
    }
    param.vidparam.dir = PJMEDIA_DIR_CAPTURE;
    param.vidparam.fmt = *fmt;
    param.active = PJ_TRUE;

    if (param.vidparam.fmt.detail_type != PJMEDIA_FORMAT_DETAIL_VIDEO) {
        rc = 103; goto on_return;
    }

    vfd = pjmedia_format_get_video_format_detail(&param.vidparam.fmt, PJ_TRUE);
    if (vfd == NULL) {
        rc = 105; goto on_return;
    }

    status = pjmedia_vid_port_create(pool, &param, &capture);
    if (status != PJ_SUCCESS) {
        rc = 110; goto on_return;
    }

    status = pjmedia_event_subscribe(NULL, &vid_event_cb, dev_err, capture);
    if (status != PJ_SUCCESS) {
        rc = 115; goto on_return;
    }

    /* Create renderer, set it to passive (slave)  */
    status = pjmedia_vid_dev_default_param(pool, rend_dev_id,
                                           &param.vidparam);
    if (status != PJ_SUCCESS) {
        rc = 120; goto on_return;
    }

    param.active = PJ_FALSE;
    param.vidparam.dir = PJMEDIA_DIR_RENDER;
    param.vidparam.rend_id = rend_dev_id;
    param.vidparam.fmt = *fmt;
    param.vidparam.disp_size = vfd->size;

    status = pjmedia_vid_port_create(pool, &param, &renderer);
    if (status != PJ_SUCCESS) {
        rc = 130; goto on_return;
    }

    status = pjmedia_event_subscribe(NULL, &vid_event_cb, dev_err, renderer);
    if (status != PJ_SUCCESS) {
        rc = 135; goto on_return;
    }

    /* Connect capture to renderer */
    status = pjmedia_vid_port_connect(
                 capture,
                 pjmedia_vid_port_get_passive_port(renderer),
                 PJ_FALSE);
    if (status != PJ_SUCCESS) {
        rc = 140; goto on_return;
    }

    /* Start streaming.. */
    status = pjmedia_vid_port_start(renderer);
    if (status != PJ_SUCCESS) {
        rc = 150; goto on_return;
    }
    status = pjmedia_vid_port_start(capture);
    if (status != PJ_SUCCESS) {
        rc = 160; goto on_return;
    }

    /* Sleep while the webcam is being displayed... */
    for (i = 0; i < LOOP_DURATION*10 && (!is_quitting) &&
                pj_atomic_get(dev_err) == PJ_SUCCESS; i++)
    {
        pj_thread_sleep(100);
    }

on_return:
    if (capture)
        pjmedia_vid_port_stop(capture);
    if (renderer)
        pjmedia_vid_port_stop(renderer);
    flush_status = flush_media_events(pool);
    if (capture) {
        pjmedia_event_unsubscribe(NULL, &vid_event_cb, dev_err, capture);
        pjmedia_vid_port_destroy(capture);
    }
    if (renderer) {
        pjmedia_event_unsubscribe(NULL, &vid_event_cb, dev_err, renderer);
        pjmedia_vid_port_destroy(renderer);
    }
    /* Read after unsubscribing so a late error is not missed */
    if (dev_err) {
        if (rc == 0) {
            status = (pj_status_t)pj_atomic_get(dev_err);
            if (status != PJ_SUCCESS)
                rc = 170;
        }
        pj_atomic_destroy(dev_err);
    }
    if (rc == 0 && flush_status != PJ_SUCCESS) {
        status = flush_status;
        rc = 175;
    }

    if (status != PJ_SUCCESS)
        PJ_PERROR(3, (THIS_FILE, status, "   error"));

    pj_pool_release(pool);
    return rc;
}

static int loopback_test(void)
{
    unsigned count, i;
    pjmedia_format_id test_fmts[] = {
#if defined(PJ_DARWINOS) && PJ_DARWINOS
        PJMEDIA_FORMAT_I420
#else
        PJMEDIA_FORMAT_YUY2
#endif
    };
    pjmedia_rect_size test_sizes[] = {
        {176,144},      /* QCIF */
        {352,288},      /* CIF */
        {704,576}       /* 4CIF */
    };
    pjmedia_ratio test_fpses[] = {
        {25, 1},
        {30, 1},
    };
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, " Loopback tests (prepare you webcams):"));

    count = pjmedia_vid_dev_count();
    for (i=0; i<count; ++i) {
        pjmedia_vid_dev_info cdi;
        unsigned j;

        status = pjmedia_vid_dev_get_info(i, &cdi);
        if (status != PJ_SUCCESS)
            return -300;

        /* Only interested with capture device */
        if ((cdi.dir & PJMEDIA_DIR_CAPTURE) == 0)
            continue;

        for (j=0; j<count; ++j) {
            pjmedia_vid_dev_info rdi;
            unsigned k;

            status = pjmedia_vid_dev_get_info(j, &rdi);
            if (status != PJ_SUCCESS)
                return -310;

            /* Only interested with render device */
            if ((rdi.dir & PJMEDIA_DIR_RENDER) == 0)
                continue;

            /* Test with the format, size, and fps combinations */
            for (k=0; k<PJ_ARRAY_SIZE(test_fmts); ++k) {
                unsigned l;

                for (l=0; l<PJ_ARRAY_SIZE(test_sizes); ++l) {
                    unsigned m;

                    for (m=0; m<PJ_ARRAY_SIZE(test_fpses); ++m) {
                        pjmedia_format fmt;

                        pjmedia_format_init_video(&fmt, test_fmts[k],
                                                  test_sizes[l].w,
                                                  test_sizes[l].h,
                                                  test_fpses[m].num,
                                                  test_fpses[m].denum);

                        rc = capture_render_loopback(i, j, &fmt);
                        if (rc != 0)
                            return rc;
                    }
                }
            } /* k */

        }
    }

    return 0;
}

typedef struct pattern_port
{
    pjmedia_port     base;
    pj_atomic_t     *good;
    pj_atomic_t     *bad;
} pattern_port;

static pj_bool_t near_value(int val, int expected)
{
    return (val > expected ? val - expected : expected - val) <= PATTERN_TOL;
}

static pj_bool_t check_pattern(const pjmedia_frame *frame, pj_bool_t verbose)
{
    /* Even, so the pixel is the first of a YUY2 pair */
    static const unsigned cols[] = {
        PATTERN_W / 8, PATTERN_W * 3 / 8, PATTERN_W * 5 / 8, PATTERN_W * 7 / 8
    };
    const pj_uint8_t *buf = (const pj_uint8_t*)frame->buf;
    unsigned i, b;

    if (frame->size != PATTERN_W * PATTERN_H * 2) {
        if (verbose) {
            PJ_LOG(3, (THIS_FILE, "   frame size %lu, expected %d",
                       (unsigned long)frame->size,
                       PATTERN_W * PATTERN_H * 2));
        }
        return PJ_FALSE;
    }

    /* Check the middle row of each bar, in both halves */
    for (b = 0; b < 8; ++b) {
        unsigned y = (2 * b + 1) * PATTERN_H / 16;

        for (i = 0; i < PJ_ARRAY_SIZE(cols); ++i) {
            unsigned bar = (cols[i] < PATTERN_W / 2) ? b : 7 - b;
            const pj_uint8_t *p = buf + (y * PATTERN_W + cols[i]) * 2;
            const pj_uint8_t *yuv = pattern_yuv[bar];

            if (!near_value(p[0], yuv[0]) || !near_value(p[1], yuv[1]) ||
                !near_value(p[3], yuv[2]))
            {
                if (verbose) {
                    PJ_LOG(3, (THIS_FILE, "   pixel %u,%u is YUV %d,%d,%d, "
                               "expected %d,%d,%d", cols[i], y,
                               p[0], p[1], p[3], yuv[0], yuv[1], yuv[2]));
                }
                return PJ_FALSE;
            }
        }
    }

    return PJ_TRUE;
}

static pj_status_t pattern_put_frame(pjmedia_port *this_port,
                                     pjmedia_frame *frame)
{
    pattern_port *pp = (pattern_port*)this_port;

    if (frame->type != PJMEDIA_FRAME_TYPE_VIDEO || !frame->buf)
        return PJ_SUCCESS;

    /* Log the details of the first bad frame only */
    if (check_pattern(frame, pj_atomic_get(pp->bad) == 0))
        pj_atomic_inc(pp->good);
    else
        pj_atomic_inc(pp->bad);

    return PJ_SUCCESS;
}

static int pattern_test(const char *dev_name)
{
    pj_pool_t *pool;
    pjmedia_vid_dev_index id;
    pjmedia_vid_dev_info di;
    pjmedia_vid_port_param param;
    pjmedia_vid_port *capture = NULL;
    pattern_port *pp;
    pj_str_t name = pj_str("pattern");
    unsigned i, count;
    pj_status_t status = PJ_SUCCESS;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, " Pattern test with \"%s\":", dev_name));

    count = pjmedia_vid_dev_count();
    for (id = 0; id < (int)count; ++id) {
        if (pjmedia_vid_dev_get_info(id, &di) == PJ_SUCCESS &&
            (di.dir & PJMEDIA_DIR_CAPTURE) &&
            pj_ansi_strcmp(di.name, dev_name) == 0)
        {
            break;
        }
    }
    if (id == (int)count) {
        PJ_LOG(3, (THIS_FILE, "   capture device not found"));
        return -400;
    }

    pool = pj_pool_create(mem, "vidpattern", 1000, 1000, NULL);
    pp = PJ_POOL_ZALLOC_T(pool, pattern_port);

    status = pj_atomic_create(pool, 0, &pp->good);
    if (status != PJ_SUCCESS) {
        rc = -405; goto on_return;
    }
    status = pj_atomic_create(pool, 0, &pp->bad);
    if (status != PJ_SUCCESS) {
        rc = -410; goto on_return;
    }

    pjmedia_vid_port_param_default(&param);
    status = pjmedia_vid_dev_default_param(pool, id, &param.vidparam);
    if (status != PJ_SUCCESS) {
        rc = -415; goto on_return;
    }
    param.vidparam.dir = PJMEDIA_DIR_CAPTURE;
    pjmedia_format_init_video(&param.vidparam.fmt, PJMEDIA_FORMAT_YUY2,
                              PATTERN_W, PATTERN_H, PATTERN_FPS, 1);
    param.active = PJ_TRUE;

    status = pjmedia_vid_port_create(pool, &param, &capture);
    if (status != PJ_SUCCESS) {
        rc = -420; goto on_return;
    }

    pjmedia_port_info_init2(&pp->base.info, &name, PJMEDIA_SIG_VID_PORT,
                            PJMEDIA_DIR_DECODING, &param.vidparam.fmt);
    pp->base.put_frame = &pattern_put_frame;

    status = pjmedia_vid_port_connect(capture, &pp->base, PJ_FALSE);
    if (status != PJ_SUCCESS) {
        rc = -425; goto on_return;
    }

    status = pjmedia_vid_port_start(capture);
    if (status != PJ_SUCCESS) {
        rc = -430; goto on_return;
    }

    for (i = 0; i < PATTERN_TIMEOUT * 10 &&
                pj_atomic_get(pp->good) < PATTERN_FRAMES &&
                pj_atomic_get(pp->bad) == 0; ++i)
    {
        pj_thread_sleep(100);
    }

    pjmedia_vid_port_stop(capture);

    PJ_LOG(3, (THIS_FILE, "   %ld good and %ld bad frames in %u ms",
               (long)pj_atomic_get(pp->good), (long)pj_atomic_get(pp->bad),
               i * 100));
    if (pj_atomic_get(pp->bad) != 0)
        rc = -435;
    else if (pj_atomic_get(pp->good) < PATTERN_FRAMES)
        rc = -440;

on_return:
    if (status != PJ_SUCCESS)
        PJ_PERROR(3, (THIS_FILE, status, "   error"));

    if (capture)
        pjmedia_vid_port_destroy(capture);
    if (pp->bad)
        pj_atomic_destroy(pp->bad);
    if (pp->good)
        pj_atomic_destroy(pp->good);

    pj_pool_release(pool);
    return rc;
}

int vid_dev_test(void)
{
    int rc = 0;
    pj_status_t status;

    status = pjmedia_vid_dev_subsys_init(mem);
    if (status != PJ_SUCCESS)
        return -10;

    rc = enum_devs();
    if (rc != 0)
        goto on_return;

    if (PJMEDIA_TEST_VID_PATTERN_DEV[0]) {
        rc = pattern_test(PJMEDIA_TEST_VID_PATTERN_DEV);
        if (rc != 0)
            goto on_return;
    }

    rc = loopback_test();
    if (rc != 0)
        goto on_return;

on_return:
    pjmedia_vid_dev_subsys_shutdown();
    
    return rc;
}


#endif /* PJMEDIA_HAS_VIDEO */
