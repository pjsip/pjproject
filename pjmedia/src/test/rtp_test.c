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
    int hdrlen, len;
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

    return rtp_ssrc_switch_test();
}
