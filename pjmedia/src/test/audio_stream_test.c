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
 * encoder. This also holds when the codec changes its frame time on open,
 * as iLBC does when the local and remote modes differ.
 */

/* Encoded size of a 10 ms frame of the 64 kbit/s codecs below */
#define FRAME_BYTES     80
#define MTU_FRAMES      ((PJMEDIA_MAX_MTU - PJMEDIA_STREAM_RESV_PAYLOAD_LEN - \
                          sizeof(pjmedia_rtp_hdr)) / FRAME_BYTES)
#define DUR_FRAMES      PJ_MAX(PJMEDIA_MAX_FRAME_DURATION_MS / 10, 1)
#define MAX_FRAMES      PJ_MIN(MTU_FRAMES, DUR_FRAMES)

/* iLBC mode 30 frames are 50 bytes, but the MTU cap counts 57 bytes, i.e.
 * 30 ms at the max_bps of 15200
 */
#define ILBC_FRAME_BYTES    50
#define ILBC_MTU_FRAMES     ((PJMEDIA_MAX_MTU - \
                              PJMEDIA_STREAM_RESV_PAYLOAD_LEN - \
                              sizeof(pjmedia_rtp_hdr)) / 57)
#define ILBC_DUR_FRAMES     PJ_MAX(PJMEDIA_MAX_FRAME_DURATION_MS / 30, 1)
#define ILBC_MAX_FRAMES     PJ_MIN(ILBC_MTU_FRAMES, ILBC_DUR_FRAMES)

static int run_test(pjmedia_endpt *endpt, unsigned pt, const char *rtpmap,
                    const char *local_attr, const char *remote_attr,
                    unsigned ptime, unsigned exp_bytes)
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
                           "a=rtpmap:%u %s\r\n"
                           "%s",
                           pt, pt, rtpmap, local_attr);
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
                           "%s"
                           "a=ptime:%u\r\n",
                           pt, pt, rtpmap, remote_attr, ptime);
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
    PJ_TEST_EQ(stat.tx.bytes, exp_bytes, title,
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
#define PCMU_PKT_LEN    (12 + 160)

static void build_pcmu(pj_uint8_t pkt[PCMU_PKT_LEN], pj_uint32_t ssrc,
                       pj_uint16_t seq, pj_uint32_t ts)
{
    pj_memset(pkt, 0xFF, PCMU_PKT_LEN);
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
}

static pj_status_t send_pcmu(pjmedia_transport *tp, pj_uint32_t ssrc,
                             pj_uint16_t seq, pj_uint32_t ts)
{
    pj_uint8_t pkt[PCMU_PKT_LEN];

    build_pcmu(pkt, ssrc, seq, ts);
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

/* RTP source switch test.
 *
 * Another source sends RTP while the remote party is still sending: the
 * stream must neither switch its remote RTP address to it nor take its
 * packets. A new source on the remote's IP address, or with the remote's
 * SSRC, as after a NAT rebinding, is switched to after
 * PJMEDIA_RTP_NAT_PROBATION_CNT packets. One on another host with another
 * SSRC is switched to only once the remote address has been idle for
 * PJMEDIA_RTP_NAT_IDLE_MSEC, and a keep-alive from the remote address keeps
 * it active. A transport stub feeds the stream packets from chosen source
 * addresses.
 */
typedef struct latch_tp
{
    pjmedia_transport    base;
    void                *user_data;
    void               (*rtp_cb2)(pjmedia_tp_cb_param*);
} latch_tp;

static pj_status_t latch_tp_attach2(pjmedia_transport *tp,
                                    pjmedia_transport_attach_param *prm)
{
    latch_tp *ltp = (latch_tp*)tp;

    ltp->user_data = prm->user_data;
    ltp->rtp_cb2 = prm->rtp_cb2;
    return PJ_SUCCESS;
}

static void latch_tp_detach(pjmedia_transport *tp, void *user_data)
{
    PJ_UNUSED_ARG(user_data);
    ((latch_tp*)tp)->rtp_cb2 = NULL;
}

static pj_status_t latch_tp_send(pjmedia_transport *tp, const void *pkt,
                                 pj_size_t size)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(size);
    return PJ_SUCCESS;
}

static pj_status_t latch_tp_send_rtcp2(pjmedia_transport *tp,
                                       const pj_sockaddr_t *addr,
                                       unsigned addr_len,
                                       const void *pkt, pj_size_t size)
{
    PJ_UNUSED_ARG(addr);
    PJ_UNUSED_ARG(addr_len);
    return latch_tp_send(tp, pkt, size);
}

/* Feed the stream one packet from src, return whether it asks the
 * transport to switch to src.
 */
static pj_bool_t latch_rx(latch_tp *ltp, const pj_sockaddr *src,
                          pj_uint32_t ssrc, pj_uint16_t seq)
{
    pj_uint8_t pkt[PCMU_PKT_LEN];
    pj_sockaddr src_addr;
    pjmedia_tp_cb_param param;

    build_pcmu(pkt, ssrc, seq, seq * 160);
    pj_sockaddr_cp(&src_addr, src);
    pj_bzero(&param, sizeof(param));
    param.user_data = ltp->user_data;
    param.pkt = pkt;
    param.size = sizeof(pkt);
    param.src_addr = &src_addr;
    (*ltp->rtp_cb2)(&param);
    return param.rem_switch;
}

/* Feed the stream a CRLF keep-alive packet from src */
static void latch_rx_ka(latch_tp *ltp, const pj_sockaddr *src)
{
    char pkt[] = "\r\n";
    pj_sockaddr src_addr;
    pjmedia_tp_cb_param param;

    pj_sockaddr_cp(&src_addr, src);
    pj_bzero(&param, sizeof(param));
    param.user_data = ltp->user_data;
    param.pkt = pkt;
    param.size = 2;
    param.src_addr = &src_addr;
    (*ltp->rtp_cb2)(&param);
}

/* Make the current new source look as if it started long enough ago for
 * the remote address to be idle.
 */
static void latch_age_src(pjmedia_stream *stream, const pj_timestamp *freq)
{
    pjmedia_stream_common *c_strm = (pjmedia_stream_common*)stream;

    c_strm->rtp_src_ts.u64 -= freq->u64 *
                              (PJMEDIA_RTP_NAT_IDLE_MSEC + 1000) / 1000;
}

static int latch_test(pjmedia_endpt *endpt, pj_bool_t with_ssrc)
{
    static const char sdp_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n";
    static const char ssrc_attr[] = "a=ssrc:4369 cname:remote\r\n";
    const char *title = with_ssrc? "RTP source switch, SDP SSRC" :
                                   "RTP source switch";
    char sdp[sizeof(sdp_str) + sizeof(ssrc_attr)];
    pj_pool_t *pool;
    pjmedia_sdp_session *lsdp, *rsdp;
    pjmedia_stream_info si;
    pjmedia_transport_op tp_op;
    latch_tp ltp;
    pjmedia_stream *stream = NULL;
    pjmedia_rtcp_stat stat;
    pj_sockaddr rem, rem_port, other, moved, third;
    pj_str_t host = pj_str("127.0.0.1");
    pj_str_t other_host = pj_str("192.0.2.1");
    pj_str_t moved_host = pj_str("198.51.100.1");
    pj_str_t third_host = pj_str("203.0.113.1");
    pj_timestamp freq;
    unsigned rx_pkt;
    pj_uint16_t seq = 100;
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  %s", title));

    pool = pj_pool_create(mem, "audlatch", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -300);

    pj_ansi_strxcpy(sdp, sdp_str, sizeof(sdp));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, sdp, pj_ansi_strlen(sdp), &lsdp),
                    title, {rc = -310; goto on_return;});
    pj_ansi_strxcpy(sdp, sdp_str, sizeof(sdp));
    if (with_ssrc)
        pj_ansi_strxcat(sdp, ssrc_attr, sizeof(sdp));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, sdp, pj_ansi_strlen(sdp), &rsdp),
                    title, {rc = -320; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_info_from_sdp(&si, pool, endpt,
                                                 lsdp, rsdp, 0),
                    title, {rc = -330; goto on_return;});

    pj_bzero(&tp_op, sizeof(tp_op));
    tp_op.attach2 = &latch_tp_attach2;
    tp_op.detach = &latch_tp_detach;
    tp_op.send_rtp = &latch_tp_send;
    tp_op.send_rtcp = &latch_tp_send;
    tp_op.send_rtcp2 = &latch_tp_send_rtcp2;
    pj_bzero(&ltp, sizeof(ltp));
    pj_ansi_strxcpy(ltp.base.name, "latchtp", sizeof(ltp.base.name));
    ltp.base.op = &tp_op;
    ltp.base.type = PJMEDIA_TRANSPORT_TYPE_USER;

    PJ_TEST_SUCCESS(pjmedia_stream_create(endpt, pool, &si, &ltp.base, NULL,
                                          &stream),
                    title, {rc = -340; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_start(stream), title,
                    {rc = -350; goto on_return;});
    PJ_TEST_NOT_NULL(ltp.rtp_cb2, title, {rc = -355; goto on_return;});

    PJ_TEST_SUCCESS(pj_get_timestamp_freq(&freq), title,
                    {rc = -357; goto on_return;});
    pj_sockaddr_init(pj_AF_INET(), &rem, &host, 4000);
    pj_sockaddr_init(pj_AF_INET(), &rem_port, &host, 4002);
    pj_sockaddr_init(pj_AF_INET(), &other, &other_host, 4000);
    pj_sockaddr_init(pj_AF_INET(), &moved, &moved_host, 4000);
    pj_sockaddr_init(pj_AF_INET(), &third, &third_host, 4000);

    if (with_ssrc) {
        /* Nothing from the remote address yet: a source with another SSRC
         * than the SDP one is still switched to after the probation.
         */
        for (i = 1; i < PJMEDIA_RTP_NAT_PROBATION_CNT; ++i) {
            PJ_TEST_EQ(latch_rx(&ltp, &other, 0x2222, seq++), PJ_FALSE,
                       title, {rc = -360; goto on_return;});
        }
        PJ_TEST_EQ(latch_rx(&ltp, &other, 0x2222, seq++), PJ_TRUE,
                   title, {rc = -365; goto on_return;});
        goto on_return;
    }

    /* The remote party sends */
    for (i = 0; i < 5; ++i) {
        PJ_TEST_EQ(latch_rx(&ltp, &rem, 0x1111, seq++), PJ_FALSE,
                   title, {rc = -370; goto on_return;});
    }
    PJ_TEST_SUCCESS(pjmedia_stream_get_stat(stream, &stat), title,
                    {rc = -375; goto on_return;});
    rx_pkt = stat.rx.pkt;

    /* Another source on another host with another SSRC is not switched to,
     * and its packets are dropped.
     */
    for (i = 0; i < 2 * PJMEDIA_RTP_NAT_PROBATION_CNT; ++i) {
        PJ_TEST_EQ(latch_rx(&ltp, &other, 0x2222, seq++), PJ_FALSE,
                   title, {rc = -380; goto on_return;});
    }
    PJ_TEST_SUCCESS(pjmedia_stream_get_stat(stream, &stat), title,
                    {rc = -385; goto on_return;});
    PJ_TEST_EQ(stat.rx.pkt, rx_pkt, title, {rc = -390; goto on_return;});

    /* A keep-alive from the remote address shows it is still active, so
     * the remote address does not look idle.
     */
    latch_rx_ka(&ltp, &rem);
    for (i = 1; i < PJMEDIA_RTP_NAT_PROBATION_CNT; ++i) {
        PJ_TEST_EQ(latch_rx(&ltp, &other, 0x2222, seq++), PJ_FALSE,
                   title, {rc = -395; goto on_return;});
    }
    latch_age_src(stream, &freq);
    latch_rx_ka(&ltp, &rem);
    PJ_TEST_EQ(latch_rx(&ltp, &other, 0x2222, seq++), PJ_FALSE,
               title, {rc = -400; goto on_return;});

    /* The remote party moves to another port, as a B2BUA may do, with
     * another SSRC.
     */
    PJ_TEST_EQ(latch_rx(&ltp, &rem, 0x1111, seq++), PJ_FALSE,
               title, {rc = -405; goto on_return;});
    for (i = 1; i < PJMEDIA_RTP_NAT_PROBATION_CNT; ++i) {
        PJ_TEST_EQ(latch_rx(&ltp, &rem_port, 0x4444, seq++), PJ_FALSE,
                   title, {rc = -410; goto on_return;});
    }
    PJ_TEST_EQ(latch_rx(&ltp, &rem_port, 0x4444, seq++), PJ_TRUE,
               title, {rc = -415; goto on_return;});

    /* The remote party still sends, then it moves to another host keeping
     * its SSRC.
     */
    PJ_TEST_EQ(latch_rx(&ltp, &rem_port, 0x4444, seq++), PJ_FALSE,
               title, {rc = -420; goto on_return;});
    for (i = 1; i < PJMEDIA_RTP_NAT_PROBATION_CNT; ++i) {
        PJ_TEST_EQ(latch_rx(&ltp, &moved, 0x4444, seq++), PJ_FALSE,
                   title, {rc = -425; goto on_return;});
    }
    PJ_TEST_EQ(latch_rx(&ltp, &moved, 0x4444, seq++), PJ_TRUE,
               title, {rc = -430; goto on_return;});

    /* A source on another host with another SSRC is switched to once the
     * remote address has been idle long enough. Instead of waiting, move
     * back the time the new source started.
     */
    for (i = 0; i < PJMEDIA_RTP_NAT_PROBATION_CNT; ++i) {
        PJ_TEST_EQ(latch_rx(&ltp, &third, 0x3333, seq++), PJ_FALSE,
                   title, {rc = -435; goto on_return;});
    }
    latch_age_src(stream, &freq);
    PJ_TEST_EQ(latch_rx(&ltp, &third, 0x3333, seq++), PJ_TRUE,
               title, {rc = -440; goto on_return;});

on_return:
    if (stream)
        pjmedia_stream_destroy(stream);
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJMEDIA_HAS_G711_CODEC */

/* RTCP source switch test.
 *
 * The UDP transport switches its remote RTCP address to a new source after
 * PJMEDIA_RTCP_NAT_PROBATION_CNT packets only if the source is on the
 * remote RTP host.
 */
#if defined(PJMEDIA_TRANSPORT_SWITCH_REMOTE_ADDR) && \
    (PJMEDIA_TRANSPORT_SWITCH_REMOTE_ADDR == 1)
static unsigned rtcp_latch_rx_cnt;

static void rtcp_latch_rtp_cb(void *user_data, void *pkt, pj_ssize_t size)
{
    PJ_UNUSED_ARG(user_data);
    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(size);
}

static void rtcp_latch_rtcp_cb(void *user_data, void *pkt, pj_ssize_t size)
{
    PJ_UNUSED_ARG(user_data);
    PJ_UNUSED_ARG(pkt);
    if (size > 0)
        ++rtcp_latch_rx_cnt;
}

static pj_status_t rtcp_latch_sock(pj_sock_t *sock, pj_sockaddr *addr)
{
    pj_str_t host = pj_str("127.0.0.1");
    int addr_len = sizeof(*addr);
    pj_status_t status;

    pj_sockaddr_init(pj_AF_INET(), addr, &host, 0);
    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, sock);
    if (status != PJ_SUCCESS)
        return status;
    status = pj_sock_bind(*sock, addr, pj_sockaddr_get_len(addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(*sock, addr, &addr_len);
    if (status != PJ_SUCCESS) {
        pj_sock_close(*sock);
        *sock = PJ_INVALID_SOCKET;
    }
    return status;
}

/* Wait for a packet on either socket, return the index of the socket that
 * got one, or -1.
 */
static int rtcp_latch_wait(pj_sock_t sock[2])
{
    pj_fd_set_t rset;
    pj_time_val timeout = {2, 0};
    int i, n;

    PJ_FD_ZERO(&rset);
    PJ_FD_SET(sock[0], &rset);
    PJ_FD_SET(sock[1], &rset);
    n = pj_sock_select((int)PJ_MAX(sock[0], sock[1]) + 1, &rset, NULL, NULL,
                       &timeout);
    if (n <= 0)
        return -1;
    for (i = 0; i < 2; ++i) {
        if (PJ_FD_ISSET(sock[i], &rset))
            return i;
    }
    return -1;
}

static int rtcp_latch_test(pjmedia_endpt *endpt, pj_bool_t same_host)
{
    /* Receiver report without report blocks */
    static const pj_uint8_t rtcp_pkt[] = {
        0x80, 0xC9, 0x00, 0x01, 0x00, 0x00, 0x22, 0x22
    };
    const char *title = same_host? "RTCP source switch, RTP host" :
                                   "RTCP source switch, other host";
    pj_pool_t *pool;
    pjmedia_sock_info si;
    pjmedia_transport *tp = NULL;
    pjmedia_transport_attach_param ap;
    pj_sock_t peer[2] = {PJ_INVALID_SOCKET, PJ_INVALID_SOCKET};
    pj_sockaddr peer_addr[2];
    pj_str_t rtp_host = pj_str(same_host? "127.0.0.1" : "192.0.2.1");
    pj_uint8_t buf[64];
    pj_ssize_t len;
    pj_time_val timeout;
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  %s", title));

    pool = pj_pool_create(mem, "rtcplatch", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, title, return -500);

    pj_bzero(&si, sizeof(si));
    si.rtp_sock = si.rtcp_sock = PJ_INVALID_SOCKET;
    PJ_TEST_SUCCESS(rtcp_latch_sock(&si.rtp_sock, &si.rtp_addr_name), title,
                    {rc = -510; goto on_return;});
    PJ_TEST_SUCCESS(rtcp_latch_sock(&si.rtcp_sock, &si.rtcp_addr_name), title,
                    {rc = -515; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_transport_udp_attach(endpt, "rtcplatch", &si, 0,
                                                 &tp),
                    title, {rc = -520; goto on_return;});
    si.rtp_sock = si.rtcp_sock = PJ_INVALID_SOCKET;

    /* peer[0] is the remote RTCP address, peer[1] a new source on the same
     * IP address.
     */
    for (i = 0; i < 2; ++i) {
        PJ_TEST_SUCCESS(rtcp_latch_sock(&peer[i], &peer_addr[i]), title,
                        {rc = -525; goto on_return;});
    }

    pj_bzero(&ap, sizeof(ap));
    ap.user_data = &ap;
    pj_sockaddr_init(pj_AF_INET(), &ap.rem_addr, &rtp_host, 4000);
    pj_sockaddr_cp(&ap.rem_rtcp, &peer_addr[0]);
    ap.addr_len = sizeof(pj_sockaddr_in);
    ap.rtp_cb = &rtcp_latch_rtp_cb;
    ap.rtcp_cb = &rtcp_latch_rtcp_cb;
    PJ_TEST_SUCCESS(pjmedia_transport_attach2(tp, &ap), title,
                    {rc = -530; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_transport_media_start(tp, pool, NULL, NULL, 0),
                    title, {rc = -535; goto on_return;});

    rtcp_latch_rx_cnt = 0;
    for (i = 0; i < PJMEDIA_RTCP_NAT_PROBATION_CNT; ++i) {
        len = sizeof(rtcp_pkt);
        PJ_TEST_SUCCESS(pj_sock_sendto(peer[1], rtcp_pkt, &len, 0,
                                       &si.rtcp_addr_name,
                                       pj_sockaddr_get_len(&si.rtcp_addr_name)),
                        title, {rc = -540; goto on_return;});
    }
    for (i = 0; i < 100 &&
                rtcp_latch_rx_cnt < PJMEDIA_RTCP_NAT_PROBATION_CNT; ++i)
    {
        timeout.sec = 0;
        timeout.msec = 50;
        pj_ioqueue_poll(pjmedia_endpt_get_ioqueue(endpt), &timeout);
    }
    PJ_TEST_EQ(rtcp_latch_rx_cnt, PJMEDIA_RTCP_NAT_PROBATION_CNT, title,
               {rc = -545; goto on_return;});

    PJ_TEST_SUCCESS(pjmedia_transport_send_rtcp(tp, rtcp_pkt,
                                                sizeof(rtcp_pkt)),
                    title, {rc = -550; goto on_return;});
    PJ_TEST_EQ(rtcp_latch_wait(peer), same_host? 1 : 0, title,
               {rc = -555; goto on_return;});
    len = sizeof(buf);
    pj_sock_recv(peer[same_host? 1 : 0], buf, &len, 0);

on_return:
    if (tp) {
        pjmedia_transport_detach(tp, &ap);
        pjmedia_transport_close(tp);
    }
    if (si.rtp_sock != PJ_INVALID_SOCKET)
        pj_sock_close(si.rtp_sock);
    if (si.rtcp_sock != PJ_INVALID_SOCKET)
        pj_sock_close(si.rtcp_sock);
    for (i = 0; i < 2; ++i) {
        if (peer[i] != PJ_INVALID_SOCKET)
            pj_sock_close(peer[i]);
    }
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJMEDIA_TRANSPORT_SWITCH_REMOTE_ADDR */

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

#if PJMEDIA_HAS_OPUS_CODEC
/* Opus stereo test.
 *
 * Only SILK has frames of 40 and 60 ms, longer than the stream's 20 ms. They
 * must be decoded, and recovered when a packet is lost, in stereo too, and
 * the loss period must not count both channels.
 */
static int opus_stereo_test(pjmedia_endpt *endpt, unsigned ptime,
                            pj_uint8_t toc)
{
    static const char sdp_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 96\r\n"
        "a=rtpmap:96 opus/48000/2\r\n"
        "a=fmtp:96 stereo=1;sprop-stereo=1\r\n";
    enum { PKT_CNT = 10, LOST = 5, PAYLOAD = 60 };
    char lsdp_str[sizeof(sdp_str)], rsdp_str[sizeof(sdp_str)];
    pj_uint8_t pkt[sizeof(pjmedia_rtp_hdr) + PAYLOAD];
    pjmedia_rtp_hdr *hdr = (pjmedia_rtp_hdr*)pkt;
    pj_pool_t *pool;
    pjmedia_sdp_session *lsdp, *rsdp;
    pjmedia_stream_info si;
    pjmedia_loop_tp_setting tp_opt;
    pjmedia_transport *tp = NULL;
    pjmedia_stream *stream = NULL;
    pjmedia_port *port;
    pjmedia_rtcp_stat stat;
    pjmedia_jb_state jb;
    pjmedia_frame frame;
    unsigned i, j, k, silent = 0;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  Opus stereo, %u ms frames", ptime));

    pool = pj_pool_create(mem, "opusstereo", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -700);

    pj_memcpy(lsdp_str, sdp_str, sizeof(sdp_str));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, lsdp_str, sizeof(sdp_str)-1,
                                      &lsdp),
                    NULL, {rc = -710; goto on_return;});
    pj_memcpy(rsdp_str, sdp_str, sizeof(sdp_str));
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, rsdp_str, sizeof(sdp_str)-1,
                                      &rsdp),
                    NULL, {rc = -720; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_info_from_sdp(&si, pool, endpt,
                                                 lsdp, rsdp, 0),
                    NULL, {rc = -730; goto on_return;});
    PJ_TEST_EQ(si.fmt.channel_cnt, 2, NULL, {rc = -735; goto on_return;});

    pjmedia_loop_tp_setting_default(&tp_opt);
    PJ_TEST_SUCCESS(pjmedia_transport_loop_create2(endpt, &tp_opt, &tp),
                    NULL, {rc = -740; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_create(endpt, pool, &si, tp, NULL,
                                          &stream),
                    NULL, {rc = -750; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_start(stream), NULL,
                    {rc = -760; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_stream_get_port(stream, &port), NULL,
                    {rc = -770; goto on_return;});

    pj_bzero(&frame, sizeof(frame));
    frame.buf = pj_pool_zalloc(pool, PJMEDIA_PIA_AVG_FSZ(&port->info));

    /* Pass the soft start, which resets the jitter buffer */
    for (i = 0; i < PJMEDIA_STREAM_SOFT_START; ++i) {
        frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
        PJ_TEST_SUCCESS(pjmedia_port_get_frame(port, &frame), NULL,
                        {rc = -780; goto on_return;});
    }

    /* One stereo SILK frame, the payload decodes to loud noise */
    pj_memset(pkt, 0xDD, sizeof(pkt));
    pj_bzero(hdr, sizeof(*hdr));
    hdr->v = 2;
    hdr->pt = 96;
    hdr->ssrc = pj_htonl(0x1234);
    pkt[sizeof(*hdr)] = toc;

    for (i = 0; i < PKT_CNT; ++i) {
        if (i == LOST)
            continue;

        /* The loop transport gives the packet to the stream */
        hdr->seq = pj_htons((pj_uint16_t)(1000 + i));
        hdr->ts = pj_htonl(i * ptime * 48);
        PJ_TEST_SUCCESS(pjmedia_transport_send_rtp(tp, pkt, sizeof(pkt)),
                        NULL, {rc = -790; goto on_return;});

        for (j = 0; j < ptime / 20; ++j) {
            const pj_int16_t *samples = (const pj_int16_t*)frame.buf;
            unsigned cnt;

            frame.type = PJMEDIA_FRAME_TYPE_AUDIO;
            frame.size = PJMEDIA_PIA_AVG_FSZ(&port->info);
            PJ_TEST_SUCCESS(pjmedia_port_get_frame(port, &frame), NULL,
                            {rc = -800; goto on_return;});
            cnt = (unsigned)frame.size / sizeof(pj_int16_t);
            for (k = 0; k < cnt && samples[k] == 0; ++k)
                ;
            /* The decoder starts with the second packet */
            if (i > 0 && k == cnt)
                ++silent;
        }
    }
    PJ_TEST_EQ(silent, 0, "silent frames", rc = -810);

    /* A frame that can't be decoded or recovered isn't always silent, but the
     * stream then takes another one from the jitter buffer. It may do so only
     * for the first packet.
     */
    PJ_TEST_SUCCESS(pjmedia_stream_get_stat_jbuf(stream, &jb), NULL,
                    {rc = -815; goto on_return;});
    PJ_TEST_LTE(jb.empty, 1, "undecoded frames", rc = -817);

    PJ_TEST_SUCCESS(pjmedia_stream_get_stat(stream, &stat), NULL,
                    {rc = -820; goto on_return;});
    PJ_TEST_EQ(stat.rx.loss, 1, NULL, rc = -830);
    PJ_TEST_EQ(stat.rx.loss_period.max, (int)ptime * 1000, "loss period",
               rc = -840);

on_return:
    if (stream)
        pjmedia_stream_destroy(stream);
    if (tp)
        pjmedia_transport_close(tp);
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
        status = run_test(endpt, 0, "PCMU/8000", "", "", ptimes[i].ptime,
                          PJ_MIN(ptimes[i].frames, MAX_FRAMES) * FRAME_BYTES);
        if (status != 0 && rc == 0)
            rc = status;
#endif
#if PJMEDIA_HAS_G722_CODEC
        status = run_test(endpt, 9, "G722/8000", "", "", ptimes[i].ptime,
                          PJ_MIN(ptimes[i].frames, MAX_FRAMES) * FRAME_BYTES);
        if (status != 0 && rc == 0)
            rc = status;
#endif
    }

#if PJMEDIA_HAS_ILBC_CODEC
    /* The 10 frames of 20 ms become 30 ms frames on codec open */
    status = pjmedia_codec_ilbc_init(endpt, 20);
    PJ_TEST_SUCCESS(status, NULL, if (rc == 0) rc = -7);
    if (status == PJ_SUCCESS) {
        status = run_test(endpt, 97, "iLBC/8000", "a=fmtp:97 mode=20\r\n",
                          "a=fmtp:97 mode=30\r\n", 200,
                          PJ_MIN(10, ILBC_MAX_FRAMES) * ILBC_FRAME_BYTES);
        if (status != 0 && rc == 0)
            rc = status;
        pjmedia_codec_ilbc_deinit();
    }
#endif

#if PJMEDIA_HAS_G711_CODEC
    status = restart_pkt_test(endpt);
    if (status != 0 && rc == 0)
        rc = status;
    status = latch_test(endpt, PJ_FALSE);
    if (status != 0 && rc == 0)
        rc = status;
    status = latch_test(endpt, PJ_TRUE);
    if (status != 0 && rc == 0)
        rc = status;
#endif
#if defined(PJMEDIA_TRANSPORT_SWITCH_REMOTE_ADDR) && \
    (PJMEDIA_TRANSPORT_SWITCH_REMOTE_ADDR == 1)
    status = rtcp_latch_test(endpt, PJ_FALSE);
    if (status != 0 && rc == 0)
        rc = status;
    status = rtcp_latch_test(endpt, PJ_TRUE);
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
        status = silent_frame_test(endpt, "opus/48000/2", 0,
                                   "Opus first frame");
        if (status != 0 && rc == 0)
            rc = status;
        /* The first byte is for SILK wideband stereo */
        status = opus_stereo_test(endpt, 20, 0x4C);
        if (status != 0 && rc == 0)
            rc = status;
        status = opus_stereo_test(endpt, 40, 0x54);
        if (status != 0 && rc == 0)
            rc = status;
        status = opus_stereo_test(endpt, 60, 0x5C);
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
