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
#include "test.h"

#if HAS_TRANSPORT_SRTP_TEST

#include <pjmedia/transport_srtp.h>

#define THIS_FILE "transport_srtp_test.c"


/* Tests for the SRTP RX roll over counter (ROC) handling:
 * - a RX stream initialized with a ROC that does not match the sender is
 *   recovered by retrying with the alternative ROC candidate,
 * - the ROC that authenticated is written back to the setting, so a later
 *   SRTP restart re-applies the correct one,
 * - a remote SSRC change is still accepted after the probation period,
 *   which requires the wildcard template to be kept alongside the specific
 *   stream in the RX policy list,
 * - a packet of a different SSRC authenticating first neither triggers
 *   nor closes the ROC retry,
 * - a failed retry does not leak a candidate that has not authenticated
 *   into the setting.
 *
 * The transports are connected through an in-memory loopback pair, so the
 * whole protect/unprotect path is exercised without sockets.
 */

#define TEST_SSRC       0x11111111u
#define TEST_SSRC_ALT   0x22222222u

/* 30-byte master keys (16-byte AES key + 14-byte salt) for the two
 * directions. The SRTP transport requires transmit and receive keys to
 * be different, and the sender's TX key must match the receiver's RX key.
 */
static char test_key_ab[31] = "0123456789abcdef0123456789abcd";
static char test_key_ba[31] = "fedcba9876543210fedcba98765432";


/* Minimal in-memory transport, delivering packets to a peer transport. */
typedef struct loopback_tp
{
    pjmedia_transport  base;
    struct loopback_tp *peer;

    /* Callbacks attached via attach2(). */
    void               *user_data;
    void              (*rtp_cb)(void *user_data, void *pkt, pj_ssize_t size);
    void              (*rtp_cb2)(pjmedia_tp_cb_param *param);
    void              (*rtcp_cb)(void *user_data, void *pkt, pj_ssize_t size);

    /* Writable, 32bit aligned buffer for delivering one packet. */
    pj_uint32_t         rx_buf[128];

    /* Copy of the last RTP or RTCP packet sent. */
    pj_uint32_t         tx_buf[128];
    pj_size_t           tx_len;

    /* Source address reported to the peer for RTP sent, if set. */
    pj_sockaddr         src_addr;
} loopback_tp;


static pj_status_t lb_get_info(pjmedia_transport *tp,
                               pjmedia_transport_info *info)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(info);
    return PJ_SUCCESS;
}

static pj_status_t lb_attach2(pjmedia_transport *tp,
                              pjmedia_transport_attach_param *att)
{
    loopback_tp *lb = (loopback_tp*)tp;

    PJ_ASSERT_RETURN(tp && att, PJ_EINVAL);

    lb->user_data = att->user_data;
    lb->rtp_cb = att->rtp_cb;
    lb->rtp_cb2 = att->rtp_cb2;
    lb->rtcp_cb = att->rtcp_cb;

    return PJ_SUCCESS;
}

static void lb_detach(pjmedia_transport *tp, void *strm)
{
    loopback_tp *lb = (loopback_tp*)tp;

    PJ_UNUSED_ARG(strm);

    lb->user_data = NULL;
    lb->rtp_cb = NULL;
    lb->rtp_cb2 = NULL;
    lb->rtcp_cb = NULL;
}

static pj_status_t lb_send_rtp(pjmedia_transport *tp,
                               const void *pkt,
                               pj_size_t size)
{
    loopback_tp *lb = (loopback_tp*)tp;
    loopback_tp *peer = lb->peer;
    pjmedia_tp_cb_param prm;

    if (size <= sizeof(lb->tx_buf)) {
        pj_memcpy(lb->tx_buf, pkt, size);
        lb->tx_len = size;
    }

    if (!peer)
        return PJ_SUCCESS;

    if (size > sizeof(peer->rx_buf))
        return PJ_ETOOBIG;

    /* Deliver a writable, 32bit aligned copy: the receiving SRTP layer
     * decrypts the packet in place.
     */
    pj_memcpy(peer->rx_buf, pkt, size);

    pj_bzero(&prm, sizeof(prm));
    prm.user_data = peer->user_data;
    prm.pkt = peer->rx_buf;
    prm.size = (pj_ssize_t)size;
    if (lb->src_addr.addr.sa_family)
        prm.src_addr = &lb->src_addr;

    if (peer->rtp_cb2) {
        (*peer->rtp_cb2)(&prm);
    } else if (peer->rtp_cb) {
        (*peer->rtp_cb)(peer->user_data, peer->rx_buf, (pj_ssize_t)size);
    }

    return PJ_SUCCESS;
}

static pj_status_t lb_send_rtcp(pjmedia_transport *tp,
                                const void *pkt,
                                pj_size_t size)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(size);
    return PJ_SUCCESS;
}

static pj_status_t lb_send_rtcp2(pjmedia_transport *tp,
                                 const pj_sockaddr_t *addr,
                                 unsigned addr_len,
                                 const void *pkt,
                                 pj_size_t size)
{
    loopback_tp *lb = (loopback_tp*)tp;

    PJ_UNUSED_ARG(addr);
    PJ_UNUSED_ARG(addr_len);

    if (size <= sizeof(lb->tx_buf)) {
        pj_memcpy(lb->tx_buf, pkt, size);
        lb->tx_len = size;
    }
    return PJ_SUCCESS;
}

static pj_status_t lb_media_create(pjmedia_transport *tp,
                                   pj_pool_t *sdp_pool,
                                   unsigned options,
                                   const pjmedia_sdp_session *sdp_remote,
                                   unsigned media_index)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(sdp_pool);
    PJ_UNUSED_ARG(options);
    PJ_UNUSED_ARG(sdp_remote);
    PJ_UNUSED_ARG(media_index);
    return PJ_SUCCESS;
}

static pj_status_t lb_encode_sdp(pjmedia_transport *tp,
                                 pj_pool_t *sdp_pool,
                                 pjmedia_sdp_session *sdp_local,
                                 const pjmedia_sdp_session *sdp_remote,
                                 unsigned media_index)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(sdp_pool);
    PJ_UNUSED_ARG(sdp_local);
    PJ_UNUSED_ARG(sdp_remote);
    PJ_UNUSED_ARG(media_index);
    return PJ_SUCCESS;
}

static pj_status_t lb_media_start(pjmedia_transport *tp,
                                  pj_pool_t *pool,
                                  const pjmedia_sdp_session *sdp_local,
                                  const pjmedia_sdp_session *sdp_remote,
                                  unsigned media_index)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(sdp_local);
    PJ_UNUSED_ARG(sdp_remote);
    PJ_UNUSED_ARG(media_index);
    return PJ_SUCCESS;
}

static pj_status_t lb_media_stop(pjmedia_transport *tp)
{
    PJ_UNUSED_ARG(tp);
    return PJ_SUCCESS;
}

static pj_status_t lb_simulate_lost(pjmedia_transport *tp,
                                    pjmedia_dir dir,
                                    unsigned pct_lost)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(dir);
    PJ_UNUSED_ARG(pct_lost);
    return PJ_SUCCESS;
}

static pj_status_t lb_destroy(pjmedia_transport *tp)
{
    PJ_UNUSED_ARG(tp);
    return PJ_SUCCESS;
}


static pjmedia_transport_op loopback_op =
{
    &lb_get_info,
    NULL, /* &lb_attach, */
    &lb_detach,
    &lb_send_rtp,
    &lb_send_rtcp,
    &lb_send_rtcp2,
    &lb_media_create,
    &lb_encode_sdp,
    &lb_media_start,
    &lb_media_stop,
    &lb_simulate_lost,
    &lb_destroy,
    &lb_attach2
};


/* Test fixture: SRTP sender over loopback A, SRTP receiver over loopback B. */
typedef struct srtp_fixture
{
    loopback_tp        *a, *b;
    pjmedia_transport  *tx, *rx;

    /* Observed at the receiver's application callback. */
    unsigned            rx_count;
    pj_uint32_t         rx_last_ssrc;
    pj_uint16_t         rx_last_seq;
} srtp_fixture;


static void on_rx_rtp(void *user_data, void *pkt, pj_ssize_t size)
{
    srtp_fixture *f = (srtp_fixture*)user_data;
    const pj_uint8_t *buf = (const pj_uint8_t*)pkt;

    if (size < 12)
        return;

    f->rx_count++;
    f->rx_last_seq = (pj_uint16_t)((buf[2] << 8) | buf[3]);
    f->rx_last_ssrc = ((pj_uint32_t)buf[8] << 24) | ((pj_uint32_t)buf[9] << 16) |
                      ((pj_uint32_t)buf[10] << 8) | (pj_uint32_t)buf[11];
}

static void loopback_init(loopback_tp *lb, const char *name, loopback_tp *peer)
{
    pj_bzero(lb, sizeof(*lb));
    pj_ansi_strncpy(lb->base.name, name, sizeof(lb->base.name) - 1);
    lb->base.type = PJMEDIA_TRANSPORT_TYPE_USER;
    lb->base.op = &loopback_op;
    lb->peer = peer;
}

static void make_crypto(pjmedia_srtp_crypto *crypto, char *key)
{
    pj_bzero(crypto, sizeof(*crypto));
    crypto->name = pj_str("AES_CM_128_HMAC_SHA1_80");
    crypto->key = pj_str(key);
}

static void fixture_destroy(srtp_fixture *f);

static pj_status_t fixture_init(srtp_fixture *f,
                                pj_pool_t *pool,
                                pjmedia_endpt *endpt,
                                const pjmedia_srtp_setting *tx_setting,
                                const pjmedia_srtp_setting *rx_setting)
{
    pjmedia_srtp_crypto crypto_ab, crypto_ba;
    pjmedia_transport_attach_param att;
    pj_status_t status;

    pj_bzero(f, sizeof(*f));

    f->a = PJ_POOL_ZALLOC_T(pool, loopback_tp);
    f->b = PJ_POOL_ZALLOC_T(pool, loopback_tp);
    loopback_init(f->a, "loopA", f->b);
    loopback_init(f->b, "loopB", f->a);

    status = pjmedia_transport_srtp_create(endpt, &f->a->base, tx_setting,
                                           &f->tx);
    if (status != PJ_SUCCESS) {
        fixture_destroy(f);
        return status;
    }

    status = pjmedia_transport_srtp_create(endpt, &f->b->base, rx_setting,
                                           &f->rx);
    if (status != PJ_SUCCESS) {
        fixture_destroy(f);
        return status;
    }

    /* Key A protects A->B, key B protects B->A. */
    make_crypto(&crypto_ab, test_key_ab);
    make_crypto(&crypto_ba, test_key_ba);

    status = pjmedia_transport_srtp_start(f->tx, &crypto_ab, &crypto_ba);
    if (status != PJ_SUCCESS) {
        fixture_destroy(f);
        return status;
    }

    status = pjmedia_transport_srtp_start(f->rx, &crypto_ba, &crypto_ab);
    if (status != PJ_SUCCESS) {
        fixture_destroy(f);
        return status;
    }

    pj_bzero(&att, sizeof(att));
    att.media_type = PJMEDIA_TYPE_AUDIO;
    att.user_data = f;
    att.rtp_cb = &on_rx_rtp;

    status = pjmedia_transport_attach2(f->rx, &att);
    if (status != PJ_SUCCESS)
        fixture_destroy(f);

    return status;
}

static void fixture_destroy(srtp_fixture *f)
{
    /* Also closes the member (loopback) transports. */
    if (f->tx) {
        pjmedia_transport_close(f->tx);
        f->tx = NULL;
    }
    if (f->rx) {
        pjmedia_transport_close(f->rx);
        f->rx = NULL;
    }
}

/* Send one RTP packet (20 bytes: 12 byte header + 8 byte payload). */
static void fixture_send(srtp_fixture *f, pj_uint32_t ssrc, pj_uint16_t seq)
{
    pj_uint8_t buf[20];
    pj_uint32_t v32;

    pj_bzero(buf, sizeof(buf));
    buf[0] = 0x80;                  /* V=2 */
    buf[1] = 96;                    /* dynamic PT, outside RTCP range */
    buf[2] = (pj_uint8_t)(seq >> 8);
    buf[3] = (pj_uint8_t)(seq & 0xFF);
    v32 = pj_htonl(160u * seq);     /* timestamp */
    pj_memcpy(&buf[4], &v32, 4);
    v32 = pj_htonl(ssrc);
    pj_memcpy(&buf[8], &v32, 4);
    pj_memset(&buf[12], 0x55, 8);   /* payload */

    pjmedia_transport_send_rtp(f->tx, buf, sizeof(buf));
}


#define CHECK(cond, msg) \
    do { \
        if (!(cond)) { PJ_LOG(3,(THIS_FILE, "FAILED: %s", msg)); rc = 1; } \
        else { PJ_LOG(4,(THIS_FILE, "ok: %s", msg)); } \
    } while (0)


/* The receiver is initialized with ROC 1 while the sender starts at
 * ROC 0 (e.g. the remote restarted its stream). The first packet cannot
 * authenticate, the retry must find ROC 0, and the winning ROC must be
 * written back to the setting with the retry window closed afterwards.
 */
static int scenario_retry_recovery(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting tx_setting, rx_setting, after;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&tx_setting);
    pjmedia_srtp_setting_default(&rx_setting);

    rx_setting.rx_roc.ssrc = TEST_SSRC;
    rx_setting.rx_roc.roc = 1;
    rx_setting.prev_rx_roc.ssrc = TEST_SSRC;
    rx_setting.prev_rx_roc.roc = 0;

    status = fixture_init(&f, pool, endpt, &tx_setting, &rx_setting);
    CHECK(status == PJ_SUCCESS, "fixture init (ROC mismatch)");
    if (status != PJ_SUCCESS)
        return 1;

    fixture_send(&f, TEST_SSRC, 1000);  /* must recover via the retry */
    fixture_send(&f, TEST_SSRC, 1001);
    fixture_send(&f, TEST_SSRC, 1002);

    CHECK(f.rx_count == 3, "all packets delivered despite ROC mismatch");

    CHECK(pjmedia_transport_srtp_get_setting(f.rx, &after) == PJ_SUCCESS,
          "get_setting");
    CHECK(after.rx_roc.ssrc == TEST_SSRC && after.rx_roc.roc == 0,
          "winning ROC 0 written back to rx_roc");
    CHECK(after.prev_rx_roc.ssrc == 0,
          "retry window closed after the stream authenticated");

    fixture_destroy(&f);
    return rc;
}


/* Send an RTCP SR from the receiver and return its SRTCP index. */
static pj_uint32_t fixture_send_rtcp_get_index(srtp_fixture *f)
{
    pj_uint8_t buf[28];
    pj_uint32_t v32;
    const pj_uint8_t *p;

    pj_bzero(buf, sizeof(buf));
    buf[0] = 0x80;                  /* V=2 */
    buf[1] = 200;                   /* SR */
    buf[3] = 6;                     /* length in 32-bit words minus one */
    v32 = pj_htonl(TEST_SSRC_ALT);
    pj_memcpy(&buf[4], &v32, 4);

    f->b->tx_len = 0;
    pjmedia_transport_send_rtcp(f->rx, buf, sizeof(buf));
    if (f->b->tx_len < sizeof(buf) + 4 + 10)
        return 0;

    /* E flag and index precede the 10-byte auth tag */
    p = (const pj_uint8_t*)f->b->tx_buf + f->b->tx_len - 14;
    return (((pj_uint32_t)p[0] << 24) | ((pj_uint32_t)p[1] << 16) |
            ((pj_uint32_t)p[2] << 8) | (pj_uint32_t)p[3]) & 0x7FFFFFFF;
}


/* A packet replayed during the probation period may reset the receiving
 * direction, but only once per probation period, and with the configured
 * RX ROC. The sending direction must keep its state (here the SRTCP
 * index), as rebuilding it would reuse keystream.
 */
static int scenario_replay_rx_reset(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting tx_setting, rx_setting;
    pj_uint32_t replay[128];
    pj_size_t replay_len = 0;
    pj_uint32_t idx1, idx2;
    pj_uint16_t seq;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&tx_setting);
    pjmedia_srtp_setting_default(&rx_setting);
    tx_setting.tx_roc.ssrc = TEST_SSRC;
    tx_setting.tx_roc.roc = 1;
    rx_setting.rx_roc.ssrc = TEST_SSRC;
    rx_setting.rx_roc.roc = 1;

    status = fixture_init(&f, pool, endpt, &tx_setting, &rx_setting);
    CHECK(status == PJ_SUCCESS, "fixture init (replay)");
    if (status != PJ_SUCCESS)
        return 1;

    for (seq = 1000; seq < 1005; ++seq) {
        fixture_send(&f, TEST_SSRC, seq);
        if (seq == 1000) {
            replay_len = f.a->tx_len;
            pj_memcpy(replay, f.a->tx_buf, replay_len);
        }
    }
    CHECK(f.rx_count == 5, "packets delivered before the replay");

    fixture_send_rtcp_get_index(&f);
    idx1 = fixture_send_rtcp_get_index(&f);
    CHECK(idx1 != 0, "SRTCP index found");

    lb_send_rtp(&f.a->base, replay, replay_len);
    CHECK(f.rx_count == 6, "first replay in probation resets RX");

    idx2 = fixture_send_rtcp_get_index(&f);
    CHECK(idx2 == idx1 + 1, "SRTCP index continues after the RX reset");

    lb_send_rtp(&f.a->base, replay, replay_len);
    CHECK(f.rx_count == 6, "second replay in probation is dropped");

    fixture_send(&f, TEST_SSRC, 1005);
    CHECK(f.rx_count == 7 && f.rx_last_seq == 1005,
          "stream continues with the configured RX ROC");

    fixture_destroy(&f);
    return rc;
}


/* The sender restarts SRTP and its stream with a lower RTP seq during
 * the probation period. The receiver must reset RX and accept it.
 */
static int scenario_restart_lower_seq(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting setting;
    pjmedia_srtp_crypto crypto_ab, crypto_ba;
    pj_uint16_t seq;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&setting);
    status = fixture_init(&f, pool, endpt, &setting, &setting);
    CHECK(status == PJ_SUCCESS, "fixture init (lower seq)");
    if (status != PJ_SUCCESS)
        return 1;

    for (seq = 1000; seq < 1005; ++seq)
        fixture_send(&f, TEST_SSRC, seq);

    make_crypto(&crypto_ab, test_key_ab);
    make_crypto(&crypto_ba, test_key_ba);
    status = pjmedia_transport_srtp_start(f.tx, &crypto_ab, &crypto_ba);
    CHECK(status == PJ_SUCCESS, "sender SRTP restarted");

    fixture_send(&f, TEST_SSRC, 10);
    fixture_send(&f, TEST_SSRC, 11);
    CHECK(f.rx_count == 7 && f.rx_last_seq == 11,
          "restarted stream with a lower seq accepted");

    fixture_destroy(&f);
    return rc;
}


/* With the member transport reporting the source address, only the
 * remote may reset the RX context during probation, and after a reset,
 * copies of earlier packets from another source must not be accepted.
 */
static int scenario_replay_other_src(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    enum { REC_CNT = 5 };
    srtp_fixture f;
    pjmedia_srtp_setting setting;
    pj_sockaddr peer_addr, other_addr;
    pj_uint32_t rec[REC_CNT][16];
    pj_size_t rec_len[REC_CNT];
    pj_str_t s;
    unsigned i;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&setting);
    status = fixture_init(&f, pool, endpt, &setting, &setting);
    CHECK(status == PJ_SUCCESS, "fixture init (other source)");
    if (status != PJ_SUCCESS)
        return 1;

    pj_sockaddr_in_init(&peer_addr.ipv4, pj_cstr(&s, "127.0.0.1"), 4000);
    pj_sockaddr_in_init(&other_addr.ipv4, pj_cstr(&s, "127.0.0.2"), 5000);

    pj_sockaddr_cp(&f.a->src_addr, &peer_addr);
    for (i = 0; i < REC_CNT; ++i) {
        fixture_send(&f, TEST_SSRC, (pj_uint16_t)(1000 + i));
        rec_len[i] = f.a->tx_len;
        pj_memcpy(rec[i], f.a->tx_buf, rec_len[i]);
    }
    CHECK(f.rx_count == REC_CNT, "packets delivered from the remote");

    pj_sockaddr_cp(&f.a->src_addr, &other_addr);
    lb_send_rtp(&f.a->base, rec[0], rec_len[0]);
    CHECK(f.rx_count == REC_CNT, "replay from another source dropped");

    pj_sockaddr_cp(&f.a->src_addr, &peer_addr);
    lb_send_rtp(&f.a->base, rec[0], rec_len[0]);
    CHECK(f.rx_count == REC_CNT + 1, "replay from the remote resets RX");

    pj_sockaddr_cp(&f.a->src_addr, &other_addr);
    for (i = 1; i < REC_CNT; ++i)
        lb_send_rtp(&f.a->base, rec[i], rec_len[i]);
    CHECK(f.rx_count == REC_CNT + 1,
          "copies from another source dropped after the RX reset");

    pj_sockaddr_cp(&f.a->src_addr, &peer_addr);
    fixture_send(&f, TEST_SSRC, 1000 + REC_CNT);
    CHECK(f.rx_count == REC_CNT + 2 && f.rx_last_seq == 1000 + REC_CNT,
          "stream from the remote continues");

    fixture_destroy(&f);
    return rc;
}


/* Remote SSRC change after the probation period: the receiver has a
 * specific stream for SSRC 1, but must still accept SSRC 2 through the
 * wildcard template kept alongside in the RX policy list.
 */
static int scenario_new_ssrc(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting tx_setting, rx_setting;
    pj_status_t status;
    unsigned i;
    int rc = 0;

    pjmedia_srtp_setting_default(&tx_setting);
    pjmedia_srtp_setting_default(&rx_setting);

    /* Selects ssrc_specific(TEST_SSRC) + template, and matches the
     * sender's ROC, so no retry is involved here.
     */
    rx_setting.rx_roc.ssrc = TEST_SSRC;
    rx_setting.rx_roc.roc = 0;
    rx_setting.prev_rx_roc.ssrc = TEST_SSRC;
    rx_setting.prev_rx_roc.roc = 1;

    status = fixture_init(&f, pool, endpt, &tx_setting, &rx_setting);
    CHECK(status == PJ_SUCCESS, "fixture init (SSRC change)");
    if (status != PJ_SUCCESS)
        return 1;

    /* Exhaust the SRTP probation (100 packets) on the known SSRC, so the
     * new SSRC cannot be recovered by the probation restart path.
     */
    for (i = 0; i < 105; i++)
        fixture_send(&f, TEST_SSRC, (pj_uint16_t)(2000 + i));

    CHECK(f.rx_count == 105, "packets of the known SSRC delivered");

    fixture_send(&f, TEST_SSRC_ALT, 5000);

    CHECK(f.rx_count == 106, "packet with new SSRC delivered via template");
    CHECK(f.rx_last_ssrc == TEST_SSRC_ALT, "delivered packet has the new SSRC");

    fixture_destroy(&f);
    return rc;
}


/* Remote change shape: the receiver expects ROC 0 while the sender
 * continues at ROC 1. The retry must recover with the non-zero ROC and
 * write it back, so a later SRTP restart re-applies the winning ROC.
 */
static int scenario_winner_writeback(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting tx_setting, rx_setting, after;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&tx_setting);
    pjmedia_srtp_setting_default(&rx_setting);

    /* Sender transmits with ROC 1. */
    tx_setting.tx_roc.ssrc = TEST_SSRC;
    tx_setting.tx_roc.roc = 1;

    /* Receiver expects ROC 0, with the sender's ROC 1 as alternative. */
    rx_setting.rx_roc.ssrc = TEST_SSRC;
    rx_setting.rx_roc.roc = 0;
    rx_setting.prev_rx_roc.ssrc = TEST_SSRC;
    rx_setting.prev_rx_roc.roc = 1;

    status = fixture_init(&f, pool, endpt, &tx_setting, &rx_setting);
    CHECK(status == PJ_SUCCESS, "fixture init (winner write-back)");
    if (status != PJ_SUCCESS)
        return 1;

    fixture_send(&f, TEST_SSRC, 1000);  /* must recover via the retry */
    fixture_send(&f, TEST_SSRC, 1001);

    CHECK(f.rx_count == 2, "packets delivered despite ROC mismatch");

    CHECK(pjmedia_transport_srtp_get_setting(f.rx, &after) == PJ_SUCCESS,
          "get_setting");
    CHECK(after.rx_roc.ssrc == TEST_SSRC && after.rx_roc.roc == 1,
          "winning ROC 1 written back to rx_roc");
    CHECK(after.prev_rx_roc.ssrc == 0,
          "retry window closed after the stream authenticated");

    fixture_destroy(&f);
    return rc;
}


/* A packet of a different SSRC authenticates first (e.g. an SBC
 * switching the media source); it must neither trigger nor close the
 * ROC retry of the SSRC the candidates belong to.
 */
static int scenario_other_ssrc_first(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting tx_setting, rx_setting, after;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&tx_setting);
    pjmedia_srtp_setting_default(&rx_setting);

    rx_setting.rx_roc.ssrc = TEST_SSRC;
    rx_setting.rx_roc.roc = 1;
    rx_setting.prev_rx_roc.ssrc = TEST_SSRC;
    rx_setting.prev_rx_roc.roc = 0;

    status = fixture_init(&f, pool, endpt, &tx_setting, &rx_setting);
    CHECK(status == PJ_SUCCESS, "fixture init (other SSRC first)");
    if (status != PJ_SUCCESS)
        return 1;

    fixture_send(&f, TEST_SSRC_ALT, 4000);
    CHECK(f.rx_count == 1, "packet of other SSRC delivered via template");

    fixture_send(&f, TEST_SSRC, 1000);  /* must still recover via retry */
    fixture_send(&f, TEST_SSRC, 1001);

    CHECK(f.rx_count == 3, "known SSRC recovers after the other SSRC");

    CHECK(pjmedia_transport_srtp_get_setting(f.rx, &after) == PJ_SUCCESS,
          "get_setting");
    CHECK(after.rx_roc.ssrc == TEST_SSRC && after.rx_roc.roc == 0,
          "winning ROC 0 written back to rx_roc");
    CHECK(after.prev_rx_roc.ssrc == 0,
          "retry window closed after the stream authenticated");

    fixture_destroy(&f);
    return rc;
}


/* Neither ROC candidate matches the sender: the retries fail, but they
 * must not leak a candidate that has not authenticated into the
 * setting, and the retry window must stay open.
 */
static int scenario_retry_keeps_setting(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    srtp_fixture f;
    pjmedia_srtp_setting tx_setting, rx_setting, after;
    pj_status_t status;
    int rc = 0;

    pjmedia_srtp_setting_default(&tx_setting);
    pjmedia_srtp_setting_default(&rx_setting);

    /* Sender transmits with ROC 5. */
    tx_setting.tx_roc.ssrc = TEST_SSRC;
    tx_setting.tx_roc.roc = 5;

    rx_setting.rx_roc.ssrc = TEST_SSRC;
    rx_setting.rx_roc.roc = 1;
    rx_setting.prev_rx_roc.ssrc = TEST_SSRC;
    rx_setting.prev_rx_roc.roc = 0;

    status = fixture_init(&f, pool, endpt, &tx_setting, &rx_setting);
    CHECK(status == PJ_SUCCESS, "fixture init (setting untouched)");
    if (status != PJ_SUCCESS)
        return 1;

    /* An odd number of failed retries, so an alternating leak would
     * show up in the setting.
     */
    fixture_send(&f, TEST_SSRC, 1000);
    fixture_send(&f, TEST_SSRC, 1001);
    fixture_send(&f, TEST_SSRC, 1002);

    CHECK(f.rx_count == 0, "no packet can authenticate");

    CHECK(pjmedia_transport_srtp_get_setting(f.rx, &after) == PJ_SUCCESS,
          "get_setting");
    CHECK(after.rx_roc.ssrc == TEST_SSRC && after.rx_roc.roc == 1,
          "setting untouched by failed retries");
    CHECK(after.prev_rx_roc.ssrc == TEST_SSRC && after.prev_rx_roc.roc == 0,
          "retry window still open with the original candidates");

    fixture_destroy(&f);
    return rc;
}


#if defined(PJMEDIA_SRTP_HAS_SDES) && (PJMEDIA_SRTP_HAS_SDES != 0)

static void sdes_on_rx_rtp(void *user_data, void *pkt, pj_ssize_t size)
{
    PJ_UNUSED_ARG(pkt);
    PJ_UNUSED_ARG(size);
    ++*(unsigned*)user_data;
}

/* SDES offerer with SRTP mandatory. An answer key that decodes to zero
 * bytes must be rejected, and no RTP may be sent in plain text. With a
 * valid key the same flow must start SRTP.
 */
static int scenario_sdes_answer_key(pj_pool_t *pool, pjmedia_endpt *endpt,
                                    pj_bool_t valid_key)
{
    static const char *offer_str =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n";
    enum { ANSWER_LEN = 256 };
    loopback_tp *a, *b;
    pjmedia_transport *tp = NULL;
    pjmedia_srtp_setting opt;
    pjmedia_transport_attach_param att;
    pjmedia_sdp_session *offer, *answer;
    char *answer_str;
    pj_uint8_t rtp[20];
    unsigned rx_cnt = 0;
    int len;
    pj_status_t status;
    int rc = 0;

    a = PJ_POOL_ZALLOC_T(pool, loopback_tp);
    b = PJ_POOL_ZALLOC_T(pool, loopback_tp);
    loopback_init(a, "sdesA", b);
    loopback_init(b, "sdesB", a);

    pj_bzero(&att, sizeof(att));
    att.user_data = &rx_cnt;
    att.rtp_cb = &sdes_on_rx_rtp;
    pjmedia_transport_attach2(&b->base, &att);

    pjmedia_srtp_setting_default(&opt);
    opt.use = PJMEDIA_SRTP_MANDATORY;
    opt.keying_count = 1;
    opt.keying[0] = PJMEDIA_SRTP_KEYING_SDES;
    opt.crypto_count = 1;
    make_crypto(&opt.crypto[0], test_key_ab);

    status = pjmedia_transport_srtp_create(endpt, &a->base, &opt, &tp);
    CHECK(status == PJ_SUCCESS, "SDES transport created");
    if (status != PJ_SUCCESS)
        return 1;

    answer_str = (char*)pj_pool_alloc(pool, ANSWER_LEN);
    len = pj_ansi_snprintf(answer_str, ANSWER_LEN,
                           "v=0\r\n"
                           "o=- 2 2 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "c=IN IP4 127.0.0.1\r\n"
                           "t=0 0\r\n"
                           "m=audio 4002 RTP/SAVP 0\r\n"
                           "a=crypto:1 AES_CM_128_HMAC_SHA1_80 inline:%s\r\n",
                           valid_key ?
                               "ZmVkY2JhOTg3NjU0MzIxMGZlZGNiYTk4NzY1NDMy" :
                               "=");

    status = pjmedia_sdp_parse(pool, (char*)offer_str,
                               pj_ansi_strlen(offer_str), &offer);
    if (status == PJ_SUCCESS)
        status = pjmedia_sdp_parse(pool, answer_str, len, &answer);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_create(tp, pool, 0, NULL, 0);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(tp, pool, offer, NULL, 0);
    CHECK(status == PJ_SUCCESS, "SDES offer created");
    if (status != PJ_SUCCESS) {
        pjmedia_transport_close(tp);
        return 1;
    }

    status = pjmedia_transport_media_start(tp, pool, offer, answer, 0);
    if (valid_key) {
        CHECK(status == PJ_SUCCESS, "answer with a valid key accepted");
    } else {
        CHECK(status != PJ_SUCCESS, "answer with an empty key rejected");
    }

    pj_bzero(rtp, sizeof(rtp));
    rtp[0] = 0x80;
    rtp[11] = 1;
    pjmedia_transport_send_rtp(tp, rtp, sizeof(rtp));
    if (valid_key) {
        CHECK(rx_cnt == 1, "SRTP packet sent");
    } else {
        CHECK(rx_cnt == 0, "no plain RTP sent");
    }

    pjmedia_transport_close(tp);
    return rc;
}

/* a=crypto must not be written past the media's attribute array. */
static int scenario_sdes_attr_full(pj_pool_t *pool, pjmedia_endpt *endpt,
                                   unsigned free_cnt)
{
    static const char *offer_str =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n";
    loopback_tp *a, *b;
    pjmedia_transport *tp = NULL;
    pjmedia_srtp_setting opt;
    pjmedia_sdp_session *offer;
    pjmedia_sdp_media *m;
    pj_status_t status;
    int rc = 0;

    a = PJ_POOL_ZALLOC_T(pool, loopback_tp);
    b = PJ_POOL_ZALLOC_T(pool, loopback_tp);
    loopback_init(a, "fullA", b);
    loopback_init(b, "fullB", a);

    pjmedia_srtp_setting_default(&opt);
    opt.use = PJMEDIA_SRTP_OPTIONAL;
    opt.keying_count = 1;
    opt.keying[0] = PJMEDIA_SRTP_KEYING_SDES;
    opt.crypto_count = 1;
    make_crypto(&opt.crypto[0], test_key_ab);

    status = pjmedia_transport_srtp_create(endpt, &a->base, &opt, &tp);
    CHECK(status == PJ_SUCCESS, "SDES transport created");
    if (status != PJ_SUCCESS)
        return 1;

    status = pjmedia_sdp_parse(pool, (char*)offer_str,
                               pj_ansi_strlen(offer_str), &offer);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_create(tp, pool, 0, NULL, 0);
    CHECK(status == PJ_SUCCESS, "SDES media created");
    if (status != PJ_SUCCESS) {
        pjmedia_transport_close(tp);
        return 1;
    }

    m = offer->media[0];
    while (m->attr_count < PJMEDIA_MAX_SDP_ATTR - free_cnt) {
        pjmedia_sdp_media_add_attr(m,
                                   pjmedia_sdp_attr_create(pool, "x", NULL));
    }

    status = pjmedia_transport_encode_sdp(tp, pool, offer, NULL, 0);
    if (free_cnt) {
        CHECK(status == PJ_SUCCESS, "crypto added in the last free slot");
        CHECK(m->attr_count == PJMEDIA_MAX_SDP_ATTR, "attributes are full");
    } else {
        CHECK(status != PJ_SUCCESS, "no room for crypto is an error");
        CHECK(m->attr_count <= PJMEDIA_MAX_SDP_ATTR, "no attribute overflow");
    }

    pjmedia_transport_close(tp);
    return rc;
}

#endif  /* PJMEDIA_SRTP_HAS_SDES */


#if defined(PJMEDIA_SRTP_HAS_DTLS) && (PJMEDIA_SRTP_HAS_DTLS != 0) && \
    (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL)

/* DTLS-SRTP keying runs over real UDP sockets on 127.0.0.1, polled from
 * this thread.
 */
typedef struct dtls_peer
{
    pjmedia_transport   *tp;
    pjmedia_sdp_session *sdp;
    pj_status_t          nego_status;
    unsigned             nego_cnt;
} dtls_peer;


static void dtls_on_nego_complete(pjmedia_transport *tp, pj_status_t result)
{
    dtls_peer *peer = (dtls_peer*)tp->user_data;

    if (peer) {
        peer->nego_status = result;
        ++peer->nego_cnt;
    }
}

static pj_status_t dtls_peer_create(pjmedia_endpt *endpt, const char *name,
                                    dtls_peer *peer)
{
    pj_str_t addr = pj_str("127.0.0.1");
    pjmedia_transport *udp = NULL;
    pjmedia_srtp_setting opt;
    pj_status_t status = PJ_EUNKNOWN;
    unsigned i;

    pj_bzero(peer, sizeof(*peer));
    peer->nego_status = PJ_EPENDING;

    for (i = 0; i < 20 && status != PJ_SUCCESS; ++i) {
        int port = 40000 + (pj_rand() % 10000) * 2;
        status = pjmedia_transport_udp_create2(endpt, name, &addr, port, 0,
                                               &udp);
    }
    if (status != PJ_SUCCESS)
        return status;

    pjmedia_srtp_setting_default(&opt);
    opt.use = PJMEDIA_SRTP_MANDATORY;
    opt.close_member_tp = PJ_TRUE;
    opt.keying_count = 1;
    opt.keying[0] = PJMEDIA_SRTP_KEYING_DTLS_SRTP;
    opt.user_data = peer;
    opt.cb.on_srtp_nego_complete = &dtls_on_nego_complete;

    status = pjmedia_transport_srtp_create(endpt, udp, &opt, &peer->tp);
    if (status != PJ_SUCCESS)
        pjmedia_transport_close(udp);

    return status;
}

static pj_status_t dtls_peer_create_sdp(pj_pool_t *pool, dtls_peer *peer)
{
    enum { SDP_LEN = 160 };
    pjmedia_transport_info info;
    char *buf;
    int len;

    pjmedia_transport_info_init(&info);
    pjmedia_transport_get_info(peer->tp, &info);

    buf = (char*)pj_pool_alloc(pool, SDP_LEN);
    len = pj_ansi_snprintf(buf, SDP_LEN,
                           "v=0\r\n"
                           "o=- 1 1 IN IP4 127.0.0.1\r\n"
                           "s=-\r\n"
                           "c=IN IP4 127.0.0.1\r\n"
                           "t=0 0\r\n"
                           "m=audio %u RTP/AVP 0\r\n",
                           (unsigned)pj_sockaddr_get_port(
                                        &info.sock_info.rtp_addr_name));
    if (len < 1 || len >= SDP_LEN)
        return PJ_ETOOSMALL;

    return pjmedia_sdp_parse(pool, buf, len, &peer->sdp);
}

/* Poll until the peer's DTLS nego completes, or for msec */
static void dtls_poll(pjmedia_endpt *endpt, dtls_peer *peer, unsigned msec)
{
    pj_time_val now, end;

    pj_gettickcount(&end);
    end.sec += msec / 1000;
    end.msec += msec % 1000;
    pj_time_val_normalize(&end);
    do {
        pj_time_val timeout = {0, 10};
        pj_ioqueue_poll(pjmedia_endpt_get_ioqueue(endpt), &timeout);
        pj_gettickcount(&now);
    } while ((!peer || peer->nego_status == PJ_EPENDING) &&
             PJ_TIME_VAL_LT(now, end));
}

static pj_bool_t dtls_srtp_active(dtls_peer *peer)
{
    pjmedia_transport_info info;
    pjmedia_srtp_info *srtp_info;

    pjmedia_transport_info_init(&info);
    pjmedia_transport_get_info(peer->tp, &info);
    srtp_info = (pjmedia_srtp_info*)
                pjmedia_transport_info_get_spc_info(
                                    &info, PJMEDIA_TRANSPORT_TYPE_SRTP);
    return srtp_info && srtp_info->active;
}

typedef enum dtls_fprint_case
{
    DTLS_FPRINT_VALID,
    DTLS_FPRINT_TAMPERED,
    DTLS_FPRINT_EMPTY
} dtls_fprint_case;

/* The answerer becomes the DTLS client and starts the handshake from
 * encode_sdp(), so the handshake can complete before media_start(), e.g.
 * while the call is ringing. A fingerprint mismatch found at that point
 * must still fail media_start() instead of SRTP being started with the
 * unverified peer's keys. An empty fingerprint must be rejected by
 * encode_sdp(). With a valid fingerprint the same flow must succeed.
 */
static int scenario_dtls_fprint(pj_pool_t *pool, pjmedia_endpt *endpt,
                                dtls_fprint_case fp_case)
{
    dtls_peer a, b;
    pjmedia_sdp_session *offer;
    pj_status_t status;
    int rc = 0;

    pj_bzero(&a, sizeof(a));
    pj_bzero(&b, sizeof(b));

    status = dtls_peer_create(endpt, "dtlsA", &a);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create(endpt, "dtlsB", &b);
    CHECK(status == PJ_SUCCESS, "create DTLS-SRTP transports");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* A offers (a=setup:actpass) */
    status = pjmedia_transport_media_create(a.tp, pool, 0, NULL, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &a);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(a.tp, pool, a.sdp, NULL, 0);
    CHECK(status == PJ_SUCCESS, "create offer");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* What B receives. When tampered, the certificate A presents does
     * not match the offered fingerprint, as with a man in the middle.
     */
    offer = pjmedia_sdp_session_clone(pool, a.sdp);
    if (fp_case != DTLS_FPRINT_VALID) {
        pjmedia_sdp_attr *fp;

        fp = pjmedia_sdp_media_find_attr2(offer->media[0], "fingerprint",
                                          NULL);
        CHECK(fp && fp->value.slen, "offer has a=fingerprint");
        if (!fp || !fp->value.slen)
            goto on_return;
        if (fp_case == DTLS_FPRINT_EMPTY) {
            fp->value.slen = 0;
        } else {
            fp->value.ptr[fp->value.slen-1] =
                (char)(fp->value.ptr[fp->value.slen-1] == '0' ? '1' : '0');
        }
    }

    /* B answers (a=setup:active) and starts the handshake */
    status = pjmedia_transport_media_create(b.tp, pool, 0, offer, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &b);
    CHECK(status == PJ_SUCCESS, "prepare answer");
    if (status != PJ_SUCCESS)
        goto on_return;

    status = pjmedia_transport_encode_sdp(b.tp, pool, b.sdp, offer, 0);
    if (fp_case == DTLS_FPRINT_EMPTY) {
        CHECK(status == PJMEDIA_SRTP_DTLS_ENOFPRINT,
              "encode_sdp() rejects an empty fingerprint");
        goto on_return;
    }
    CHECK(status == PJ_SUCCESS, "create answer");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Let the handshake complete before media_start() */
    dtls_poll(endpt, &b, 10000);

    status = pjmedia_transport_media_start(b.tp, pool, b.sdp, offer, 0);

    if (fp_case == DTLS_FPRINT_TAMPERED) {
        CHECK(b.nego_status == PJMEDIA_SRTP_DTLS_EFPNOTMATCH,
              "DTLS nego reports the fingerprint mismatch");
        CHECK(status != PJ_SUCCESS,
              "media_start() fails after the fingerprint mismatch");
        CHECK(!dtls_srtp_active(&b), "SRTP not started with unverified keys");

        /* B aborts the handshake on A's certificate (with an alert) */
        dtls_poll(endpt, NULL, 500);
        CHECK(a.nego_status != PJ_SUCCESS,
              "handshake aborted on the mismatching certificate");
    } else {
        CHECK(b.nego_status == PJ_SUCCESS, "DTLS nego verified");
        CHECK(status == PJ_SUCCESS, "media_start() succeeds");
        CHECK(dtls_srtp_active(&b), "SRTP started");
    }

on_return:
    if (b.tp)
        pjmedia_transport_close(b.tp);
    if (a.tp)
        pjmedia_transport_close(a.tp);
    return rc;
}

#if !defined(PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR) || \
    PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR==0
/* A verified call is re-offered with a fingerprint that does not match the
 * certificate the offerer presents in the new handshake, as with a man in
 * the middle. The answerer must abort that handshake on the certificate
 * and tear down the SRTP session, instead of going on with the keys of the
 * earlier association.
 */
static int scenario_dtls_reoffer_fprint(pj_pool_t *pool,
                                        pjmedia_endpt *endpt)
{
    dtls_peer a, b;
    pjmedia_sdp_session *offer;
    pjmedia_sdp_attr *fp;
    pj_status_t status;
    int rc = 0;

    pj_bzero(&a, sizeof(a));
    pj_bzero(&b, sizeof(b));

    status = dtls_peer_create(endpt, "dtlsA", &a);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create(endpt, "dtlsB", &b);
    CHECK(status == PJ_SUCCESS, "create DTLS-SRTP transports");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Verified call: A offers, B answers as the DTLS client */
    status = pjmedia_transport_media_create(a.tp, pool, 0, NULL, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &a);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(a.tp, pool, a.sdp, NULL, 0);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_create(b.tp, pool, 0, a.sdp, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &b);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(b.tp, pool, b.sdp, a.sdp, 0);
    if (status == PJ_SUCCESS) {
        dtls_poll(endpt, &b, 10000);
        status = pjmedia_transport_media_start(b.tp, pool, b.sdp, a.sdp, 0);
    }
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_start(a.tp, pool, a.sdp, b.sdp, 0);
    CHECK(status == PJ_SUCCESS && b.nego_status == PJ_SUCCESS &&
          dtls_srtp_active(&b), "verified call with SRTP started");
    if (status != PJ_SUCCESS || !dtls_srtp_active(&b))
        goto on_return;

    /* A restarts its media and re-offers. The offer B receives carries a
     * fingerprint that A's certificate does not match.
     */
    a.nego_status = b.nego_status = PJ_EPENDING;
    status = pjmedia_transport_media_stop(a.tp);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_create(a.tp, pool, 0, NULL, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &a);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(a.tp, pool, a.sdp, NULL, 0);
    CHECK(status == PJ_SUCCESS, "create re-offer");
    if (status != PJ_SUCCESS)
        goto on_return;

    offer = pjmedia_sdp_session_clone(pool, a.sdp);
    fp = pjmedia_sdp_media_find_attr2(offer->media[0], "fingerprint", NULL);
    CHECK(fp && fp->value.slen, "re-offer has a=fingerprint");
    if (!fp || !fp->value.slen)
        goto on_return;
    fp->value.ptr[fp->value.slen-1] =
        (char)(fp->value.ptr[fp->value.slen-1] == '0' ? '1' : '0');

    /* B answers on its running transport and starts a new handshake */
    status = dtls_peer_create_sdp(pool, &b);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(b.tp, pool, b.sdp, offer, 0);
    CHECK(status == PJ_SUCCESS, "answer re-offer");
    if (status != PJ_SUCCESS)
        goto on_return;

    dtls_poll(endpt, &b, 10000);

    CHECK(b.nego_status == PJMEDIA_SRTP_DTLS_EFPNOTMATCH,
          "DTLS nego reports the fingerprint mismatch");
    CHECK(!dtls_srtp_active(&b), "SRTP of the earlier association stopped");

    dtls_poll(endpt, NULL, 500);
    CHECK(a.nego_status != PJ_SUCCESS,
          "handshake aborted on the mismatching certificate");

    status = pjmedia_transport_media_start(b.tp, pool, b.sdp, offer, 0);
    CHECK(status != PJ_SUCCESS,
          "media_start() fails after the fingerprint mismatch");
    CHECK(!dtls_srtp_active(&b), "SRTP not restarted");

on_return:
    if (b.tp)
        pjmedia_transport_close(b.tp);
    if (a.tp)
        pjmedia_transport_close(a.tp);
    return rc;
}
#endif

/* B, as the DTLS server, rejects the certificate of A. When A retries with
 * a new ClientHello, B must not run the handshake again, as the rejection
 * stays final until the next offer/answer, so it is reported only once.
 */
static int scenario_dtls_retry_after_reject(pj_pool_t *pool,
                                            pjmedia_endpt *endpt)
{
    dtls_peer a, b;
    pjmedia_srtp_dtls_nego_param pa, pb;
    pjmedia_transport_info info;
    char fp[128], bad_fp[128];
    pj_size_t fp_len = sizeof(fp);
    unsigned i;
    pj_status_t status;
    int rc = 0;

    pj_bzero(&a, sizeof(a));
    pj_bzero(&b, sizeof(b));

    status = dtls_peer_create(endpt, "dtlsA", &a);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create(endpt, "dtlsB", &b);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_srtp_dtls_get_fingerprint(a.tp, "SHA-256",
                                                             fp, &fp_len);
    CHECK(status == PJ_SUCCESS, "create DTLS-SRTP transports");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Both use the same certificate, so B gets a tampered fingerprint */
    pj_memcpy(bad_fp, fp, fp_len);
    bad_fp[fp_len-1] = (char)(bad_fp[fp_len-1] == '0' ? '1' : '0');

    pj_bzero(&pa, sizeof(pa));
    pj_bzero(&pb, sizeof(pb));

    pjmedia_transport_info_init(&info);
    pjmedia_transport_get_info(a.tp, &info);
    pj_sockaddr_cp(&pb.rem_addr, &info.sock_info.rtp_addr_name);
    pj_sockaddr_cp(&pb.rem_rtcp, &info.sock_info.rtp_addr_name);
    pj_strset(&pb.rem_fingerprint, bad_fp, fp_len);
    pb.is_role_active = PJ_FALSE;

    pjmedia_transport_info_init(&info);
    pjmedia_transport_get_info(b.tp, &info);
    pj_sockaddr_cp(&pa.rem_addr, &info.sock_info.rtp_addr_name);
    pj_sockaddr_cp(&pa.rem_rtcp, &info.sock_info.rtp_addr_name);
    pj_strset(&pa.rem_fingerprint, fp, fp_len);
    pa.is_role_active = PJ_TRUE;

    /* Start the member transports directly, as there is no offer/answer */
    status = pjmedia_transport_media_start(
                    pjmedia_transport_srtp_get_member(a.tp), pool,
                    NULL, NULL, 0);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_media_start(
                    pjmedia_transport_srtp_get_member(b.tp), pool,
                    NULL, NULL, 0);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_srtp_dtls_start_nego(b.tp, &pb);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_srtp_dtls_start_nego(a.tp, &pa);
    CHECK(status == PJ_SUCCESS, "start DTLS nego");
    if (status != PJ_SUCCESS)
        goto on_return;

    dtls_poll(endpt, &b, 10000);
    CHECK(b.nego_status == PJMEDIA_SRTP_DTLS_EFPNOTMATCH,
          "DTLS nego reports the fingerprint mismatch");

    /* A gets the alert and retries */
    for (i = 0; i < 2; ++i) {
        dtls_poll(endpt, NULL, 1000);
        status = pjmedia_transport_srtp_dtls_start_nego(a.tp, &pa);
        CHECK(status == PJ_SUCCESS, "restart DTLS nego");
    }
    dtls_poll(endpt, NULL, 1000);

    CHECK(b.nego_cnt == 1, "rejection not repeated on a retry");
    CHECK(!dtls_srtp_active(&b), "SRTP not started");

on_return:
    if (b.tp)
        pjmedia_transport_close(b.tp);
    if (a.tp)
        pjmedia_transport_close(a.tp);
    return rc;
}

#if defined(PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR) && \
    PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR==1
/* With the ClientHello address check, a DTLS packet from an address other
 * than the remote address in the SDP must be ignored, without taking over
 * the remote address, so the handshake with the peer still completes.
 */
static int scenario_dtls_hello_addr(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    dtls_peer a, b;
    pjmedia_transport_info info;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_uint8_t pkt[64];
    pj_ssize_t len;
    pj_status_t status;
    int rc = 0;

    pj_bzero(&a, sizeof(a));
    pj_bzero(&b, sizeof(b));

    status = dtls_peer_create(endpt, "dtlsA", &a);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create(endpt, "dtlsB", &b);
    CHECK(status == PJ_SUCCESS, "create DTLS-SRTP transports");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* A offers (a=setup:actpass), so it will be the DTLS server */
    status = pjmedia_transport_media_create(a.tp, pool, 0, NULL, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &a);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(a.tp, pool, a.sdp, NULL, 0);
    CHECK(status == PJ_SUCCESS, "create offer");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* A stranger's DTLS handshake record reaches A first */
    pjmedia_transport_info_init(&info);
    pjmedia_transport_get_info(a.tp, &info);
    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock);
    if (status == PJ_SUCCESS) {
        pj_bzero(pkt, sizeof(pkt));
        pkt[0] = 22;
        pkt[1] = 0xFE;
        pkt[2] = 0xFD;
        len = sizeof(pkt);
        status = pj_sock_sendto(sock, pkt, &len, 0,
                                &info.sock_info.rtp_addr_name,
                                pj_sockaddr_get_len(
                                    &info.sock_info.rtp_addr_name));
    }
    CHECK(status == PJ_SUCCESS, "send stranger packet");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* B answers (a=setup:active) and sends its ClientHello */
    status = pjmedia_transport_media_create(b.tp, pool, 0, a.sdp, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &b);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(b.tp, pool, b.sdp, a.sdp, 0);
    CHECK(status == PJ_SUCCESS, "create answer");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* A processes the answer before any packet */
    status = pjmedia_transport_media_start(a.tp, pool, a.sdp, b.sdp, 0);
    CHECK(status == PJ_SUCCESS, "offerer media_start()");

    dtls_poll(endpt, &a, 10000);
    dtls_poll(endpt, &b, 2000);
    CHECK(a.nego_status == PJ_SUCCESS && b.nego_status == PJ_SUCCESS,
          "handshake with the SDP peer completes");
    CHECK(dtls_srtp_active(&a), "offerer SRTP started");

on_return:
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    if (b.tp)
        pjmedia_transport_close(b.tp);
    if (a.tp)
        pjmedia_transport_close(a.tp);
    return rc;
}

/* With the ClientHello address check, a ClientHello that arrives before
 * the offerer has the answer is ignored. The handshake must then complete
 * on its first retransmission after the answer, with the replies sent to
 * the remote address in the answer.
 */
static int scenario_dtls_late_answer(pj_pool_t *pool, pjmedia_endpt *endpt)
{
    dtls_peer a, b;
    pj_timestamp t0, t1;
    pj_status_t status;
    int rc = 0;

    pj_bzero(&a, sizeof(a));
    pj_bzero(&b, sizeof(b));

    status = dtls_peer_create(endpt, "dtlsA", &a);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create(endpt, "dtlsB", &b);
    CHECK(status == PJ_SUCCESS, "create DTLS-SRTP transports");
    if (status != PJ_SUCCESS)
        goto on_return;

    status = pjmedia_transport_media_create(a.tp, pool, 0, NULL, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &a);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(a.tp, pool, a.sdp, NULL, 0);
    CHECK(status == PJ_SUCCESS, "create offer");
    if (status != PJ_SUCCESS)
        goto on_return;

    status = pjmedia_transport_media_create(b.tp, pool, 0, a.sdp, 0);
    if (status == PJ_SUCCESS)
        status = dtls_peer_create_sdp(pool, &b);
    if (status == PJ_SUCCESS)
        status = pjmedia_transport_encode_sdp(b.tp, pool, b.sdp, a.sdp, 0);
    CHECK(status == PJ_SUCCESS, "create answer");
    if (status != PJ_SUCCESS)
        goto on_return;

    /* A gets B's ClientHello before the answer */
    dtls_poll(endpt, NULL, 300);
    CHECK(a.nego_status == PJ_EPENDING, "no handshake before the answer");

    pj_get_timestamp(&t0);
    status = pjmedia_transport_media_start(a.tp, pool, a.sdp, b.sdp, 0);
    CHECK(status == PJ_SUCCESS, "offerer media_start()");

    dtls_poll(endpt, &a, 10000);
    dtls_poll(endpt, &b, 2000);
    pj_get_timestamp(&t1);
    CHECK(a.nego_status == PJ_SUCCESS && b.nego_status == PJ_SUCCESS,
          "handshake completes after the answer");

    /* B retransmits after 1 s, then 2 s later */
    CHECK(pj_elapsed_msec(&t0, &t1) < 2500,
          "handshake completes on the first retransmission");

on_return:
    if (b.tp)
        pjmedia_transport_close(b.tp);
    if (a.tp)
        pjmedia_transport_close(a.tp);
    return rc;
}
#endif

#endif  /* PJMEDIA_SRTP_HAS_DTLS */


int transport_srtp_test(void)
{
    pjmedia_endpt *endpt = NULL;
    pj_pool_t *pool;
    pj_status_t status;
    int rc = 0;

    status = pjmedia_endpt_create2(mem, NULL, 0, &endpt);
    if (status != PJ_SUCCESS) {
        app_perror(status, "Cannot create media endpoint");
        return 1;
    }

    pool = pj_pool_create(mem, THIS_FILE, 4000, 4000, NULL);
    if (!pool) {
        pjmedia_endpt_destroy2(endpt);
        return 1;
    }

    rc |= scenario_retry_recovery(pool, endpt);
    rc |= scenario_replay_rx_reset(pool, endpt);
    rc |= scenario_restart_lower_seq(pool, endpt);
    rc |= scenario_replay_other_src(pool, endpt);
    rc |= scenario_new_ssrc(pool, endpt);
    rc |= scenario_winner_writeback(pool, endpt);
    rc |= scenario_other_ssrc_first(pool, endpt);
    rc |= scenario_retry_keeps_setting(pool, endpt);
#if defined(PJMEDIA_SRTP_HAS_SDES) && (PJMEDIA_SRTP_HAS_SDES != 0)
    rc |= scenario_sdes_answer_key(pool, endpt, PJ_TRUE);
    rc |= scenario_sdes_answer_key(pool, endpt, PJ_FALSE);
    rc |= scenario_sdes_attr_full(pool, endpt, 1);
    rc |= scenario_sdes_attr_full(pool, endpt, 0);
#endif
#if defined(PJMEDIA_SRTP_HAS_DTLS) && (PJMEDIA_SRTP_HAS_DTLS != 0) && \
    (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL)
#if !defined(PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR) || \
    PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR==0
    /* These complete the handshake before the offerer has the answer,
     * which the ClientHello address check does not allow.
     */
    rc |= scenario_dtls_fprint(pool, endpt, DTLS_FPRINT_VALID);
    rc |= scenario_dtls_fprint(pool, endpt, DTLS_FPRINT_TAMPERED);
    rc |= scenario_dtls_reoffer_fprint(pool, endpt);
#endif
    rc |= scenario_dtls_fprint(pool, endpt, DTLS_FPRINT_EMPTY);
    rc |= scenario_dtls_retry_after_reject(pool, endpt);
#if defined(PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR) && \
    PJMEDIA_SRTP_DTLS_CHECK_HELLO_ADDR==1
    rc |= scenario_dtls_hello_addr(pool, endpt);
    rc |= scenario_dtls_late_answer(pool, endpt);
#endif
#endif

    pj_pool_release(pool);
    pjmedia_endpt_destroy2(endpt);

    return rc;
}


#else


int transport_srtp_test(void)
{
    return 0;
}


#endif
