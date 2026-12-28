/* 
 * Copyright (C) 2011-2026 Teluu Inc. (http://www.teluu.com)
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
#include <pjmedia-codec.h>
#include <pjmedia-codec/h264_packetizer.h>
#include <pjmedia-videodev/videodev.h>
#include <pjmedia/vid_codec.h>
#include <pjmedia/vid_codec_util.h>
#include <pjmedia/port.h>
#include <pj/math.h>


#if defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)


#define THIS_FILE "vid_codec.c"

/* 
 * Capture device setting: 
 *   -1 = colorbar, 
 *   -2 = any non-colorbar capture device (first found)
 *    x = specified capture device id
 */
#define CAPTURE_DEV         -1


typedef struct codec_port_data_t
{
    pjmedia_vid_codec   *codec;
    pjmedia_vid_port    *rdr_port;
    pj_uint8_t          *enc_buf;
    pj_size_t            enc_buf_size;
    pj_uint8_t          *pack_buf;
    pj_size_t            pack_buf_size;
} codec_port_data_t;

static pj_status_t codec_on_event(pjmedia_event *event,
                                  void *user_data)
{
    codec_port_data_t *port_data = (codec_port_data_t*)user_data;

    if (event->type == PJMEDIA_EVENT_FMT_CHANGED) {
        pjmedia_vid_codec *codec = port_data->codec;
        pjmedia_vid_codec_param codec_param;
        pj_status_t status;

        status = pjmedia_vid_codec_get_param(codec, &codec_param);
        if (status != PJ_SUCCESS)
            return status;

        status = pjmedia_vid_dev_stream_set_cap(
                        pjmedia_vid_port_get_stream(port_data->rdr_port),
                        PJMEDIA_VID_DEV_CAP_FORMAT,
                        &codec_param.dec_fmt);
        if (status != PJ_SUCCESS)
            return status;
    }

    return PJ_SUCCESS;
}

static pj_status_t codec_put_frame(pjmedia_port *port,
                                   pjmedia_frame *frame)
{
    enum { MAX_PACKETS = 50 };
    codec_port_data_t *port_data = (codec_port_data_t*)port->port_data.pdata;
    pj_status_t status;
    pjmedia_vid_codec *codec = port_data->codec;
    unsigned enc_cnt = 0;
    pj_uint8_t *enc_buf;
    unsigned enc_size_left;
    pjmedia_frame enc_frames[MAX_PACKETS];
    pj_bool_t has_more = PJ_FALSE;

    enc_buf = port_data->enc_buf;
    enc_size_left = (unsigned)port_data->enc_buf_size;

    /*
     * Encode
     */
    enc_frames[enc_cnt].buf = enc_buf;
    enc_frames[enc_cnt].size = enc_size_left;

    status = pjmedia_vid_codec_encode_begin(codec, NULL, frame, enc_size_left,
                                            &enc_frames[enc_cnt], &has_more);
    if (status != PJ_SUCCESS) goto on_error;

    enc_buf += enc_frames[enc_cnt].size;
    enc_size_left -= (unsigned)enc_frames[enc_cnt].size;

    ++enc_cnt;
    while (has_more) {
        enc_frames[enc_cnt].buf = enc_buf;
        enc_frames[enc_cnt].size = enc_size_left;

        status = pjmedia_vid_codec_encode_more(codec, enc_size_left,
                                                &enc_frames[enc_cnt],
                                                &has_more);
        if (status != PJ_SUCCESS)
            break;

        enc_buf += enc_frames[enc_cnt].size;
        enc_size_left -= (unsigned)enc_frames[enc_cnt].size;

        ++enc_cnt;

        if (enc_cnt >= MAX_PACKETS) {
            assert(!"Too many packets!");
            break;
        }
    }

    /*
     * Decode
     */
    status = pjmedia_vid_codec_decode(codec, enc_cnt, enc_frames,
                                      (unsigned)frame->size, frame);
    if (status != PJ_SUCCESS) goto on_error;

    /* Display */
    status = pjmedia_port_put_frame(
                        pjmedia_vid_port_get_passive_port(port_data->rdr_port),
                        frame);
    if (status != PJ_SUCCESS) goto on_error;

    return PJ_SUCCESS;

on_error:
    pj_perror(3, THIS_FILE, status, "codec_put_frame() error");
    return status;
}

static const char* dump_codec_info(const pjmedia_vid_codec_info *info)
{
    static char str[80];
    unsigned i;
    char *p = str;

    /* Raw format ids */
    for (i=0; (i<info->dec_fmt_id_cnt) && (p-str+5<(int)sizeof(str)); ++i) {
        pj_memcpy(p, &info->dec_fmt_id[i], 4);
        p += 4;
        *p++ = ' ';
    }
    *p = '\0';

    return str;
}

static int enum_codecs()
{
    unsigned i, cnt;
    pjmedia_vid_codec_info info[PJMEDIA_CODEC_MGR_MAX_CODECS];
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  codec enums"));
    cnt = PJ_ARRAY_SIZE(info);
    status = pjmedia_vid_codec_mgr_enum_codecs(NULL, &cnt, info, NULL);
    if (status != PJ_SUCCESS)
        return 100;

    for (i = 0; i < cnt; ++i) {
        PJ_LOG(3, (THIS_FILE, "  %-16.*s %c%c %s",
                   (int)info[i].encoding_name.slen, info[i].encoding_name.ptr,
                   (info[i].dir & PJMEDIA_DIR_ENCODING? 'E' : ' '),
                   (info[i].dir & PJMEDIA_DIR_DECODING? 'D' : ' '),
                   dump_codec_info(&info[i])));
    }

    return PJ_SUCCESS;
}

static int encode_decode_test(pj_pool_t *pool, const char *codec_id,
                              pjmedia_vid_packing packing)
{
    const pj_str_t port_name = {"codec", 5};

    pjmedia_vid_codec *codec=NULL;
    pjmedia_port codec_port;
    codec_port_data_t codec_port_data;
    pjmedia_vid_codec_param codec_param;
    const pjmedia_vid_codec_info *codec_info;
    const char *packing_name;
    pjmedia_vid_dev_index cap_idx, rdr_idx;
    pjmedia_vid_port *capture=NULL, *renderer=NULL;
    pjmedia_vid_port_param vport_param;
    pjmedia_video_format_detail *vfd;
    char codec_name[5];
    pj_status_t status;
    int rc = 0;
    unsigned i, count;

    switch (packing) {
    case PJMEDIA_VID_PACKING_PACKETS:
        packing_name = "framed";
        break;
    case PJMEDIA_VID_PACKING_WHOLE:
        packing_name = "whole";
        break;
    default:
        packing_name = "unknown";
        break;
    }

    PJ_LOG(3, (THIS_FILE, "  encode decode test: codec=%s, packing=%s",
               codec_id, packing_name));

    /* Lookup codec */
    {
        pj_str_t codec_id_st;
        unsigned info_cnt = 1;

        /* Lookup codec */
        pj_cstr(&codec_id_st, codec_id);
        status = pjmedia_vid_codec_mgr_find_codecs_by_id(NULL, &codec_id_st, 
                                                         &info_cnt, 
                                                         &codec_info, NULL);
        if (status != PJ_SUCCESS) {
            rc = 205; goto on_return;
        }
    }


#if CAPTURE_DEV == -1
    /* Lookup colorbar source */
    status = pjmedia_vid_dev_lookup("Colorbar", "Colorbar generator", &cap_idx);
    if (status != PJ_SUCCESS) {
        rc = 206; goto on_return;
    }
#elif CAPTURE_DEV == -2
    /* Lookup any first non-colorbar source */
    {
        unsigned i, cnt;
        pjmedia_vid_dev_info info;

        cap_idx = -1;
        cnt = pjmedia_vid_dev_count();
        for (i = 0; i < cnt; ++i) {
            status = pjmedia_vid_dev_get_info(i, &info);
            if (status != PJ_SUCCESS) {
                rc = 206; goto on_return;
            }
            if (info.dir & PJMEDIA_DIR_CAPTURE && 
                pj_ansi_stricmp(info.driver, "Colorbar"))
            {
                cap_idx = i;
                break;
            }
        }

        if (cap_idx == -1) {
            status = PJ_ENOTFOUND;
            rc = 206; goto on_return;
        }
    }
#else
    cap_idx = CAPTURE_DEV;
#endif

    /* Lookup renderer */
    rdr_idx = PJMEDIA_VID_INVALID_DEV;
    count = pjmedia_vid_dev_count();
    for (i = 0; i < count; ++i) {
        pjmedia_vid_dev_info cdi;

        status = pjmedia_vid_dev_get_info(i, &cdi);
        if (status != PJ_SUCCESS) {
            rc = 211;
            goto on_return;
        }

        /* Only interested with render device */
        if ((cdi.dir & PJMEDIA_DIR_RENDER) != 0) {
            rdr_idx = i;
            break;
        }
    }
    if (rdr_idx == PJMEDIA_VID_INVALID_DEV) {
        PJ_LOG(3, (THIS_FILE, "Unable to find renderer device"));
        /* We may be on a machine that doesn't have access to a renderer
         * device, don't fail the test.
         */
        rc = 0; goto on_return;
    }

    /* Prepare codec */
    {
        pj_str_t codec_id_st;
        unsigned info_cnt = 1;        

        /* Lookup codec */
        pj_cstr(&codec_id_st, codec_id);
        status = pjmedia_vid_codec_mgr_find_codecs_by_id(NULL, &codec_id_st, 
                                                         &info_cnt, 
                                                         &codec_info, NULL);
        if (status != PJ_SUCCESS) {
            rc = 245; goto on_return;
        }
        status = pjmedia_vid_codec_mgr_get_default_param(NULL, codec_info,
                                                         &codec_param);
        if (status != PJ_SUCCESS) {
            rc = 246; goto on_return;
        }

        codec_param.packing = packing;

        /* Don't apply SDP fmtp */
        codec_param.ignore_fmtp = PJ_TRUE;

        /* Open codec */
        status = pjmedia_vid_codec_mgr_alloc_codec(NULL, codec_info,
                                                   &codec);
        if (status != PJ_SUCCESS) {
            rc = 250; goto on_return;
        }

        status = pjmedia_vid_codec_init(codec, pool);
        if (status != PJ_SUCCESS) {
            rc = 251; goto on_return;
        }

        status = pjmedia_vid_codec_open(codec, &codec_param);
        if (status != PJ_SUCCESS) {
            rc = 252; goto on_return;
        }

        /* After opened, codec will update the param, let's sync encoder & 
         * decoder format detail.
         */
        codec_param.dec_fmt.det = codec_param.enc_fmt.det;

        /* Subscribe to codec events */
        pjmedia_event_subscribe(NULL, &codec_on_event, &codec_port_data,
                                codec);
    }

    pjmedia_vid_port_param_default(&vport_param);

    /* Create capture, set it to active (master) */
    status = pjmedia_vid_dev_default_param(pool, cap_idx,
                                           &vport_param.vidparam);
    if (status != PJ_SUCCESS) {
        rc = 220; goto on_return;
    }
    pjmedia_format_copy(&vport_param.vidparam.fmt, &codec_param.dec_fmt);
    vport_param.vidparam.dir = PJMEDIA_DIR_CAPTURE;
    vport_param.active = PJ_TRUE;

    if (vport_param.vidparam.fmt.detail_type != PJMEDIA_FORMAT_DETAIL_VIDEO) {
        rc = 221; goto on_return;
    }

    vfd = pjmedia_format_get_video_format_detail(&vport_param.vidparam.fmt,
                                                 PJ_TRUE);
    if (vfd == NULL) {
        rc = 225; goto on_return;
    }

    status = pjmedia_vid_port_create(pool, &vport_param, &capture);
    if (status != PJ_SUCCESS) {
        rc = 226; goto on_return;
    }

    /* Create renderer, set it to passive (slave)  */
    vport_param.active = PJ_FALSE;
    vport_param.vidparam.dir = PJMEDIA_DIR_RENDER;
    vport_param.vidparam.rend_id = rdr_idx;
    vport_param.vidparam.disp_size = vfd->size;

    status = pjmedia_vid_port_create(pool, &vport_param, &renderer);
    if (status != PJ_SUCCESS) {
        rc = 230; goto on_return;
    }

    /* Init codec port */
    pj_bzero(&codec_port, sizeof(codec_port));
    status = pjmedia_port_info_init2(&codec_port.info, &port_name, 0x1234,
                                     PJMEDIA_DIR_ENCODING, 
                                     &codec_param.dec_fmt);
    if (status != PJ_SUCCESS) {
        rc = 260; goto on_return;
    }

    codec_port_data.codec = codec;
    codec_port_data.rdr_port = renderer;
    codec_port_data.enc_buf_size = codec_param.dec_fmt.det.vid.size.w *
                                   codec_param.dec_fmt.det.vid.size.h * 4;
    codec_port_data.enc_buf = pj_pool_alloc(pool, 
                                            codec_port_data.enc_buf_size);
    codec_port_data.pack_buf_size = codec_port_data.enc_buf_size;
    codec_port_data.pack_buf = pj_pool_alloc(pool, 
                                             codec_port_data.pack_buf_size);

    codec_port.put_frame = &codec_put_frame;
    codec_port.port_data.pdata = &codec_port_data;

    /* Connect capture to codec port */
    status = pjmedia_vid_port_connect(capture,
                                      &codec_port,
                                      PJ_FALSE);
    if (status != PJ_SUCCESS) {
        rc = 270; goto on_return;
    }

    PJ_LOG(3, (THIS_FILE, "    starting codec test: %s<->%.*s %dx%d",
        pjmedia_fourcc_name(codec_param.dec_fmt.id, codec_name),
        (int)codec_info->encoding_name.slen,
        codec_info->encoding_name.ptr,
        codec_param.dec_fmt.det.vid.size.w,
        codec_param.dec_fmt.det.vid.size.h
        ));

    /* Start streaming.. */
    status = pjmedia_vid_port_start(renderer);
    if (status != PJ_SUCCESS) {
        rc = 275; goto on_return;
    }
    status = pjmedia_vid_port_start(capture);
    if (status != PJ_SUCCESS) {
        rc = 280; goto on_return;
    }

    /* Sleep while the video is being displayed... */
    pj_thread_sleep(10000);

on_return:
    if (status != PJ_SUCCESS) {
        PJ_PERROR(3, (THIS_FILE, status, "  error"));
    }
    if (capture)
        pjmedia_vid_port_stop(capture);
    if (renderer)
        pjmedia_vid_port_stop(renderer);
    if (capture)
        pjmedia_vid_port_destroy(capture);
    if (renderer)
        pjmedia_vid_port_destroy(renderer);
    if (codec) {
        pjmedia_event_unsubscribe(NULL, &codec_on_event, &codec_port_data,
                                  codec);
        pjmedia_vid_codec_close(codec);
        pjmedia_vid_codec_mgr_dealloc_codec(NULL, codec);
    }

    return rc;
}

#if PJMEDIA_HAS_FFMPEG_CODEC_H264
/* Open the ffmpeg H264 decoder with "sprop-parameter-sets" in the remote
 * fmtp, then decode an IDR slice that carries no SPS/PPS of its own. It
 * only decodes when the parameter sets reached the decoder as extradata.
 */
static int h264_sprop_test(pj_pool_t *pool)
{
    /* One I_16x16 macroblock, for the 16x16 baseline SPS/PPS in the fmtp */
    static const pj_uint8_t idr[] = { 0x65, 0x88, 0x84, 0x93, 0xc0 };
    char id[32];
    pj_str_t codec_id;
    const pjmedia_vid_codec_info *info;
    unsigned cnt = 1;
    pjmedia_vid_codec_param param;
    pjmedia_vid_codec *codec = NULL;
    pj_bool_t opened = PJ_FALSE;
    pjmedia_frame pkt, out;
    unsigned out_size;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  H264 sprop-parameter-sets decoder test"));

    pj_ansi_snprintf(id, sizeof(id), "H264/%d", PJMEDIA_RTP_PT_H264_RSV3);
    codec_id = pj_str(id);
    status = pjmedia_vid_codec_mgr_find_codecs_by_id(NULL, &codec_id, &cnt,
                                                     &info, NULL);
    if (status != PJ_SUCCESS || (info->dir & PJMEDIA_DIR_DECODING) == 0) {
        PJ_LOG(3, (THIS_FILE, "    ffmpeg H264 decoder not available"));
        return 0;
    }

    status = pjmedia_vid_codec_mgr_get_default_param(NULL, info, &param);
    if (status != PJ_SUCCESS)
        return 300;

    param.dir = PJMEDIA_DIR_DECODING;
    param.packing = PJMEDIA_VID_PACKING_PACKETS;
    param.enc_fmtp.cnt = 2;
    param.enc_fmtp.param[0].name = pj_str("profile-level-id");
    param.enc_fmtp.param[0].val = pj_str("42c00a");
    param.enc_fmtp.param[1].name = pj_str("sprop-parameter-sets");
    param.enc_fmtp.param[1].val = pj_str("Z0LACtp5,aM44gA==");

    status = pjmedia_vid_codec_mgr_alloc_codec(NULL, info, &codec);
    if (status != PJ_SUCCESS)
        return 310;

    status = pjmedia_vid_codec_init(codec, pool);
    if (status != PJ_SUCCESS) {
        rc = 320; goto on_return;
    }

    /* On failure open() has already closed the codec */
    status = pjmedia_vid_codec_open(codec, &param);
    if (status != PJ_SUCCESS) {
        rc = 330; goto on_return;
    }
    opened = PJ_TRUE;

    out_size = param.dec_fmt.det.vid.size.w *
               param.dec_fmt.det.vid.size.h * 4;
    pj_bzero(&pkt, sizeof(pkt));
    pkt.type = PJMEDIA_FRAME_TYPE_VIDEO;
    pkt.buf = (void*)idr;
    pkt.size = sizeof(idr);
    pj_bzero(&out, sizeof(out));
    out.buf = pj_pool_alloc(pool, out_size);

    status = pjmedia_vid_codec_decode(codec, 1, &pkt, out_size, &out);
    if (status != PJ_SUCCESS) {
        rc = 340; goto on_return;
    }
    if (out.type != PJMEDIA_FRAME_TYPE_VIDEO || out.size == 0) {
        rc = 350; goto on_return;
    }

    /* The picture size can only have come from the sprop SPS */
    status = pjmedia_vid_codec_get_param(codec, &param);
    if (status != PJ_SUCCESS) {
        rc = 360; goto on_return;
    }
    if (param.dec_fmt.det.vid.size.w != 16 ||
        param.dec_fmt.det.vid.size.h != 16)
    {
        rc = 370; goto on_return;
    }

on_return:
    if (status != PJ_SUCCESS) {
        PJ_PERROR(3, (THIS_FILE, status, "    error"));
    }
    if (opened)
        pjmedia_vid_codec_close(codec);
    pjmedia_vid_codec_mgr_dealloc_codec(NULL, codec);

    return rc;
}
#endif /* PJMEDIA_HAS_FFMPEG_CODEC_H264 */

/* An fmtp without profile-level-id must parse the same as one that carries
 * PJMEDIA_H264_DEFAULT_PROFILE_LEVEL_ID, and an explicit profile-level-id
 * must still win over the default.
 */
static int h264_default_profile_test(void)
{
    pjmedia_codec_fmtp fmtp;
    pjmedia_vid_codec_h264_fmtp parsed, expected;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  H264 default profile-level-id test (%s)",
               PJMEDIA_H264_DEFAULT_PROFILE_LEVEL_ID));

    pj_bzero(&fmtp, sizeof(fmtp));
    fmtp.cnt = 1;
    fmtp.param[0].name = pj_str("profile-level-id");
    fmtp.param[0].val = pj_str((char*)PJMEDIA_H264_DEFAULT_PROFILE_LEVEL_ID);
    status = pjmedia_vid_codec_h264_parse_fmtp(&fmtp, &expected);
    if (status != PJ_SUCCESS)
        return -500;

    /* No profile-level-id at all */
    pj_bzero(&fmtp, sizeof(fmtp));
    status = pjmedia_vid_codec_h264_parse_fmtp(&fmtp, &parsed);
    if (status != PJ_SUCCESS)
        return -510;
    if (parsed.profile_idc != expected.profile_idc ||
        parsed.profile_iop != expected.profile_iop ||
        parsed.level != expected.level ||
        parsed.max_fs != expected.max_fs)
    {
        return -520;
    }

    /* An explicit profile-level-id (Level 3.1) overrides the default */
    fmtp.cnt = 1;
    fmtp.param[0].name = pj_str("profile-level-id");
    fmtp.param[0].val = pj_str("42E01F");
    status = pjmedia_vid_codec_h264_parse_fmtp(&fmtp, &parsed);
    if (status != PJ_SUCCESS)
        return -530;
    if (parsed.profile_idc != 0x42 || parsed.level != 31)
        return -540;

    return 0;
}

/* "sprop-parameter-sets" that does not fit in the parameter set buffer
 * must be rejected.
 */
static int h264_sprop_size_test(void)
{
    /* Decodes to 253 bytes, filling the buffer with the 3-byte start code */
    enum { FULL_LEN = 338 };
    pjmedia_codec_fmtp fmtp;
    pjmedia_vid_codec_h264_fmtp parsed;
    char val[FULL_LEN + 5];
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  H264 sprop-parameter-sets size test"));

    pj_memset(val, 'A', sizeof(val));
    pj_bzero(&fmtp, sizeof(fmtp));
    fmtp.cnt = 1;
    fmtp.param[0].name = pj_str("sprop-parameter-sets");
    fmtp.param[0].val.ptr = val;

    /* Fills the buffer exactly */
    fmtp.param[0].val.slen = FULL_LEN;
    status = pjmedia_vid_codec_h264_parse_fmtp(&fmtp, &parsed);
    if (status != PJ_SUCCESS)
        return -600;
    if (parsed.sprop_param_sets_len != sizeof(parsed.sprop_param_sets))
        return -610;

    /* One byte too long */
    fmtp.param[0].val.slen = FULL_LEN + 1;
    status = pjmedia_vid_codec_h264_parse_fmtp(&fmtp, &parsed);
    if (status != PJMEDIA_SDP_EINFMTP)
        return -620;

    /* Another parameter set after a full buffer */
    val[FULL_LEN] = ',';
    fmtp.param[0].val.slen = FULL_LEN + 5;
    status = pjmedia_vid_codec_h264_parse_fmtp(&fmtp, &parsed);
    if (status != PJMEDIA_SDP_EINFMTP)
        return -630;

    return 0;
}

/* A received H.264 payload that does not fit in the bitstream buffer
 * must be rejected, for each packet type.
 */
static int h264_unpacketize_size_test(pj_pool_t *pool)
{
    enum { BUF_LEN = 64 };
    pjmedia_h264_packetizer *pktz;
    pj_uint8_t payload[BUF_LEN];
    pj_uint8_t bits[BUF_LEN];
    unsigned pos;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  H264 unpacketize buffer size test"));

    status = pjmedia_h264_packetizer_create(pool, NULL, &pktz);
    if (status != PJ_SUCCESS)
        return -700;

    pj_memset(payload, 0x11, sizeof(payload));

    /* Single NAL unit (IDR): exact fit with the 3-byte start code */
    payload[0] = 0x65;
    pos = 0;
    status = pjmedia_h264_unpacketize(pktz, payload, BUF_LEN - 3,
                                      bits, BUF_LEN, &pos);
    if (status != PJ_SUCCESS || pos != BUF_LEN)
        return -710;

    /* One byte too long */
    pos = 0;
    status = pjmedia_h264_unpacketize(pktz, payload, BUF_LEN - 2,
                                      bits, BUF_LEN, &pos);
    if (status != PJ_ETOOSMALL || pos != 0)
        return -720;

    /* STAP-A with one NAL unit, too long */
    payload[0] = 0x18;
    payload[1] = 0;
    payload[2] = BUF_LEN - 32 + 1 - 3;
    payload[3] = 0x65;
    pos = 0;
    status = pjmedia_h264_unpacketize(pktz, payload, BUF_LEN - 32 + 1,
                                      bits, BUF_LEN, &pos);
    if (status != PJ_ETOOSMALL || pos != 0)
        return -730;

    /* FU-A start fragment, too long */
    payload[0] = 0x7C;
    payload[1] = 0x85;
    pos = 0;
    status = pjmedia_h264_unpacketize(pktz, payload, BUF_LEN - 2,
                                      bits, BUF_LEN, &pos);
    if (status != PJ_ETOOSMALL || pos != 0)
        return -740;

    return 0;
}

/* An out-of-range "max-fs" must not make the resolution that the
 * apply_fmtp() functions derive from it wrap.
 */
static int vpx_max_fs_test(void)
{
    /* 0x20000000 and above overflow max-fs * 8, the last one also
     * overflows a 32-bit parse of max-fs itself
     */
    static const char *out_of_range[] = { "536870912", "536870913",
                                          "4294967295", "4294967304" };
    pjmedia_codec_fmtp fmtp;
    pjmedia_vid_codec_vpx_fmtp parsed;
    unsigned i, in_range_res;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  VPX max-fs range test"));

    pj_bzero(&fmtp, sizeof(fmtp));
    fmtp.cnt = 1;
    fmtp.param[0].name = pj_str("max-fs");

    /* 1080p, well within range */
    fmtp.param[0].val = pj_str("8160");
    status = pjmedia_vid_codec_vpx_parse_fmtp(&fmtp, &parsed);
    if (status != PJ_SUCCESS)
        return -640;
    if (parsed.max_fs != 8160)
        return -650;
    in_range_res = pj_isqrt(parsed.max_fs * 8) * 16;

    /* A larger max-fs must not derive a smaller resolution */
    for (i = 0; i < PJ_ARRAY_SIZE(out_of_range); ++i) {
        fmtp.param[0].val = pj_str((char*)out_of_range[i]);
        status = pjmedia_vid_codec_vpx_parse_fmtp(&fmtp, &parsed);
        if (status != PJ_SUCCESS)
            return -660;
        if (pj_isqrt(parsed.max_fs * 8) * 16 < in_range_res)
            return -670;
    }

    return 0;
}

/* The encoding size that pjmedia_vid_codec_vpx_apply_fmtp() scales down
 * for the remote's "max-fs" must stay even, as I420 needs.
 */
static int vpx_max_fs_size_test(void)
{
    static const pjmedia_rect_size sizes[] = {
        {720, 480}, {1280, 720}, {1920, 1080}, {352, 288}, {1280, 2}
    };
    unsigned i, max_fs;

    PJ_LOG(3, (THIS_FILE, "  VPX max-fs size test"));

    for (i = 0; i < PJ_ARRAY_SIZE(sizes); ++i) {
        for (max_fs = 1; max_fs <= 400; ++max_fs) {
            unsigned max_res = pj_isqrt(max_fs * 8) * 16;
            pjmedia_vid_codec_param param;
            pjmedia_rect_size *size;
            char val[16];

            pj_bzero(&param, sizeof(param));
            param.dir = PJMEDIA_DIR_ENCODING;
            pjmedia_format_init_video(&param.enc_fmt, PJMEDIA_FORMAT_VP8,
                                      sizes[i].w, sizes[i].h, 30, 1);
            pj_ansi_snprintf(val, sizeof(val), "%u", max_fs);
            param.enc_fmtp.cnt = 1;
            param.enc_fmtp.param[0].name = pj_str("max-fs");
            param.enc_fmtp.param[0].val = pj_str(val);

            if (pjmedia_vid_codec_vpx_apply_fmtp(&param) != PJ_SUCCESS)
                return -680;

            size = &param.enc_fmt.det.vid.size;
            if ((size->w & 1) || (size->h & 1) || size->w < 2 || size->h < 2)
            {
                PJ_LOG(3, (THIS_FILE, "  %ux%u, max-fs %u: %ux%u",
                           sizes[i].w, sizes[i].h, max_fs, size->w,
                           size->h));
                return -690;
            }
            if ((size->w != sizes[i].w || size->h != sizes[i].h) &&
                (size->w > PJ_MAX(max_res, 2) || size->h > PJ_MAX(max_res, 2)))
            {
                return -700;
            }
        }
    }

    return 0;
}

#if PJMEDIA_HAS_VPX_CODEC && PJMEDIA_HAS_VPX_CODEC_VP8
typedef struct vp8_loss_test_data
{
    unsigned keyframe_missing;
} vp8_loss_test_data;

static pj_status_t vp8_loss_test_on_event(pjmedia_event *event,
                                          void *user_data)
{
    vp8_loss_test_data *data = (vp8_loss_test_data*)user_data;

    if (event->type == PJMEDIA_EVENT_KEYFRAME_MISSING)
        data->keyframe_missing++;

    return PJ_SUCCESS;
}

/* Encode one picture and collect the packets it produces. */
static pj_status_t vp8_encode_frame(pjmedia_vid_codec *codec,
                                    const pjmedia_frame *input,
                                    pj_bool_t force_keyframe,
                                    pj_uint8_t *buf, unsigned buf_size,
                                    pjmedia_frame *packets,
                                    unsigned max_packets,
                                    unsigned *p_cnt)
{
    pjmedia_vid_encode_opt opt;
    pj_bool_t has_more = PJ_FALSE;
    pj_uint8_t *p = buf;
    unsigned left = buf_size;
    unsigned cnt = 0;
    pj_status_t status;

    pj_bzero(&opt, sizeof(opt));
    opt.force_keyframe = force_keyframe;

    packets[cnt].buf = p;
    packets[cnt].size = left;
    packets[cnt].type = PJMEDIA_FRAME_TYPE_VIDEO;
    packets[cnt].timestamp = input->timestamp;

    status = pjmedia_vid_codec_encode_begin(codec, &opt, input, left,
                                            &packets[cnt], &has_more);
    if (status != PJ_SUCCESS)
        return status;

    /* The encoder dropped the frame (rate control). */
    if (packets[cnt].size == 0)
        return PJMEDIA_CODEC_EFAILED;

    p += packets[cnt].size;
    left -= (unsigned)packets[cnt].size;
    ++cnt;

    while (has_more) {
        if (cnt >= max_packets)
            return PJMEDIA_CODEC_EFRMTOOSHORT;

        packets[cnt].buf = p;
        packets[cnt].size = left;
        packets[cnt].type = PJMEDIA_FRAME_TYPE_VIDEO;
        packets[cnt].timestamp = input->timestamp;

        status = pjmedia_vid_codec_encode_more(codec, left, &packets[cnt],
                                                &has_more);
        if (status != PJ_SUCCESS)
            return status;

        p += packets[cnt].size;
        left -= (unsigned)packets[cnt].size;
        ++cnt;
    }

    *p_cnt = cnt;
    return PJ_SUCCESS;
}

/* A frame that loses its tail must produce no picture and one
 * KEYFRAME_MISSING event; following pictures are held back until a
 * keyframe arrives, then normal output resumes. A later frame cut short
 * is flagged corrupt by libvpx and starts the hold again.
 */
static int vp8_loss_test(pj_pool_t *pool)
{
    enum { MAX_PACKETS = 50, ENC_BUF_SIZE = 256 * 1024, SEQ_LEN = 8 };
    static const pjmedia_frame_type expect_type[SEQ_LEN] = {
        PJMEDIA_FRAME_TYPE_VIDEO, PJMEDIA_FRAME_TYPE_VIDEO,
        PJMEDIA_FRAME_TYPE_NONE,  PJMEDIA_FRAME_TYPE_NONE,
        PJMEDIA_FRAME_TYPE_VIDEO, PJMEDIA_FRAME_TYPE_VIDEO,
        PJMEDIA_FRAME_TYPE_NONE,  PJMEDIA_FRAME_TYPE_NONE
    };
    static const unsigned expect_events[SEQ_LEN] = { 0, 0, 1, 1, 1, 1, 1, 1 };
    pj_str_t codec_id_st;
    const pjmedia_vid_codec_info *codec_info;
    unsigned info_cnt = 1;
    pjmedia_vid_codec_param param;
    pjmedia_vid_codec *codec = NULL;
    vp8_loss_test_data ev_data;
    pj_bool_t opened = PJ_FALSE, subscribed = PJ_FALSE;
    pjmedia_frame in_frame, out_frame, lost_frame;
    pjmedia_frame packets[MAX_PACKETS];
    pj_uint8_t *in_buf, *enc_buf, *out_buf;
    unsigned in_size, out_size, enc_cnt, i;
    pj_uint32_t ts;
    int rc = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  VP8 packet-loss decoder test"));

    pj_bzero(&ev_data, sizeof(ev_data));
    pj_cstr(&codec_id_st, "vp8");
    status = pjmedia_vid_codec_mgr_find_codecs_by_id(NULL, &codec_id_st,
                                                     &info_cnt, &codec_info,
                                                     NULL);
    if (status != PJ_SUCCESS || info_cnt == 0 ||
        (codec_info->dir & PJMEDIA_DIR_DECODING) == 0)
    {
        PJ_LOG(3, (THIS_FILE, "    VP8 codec not available"));
        return 0;
    }

    status = pjmedia_vid_codec_mgr_get_default_param(NULL, codec_info,
                                                     &param);
    if (status != PJ_SUCCESS)
        return 460;

    param.packing = PJMEDIA_VID_PACKING_PACKETS;
    param.ignore_fmtp = PJ_TRUE;
    param.enc_fmt.det.vid.avg_bps = 2000000;
    param.enc_fmt.det.vid.max_bps = 2000000;

    status = pjmedia_vid_codec_mgr_alloc_codec(NULL, codec_info, &codec);
    if (status != PJ_SUCCESS)
        return 470;

    status = pjmedia_vid_codec_init(codec, pool);
    if (status != PJ_SUCCESS) {
        rc = 480; goto on_return;
    }

    status = pjmedia_vid_codec_open(codec, &param);
    if (status != PJ_SUCCESS) {
        rc = 490; goto on_return;
    }
    opened = PJ_TRUE;

    status = pjmedia_vid_codec_get_param(codec, &param);
    if (status != PJ_SUCCESS) {
        rc = 500; goto on_return;
    }

    in_size = param.enc_fmt.det.vid.size.w *
              param.enc_fmt.det.vid.size.h * 3 / 2;
    out_size = in_size;
    in_buf = pj_pool_alloc(pool, in_size);
    enc_buf = pj_pool_alloc(pool, ENC_BUF_SIZE);
    out_buf = pj_pool_alloc(pool, out_size);

    status = pjmedia_event_subscribe(NULL, &vp8_loss_test_on_event, &ev_data,
                                     codec);
    if (status != PJ_SUCCESS) {
        rc = 510; goto on_return;
    }
    subscribed = PJ_TRUE;

    ts = 0;
    for (i = 0; i < SEQ_LEN; ++i) {
        /* A shifting luma gradient keeps frames compressible but not
         * static; chroma stays neutral.
         */
        {
            unsigned w = param.enc_fmt.det.vid.size.w;
            unsigned h = param.enc_fmt.det.vid.size.h;
            unsigned x, y;
            pj_uint8_t *p = in_buf;

            for (y = 0; y < h; ++y) {
                for (x = 0; x < w; ++x)
                    *p++ = (pj_uint8_t)(x + y + i * 13);
            }
            pj_memset(in_buf + w * h, 128, w * h / 2);
        }

        pj_bzero(&in_frame, sizeof(in_frame));
        in_frame.type = PJMEDIA_FRAME_TYPE_VIDEO;
        in_frame.buf = in_buf;
        in_frame.size = in_size;
        in_frame.timestamp.u64 = ts;
        ts += 3000;

        status = vp8_encode_frame(codec, &in_frame, i == 4, enc_buf,
                                  ENC_BUF_SIZE, packets, MAX_PACKETS,
                                  &enc_cnt);
        if (status != PJ_SUCCESS) {
            rc = 520 + (int)i; goto on_return;
        }

        pj_bzero(&out_frame, sizeof(out_frame));
        out_frame.buf = out_buf;
        out_frame.size = out_size;

        if (i == 2) {
            /* A surviving packet too short to unpacketize makes the
             * decoder treat the frame's input as lost.
             */
            lost_frame = packets[0];
            lost_frame.size = 1;
            status = pjmedia_vid_codec_decode(codec, 1, &lost_frame,
                                              out_size, &out_frame);
        } else {
            /* A frame cut short decodes, but libvpx flags it as corrupt. */
            if (i == 6)
                packets[enc_cnt - 1].size /= 2;
            status = pjmedia_vid_codec_decode(codec, enc_cnt, packets,
                                              out_size, &out_frame);
        }
        if (status != PJ_SUCCESS) {
            rc = 540 + (int)i; goto on_return;
        }

        if (out_frame.type != expect_type[i] ||
            ev_data.keyframe_missing != expect_events[i])
        {
            PJ_LOG(3, (THIS_FILE, "    step %u: got type=%d "
                       "keyframe_missing=%u", i, out_frame.type,
                       ev_data.keyframe_missing));
            rc = 560 + (int)i; goto on_return;
        }
    }

on_return:
    if (status != PJ_SUCCESS)
        PJ_PERROR(3, (THIS_FILE, status, "    error"));
    if (subscribed)
        pjmedia_event_unsubscribe(NULL, &vp8_loss_test_on_event, &ev_data,
                                  codec);
    if (opened)
        pjmedia_vid_codec_close(codec);
    pjmedia_vid_codec_mgr_dealloc_codec(NULL, codec);

    return rc;
}
#endif /* PJMEDIA_HAS_VPX_CODEC && PJMEDIA_HAS_VPX_CODEC_VP8 */

#if PJMEDIA_HAS_FFMPEG_VID_CODEC
/* A 33x17 red JPEG with 4:2:0 chroma, without Huffman tables (the decoder
 * has the default ones)
 */
static const pj_uint8_t odd_size_jpeg[] = {
    0xff, 0xd8, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x08, 0x3e, 0x3e, 0x49, 0x3e,
    0x49, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x64, 0x5d, 0x64, 0x68, 0x68,
    0x68, 0x64, 0x64, 0x64, 0x64, 0x68, 0x68, 0x68, 0x70, 0x70, 0x70, 0x83,
    0x83, 0x83, 0x70, 0x70, 0x70, 0x68, 0x68, 0x70, 0x70, 0x7c, 0x7c, 0x83,
    0x83, 0x8f, 0x93, 0x8f, 0x87, 0x87, 0x83, 0x87, 0x93, 0x93, 0x9b, 0x9b,
    0x9b, 0xba, 0xba, 0xb2, 0xb2, 0xd9, 0xd9, 0xe0, 0xff, 0xff, 0xff, 0xff,
    0xc0, 0x00, 0x11, 0x08, 0x00, 0x11, 0x00, 0x21, 0x03, 0x01, 0x22, 0x00,
    0x02, 0x11, 0x00, 0x03, 0x11, 0x00, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01,
    0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xe2, 0xe8, 0xa2, 0x8a,
    0xf9, 0x33, 0xf7, 0xf0, 0xa2, 0x8a, 0x28, 0x00, 0xa2, 0x8a, 0x28, 0x00,
    0xa2, 0x8a, 0x28, 0x00, 0xa2, 0x8a, 0x28, 0x00, 0xa2, 0x8a, 0x28, 0x03,
    0xff, 0xd9
};

/* The decoder must crop a picture of an odd width and height to an even
 * size, and copy no more than that size to the output frame.
 */
static int ffmpeg_odd_size_test(pj_pool_t *pool)
{
    enum { W = 32, H = 16, IN_PAD = 256, GUARD = 64 };
    static const unsigned plane_size[] = { W * H, W * H / 4, W * H / 4 };
    static const pj_uint8_t plane_val[] = { 76, 84, 255 };
    pj_str_t codec_id = pj_str("JPEG");
    const pjmedia_vid_codec_info *info;
    const pjmedia_video_format_info *vfi;
    pjmedia_video_apply_fmt_param vafp;
    pjmedia_vid_codec_param param;
    pjmedia_vid_codec *codec = NULL;
    pj_bool_t opened = PJ_FALSE;
    pjmedia_frame in, out;
    pj_uint8_t *out_buf, *p;
    unsigned i, j, cnt = 1;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  FFmpeg odd size decoding test"));

    if (pjmedia_vid_codec_mgr_find_codecs_by_id(NULL, &codec_id, &cnt,
                                                &info, NULL) != PJ_SUCCESS)
    {
        PJ_LOG(3, (THIS_FILE, "  no JPEG decoder, skipped"));
        return 0;
    }

    /* Output buffer of the I420 size that 33x17 gets, and a guard */
    vfi = pjmedia_get_video_format_info(NULL, PJMEDIA_FORMAT_I420JPEG);
    if (!vfi)
        return -710;
    pj_bzero(&vafp, sizeof(vafp));
    vafp.size.w = 33;
    vafp.size.h = 17;
    if ((*vfi->apply_fmt)(vfi, &vafp) != PJ_SUCCESS)
        return -711;
    out_buf = (pj_uint8_t*)pj_pool_alloc(pool, vafp.framebytes + GUARD);
    pj_memset(out_buf, 0xA5, vafp.framebytes + GUARD);

    pj_bzero(&in, sizeof(in));
    in.type = PJMEDIA_FRAME_TYPE_VIDEO;
    in.size = sizeof(odd_size_jpeg);
    in.buf = pj_pool_zalloc(pool, in.size + IN_PAD);
    pj_memcpy(in.buf, odd_size_jpeg, in.size);
    pj_bzero(&out, sizeof(out));
    out.buf = out_buf;

    if (pjmedia_vid_codec_mgr_get_default_param(NULL, info, &param) !=
        PJ_SUCCESS)
    {
        return -712;
    }
    param.dir = PJMEDIA_DIR_DECODING;
    param.packing = PJMEDIA_VID_PACKING_WHOLE;
    /* Not much larger than the picture, or the decoder takes it for one
     * field of an interlaced picture
     */
    param.dec_fmt.det.vid.size.w = 20;
    param.dec_fmt.det.vid.size.h = 14;

    if (pjmedia_vid_codec_mgr_alloc_codec(NULL, info, &codec) != PJ_SUCCESS)
        return -713;
    if (pjmedia_vid_codec_init(codec, pool) != PJ_SUCCESS) {
        rc = -714; goto on_return;
    }
    if (pjmedia_vid_codec_open(codec, &param) != PJ_SUCCESS) {
        rc = -715; goto on_return;
    }
    opened = PJ_TRUE;

    status = pjmedia_vid_codec_decode(codec, 1, &in,
                                      (unsigned)vafp.framebytes, &out);
    if (status != PJ_SUCCESS) {
        app_perror(status, "  decode failed");
        rc = -720; goto on_return;
    }

    /* Nothing written past the output buffer */
    for (p = out_buf + vafp.framebytes; p < out_buf + vafp.framebytes + GUARD;
         ++p)
    {
        if (*p != 0xA5) {
            PJ_LOG(3, (THIS_FILE, "  written past the buffer, at %lu",
                       (unsigned long)(p - out_buf)));
            rc = -730; goto on_return;
        }
    }

    if (out.type != PJMEDIA_FRAME_TYPE_VIDEO || out.size != W * H * 3 / 2) {
        PJ_LOG(3, (THIS_FILE, "  decoded size %lu", (unsigned long)out.size));
        rc = -740; goto on_return;
    }

    /* Each plane in its place */
    for (i = 0, p = out_buf; i < PJ_ARRAY_SIZE(plane_size); ++i) {
        for (j = 0; j < plane_size[i]; ++j, ++p) {
            if (PJ_ABS((int)*p - (int)plane_val[i]) > 2) {
                PJ_LOG(3, (THIS_FILE, "  plane %u byte %u: %u", i, j, *p));
                rc = -750; goto on_return;
            }
        }
    }

    if (pjmedia_vid_codec_get_param(codec, &param) != PJ_SUCCESS ||
        param.dec_fmt.det.vid.size.w != W ||
        param.dec_fmt.det.vid.size.h != H)
    {
        rc = -760; goto on_return;
    }

on_return:
    if (opened)
        pjmedia_vid_codec_close(codec);
    pjmedia_vid_codec_mgr_dealloc_codec(NULL, codec);
    return rc;
}
#endif /* PJMEDIA_HAS_FFMPEG_VID_CODEC */

#if PJMEDIA_HAS_FFMPEG_VID_CODEC && PJMEDIA_HAS_FFMPEG_CODEC_VP9
/* Grey VP9 frames: a 1280x720 key frame, a 640x360 frame that only
 * updates the golden reference, a 1280x720 frame that only updates the
 * last reference, then a frame that shows the golden reference again.
 */
static const pj_uint8_t vp9_key_1280x720[] = {
    0x82, 0x49, 0x83, 0x42, 0x00, 0x4f, 0xf0, 0x2c, 0xf6, 0x4a, 0x38, 0x24,
    0x1c, 0x19, 0x6e, 0x18, 0x00, 0x18, 0x43, 0xe8, 0xbf, 0xf0, 0xe0, 0x00,
    0x00, 0x00, 0x00, 0x4f, 0x70, 0x07, 0x8d, 0xfe, 0x8c, 0xa6, 0xd7, 0x25,
    0xcf, 0x0a, 0x76, 0x5c, 0x96, 0xe7, 0x35, 0x37, 0x29, 0x2a, 0x3a, 0x86,
    0xcf, 0x5e, 0x35, 0x04, 0xbb, 0x2d, 0xcf, 0xba, 0x6e, 0x5a, 0xd4, 0x95,
    0x1d, 0xa4, 0xc0, 0xea, 0x09, 0x76, 0x5c, 0x9f, 0x94, 0xe4, 0xb5, 0xa9,
    0x2a, 0x3b, 0x49, 0x81, 0xd4, 0x12, 0xec, 0xb9, 0x3f, 0x29, 0xc9, 0x6b,
    0x52, 0x54, 0x76, 0x93, 0x03, 0xa8, 0x25, 0xd9, 0x72, 0x7e, 0x53, 0x92,
    0xd6, 0xa4, 0xa8, 0xe9, 0xbc, 0x21, 0x0e, 0x47, 0x22, 0x10, 0x80, 0x00,
    0x00, 0x00, 0x4f, 0x70, 0x07, 0x8d, 0xfe, 0x8c, 0xa6, 0xd7, 0x25, 0xcf,
    0x0a, 0x76, 0x5c, 0x96, 0xe7, 0x35, 0x37, 0x29, 0x2a, 0x3a, 0x86, 0xcf,
    0x5e, 0x35, 0x04, 0xbb, 0x2d, 0xcf, 0xba, 0x6e, 0x5a, 0xd4, 0x95, 0x1d,
    0xa4, 0xc0, 0xea, 0x09, 0x76, 0x5c, 0x9f, 0x94, 0xe4, 0xb5, 0xa9, 0x2a,
    0x3b, 0x49, 0x81, 0xd4, 0x12, 0xec, 0xb9, 0x3f, 0x29, 0xc9, 0x6b, 0x52,
    0x54, 0x76, 0x93, 0x03, 0xa8, 0x25, 0xd9, 0x72, 0x7e, 0x53, 0x92, 0xd6,
    0xa4, 0xa8, 0xe9, 0xbc, 0x21, 0x0e, 0x47, 0x22, 0x10, 0x80, 0x00, 0x00,
    0x00, 0x4f, 0x70, 0x07, 0x8d, 0xfe, 0x8c, 0xa6, 0xd7, 0x25, 0xcf, 0x0a,
    0x76, 0x5c, 0x96, 0xe7, 0x35, 0x37, 0x29, 0x2a, 0x3a, 0x86, 0xcf, 0x5e,
    0x35, 0x04, 0xbb, 0x2d, 0xcf, 0xba, 0x6e, 0x5a, 0xd4, 0x95, 0x1d, 0xa4,
    0xc0, 0xea, 0x09, 0x76, 0x5c, 0x9f, 0x94, 0xe4, 0xb5, 0xa9, 0x2a, 0x3b,
    0x49, 0x81, 0xd4, 0x12, 0xec, 0xb9, 0x3f, 0x29, 0xc9, 0x6b, 0x52, 0x54,
    0x76, 0x93, 0x03, 0xa8, 0x25, 0xd9, 0x72, 0x7e, 0x53, 0x92, 0xd6, 0xa4,
    0xa8, 0xe9, 0xbc, 0x21, 0x0e, 0x47, 0x22, 0x10, 0x80, 0x70, 0x07, 0x8d,
    0xfe, 0x8c, 0xa6, 0xd7, 0x25, 0xcf, 0x0a, 0x76, 0x5c, 0x96, 0xe7, 0x35,
    0x37, 0x29, 0x2a, 0x3a, 0x86, 0xcf, 0x5e, 0x35, 0x04, 0xbb, 0x2d, 0xcf,
    0xba, 0x6e, 0x5a, 0xd4, 0x95, 0x1d, 0xa4, 0xc0, 0xea, 0x09, 0x76, 0x5c,
    0x9f, 0x94, 0xe4, 0xb5, 0xa9, 0x2a, 0x3b, 0x49, 0x81, 0xd4, 0x12, 0xec,
    0xb9, 0x3f, 0x29, 0xc9, 0x6b, 0x52, 0x54, 0x76, 0x93, 0x03, 0xa8, 0x25,
    0xd9, 0x72, 0x7e, 0x53, 0x92, 0xd6, 0xa4, 0xa8, 0xe9, 0xbc, 0x21, 0x0e,
    0x47, 0x22, 0x10, 0x80,
};
static const pj_uint8_t vp9_golden_640x360[] = {
    0x86, 0x00, 0x80, 0x90, 0x01, 0x3f, 0x80, 0xb3, 0xa7, 0x34, 0x16, 0x28,
    0x40, 0x00, 0xc0, 0x70, 0xb8, 0xaf, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x58, 0x1a, 0xa0, 0x9c, 0x58, 0x1a, 0xa0, 0x9c,
};
static const pj_uint8_t vp9_last_1280x720[] = {
    0x86, 0x00, 0x40, 0x92, 0x9c, 0xb8, 0x57, 0xc1, 0x80, 0x02, 0x00, 0x70,
    0x69, 0x24, 0x95, 0x79, 0xd3, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x68,
    0x6c, 0x7a, 0x20, 0x00, 0x00, 0x00, 0x04, 0x68, 0x6c, 0x7a, 0x20, 0x00,
    0x00, 0x00, 0x04, 0x68, 0x6c, 0x7a, 0x20, 0x68, 0x6c, 0x7a, 0x20,
};
static const pj_uint8_t vp9_show_golden[] = {
    0x89,
};

/* The decoder must copy the frame by its own size, not by the decoder
 * context's, which still has the 1280x720 size when the golden 640x360
 * frame is shown again.
 */
static int ffmpeg_vp9_show_existing_test(pj_pool_t *pool)
{
    enum { MAX_W = 1280, MAX_H = 720, W = 640, H = 360, IN_PAD = 256 };
    static const struct {
        const pj_uint8_t *data;
        unsigned          len;
    } frames[] = {
        { vp9_key_1280x720,   sizeof(vp9_key_1280x720) },
        { vp9_golden_640x360, sizeof(vp9_golden_640x360) },
        { vp9_last_1280x720,  sizeof(vp9_last_1280x720) },
        { vp9_show_golden,    sizeof(vp9_show_golden) },
    };
    pj_str_t codec_id = pj_str("VP9");
    const pjmedia_vid_codec_info *info;
    pjmedia_vid_codec_param param;
    pjmedia_vid_codec *codec = NULL;
    pj_bool_t opened = PJ_FALSE;
    pjmedia_frame in, out;
    unsigned out_len = MAX_W * MAX_H * 3 / 2;
    pj_uint8_t *p;
    unsigned i, cnt = 1;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  FFmpeg VP9 show existing frame test"));

    if (pjmedia_vid_codec_mgr_find_codecs_by_id(NULL, &codec_id, &cnt,
                                                &info, NULL) != PJ_SUCCESS)
    {
        PJ_LOG(3, (THIS_FILE, "  no VP9 decoder, skipped"));
        return 0;
    }

    pj_bzero(&in, sizeof(in));
    in.type = PJMEDIA_FRAME_TYPE_VIDEO;
    in.buf = pj_pool_zalloc(pool, sizeof(vp9_key_1280x720) + IN_PAD);
    pj_bzero(&out, sizeof(out));
    out.buf = pj_pool_alloc(pool, out_len);

    if (pjmedia_vid_codec_mgr_get_default_param(NULL, info, &param) !=
        PJ_SUCCESS)
    {
        return -800;
    }
    param.dir = PJMEDIA_DIR_DECODING;
    param.packing = PJMEDIA_VID_PACKING_WHOLE;

    if (pjmedia_vid_codec_mgr_alloc_codec(NULL, info, &codec) != PJ_SUCCESS)
        return -801;
    if (pjmedia_vid_codec_init(codec, pool) != PJ_SUCCESS) {
        rc = -802; goto on_return;
    }
    if (pjmedia_vid_codec_open(codec, &param) != PJ_SUCCESS) {
        rc = -803; goto on_return;
    }
    opened = PJ_TRUE;

    for (i = 0; i < PJ_ARRAY_SIZE(frames); ++i) {
        pj_bzero(in.buf, sizeof(vp9_key_1280x720) + IN_PAD);
        pj_memcpy(in.buf, frames[i].data, frames[i].len);
        in.size = frames[i].len;
        status = pjmedia_vid_codec_decode(codec, 1, &in, out_len, &out);
        if (status != PJ_SUCCESS) {
            app_perror(status, "  decode failed");
            rc = -810; goto on_return;
        }
    }

    if (out.type != PJMEDIA_FRAME_TYPE_VIDEO || out.size != W * H * 3 / 2) {
        PJ_LOG(3, (THIS_FILE, "  decoded size %lu", (unsigned long)out.size));
        rc = -820; goto on_return;
    }

    for (p = (pj_uint8_t*)out.buf; p < (pj_uint8_t*)out.buf + out.size; ++p)
    {
        if (PJ_ABS((int)*p - 0x80) > 4) {
            PJ_LOG(3, (THIS_FILE, "  byte %lu: %u",
                       (unsigned long)(p - (pj_uint8_t*)out.buf), *p));
            rc = -830; goto on_return;
        }
    }

    if (pjmedia_vid_codec_get_param(codec, &param) != PJ_SUCCESS ||
        param.dec_fmt.det.vid.size.w != W ||
        param.dec_fmt.det.vid.size.h != H)
    {
        rc = -840; goto on_return;
    }

on_return:
    if (opened)
        pjmedia_vid_codec_close(codec);
    pjmedia_vid_codec_mgr_dealloc_codec(NULL, codec);
    return rc;
}
#endif /* PJMEDIA_HAS_FFMPEG_VID_CODEC && PJMEDIA_HAS_FFMPEG_CODEC_VP9 */

int vid_codec_test(void)
{
    pj_pool_t *pool;
    int rc = 0;
    pj_status_t status;
    int orig_log_level;
    
    orig_log_level = pj_log_get_level();
    pj_log_set_level(3);

    PJ_LOG(3, (THIS_FILE, "Performing video codec tests.."));

    pool = pj_pool_create(mem, "Vid codec test", 256, 256, 0);

    status = pjmedia_vid_dev_subsys_init(mem);
    if (status != PJ_SUCCESS)
        return -10;

#if PJMEDIA_HAS_VIDEO && PJMEDIA_HAS_OPENH264_CODEC
    status = pjmedia_codec_openh264_vid_init(NULL, mem);
    if (status != PJ_SUCCESS) {
        return -22;
    }
#endif

#if PJMEDIA_HAS_VIDEO && PJMEDIA_HAS_VID_TOOLBOX_CODEC
    status = pjmedia_codec_vid_toolbox_init(NULL, mem);
    if (status != PJ_SUCCESS) {
        return -23;
    }
#endif

#if PJMEDIA_HAS_VIDEO && PJMEDIA_HAS_VPX_CODEC
    status = pjmedia_codec_vpx_vid_init(NULL, mem);
    if (status != PJ_SUCCESS) {
        return -22;
    }
#endif

#if PJMEDIA_HAS_FFMPEG_VID_CODEC
    status = pjmedia_codec_ffmpeg_vid_init(NULL, mem);
    if (status != PJ_SUCCESS)
        return -20;
#endif

    rc = enum_codecs();
    if (rc != 0)
        goto on_return;

    rc = h264_default_profile_test();
    if (rc != 0)
        goto on_return;

    rc = h264_sprop_size_test();
    if (rc != 0)
        goto on_return;

    rc = h264_unpacketize_size_test(pool);
    if (rc != 0)
        goto on_return;

    rc = vpx_max_fs_test();
    if (rc != 0)
        goto on_return;

    rc = vpx_max_fs_size_test();
    if (rc != 0)
        goto on_return;

#if PJMEDIA_HAS_FFMPEG_CODEC_H264
    rc = h264_sprop_test(pool);
    if (rc != 0)
        goto on_return;
#endif

#if PJMEDIA_HAS_FFMPEG_VID_CODEC
    rc = encode_decode_test(pool, "h263-1998", PJMEDIA_VID_PACKING_WHOLE);
    if (rc != 0)
        goto on_return;

    rc = encode_decode_test(pool, "h263-1998", PJMEDIA_VID_PACKING_PACKETS);
    if (rc != 0)
        goto on_return;

    rc = ffmpeg_odd_size_test(pool);
    if (rc != 0)
        goto on_return;
#endif

#if PJMEDIA_HAS_FFMPEG_VID_CODEC && PJMEDIA_HAS_FFMPEG_CODEC_VP9
    rc = ffmpeg_vp9_show_existing_test(pool);
    if (rc != 0)
        goto on_return;
#endif

#if PJMEDIA_HAS_FFMPEG_VID_CODEC || PJMEDIA_HAS_OPENH264_CODEC || \
    PJMEDIA_HAS_VID_TOOLBOX_CODEC

    rc = encode_decode_test(pool, "h264", PJMEDIA_VID_PACKING_WHOLE);
    if (rc != 0)
        goto on_return;

    rc = encode_decode_test(pool, "h264", PJMEDIA_VID_PACKING_PACKETS);
    if (rc != 0)
        goto on_return;
#endif

#if PJMEDIA_HAS_VPX_CODEC && PJMEDIA_HAS_VPX_CODEC_VP8
    rc = encode_decode_test(pool, "vp8", PJMEDIA_VID_PACKING_WHOLE);
    if (rc != 0)
        goto on_return;

    rc = encode_decode_test(pool, "vp8", PJMEDIA_VID_PACKING_PACKETS);
    if (rc != 0)
        goto on_return;

    rc = vp8_loss_test(pool);
    if (rc != 0)
        goto on_return;
#endif

#if PJMEDIA_HAS_VPX_CODEC && PJMEDIA_HAS_VPX_CODEC_VP9
    rc = encode_decode_test(pool, "vp9", PJMEDIA_VID_PACKING_WHOLE);
    if (rc != 0)
        goto on_return;

    rc = encode_decode_test(pool, "vp9", PJMEDIA_VID_PACKING_PACKETS);
    if (rc != 0)
        goto on_return;
#endif


on_return:
#if PJMEDIA_HAS_FFMPEG_VID_CODEC
    pjmedia_codec_ffmpeg_vid_deinit();
#endif
#if defined(PJMEDIA_HAS_OPENH264_CODEC) && PJMEDIA_HAS_OPENH264_CODEC != 0
    pjmedia_codec_openh264_vid_deinit();
#endif
#if PJMEDIA_HAS_VIDEO && PJMEDIA_HAS_VID_TOOLBOX_CODEC
    pjmedia_codec_vid_toolbox_deinit();
#endif
#if defined(PJMEDIA_HAS_VPX_CODEC) && PJMEDIA_HAS_VPX_CODEC != 0
    pjmedia_codec_vpx_vid_deinit();
#endif
    pjmedia_vid_dev_subsys_shutdown();
    pj_pool_release(pool);
    pj_log_set_level(orig_log_level);

    /* Avoid compile warning */
    PJ_UNUSED_ARG(encode_decode_test);

    return rc;
}


#endif /* PJMEDIA_HAS_VIDEO */
