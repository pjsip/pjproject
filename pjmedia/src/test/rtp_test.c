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
#include <pjmedia/errno.h>
#include <pjmedia/rtp.h>
#include <pjmedia/rtcp.h>
#include <pjmedia/rtcp_fb.h>
#include <pj/limits.h>

#define THIS_FILE   "rtp_test.c"

static void ssrc_switch_rx(pjmedia_rtp_session *ses, pj_uint32_t ssrc,
                           pj_uint16_t seq, pjmedia_rtp_status *st)
{
    pjmedia_rtp_hdr hdr;

    pj_bzero(&hdr, sizeof(hdr));
    hdr.v = 2;
    hdr.pt = 0;
    hdr.seq = pj_htons(seq);
    hdr.ts = pj_htonl(seq * 160);
    hdr.ssrc = pj_htonl(ssrc);
    pjmedia_rtp_session_update2(ses, &hdr, st, PJ_TRUE);
}

/*
 * The peer switches SSRC A->B->A with a big sequence jump each time. The
 * first packet of each new SSRC must report badssrc and the session must
 * follow the new SSRC.
 */
static int rtp_ssrc_switch_test(void)
{
    enum { SSRC_A = 0x1111, SSRC_B = 0x2222 };
    pjmedia_rtp_session ses;
    pjmedia_rtp_status st;
    pj_uint16_t seq;

    PJ_LOG(3, (THIS_FILE, "  RTP SSRC switch test"));

    pjmedia_rtp_session_init(&ses, 0, 0x12345678);

    for (seq = 1000; seq < 1010; ++seq) {
        ssrc_switch_rx(&ses, SSRC_A, seq, &st);
        if (st.status.flag.badssrc || st.status.flag.bad)
            return -100;
    }

    ssrc_switch_rx(&ses, SSRC_B, 40000, &st);
    if (!st.status.flag.badssrc || ses.peer_ssrc != SSRC_B)
        return -110;
    ssrc_switch_rx(&ses, SSRC_B, 40001, &st);
    if (st.status.flag.badssrc)
        return -120;

    ssrc_switch_rx(&ses, SSRC_A, 1010, &st);
    if (!st.status.flag.badssrc || ses.peer_ssrc != SSRC_A)
        return -130;
    ssrc_switch_rx(&ses, SSRC_A, 1011, &st);
    if (st.status.flag.badssrc)
        return -140;

    return 0;
}

/*
 * An RTCP feedback message whose FCI list is empty must be rejected, so the
 * caller is never handed an entry that was not parsed. A message carrying
 * one entry must still be accepted.
 */
static int rtcp_fb_parse_test(void)
{
    /* V=2, FMT=1, PT=205 (RTPFB), length=2: 12 bytes, no FCI entry */
    const pj_uint8_t nack0[] = { 0x81, 0xCD, 0x00, 0x02,
                                 0x11, 0x22, 0x33, 0x44,
                                 0x55, 0x66, 0x77, 0x88 };
    /* The same, length=3 and one FCI entry: pid=0x1234, blp=0x5678 */
    const pj_uint8_t nack1[] = { 0x81, 0xCD, 0x00, 0x03,
                                 0x11, 0x22, 0x33, 0x44,
                                 0x55, 0x66, 0x77, 0x88,
                                 0x12, 0x34, 0x56, 0x78 };
    /* V=2, FMT=2, PT=206 (PSFB), length=2: 12 bytes, no FCI entry */
    const pj_uint8_t sli0[]  = { 0x82, 0xCE, 0x00, 0x02,
                                 0x11, 0x22, 0x33, 0x44,
                                 0x55, 0x66, 0x77, 0x88 };
    pjmedia_rtcp_fb_nack nack[2];
    pjmedia_rtcp_fb_sli sli[2];
    unsigned cnt;

    PJ_LOG(3, (THIS_FILE, "  RTCP-FB empty FCI list test"));

    cnt = PJ_ARRAY_SIZE(nack);
    if (pjmedia_rtcp_fb_parse_nack(nack0, sizeof(nack0), &cnt, nack) ==
        PJ_SUCCESS)
    {
        return -200;
    }

    cnt = PJ_ARRAY_SIZE(sli);
    if (pjmedia_rtcp_fb_parse_sli(sli0, sizeof(sli0), &cnt, sli) ==
        PJ_SUCCESS)
    {
        return -210;
    }

    cnt = PJ_ARRAY_SIZE(nack);
    if (pjmedia_rtcp_fb_parse_nack(nack1, sizeof(nack1), &cnt, nack) !=
        PJ_SUCCESS)
    {
        return -220;
    }
    if (cnt != 1 || nack[0].pid != 0x1234 || nack[0].blp != 0x5678)
        return -230;

    return 0;
}

/*
 * The cumulative number of packets lost in a receiver report is a 24-bit
 * field the peer fills in, and the loss period is derived from it by
 * multiplying it with the packet size and 1000. Check that the product does
 * not wrap: at 8 kHz with 160 sample packets a reported loss of 26844
 * packets is 536.88 seconds, and the largest loss the field can carry
 * saturates rather than folding back round.
 */
static int rtcp_rr_loss_period_test(void)
{
    /* V=2, P=0, RC=1, PT=201 (RR), length=7, i.e. 32 bytes. Bytes 13 to 15
     * carry the cumulative loss. LSR and DLSR are left zero so that no round
     * trip time is calculated.
     */
    pj_uint8_t rr[32] = { 0x81, 0xC9, 0x00, 0x07,
                          0x11, 0x22, 0x33, 0x44,
                          0x55, 0x66, 0x77, 0x88,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00 };
    struct loss_test {
        unsigned    loss;
        int         period;
    } test[] = {
        { 1000,         20000000 },     /* 1000 packets of 20 msec      */
        { 26844,       536880000 },     /* wraps 32 bit: was 9000       */
        { 0x7FFFFF,  PJ_MAXINT32 }      /* 167772 sec, saturated        */
    };
    unsigned i;

    PJ_LOG(3, (THIS_FILE, "  RTCP RR loss period test"));

    for (i = 0; i < PJ_ARRAY_SIZE(test); ++i) {
        pjmedia_rtcp_session ses;
        pjmedia_rtcp_session_setting cfg;

        pjmedia_rtcp_session_setting_default(&cfg);
        cfg.name = (char*)"rtcp-rr";
        cfg.clock_rate = 8000;
        cfg.samples_per_frame = 160;
        cfg.ssrc = 0x55667788;
        pjmedia_rtcp_init2(&ses, &cfg);

        rr[13] = (pj_uint8_t)(test[i].loss >> 16);
        rr[14] = (pj_uint8_t)(test[i].loss >> 8);
        rr[15] = (pj_uint8_t)(test[i].loss);

        pjmedia_rtcp_rx_rtcp(&ses, rr, sizeof(rr));

        if (ses.stat.tx.loss != test[i].loss ||
            ses.stat.tx.loss_period.last != test[i].period)
        {
            PJ_LOG(3, (THIS_FILE, "    error: loss of %u reported as %d usec,"
                       " expecting %d", test[i].loss,
                       ses.stat.tx.loss_period.last, test[i].period));
            pjmedia_rtcp_fini(&ses);
            return -240;
        }

        pjmedia_rtcp_fini(&ses);
    }

    return 0;
}


/*
 * The receive side derives the loss period from a sequence gap, which can
 * be up to 3000 packets. At 48 kHz with 1920 sample packets, a gap of 2499
 * lost packets is 99.96 seconds and must not wrap in 32 bit.
 */
static int rtcp_rx_loss_period_test(void)
{
    pjmedia_rtcp_session ses;
    pjmedia_rtcp_session_setting cfg;
    const int expected = 99960000;

    PJ_LOG(3, (THIS_FILE, "  RTCP RX loss period test"));

    pjmedia_rtcp_session_setting_default(&cfg);
    cfg.name = (char*)"rtcp-rx";
    cfg.clock_rate = 48000;
    cfg.samples_per_frame = 1920;
    cfg.ssrc = 0x55667788;
    pjmedia_rtcp_init2(&ses, &cfg);

    /* Two packets of probation, one good packet, then a gap */
    pjmedia_rtcp_rx_rtp(&ses, 100, 0, 160);
    pjmedia_rtcp_rx_rtp(&ses, 101, 1920, 160);
    pjmedia_rtcp_rx_rtp(&ses, 102, 3840, 160);
    pjmedia_rtcp_rx_rtp(&ses, 102 + 2500, 3840 + 2500 * 1920, 160);

    if (ses.stat.rx.loss != 2499 ||
        ses.stat.rx.loss_period.last != expected)
    {
        PJ_LOG(3, (THIS_FILE, "    error: loss of %u reported as %d usec,"
                   " expecting %d", ses.stat.rx.loss,
                   ses.stat.rx.loss_period.last, expected));
        pjmedia_rtcp_fini(&ses);
        return -250;
    }

    pjmedia_rtcp_fini(&ses);
    return 0;
}


/*
 * The jitter is converted from samples to usec. The peer fills the 32-bit
 * jitter field of a receiver report, and the RTP timestamps the receive
 * side jitter is computed from, so neither product may wrap.
 */
static int rtcp_jitter_test(void)
{
    pj_uint8_t rr[32] = { 0x81, 0xC9, 0x00, 0x07,
                          0x11, 0x22, 0x33, 0x44,
                          0x55, 0x66, 0x77, 0x88,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00,
                          0x00, 0x00, 0x00, 0x00 };
    struct jitter_test {
        pj_uint32_t jitter;
        int         usec;
    } test[] = {
        { 4000,              500000 },  /* 0.5 sec                      */
        { 5000000,        625000000 },  /* 625 sec, wrapped to 88 sec   */
        { 0xFFFFFFFF,   PJ_MAXINT32 }   /* saturated                    */
    };
    pjmedia_rtcp_session ses;
    pjmedia_rtcp_session_setting cfg;
    unsigned i, ts;

    PJ_LOG(3, (THIS_FILE, "  RTCP jitter test"));

    pjmedia_rtcp_session_setting_default(&cfg);
    cfg.name = (char*)"rtcp-jitter";
    cfg.clock_rate = 8000;
    cfg.samples_per_frame = 160;
    cfg.ssrc = 0x55667788;

    for (i = 0; i < PJ_ARRAY_SIZE(test); ++i) {
        pjmedia_rtcp_init2(&ses, &cfg);

        rr[20] = (pj_uint8_t)(test[i].jitter >> 24);
        rr[21] = (pj_uint8_t)(test[i].jitter >> 16);
        rr[22] = (pj_uint8_t)(test[i].jitter >> 8);
        rr[23] = (pj_uint8_t)(test[i].jitter);

        pjmedia_rtcp_rx_rtcp(&ses, rr, sizeof(rr));

        if (ses.stat.tx.jitter.last != test[i].usec) {
            PJ_LOG(3, (THIS_FILE, "    error: RR jitter of %u reported as"
                       " %d usec, expecting %d", test[i].jitter,
                       ses.stat.tx.jitter.last, test[i].usec));
            pjmedia_rtcp_fini(&ses);
            return -260;
        }
        pjmedia_rtcp_fini(&ses);
    }

    /* Receive side: past the ignored packets, a timestamp jump of 10^9
     * samples puts the jitter estimate at about 62.5 million samples
     * (7812 sec), which saturates.
     */
    pjmedia_rtcp_init2(&ses, &cfg);
    for (i = 0, ts = 0; i <= PJMEDIA_RTCP_IGNORE_FIRST_PACKETS + 2;
         ++i, ts += 160)
    {
        pjmedia_rtcp_rx_rtp(&ses, 100 + i, ts, 160);
    }
    pjmedia_rtcp_rx_rtp(&ses, 100 + i, ts + 1000000000, 160);

    if (ses.stat.rx.jitter.last != PJ_MAXINT32) {
        PJ_LOG(3, (THIS_FILE, "    error: rx jitter reported as %d usec,"
                   " expecting %d", ses.stat.rx.jitter.last, PJ_MAXINT32));
        pjmedia_rtcp_fini(&ses);
        return -270;
    }
    pjmedia_rtcp_fini(&ses);

    return 0;
}


/*
 * A packet shorter than the RTP header must be rejected before any of it
 * is read. Each packet is placed at the end of the array, so a read past
 * it is out of bounds, and its bytes don't carry a valid RTP version.
 */
int rtp_test(void)
{
    pjmedia_rtp_session ses;
    const pjmedia_rtp_hdr *hdr;
    pjmedia_rtp_dec_hdr dec_hdr;
    const void *rtphdr, *payload;
    unsigned payloadlen;
    pj_uint8_t pkt[sizeof(pjmedia_rtp_hdr)];
    int hdrlen, len, rc;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  RTP decode short packet test"));

    pjmedia_rtp_session_init(&ses, 4, 0x12345678);
    hdrlen = 0;
    status = pjmedia_rtp_encode_rtp(&ses, 4, 0, 160, 160, &rtphdr, &hdrlen);
    if (status != PJ_SUCCESS || hdrlen != (int)sizeof(pkt))
        return -10;

    /* A packet with only the header is valid */
    pj_memcpy(pkt, rtphdr, hdrlen);
    status = pjmedia_rtp_decode_rtp2(&ses, pkt, hdrlen, &hdr, &dec_hdr,
                                     &payload, &payloadlen);
    if (status != PJ_SUCCESS || payloadlen != 0)
        return -20;

    pj_bzero(pkt, sizeof(pkt));
    for (len = 0; len < hdrlen; ++len) {
        status = pjmedia_rtp_decode_rtp2(&ses, pkt + sizeof(pkt) - len, len,
                                         &hdr, &dec_hdr, &payload,
                                         &payloadlen);
        if (status != PJMEDIA_RTP_EINLEN) {
            PJ_LOG(3, (THIS_FILE, "    error: %d-byte packet: status %d",
                       len, status));
            return -30;
        }
    }

    rc = rtp_ssrc_switch_test();
    if (rc != 0)
        return rc;

    rc = rtcp_fb_parse_test();
    if (rc != 0)
        return rc;

    rc = rtcp_rr_loss_period_test();
    if (rc != 0)
        return rc;

    rc = rtcp_rx_loss_period_test();
    if (rc != 0)
        return rc;

    return rtcp_jitter_test();
}
