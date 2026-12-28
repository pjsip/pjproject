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
#ifndef __PJMEDIA_TEST_H__
#define __PJMEDIA_TEST_H__

#include <pjmedia.h>
#include <pjlib.h>
#include <pjmedia-codec/config.h>
#include "../../../pjlib/src/pjlib-test/test_profile.h"

#if defined(PJ_EXCLUDE_BENCHMARK_TESTS) && (PJ_EXCLUDE_BENCHMARK_TESTS==1)
#   define WITH_BENCHMARK           0
#else
#   define WITH_BENCHMARK           1
#endif

#define HAS_VID_DEV_TEST        PJMEDIA_HAS_VIDEO
#define HAS_VID_PORT_TEST       PJMEDIA_HAS_VIDEO
#define HAS_VID_CONF_TEST       PJMEDIA_HAS_VIDEO
#ifndef HAS_VID_CODEC_TEST
    #define HAS_VID_CODEC_TEST  PJMEDIA_HAS_VIDEO
#endif
#define HAS_SDP_NEG_TEST        1
#define HAS_SDP_ATTR_TEST       1
/* Zephyr: the test app mounts no file system, which the jitter buffer
 * test's data and the codec vectors come from, and configures no buffers
 * for real sockets. The UDP transport test also polls without a pause, which
 * never ends on native_sim (see PJTEST_TIME_PASSES_WHEN_BUSY).
 */
#if defined(__ZEPHYR__)
#   define HAS_JBUF_TEST        0
#   define HAS_CODEC_VECTOR_TEST 0
#   define HAS_TRANSPORT_UDP_TEST 0
#else
#   define HAS_JBUF_TEST        1
#   define HAS_CODEC_VECTOR_TEST 1
/* A thread polls the sockets while the test starts the transport */
#   define HAS_TRANSPORT_UDP_TEST PJ_HAS_THREADS
#endif
#define HAS_MIPS_TEST           WITH_BENCHMARK
#define HAS_G711_PARSE_TEST     PJMEDIA_HAS_G711_CODEC
#define HAS_AMR_MODE_SET_TEST   PJMEDIA_HAS_OPENCORE_AMRNB_CODEC
#define HAS_OPUS_FMTP_TEST      PJMEDIA_HAS_OPUS_CODEC
#define HAS_OPUS_PARSE_TEST     PJMEDIA_HAS_OPUS_CODEC
#define HAS_ILBC_MODE_TEST      PJMEDIA_HAS_ILBC_CODEC
#define HAS_TONE_DETECTOR_TEST  1
/* The text stream paces its RTP with a clock thread */
#define HAS_TXT_STREAM_TEST     PJ_HAS_THREADS
#define HAS_AUDIO_STREAM_TEST   1
#define HAS_AI_PORT_TEST        (PJ_HAS_THREADS && PJ_HAS_TCP)
#define HAS_TRANSPORT_SRTP_TEST (PJMEDIA_HAS_SRTP && \
                                 PJMEDIA_SRTP_CHECK_ROC_ON_RESTART)

int session_test(void);
int rtp_test(void);
int sdp_test(void);
int jbuf_test(void);
int conf_test(void);
int sdp_neg_test(void);
int sdp_attr_test(void);
int mips_test(void);
int codec_test_vectors(void);
int codec_g711_parse_test(void);
int codec_amr_mode_set_test(void);
int codec_opus_fmtp_test(void);
int codec_opus_parse_test(void);
int codec_ilbc_mode_test(void);
int vid_codec_test(void);
int vid_dev_test(void);
int vid_port_test(void);
int vid_conf_test(void);
int tone_detector_test(void);
int tonegen_test(void);
int txt_stream_test(void);
int audio_stream_test(void);
int ai_port_test(void);
int transport_srtp_test(void);
int transport_udp_test(void);

extern pj_pool_factory *mem;
void app_perror(pj_status_t status, const char *title);
pj_status_t flush_media_events(pj_pool_t *pool);

int test_main(int argc, char *argv[]);

#define UT_MAX_TESTS    80
#include "../../../pjlib/src/pjlib-test/test_util.h"

struct test_app_t
{
    ut_app_t         ut_app;
};
extern struct test_app_t test_app;


#endif  /* __PJMEDIA_TEST_H__ */
