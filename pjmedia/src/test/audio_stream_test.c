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
#include <pj/math.h>
#include <pj/pool.h>
#include <pj/string.h>
#include "test.h"
#include <math.h>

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

/* RTP restart test.
 *
 * The remote restarts its RTP session with a new SSRC and sequence. The
 * stream resets the jitter buffer on the second packet of the new
 * sequence, and that packet must then be put in the jitter buffer instead
 * of being dropped.
 */
#if PJMEDIA_HAS_G711_CODEC
static pj_status_t send_pcmu(pjmedia_transport *tp, pj_uint32_t ssrc,
                             pj_uint16_t seq, pj_uint32_t ts)
{
    pj_uint8_t pkt[12 + 160];

    pj_memset(pkt, 0xFF, sizeof(pkt));
    pkt[0] = 0x80;
    pkt[1] = 0;
    pkt[2] = (pj_uint8_t)(seq >> 8);
    pkt[3] = (pj_uint8_t)seq;
    pkt[4] = (pj_uint8_t)(ts >> 24);
    pkt[5] = (pj_uint8_t)(ts >> 16);
    pkt[6] = (pj_uint8_t)(ts >> 8);
    pkt[7] = (pj_uint8_t)ts;
    pkt[8] = (pj_uint8_t)(ssrc >> 24);
    pkt[9] = (pj_uint8_t)(ssrc >> 16);
    pkt[10] = (pj_uint8_t)(ssrc >> 8);
    pkt[11] = (pj_uint8_t)ssrc;
    return pjmedia_transport_send_rtp(tp, pkt, sizeof(pkt));
}

static int restart_pkt_test(pjmedia_endpt *endpt)
{
    static const char sdp_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n";
    const char *title = "RTP restart";
    char sdp[sizeof(sdp_str)];
    pj_pool_t *pool;
    pjmedia_sdp_session *lsdp, *rsdp;
    pjmedia_stream_info si;
    pjmedia_loop_tp_setting tp_opt;
    pjmedia_transport *tp = NULL;
    pjmedia_stream *stream = NULL;
    pjmedia_jb_state jb;
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  %s", title));

    pool = pj_pool_create(mem, "audrst", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -200);

    pj_memcpy(sdp, sdp_str, sizeof(sdp));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, sdp, pj_ansi_strlen(sdp), &lsdp),
                    title, {rc = -210; goto on_return;});
    pj_memcpy(sdp, sdp_str, sizeof(sdp));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, sdp, pj_ansi_strlen(sdp), &rsdp),
                    title, {rc = -220; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_info_from_sdp(&si, pool, endpt,
                                                 lsdp, rsdp, 0),
                    title, {rc = -230; goto on_return;});

    pjmedia_loop_tp_setting_default(&tp_opt);
    PJ_TEST_SUCCESS(pjmedia_transport_loop_create2(endpt, &tp_opt, &tp),
                    title, {rc = -240; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_create(endpt, pool, &si, tp, NULL,
                                          &stream),
                    title, {rc = -250; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_start(stream), title,
                    {rc = -260; goto on_return;});

    for (i = 0; i < 10; ++i) {
        PJ_TEST_SUCCESS(send_pcmu(tp, 0x1111, (pj_uint16_t)(100 + i),
                                  1000 + i * 160),
                        title, {rc = -265; goto on_return;});
    }

    /* The first packet of the new sequence is dropped, the second one
     * restarts the session.
     */
    PJ_TEST_SUCCESS(send_pcmu(tp, 0x2222, 5000, 640), title,
                    {rc = -266; goto on_return;});
    PJ_TEST_SUCCESS(send_pcmu(tp, 0x2222, 5001, 800), title,
                    {rc = -267; goto on_return;});

    PJ_TEST_SUCCESS(pjmedia_stream_get_stat_jbuf(stream, &jb), title,
                    {rc = -270; goto on_return;});
    PJ_TEST_GT(jb.size, 0, title, {rc = -280; goto on_return;});

on_return:
    if (stream)
        pjmedia_stream_destroy(stream);
    if (tp)
        pjmedia_transport_close(tp);
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJMEDIA_HAS_G711_CODEC */

/* G.722 source change test.
 *
 * A decoder gets a tone from one encoder, then silence from a new one, as
 * when the remote party changes during a call. The decoder state does not
 * match the new encoder, and its output must still become silent instead
 * of keeping a steady 8 kHz tone.
 */
#if PJMEDIA_HAS_G722_CODEC
#define G722_SPF        160     /* 10 ms at 16 kHz */

static pj_status_t g722_open(pjmedia_codec_mgr *mgr,
                             const pjmedia_codec_info *ci,
                             pjmedia_codec_param *param,
                             pj_pool_t *pool,
                             pjmedia_codec **p_codec)
{
    pj_status_t status;

    status = pjmedia_codec_mgr_alloc_codec(mgr, ci, p_codec);
    if (status != PJ_SUCCESS)
        return status;

    status = pjmedia_codec_init(*p_codec, pool);
    if (status == PJ_SUCCESS)
        status = pjmedia_codec_open(*p_codec, param);
    if (status != PJ_SUCCESS) {
        pjmedia_codec_mgr_dealloc_codec(mgr, *p_codec);
        *p_codec = NULL;
    }
    return status;
}

/* Encode a 10 ms frame of a tone (or silence if freq is 0) with enc,
 * decode it with dec, and get the level of the 8 kHz component of the
 * decoded frame.
 */
static int g722_frame(pjmedia_codec *enc, pjmedia_codec *dec,
                      unsigned freq, unsigned idx, unsigned *level)
{
    pj_int16_t pcm[G722_SPF];
    pj_uint8_t bits[G722_SPF];
    pjmedia_frame in, enc_out, dec_out;
    pj_int32_t sum = 0;
    unsigned i;
    pj_status_t status;

    for (i = 0; i < G722_SPF; ++i) {
        double t = (double)(idx * G722_SPF + i) / 16000;
        pcm[i] = (pj_int16_t)(freq ? 8000 * sin(2 * PJ_PI * freq * t) : 0);
    }

    pj_bzero(&in, sizeof(in));
    in.type = PJMEDIA_FRAME_TYPE_AUDIO;
    in.buf = pcm;
    in.size = sizeof(pcm);
    pj_bzero(&enc_out, sizeof(enc_out));
    enc_out.buf = bits;
    status = pjmedia_codec_encode(enc, &in, sizeof(bits), &enc_out);
    if (status != PJ_SUCCESS)
        return status;

    pj_bzero(&dec_out, sizeof(dec_out));
    dec_out.buf = pcm;
    status = pjmedia_codec_decode(dec, &enc_out, sizeof(pcm), &dec_out);
    if (status != PJ_SUCCESS)
        return status;

    /* fs/2 component: alternate-sign sum of the samples */
    for (i = 0; i + 1 < G722_SPF; i += 2)
        sum += pcm[i] - pcm[i + 1];
    *level = (unsigned)((sum < 0 ? -sum : sum) / G722_SPF);

    return PJ_SUCCESS;
}

static int g722_source_change_test(pjmedia_endpt *endpt)
{
    static const unsigned freqs[] = { 400, 1000, 2500 };
    const char *title = "G722 source change";
    pjmedia_codec_mgr *mgr = pjmedia_endpt_get_codec_mgr(endpt);
    const pjmedia_codec_info *ci;
    pjmedia_codec_param param;
    pj_str_t id = pj_str("G722/16000/1");
    pj_pool_t *pool;
    unsigned cnt = 1, n, f;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  %s", title));

    pool = pj_pool_create(mem, "g722src", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -300);

    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &id, &cnt,
                                                        &ci, NULL),
                    title, {rc = -310; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, ci, &param),
                    title, {rc = -320; goto on_return;});
    param.setting.vad = 0;

    for (n = 0; n < PJ_ARRAY_SIZE(freqs) && rc == 0; ++n) {
        pjmedia_codec *enc1 = NULL, *enc2 = NULL, *dec = NULL;
        unsigned level, max_level = 0;

        PJ_TEST_SUCCESS(g722_open(mgr, ci, &param, pool, &enc1), title,
                        {rc = -330; goto on_close;});
        PJ_TEST_SUCCESS(g722_open(mgr, ci, &param, pool, &enc2), title,
                        {rc = -340; goto on_close;});
        PJ_TEST_SUCCESS(g722_open(mgr, ci, &param, pool, &dec), title,
                        {rc = -350; goto on_close;});

        /* 1 s of tone from the first source */
        for (f = 0; f < 100; ++f) {
            PJ_TEST_SUCCESS(g722_frame(enc1, dec, freqs[n], f, &level),
                            title, {rc = -360; goto on_close;});
        }

        /* 3 s of silence from the second source, check the last second */
        for (f = 0; f < 300; ++f) {
            PJ_TEST_SUCCESS(g722_frame(enc2, dec, 0, f, &level),
                            title, {rc = -370; goto on_close;});
            if (f >= 200 && level > max_level)
                max_level = level;
        }
        PJ_TEST_LT(max_level, 4, title, rc = -380);

on_close:
        if (enc1) {
            pjmedia_codec_close(enc1);
            pjmedia_codec_mgr_dealloc_codec(mgr, enc1);
        }
        if (enc2) {
            pjmedia_codec_close(enc2);
            pjmedia_codec_mgr_dealloc_codec(mgr, enc2);
        }
        if (dec) {
            pjmedia_codec_close(dec);
            pjmedia_codec_mgr_dealloc_codec(mgr, dec);
        }
    }

on_return:
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJMEDIA_HAS_G722_CODEC */

/* Opus first frame test.
 *
 * Opus outputs no samples for the first packet. The stream must then
 * return silence instead of what was left in the frame buffer.
 */
#if PJMEDIA_HAS_OPUS_CODEC
static int opus_first_frame_test(pjmedia_endpt *endpt)
{
    static const char sdp_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 111\r\n"
        "a=rtpmap:111 opus/48000/2\r\n";
    const char *title = "Opus first frame";
    char sdp[sizeof(sdp_str)];
    pj_pool_t *pool;
    pjmedia_sdp_session *lsdp, *rsdp;
    pjmedia_stream_info si;
    pjmedia_loop_tp_setting tp_opt;
    pjmedia_transport *tp = NULL;
    pjmedia_stream *stream = NULL;
    pjmedia_port *port;
    pjmedia_frame frame;
    pj_int16_t *samples;
    unsigned i, cnt;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  %s", title));

    pool = pj_pool_create(mem, "opusfirst", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -400);

    pj_memcpy(sdp, sdp_str, sizeof(sdp));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, sdp, pj_ansi_strlen(sdp), &lsdp),
                    title, {rc = -410; goto on_return;});
    pj_memcpy(sdp, sdp_str, sizeof(sdp));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, sdp, pj_ansi_strlen(sdp), &rsdp),
                    title, {rc = -420; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_info_from_sdp(&si, pool, endpt,
                                                 lsdp, rsdp, 0),
                    title, {rc = -430; goto on_return;});
    si.param->setting.vad = 0;

    pjmedia_loop_tp_setting_default(&tp_opt);
    PJ_TEST_SUCCESS(pjmedia_transport_loop_create2(endpt, &tp_opt, &tp),
                    title, {rc = -440; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_create(endpt, pool, &si, tp, NULL,
                                          &stream),
                    title, {rc = -450; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_start(stream), title,
                    {rc = -460; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_get_port(stream, &port), title,
                    {rc = -470; goto on_return;});

    pj_bzero(&frame, sizeof(frame));
    frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
    frame.buf = pj_pool_zalloc(pool, frame.size);
    samples = (pj_int16_t*)frame.buf;

    /* Pass the soft start, which resets the jitter buffer */
    for (i = 0; i < PJMEDIA_STREAM_SOFT_START; ++i) {
        frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
        PJ_TEST_SUCCESS(pjmedia_port_get_frame(port, &frame), title,
                        {rc = -480; goto on_return;});
    }

    /* The loop transport gives the encoded silence back to the stream */
    for (i = 0; i < 3; ++i) {
        frame.type = PJMEDIA_FRAME_TYPE_AUDIO;
        frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
        pj_bzero(frame.buf, frame.size);
        PJ_TEST_SUCCESS(pjmedia_port_put_frame(port, &frame), title,
                        {rc = -490; goto on_return;});
    }

    frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
    pj_memset(frame.buf, 0x5A, frame.size);
    PJ_TEST_SUCCESS(pjmedia_port_get_frame(port, &frame), title,
                    {rc = -500; goto on_return;});
    PJ_TEST_EQ(frame.type, PJMEDIA_FRAME_TYPE_AUDIO, title,
               {rc = -510; goto on_return;});

    cnt = (unsigned)frame.size / sizeof(pj_int16_t);
    for (i = 0; i < cnt && samples[i] == 0; ++i)
        ;
    PJ_TEST_EQ(i, cnt, "first frame not silent", rc = -520);

on_return:
    if (stream)
        pjmedia_stream_destroy(stream);
    if (tp)
        pjmedia_transport_close(tp);
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJMEDIA_HAS_OPUS_CODEC */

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

#if PJMEDIA_HAS_G711_CODEC
    status = restart_pkt_test(endpt);
    if (status != 0 && rc == 0)
        rc = status;
#endif
#if PJMEDIA_HAS_G722_CODEC
    status = g722_source_change_test(endpt);
    if (status != 0 && rc == 0)
        rc = status;
#endif
#if PJMEDIA_HAS_OPUS_CODEC
    status = pjmedia_codec_opus_init(endpt);
    PJ_TEST_SUCCESS(status, NULL, if (rc == 0) rc = -4);
    if (status == PJ_SUCCESS) {
        status = opus_first_frame_test(endpt);
        if (status != 0 && rc == 0)
            rc = status;
        pjmedia_codec_opus_deinit();
    }
#endif

on_return:
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
