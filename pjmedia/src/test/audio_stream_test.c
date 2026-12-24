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
#include <pjmedia.h>
#include <pjmedia-codec.h>
#include <pjmedia/transport_loop.h>
#include <pj/log.h>
#include <pj/pool.h>
#include <pj/string.h>
#include "test.h"

#define THIS_FILE       "audio_stream_test.c"

/* Audio stream tx packet duration test.
 *
 * A stream is created from SDP with a long remote ptime, and one frame is
 * sent. The stream must cap the packet so the encoded audio fits the
 * MTU-limited encoding buffer, instead of failing (or asserting) in the
 * encoder.
 */

/* Encoded size of a 10 ms frame of the 64 kbit/s codecs below */
#define FRAME_BYTES     80
#define MTU_FRAMES      ((PJMEDIA_MAX_MTU - PJMEDIA_STREAM_RESV_PAYLOAD_LEN - \
                          sizeof(pjmedia_rtp_hdr)) / FRAME_BYTES)
#define DUR_FRAMES      PJ_MAX(PJMEDIA_MAX_FRAME_DURATION_MS / 10, 1)
#define MAX_FRAMES      PJ_MIN(MTU_FRAMES, DUR_FRAMES)

static int run_test(pjmedia_endpt *endpt, unsigned pt, const char *rtpmap,
                    unsigned ptime, unsigned exp_frames)
{
    char local_sdp[256], remote_sdp[256], title[80];
    pj_pool_t *pool;
    pjmedia_sdp_session *lsdp, *rsdp;
    pjmedia_stream_info si;
    pjmedia_loop_tp_setting tp_opt;
    pjmedia_transport *tp = NULL;
    pjmedia_stream *stream = NULL;
    pjmedia_port *port;
    pjmedia_frame frame;
    pjmedia_rtcp_stat stat;
    int len, rc = 0;

    pj_ansi_snprintf(title, sizeof(title), "%s ptime %u", rtpmap, ptime);
    PJ_LOG(3, (THIS_FILE, "  %s", title));

    pool = pj_pool_create(mem, "audstrm", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -10);

    len = pj_ansi_snprintf(local_sdp, sizeof(local_sdp),
                           "v=0\r\n"
                           "o=- 1 1 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "c=IN IP4 127.0.0.1\r\n"
                           "t=0 0\r\n"
                           "m=audio 4000 RTP/AVP %u\r\n"
                           "a=rtpmap:%u %s\r\n",
                           pt, pt, rtpmap);
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, local_sdp, len, &lsdp),
                    title, {rc = -20; goto on_return;});

    len = pj_ansi_snprintf(remote_sdp, sizeof(remote_sdp),
                           "v=0\r\n"
                           "o=- 2 2 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "c=IN IP4 127.0.0.1\r\n"
                           "t=0 0\r\n"
                           "m=audio 4002 RTP/AVP %u\r\n"
                           "a=rtpmap:%u %s\r\n"
                           "a=ptime:%u\r\n",
                           pt, pt, rtpmap, ptime);
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, remote_sdp, len, &rsdp),
                    title, {rc = -30; goto on_return;});

    PJ_TEST_SUCCESS(pjmedia_stream_info_from_sdp(&si, pool, endpt,
                                                 lsdp, rsdp, 0),
                    title, {rc = -40; goto on_return;});
    si.param->setting.vad = 0;

    pjmedia_loop_tp_setting_default(&tp_opt);
    tp_opt.disable_rx = PJ_TRUE;
    PJ_TEST_SUCCESS(pjmedia_transport_loop_create2(endpt, &tp_opt, &tp),
                    title, {rc = -50; goto on_return;});

    PJ_TEST_SUCCESS(pjmedia_stream_create(endpt, pool, &si, tp, NULL,
                                          &stream),
                    title, {rc = -60; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_start(stream), title,
                    {rc = -70; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_get_port(stream, &port), title,
                    {rc = -80; goto on_return;});

    pj_bzero(&frame, sizeof(frame));
    frame.type = PJMEDIA_FRAME_TYPE_AUDIO;
    frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
    frame.buf = pj_pool_zalloc(pool, frame.size);

    PJ_TEST_SUCCESS(pjmedia_port_put_frame(port, &frame), title,
                    {rc = -100; goto on_return;});

    PJ_TEST_SUCCESS(pjmedia_stream_get_stat(stream, &stat), title,
                    {rc = -110; goto on_return;});
    PJ_TEST_EQ(stat.tx.pkt, 1, title, {rc = -120; goto on_return;});
    PJ_TEST_EQ(stat.tx.bytes, exp_frames * FRAME_BYTES, title,
               {rc = -130; goto on_return;});

on_return:
    if (stream)
        pjmedia_stream_destroy(stream);
    if (tp)
        pjmedia_transport_close(tp);
    pj_pool_release(pool);
    return rc;
}

int audio_stream_test(void)
{
    static const struct {
        unsigned    ptime;
        unsigned    frames;
    } ptimes[] = {
        { 100,  10 },
        { 184,  18 },
        { 190,  19 },
        { 200,  20 },
        /* 275 frames, truncated to 19 */
        { 2750, 19 },
    };
    pjmedia_endpt *endpt;
    unsigned i;
    int status, rc = 0;

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &endpt),
                    NULL, return -1);

#if PJMEDIA_HAS_G711_CODEC
    PJ_TEST_SUCCESS(pjmedia_codec_g711_init(endpt), NULL,
                    {rc = -2; goto on_return;});
#endif
#if PJMEDIA_HAS_G722_CODEC
    PJ_TEST_SUCCESS(pjmedia_codec_g722_init(endpt), NULL,
                    {rc = -3; goto on_return;});
#endif

    for (i = 0; i < PJ_ARRAY_SIZE(ptimes); ++i) {
#if PJMEDIA_HAS_G711_CODEC
        status = run_test(endpt, 0, "PCMU/8000", ptimes[i].ptime,
                          PJ_MIN(ptimes[i].frames, MAX_FRAMES));
        if (status != 0 && rc == 0)
            rc = status;
#endif
#if PJMEDIA_HAS_G722_CODEC
        status = run_test(endpt, 9, "G722/8000", ptimes[i].ptime,
                          PJ_MIN(ptimes[i].frames, MAX_FRAMES));
        if (status != 0 && rc == 0)
            rc = status;
#endif
    }

on_return:
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
