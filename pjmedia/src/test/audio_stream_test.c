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

/* Test codec whose decoder fails and reports no output, or, when
 * fail_codec_out is set, outputs only that many samples.
 */
#define FAIL_CODEC_NAME     "TESTFAIL"
#define FAIL_CODEC_PT       96
#define DECODED_VAL         1000

static unsigned fail_codec_out;

static pj_status_t fail_test_alloc(pjmedia_codec_factory *factory,
                                   const pjmedia_codec_info *id)
{
    PJ_UNUSED_ARG(factory);
    return pj_stricmp2(&id->encoding_name, FAIL_CODEC_NAME) == 0 ?
           PJ_SUCCESS : PJMEDIA_CODEC_EUNSUP;
}

static pj_status_t fail_default_attr(pjmedia_codec_factory *factory,
                                     const pjmedia_codec_info *id,
                                     pjmedia_codec_param *attr)
{
    PJ_UNUSED_ARG(factory);
    PJ_UNUSED_ARG(id);

    pj_bzero(attr, sizeof(*attr));
    attr->info.clock_rate = 8000;
    attr->info.channel_cnt = 1;
    attr->info.avg_bps = 8000;
    attr->info.max_bps = 8000;
    attr->info.pcm_bits_per_sample = 16;
    attr->info.frm_ptime = 20;
    attr->info.pt = FAIL_CODEC_PT;
    attr->setting.frm_per_pkt = 1;
    return PJ_SUCCESS;
}

static pj_status_t fail_enum_codecs(pjmedia_codec_factory *factory,
                                    unsigned *count,
                                    pjmedia_codec_info codecs[])
{
    PJ_UNUSED_ARG(factory);

    pj_bzero(&codecs[0], sizeof(codecs[0]));
    codecs[0].encoding_name = pj_str(FAIL_CODEC_NAME);
    codecs[0].pt = FAIL_CODEC_PT;
    codecs[0].type = PJMEDIA_TYPE_AUDIO;
    codecs[0].clock_rate = 8000;
    codecs[0].channel_cnt = 1;
    *count = 1;
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_noop(pjmedia_codec *codec)
{
    PJ_UNUSED_ARG(codec);
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_init(pjmedia_codec *codec, pj_pool_t *pool)
{
    PJ_UNUSED_ARG(codec);
    PJ_UNUSED_ARG(pool);
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_open(pjmedia_codec *codec,
                                   pjmedia_codec_param *attr)
{
    PJ_UNUSED_ARG(codec);
    PJ_UNUSED_ARG(attr);
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_modify(pjmedia_codec *codec,
                                     const pjmedia_codec_param *attr)
{
    PJ_UNUSED_ARG(codec);
    PJ_UNUSED_ARG(attr);
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_parse(pjmedia_codec *codec, void *pkt,
                                    pj_size_t pkt_size,
                                    const pj_timestamp *ts,
                                    unsigned *frame_cnt,
                                    pjmedia_frame frames[])
{
    PJ_UNUSED_ARG(codec);

    frames[0].type = PJMEDIA_FRAME_TYPE_AUDIO;
    frames[0].buf = pkt;
    frames[0].size = pkt_size;
    frames[0].timestamp = *ts;
    *frame_cnt = 1;
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_encode(pjmedia_codec *codec,
                                     const struct pjmedia_frame *input,
                                     unsigned output_buf_len,
                                     struct pjmedia_frame *output)
{
    PJ_UNUSED_ARG(codec);
    PJ_UNUSED_ARG(output_buf_len);

    *(pj_uint8_t*)output->buf = 0;
    output->size = 1;
    output->type = PJMEDIA_FRAME_TYPE_AUDIO;
    output->timestamp = input->timestamp;
    return PJ_SUCCESS;
}

static pj_status_t fail_codec_decode(pjmedia_codec *codec,
                                     const struct pjmedia_frame *input,
                                     unsigned output_buf_len,
                                     struct pjmedia_frame *output)
{
    pj_int16_t *samples = (pj_int16_t*)output->buf;
    unsigned i;

    PJ_UNUSED_ARG(codec);

    if (fail_codec_out == 0 ||
        output_buf_len < fail_codec_out * sizeof(pj_int16_t))
    {
        output->size = 0;
        return PJMEDIA_CODEC_EFAILED;
    }

    for (i = 0; i < fail_codec_out; ++i)
        samples[i] = DECODED_VAL;
    output->size = fail_codec_out * sizeof(pj_int16_t);
    output->type = PJMEDIA_FRAME_TYPE_AUDIO;
    output->timestamp = input->timestamp;
    return PJ_SUCCESS;
}

static pjmedia_codec_op fail_codec_op =
{
    &fail_codec_init,
    &fail_codec_open,
    &fail_codec_noop,
    &fail_codec_modify,
    &fail_codec_parse,
    &fail_codec_encode,
    &fail_codec_decode,
    NULL
};

static pjmedia_codec_factory fail_factory;
static pjmedia_codec fail_codec;

static pj_status_t fail_alloc_codec(pjmedia_codec_factory *factory,
                                    const pjmedia_codec_info *id,
                                    pjmedia_codec **p_codec)
{
    PJ_UNUSED_ARG(id);

    fail_codec.factory = factory;
    fail_codec.op = &fail_codec_op;
    *p_codec = &fail_codec;
    return PJ_SUCCESS;
}

static pj_status_t fail_dealloc_codec(pjmedia_codec_factory *factory,
                                      pjmedia_codec *codec)
{
    PJ_UNUSED_ARG(factory);
    PJ_UNUSED_ARG(codec);
    return PJ_SUCCESS;
}

static pj_status_t fail_destroy(void)
{
    return PJ_SUCCESS;
}

static pjmedia_codec_factory_op fail_factory_op =
{
    &fail_test_alloc,
    &fail_default_attr,
    &fail_enum_codecs,
    &fail_alloc_codec,
    &fail_dealloc_codec,
    &fail_destroy
};

/* Silent frame test.
 *
 * When the decoder gives no samples for a packet, the stream must return
 * silence instead of what was left in the frame buffer. Opus does so for
 * the first packet, and a decoder may do so when it fails.
 */
static int silent_frame_test(pjmedia_endpt *endpt, const char *rtpmap,
                             unsigned decoded, const char *title)
{
    static const char sdp_fmt[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 96\r\n"
        "a=rtpmap:96 %s\r\n";
    char sdp_str[sizeof(sdp_fmt) + 32];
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

    pool = pj_pool_create(mem, "silentfrm", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -400);

    pj_ansi_snprintf(sdp_str, sizeof(sdp_str), sdp_fmt, rtpmap);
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
    for (i = 0; i < decoded && samples[i] == DECODED_VAL; ++i)
        ;
    PJ_TEST_EQ(i, decoded, "decoded samples lost",
               {rc = -515; goto on_return;});
    for (; i < cnt && samples[i] == 0; ++i)
        ;
    PJ_TEST_EQ(i, cnt, "frame not silent", rc = -520);

on_return:
    if (stream)
        pjmedia_stream_destroy(stream);
    if (tp)
        pjmedia_transport_close(tp);
    pj_pool_release(pool);
    return rc;
}

static int decode_fail_test(pjmedia_endpt *endpt)
{
    pjmedia_codec_mgr *mgr = pjmedia_endpt_get_codec_mgr(endpt);
    int rc, rc2;

    fail_factory.op = &fail_factory_op;
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_register_factory(mgr, &fail_factory),
                    NULL, return -550);
    fail_codec_out = 0;
    rc = silent_frame_test(endpt, FAIL_CODEC_NAME "/8000", 0,
                           "Decode failure");
    /* Half of the 20 ms frame */
    fail_codec_out = 80;
    rc2 = silent_frame_test(endpt, FAIL_CODEC_NAME "/8000", 80,
                            "Short decode");
    if (rc == 0)
        rc = rc2;
    pjmedia_codec_mgr_unregister_factory(mgr, &fail_factory);
    return rc;
}

/* Bad frame test.
 *
 * A decoder that cannot decode a frame must fail instead of reporting a
 * frame it did not write, for the stream to silence it.
 */
#if PJMEDIA_HAS_GSM_CODEC || PJMEDIA_HAS_SPEEX_CODEC
static int bad_frame_test(pjmedia_endpt *endpt, const char *codec_id,
                          pj_uint8_t first_byte, unsigned frame_size)
{
    pjmedia_codec_mgr *mgr = pjmedia_endpt_get_codec_mgr(endpt);
    pj_str_t id = pj_str((char*)codec_id);
    const pjmedia_codec_info *ci;
    pjmedia_codec_param param;
    pjmedia_codec *codec = NULL;
    pjmedia_frame in, out;
    pj_uint8_t pkt[64];
    pj_int16_t pcm[640];
    unsigned cnt = 1;
    pj_pool_t *pool;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  Bad frame: %s", codec_id));

    pool = pj_pool_create(mem, "badframe", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, codec_id, return -600);

    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &id, &cnt,
                                                        &ci, NULL),
                    codec_id, {rc = -610; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, ci, &param),
                    codec_id, {rc = -620; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_alloc_codec(mgr, ci, &codec),
                    codec_id, {rc = -630; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_init(codec, pool), codec_id,
                    {rc = -640; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_open(codec, &param), codec_id,
                    {rc = -650; goto on_return;});

    pj_bzero(pkt, sizeof(pkt));
    pkt[0] = first_byte;
    pj_bzero(&in, sizeof(in));
    in.type = PJMEDIA_FRAME_TYPE_AUDIO;
    in.buf = pkt;
    in.size = frame_size;

    pj_bzero(&out, sizeof(out));
    out.buf = pcm;
    out.size = sizeof(pcm);
    PJ_TEST_NEQ(pjmedia_codec_decode(codec, &in, sizeof(pcm), &out),
                PJ_SUCCESS, "bad frame decoded", rc = -660);
    pjmedia_codec_close(codec);

on_return:
    if (codec)
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
    pj_pool_release(pool);
    return rc;
}
#endif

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

#if PJMEDIA_HAS_OPUS_CODEC
    status = pjmedia_codec_opus_init(endpt);
    PJ_TEST_SUCCESS(status, NULL, if (rc == 0) rc = -4);
    if (status == PJ_SUCCESS) {
        status = silent_frame_test(endpt, "opus/48000/2", 0,
                                   "Opus first frame");
        if (status != 0 && rc == 0)
            rc = status;
        pjmedia_codec_opus_deinit();
    }
#endif
    status = decode_fail_test(endpt);
    if (status != 0 && rc == 0)
        rc = status;

#if PJMEDIA_HAS_GSM_CODEC
    status = pjmedia_codec_gsm_init(endpt);
    PJ_TEST_SUCCESS(status, NULL, if (rc == 0) rc = -5);
    if (status == PJ_SUCCESS) {
        /* No GSM magic in the first byte */
        status = bad_frame_test(endpt, "GSM/8000", 0, 33);
        if (status != 0 && rc == 0)
            rc = status;
        pjmedia_codec_gsm_deinit();
    }
#endif
#if PJMEDIA_HAS_SPEEX_CODEC
    status = pjmedia_codec_speex_init_default(endpt);
    PJ_TEST_SUCCESS(status, NULL, if (rc == 0) rc = -6);
    if (status == PJ_SUCCESS) {
        /* Invalid narrowband mode 9 */
        status = bad_frame_test(endpt, "speex/8000", 0x48, 20);
        if (status != 0 && rc == 0)
            rc = status;
        pjmedia_codec_speex_deinit();
    }
#endif

on_return:
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
