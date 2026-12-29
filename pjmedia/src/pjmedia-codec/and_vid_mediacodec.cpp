/*
 * Copyright (C)2020-2026 Teluu Inc. (http://www.teluu.com)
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

#include <pjmedia-codec/and_vid_mediacodec.h>
#include <pjmedia-codec/h264_packetizer.h>
#include <pjmedia-codec/vpx_packetizer.h>
#include <pjmedia/vid_codec_util.h>
#include <pjmedia/errno.h>
#include <pj/atomic_queue.h>
#include <pj/log.h>

#if defined(PJMEDIA_HAS_ANDROID_MEDIACODEC) && \
            PJMEDIA_HAS_ANDROID_MEDIACODEC != 0 && \
    defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)

#include <android/log.h>

/* Android AMediaCodec: */
#include "media/NdkMediaCodec.h"

/*
 * Constants
 */
#define THIS_FILE                   "and_vid_mediacodec.cpp"
#define AND_MEDIA_KEY_COLOR_FMT     "color-format"
#define AND_MEDIA_KEY_WIDTH         "width"
#define AND_MEDIA_KEY_HEIGHT        "height"
#define AND_MEDIA_KEY_BIT_RATE      "bitrate"
#define AND_MEDIA_KEY_PROFILE       "profile"
#define AND_MEDIA_KEY_FRAME_RATE    "frame-rate"
#define AND_MEDIA_KEY_IFR_INTERVAL  "i-frame-interval"
#define AND_MEDIA_KEY_MIME          "mime"
#define AND_MEDIA_KEY_REQUEST_SYNCF "request-sync"
#define AND_MEDIA_KEY_CSD0          "csd-0"
#define AND_MEDIA_KEY_CSD1          "csd-1"
#define AND_MEDIA_KEY_MAX_INPUT_SZ  "max-input-size"
#define AND_MEDIA_KEY_ENCODER       "encoder"
#define AND_MEDIA_KEY_PRIORITY      "priority"
#define AND_MEDIA_KEY_STRIDE        "stride"
/* The decoder's actual output layout, from INFO_OUTPUT_FORMAT_CHANGED. */
#define AND_MEDIA_KEY_SLICE_HEIGHT  "slice-height"
#define AND_MEDIA_KEY_CROP          "crop"
#define AND_MEDIA_I420_SEMIPLANAR_FMT          0x15 /* NV12 */
#define AND_MEDIA_I420_PACKED_SEMIPLANAR_FMT   0x27 /* NV12 too */
#define AND_MEDIA_KEY_LATENCY       "latency"
#define AND_MEDIA_KEY_LOW_LATENCY   "low-latency"
#define AND_MEDIA_I420_PLANAR_FMT   0x13
#define AND_MEDIA_QUEUE_TIMEOUT     2000*100

#define DEFAULT_WIDTH           352
#define DEFAULT_HEIGHT          288

#define DEFAULT_FPS             15
#define DEFAULT_AVG_BITRATE     256000
#define DEFAULT_MAX_BITRATE     256000

#define SPS_PPS_BUF_SIZE        64

#define MAX_RX_WIDTH            1280
#define MAX_RX_HEIGHT           800

/* Minimum interval between two decoder recreation attempts, and the maximum
 * number of consecutive failed attempts before giving up. Re-acquiring a
 * reclaimed codec can keep failing for as long as the reclaiming app holds
 * it, so the attempts must not be made once per decoded frame.
 */
#define RECREATE_DEC_INTERVAL   1000
#define RECREATE_DEC_MAX_RETRY  30

/* Maximum duration from one key frame to the next (in seconds). */
#define KEYFRAME_INTERVAL       1

#define AND_MED_H264_PT         PJMEDIA_RTP_PT_H264_RSV2
#define AND_MED_VP8_PT          PJMEDIA_RTP_PT_VP8_RSV1
#define AND_MED_VP9_PT          PJMEDIA_RTP_PT_VP9_RSV1

#define BUFFER_MAX_ITEM         16
#define API_AT_LEAST(x) __builtin_available(android x, *)

typedef struct and_med_buf_info {
    pj_int32_t index;
    pj_int32_t size;
    pj_uint32_t flags;
} and_med_buf_info;

/*
 * Factory operations.
 */
static pj_status_t and_media_test_alloc(pjmedia_vid_codec_factory *factory,
                                    const pjmedia_vid_codec_info *info );
static pj_status_t and_media_default_attr(pjmedia_vid_codec_factory *factory,
                                      const pjmedia_vid_codec_info *info,
                                      pjmedia_vid_codec_param *attr );
static pj_status_t and_media_enum_info(pjmedia_vid_codec_factory *factory,
                                   unsigned *count,
                                   pjmedia_vid_codec_info codecs[]);
static pj_status_t and_media_alloc_codec(pjmedia_vid_codec_factory *factory,
                                     const pjmedia_vid_codec_info *info,
                                     pjmedia_vid_codec **p_codec);
static pj_status_t and_media_dealloc_codec(pjmedia_vid_codec_factory *factory,
                                       pjmedia_vid_codec *codec );


/*
 * Codec operations
 */
static pj_status_t and_media_codec_init(pjmedia_vid_codec *codec,
                                    pj_pool_t *pool );
static pj_status_t and_media_codec_open(pjmedia_vid_codec *codec,
                                    pjmedia_vid_codec_param *param );
static pj_status_t and_media_codec_close(pjmedia_vid_codec *codec);
static pj_status_t and_media_codec_modify(pjmedia_vid_codec *codec,
                                      const pjmedia_vid_codec_param *param);
static pj_status_t and_media_codec_get_param(pjmedia_vid_codec *codec,
                                         pjmedia_vid_codec_param *param);
static pj_status_t and_media_codec_encode_begin(pjmedia_vid_codec *codec,
                                            const pjmedia_vid_encode_opt *opt,
                                            const pjmedia_frame *input,
                                            unsigned out_size,
                                            pjmedia_frame *output,
                                            pj_bool_t *has_more);
static pj_status_t and_media_codec_encode_more(pjmedia_vid_codec *codec,
                                           unsigned out_size,
                                           pjmedia_frame *output,
                                           pj_bool_t *has_more);
static pj_status_t and_media_codec_decode(pjmedia_vid_codec *codec,
                                      pj_size_t count,
                                      pjmedia_frame packets[],
                                      unsigned out_size,
                                      pjmedia_frame *output);

/* Definition for Android AMediaCodec operations. */
static pjmedia_vid_codec_op and_media_codec_op =
{
    &and_media_codec_init,
    &and_media_codec_open,
    &and_media_codec_close,
    &and_media_codec_modify,
    &and_media_codec_get_param,
    &and_media_codec_encode_begin,
    &and_media_codec_encode_more,
    &and_media_codec_decode,
    NULL
};

/* Definition for Android AMediaCodec factory operations. */
static pjmedia_vid_codec_factory_op and_media_factory_op =
{
    &and_media_test_alloc,
    &and_media_default_attr,
    &and_media_enum_info,
    &and_media_alloc_codec,
    &and_media_dealloc_codec
};

static struct and_media_factory
{
    pjmedia_vid_codec_factory    base;
    pjmedia_vid_codec_mgr       *mgr;
    pj_pool_factory             *pf;
    pj_pool_t                   *pool;
} and_media_factory;

enum and_media_frm_type {
    AND_MEDIA_FRM_TYPE_DEFAULT = 0,
    AND_MEDIA_FRM_TYPE_KEYFRAME = 1,
    AND_MEDIA_FRM_TYPE_CONFIG = 2
};

typedef struct h264_codec_data {
    pjmedia_h264_packetizer     *pktz;

    pj_uint8_t                   enc_sps_pps_buf[SPS_PPS_BUF_SIZE];
    unsigned                     enc_sps_pps_len;
    pj_bool_t                    enc_sps_pps_ex;

    /* Writable copy of encoder output buffer. Android 16+ may return read-only
     * DMA buffers from AMediaCodec_getOutputBuffer, but the H264 packetizer
     * writes FU-A headers directly into the input buffer, requiring write access.
     */
    pj_uint8_t                  *enc_frame_buf;
    unsigned                     enc_frame_buf_size;

    pj_uint8_t                  *dec_sps_buf;
    unsigned                     dec_sps_len;
    pj_uint8_t                  *dec_pps_buf;
    unsigned                     dec_pps_len;
} h264_codec_data;

typedef struct vpx_codec_data {
    pjmedia_vpx_packetizer      *pktz;
} vpx_codec_data;

typedef struct and_media_codec_data
{
    pj_pool_t                   *pool;
    pj_uint8_t                   codec_idx;
    pjmedia_vid_codec_param     *prm;
    pj_bool_t                    whole;
    void                        *ex_data;

    /* Encoder state */
    AMediaCodec         * volatile enc;
    unsigned                     enc_input_size;
    pj_uint8_t                  *enc_frame_whole;
    unsigned                     enc_frame_size;
    unsigned                     enc_processed;
    AMediaCodecBufferInfo        enc_buf_info;
    int                          enc_output_buf_idx;

    /* Decoder state */
    AMediaCodec         * volatile dec;
    pj_str_t                    *dec_name;
    pj_uint8_t                  *dec_buf;
    pj_uint8_t                  *dec_input_buf;
    unsigned                     dec_input_buf_len;
    pj_size_t                    dec_input_buf_max_size;
    pj_ssize_t                   dec_input_buf_idx;
    unsigned                     dec_has_output_frame;
    unsigned                     dec_stride_len;
    unsigned                     dec_buf_size;
    AMediaCodecBufferInfo        dec_buf_info;

    pj_atomic_queue_t           *enc_avail_input_buf;
    pj_atomic_queue_t           *enc_avail_output_buf;
    pj_atomic_queue_t           *dec_avail_input_buf;
    pj_atomic_queue_t           *dec_avail_output_buf;

    pj_bool_t                    format_changed;
    pjmedia_rect_size            new_size;
    int                          new_stride;
    int                          new_slice_height;
    int                          new_color_fmt;
    int                          new_crop_left;
    int                          new_crop_top;
    unsigned                     dec_slice_height;
    int                          dec_color_fmt;
    unsigned                     dec_crop_left;
    unsigned                     dec_crop_top;

    volatile pj_bool_t           dec_fatal_error;/**< Decoder hit an error
                                                       that leaves it unusable
                                                       and must be recreated.*/
    pj_timestamp                 dec_recreate_time;/**< Last recreation
                                                        attempt.            */
    unsigned                     dec_recreate_cnt;/**< Consecutive failed
                                                       recreation attempts. */
} and_media_codec_data;

/* Custom callbacks. */

/* This callback is useful when specific method is needed when opening
 * the codec (e.g: applying fmtp or setting up the packetizer)
 */
typedef pj_status_t (*open_cb)(and_media_codec_data *and_media_data);

/* This callback is useful for handling configure frame produced by encoder.
 * Output frame might want to be stored the configuration frame and append it
 * to a keyframe for sending later (e.g: on H264 codec). The default behavior
 * is to send the configuration frame regardless.
 */
typedef pj_status_t (*process_encode_cb)(and_media_codec_data *and_media_data);

/* This callback is to process more encoded packets/payloads from the codec.*/
typedef pj_status_t(*encode_more_cb)(and_media_codec_data *and_media_data,
                                     unsigned out_size,
                                     pjmedia_frame *output,
                                     pj_bool_t *has_more);

/* This callback is to decode packets. */
typedef pj_status_t(*decode_cb)(pjmedia_vid_codec *codec,
                                pj_size_t count,
                                pjmedia_frame packets[],
                                unsigned out_size,
                                pjmedia_frame *output);

/**
 * Called when an input buffer becomes available.
 * The specified index is the index of the available input buffer.
 */
static void and_med_on_input_avail(AMediaCodec *codec,
                                   void *userdata,
                                   int32_t index)
{
    and_media_codec_data *and_media_data = (and_media_codec_data *) userdata;
    and_med_buf_info buf_info;
    pj_atomic_queue_t *buf_queue;

    /* Match against the currently live enc/dec instance explicitly, rather
     * than assuming "not enc => dec". The decoder can be recreated
     * mid-stream (see recreate_decoder()), so ->dec may be NULL here, and a
     * callback for the encoder must not be misfiled into the decoder queue.
     * Note that this cannot by itself reject a callback of an already
     * deleted instance, as the address may be reused. What guarantees that
     * is destroy_codec_instance(), which unregisters the callback before
     * deleting the instance.
     */
    pj_bzero(&buf_info, sizeof(buf_info));
    if (codec == and_media_data->enc) {
        buf_queue = and_media_data->enc_avail_input_buf;
    } else if (codec == and_media_data->dec) {
        buf_queue = and_media_data->dec_avail_input_buf;
    } else {
        return;
    }
    buf_info.index = index;
    pj_atomic_queue_put(buf_queue, &buf_info);
}
/**
 * Called when an output buffer becomes available.
 * The specified index is the index of the available output buffer.
 */
static void and_med_on_output_avail(AMediaCodec *codec,
                                    void *userdata,
                                    int32_t index,
                                    AMediaCodecBufferInfo *bufferInfo)
{
    and_media_codec_data *and_media_data = (and_media_codec_data *) userdata;
    and_med_buf_info buf_info;
    pj_atomic_queue_t *buf_queue;

    /* See and_med_on_input_avail() for why this must match explicitly. */
    pj_bzero(&buf_info, sizeof(buf_info));
    if (codec == and_media_data->enc) {
        buf_queue = and_media_data->enc_avail_output_buf;
    } else if (codec == and_media_data->dec) {
        buf_queue = and_media_data->dec_avail_output_buf;
    } else {
        return;
    }
    buf_info.index = index;
    buf_info.size = bufferInfo->size;
    buf_info.flags = bufferInfo->flags;
    pj_atomic_queue_put(buf_queue, &buf_info);
}

/**
 * Called when the output format has changed.
 * The specified format contains the new output format.
 */
static void and_med_on_format_changed(AMediaCodec *codec,
                                      void *userdata,
                                      AMediaFormat *format)
{
    int width = 0, height = 0, stride = 0, slice_height = 0, color_fmt = 0;
    int crop_left = 0, crop_top = 0, crop_right = -1, crop_bottom = -1;
    and_media_codec_data *and_media_data = (and_media_codec_data *) userdata;

    AMediaFormat_getInt32(format, AND_MEDIA_KEY_WIDTH, &width);
    AMediaFormat_getInt32(format, AND_MEDIA_KEY_HEIGHT, &height);
    AMediaFormat_getInt32(format, AND_MEDIA_KEY_STRIDE, &stride);
    /* A hardware decoder may pad the planes' height, and may output another
     * layout than the I420 requested (e.g. NV12).
     */
    AMediaFormat_getInt32(format, AND_MEDIA_KEY_SLICE_HEIGHT, &slice_height);
    AMediaFormat_getInt32(format, AND_MEDIA_KEY_COLOR_FMT, &color_fmt);
    /* width and height may be the coded size, the visible picture is the
     * crop rectangle (inclusive), e.g. 640x360 out of 640x368.
     */
    if (API_AT_LEAST(28)) {
        if (!AMediaFormat_getRect(format, AND_MEDIA_KEY_CROP, &crop_left,
                                  &crop_top, &crop_right, &crop_bottom) ||
            crop_left < 0 || crop_top < 0 || crop_right < crop_left ||
            crop_bottom < crop_top || crop_right >= width ||
            crop_bottom >= height)
        {
            crop_left = crop_top = 0;
            crop_right = crop_bottom = -1;
        }
    }
    if(codec==and_media_data->dec){
        if (crop_right >= 0) {
            and_media_data->new_size.w = crop_right - crop_left + 1;
            and_media_data->new_size.h = crop_bottom - crop_top + 1;
        } else {
            and_media_data->new_size.w = width;
            and_media_data->new_size.h = height;
        }
        and_media_data->new_crop_left = crop_left;
        and_media_data->new_crop_top = crop_top;
        /* Not reported: the planes are the coded size. */
        and_media_data->new_stride = stride > 0 ? stride : width;
        and_media_data->new_slice_height = slice_height > 0 ? slice_height :
                                                              height;
        and_media_data->new_color_fmt = color_fmt;
        and_media_data->format_changed = PJ_TRUE;
    }
    __android_log_print(ANDROID_LOG_INFO, THIS_FILE,
                        "[%s] On format changed w:%d h:%d stride:%d "
                        "slice-height:%d color:0x%x crop:%d,%d-%d,%d\r\n",
                        (codec==and_media_data->enc)?"encoder":"decoder",
                        width, height, stride, slice_height, color_fmt,
                        crop_left, crop_top, crop_right, crop_bottom);
}

/**
 * Called when the MediaCodec encountered an error.
 */
static void and_med_on_error(AMediaCodec *codec,
                         void *userdata,
                         media_status_t error,
                         int32_t actionCode,
                         const char *detail)
{
    and_media_codec_data *and_media_data = (and_media_codec_data *) userdata;
     __android_log_print(ANDROID_LOG_INFO, THIS_FILE,
                        "[%s] On Media error : err[%d] code[%d] msg[%s]\r\n",
                        (codec==and_media_data->enc)?"encoder":"decoder", error,
                        actionCode, detail);

    if (codec != and_media_data->dec)
        return;

    /* Per NDK docs, a transient error may simply be retried later. Any other
     * action code leaves the codec in Error state, recoverable only by
     * reconfiguring (recoverable) or by deleting and recreating (fatal) the
     * instance; recreate_decoder() covers both. Just raise a flag here, the
     * actual AMediaCodec calls are deferred to the decode path since this
     * callback runs on MediaCodec's own internal thread. The guard must be
     * the runtime one, __ANDROID_API__ is only the compile-time minimum.
     */
    if (API_AT_LEAST(28)) {
        if (AMediaCodecActionCode_isTransient(actionCode))
            return;
    }

    and_media_data->dec_fatal_error = PJ_TRUE;
}

/* Custom callback implementation. */
#if PJMEDIA_HAS_AND_MEDIA_H264
static pj_status_t open_h264(and_media_codec_data *and_media_data);
static pj_status_t process_encode_h264(and_media_codec_data *and_media_data);
static pj_status_t encode_more_h264(and_media_codec_data *and_media_data,
                                    unsigned out_size,
                                    pjmedia_frame *output,
                                    pj_bool_t *has_more);
static pj_status_t decode_h264(pjmedia_vid_codec *codec,
                               pj_size_t count,
                               pjmedia_frame packets[],
                               unsigned out_size,
                               pjmedia_frame *output);
#endif

#if PJMEDIA_HAS_AND_MEDIA_VP8 || PJMEDIA_HAS_AND_MEDIA_VP9
static pj_status_t open_vpx(and_media_codec_data *and_media_data);
static pj_status_t encode_more_vpx(and_media_codec_data *and_media_data,
                                   unsigned out_size,
                                   pjmedia_frame *output,
                                   pj_bool_t *has_more);
static pj_status_t decode_vpx(pjmedia_vid_codec *codec,
                              pj_size_t count,
                              pjmedia_frame packets[],
                              unsigned out_size,
                              pjmedia_frame *output);
#endif


#if PJMEDIA_HAS_AND_MEDIA_H264
static pj_str_t H264_sw_encoder[] = {{(char *)"OMX.google.h264.encoder\0",
                                      23}};
static pj_str_t H264_hw_encoder[] =
                                  {{(char *)"OMX.qcom.video.encoder.avc\0", 26},
                                  {(char *)"OMX.Exynos.avc.Encoder\0", 22}};
static pj_str_t H264_sw_decoder[] = {{(char *)"OMX.google.h264.decoder\0",
                                      23}};
static pj_str_t H264_hw_decoder[] =
                                  {{(char *)"OMX.qcom.video.decoder.avc\0", 26},
                                  {(char *)"OMX.Exynos.avc.dec\0", 18}};
#endif

#if PJMEDIA_HAS_AND_MEDIA_VP8
static pj_str_t VP8_sw_encoder[] = {{(char *)"OMX.google.vp8.encoder\0", 23}};
static pj_str_t VP8_hw_encoder[] =
                                 {{(char *)"OMX.qcom.video.encoder.vp8\0", 26},
                                 {(char *)"OMX.Exynos.vp8.Encoder\0", 22}};
static pj_str_t VP8_sw_decoder[] = {{(char *)"OMX.google.vp8.decoder\0", 23}};
static pj_str_t VP8_hw_decoder[] =
                                 {{(char *)"OMX.qcom.video.decoder.vp8\0", 26},
                                 {(char *)"OMX.Exynos.vp8.dec\0", 18}};
#endif

#if PJMEDIA_HAS_AND_MEDIA_VP9
static pj_str_t VP9_sw_encoder[] = {{(char *)"OMX.google.vp9.encoder\0", 23}};
static pj_str_t VP9_hw_encoder[] =
                                 {{(char *)"OMX.qcom.video.encoder.vp9\0", 26},
                                 {(char *)"OMX.Exynos.vp9.Encoder\0", 22}};
static pj_str_t VP9_sw_decoder[] = {{(char *)"OMX.google.vp9.decoder\0", 23}};
static pj_str_t VP9_hw_decoder[] =
                                 {{(char *)"OMX.qcom.video.decoder.vp9\0", 26},
                                 {(char *)"OMX.Exynos.vp9.dec\0", 18}};
#endif

static struct and_media_codec {
    int                enabled;           /* Is this codec enabled?          */
    const char        *name;              /* Codec name.                     */
    const char        *description;       /* Codec description.              */
    const char        *mime_type;         /* Mime type.                      */
    pj_str_t          *encoder_name;      /* Encoder name.                   */
    pj_str_t          *decoder_name;      /* Decoder name.                   */
    pj_uint8_t         pt;                /* Payload type.                   */
    pjmedia_format_id  fmt_id;            /* Format id.                      */
    pj_uint8_t         keyframe_interval; /* Keyframe interval.              */

    open_cb            open_codec;
    process_encode_cb  process_encode;
    encode_more_cb     encode_more;
    decode_cb          decode;

    pjmedia_codec_fmtp dec_fmtp;          /* Decoder's fmtp params.          */
}
and_media_codec[] = {
#if PJMEDIA_HAS_AND_MEDIA_H264
    {0, "H264", "Android MediaCodec H264 codec", "video/avc",
        NULL, NULL,
        AND_MED_H264_PT, PJMEDIA_FORMAT_H264, KEYFRAME_INTERVAL,
        &open_h264, &process_encode_h264, &encode_more_h264, &decode_h264,
        {2, {{{(char *)"profile-level-id", 16}, {(char *)"42e01e", 6}},
             {{(char *)" packetization-mode", 19}, {(char *)"1", 1}}}
        }
    },
#endif
#if PJMEDIA_HAS_AND_MEDIA_VP8
    {0, "VP8",  "Android MediaCodec VP8 codec", "video/x-vnd.on2.vp8",
        NULL, NULL,
        AND_MED_VP8_PT, PJMEDIA_FORMAT_VP8, KEYFRAME_INTERVAL,
        &open_vpx, NULL, &encode_more_vpx, &decode_vpx,
        {2, {{{(char *)"max-fr", 6}, {(char *)"30", 2}},
             {{(char *)" max-fs", 7}, {(char *)"580", 3}}}
        }
    },
#endif
#if PJMEDIA_HAS_AND_MEDIA_VP9
    {0, "VP9",  "Android MediaCodec VP9 codec", "video/x-vnd.on2.vp9",
        NULL, NULL,
        AND_MED_VP9_PT, PJMEDIA_FORMAT_VP9, KEYFRAME_INTERVAL,
        &open_vpx, NULL, &encode_more_vpx, &decode_vpx,
        {2, {{{(char *)"max-fr", 6}, {(char *)"30", 2}},
             {{(char *)" max-fs", 7}, {(char *)"580", 3}}}
        }
    }
#endif
};

#define CODEC_NAME_MAX              128
#define AND_MEDIA_CODEC_CNT         PJ_ARRAY_SIZE(and_media_codec)

static pj_str_t *fallback_dec_name[AND_MEDIA_CODEC_CNT];

#if PJMEDIA_AND_MEDIA_PREFER_PLATFORM_VID_DEC
static char platform_dec_buf[AND_MEDIA_CODEC_CNT][CODEC_NAME_MAX];
static pj_str_t platform_dec_name[AND_MEDIA_CODEC_CNT];

/* The decoder the platform picks for mime_type, or NULL if there is none
 * or its name can't be read (before API 28). Looked up once per process:
 * a failed lookup is tried again on the next init.
 */
static pj_str_t *platform_decoder(unsigned idx, const char *mime_type)
{
    /* Already looked up by an earlier init. */
    if (platform_dec_buf[idx][0])
        return &platform_dec_name[idx];


    if (API_AT_LEAST(28)) {
        AMediaCodec *codec = AMediaCodec_createDecoderByType(mime_type);
        char *name = NULL;

        if (!codec)
            return NULL;
        if (AMediaCodec_getName(codec, &name) == AMEDIA_OK && name) {
            pj_ansi_strxcpy(platform_dec_buf[idx], name, CODEC_NAME_MAX);
            AMediaCodec_releaseName(codec, name);
        }
        AMediaCodec_delete(codec);
    }
    if (!platform_dec_buf[idx][0])
        return NULL;

    platform_dec_name[idx] = pj_str(platform_dec_buf[idx]);
    return &platform_dec_name[idx];
}
#endif

/* Makes this codec instance use the fallback decoder from now on. PJ_FALSE
 * if there is none, or the instance already uses it.
 */
static pj_bool_t use_fallback_decoder(and_media_codec_data *and_media_data)
{
    pj_str_t *fallback = fallback_dec_name[and_media_data->codec_idx];

    if (!fallback || and_media_data->dec_name == fallback)
        return PJ_FALSE;

    PJ_LOG(3, (THIS_FILE, "Decoder %s unusable, falling back to %s",
               and_media_data->dec_name->ptr, fallback->ptr));
    and_media_data->dec_name = fallback;
    return PJ_TRUE;
}

/* Whether write_yuv() can copy this decoder output layout. */
static pj_bool_t dec_color_fmt_supported(int color_fmt)
{
    return color_fmt == 0 || /* not reported: the I420 asked for */
           color_fmt == AND_MEDIA_I420_PLANAR_FMT ||
           color_fmt == AND_MEDIA_I420_SEMIPLANAR_FMT ||
           color_fmt == AND_MEDIA_I420_PACKED_SEMIPLANAR_FMT;
}

static pj_status_t configure_encoder(and_media_codec_data *and_media_data)
{
    media_status_t am_status;
    AMediaFormat *vid_fmt;
    pjmedia_vid_codec_param *param = and_media_data->prm;

    vid_fmt = AMediaFormat_new();
    if (!vid_fmt) {
        PJ_LOG(4, (THIS_FILE, "Encoder failed creating media format"));
        return PJ_ENOMEM;
    }

    AMediaFormat_setString(vid_fmt, AND_MEDIA_KEY_MIME,
                          and_media_codec[and_media_data->codec_idx].mime_type);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_COLOR_FMT,
                          AND_MEDIA_I420_PLANAR_FMT);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_HEIGHT,
                          param->enc_fmt.det.vid.size.h);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_WIDTH,
                          param->enc_fmt.det.vid.size.w);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_BIT_RATE,
                          param->enc_fmt.det.vid.avg_bps);
    //AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_PROFILE, 1);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_IFR_INTERVAL,
                          KEYFRAME_INTERVAL);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_FRAME_RATE,
                          (param->enc_fmt.det.vid.fps.num /
                           param->enc_fmt.det.vid.fps.denum));
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_PRIORITY, 0);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_LATENCY, 1);

    /* Configure and start encoder. */
    am_status = AMediaCodec_configure(and_media_data->enc, vid_fmt, NULL, NULL,
                                      AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaFormat_delete(vid_fmt);
    if (am_status != AMEDIA_OK) {
        PJ_LOG(4, (THIS_FILE, "Encoder configure failed, status=%d",
                   am_status));
        return PJMEDIA_CODEC_EFAILED;
    }
    am_status = AMediaCodec_start(and_media_data->enc);
    if (am_status != AMEDIA_OK) {
        PJ_LOG(4, (THIS_FILE, "Encoder start failed, status=%d",
                am_status));
        return PJMEDIA_CODEC_EFAILED;
    }
    return PJ_SUCCESS;
}

static pj_status_t configure_decoder(and_media_codec_data *and_media_data) {
    media_status_t am_status;
    AMediaFormat *vid_fmt;

    vid_fmt = AMediaFormat_new();
    if (!vid_fmt) {
        PJ_LOG(4, (THIS_FILE, "Decoder failed creating media format"));
        return PJ_ENOMEM;
    }
    AMediaFormat_setString(vid_fmt, AND_MEDIA_KEY_MIME,
                          and_media_codec[and_media_data->codec_idx].mime_type);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_COLOR_FMT,
                          AND_MEDIA_I420_PLANAR_FMT);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_HEIGHT,
                          and_media_data->prm->dec_fmt.det.vid.size.h);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_WIDTH,
                          and_media_data->prm->dec_fmt.det.vid.size.w);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_MAX_INPUT_SZ, 0);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_ENCODER, 0);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_PRIORITY, 0);
    AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_LOW_LATENCY, 1);

    if (and_media_codec[and_media_data->codec_idx].fmt_id ==
        PJMEDIA_FORMAT_H264)
    {
        h264_codec_data *h264_data = (h264_codec_data *)and_media_data->ex_data;

        if (h264_data->dec_sps_len) {
            AMediaFormat_setBuffer(vid_fmt, AND_MEDIA_KEY_CSD0,
                                   h264_data->dec_sps_buf,
                                   h264_data->dec_sps_len);
        }
        if (h264_data->dec_pps_len) {
            AMediaFormat_setBuffer(vid_fmt, AND_MEDIA_KEY_CSD1,
                                   h264_data->dec_pps_buf,
                                   h264_data->dec_pps_len);
        }
    }
    am_status = AMediaCodec_configure(and_media_data->dec, vid_fmt, NULL,
                                      NULL, 0);

    AMediaFormat_delete(vid_fmt);
    if (am_status != AMEDIA_OK) {
        PJ_LOG(4, (THIS_FILE, "Decoder configure failed, status=%d, fmt_id=%d",
                   am_status, and_media_data->prm->dec_fmt.id));
        return PJMEDIA_CODEC_EFAILED;
    }

    am_status = AMediaCodec_start(and_media_data->dec);
    if (am_status != AMEDIA_OK) {
        PJ_LOG(4, (THIS_FILE, "Decoder start failed, status=%d",
                   am_status));
        return PJMEDIA_CODEC_EFAILED;
    }
    return PJ_SUCCESS;
}

/* Delete a codec instance. The async callback is unregistered first, otherwise
 * a callback already dispatched by MediaCodec's own thread may still reference
 * the codec data after this returns.
 *
 * Set stop to PJ_FALSE if the instance has not been started or is already in
 * the Error state, where stop() would just return an error after a needless
 * round trip to the codec's looper.
 */
static void destroy_codec_instance(AMediaCodec * volatile *codec,
                                   pj_bool_t stop)
{
    if (!*codec)
        return;

    if (API_AT_LEAST(28)) {
        AMediaCodecOnAsyncNotifyCallback null_cb = {NULL, NULL, NULL, NULL};

        /* The NULL userdata is required, not just tidiness: the dispatcher
         * only skips the callback if both it and the userdata are NULL.
         */
        AMediaCodec_setAsyncNotifyCallback(*codec, null_cb, NULL);
    }
    if (stop)
        AMediaCodec_stop(*codec);

    AMediaCodec_delete(*codec);
    *codec = NULL;
}

/* Creates, configures and starts a decoder instance named dec_name, after
 * discarding the state left by the previous instance.
 */
static pj_status_t start_new_decoder(and_media_codec_data *and_media_data)
{
    and_med_buf_info buf_info;
    pj_str_t *dec_name = and_media_data->dec_name;

    /* Buffer indices of the deleted instance are meaningless now. */
    and_media_data->dec_input_buf = NULL;
    and_media_data->dec_input_buf_len = 0;
    and_media_data->dec_input_buf_idx = 0;
    and_media_data->dec_input_buf_max_size = 0;

    /* Discard any buffer indices left over from the old codec instance. */
    while (pj_atomic_queue_get(and_media_data->dec_avail_input_buf,
                               &buf_info) == PJ_SUCCESS)
    {}
    while (pj_atomic_queue_get(and_media_data->dec_avail_output_buf,
                               &buf_info) == PJ_SUCCESS)
    {}

    /* Its output layout too, until the new instance reports its own. */
    and_media_data->format_changed = PJ_FALSE;
    and_media_data->dec_stride_len = 0;
    and_media_data->dec_slice_height = 0;
    and_media_data->dec_color_fmt = 0;
    and_media_data->dec_crop_left = 0;
    and_media_data->dec_crop_top = 0;

    and_media_data->dec = AMediaCodec_createCodecByName(dec_name->ptr);
    if (!and_media_data->dec) {
        PJ_LOG(4, (THIS_FILE, "Failed recreating decoder: %s", dec_name->ptr));
        return PJMEDIA_CODEC_EFAILED;
    }

    if (API_AT_LEAST(28)) {
        AMediaCodecOnAsyncNotifyCallback async_cb = {&and_med_on_input_avail,
                                                     &and_med_on_output_avail,
                                                     &and_med_on_format_changed,
                                                     &and_med_on_error};
        media_status_t am_status;

        /* The whole decode path is fed by these callbacks, so a failure here
         * would leave the new instance permanently mute.
         */
        am_status = AMediaCodec_setAsyncNotifyCallback(and_media_data->dec,
                                                       async_cb,
                                                       and_media_data);
        if (am_status != AMEDIA_OK) {
            PJ_LOG(4, (THIS_FILE, "Decoder setAsyncNotifyCallback failed, "
                       "status=%d", am_status));
            return PJMEDIA_CODEC_EFAILED;
        }
    }

    /* Clear before configure/start, so an error reported by the new instance
     * while it is being set up is not overwritten afterwards.
     */
    and_media_data->dec_fatal_error = PJ_FALSE;

    return configure_decoder(and_media_data);
}

/* Recreate the decoder from scratch after an AMediaCodec error that leaves it
 * in Error state (see and_med_on_error()). A plain flush/restart is not enough
 * per the NDK docs, the codec instance itself has to be deleted and recreated.
 * If that fails, e.g. while another app holds the hardware decoder, retry once
 * with the fallback decoder.
 */
static pj_status_t do_recreate_decoder(and_media_codec_data *and_media_data)
{
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "Recreating decoder after codec error"));

    destroy_codec_instance(&and_media_data->dec, PJ_FALSE);
    status = start_new_decoder(and_media_data);
    if (status != PJ_SUCCESS && use_fallback_decoder(and_media_data)) {
        destroy_codec_instance(&and_media_data->dec, PJ_FALSE);
        status = start_new_decoder(and_media_data);
    }
    if (status != PJ_SUCCESS)
        and_media_data->dec_fatal_error = PJ_TRUE;

    return status;
}

/* Rate limit the recreation, see RECREATE_DEC_INTERVAL. Failure just leaves
 * the fatal flag set, so the stream reports no output for the frame.
 */
static pj_status_t recreate_decoder(and_media_codec_data *and_media_data)
{
    pj_timestamp now;
    pj_status_t status;

    if (and_media_data->dec_recreate_cnt >= RECREATE_DEC_MAX_RETRY)
        return PJMEDIA_CODEC_EFAILED;

    pj_get_timestamp(&now);
    if (and_media_data->dec_recreate_cnt > 0 &&
        pj_elapsed_msec(&and_media_data->dec_recreate_time, &now) <
            RECREATE_DEC_INTERVAL)
    {
        return PJMEDIA_CODEC_EFAILED;
    }
    and_media_data->dec_recreate_time = now;
    ++and_media_data->dec_recreate_cnt;

    status = do_recreate_decoder(and_media_data);
    if (status == PJ_SUCCESS) {
        and_media_data->dec_recreate_cnt = 0;
    } else if (and_media_data->dec_recreate_cnt >= RECREATE_DEC_MAX_RETRY) {
        PJ_LOG(2, (THIS_FILE, "Giving up recreating the decoder after %d "
                   "failed attempts", RECREATE_DEC_MAX_RETRY));
    }

    return status;
}

PJ_DEF(pj_status_t) pjmedia_codec_and_media_vid_init(
                                                pjmedia_vid_codec_mgr *mgr,
                                                pj_pool_factory *pf)
{
    const pj_str_t h264_name = { (char*)"H264", 4};
    pj_status_t status;
    int api_level = android_get_device_api_level();

    if (api_level < 28) {
        PJ_LOG(4,(THIS_FILE, "Minimum API level 28,"
                  "Android MediaCodec cannot work with API level %d",
                  api_level));

        return PJ_SUCCESS;
    }

    if (and_media_factory.pool != NULL) {
        /* Already initialized. */
        return PJ_SUCCESS;
    }

    if (!mgr) mgr = pjmedia_vid_codec_mgr_instance();
    PJ_ASSERT_RETURN(mgr, PJ_EINVAL);

    /* Create Android AMediaCodec codec factory. */
    and_media_factory.base.op = &and_media_factory_op;
    and_media_factory.base.factory_data = NULL;
    and_media_factory.mgr = mgr;
    and_media_factory.pf = pf;
    and_media_factory.pool = pj_pool_create(pf, "and_media_vid_factory",
                                            256, 256, NULL);
    if (!and_media_factory.pool)
        return PJ_ENOMEM;

#if PJMEDIA_HAS_AND_MEDIA_H264
    /* Registering format match for SDP negotiation */
    status = pjmedia_sdp_neg_register_fmt_match_cb(
                                        &h264_name,
                                        &pjmedia_vid_codec_h264_match_sdp);
    if (status != PJ_SUCCESS)
        goto on_error;
#endif

    /* Register codec factory to codec manager. */
    status = pjmedia_vid_codec_mgr_register_factory(mgr,
                                                    &and_media_factory.base);
    if (status != PJ_SUCCESS)
        goto on_error;

    PJ_LOG(4,(THIS_FILE, "Android AMediaCodec initialized"));

    /* Done. */
    return PJ_SUCCESS;

on_error:
    pj_pool_release(and_media_factory.pool);
    and_media_factory.pool = NULL;
    return status;
}

/*
 * Unregister Android AMediaCodec factory from pjmedia endpoint.
 */
PJ_DEF(pj_status_t) pjmedia_codec_and_media_vid_deinit(void)
{
    pj_status_t status = PJ_SUCCESS;

    if (and_media_factory.pool == NULL) {
        /* Already deinitialized */
        return PJ_SUCCESS;
    }

    /* Unregister Android AMediaCodec factory. */
    status = pjmedia_vid_codec_mgr_unregister_factory(and_media_factory.mgr,
                                                      &and_media_factory.base);

    /* Destroy pool. */
    pj_pool_release(and_media_factory.pool);
    and_media_factory.pool = NULL;

    return status;
}

static pj_status_t and_media_test_alloc(pjmedia_vid_codec_factory *factory,
                                    const pjmedia_vid_codec_info *info )
{
    unsigned i;

    PJ_ASSERT_RETURN(factory == &and_media_factory.base, PJ_EINVAL);

    for (i = 0; i < PJ_ARRAY_SIZE(and_media_codec); ++i) {
        if (and_media_codec[i].enabled && info->pt == and_media_codec[i].pt &&
            (info->fmt_id == and_media_codec[i].fmt_id))
        {
            return PJ_SUCCESS;
        }
    }

    return PJMEDIA_CODEC_EUNSUP;
}

static pj_status_t and_media_default_attr(pjmedia_vid_codec_factory *factory,
                                      const pjmedia_vid_codec_info *info,
                                      pjmedia_vid_codec_param *attr )
{
    unsigned i;

    PJ_ASSERT_RETURN(factory == &and_media_factory.base, PJ_EINVAL);
    PJ_ASSERT_RETURN(info && attr, PJ_EINVAL);

    for (i = 0; i < PJ_ARRAY_SIZE(and_media_codec); ++i) {
        if (and_media_codec[i].enabled && info->pt != 0 &&
            (info->fmt_id == and_media_codec[i].fmt_id))
        {
            break;
        }
    }

    if (i == PJ_ARRAY_SIZE(and_media_codec))
        return PJ_EINVAL;

    pj_bzero(attr, sizeof(pjmedia_vid_codec_param));

    attr->dir = PJMEDIA_DIR_ENCODING_DECODING;
    attr->packing = PJMEDIA_VID_PACKING_PACKETS;

    /* Encoded format */
    pjmedia_format_init_video(&attr->enc_fmt, info->fmt_id,
                              DEFAULT_WIDTH, DEFAULT_HEIGHT, DEFAULT_FPS, 1);

    /* Decoded format */
    pjmedia_format_init_video(&attr->dec_fmt, PJMEDIA_FORMAT_I420,
                              DEFAULT_WIDTH, DEFAULT_HEIGHT, DEFAULT_FPS, 1);

    attr->dec_fmtp = and_media_codec[i].dec_fmtp;

    /* Bitrate */
    attr->enc_fmt.det.vid.avg_bps = DEFAULT_AVG_BITRATE;
    attr->enc_fmt.det.vid.max_bps = DEFAULT_MAX_BITRATE;

    /* Encoding MTU */
    attr->enc_mtu = PJMEDIA_MAX_VID_PAYLOAD_SIZE;

    return PJ_SUCCESS;
}

static pj_bool_t codec_exists(const pj_str_t *codec_name)
{
    AMediaCodec *codec;
    char *codec_txt;

    codec_txt = codec_name->ptr;

    codec = AMediaCodec_createCodecByName(codec_txt);
    if (!codec) {
        PJ_LOG(4, (THIS_FILE, "Failed creating codec : %.*s",
                   (int)codec_name->slen, codec_name->ptr));
        return PJ_FALSE;
    }
    AMediaCodec_delete(codec);

    return PJ_TRUE;
}

void add_codec(struct and_media_codec *codec,
               unsigned *count, pjmedia_vid_codec_info *info)
{
    info[*count].fmt_id = codec->fmt_id;
    info[*count].pt = codec->pt;
    info[*count].encoding_name = pj_str((char *)codec->name);
    info[*count].encoding_desc = pj_str((char *)codec->description);

    info[*count].clock_rate = 90000;
    info[*count].dir = PJMEDIA_DIR_ENCODING_DECODING;
    info[*count].dec_fmt_id_cnt = 1;
    info[*count].dec_fmt_id[0] = PJMEDIA_FORMAT_I420;
    info[*count].packings = PJMEDIA_VID_PACKING_PACKETS;
    info[*count].fps_cnt = 3;
    info[*count].fps[0].num = 15;
    info[*count].fps[0].denum = 1;
    info[*count].fps[1].num = 25;
    info[*count].fps[1].denum = 1;
    info[*count].fps[2].num = 30;
    info[*count].fps[2].denum = 1;
    ++*count;
}

static void get_codec_name(pj_bool_t is_enc,
                           pj_bool_t prio,
                           pjmedia_format_id fmt_id,
                           pj_str_t **codec_name,
                           unsigned *codec_num)
{
    pj_bool_t use_sw_enc = PJMEDIA_AND_MEDIA_PRIO_SW_VID_ENC;
    pj_bool_t use_sw_dec = PJMEDIA_AND_MEDIA_PRIO_SW_VID_DEC;

    *codec_num = 0;

    switch (fmt_id) {

#if PJMEDIA_HAS_AND_MEDIA_H264
    case PJMEDIA_FORMAT_H264:
        if (is_enc) {
            if ((prio && use_sw_enc) || (!prio && !use_sw_enc)) {
                *codec_name = &H264_sw_encoder[0];
                *codec_num = PJ_ARRAY_SIZE(H264_sw_encoder);
            } else {
                *codec_name = &H264_hw_encoder[0];
                *codec_num = PJ_ARRAY_SIZE(H264_hw_encoder);
            }
        } else {
            if ((prio && use_sw_dec) || (!prio && !use_sw_dec)) {
                *codec_name = &H264_sw_decoder[0];
                *codec_num = PJ_ARRAY_SIZE(H264_sw_decoder);
            } else {
                *codec_name = &H264_hw_decoder[0];
                *codec_num = PJ_ARRAY_SIZE(H264_hw_decoder);
            }
        }
        break;
#endif
#if PJMEDIA_HAS_AND_MEDIA_VP8
    case PJMEDIA_FORMAT_VP8:
        if (is_enc) {
            if ((prio && use_sw_enc) || (!prio && !use_sw_enc)) {
                *codec_name = &VP8_sw_encoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP8_sw_encoder);
            } else {
                *codec_name = &VP8_hw_encoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP8_hw_encoder);
            }
        } else {
            if ((prio && use_sw_dec) || (!prio && !use_sw_dec)) {
                *codec_name = &VP8_sw_decoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP8_sw_decoder);
            } else {
                *codec_name = &VP8_hw_decoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP8_hw_decoder);
            }
        }
        break;
#endif
#if PJMEDIA_HAS_AND_MEDIA_VP9
    case PJMEDIA_FORMAT_VP9:
        if (is_enc) {
            if ((prio && use_sw_enc) || (!prio && !use_sw_enc)) {
                *codec_name = &VP9_sw_encoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP9_sw_encoder);
            } else {
                *codec_name = &VP9_hw_encoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP9_hw_encoder);
            }
        } else {
            if ((prio && use_sw_dec) || (!prio && !use_sw_dec)) {
                *codec_name = &VP9_sw_decoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP9_sw_decoder);
            } else {
                *codec_name = &VP9_hw_decoder[0];
                *codec_num = PJ_ARRAY_SIZE(VP9_hw_decoder);
            }
        }
        break;
#endif
    default:
        break;
    }
}

static pj_status_t and_media_enum_info(pjmedia_vid_codec_factory *factory,
                                   unsigned *count,
                                   pjmedia_vid_codec_info info[])
{
    unsigned i, max;

    PJ_ASSERT_RETURN(info && *count > 0, PJ_EINVAL);
    PJ_ASSERT_RETURN(factory == &and_media_factory.base, PJ_EINVAL);

    max = *count;

    for (i = 0, *count = 0; i < PJ_ARRAY_SIZE(and_media_codec) && *count < max;
         ++i)
    {
        unsigned enc_idx = 0;
        unsigned dec_idx = 0;
        pj_str_t *enc_name = NULL;
        unsigned num_enc;
        pj_str_t *dec_name = NULL;
        unsigned num_dec;

        get_codec_name(PJ_TRUE, PJ_TRUE, and_media_codec[i].fmt_id,
                       &enc_name, &num_enc);

        for (enc_idx = 0; enc_idx < num_enc ;++enc_idx, ++enc_name) {
            if (codec_exists(enc_name)) {
                break;
            }
        }
        if (enc_idx == num_enc) {
            get_codec_name(PJ_TRUE, PJ_FALSE, and_media_codec[i].fmt_id,
                           &enc_name, &num_enc);

            for (enc_idx = 0; enc_idx < num_enc ;++enc_idx, ++enc_name) {
                if (codec_exists(enc_name)) {
                    break;
                }
            }
            if (enc_idx == num_enc)
                continue;
        }

        get_codec_name(PJ_FALSE, PJ_TRUE, and_media_codec[i].fmt_id,
                       &dec_name, &num_dec);
        for (dec_idx = 0; dec_idx < num_dec ;++dec_idx, ++dec_name) {
            if (codec_exists(dec_name)) {
                break;
            }
        }
        if (dec_idx == num_dec) {
            get_codec_name(PJ_FALSE, PJ_FALSE, and_media_codec[i].fmt_id,
                           &dec_name, &num_dec);
            for (dec_idx = 0; dec_idx < num_dec ;++dec_idx, ++dec_name) {
                if (codec_exists(dec_name)) {
                    break;
                }
            }
            if (dec_idx == num_dec)
                continue;
        }

#if PJMEDIA_AND_MEDIA_PREFER_PLATFORM_VID_DEC
        {
            pj_str_t *preferred = platform_decoder(i,
                                                   and_media_codec[i].mime_type);

            fallback_dec_name[i] = NULL;
            if (preferred && pj_strcmp(preferred, dec_name) != 0) {
                fallback_dec_name[i] = dec_name;
                dec_name = preferred;
            }
        }
#endif

        and_media_codec[i].encoder_name = enc_name;
        and_media_codec[i].decoder_name = dec_name;
        PJ_LOG(4, (THIS_FILE, "Found encoder [%d]: %.*s and decoder: %.*s ",
                   *count, (int)enc_name->slen, enc_name->ptr,
                   (int)dec_name->slen, dec_name->ptr));
        add_codec(&and_media_codec[i], count, info);
        and_media_codec[i].enabled = PJ_TRUE;
    }

    return PJ_SUCCESS;
}

static void create_codec(struct and_media_codec_data *and_media_data)
{
    char *enc_name;

    if (!and_media_codec[and_media_data->codec_idx].encoder_name ||
        !and_media_codec[and_media_data->codec_idx].decoder_name)
    {
        return;
    }

    enc_name = and_media_codec[and_media_data->codec_idx].encoder_name->ptr;

    if (!and_media_data->enc) {
        and_media_data->enc = AMediaCodec_createCodecByName(enc_name);
        if (!and_media_data->enc) {
            PJ_LOG(4, (THIS_FILE, "Failed creating encoder: %s", enc_name));
        }
        pj_atomic_queue_create(and_media_data->pool,
                               BUFFER_MAX_ITEM,
                               sizeof(and_med_buf_info),
                               "enc_input_buf",
                               &and_media_data->enc_avail_input_buf);
        pj_atomic_queue_create(and_media_data->pool,
                               BUFFER_MAX_ITEM,
                               sizeof(and_med_buf_info),
                               "enc_output_buf",
                               &and_media_data->enc_avail_output_buf);
    }

    if (!and_media_data->dec) {
        and_media_data->dec_name =
                        and_media_codec[and_media_data->codec_idx].decoder_name;
        and_media_data->dec =
                AMediaCodec_createCodecByName(and_media_data->dec_name->ptr);
        if (!and_media_data->dec) {
            PJ_LOG(4, (THIS_FILE, "Failed creating decoder: %s",
                       and_media_data->dec_name->ptr));
            if (use_fallback_decoder(and_media_data)) {
                and_media_data->dec = AMediaCodec_createCodecByName(
                                                and_media_data->dec_name->ptr);
            }
        }
        pj_atomic_queue_create(and_media_data->pool,
                               BUFFER_MAX_ITEM,
                               sizeof(and_med_buf_info),
                               "dec_input_buf",
                               &and_media_data->dec_avail_input_buf);
        pj_atomic_queue_create(and_media_data->pool,
                               BUFFER_MAX_ITEM,
                               sizeof(and_med_buf_info),
                               "dec_output_buf",
                               &and_media_data->dec_avail_output_buf);
    }

    PJ_LOG(4, (THIS_FILE, "Created encoder: %s, decoder: %s", enc_name,
               and_media_data->dec_name->ptr));
}

static pj_status_t and_media_alloc_codec(pjmedia_vid_codec_factory *factory,
                                     const pjmedia_vid_codec_info *info,
                                     pjmedia_vid_codec **p_codec)
{
    pj_pool_t *pool;
    pjmedia_vid_codec *codec;
    and_media_codec_data *and_media_data;
    int i, idx;

    PJ_ASSERT_RETURN(factory == &and_media_factory.base && info && p_codec,
                     PJ_EINVAL);

    idx = -1;
    for (i = 0; i < PJ_ARRAY_SIZE(and_media_codec); ++i) {
        if ((info->fmt_id == and_media_codec[i].fmt_id) &&
            (and_media_codec[i].enabled))
        {
            idx = i;
            break;
        }
    }
    if (idx == -1) {
        *p_codec = NULL;
        return PJMEDIA_CODEC_EFAILED;
    }

    *p_codec = NULL;
    pool = pj_pool_create(and_media_factory.pf, "anmedvid%p", 512, 512, NULL);
    if (!pool)
        return PJ_ENOMEM;

    /* codec instance */
    codec = PJ_POOL_ZALLOC_T(pool, pjmedia_vid_codec);
    codec->factory = factory;
    codec->op = &and_media_codec_op;

    /* codec data */
    and_media_data = PJ_POOL_ZALLOC_T(pool, and_media_codec_data);
    and_media_data->enc_output_buf_idx = -1;
    and_media_data->pool = pool;
    and_media_data->codec_idx = idx;
    codec->codec_data = and_media_data;

    create_codec(and_media_data);
    if (!and_media_data->enc || !and_media_data->dec) {
        goto on_error;
    }

    *p_codec = codec;
    return PJ_SUCCESS;

on_error:
    /* Nothing has been started yet, so skip stop() before deleting. The
     * teardown in and_media_dealloc_codec() then just no-ops on the codecs
     * and goes on to destroy the queues.
     */
    destroy_codec_instance(&and_media_data->enc, PJ_FALSE);
    destroy_codec_instance(&and_media_data->dec, PJ_FALSE);
    and_media_dealloc_codec(factory, codec);
    return PJMEDIA_CODEC_EFAILED;
}

static pj_status_t and_media_dealloc_codec(pjmedia_vid_codec_factory *factory,
                                       pjmedia_vid_codec *codec )
{
    and_media_codec_data *and_media_data;

    PJ_ASSERT_RETURN(codec, PJ_EINVAL);

    PJ_UNUSED_ARG(factory);

    and_media_data = (and_media_codec_data*) codec->codec_data;

    /* The queues are not allocated from the pool, so they must be destroyed
     * even when the codec instance itself is already gone, e.g. after a
     * failed recreation left ->dec NULL.
     */
    destroy_codec_instance(&and_media_data->enc, PJ_TRUE);
    if (and_media_data->enc_avail_input_buf) {
        pj_atomic_queue_destroy(and_media_data->enc_avail_input_buf);
        and_media_data->enc_avail_input_buf = NULL;
    }
    if (and_media_data->enc_avail_output_buf) {
        pj_atomic_queue_destroy(and_media_data->enc_avail_output_buf);
        and_media_data->enc_avail_output_buf = NULL;
    }

    destroy_codec_instance(&and_media_data->dec, PJ_TRUE);
    if (and_media_data->dec_avail_input_buf) {
        pj_atomic_queue_destroy(and_media_data->dec_avail_input_buf);
        and_media_data->dec_avail_input_buf = NULL;
    }
    if (and_media_data->dec_avail_output_buf) {
        pj_atomic_queue_destroy(and_media_data->dec_avail_output_buf);
        and_media_data->dec_avail_output_buf = NULL;
    }
    pj_pool_release(and_media_data->pool);
    return PJ_SUCCESS;
}

static pj_status_t and_media_codec_init(pjmedia_vid_codec *codec,
                                    pj_pool_t *pool )
{
    PJ_ASSERT_RETURN(codec && pool, PJ_EINVAL);
    PJ_UNUSED_ARG(codec);
    PJ_UNUSED_ARG(pool);
    return PJ_SUCCESS;
}

static pj_status_t and_media_codec_open(pjmedia_vid_codec *codec,
                                    pjmedia_vid_codec_param *codec_param)
{
    and_media_codec_data *and_media_data;
    pjmedia_vid_codec_param *param;
    pj_status_t status = PJ_SUCCESS;

    and_media_data = (and_media_codec_data*) codec->codec_data;
    and_media_data->prm = pjmedia_vid_codec_param_clone( and_media_data->pool,
                                                     codec_param);
    param = and_media_data->prm;
    if (and_media_codec[and_media_data->codec_idx].open_codec) {
        status = and_media_codec[and_media_data->codec_idx].open_codec(
                                                                and_media_data);
        if (status != PJ_SUCCESS)
            return status;
    }

    if (API_AT_LEAST(28)) {
        AMediaCodecOnAsyncNotifyCallback async_cb = {&and_med_on_input_avail,
                                                     &and_med_on_output_avail,
                                                     &and_med_on_format_changed,
                                                     &and_med_on_error};

        AMediaCodec_setAsyncNotifyCallback(and_media_data->enc, async_cb,
                                           and_media_data);
        AMediaCodec_setAsyncNotifyCallback(and_media_data->dec, async_cb,
                                           and_media_data);
    }
    and_media_data->whole = (param->packing == PJMEDIA_VID_PACKING_WHOLE);
    status = configure_encoder(and_media_data);
    if (status != PJ_SUCCESS) {
        return PJMEDIA_CODEC_EFAILED;
    }
    status = configure_decoder(and_media_data);
    /* Try the fallback decoder before giving up. */
    if (status != PJ_SUCCESS && use_fallback_decoder(and_media_data))
    {
        status = do_recreate_decoder(and_media_data);
    }
    if (status != PJ_SUCCESS) {
        return PJMEDIA_CODEC_EFAILED;
    }
    if (and_media_data->dec_buf_size == 0) {
        and_media_data->dec_buf_size = (MAX_RX_WIDTH * MAX_RX_HEIGHT * 3 >> 1) +
                                       (MAX_RX_WIDTH);
    }
    and_media_data->dec_buf = (pj_uint8_t*)pj_pool_alloc(and_media_data->pool,
                                                  and_media_data->dec_buf_size);
    /* Need to update param back after values are negotiated */
    pj_memcpy(codec_param, param, sizeof(*codec_param));

    return PJ_SUCCESS;
}

static pj_status_t and_media_codec_close(pjmedia_vid_codec *codec)
{
    PJ_ASSERT_RETURN(codec, PJ_EINVAL);
    PJ_UNUSED_ARG(codec);
    return PJ_SUCCESS;
}

static pj_status_t and_media_codec_modify(pjmedia_vid_codec *codec,
                                      const pjmedia_vid_codec_param *param)
{
    PJ_ASSERT_RETURN(codec && param, PJ_EINVAL);
    PJ_UNUSED_ARG(codec);
    PJ_UNUSED_ARG(param);
    return PJ_EINVALIDOP;
}

static pj_status_t and_media_codec_get_param(pjmedia_vid_codec *codec,
                                         pjmedia_vid_codec_param *param)
{
    struct and_media_codec_data *and_media_data;

    PJ_ASSERT_RETURN(codec && param, PJ_EINVAL);

    and_media_data = (and_media_codec_data*) codec->codec_data;
    pj_memcpy(param, and_media_data->prm, sizeof(*param));

    return PJ_SUCCESS;
}

static pj_status_t and_media_codec_encode_begin(pjmedia_vid_codec *codec,
                                            const pjmedia_vid_encode_opt *opt,
                                            const pjmedia_frame *input,
                                            unsigned out_size,
                                            pjmedia_frame *output,
                                            pj_bool_t *has_more)
{
    struct and_media_codec_data *and_media_data;
    and_med_buf_info buf_info;
    media_status_t am_status;
    pj_size_t output_size;
    pj_uint8_t *input_buf = NULL;
    pj_uint8_t *output_buf;
    pj_atomic_queue_t *queue;

    PJ_ASSERT_RETURN(codec && input && out_size && output && has_more,
                     PJ_EINVAL);

    and_media_data = (and_media_codec_data*) codec->codec_data;
    pj_bzero(&buf_info, sizeof(buf_info));

    if (opt && opt->force_keyframe) {
#if __ANDROID_API__ >=26
        AMediaFormat *vid_fmt = NULL;
        media_status_t am_status;

        vid_fmt = AMediaFormat_new();
        if (!vid_fmt) {
            return PJMEDIA_CODEC_EFAILED;
        }
        AMediaFormat_setInt32(vid_fmt, AND_MEDIA_KEY_REQUEST_SYNCF, 0);
        am_status = AMediaCodec_setParameters(and_media_data->enc, vid_fmt);

        if (am_status != AMEDIA_OK)
            PJ_LOG(4,(THIS_FILE, "Encoder setParameters failed %d", am_status));

        AMediaFormat_delete(vid_fmt);
#else
        PJ_LOG(5, (THIS_FILE, "Encoder cannot be forced to send keyframe"));
#endif
    }

    queue = and_media_data->enc_avail_input_buf;
    if (pj_atomic_queue_get(queue, &buf_info) != PJ_SUCCESS ||
        buf_info.index < 0)
    {
        PJ_LOG(4,(THIS_FILE, "Encoder failed to get input Buffer[%d]",
                  buf_info.index));
        goto on_return;
    }

    input_buf = AMediaCodec_getInputBuffer(and_media_data->enc,
                                           buf_info.index, &output_size);
    if (input_buf && output_size >= input->size) {
        pj_memcpy(input_buf, input->buf, input->size);
        am_status = AMediaCodec_queueInputBuffer(and_media_data->enc,
                                     buf_info.index, 0, input->size, 0, 0);
        if (am_status != AMEDIA_OK) {
            PJ_LOG(4, (THIS_FILE, "Encoder queueInputBuffer return %d",
                       am_status));
            goto on_return;
        }
    } else {
        if (!input_buf) {
            PJ_LOG(4,(THIS_FILE, "Encoder getInputBuffer "
                                 "returns no input buff"));
        } else {
            PJ_LOG(4,(THIS_FILE, "Encoder getInputBuffer "
                                 "size: %lu, expecting %lu.",
                                 (unsigned long)output_size,
                                 (unsigned long)input->size));
        }
        goto on_return;
    }

    queue = and_media_data->enc_avail_output_buf;
    if (pj_atomic_queue_get(queue, &buf_info) != PJ_SUCCESS ||
        buf_info.index < 0)
    {
        PJ_LOG(4, (THIS_FILE, "Encoder failed to get output Buffer[%d]",
                   buf_info.index));
        goto on_return;
    }
    and_media_data->enc_output_buf_idx = buf_info.index;
    and_media_data->enc_buf_info.size = buf_info.size;
    and_media_data->enc_buf_info.flags = buf_info.flags;
    output_buf = AMediaCodec_getOutputBuffer(and_media_data->enc,
                                             buf_info.index,
                                             &output_size);
    if (!output_buf) {
        PJ_LOG(4, (THIS_FILE, "Encoder failed getting output buffer, "
                   "buffer size %d, offset %d, flags %d",
                   and_media_data->enc_buf_info.size,
                   and_media_data->enc_buf_info.offset,
                   and_media_data->enc_buf_info.flags));
        goto on_return;
    }
    and_media_data->enc_processed = 0;
    and_media_data->enc_frame_whole = output_buf;
    and_media_data->enc_output_buf_idx = buf_info.index;
    and_media_data->enc_frame_size = and_media_data->enc_buf_info.size;

    if (and_media_codec[and_media_data->codec_idx].process_encode) {
        pj_status_t status;

        status = and_media_codec[and_media_data->codec_idx].process_encode(
                                                            and_media_data);

        if (status != PJ_SUCCESS)
            goto on_return;
    }

    if(and_media_data->enc_buf_info.flags & AND_MEDIA_FRM_TYPE_KEYFRAME) {
        output->bit_info |= PJMEDIA_VID_FRM_KEYFRAME;
    }

    if (and_media_data->whole) {
        unsigned payload_size = 0;
        unsigned start_data = 0;

        *has_more = PJ_FALSE;

        if ((and_media_data->prm->enc_fmt.id == PJMEDIA_FORMAT_H264) &&
            (and_media_data->enc_buf_info.flags &
                                               AND_MEDIA_FRM_TYPE_KEYFRAME))
        {
            h264_codec_data *h264_data =
                                 (h264_codec_data *)and_media_data->ex_data;
            start_data = h264_data->enc_sps_pps_len;
            pj_memcpy(output->buf, h264_data->enc_sps_pps_buf,
                      h264_data->enc_sps_pps_len);
        }

        payload_size = and_media_data->enc_buf_info.size + start_data;

        if (payload_size > out_size)
            return PJMEDIA_CODEC_EFRMTOOSHORT;

        output->type = PJMEDIA_FRAME_TYPE_VIDEO;
        output->size = payload_size;
        output->timestamp = input->timestamp;
        pj_memcpy((pj_uint8_t*)output->buf+start_data,
                  and_media_data->enc_frame_whole,
                  and_media_data->enc_buf_info.size);

        AMediaCodec_releaseOutputBuffer(and_media_data->enc,
                                        buf_info.index,
                                        0);
        and_media_data->enc_output_buf_idx = -1;

        return PJ_SUCCESS;
    }

    return and_media_codec_encode_more(codec, out_size, output, has_more);

on_return:
    output->size = 0;
    output->type = PJMEDIA_FRAME_TYPE_NONE;
    *has_more = PJ_FALSE;
    return PJ_SUCCESS;
}

static pj_status_t and_media_codec_encode_more(pjmedia_vid_codec *codec,
                                           unsigned out_size,
                                           pjmedia_frame *output,
                                           pj_bool_t *has_more)
{
    struct and_media_codec_data *and_media_data;
    pj_status_t status = PJ_SUCCESS;

    PJ_ASSERT_RETURN(codec && out_size && output && has_more, PJ_EINVAL);

    and_media_data = (and_media_codec_data*) codec->codec_data;

    status = and_media_codec[and_media_data->codec_idx].encode_more(
                                                            and_media_data,
                                                            out_size, output,
                                                            has_more);
    if (!(*has_more) && and_media_data->enc_output_buf_idx >= 0) {
        AMediaCodec_releaseOutputBuffer(and_media_data->enc,
                                        and_media_data->enc_output_buf_idx,
                                        0);
        and_media_data->enc_output_buf_idx = -1;
    }

    return status;
}

/* Copies a decoded picture to buf as I420, from I420 or NV12, with planes
 * possibly padded in width (stride_len) and in height (slice_height), as
 * hardware decoders output. The picture starts at crop_left, crop_top.
 */
static int write_yuv(pj_uint8_t *buf,
                     pj_int32_t buf_len, // from "and_med_buf_info.size", it is "pj_int32_t"
                     pj_uint8_t *input,
                     pj_size_t input_len,
                     unsigned stride_len,
                     unsigned slice_height,
                     int color_fmt,
                     unsigned crop_left,
                     unsigned crop_top,
                     unsigned input_width,
                     unsigned input_height)
{
    pj_uint8_t *dst = buf;
    pj_uint8_t *input_ptr = input;
    pj_size_t req_buf_size = input_width * input_height * 3 / 2;
    pj_size_t req_input_size;
    unsigned half_stride;
    unsigned half_width = input_width / 2;
    unsigned half_height = input_height / 2;
    pj_uint8_t *chroma;
    unsigned chroma_left = crop_left / 2;
    unsigned chroma_top = crop_top / 2;
    unsigned i, j;

    /* No chroma row: the size checks below would wrap. */
    if (half_height == 0)
        return -1;

    if (stride_len < crop_left + input_width)
        stride_len = crop_left + input_width;
    if (slice_height < crop_top + input_height)
        slice_height = crop_top + input_height;
    half_stride = stride_len / 2;
    chroma = input + (pj_size_t)stride_len * slice_height;

    if (color_fmt == AND_MEDIA_I420_SEMIPLANAR_FMT ||
        color_fmt == AND_MEDIA_I420_PACKED_SEMIPLANAR_FMT)
    {
        /* One plane of interleaved U and V, full stride wide. */
        chroma += (pj_size_t)stride_len * chroma_top + 2 * chroma_left;
        req_input_size = (chroma - input) +
                         (pj_size_t)stride_len * (half_height - 1) +
                         2 * half_width;
    } else {
        /* U then V, half stride wide and half slice height high. */
        chroma += (pj_size_t)half_stride * chroma_top + chroma_left;
        req_input_size = (chroma - input) +
                         (pj_size_t)half_stride * (slice_height / 2) +
                         (pj_size_t)half_stride * (half_height - 1) +
                         half_width;
    }
    if (buf_len < (pj_int32_t)req_buf_size || input_len < req_input_size)
        return -1;

    input_ptr += (pj_size_t)stride_len * crop_top + crop_left;
    for (i = 0; i < input_height; i++) {
        pj_memcpy(dst, input_ptr, input_width);
        input_ptr += stride_len;
        dst += input_width;
    }

    if (color_fmt == AND_MEDIA_I420_SEMIPLANAR_FMT ||
        color_fmt == AND_MEDIA_I420_PACKED_SEMIPLANAR_FMT)
    {
        pj_uint8_t *u = dst;
        pj_uint8_t *v = dst + half_width * half_height;

        for (i = 0; i < half_height; i++) {
            const pj_uint8_t *uv = chroma + (pj_size_t)i * stride_len;

            for (j = 0; j < half_width; j++) {
                u[j] = uv[2 * j];
                v[j] = uv[2 * j + 1];
            }
            u += half_width;
            v += half_width;
        }
        dst += 2 * half_width * half_height;
    } else {
        input_ptr = chroma;
        for (i = 0; i < half_height; i++) {
            pj_memcpy(dst, input_ptr, half_width);
            input_ptr += half_stride;
            dst += half_width;
        }

        input_ptr = chroma + (pj_size_t)half_stride * (slice_height / 2);
        for (i = 0; i < half_height; i++) {
            pj_memcpy(dst, input_ptr, half_width);
            input_ptr += half_stride;
            dst += half_width;
        }
    }

    return dst - buf;
}

static pj_bool_t and_media_get_input_buffer(
                                    struct and_media_codec_data *and_media_data)
{
    and_med_buf_info buf_info;
    pj_atomic_queue_t *queue = and_media_data->dec_avail_input_buf;

    pj_bzero(&buf_info, sizeof(buf_info));
    if (pj_atomic_queue_get(queue, &buf_info) != PJ_SUCCESS ||
         buf_info.index < 0)
    {
        PJ_LOG(4,(THIS_FILE, "Decoder failed to get input Buffer [%d]",
                  buf_info.index));
        return PJ_FALSE;
    }

    and_media_data->dec_input_buf_len = 0;
    and_media_data->dec_input_buf_idx = buf_info.index;
    and_media_data->dec_input_buf = AMediaCodec_getInputBuffer(
                                       and_media_data->dec,
                                       buf_info.index,
                                       &and_media_data->dec_input_buf_max_size);
    return PJ_TRUE;
}

static pj_status_t and_media_decode(pjmedia_vid_codec *codec,
                                struct and_media_codec_data *and_media_data,
                                pj_uint8_t *input_buf, unsigned buf_size,
                                int buf_flag, pj_timestamp *input_ts,
                                pj_bool_t write_output, pjmedia_frame *output)
{
    pj_status_t status = PJ_SUCCESS;
    pj_size_t output_size;
    int len = 0;
    media_status_t am_status;
    and_med_buf_info buf_info;
    pj_uint8_t *output_buf;
    pj_atomic_queue_t *queue;

    /* Don't feed or read a decoder that is to be recreated. */
    if (and_media_data->dec_fatal_error)
        return status;

    pj_bzero(&buf_info, sizeof(buf_info));
    if (and_media_data->format_changed) {
        unsigned new_width = and_media_data->new_size.w;
        unsigned new_height = and_media_data->new_size.h;

        and_media_data->dec_crop_left = and_media_data->new_crop_left;
        and_media_data->dec_crop_top = and_media_data->new_crop_top;
        and_media_data->dec_stride_len = and_media_data->new_stride;
        and_media_data->dec_slice_height = and_media_data->new_slice_height;
        and_media_data->dec_color_fmt = and_media_data->new_color_fmt;
        if (!dec_color_fmt_supported(and_media_data->dec_color_fmt)) {
            /* A layout write_yuv() can't copy, e.g. a vendor tiled one. */
            PJ_LOG(3, (THIS_FILE, "Decoder output colour format 0x%x not "
                       "supported", and_media_data->dec_color_fmt));
            if (use_fallback_decoder(and_media_data)) {
                /* Drop this frame, the next decode recreates the decoder. */
                and_media_data->format_changed = PJ_FALSE;
                and_media_data->dec_fatal_error = PJ_TRUE;
                return status;
            }
        }
        if (new_width != and_media_data->prm->dec_fmt.det.vid.size.w ||
            new_height != and_media_data->prm->dec_fmt.det.vid.size.h)
        {
            pjmedia_event event;

            and_media_data->prm->dec_fmt.det.vid.size.w = new_width;
            and_media_data->prm->dec_fmt.det.vid.size.h = new_height;

            PJ_LOG(4,(THIS_FILE, "Frame size changed to %dx%d",
                      and_media_data->prm->dec_fmt.det.vid.size.w,
                      and_media_data->prm->dec_fmt.det.vid.size.h));

            /* Broadcast format changed event */
            pjmedia_event_init(&event, PJMEDIA_EVENT_FMT_CHANGED,
                               NULL, codec);
            event.data.fmt_changed.dir = PJMEDIA_DIR_DECODING;
            pjmedia_format_copy(&event.data.fmt_changed.new_fmt,
                                &and_media_data->prm->dec_fmt);
            pjmedia_event_publish(NULL, codec, &event,
                                  PJMEDIA_EVENT_PUBLISH_DEFAULT);
        }

        and_media_data->format_changed = PJ_FALSE;
    }

    if (and_media_data->dec_input_buf &&
        (and_media_data->dec_input_buf_len + buf_size >
         and_media_data->dec_input_buf_max_size))
    {
        am_status = AMediaCodec_queueInputBuffer(and_media_data->dec,
                                            and_media_data->dec_input_buf_idx,
                                            0,
                                            and_media_data->dec_input_buf_len,
                                            input_ts->u32.lo,
                                            buf_flag);
        if (am_status != AMEDIA_OK) {
            PJ_LOG(4,(THIS_FILE, "Decoder queueInputBuffer idx[%ld] return %d",
                    and_media_data->dec_input_buf_idx, am_status));
            return status;
        }
        and_media_data->dec_input_buf = NULL;
    }

    if (and_media_data->dec_input_buf == NULL) {
        and_media_get_input_buffer(and_media_data);

        if (and_media_data->dec_input_buf == NULL) {
            PJ_LOG(4,(THIS_FILE, "Decoder failed getting input buffer"));
            return status;
        }
    }
    if (and_media_data->dec_input_buf_len + buf_size >
        and_media_data->dec_input_buf_max_size)
    {
        PJ_LOG(4,(THIS_FILE, "Decoder input buffer too small (%lu), "
                  "dropping %u bytes",
                  (unsigned long)and_media_data->dec_input_buf_max_size,
                  buf_size));
        buf_size = 0;
    }
    pj_memcpy(and_media_data->dec_input_buf + and_media_data->dec_input_buf_len,
              input_buf, buf_size);

    and_media_data->dec_input_buf_len += buf_size;

    if (!write_output)
        return status;

    am_status = AMediaCodec_queueInputBuffer(and_media_data->dec,
                                             and_media_data->dec_input_buf_idx,
                                             0,
                                             and_media_data->dec_input_buf_len,
                                             input_ts->u32.lo,
                                             buf_flag);
    if (am_status != AMEDIA_OK) {
        PJ_LOG(4,(THIS_FILE, "Decoder queueInputBuffer failed return %d",
                  am_status));
        and_media_data->dec_input_buf = NULL;
        return status;
    }
    and_media_data->dec_input_buf_len += buf_size;

    pj_bzero(&buf_info, sizeof(buf_info));
    queue = and_media_data->dec_avail_output_buf;
    if (pj_atomic_queue_get(queue, &buf_info) != PJ_SUCCESS ||
        buf_info.index < 0)
    {
        PJ_LOG(4,(THIS_FILE, "Decoder failed to get output Buffer[%d]",
                  buf_info.index));
        return status;
    }

    output_buf = AMediaCodec_getOutputBuffer(and_media_data->dec,
                                             buf_info.index,
                                             &output_size);
    if (output_buf == NULL) {
        am_status = AMediaCodec_releaseOutputBuffer(and_media_data->dec,
                                        buf_info.index, 0);
        PJ_LOG(4,(THIS_FILE, "Decoder getOutputBuffer failed"));
        return status;
    }

    len = write_yuv((pj_uint8_t *)output->buf,
                    output->size,
                    output_buf, // android media output buffer, here it is used as input for our "output" buffer
                    output_size, // size of android media output buffer
                    and_media_data->dec_stride_len,
                    and_media_data->dec_slice_height,
                    and_media_data->dec_color_fmt,
                    and_media_data->dec_crop_left,
                    and_media_data->dec_crop_top,
                    and_media_data->prm->dec_fmt.det.vid.size.w,
                    and_media_data->prm->dec_fmt.det.vid.size.h);

    am_status = AMediaCodec_releaseOutputBuffer(and_media_data->dec,
                                                buf_info.index, 0);

    if (len > 0) {
        if (!and_media_data->dec_has_output_frame) {
            output->type = PJMEDIA_FRAME_TYPE_VIDEO;
            output->size = len;
            output->timestamp = *input_ts;

            and_media_data->dec_has_output_frame = PJ_TRUE;
        }
    } else {
        status = PJMEDIA_CODEC_EFRMTOOSHORT;
    }
    return status;
}

static pj_status_t and_media_codec_decode(pjmedia_vid_codec *codec,
                                          pj_size_t count,
                                          pjmedia_frame packets[],
                                          unsigned out_size,
                                          pjmedia_frame *output)
{
    struct and_media_codec_data *and_media_data;
    pj_status_t status = PJ_EINVAL;

    PJ_ASSERT_RETURN(codec && count && packets && out_size && output,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(output->buf, PJ_EINVAL);

    and_media_data = (and_media_codec_data*) codec->codec_data;

    if (and_media_data->dec_fatal_error) {
        status = recreate_decoder(and_media_data);
        if (status != PJ_SUCCESS)
            return status;
    }

    and_media_data->dec_has_output_frame = PJ_FALSE;
    and_media_data->dec_input_buf = NULL;
    and_media_data->dec_input_buf_len = 0;

    if (and_media_codec[and_media_data->codec_idx].decode) {
        status = and_media_codec[and_media_data->codec_idx].decode(codec, count,
                                                           packets, out_size,
                                                           output);
    }
    if (status != PJ_SUCCESS) {
        return status;
    }
    if (!and_media_data->dec_has_output_frame) {
        pjmedia_event event;

        /* Broadcast missing keyframe event */
        pjmedia_event_init(&event, PJMEDIA_EVENT_KEYFRAME_MISSING,
                           &packets[0].timestamp, codec);
        pjmedia_event_publish(NULL, codec, &event,
                              PJMEDIA_EVENT_PUBLISH_DEFAULT);

        PJ_LOG(4,(THIS_FILE, "Decoder couldn't produce output frame"));

        output->type = PJMEDIA_FRAME_TYPE_NONE;
        output->size = 0;
        output->timestamp = packets[0].timestamp;
    }
    return PJ_SUCCESS;
}

#if PJMEDIA_HAS_AND_MEDIA_H264

static pj_status_t open_h264(and_media_codec_data *and_media_data)
{
    pj_status_t status;
    pjmedia_vid_codec_param *param = and_media_data->prm;
    pjmedia_h264_packetizer_cfg  pktz_cfg;
    pjmedia_vid_codec_h264_fmtp  h264_fmtp;
    h264_codec_data *h264_data;

    /* Parse remote fmtp */
    pj_bzero(&h264_fmtp, sizeof(h264_fmtp));
    status = pjmedia_vid_codec_h264_parse_fmtp(&param->enc_fmtp,
                                               &h264_fmtp);
    if (status != PJ_SUCCESS)
        return status;

    /* Apply SDP fmtp to format in codec param */
    if (!param->ignore_fmtp) {
        status = pjmedia_vid_codec_h264_apply_fmtp(param);
        if (status != PJ_SUCCESS)
            return status;
    }
    h264_data = PJ_POOL_ZALLOC_T(and_media_data->pool, h264_codec_data);
    if (!h264_data)
        return PJ_ENOMEM;

    pj_bzero(&pktz_cfg, sizeof(pktz_cfg));
    pktz_cfg.mtu = param->enc_mtu;
    pktz_cfg.unpack_nal_start = 4;
    /* Packetization mode */
    if (h264_fmtp.packetization_mode == 0)
        pktz_cfg.mode = PJMEDIA_H264_PACKETIZER_MODE_SINGLE_NAL;
    else if (h264_fmtp.packetization_mode == 1)
        pktz_cfg.mode = PJMEDIA_H264_PACKETIZER_MODE_NON_INTERLEAVED;
    else
        return PJ_ENOTSUP;

    /* Android H264 only supports Non Interleaved mode. */
    pktz_cfg.mode = PJMEDIA_H264_PACKETIZER_MODE_NON_INTERLEAVED;
    status = pjmedia_h264_packetizer_create(and_media_data->pool, &pktz_cfg,
                                            &h264_data->pktz);
    if (status != PJ_SUCCESS)
        return status;

    and_media_data->ex_data = h264_data;
    and_media_data->dec_buf_size = (MAX_RX_WIDTH * MAX_RX_HEIGHT * 3 >> 1) +
                                   (MAX_RX_WIDTH);

    /* If available, use the "sprop-parameter-sets" fmtp from remote SDP
     * to create the decoder.
     */
    if (h264_fmtp.sprop_param_sets_len) {
        const pj_uint8_t start_code[3] = { 0, 0, 1 };
        const int code_size = PJ_ARRAY_SIZE(start_code);
        const pj_uint8_t med_start_code[4] = { 0, 0, 0, 1 };
        const int med_code_size = PJ_ARRAY_SIZE(med_start_code);
        unsigned i, j;

        for (i = h264_fmtp.sprop_param_sets_len - code_size;
             i >= code_size; i--)
        {
            for (j = 0; j < code_size; j++) {
                if (h264_fmtp.sprop_param_sets[i + j] != start_code[j]) {
                    break;
                }
            }
        }

        if (i >= code_size) {
            h264_data->dec_sps_len = i + med_code_size - code_size;
            h264_data->dec_pps_len = h264_fmtp.sprop_param_sets_len +
                med_code_size - code_size - i;

            h264_data->dec_sps_buf = (pj_uint8_t *)pj_pool_alloc(
                                and_media_data->pool, h264_data->dec_sps_len);
            h264_data->dec_pps_buf = (pj_uint8_t *)pj_pool_alloc(
                                and_media_data->pool, h264_data->dec_pps_len);

            pj_memcpy(h264_data->dec_sps_buf, med_start_code,
                      med_code_size);
            pj_memcpy(h264_data->dec_sps_buf + med_code_size,
                      &h264_fmtp.sprop_param_sets[code_size],
                      h264_data->dec_sps_len - med_code_size);
            pj_memcpy(h264_data->dec_pps_buf, med_start_code,
                      med_code_size);
            pj_memcpy(h264_data->dec_pps_buf + med_code_size,
                      &h264_fmtp.sprop_param_sets[i + code_size],
                      h264_data->dec_pps_len - med_code_size);
        }
    }
    return status;
}

static pj_status_t process_encode_h264(and_media_codec_data *and_media_data)
{
    pj_status_t status = PJ_SUCCESS;
    h264_codec_data *h264_data;

    h264_data = (h264_codec_data *)and_media_data->ex_data;
    if (and_media_data->enc_buf_info.flags & AND_MEDIA_FRM_TYPE_CONFIG) {

        /*
        * Config data or SPS+PPS. Update the SPS and PPS buffer,
        * this will be sent later when sending Keyframe.
        */
        h264_data->enc_sps_pps_len = PJ_MIN(and_media_data->enc_buf_info.size,
                                        sizeof(h264_data->enc_sps_pps_buf));
        pj_memcpy(h264_data->enc_sps_pps_buf, and_media_data->enc_frame_whole,
                  h264_data->enc_sps_pps_len);

        AMediaCodec_releaseOutputBuffer(and_media_data->enc,
                                        and_media_data->enc_output_buf_idx,
                                        0);
        and_media_data->enc_output_buf_idx = -1;

        return PJ_EIGNORED;
    }
    if (and_media_data->enc_buf_info.flags & AND_MEDIA_FRM_TYPE_KEYFRAME) {
        h264_data->enc_sps_pps_ex = PJ_TRUE;
        and_media_data->enc_frame_size = h264_data->enc_sps_pps_len;
    } else {
        h264_data->enc_sps_pps_ex = PJ_FALSE;
    }

    /* Android 16+ returns read-only DMA buffers from AMediaCodec_getOutputBuffer.
     * The H264 packetizer writes FU-A headers back into the buffer, so we must
     * work on a writable copy. Skip in whole mode — the frame is only read there.
     * Grow the buffer via pool when needed.
     */
    if (!and_media_data->whole) {
        unsigned frame_size = and_media_data->enc_buf_info.size;

        if (frame_size > h264_data->enc_frame_buf_size) {
            /* Allocate 2x to reduce the frequency of future reallocations. */
            h264_data->enc_frame_buf = (pj_uint8_t *)pj_pool_alloc(
                                            and_media_data->pool,
                                            frame_size * 2);
            if (!h264_data->enc_frame_buf) {
                AMediaCodec_releaseOutputBuffer(and_media_data->enc,
                                        and_media_data->enc_output_buf_idx,
                                        0);
                and_media_data->enc_output_buf_idx = -1;
                return PJ_ENOMEM;
            }
            h264_data->enc_frame_buf_size = frame_size * 2;
        }
        pj_memcpy(h264_data->enc_frame_buf, and_media_data->enc_frame_whole,
                  frame_size);
        and_media_data->enc_frame_whole = h264_data->enc_frame_buf;

        /* The MediaCodec output buffer is no longer needed; release it now
         * so the codec is not starved of output buffers during packetization.
         * Set enc_output_buf_idx to -1 so encode_more does not double-release.
         */
        AMediaCodec_releaseOutputBuffer(and_media_data->enc,
                                        and_media_data->enc_output_buf_idx,
                                        0);
        and_media_data->enc_output_buf_idx = -1;
    }

    return status;
}

static pj_status_t encode_more_h264(and_media_codec_data *and_media_data,
                                    unsigned out_size,
                                    pjmedia_frame *output,
                                    pj_bool_t *has_more)
{
    const pj_uint8_t *payload;
    pj_size_t payload_len;
    pj_status_t status;
    pj_uint8_t *data_buf = NULL;
    h264_codec_data *h264_data;

    h264_data = (h264_codec_data *)and_media_data->ex_data;
    if (h264_data->enc_sps_pps_ex) {
        data_buf = h264_data->enc_sps_pps_buf;
    } else {
        data_buf = and_media_data->enc_frame_whole;
    }
    /* We have outstanding frame in packetizer */
    status = pjmedia_h264_packetize(h264_data->pktz,
                                    data_buf,
                                    and_media_data->enc_frame_size,
                                    &and_media_data->enc_processed,
                                    &payload, &payload_len);
    if (status != PJ_SUCCESS) {
        /* Reset */
        and_media_data->enc_frame_size = and_media_data->enc_processed = 0;
        *has_more = (and_media_data->enc_processed <
                     and_media_data->enc_frame_size);

        PJ_PERROR(3,(THIS_FILE, status, "pjmedia_h264_packetize() error"));
        return status;
    }

    PJ_ASSERT_RETURN(payload_len <= out_size, PJMEDIA_CODEC_EFRMTOOSHORT);

    output->type = PJMEDIA_FRAME_TYPE_VIDEO;
    pj_memcpy(output->buf, payload, payload_len);
    output->size = payload_len;

    if (and_media_data->enc_processed >= and_media_data->enc_frame_size) {
        h264_codec_data *h264_data = (h264_codec_data *)and_media_data->ex_data;

        if (h264_data->enc_sps_pps_ex) {
            *has_more = PJ_TRUE;
            h264_data->enc_sps_pps_ex = PJ_FALSE;
            and_media_data->enc_processed = 0;
            and_media_data->enc_frame_size = and_media_data->enc_buf_info.size;
        } else {
            *has_more = PJ_FALSE;
        }
    } else {
        *has_more = PJ_TRUE;
    }

    return PJ_SUCCESS;
}

static pj_status_t decode_h264(pjmedia_vid_codec *codec,
                               pj_size_t count,
                               pjmedia_frame packets[],
                               unsigned out_size,
                               pjmedia_frame *output)
{
    struct and_media_codec_data *and_media_data;
    const pj_uint8_t start_code[] = { 0, 0, 0, 1 };
    const int code_size = PJ_ARRAY_SIZE(start_code);
    unsigned buf_pos, whole_len = 0;
    unsigned i, frm_cnt;
    pj_status_t status;

    PJ_ASSERT_RETURN(codec && count && packets && out_size && output,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(output->buf, PJ_EINVAL);

    and_media_data = (and_media_codec_data*) codec->codec_data;

    /*
     * Step 1: unpacketize the packets/frames
     */
    whole_len = 0;
    if (and_media_data->whole) {
        for (i=0; i<count; ++i) {
            if (whole_len + packets[i].size > and_media_data->dec_buf_size) {
                PJ_LOG(4,(THIS_FILE, "Decoding buffer overflow [1]"));
                return PJMEDIA_CODEC_EFRMTOOSHORT;
            }

            pj_memcpy( and_media_data->dec_buf + whole_len,
                       (pj_uint8_t*)packets[i].buf,
                       packets[i].size);
            whole_len += packets[i].size;
        }

    } else {
        h264_codec_data *h264_data = (h264_codec_data *)and_media_data->ex_data;

        for (i=0; i<count; ++i) {

            if (whole_len + packets[i].size + code_size >
                and_media_data->dec_buf_size)
            {
                PJ_LOG(4,(THIS_FILE, "Decoding buffer overflow [2]"));
                return PJMEDIA_CODEC_EFRMTOOSHORT;
            }

            status = pjmedia_h264_unpacketize( h264_data->pktz,
                                               (pj_uint8_t*)packets[i].buf,
                                               packets[i].size,
                                               and_media_data->dec_buf,
                                               and_media_data->dec_buf_size,
                                               &whole_len);
            if (status != PJ_SUCCESS) {
                PJ_PERROR(4,(THIS_FILE, status, "Unpacketize error"));
                continue;
            }
        }
    }

    if (whole_len + code_size > and_media_data->dec_buf_size ||
        whole_len <= code_size + 1)
    {
        PJ_LOG(4,(THIS_FILE, "Decoding buffer overflow or unpacketize error "
                             "size: %d, buffer: %d", whole_len,
                             and_media_data->dec_buf_size));
        return PJMEDIA_CODEC_EFRMTOOSHORT;
    }

    /* Dummy NAL sentinel */
    pj_memcpy(and_media_data->dec_buf + whole_len, start_code, code_size);

    /*
     * Step 2: parse the individual NAL and give to decoder
     */
    buf_pos = 0;
    for ( frm_cnt=0; ; ++frm_cnt) {
        pj_uint32_t frm_size;
        pj_bool_t write_output = PJ_FALSE;
        unsigned char *start;

        for (i = code_size - 1; buf_pos + i < whole_len; i++) {
            if (and_media_data->dec_buf[buf_pos + i] == 0 &&
                and_media_data->dec_buf[buf_pos + i + 1] == 0 &&
                and_media_data->dec_buf[buf_pos + i + 2] == 0 &&
                and_media_data->dec_buf[buf_pos + i + 3] == 1)
            {
                break;
            }
        }

        frm_size = i;
        start = and_media_data->dec_buf + buf_pos;
        write_output = (buf_pos + frm_size >= whole_len);

        status = and_media_decode(codec, and_media_data, start, frm_size, 0,
                              &packets[0].timestamp, write_output, output);
        if (status != PJ_SUCCESS)
            return status;

        if (write_output)
            break;

        buf_pos += frm_size;
    }

    PJ_UNUSED_ARG(frm_cnt);

    return PJ_SUCCESS;
}

#endif

#if PJMEDIA_HAS_AND_MEDIA_VP8 || PJMEDIA_HAS_AND_MEDIA_VP9

static pj_status_t open_vpx(and_media_codec_data *and_media_data)
{
    vpx_codec_data *vpx_data;
    pjmedia_vid_codec_vpx_fmtp vpx_fmtp;
    pjmedia_vpx_packetizer_cfg pktz_cfg;
    pj_status_t status = PJ_SUCCESS;
    unsigned max_res = MAX_RX_WIDTH;

    if (!and_media_data->prm->ignore_fmtp) {
        status = pjmedia_vid_codec_vpx_apply_fmtp(and_media_data->prm);
        if (status != PJ_SUCCESS)
            return status;
    }

    vpx_data = PJ_POOL_ZALLOC_T(and_media_data->pool, vpx_codec_data);
    if (!vpx_data)
        return PJ_ENOMEM;

    /* Parse local fmtp */
    status = pjmedia_vid_codec_vpx_parse_fmtp(&and_media_data->prm->dec_fmtp,
                                              &vpx_fmtp);
    if (status != PJ_SUCCESS)
        return status;

    if (vpx_fmtp.max_fs > 0) {
        max_res = ((int)pj_isqrt(vpx_fmtp.max_fs * 8)) * 16;
    }
    and_media_data->dec_buf_size = (max_res * max_res * 3 >> 1) + (max_res);

    pj_bzero(&pktz_cfg, sizeof(pktz_cfg));
    pktz_cfg.mtu = and_media_data->prm->enc_mtu;
    pktz_cfg.fmt_id = and_media_data->prm->enc_fmt.id;

    status = pjmedia_vpx_packetizer_create(and_media_data->pool, &pktz_cfg,
                                            &vpx_data->pktz);
    if (status != PJ_SUCCESS)
        return status;

    and_media_data->ex_data = vpx_data;

    return status;
}

static pj_status_t encode_more_vpx(and_media_codec_data *and_media_data,
                                   unsigned out_size,
                                   pjmedia_frame *output,
                                   pj_bool_t *has_more)
{
    pj_status_t status = PJ_SUCCESS;
    struct vpx_codec_data *vpx_data = (vpx_codec_data *)and_media_data->ex_data;

    PJ_ASSERT_RETURN(and_media_data && out_size && output && has_more,
                     PJ_EINVAL);

    if ((and_media_data->prm->enc_fmt.id != PJMEDIA_FORMAT_VP8) &&
        (and_media_data->prm->enc_fmt.id != PJMEDIA_FORMAT_VP9))
    {
        *has_more = PJ_FALSE;
        output->size = 0;
        output->type = PJMEDIA_FRAME_TYPE_NONE;

        return PJ_SUCCESS;
    }

    if (and_media_data->enc_processed < and_media_data->enc_frame_size) {
        unsigned payload_desc_size = 1;
        pj_size_t payload_len = out_size;
        pj_uint8_t *p = (pj_uint8_t *)output->buf;
        pj_bool_t is_keyframe = and_media_data->enc_buf_info.flags &
                                AND_MEDIA_FRM_TYPE_KEYFRAME;

        status = pjmedia_vpx_packetize(vpx_data->pktz,
                                       and_media_data->enc_frame_size,
                                       &and_media_data->enc_processed,
                                       is_keyframe,
                                       &p,
                                       &payload_len);
        if (status != PJ_SUCCESS) {
            return status;
        }
        pj_memcpy(p + payload_desc_size,
              (and_media_data->enc_frame_whole + and_media_data->enc_processed),
              payload_len);
        output->size = payload_len + payload_desc_size;
        if (is_keyframe) {
            output->bit_info |= PJMEDIA_VID_FRM_KEYFRAME;
        }
        and_media_data->enc_processed += payload_len;
        *has_more = (and_media_data->enc_processed <
                     and_media_data->enc_frame_size);
    }

    return status;
}

static pj_status_t decode_vpx(pjmedia_vid_codec *codec,
                              pj_size_t count,
                              pjmedia_frame packets[],
                              unsigned out_size,
                              pjmedia_frame *output)
{
    unsigned i, whole_len = 0;
    pj_status_t status;
    and_media_codec_data *and_media_data =
                                      (and_media_codec_data*) codec->codec_data;
    struct vpx_codec_data *vpx_data = (vpx_codec_data *)and_media_data->ex_data;

    PJ_ASSERT_RETURN(codec && count && packets && out_size && output,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(output->buf, PJ_EINVAL);

    whole_len = 0;
    if (and_media_data->whole) {
        for (i = 0; i < count; ++i) {
            if (whole_len + packets[i].size > and_media_data->dec_buf_size) {
                PJ_LOG(4,(THIS_FILE, "Decoding buffer overflow [1]"));
                return PJMEDIA_CODEC_EFRMTOOSHORT;
            }

            pj_memcpy( and_media_data->dec_buf + whole_len,
                       (pj_uint8_t*)packets[i].buf,
                       packets[i].size);
            whole_len += packets[i].size;
        }
        status = and_media_decode(codec, and_media_data,
                                  and_media_data->dec_buf, whole_len, 0,
                                  &packets[0].timestamp, PJ_TRUE, output);

        if (status != PJ_SUCCESS)
            return status;

    } else {
        for (i = 0; i < count; ++i) {
            unsigned desc_len;
            unsigned packet_size = packets[i].size;
            pj_status_t status;
            pj_bool_t write_output;

            status = pjmedia_vpx_unpacketize(vpx_data->pktz,
                                             (pj_uint8_t *)packets[i].buf,
                                             packet_size,
                                             &desc_len);
            if (status != PJ_SUCCESS) {
                PJ_LOG(4,(THIS_FILE, "Unpacketize error packet size[%d]",
                          packet_size));
                return status;
            }

            packet_size -= desc_len;
            if (whole_len + packet_size > and_media_data->dec_buf_size) {
                PJ_LOG(4,(THIS_FILE, "Decoding buffer overflow [2]"));
                return PJMEDIA_CODEC_EFRMTOOSHORT;
            }

            write_output = (i == count - 1);

            status = and_media_decode(codec, and_media_data,
                                  (pj_uint8_t *)packets[i].buf + desc_len,
                                  packet_size, 0, &packets[0].timestamp,
                                  write_output, output);
            if (status != PJ_SUCCESS)
                return status;

            whole_len += packet_size;
        }
    }
    return PJ_SUCCESS;
}

#endif

#endif  /* PJMEDIA_HAS_ANDROID_MEDIACODEC */
