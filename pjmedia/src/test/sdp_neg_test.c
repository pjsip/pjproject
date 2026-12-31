/* 
 * Copyright (C) 2008-2026 Teluu Inc. (http://www.teluu.com)
 * Copyright (C) 2003-2008 Benny Prijono <benny@prijono.org>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms oa the GNU General Public License as published by
 * the Free Software Foundation; either version 2 oa the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty oa
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy oa the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA 
 */
#include <pjmedia/sdp.h>
#include <pjmedia/sdp_neg.h>
#include <pjmedia-codec/amr_sdp_match.h>
#include "test.h"


#define THIS_FILE   "sdp_neg_test.c"
#define START_TEST  0

enum session_type
{
    REMOTE_OFFER,
    LOCAL_OFFER,
};

struct offer_answer
{                       
    enum session_type type;            /*  LOCAL_OFFER:        REMOTE_OFFER:   */
    pj_bool_t answer_multiple_codecs;  /* answer with multiple codecs?         */
    char *sdp1;                        /* local offer          remote offer    */
    char *sdp2;                        /* remote answer        initial local   */
    char *sdp3;                        /* local active media   local answer    */
};

static struct test
{
    const char          *title;
    unsigned             offer_answer_count;
    struct offer_answer  offer_answer[4];
} test[] = 
{
    /* test 0: */
    {
        /*********************************************************************
         * RFC 3264 examples, section 10.1 (Alice's view)
         *
         * Difference from the example:
         *  - Bob's port number of the third media stream in the first answer
         *    is changed (make it different than Alice's)
         *  - in the second offer/answer exchange, Alice can't accept the
         *    additional line since she didn't specify the capability
         *    in the initial negotiator creation.
         */

        "RFC 3264 example 10.1 (Alice's view)",
        2,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 51372 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Received Bob's answer: */
            "v=0\r\n"
            "o=bob 2890844730 2890844730 IN IP4 host.example.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49920 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "m=video 53002 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Alice's SDP now: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"      /* <-- this is not necessary (port 0) */
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
          },
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Bob wants to change his local SDP 
             * (change local port for the first stream and add new stream)
             * Received SDP from Bob:
             */
            "v=0\r\n"
            "o=bob 2890844730 2890844731 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 65422 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "m=video 53002 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
            "m=audio 51434 RTP/AVP 110\r\n"
            "a=rtpmap:110 telephone-events/8000\r\n"
            "a=recvonly\r\n",
            NULL,
            /* Alice's SDP now */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.anywhere.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"      /* <-- this is not necessary (port 0) */
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
            "m=audio 0 RTP/AVP 110\r\n"
            /* <-- the following attributes are not necessary (port 0) */
            //"a=rtpmap:110 telephone-events/8000\r\n"
            //"a=sendonly\r\n"
          }
        }
    },

    /* test 1: */
    {
        /*********************************************************************
         * RFC 3264 examples, section 10.1. (Bob's view)
         *
         * Difference:
         *  - the SDP version in Bob's capability is changed to ver-1.
         */

        "RFC 3264 example 10.1 (Bob's view)",
        2,
        {
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Remote offer from Alice: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 51372 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Bob's capability: */
            "v=0\r\n"
            "o=bob 2890844730 2890844729 IN IP4 host.example.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49920 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* This's how Bob's answer should look like: */
            "v=0\r\n"
            "o=bob 2890844730 2890844730 IN IP4 host.example.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49920 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
          },
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Bob wants to change his local SDP 
             * (change local port for the first stream and add new stream)
             */
            "v=0\r\n"
            "o=bob 2890844730 2890844731 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 65422 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
            "m=audio 51434 RTP/AVP 110\r\n"
            "a=rtpmap:110 telephone-events/8000\r\n"
            "a=recvonly\r\n",
            /* Got answer from Alice */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
            "m=audio 53122 RTP/AVP 110\r\n"
            "a=rtpmap:110 telephone-events/8000\r\n"
            "a=sendonly\r\n",
            /* This is how Bob's SDP should look like after negotiation */
            "v=0\r\n"
            "o=bob 2890844730 2890844731 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 65422 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "m=video 53000 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
            "m=audio 51434 RTP/AVP 110\r\n"
            "a=rtpmap:110 telephone-events/8000\r\n"
            "a=recvonly\r\n"
          }
        }
    },

    /* test 2: */
    {
        /*********************************************************************
         * RFC 3264 examples, section 10.2.
         * This is from Alice's point of view.
         */

        "RFC 3264 example 10.2 (Alice's view)",
        2,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* The initial offer from Alice to Bob indicates a single audio 
             * stream with the three audio codecs that are available in the 
             * DSP. The stream is marked as inactive, 
             */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 62986 RTP/AVP 0 4 18\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=rtpmap:18 G729/8000\r\n"
            "a=inactive\r\n",
            /* Bob can support dynamic switching between PCMU and G.723. So, 
             * he sends the following answer:
             */
            "v=0\r\n"
            "o=bob 2890844730 2890844731 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 54344 RTP/AVP 0 4\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=inactive\r\n",
            /* This is how Alice's media should look like after negotiation */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 62986 RTP/AVP 0 4\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=inactive\r\n",
          },
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends an updated offer with a sendrecv stream: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 62986 RTP/AVP 4\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=sendrecv\r\n",
            /* Bob accepts the single codec: */
            "v=0\r\n"
            "o=bob 2890844730 2890844732 IN IP4 host.example.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 54344 RTP/AVP 4\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=sendrecv\r\n",
            /* This is how Alice's media should look like after negotiation */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 62986 RTP/AVP 4\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=sendrecv\r\n"
          }
        }
    },

#if 0
    // this test is commented, this causes error: 
    // No suitable codec for remote offer (PJMEDIA_SDPNEG_NOANSCODEC),
    // since currently the negotiator always answer with one codec, 
    // PCMU in this case, while PCMU is not included in the second offer.

    /* test 3: */
    {
        /*********************************************************************
         * RFC 3264 examples, section 10.2.
         * This is from Bob's point of view.
         *
         * Difference:
         *  - The SDP version number in Bob's initial capability is ver-1
         */

        "RFC 3264 example 10.2 (Bob's view)",
        2,
        {
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Bob received offer from Alice:
             */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 62986 RTP/AVP 0 4 18\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=rtpmap:18 G729/8000\r\n"
            "a=inactive\r\n",
            /* Bob's capability:
             */
            "v=0\r\n"
            "o=bob 2890844730 2890844730 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 54344 RTP/AVP 0 4\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=inactive\r\n",
            /* This is how Bob's media should look like after negotiation */
            "v=0\r\n"
            "o=bob 2890844730 2890844731 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 54344 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=inactive\r\n"
          },
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Received updated Alice's SDP: offer with a sendrecv stream: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.anywhere.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 62986 RTP/AVP 4\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=sendrecv\r\n",
            /* Bob accepts the single codec: */
            NULL,
            /* This is how Bob's media should look like after negotiation */
            "v=0\r\n"
            "o=bob 2890844730 2890844732 IN IP4 host.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 54344 RTP/AVP 4\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=sendrecv\r\n",
          }
        }
    },
#endif

    /* test 4: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.1: Audio and Video 1 (Alice's view)
         *
         * This common scenario shows a video and audio session in which
         * multiple codecs are offered but only one is accepted.  As a result of
         * the exchange shown below, Alice and Bob may send only PCMU audio and
         * MPV video.  Note: Dynamic payload type 97 is used for iLBC codec
         */
        "RFC 4317 section 2.1: Audio and Video 1 (Alice's view)",
        1,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice's local offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 8 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=video 51372 RTP/AVP 31 32\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Received answer from Bob: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49174 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 49170 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* This is how Alice's media should look like now: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 51372 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
          }
        }
    },

    /* test 5: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.1: Audio and Video 1 (Bob's view)
         *
         * This common scenario shows a video and audio session in which
         * multiple codecs are offered but only one is accepted.  As a result of
         * the exchange shown below, Alice and Bob may send only PCMU audio and
         * MPV video.  Note: Dynamic payload type 97 is used for iLBC codec
         *
         * Difference:
         *  - Bob's initial capability version number
         */
        "RFC 4317 section 2.1: Audio and Video 1 (Bob's view)",
        1,
        {
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Received Alice's local offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 8 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=video 51372 RTP/AVP 31 32\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Bob's capability: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49174 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 49170 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* This is how Bob's media should look like now: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=-\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49174 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 49170 RTP/AVP 32\r\n"
            "a=rtpmap:32 MPV/90000\r\n"
          }
        }
    },

    /* test 6: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.2: Audio and Video 2 (Alice's view)
         *
         * Difference:
         *  - Bob's initial capability version number
         */
        "RFC 4317 section 2.2: Audio and Video 2 (Alice's view)",
        2,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 8 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=video 51372 RTP/AVP 31 32\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0 8\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* This is how Alice's media should look like now: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 8\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            // By #1088, the formats won't be negotiated when the media has port 0.
            //"m=video 0 RTP/AVP 31\r\n"
            "m=video 0 RTP/AVP 31 32\r\n"
            //"a=rtpmap:31 H261/90000\r\n"  /* <-- this is not necessary (port 0) */
          },
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends updated offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 51372 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844565 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* This is how Alice's SDP should look like: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 51372 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"  /* <-- this is not necessary (port 0) */
          }
        }
    },

    /* test 7: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.2: Audio and Video 2 (Bob's view)
         *
         * Difference:
         *  - Bob's initial capability version number
         */
        "RFC 4317 section 2.2: Audio and Video 2 (Bob's view)",
        3,
        {
          {
            REMOTE_OFFER,
            PJ_TRUE,
            /* Received offer from alice: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 8 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=video 51372 RTP/AVP 31 32\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Bob's initial capability: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0 8\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* This is how Bob's answer should look like now: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0 8\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
          },
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Received offer from alice: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 8 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=video 51372 RTP/AVP 31 32\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "a=rtpmap:32 MPV/90000\r\n",
            /* Bob's initial capability: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0 8\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:8 PCMA/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* This is how Bob's answer should look like now: */
            "v=0\r\n"
            "o=bob 2808844564 2808844565 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
          },
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Received updated offer from Alice: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 51372 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* Bob's answer: */
            NULL,
            /* This is how Bob's answer should look like: */
            "v=0\r\n"
            "o=bob 2808844564 2808844565 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"  /* <-- this is not necessary (port 0) */
          }
        }
    },

    /* test 8: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.4: Audio and Telephone-Events (Alice's view)
         *
         */

        "RFC 4317 section 2.4: Audio and Telephone-Events (Alice's view)",
        1,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=audio 49172 RTP/AVP 98\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=sendonly\r\n",
            /* Received Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 97\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=audio 49174 RTP/AVP 98\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=recvonly\r\n",
            /* Alice's SDP now: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 97\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=audio 49172 RTP/AVP 98\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=sendonly\r\n"
          }
        }
    },


    /* test 9: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.4: Audio and Telephone-Events (Bob's view)
         *
         * Difference:
         *  - Bob's initial SDP version number
         *  - Bob's capability are added with more formats, and the
         *    stream order is interchanged to test the negotiator.
         */

        "RFC 4317 section 2.4: Audio and Telephone-Events (Bob's view)",
        1,
        {
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Received Alice's offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0 97\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=audio 49172 RTP/AVP 98\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=sendonly\r\n",
            /* Bob's initial capability: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49174 RTP/AVP 4 98\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "m=audio 49172 RTP/AVP 97 8 99\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:99 telephone-event/8000\r\n",
            /* Bob's answer should be: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49172 RTP/AVP 97\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "m=audio 49174 RTP/AVP 98\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=recvonly\r\n"
          }
        }
    },

    /* test 10: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.6: Audio with Telephone-Events (Alice's view)
         *
         */

        "RFC 4317 section 2.6: Audio with Telephone-Events (Alice's view)",
        1,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 51372 RTP/AVP 97 101\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n",
            /* Received bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 49170 RTP/AVP 97 101\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            //"a=rtpmap:0 PCMU/8000\r\n"          /* <-- this is not necessary (port 0) */
            "m=audio 51372 RTP/AVP 97 101\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n"
          }
        }
    },

    /* test 11: */
    {
        /*********************************************************************
         * RFC 4317 Sample 2.6: Audio with Telephone-Events (Bob's view)
         *
         * Difference:
         *  - Bob's SDP version number
         *  - Bob's initial capability are expanded with multiple m lines
         *    and more formats
         */

        "RFC 4317 section 2.6: Audio with Telephone-Events (Bob's view)",
        1,
        {
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Received Alice's offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 51372 RTP/AVP 97 101\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n",
            /* Bob's initial capability also has video: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 4 97 101\r\n"
            "a=rtpmap:4 G723/8000\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n"
            "m=video 1000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* Bob's answer should be: */
            "v=0\r\n"
            "o=bob 2808844564 2808844564 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            //"a=rtpmap:0 PCMU/8000\r\n"      /* <-- this is not necessary (port 0) */
            "m=audio 49170 RTP/AVP 97 101\r\n"
            "a=rtpmap:97 iLBC/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n",
          }
        }
    },

    /* test 12: */
    {
        /*********************************************************************
         * Ticket #527: More lenient SDP negotiator.
         */

        "Ticket #527 scenario #1: Partial answer",
        1,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer audio and video: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 4000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* Receive Bob's answer only audio: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"    /* <-- this is not necessary (port 0) */
            "",
          }
        }
    },

    /* test 13: */
    {
        /*********************************************************************
         * Ticket #527: More lenient SDP negotiator.
         */

        "Ticket #527 scenario #1: Media mismatch in answer",
        1,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer audio and video: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 4000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* Receive Bob's answer two audio: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 49172 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"    /* <-- this is not necessary (port 0) */
            "",
          }
        }
    },

    /* test 14: */
    {
        /*********************************************************************
         * Ticket #527: More lenient SDP negotiator.
         */

        "Ticket #527 scenario #2: Modify offer - partial streams",
        2,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 3100 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 3200 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 4100 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 4200 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 3100 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 3200 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
          },
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice modifies offer with only specify one audio: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 5200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 7000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 5200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            //"a=rtpmap:0 PCMU/8000\r\n"      /* <-- this is not necessary (port 0) */
            "m=video 0 RTP/AVP 31\r\n"
            //"a=rtpmap:31 H261/90000\r\n"    /* <-- this is not necessary (port 0) */
            "",
          }
        }
    },

    /* test 15: */
    {
        /*********************************************************************
         * Ticket #527: More lenient SDP negotiator.
         */

        "Ticket #527 scenario #2: Modify offer - unordered m= lines",
        2,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 3200 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 4200 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 3200 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
          },
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice modifies offer with unordered m= lines: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=video 5000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "m=audio 5200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 7000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 2000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 5200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 5000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
          }
        }
    },

    /* test 16: */
    {
        /*********************************************************************
         * Ticket #527: More lenient SDP negotiator.
         */

        "Ticket #527 scenario #2: Modify offer - partial & unordered streams",
        2,
        {
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice sends offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 3200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 3400 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 4200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 4400 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 3200 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 3400 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
          },
          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice modifies offer by specifying partial and unordered media: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=video 5000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "m=audio 7000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 4400 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 7000 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=audio 0 RTP/AVP 0\r\n"
            //"a=rtpmap:0 PCMU/8000\r\n"      /* <-- this is not necessary (port 0) */
            "m=video 5000 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n"
            "",
          }
        }
    },

    /* test 17: */
    {
        /*********************************************************************
         * Ticket #2088: : Handle multiple telephone-event formats.
         */

        "Ticket #2088: Handle multiple telephone-event formats",
        3,
        {
          {
            REMOTE_OFFER,
            PJ_TRUE,
            /* Bob sends offer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 97 0 98 99\r\n"
            "a=rtpmap:97 Speex/16000\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=rtpmap:99 telephone-event/16000\r\n"
            "",
            /* Alice initial capability: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0 100 96 98\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:100 Speex/16000\r\n"
            "a=rtpmap:96 telephone-event/8000\r\n"
            "a=rtpmap:98 telephone-event/16000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844527 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 97 0 98 99\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:97 Speex/16000\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=rtpmap:99 telephone-event/16000\r\n"
            ""
          },
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Bob sends offer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 97 0 98 99\r\n"
            "a=rtpmap:97 Speex/16000\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=rtpmap:99 telephone-event/16000\r\n"
            "",
            /* Alice initial capability: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0 100 96 98\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:100 Speex/16000\r\n"
            "a=rtpmap:96 telephone-event/8000\r\n"
            "a=rtpmap:98 telephone-event/16000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844528 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 97 99\r\n"
            "a=rtpmap:97 Speex/16000\r\n"
            "a=rtpmap:99 telephone-event/16000\r\n"
            ""
          },

          {
            LOCAL_OFFER,
            PJ_FALSE,
            /* Alice updates offer */
            "v=0\r\n"
            "o=alice 2890844526 2890844528 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 0 97 98 99\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:97 Speex/16000\r\n"
            "a=rtpmap:98 telephone-event/8000\r\n"
            "a=rtpmap:99 telephone-event/16000\r\n"
            "",
            /* Receive Bob's answer: */
            "v=0\r\n"
            "o=bob 2808844564 2808844563 IN IP4 host.biloxi.example.com\r\n"
            "s=bob\r\n"
            "c=IN IP4 host.biloxi.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 3000 RTP/AVP 99 100\r\n"
            "a=rtpmap:99 Speex/16000\r\n"
            "a=rtpmap:100 telephone-event/16000\r\n"
            "",
            /* Alice's local SDP should be: */
            "v=0\r\n"
            "o=alice 2890844526 2890844529 IN IP4 host.atlanta.example.com\r\n"
            "s=alice\r\n"
            "c=IN IP4 host.atlanta.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 97 99\r\n"
            "a=rtpmap:97 Speex/16000\r\n"
            "a=rtpmap:99 telephone-event/16000\r\n"
            "",
          }
        }
    },

    /* test 18: */
    {
        /*********************************************************************
         * AMR/AMR-WB offer with QoS preconditions: answerer only supports
         * AMR/8000 (octet-align=0) and telephone-event/8000.
         */

        "AMR/AMR-WB offer, answerer picks AMR/8000 + telephone-event",
        1,
        {
          {
            REMOTE_OFFER,
            PJ_TRUE,
            /* Remote offer: */
            "v=0\r\n"
            "o=- 3832217418 3832217418 IN IP4 10.162.173.4\r\n"
            "s=SS VOIP\r\n"
            "c=IN IP4 10.186.98.37\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 116 107 118 9 111 110\r\n"
            "b=AS:41\r\n"
            "b=RS:512\r\n"
            "b=RR:1537\r\n"
            "a=rtpmap:116 AMR-WB/16000\r\n"
            "a=fmtp:116 mode-change-capability=2;max-red=220\r\n"
            "a=rtpmap:107 AMR-WB/16000\r\n"
            "a=fmtp:107 octet-align=1;mode-change-capability=2;max-red=220\r\n"
            "a=rtpmap:118 AMR/8000\r\n"
            "a=fmtp:118 octet-align=0;mode-change-capability=2;max-red=220\r\n"
            /* For the following to work, pjmedia_codec_amr_match_sdp() must be registered first.
               "a=rtpmap:96 AMR/8000\r\n"
               "a=fmtp:96 octet-align=1;mode-change-capability=2;max-red=220\r\n"
            */
            "a=rtpmap:9 G722/8000\r\n"
            "a=rtpmap:111 telephone-event/16000\r\n"
            "a=fmtp:111 0-15\r\n"
            "a=rtpmap:110 telephone-event/8000\r\n"
            "a=fmtp:110 0-15\r\n"
            "a=curr:qos local none\r\n"
            "a=curr:qos remote none\r\n"
            "a=des:qos mandatory local sendrecv\r\n"
            "a=des:qos optional remote sendrecv\r\n"
            "a=rtcp:4001 IN IP4 10.186.98.37\r\n"
            "a=sendrecv\r\n"
            "a=ptime:20\r\n"
            "a=maxptime:240\r\n",
            /* Answerer initial capability: */
            "v=0\r\n"
            "o=- 3832217418 3832217419 IN IP4 10.162.173.125\r\n"
            "s=-\r\n"
            "c=IN IP4 10.186.99.39\r\n"
            "t=0 0\r\n"
            "m=audio 4002 RTP/AVP 118 110\r\n"
            "b=AS:29\r\n"
            "a=rtpmap:118 AMR/8000\r\n"
            "a=fmtp:118 octet-align=0;mode-change-capability=2;max-red=0\r\n"
            "a=rtpmap:110 telephone-event/8000\r\n"
            "a=fmtp:110 0-15\r\n"
            "a=rtcp:4003 IN IP4 10.186.99.39\r\n"
            "a=sendrecv\r\n"
            "a=ptime:20\r\n"
            "a=maxptime:40\r\n",
            /* Answerer's negotiated local SDP should be: */
            "v=0\r\n"
            "o=- 3832217418 3832217420 IN IP4 10.162.173.125\r\n"
            "s=-\r\n"
            "c=IN IP4 10.186.99.39\r\n"
            "t=0 0\r\n"
            "m=audio 4002 RTP/AVP 118 110\r\n"
            "b=AS:29\r\n"
            "a=rtpmap:118 AMR/8000\r\n"
            "a=fmtp:118 octet-align=0;mode-change-capability=2;max-red=0\r\n"
            "a=rtpmap:110 telephone-event/8000\r\n"
            "a=fmtp:110 0-15\r\n"
            "a=rtcp:4003 IN IP4 10.186.99.39\r\n"
            "a=sendrecv\r\n"
            "a=ptime:20\r\n"
            "a=maxptime:40\r\n",
          }
        }
    },

    /* test 19: */
    {
        /*********************************************************************
         * Remote offer with port counts. The rejected media line in the
         * answer must not echo the port count of the offer.
         */

        "Rejected media line with port count",
        1,
        {
          {
            REMOTE_OFFER,
            PJ_FALSE,
            /* Remote offer: */
            "v=0\r\n"
            "o=alice 2890844526 2890844526 IN IP4 host.anywhere.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.anywhere.com\r\n"
            "t=0 0\r\n"
            "m=audio 49170/2 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 51372/2 RTP/AVP 31\r\n"
            "a=rtpmap:31 H261/90000\r\n",
            /* Answerer initial capability: */
            "v=0\r\n"
            "o=bob 2890844730 2890844729 IN IP4 host.example.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49920 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n",
            /* Answer: */
            "v=0\r\n"
            "o=bob 2890844730 2890844730 IN IP4 host.example.com\r\n"
            "s= \r\n"
            "c=IN IP4 host.example.com\r\n"
            "t=0 0\r\n"
            "m=audio 49920 RTP/AVP 0\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "m=video 0 RTP/AVP 31\r\n"
          }
        }
    },

};

static const char *find_diff(const char *s1, const char *s2,
                             int *line)
{
    *line = 1;
    while (*s2 && *s1) {
        if (*s2 != *s1)
            return s2;
        if (*s2 == '\n')
            ++*line;
        ++s2, ++s1;
    }

    return s2;
}

static int compare_sdp_string(const char *cmp_title,
                              const char *title1,
                              const pjmedia_sdp_session *sdp1,
                              const char *title2,
                              const pjmedia_sdp_session *sdp2,
                              pj_status_t logical_cmp)
{
    char sdpbuf1[1024], sdpbuf2[1024];
    pj_ssize_t len1, len2;

    len1 = pjmedia_sdp_print(sdp1, sdpbuf1, sizeof(sdpbuf1));
    if (len1 < 1) {
        PJ_LOG(3,(THIS_FILE,"   error: printing sdp1"));
        return -1;
    }
    sdpbuf1[len1] = '\0';

    len2 = pjmedia_sdp_print(sdp2, sdpbuf2, sizeof(sdpbuf2));
    if (len2 < 1) {
        PJ_LOG(3,(THIS_FILE,"   error: printing sdp2"));
        return -1;
    }
    sdpbuf2[len2] = '\0';

    if (logical_cmp != PJ_SUCCESS) {
        char errbuf[80];

        pjmedia_strerror(logical_cmp, errbuf, sizeof(errbuf));

        PJ_LOG(3,(THIS_FILE,"%s mismatch: %s\n"
                            "%s:\n"
                            "%s\n"
                            "%s:\n"
                            "%s\n",
                            cmp_title,
                            errbuf,
                            title1, sdpbuf1, 
                            title2, sdpbuf2));

        return -1;

    } else if (strcmp(sdpbuf1, sdpbuf2) != 0) {
        int line;
        const char *diff;

        PJ_LOG(3,(THIS_FILE,"%s mismatch:\n"
                            "%s:\n"
                            "%s\n"
                            "%s:\n"
                            "%s\n",
                            cmp_title,
                            title1, sdpbuf1, 
                            title2, sdpbuf2));

        diff = find_diff(sdpbuf1, sdpbuf2, &line);
        PJ_LOG(3,(THIS_FILE,"Difference: line %d:\n"
                            "%s",
                            line, diff));
        return -1;

    } else {
        return 0;
    }

}

static int offer_answer_test(pj_pool_t *pool, pjmedia_sdp_neg **p_neg,
                             struct offer_answer *oa)
{
    pjmedia_sdp_session *sdp1;
    pjmedia_sdp_neg *neg;
    pj_status_t status;

    status = pjmedia_sdp_parse(pool, oa->sdp1, pj_ansi_strlen(oa->sdp1),
                                &sdp1);
    if (status != PJ_SUCCESS) {
        app_perror(status, "   error: unexpected parse status for sdp1");
        return -10;
    }

    status = pjmedia_sdp_validate(sdp1);
    if (status != PJ_SUCCESS) {
        app_perror(status, "   error: sdp1 validation failed");
        return -15;
    }

    neg = *p_neg;

    if (oa->type == LOCAL_OFFER) {
        
        /* 
         * Local creates offer first. 
         */
        pjmedia_sdp_session *sdp2, *sdp3;
        const pjmedia_sdp_session *active;

        if (neg == NULL) {
            /* Create negotiator with local offer. */
            status = pjmedia_sdp_neg_create_w_local_offer(pool, sdp1, &neg);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: pjmedia_sdp_neg_create_w_local_offer");
                return -20;
            }
            *p_neg = neg;

        } else {
            /* Modify local offer */
            status = pjmedia_sdp_neg_modify_local_offer(pool, neg, sdp1);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: pjmedia_sdp_neg_modify_local_offer");
                return -30;
            }
        }

        pjmedia_sdp_neg_set_answer_multiple_codecs(neg, oa->answer_multiple_codecs);

        /* Parse and validate remote answer */
        status = pjmedia_sdp_parse(pool, oa->sdp2, pj_ansi_strlen(oa->sdp2),
                                   &sdp2);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: parsing sdp2");
            return -40;
        }

        status = pjmedia_sdp_validate(sdp2);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: sdp2 validation failed");
            return -50;
        }

        /* Give the answer to negotiator. */
        status = pjmedia_sdp_neg_set_remote_answer(pool, neg, sdp2);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: pjmedia_sdp_neg_rx_remote_answer");
            return -60;
        }

        /* Negotiate remote answer with local answer */
        status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: pjmedia_sdp_neg_negotiate");
            return -70;
        }

        /* Get the local active media. */
        status = pjmedia_sdp_neg_get_active_local(neg, &active);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: pjmedia_sdp_neg_get_local");
            return -80;
        }

        /* Parse and validate the correct active media. */
        status = pjmedia_sdp_parse(pool, oa->sdp3, pj_ansi_strlen(oa->sdp3),
                                   &sdp3);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: parsing sdp3");
            return -90;
        }

        status = pjmedia_sdp_validate(sdp3);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: sdp3 validation failed");
            return -100;
        }

        /* Compare active with sdp3 */
        status = pjmedia_sdp_session_cmp(active, sdp3, 0);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: active local comparison mismatch");
            (void)compare_sdp_string(
                "Logical cmp after negotiating remote answer",
                "Active local sdp from negotiator", active,
                "The correct active local sdp", sdp3, status);
            return -110;
        }

        /* Compare the string representation oa both sdps */
        status = compare_sdp_string("String cmp after negotiatin remote answer",
                                    "Active local sdp from negotiator", active,
                                    "The correct active local sdp", sdp3,
                                    PJ_SUCCESS);
        if (status != 0)
            return -120;

    } else {
        /* 
         * Remote creates offer first. 
         */

        pjmedia_sdp_session *sdp2 = NULL, *sdp3;
        const pjmedia_sdp_session *answer;

        if (oa->sdp2) {
            /* Parse and validate initial local capability */
            status = pjmedia_sdp_parse(pool, oa->sdp2, pj_ansi_strlen(oa->sdp2),
                                       &sdp2);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: parsing sdp2");
                return -200;
            }

            status = pjmedia_sdp_validate(sdp2);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: sdp2 validation failed");
                return -210;
            }
        } else if (neg) {
            const pjmedia_sdp_session *lsdp;
            status = pjmedia_sdp_neg_get_active_local(neg, &lsdp);
            if (status != PJ_SUCCESS) {
                app_perror(status, 
                           "   error: pjmedia_sdp_neg_get_active_local");
                return -215;
            }
            sdp2 = (pjmedia_sdp_session*)lsdp;
        }

        if (neg == NULL) {
            /* Create negotiator with remote offer. */
            status = pjmedia_sdp_neg_create_w_remote_offer(pool, sdp2, sdp1, &neg);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: pjmedia_sdp_neg_create_w_remote_offer");
                return -220;
            }
            *p_neg = neg;

        } else {
            /* Received subsequent offer from remote. */
            status = pjmedia_sdp_neg_set_remote_offer(pool, neg, sdp1);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: pjmedia_sdp_neg_rx_remote_offer");
                return -230;
            }

            status = pjmedia_sdp_neg_set_local_answer(pool, neg, sdp2);
            if (status != PJ_SUCCESS) {
                app_perror(status, "   error: pjmedia_sdp_neg_set_local_answer");
                return -235;
            }
        }

        pjmedia_sdp_neg_set_answer_multiple_codecs(neg, oa->answer_multiple_codecs);

        /* Negotiate. */
        status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: pjmedia_sdp_neg_negotiate");
            return -240;
        }
        
        /* Get our answer. */
        status = pjmedia_sdp_neg_get_active_local(neg, &answer);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: pjmedia_sdp_neg_get_local");
            return -250;
        }

        /* Parse the correct answer. */
        status = pjmedia_sdp_parse(pool, oa->sdp3, pj_ansi_strlen(oa->sdp3),
                                   &sdp3);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: parsing sdp3");
            return -260;
        }

        /* Validate the correct answer. */
        status = pjmedia_sdp_validate(sdp3);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   error: sdp3 validation failed");
            return -270;
        }

        /* Compare answer from negotiator and the correct answer */
        status = pjmedia_sdp_session_cmp(sdp3, answer, 0);
        if (status != PJ_SUCCESS) {
            (void)compare_sdp_string(
                "Logical cmp after negotiating remote offer",
                "Local answer from negotiator", answer,
                "The correct local answer", sdp3, status);

            return -280;
        }

        /* Compare the string representation oa both answers */
        status = compare_sdp_string("String cmp after negotiating remote offer",
                                    "Local answer from negotiator", answer,
                                    "The correct local answer", sdp3,
                                    PJ_SUCCESS);
        if (status != 0)
            return -290;

    }

    return 0;
}

static int perform_test(pj_pool_t *pool, int test_index)
{
    pjmedia_sdp_neg *neg = NULL;
    unsigned i;
    int rc;

    for (i=0; i<test[test_index].offer_answer_count; ++i) {

        rc = offer_answer_test(pool, &neg, &test[test_index].offer_answer[i]);
        if (rc != 0) {
            PJ_LOG(3,(THIS_FILE, "  test %s %d offer answer %d failed with status %d",
                      test[test_index].title, test_index, i, rc));
            return rc;
        }
    }

    return 0;
}

/* Regression: static PT with different string spellings (offer "0" vs
 * preanswer "00") must not trigger the reorder-loop assertion. */
static int sdp_neg_static_pt_repr_test(pj_pool_t *pool)
{
    static char offer_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n";

    static char local_str[] =
        "v=0\r\n"
        "o=- 2 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 00\r\n";

    pjmedia_sdp_session *offer, *local;
    pjmedia_sdp_neg *neg;
    const pjmedia_sdp_session *active_local;
    pj_status_t status;
    char b1[sizeof(offer_str)], b2[sizeof(local_str)];

    pj_memcpy(b1, offer_str, sizeof(offer_str));
    pj_memcpy(b2, local_str, sizeof(local_str));
    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) != PJ_SUCCESS)
        return -2000;
    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &local) != PJ_SUCCESS)
        return -2010;
    if (pjmedia_sdp_neg_create_w_remote_offer(pool, local, offer, &neg) != PJ_SUCCESS)
        return -2020;
    pjmedia_sdp_neg_set_prefer_remote_codec_order(neg, PJ_FALSE);

    status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
    if (status != PJ_SUCCESS) {
        app_perror(status, "   sdp_neg_static_pt_repr_test: negotiate failed");
        return -2030;
    }

    /* apply_answer_symmetric_pt rewrites the answer fmt to the offer's PT
     * string — verify the active local SDP carries the offer-side spelling. */
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active_local),
                    NULL, return -2035);
    if (pj_strcmp2(&active_local->media[0]->desc.fmt[0], "0") != 0)
        return -2040;

    return 0;
}

/* A remote offer repeating a format (here RED, which the local m=text line
 * carries once) must not inflate the answer's format list beyond the local
 * one. Check both a repeated payload type and distinct payload types mapped
 * to the same encoding.
 */
static int sdp_neg_dup_fmt_test(pj_pool_t *pool)
{
    static const char *offers[] = {
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=text 7002 RTP/AVP 100 100 100\r\n"
        "a=rtpmap:100 red/1000\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=text 7002 RTP/AVP 100 101 102 98\r\n"
        "a=rtpmap:100 red/1000\r\n"
        "a=rtpmap:101 red/1000\r\n"
        "a=rtpmap:102 red/1000\r\n"
        "a=rtpmap:98 t140/1000\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=text 7002 RTP/AVP 100 100 98 98\r\n"
        "a=rtpmap:100 red/1000\r\n"
        "a=fmtp:100 98/98/98\r\n"
        "a=rtpmap:98 t140/1000\r\n",
    };
    static const unsigned expected_fmt_count[] = { 1, 2, 2 };
    /* With local codec order the first offer (RED only, no text codec)
     * is correctly rejected for lack of a matching codec.
     */
    static const pj_status_t expected_local_order_status[] =
        { PJMEDIA_SDPNEG_NOANSCODEC, PJ_SUCCESS, PJ_SUCCESS };
    static const char local_str[] =
        "v=0\r\n"
        "o=- 2 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=text 4000 RTP/AVP 100 98\r\n"
        "a=rtpmap:100 red/1000\r\n"
        "a=fmtp:100 98/98/98\r\n"
        "a=rtpmap:98 t140/1000\r\n";
    unsigned t;

    for (t = 0; t < PJ_ARRAY_SIZE(offers); ++t) {
        pjmedia_sdp_session *offer, *local;
        pjmedia_sdp_neg *neg;
        const pjmedia_sdp_session *active_local;
        const pjmedia_sdp_media *m;
        char *b1, *b2;
        unsigned i;
        int prefer_remote;
        pj_status_t status;

        for (prefer_remote = 0; prefer_remote < 2; ++prefer_remote) {
            b1 = pj_pool_alloc(pool, pj_ansi_strlen(offers[t]) + 1);
            b2 = pj_pool_alloc(pool, sizeof(local_str));
            pj_memcpy(b1, offers[t], pj_ansi_strlen(offers[t]) + 1);
            pj_memcpy(b2, local_str, sizeof(local_str));

            PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                              &offer), NULL, return -2100);
            PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                              &local), NULL, return -2110);
            PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_remote_offer(pool, local,
                                                                 offer, &neg),
                            NULL, return -2120);
            pjmedia_sdp_neg_set_prefer_remote_codec_order(neg, prefer_remote);
            status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
            if (!prefer_remote) {
                PJ_TEST_EQ(status, expected_local_order_status[t], NULL,
                           return -2130);
                if (status != PJ_SUCCESS)
                    continue;
            } else {
                PJ_TEST_SUCCESS(status, NULL, return -2135);
            }

            PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg,
                                                             &active_local),
                            NULL, return -2137);
            m = active_local->media[0];
            PJ_TEST_EQ(m->desc.fmt_count, expected_fmt_count[t], NULL,
                       return -2140);

            /* Every answer format must be one of the local formats, and
             * must appear only once.
             */
            for (i = 0; i < m->desc.fmt_count; ++i) {
                unsigned j;

                PJ_TEST_TRUE(pj_strcmp2(&m->desc.fmt[i], "100") == 0 ||
                             pj_strcmp2(&m->desc.fmt[i], "98") == 0,
                             NULL, return -2150);
                for (j = i + 1; j < m->desc.fmt_count; ++j) {
                    PJ_TEST_TRUE(pj_strcmp(&m->desc.fmt[i],
                                           &m->desc.fmt[j]) != 0,
                                 NULL, return -2160);
                }
            }
        }
    }

    return 0;
}

/* Match H264 formats by their fmtp (packetization-mode) only. */
static pj_status_t h264_fmtp_match(pj_pool_t *pool,
                                   pjmedia_sdp_media *offer,
                                   unsigned o_fmt_idx,
                                   pjmedia_sdp_media *answer,
                                   unsigned a_fmt_idx,
                                   unsigned option)
{
    const pjmedia_sdp_attr *oa, *aa;
    pjmedia_sdp_fmtp of, af;

    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(option);

    oa = pjmedia_sdp_media_find_attr2(offer, "fmtp",
                                      &offer->desc.fmt[o_fmt_idx]);
    aa = pjmedia_sdp_media_find_attr2(answer, "fmtp",
                                      &answer->desc.fmt[a_fmt_idx]);
    if (!oa || !aa ||
        pjmedia_sdp_attr_get_fmtp(oa, &of) != PJ_SUCCESS ||
        pjmedia_sdp_attr_get_fmtp(aa, &af) != PJ_SUCCESS ||
        pj_strcmp(&of.fmt_param, &af.fmt_param) != 0)
    {
        return PJMEDIA_SDP_EFORMATNOTEQUAL;
    }
    return PJ_SUCCESS;
}

/* Two local formats sharing an encoding name and clock rate (here H264
 * with different packetization-mode) must each be able to answer a distinct
 * offer format when answering with multiple codecs: a local format already
 * in the answer must not stop the search for the next offer format.
 */
static int sdp_neg_dup_enc_name_run(pj_pool_t *pool)
{
    static const char offer_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=video 7004 RTP/AVP 96 99\r\n"
        "a=rtpmap:96 H264/90000\r\n"
        "a=fmtp:96 packetization-mode=1\r\n"
        "a=rtpmap:99 H264/90000\r\n"
        "a=fmtp:99 packetization-mode=0\r\n";
    static const char local_str[] =
        "v=0\r\n"
        "o=- 2 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\nc=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=video 4002 RTP/AVP 97 98\r\n"
        "a=rtpmap:97 H264/90000\r\n"
        "a=fmtp:97 packetization-mode=1\r\n"
        "a=rtpmap:98 H264/90000\r\n"
        "a=fmtp:98 packetization-mode=0\r\n";
    int prefer_remote;

    for (prefer_remote = 0; prefer_remote < 2; ++prefer_remote) {
        pjmedia_sdp_session *offer, *local;
        pjmedia_sdp_neg *neg;
        const pjmedia_sdp_session *active_local;
        const pjmedia_sdp_media *m;
        char *b1, *b2;

        b1 = pj_pool_alloc(pool, sizeof(offer_str));
        b2 = pj_pool_alloc(pool, sizeof(local_str));
        pj_memcpy(b1, offer_str, sizeof(offer_str));
        pj_memcpy(b2, local_str, sizeof(local_str));

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                          &offer), NULL, return -2200);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &local), NULL, return -2210);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_remote_offer(pool, local,
                                                             offer, &neg),
                        NULL, return -2220);
        pjmedia_sdp_neg_set_prefer_remote_codec_order(neg, prefer_remote);
        pjmedia_sdp_neg_set_answer_multiple_codecs(neg, PJ_TRUE);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                        return -2230);

        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active_local),
                        NULL, return -2235);
        m = active_local->media[0];
        /* Both offer formats answered: local 97 for offer 96 and local 98
         * for offer 99, renumbered when answering with symmetric PT.
         */
        PJ_TEST_EQ(m->desc.fmt_count, 2, NULL, return -2240);
#if PJMEDIA_SDP_NEG_ANSWER_SYMMETRIC_PT
        PJ_TEST_TRUE(pj_strcmp2(&m->desc.fmt[0], "96") == 0, NULL,
                     return -2250);
        PJ_TEST_TRUE(pj_strcmp2(&m->desc.fmt[1], "99") == 0, NULL,
                     return -2260);
#else
        PJ_TEST_TRUE(pj_strcmp2(&m->desc.fmt[0], "97") == 0, NULL,
                     return -2250);
        PJ_TEST_TRUE(pj_strcmp2(&m->desc.fmt[1], "98") == 0, NULL,
                     return -2260);
#endif
    }

    return 0;
}

static int sdp_neg_dup_enc_name_test(pj_pool_t *pool)
{
    pj_str_t h264 = pj_str("H264");
    pj_status_t status;
    int rc;

    /* Drop any H264 matcher left behind by a codec initialized earlier in
     * this process (e.g. by vid_codec_test): a name can only be registered
     * once, with one callback.
     */
    status = pjmedia_sdp_neg_register_fmt_match_cb(&h264, NULL);
    PJ_TEST_TRUE(status == PJ_SUCCESS || status == PJ_ENOTFOUND, NULL,
                 return -2269);

    PJ_TEST_SUCCESS(pjmedia_sdp_neg_register_fmt_match_cb(&h264,
                                                          &h264_fmtp_match),
                    NULL, return -2270);
    rc = sdp_neg_dup_enc_name_run(pool);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_register_fmt_match_cb(&h264, NULL),
                    NULL, return rc ? rc : -2271);

    return rc;
}

/* Real-world SDP offer/answer pair used to verify that
 * pjmedia_sdp_neg_negotiate_passthrough() promotes the fed-in SDP verbatim,
 * without the fmtp reconciliation / payload-type bookkeeping that a normal
 * pjmedia_sdp_neg_negotiate() would apply. The offer carries 6 payload
 * types (AMR-WB/AMR/telephone-event), while the answer narrows this down
 * to 2 with different fmtp parameters than the offer's — exactly the kind
 * of content a normal negotiation would rewrite.
 */
static char pt_offer_str[] =
    "v=0\r\n"
    "o=- 893867431174198 4062473431 IN IP4 10.162.173.125\r\n"
    "s=SS VOIP\r\n"
    "c=IN IP4 10.186.99.36\r\n"
    "t=0 0\r\n"
    "m=audio 56832 RTP/AVP 116 107 118 96 111 110\r\n"
    "b=AS:41\r\n"
    "b=RS:512\r\n"
    "b=RR:1537\r\n"
    "a=rtpmap:116 AMR-WB/16000/1\r\n"
    "a=fmtp:116 mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:107 AMR-WB/16000/1\r\n"
    "a=fmtp:107 octet-align=1;mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:118 AMR/8000/1\r\n"
    "a=fmtp:118 mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:96 AMR/8000/1\r\n"
    "a=fmtp:96 octet-align=1;mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:111 telephone-event/16000\r\n"
    "a=fmtp:111 0-15\r\n"
    "a=rtpmap:110 telephone-event/8000\r\n"
    "a=fmtp:110 0-15\r\n"
    "a=curr:qos local none\r\n"
    "a=curr:qos remote none\r\n"
    "a=des:qos mandatory local sendrecv\r\n"
    "a=des:qos optional remote sendrecv\r\n"
    "a=sendrecv\r\n"
    "a=ptime:20\r\n"
    "a=maxptime:240\r\n";

static char pt_answer_str[] =
    "v=0\r\n"
    "o=- 893867432491909 4062736973 IN IP4 10.162.173.125\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "a=msid-semantic: WMS\r\n"
    "m=audio 56384 RTP/AVP 116 111\r\n"
    "c=IN IP4 10.186.99.38\r\n"
    "b=AS:41\r\n"
    "a=rtpmap:116 AMR-WB/16000\r\n"
    "a=fmtp:116 max-red=0; mode-change-capability=2; mode-change-neighbor=1;"
        " mode-change-period=2\r\n"
    "a=rtpmap:111 telephone-event/16000\r\n"
    "a=fmtp:111 0-15\r\n"
    "a=ptime:20\r\n"
    "a=maxptime:40\r\n"
    "a=msid:- 415221c9-141a-4cfa-905a-024af91d0e7c\r\n"
    "a=ssrc:18411299 cname:NNI4WBv5F7m8JUWO\r\n"
    "a=sendrecv\r\n";

/* Second offer/answer pair for a passthrough re-offer/re-answer round
 * (Case 3 of sdp_neg_passthrough_test()). The offer's "o=" user/id/
 * net_type/addr are all deliberately different from pt_offer_str's, to
 * verify modify_local_offer2() keeps the local SDP origin identity under
 * passthrough mode.
 */
static char pt_offer2_str[] =
    "v=0\r\n"
    "o=testuser2 111222333 1 IN IP4 192.0.2.1\r\n"
    "s=SS VOIP\r\n"
    "c=IN IP4 192.0.2.1\r\n"
    "t=0 0\r\n"
    "m=audio 56832 RTP/AVP 116 107 118 96 111 110\r\n"
    "b=AS:41\r\n"
    "a=rtpmap:116 AMR-WB/16000/1\r\n"
    "a=fmtp:116 mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:107 AMR-WB/16000/1\r\n"
    "a=fmtp:107 octet-align=1;mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:118 AMR/8000/1\r\n"
    "a=fmtp:118 mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:96 AMR/8000/1\r\n"
    "a=fmtp:96 octet-align=1;mode-change-capability=2;max-red=220\r\n"
    "a=rtpmap:111 telephone-event/16000\r\n"
    "a=fmtp:111 0-15\r\n"
    "a=rtpmap:110 telephone-event/8000\r\n"
    "a=fmtp:110 0-15\r\n"
    "a=sendrecv\r\n"
    "a=ptime:20\r\n"
    "a=maxptime:240\r\n";

static char pt_answer2_str[] =
    "v=0\r\n"
    "o=- 999888777 1 IN IP4 10.162.173.125\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "m=audio 56390 RTP/AVP 118 110\r\n"
    "c=IN IP4 10.186.99.38\r\n"
    "b=AS:41\r\n"
    "a=rtpmap:118 AMR/8000\r\n"
    "a=fmtp:118 octet-align=1;mode-change-capability=2;max-red=0\r\n"
    "a=rtpmap:110 telephone-event/8000\r\n"
    "a=fmtp:110 0-15\r\n"
    "a=ptime:20\r\n"
    "a=maxptime:40\r\n"
    "a=sendrecv\r\n";

static int passthrough_mismatched_answer_test(pj_pool_t *pool,
                                             pj_bool_t remote_answer,
                                             pj_bool_t extra_media)
{
    pjmedia_sdp_session *offer, *answer;
    pjmedia_sdp_neg *neg;
    const pjmedia_sdp_session *old_local, *old_remote;
    const pjmedia_sdp_session *active_local, *active_remote;
    pj_status_t status;
    char b1[sizeof(pt_offer_str)], b2[sizeof(pt_answer_str)];

    pj_memcpy(b1, pt_offer_str, sizeof(pt_offer_str));
    pj_memcpy(b2, pt_answer_str, sizeof(pt_answer_str));
    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) != PJ_SUCCESS ||
        pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &answer) != PJ_SUCCESS ||
        pjmedia_sdp_neg_create_w_local_offer(pool, offer, &neg) != PJ_SUCCESS)
    {
        return -3680;
    }
    pjmedia_sdp_neg_set_passthrough(neg, PJ_TRUE);
    if (pjmedia_sdp_neg_set_remote_answer(pool, neg, answer) != PJ_SUCCESS ||
        pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_local(neg, &old_local) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_remote(neg, &old_remote) != PJ_SUCCESS)
    {
        return -3690;
    }

    if (extra_media) {
        answer->media[answer->media_count] =
            pjmedia_sdp_media_clone(pool, answer->media[0]);
        ++answer->media_count;
    } else {
        --answer->media_count;
    }
    if (remote_answer) {
        status = pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0, offer);
        if (status == PJ_SUCCESS)
            status = pjmedia_sdp_neg_set_remote_answer(pool, neg, answer);
    } else {
        status = pjmedia_sdp_neg_set_remote_offer(pool, neg, offer);
        if (status == PJ_SUCCESS) {
            if (pjmedia_sdp_neg_set_local_answer(pool, neg, NULL) != PJ_EINVAL ||
                pjmedia_sdp_neg_get_state(neg) !=
                    PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER)
            {
                return -3695;
            }
            status = pjmedia_sdp_neg_set_local_answer(pool, neg, answer);
            if (status == PJ_SUCCESS &&
                (pjmedia_sdp_neg_set_local_answer(pool, neg, NULL) !=
                    PJ_EINVAL ||
                 pjmedia_sdp_neg_get_state(neg) !=
                    PJMEDIA_SDP_NEG_STATE_WAIT_NEGO))
            {
                return -3696;
            }
        }
    }
    if (status != PJ_SUCCESS ||
        pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJMEDIA_SDPNEG_EMISMEDIA ||
        pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_active_local(neg, &active_local) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_remote(neg, &active_remote) != PJ_SUCCESS ||
        active_local != old_local || active_remote != old_remote)
    {
        return -3700;
    }
    answer->media_count = offer->media_count;
    answer->media[0]->desc.port = 0;
    if (remote_answer) {
        status = pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0, offer);
        if (status == PJ_SUCCESS)
            status = pjmedia_sdp_neg_set_remote_answer(pool, neg, answer);
    } else {
        status = pjmedia_sdp_neg_set_remote_offer(pool, neg, offer);
        if (status == PJ_SUCCESS)
            status = pjmedia_sdp_neg_set_local_answer(pool, neg, answer);
    }
    if (status != PJ_SUCCESS ||
        pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_local(neg, &active_local) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_remote(neg, &active_remote) != PJ_SUCCESS ||
        active_local->media_count != active_remote->media_count ||
        (remote_answer ? active_remote : active_local)->media[0]->desc.port != 0)
    {
        return -3710;
    }
    return 0;
}

/* Verify passthrough mode (#pjmedia_sdp_neg_set_passthrough()) for both
 * negotiation directions: we answer a remote offer, and remote answers our
 * offer. In both cases, the active local/remote SDP after negotiation must
 * be content-identical to what was fed into the negotiator, unlike a
 * normal #pjmedia_sdp_neg_negotiate() which would reconcile/filter the
 * answer's fmtp against the offer's and reassign payload types. A third
 * case then verifies a re-offer/re-answer round (#pjmedia_sdp_neg_modify_local_offer2())
 * on top of an established passthrough negotiator is covered too: the
 * "o=" remains stack-managed while content below it passes through.
 */
static int sdp_neg_passthrough_test(pj_pool_t *pool)
{
    pjmedia_sdp_session *offer, *answer;
    pjmedia_sdp_neg *neg;
    const pjmedia_sdp_session *active_local, *active_remote;
    pj_status_t status;
    char b1[sizeof(pt_offer_str)], b2[sizeof(pt_answer_str)];

    /* Case 1: we answer a remote offer (has_remote_answer == PJ_FALSE). */
    pj_memcpy(b1, pt_offer_str, sizeof(pt_offer_str));
    pj_memcpy(b2, pt_answer_str, sizeof(pt_answer_str));
    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) != PJ_SUCCESS)
        return -3000;
    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &answer) != PJ_SUCCESS)
        return -3010;

    if (pjmedia_sdp_neg_create_w_remote_offer(pool, NULL, offer, &neg) !=
        PJ_SUCCESS)
    {
        return -3020;
    }
    pjmedia_sdp_neg_set_passthrough(neg, PJ_TRUE);
    if (pjmedia_sdp_neg_set_local_answer(pool, neg, answer) != PJ_SUCCESS)
        return -3030;

    status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
    if (status != PJ_SUCCESS) {
        app_perror(status, "   sdp_neg_passthrough_test: negotiate failed");
        return -3040;
    }

    if (pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE)
        return -3050;

    if (pjmedia_sdp_neg_get_active_local(neg, &active_local) != PJ_SUCCESS)
        return -3060;
    if (pjmedia_sdp_neg_get_active_remote(neg, &active_remote) != PJ_SUCCESS)
        return -3070;

    /* Content must be identical to what was fed in, but origin.version is
     * still managed by the negotiator: since there was no previous
     * last_sent, negotiate() bumps it by one on top of the fed-in
     * answer's own version.
     */
    {
        pjmedia_sdp_session *expected_answer;
        char b6[sizeof(pt_answer_str)];

        pj_memcpy(b6, pt_answer_str, sizeof(pt_answer_str));
        if (pjmedia_sdp_parse(pool, b6, pj_ansi_strlen(b6),
                              &expected_answer) != PJ_SUCCESS)
        {
            return -3075;
        }
        expected_answer->origin.version = answer->origin.version + 1;

        if (compare_sdp_string("passthrough answer", "expected answer",
                               expected_answer, "active local", active_local,
                               PJ_SUCCESS) != 0)
        {
            return -3080;
        }
    }
    if (compare_sdp_string("passthrough offer", "fed-in offer", offer,
                           "active remote", active_remote, PJ_SUCCESS) != 0)
    {
        return -3090;
    }

    /* Case 2: remote answers our offer (has_remote_answer == PJ_TRUE). */
    pj_memcpy(b1, pt_offer_str, sizeof(pt_offer_str));
    pj_memcpy(b2, pt_answer_str, sizeof(pt_answer_str));
    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) != PJ_SUCCESS)
        return -3100;
    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &answer) != PJ_SUCCESS)
        return -3110;

    if (pjmedia_sdp_neg_create_w_local_offer(pool, offer, &neg) != PJ_SUCCESS)
        return -3120;
    pjmedia_sdp_neg_set_passthrough(neg, PJ_TRUE);
    if (pjmedia_sdp_neg_set_remote_answer(pool, neg, answer) != PJ_SUCCESS)
        return -3130;

    status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
    if (status != PJ_SUCCESS) {
        app_perror(status, "   sdp_neg_passthrough_test: negotiate failed");
        return -3140;
    }

    if (pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE)
        return -3150;

    if (pjmedia_sdp_neg_get_active_local(neg, &active_local) != PJ_SUCCESS)
        return -3160;
    if (pjmedia_sdp_neg_get_active_remote(neg, &active_remote) != PJ_SUCCESS)
        return -3170;

    if (compare_sdp_string("passthrough offer", "fed-in offer", offer,
                           "active local", active_local, PJ_SUCCESS) != 0)
    {
        return -3180;
    }
    if (compare_sdp_string("passthrough answer", "fed-in answer", answer,
                           "active remote", active_remote, PJ_SUCCESS) != 0)
    {
        return -3190;
    }

    /* Case 3: a re-offer/re-answer round on top of Case 2's negotiator
     * (still in passthrough mode), to verify modify_local_offer2()/
     * negotiate() cover re-INVITE/UPDATE offers too, not just the
     * initial offer/answer.
     */
    {
        pjmedia_sdp_session *offer2, *answer2, *expected_offer2, *short_offer;
        const pjmedia_sdp_session *old_active_local, *neg_local;
        unsigned i;
        char b3[sizeof(pt_offer2_str)], b4[sizeof(pt_answer2_str)];
        char b5[sizeof(pt_offer2_str)];

        if (pjmedia_sdp_neg_get_active_local(neg, &old_active_local) !=
            PJ_SUCCESS)
        {
            return -3200;
        }

        pj_memcpy(b3, pt_offer2_str, sizeof(pt_offer2_str));
        if (pjmedia_sdp_parse(pool, b3, pj_ansi_strlen(b3), &offer2) !=
            PJ_SUCCESS)
        {
            return -3210;
        }

        short_offer = pjmedia_sdp_session_clone(pool, offer2);
        short_offer->media_count = old_active_local->media_count - 1;
        for (i = 0; i < 2; ++i) {
            status = pjmedia_sdp_neg_modify_local_offer2(
                        pool, neg,
                        i ? PJMEDIA_SDP_NEG_ALLOW_MEDIA_CHANGE : 0,
                        short_offer);
            if (status != PJMEDIA_SDPNEG_EMISMEDIA ||
                pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE ||
                pjmedia_sdp_neg_get_active_local(neg, &neg_local) !=
                    PJ_SUCCESS ||
                neg_local != old_active_local)
            {
                return -3215;
            }
        }

        status = pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0, offer2);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   sdp_neg_passthrough_test: "
                                "modify_local_offer2 failed");
            return -3220;
        }

        if (pjmedia_sdp_neg_get_state(neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
        {
            return -3230;
        }

        /* SDP content passes through, but "o=" identity stays local. */
        pj_memcpy(b5, pt_offer2_str, sizeof(pt_offer2_str));
        if (pjmedia_sdp_parse(pool, b5, pj_ansi_strlen(b5),
                              &expected_offer2) != PJ_SUCCESS)
        {
            return -3240;
        }
        expected_offer2->origin.user = old_active_local->origin.user;
        expected_offer2->origin.id = old_active_local->origin.id;
        expected_offer2->origin.net_type = old_active_local->origin.net_type;
        expected_offer2->origin.addr_type = old_active_local->origin.addr_type;
        expected_offer2->origin.addr = old_active_local->origin.addr;
        expected_offer2->origin.version = old_active_local->origin.version+1;

        if (pjmedia_sdp_neg_get_neg_local(neg, &neg_local) != PJ_SUCCESS)
            return -3250;
        if (compare_sdp_string("re-offer", "expected re-offer",
                               expected_offer2, "neg local", neg_local,
                               PJ_SUCCESS) != 0)
        {
            return -3260;
        }

        pj_memcpy(b4, pt_answer2_str, sizeof(pt_answer2_str));
        if (pjmedia_sdp_parse(pool, b4, pj_ansi_strlen(b4), &answer2) !=
            PJ_SUCCESS)
        {
            return -3270;
        }

        if (pjmedia_sdp_neg_set_remote_answer(pool, neg, answer2) !=
            PJ_SUCCESS)
        {
            return -3280;
        }

        status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
        if (status != PJ_SUCCESS) {
            app_perror(status, "   sdp_neg_passthrough_test: "
                                "re-negotiate failed");
            return -3290;
        }

        if (pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE)
            return -3300;

        if (pjmedia_sdp_neg_get_active_local(neg, &active_local) !=
            PJ_SUCCESS)
        {
            return -3310;
        }
        if (pjmedia_sdp_neg_get_active_remote(neg, &active_remote) !=
            PJ_SUCCESS)
        {
            return -3320;
        }

        if (compare_sdp_string("re-offer", "expected re-offer",
                               expected_offer2, "active local", active_local,
                               PJ_SUCCESS) != 0)
        {
            return -3330;
        }
        if (compare_sdp_string("re-answer", "fed-in re-answer", answer2,
                               "active remote", active_remote,
                               PJ_SUCCESS) != 0)
        {
            return -3340;
        }
    }

    /* Case 4: a re-answer keeps the original local "o=" identity. */
    {
        pjmedia_sdp_session *offer2, *answer2, *expected_answer2;
        const pjmedia_sdp_session *base_local;
        char b3[sizeof(pt_offer2_str)], b4[sizeof(pt_answer2_str)];
        char b5[sizeof(pt_answer2_str)];

        pj_memcpy(b1, pt_offer_str, sizeof(pt_offer_str));
        pj_memcpy(b2, pt_answer_str, sizeof(pt_answer_str));
        if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) !=
            PJ_SUCCESS)
        {
            return -3350;
        }
        if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &answer) !=
            PJ_SUCCESS)
        {
            return -3360;
        }
        if (pjmedia_sdp_neg_create_w_remote_offer(pool, NULL, offer, &neg) !=
            PJ_SUCCESS)
        {
            return -3370;
        }
        pjmedia_sdp_neg_set_passthrough(neg, PJ_TRUE);
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, answer) != PJ_SUCCESS ||
            pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS)
        {
            return -3380;
        }
        if (pjmedia_sdp_neg_get_active_local(neg, &base_local) != PJ_SUCCESS)
            return -3390;

        pj_memcpy(b3, pt_offer2_str, sizeof(pt_offer2_str));
        if (pjmedia_sdp_parse(pool, b3, pj_ansi_strlen(b3), &offer2) !=
            PJ_SUCCESS)
        {
            return -3400;
        }
        if (pjmedia_sdp_neg_set_remote_offer(pool, neg, offer2) != PJ_SUCCESS)
            return -3410;

        pj_memcpy(b4, pt_answer2_str, sizeof(pt_answer2_str));
        if (pjmedia_sdp_parse(pool, b4, pj_ansi_strlen(b4), &answer2) !=
            PJ_SUCCESS)
        {
            return -3420;
        }
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, answer2) != PJ_SUCCESS ||
            pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS)
        {
            return -3430;
        }
        if (pjmedia_sdp_neg_get_active_local(neg, &active_local) != PJ_SUCCESS)
            return -3440;

        pj_memcpy(b5, pt_answer2_str, sizeof(pt_answer2_str));
        if (pjmedia_sdp_parse(pool, b5, pj_ansi_strlen(b5),
                              &expected_answer2) != PJ_SUCCESS)
        {
            return -3450;
        }
        expected_answer2->origin.user = base_local->origin.user;
        expected_answer2->origin.id = base_local->origin.id;
        expected_answer2->origin.net_type = base_local->origin.net_type;
        expected_answer2->origin.addr_type = base_local->origin.addr_type;
        expected_answer2->origin.addr = base_local->origin.addr;
        expected_answer2->origin.version = base_local->origin.version + 1;

        if (compare_sdp_string("re-answer", "expected re-answer",
                               expected_answer2, "active local", active_local,
                               PJ_SUCCESS) != 0)
        {
            return -3460;
        }
    }

    /* Case 5: a pending local answer can be discarded safely. */
    {
        pjmedia_sdp_session *offer2, *answer2;
        const pjmedia_sdp_session *neg_remote;
        char b3[sizeof(pt_offer2_str)], b4[sizeof(pt_answer2_str)];

        pj_memcpy(b3, pt_offer2_str, sizeof(pt_offer2_str));
        if (pjmedia_sdp_parse(pool, b3, pj_ansi_strlen(b3), &offer2) !=
            PJ_SUCCESS)
        {
            return -3470;
        }
        if (pjmedia_sdp_neg_set_remote_offer(pool, neg, offer2) != PJ_SUCCESS)
            return -3480;

        pj_memcpy(b4, pt_answer2_str, sizeof(pt_answer2_str));
        if (pjmedia_sdp_parse(pool, b4, pj_ansi_strlen(b4), &answer2) !=
            PJ_SUCCESS)
        {
            return -3490;
        }
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, answer2) != PJ_SUCCESS)
            return -3500;
        if (pjmedia_sdp_neg_cancel_local_answer(neg) != PJ_SUCCESS)
            return -3510;
        if (pjmedia_sdp_neg_get_state(neg) !=
            PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER)
        {
            return -3520;
        }
        if (pjmedia_sdp_neg_get_neg_remote(neg, &neg_remote) != PJ_SUCCESS)
            return -3530;
        if (compare_sdp_string("cancel answer", "remote offer", offer2,
                               "neg remote", neg_remote, PJ_SUCCESS) != 0)
        {
            return -3540;
        }
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, answer2) != PJ_SUCCESS ||
            pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS)
        {
            return -3550;
        }
    }

    /* Case 6: cancellation preserves an initial answer supplied at
     * negotiator creation.
     */
    {
        pjmedia_sdp_session *initial;

        pj_memcpy(b1, pt_offer_str, sizeof(pt_offer_str));
        pj_memcpy(b2, pt_answer_str, sizeof(pt_answer_str));
        if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) !=
            PJ_SUCCESS)
        {
            return -3560;
        }
        if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &initial) !=
            PJ_SUCCESS)
        {
            return -3570;
        }
        if (pjmedia_sdp_neg_create_w_remote_offer(pool, initial, offer,
                                                  &neg) != PJ_SUCCESS)
        {
            return -3580;
        }
        if (pjmedia_sdp_neg_cancel_local_answer(neg) != PJ_SUCCESS)
            return -3590;
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, NULL) != PJ_SUCCESS)
            return -3600;
    }

    /* Case 7: cancellation restores the absence of an initial answer. */
    {
        pj_memcpy(b1, pt_offer_str, sizeof(pt_offer_str));
        pj_memcpy(b2, pt_answer_str, sizeof(pt_answer_str));
        if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) !=
            PJ_SUCCESS)
        {
            return -3610;
        }
        if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &answer) !=
            PJ_SUCCESS)
        {
            return -3620;
        }
        if (pjmedia_sdp_neg_create_w_remote_offer(pool, NULL, offer, &neg) !=
            PJ_SUCCESS)
        {
            return -3630;
        }
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, answer) != PJ_SUCCESS)
            return -3640;
        if (pjmedia_sdp_neg_cancel_local_answer(neg) != PJ_SUCCESS)
            return -3650;
        if (pjmedia_sdp_neg_set_local_answer(pool, neg, NULL) !=
            PJMEDIA_SDPNEG_ENOINITIAL)
        {
            return -3660;
        }
        if (pjmedia_sdp_neg_get_state(neg) !=
            PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER)
        {
            return -3670;
        }
    }

    /* Mismatched answers must preserve the previously negotiated SDPs. */
    status = passthrough_mismatched_answer_test(pool, PJ_FALSE, PJ_FALSE);
    if (status != 0)
        return status;
    status = passthrough_mismatched_answer_test(pool, PJ_FALSE, PJ_TRUE);
    if (status != 0)
        return status;
    status = passthrough_mismatched_answer_test(pool, PJ_TRUE, PJ_FALSE);
    if (status != 0)
        return status;
    status = passthrough_mismatched_answer_test(pool, PJ_TRUE, PJ_TRUE);
    if (status != 0)
        return status;

    return 0;
}

/* Regression: offer without c= on a port=0 media (passes lenient validation,
 * fails strict) must leave the negotiator in DONE state, not stuck in WAIT_NEGO. */
static int sdp_neg_strict_validate_test(pj_pool_t *pool)
{
    /* No c= anywhere; port=0 — passes validate2(PJ_FALSE), fails validate(). */
    static char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "m=audio 0 RTP/AVP 0\r\n";

    static char local_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n";

    pjmedia_sdp_session *offer, *local;
    pjmedia_sdp_neg *neg;
    pj_status_t status;
    char b1[sizeof(offer_str)], b2[sizeof(local_str)];

    pj_memcpy(b1, offer_str, sizeof(offer_str));
    pj_memcpy(b2, local_str, sizeof(local_str));
    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) != PJ_SUCCESS)
        return -1000;
    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &local) != PJ_SUCCESS)
        return -1010;
    if (pjmedia_sdp_neg_create_w_remote_offer(pool, local, offer, &neg) != PJ_SUCCESS)
        return -1020;

    status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
    if (status != PJ_SUCCESS)
        return -1030;

    if (pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE)
        return -1040;

    return 0;
}


/* RFC 9143: an offered media section using port zero is not rejected when
 * it has a=bundle-only and its MID belongs to the BUNDLE group.
 */
static int sdp_neg_bundle_only_test(pj_pool_t *pool)
{
    static char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 0 RTP/AVP 96\r\n"
        "a=mid:1\r\n"
        "a=bundle-only\r\n"
        "a=rtpmap:96 VP8/90000\r\n";

    static char local_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=audio 5000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 5002 RTP/AVP 96\r\n"
        "a=mid:1\r\n"
        "a=rtpmap:96 VP8/90000\r\n";

    pjmedia_sdp_session *offer, *local;
    pjmedia_sdp_neg *neg;
    const pjmedia_sdp_session *active_local;
    pj_status_t status;
    char b1[sizeof(offer_str)], b2[sizeof(local_str)];

    pj_memcpy(b1, offer_str, sizeof(offer_str));
    pj_memcpy(b2, local_str, sizeof(local_str));

    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) !=
        PJ_SUCCESS)
    {
        return -3000;
    }

    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &local) !=
        PJ_SUCCESS)
    {
        return -3010;
    }

    if (pjmedia_sdp_neg_create_w_remote_offer(pool, local, offer, &neg) !=
        PJ_SUCCESS)
    {
        return -3020;
    }

    status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
    if (status != PJ_SUCCESS) {
        app_perror(status, "   sdp_neg_bundle_only_test: negotiate failed");
        return -3030;
    }

    status = pjmedia_sdp_neg_get_active_local(neg, &active_local);
    if (status != PJ_SUCCESS)
        return -3035;

    if (active_local->media_count != 2)
        return -3040;

    if (active_local->media[1]->desc.port == 0)
        return -3050;

    return 0;
}


/* A bundle-only media is not disabled, so it must be validated as any
 * active media, i.e. it must have format and rtpmap for dynamic payload
 * type. Otherwise the offer must be rejected, instead of being negotiated
 * as if it was validated.
 */
static int sdp_neg_bundle_only_invalid_test(pj_pool_t *pool)
{
    /* Bundle-only media without rtpmap for its dynamic payload type. */
    static char no_rtpmap_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 0 RTP/AVP 96\r\n"
        "a=mid:1\r\n"
        "a=bundle-only\r\n";

    /* Bundle-only media without any format. */
    static char no_fmt_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 0 RTP/AVP\r\n"
        "a=mid:1\r\n"
        "a=bundle-only\r\n";

    static char local_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=audio 5000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 5002 RTP/AVP 96\r\n"
        "a=mid:1\r\n"
        "a=rtpmap:96 VP8/90000\r\n";

    struct {
        char        *sdp;
        unsigned     len;
        pj_status_t  exp_status;
    } offers[] = {
        { no_rtpmap_str, sizeof(no_rtpmap_str)-1, PJMEDIA_SDP_EMISSINGRTPMAP },
        { no_fmt_str,    sizeof(no_fmt_str)-1,    PJMEDIA_SDP_ENOFMT }
    };
    pjmedia_sdp_session *offer, *local;
    pjmedia_sdp_neg *neg;
    pj_status_t status;
    unsigned i;
    char b1[sizeof(no_rtpmap_str) > sizeof(no_fmt_str) ?
            sizeof(no_rtpmap_str) : sizeof(no_fmt_str)];
    char b2[sizeof(local_str)];

    pj_memcpy(b2, local_str, sizeof(local_str));
    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &local) != PJ_SUCCESS)
        return -3060;

    for (i=0; i<PJ_ARRAY_SIZE(offers); ++i) {
        pj_memcpy(b1, offers[i].sdp, offers[i].len + 1);

        if (pjmedia_sdp_parse(pool, b1, offers[i].len, &offer) != PJ_SUCCESS)
            return -3070 - i*10;

        status = pjmedia_sdp_validate2(offer, PJ_FALSE);
        if (status != offers[i].exp_status)
            return -3072 - i*10;

        status = pjmedia_sdp_neg_create_w_remote_offer(pool, local, offer,
                                                       &neg);
        if (status != offers[i].exp_status)
            return -3074 - i*10;
    }

    return 0;
}


/* A zero port media having a=bundle-only is not a bundle-only media when
 * its MID is missing or is not listed in the session level BUNDLE group,
 * so it is just an ordinary disabled media, i.e. the validation relaxations
 * still apply and it is simply rejected in the answer.
 */
static int sdp_neg_bundle_only_relaxed_test(pj_pool_t *pool)
{
    /* Zero port media with a=bundle-only, but without a=mid. */
    static char no_mid_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 0 RTP/AVP 96\r\n"
        "a=bundle-only\r\n";

    /* Zero port media with a=bundle-only and a=mid, but the MID is not
     * listed in the session level BUNDLE group.
     */
    static char no_group_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 0 RTP/AVP 96\r\n"
        "a=mid:1\r\n"
        "a=bundle-only\r\n";

    static char local_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0 1\r\n"
        "m=audio 5000 RTP/AVP 0\r\n"
        "a=mid:0\r\n"
        "m=video 5002 RTP/AVP 96\r\n"
        "a=mid:1\r\n"
        "a=rtpmap:96 VP8/90000\r\n";

    struct {
        char        *sdp;
        unsigned     len;
    } offers[] = {
        { no_mid_str,   sizeof(no_mid_str)-1 },
        { no_group_str, sizeof(no_group_str)-1 }
    };
    pjmedia_sdp_session *offer, *local;
    pjmedia_sdp_neg *neg;
    const pjmedia_sdp_session *active_local;
    pj_status_t status;
    unsigned i;
    char *b1;
    char b2[sizeof(local_str)];

    pj_memcpy(b2, local_str, sizeof(local_str));
    if (pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &local) != PJ_SUCCESS)
        return -3080;

    for (i=0; i<PJ_ARRAY_SIZE(offers); ++i) {
        b1 = (char*)pj_pool_alloc(pool, offers[i].len + 1);
        pj_memcpy(b1, offers[i].sdp, offers[i].len + 1);

        if (pjmedia_sdp_parse(pool, b1, offers[i].len, &offer) != PJ_SUCCESS)
            return -3090 - i*10;

        /* The media is not bundle-only, so the missing rtpmap for its
         * dynamic payload type must still be tolerated.
         */
        status = pjmedia_sdp_validate2(offer, PJ_FALSE);
        if (status != PJ_SUCCESS)
            return -3092 - i*10;

        status = pjmedia_sdp_neg_create_w_remote_offer(pool, local, offer,
                                                       &neg);
        if (status != PJ_SUCCESS)
            return -3094 - i*10;

        status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
        if (status != PJ_SUCCESS)
            return -3096 - i*10;

        status = pjmedia_sdp_neg_get_active_local(neg, &active_local);
        if (status != PJ_SUCCESS)
            return -3097 - i*10;

        /* The media must be rejected as any other disabled media. */
        if (active_local->media_count != 2 ||
            active_local->media[1]->desc.port != 0)
        {
            return -3098 - i*10;
        }
    }

    return 0;
}


/* A failed initial negotiation leaves the negotiator DONE with no active
 * SDP. The active SDP getters and pjmedia_sdp_neg_send_local_offer() must
 * then report PJMEDIA_SDPNEG_ENOACTIVE (not assert), and a later
 * offer/answer must still succeed.
 */
static int sdp_neg_no_active_test(pj_pool_t *pool)
{
    static char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n";

    /* Answers with a format that was not offered. */
    static char bad_answer_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 8\r\n";

    static char good_answer_str[] =
        "v=0\r\n"
        "o=- 1 2 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0\r\n";

    pjmedia_sdp_session *offer, *bad_answer, *good_answer;
    const pjmedia_sdp_session *active_local, *active_remote, *new_offer;
    pjmedia_sdp_neg *neg;
    char b1[sizeof(offer_str)], b2[sizeof(bad_answer_str)],
         b3[sizeof(good_answer_str)];

    pj_memcpy(b1, offer_str, sizeof(offer_str));
    pj_memcpy(b2, bad_answer_str, sizeof(bad_answer_str));
    pj_memcpy(b3, good_answer_str, sizeof(good_answer_str));
    if (pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1), &offer) != PJ_SUCCESS ||
        pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2), &bad_answer) !=
            PJ_SUCCESS ||
        pjmedia_sdp_parse(pool, b3, pj_ansi_strlen(b3), &good_answer) !=
            PJ_SUCCESS ||
        pjmedia_sdp_neg_create_w_local_offer(pool, offer, &neg) != PJ_SUCCESS)
    {
        return -4000;
    }

    if (pjmedia_sdp_neg_set_remote_answer(pool, neg, bad_answer) !=
            PJ_SUCCESS ||
        pjmedia_sdp_neg_negotiate(pool, neg, 0) == PJ_SUCCESS ||
        pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE)
    {
        return -4010;
    }

    if (pjmedia_sdp_neg_get_active_local(neg, &active_local) !=
            PJMEDIA_SDPNEG_ENOACTIVE ||
        pjmedia_sdp_neg_get_active_remote(neg, &active_remote) !=
            PJMEDIA_SDPNEG_ENOACTIVE)
    {
        return -4020;
    }

    if (pjmedia_sdp_neg_send_local_offer(pool, neg, &new_offer) !=
            PJMEDIA_SDPNEG_ENOACTIVE ||
        new_offer != NULL ||
        pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE)
    {
        return -4025;
    }

    if (pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0, offer) !=
            PJ_SUCCESS ||
        pjmedia_sdp_neg_set_remote_answer(pool, neg, good_answer) !=
            PJ_SUCCESS ||
        pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_local(neg, &active_local) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_remote(neg, &active_remote) != PJ_SUCCESS)
    {
        return -4030;
    }

    return 0;
}

/*
 * An offered media line with telephone-event only, which the answerer doesn't
 * support for that media: the line must be declined instead of accepted
 * without any format.
 */
static int sdp_neg_no_codec_offer_test(pj_pool_t *pool)
{
    char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "m=video 4002 RTP/AVP 101\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n";
    char local_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0\r\n"
        "m=video 5002 RTP/AVP 97\r\n"
        "a=rtpmap:97 H264/90000\r\n";
    pjmedia_sdp_session *offer, *local;
    const pjmedia_sdp_session *active;
    pjmedia_sdp_neg *neg;

    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, offer_str,
                                      pj_ansi_strlen(offer_str), &offer),
                    NULL, return -5100);
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, local_str,
                                      pj_ansi_strlen(local_str), &local),
                    NULL, return -5105);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_remote_offer(pool, local, offer,
                                                          &neg),
                    NULL, return -5110);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                    return -5115);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active), NULL,
                    return -5120);
    PJ_TEST_EQ(active->media_count, 2, NULL, return -5125);
    PJ_TEST_EQ(active->media[0]->desc.port, 5000, NULL, return -5130);
    PJ_TEST_EQ(active->media[1]->desc.port, 0, "video not declined",
               return -5135);
    PJ_TEST_GT(active->media[1]->desc.fmt_count, 0, NULL, return -5140);
    return 0;
}

/* A local offer repeating a dynamic PT's rtpmap more times than there are
 * dynamic PT numbers must not run out of them when the offer is modified,
 * with or without an active SDP. Duplicates must follow the first rtpmap,
 * but a different codec on the same PT must not be taken for one.
 */
static int sdp_neg_dup_rtpmap_test(pj_pool_t *pool)
{
    enum { DUP_CNT = 40 };
    static const char offer_hdr[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 127\r\n";
    static const char dup_rtpmap[] = "a=rtpmap:127 PCMA/8000\r\n";
    static const char *answers[] = {
        /* Answers with a format that was not offered. */
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 127\r\n"
        "a=rtpmap:127 PCMA/8000\r\n",
    };
    static const pj_bool_t nego_ok[] = { PJ_FALSE, PJ_TRUE };
    unsigned t;

    for (t = 0; t < PJ_ARRAY_SIZE(answers); ++t) {
        pjmedia_sdp_session *offer, *answer;
        const pjmedia_sdp_session *local;
        const pjmedia_sdp_media *m;
        pjmedia_sdp_neg *neg;
        pj_status_t status;
        pj_size_t len;
        char *b1, *b2;
        unsigned i;

        b1 = (char*)pj_pool_alloc(pool, sizeof(offer_hdr) +
                                        DUP_CNT * (sizeof(dup_rtpmap) - 1));
        pj_memcpy(b1, offer_hdr, sizeof(offer_hdr));
        len = sizeof(offer_hdr) - 1;
        for (i = 0; i < DUP_CNT; ++i) {
            pj_memcpy(b1 + len, dup_rtpmap, sizeof(dup_rtpmap));
            len += sizeof(dup_rtpmap) - 1;
        }
        b2 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(answers[t]) + 1);
        pj_memcpy(b2, answers[t], pj_ansi_strlen(answers[t]) + 1);

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, len, &offer), NULL,
                        return -4100);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &answer), NULL, return -4110);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer,
                                                             &neg),
                        NULL, return -4120);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                        NULL, return -4130);
        status = pjmedia_sdp_neg_negotiate(pool, neg, 0);
        PJ_TEST_EQ(status == PJ_SUCCESS, nego_ok[t], NULL, return -4140);

        PJ_TEST_SUCCESS(pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0,
                                                            offer),
                        NULL, return -4150);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_neg_local(neg, &local), NULL,
                        return -4160);

        m = local->media[0];
        PJ_TEST_EQ(m->desc.fmt_count, 1, NULL, return -4170);
        for (i = 0; i < m->attr_count; ++i) {
            pjmedia_sdp_rtpmap r;

            if (pj_strcmp2(&m->attr[i]->name, "rtpmap") != 0)
                continue;
            PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_rtpmap(m->attr[i], &r),
                            NULL, return -4180);
            PJ_TEST_EQ(pj_strcmp(&r.pt, &m->desc.fmt[0]), 0, NULL,
                       return -4190);
        }
    }

    /* Different codecs on one PT each need a PT number, more than there
     * are. The offer must still be modified, without asserting.
     */
    {
        pjmedia_sdp_session *offer, *answer;
        pjmedia_sdp_neg *neg;
        pj_size_t len, size;
        char *b1, *b2;
        unsigned i;

        size = sizeof(offer_hdr) + DUP_CNT * 32;
        b1 = (char*)pj_pool_alloc(pool, size);
        pj_memcpy(b1, offer_hdr, sizeof(offer_hdr));
        len = sizeof(offer_hdr) - 1;
        for (i = 0; i < DUP_CNT; ++i) {
            int n = pj_ansi_snprintf(b1 + len, size - len,
                                     "a=rtpmap:127 x-%u/8000\r\n", i);
            PJ_TEST_TRUE(n > 0 && (pj_size_t)n < size - len, NULL,
                         return -4197);
            len += n;
        }
        b2 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(answers[0]) + 1);
        pj_memcpy(b2, answers[0], pj_ansi_strlen(answers[0]) + 1);

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, len, &offer), NULL,
                        return -4191);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &answer), NULL, return -4192);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer,
                                                             &neg),
                        NULL, return -4193);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                        NULL, return -4194);
        PJ_TEST_TRUE(pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS,
                     NULL, return -4195);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0,
                                                            offer),
                        NULL, return -4196);
    }

    /* Duplicates of a codec that has to move must move with it: x-b
     * conflicts with x-a on PT 96 and takes PT 97, so x-c leaves PT 97,
     * also from an rtpmap spelling it 097.
     */
    {
        static const char offer_str[] =
            "v=0\r\n"
            "o=- 0 0 IN IP4 127.0.0.1\r\n"
            "s=-\r\n"
            "c=IN IP4 127.0.0.1\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 96 97\r\n"
            "a=rtpmap:96 x-a/8000\r\n"
            "a=rtpmap:96 x-b/8000\r\n"
            "a=rtpmap:97 x-c/8000\r\n"
            "a=rtpmap:097 x-c/8000\r\n";
        pjmedia_sdp_session *offer, *answer;
        const pjmedia_sdp_session *local;
        const pjmedia_sdp_media *m;
        const pjmedia_sdp_attr *a;
        pjmedia_sdp_neg *neg;
        pjmedia_sdp_rtpmap r;
        pj_str_t xc_pt = {NULL, 0};
        char *b1, *b2;
        unsigned i;

        b1 = (char*)pj_pool_alloc(pool, sizeof(offer_str));
        pj_memcpy(b1, offer_str, sizeof(offer_str));
        b2 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(answers[0]) + 1);
        pj_memcpy(b2, answers[0], pj_ansi_strlen(answers[0]) + 1);

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                          &offer), NULL, return -4200);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &answer), NULL, return -4210);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer,
                                                             &neg),
                        NULL, return -4220);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                        NULL, return -4230);
        PJ_TEST_TRUE(pjmedia_sdp_neg_negotiate(pool, neg, 0) != PJ_SUCCESS,
                     NULL, return -4240);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_modify_local_offer2(pool, neg, 0,
                                                            offer),
                        NULL, return -4250);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_neg_local(neg, &local), NULL,
                        return -4260);

        m = local->media[0];
        for (i = 0; i < m->attr_count; ++i) {
            if (pj_strcmp2(&m->attr[i]->name, "rtpmap") != 0)
                continue;
            PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_rtpmap(m->attr[i], &r),
                            NULL, return -4270);
            if (pj_strcmp2(&r.enc_name, "x-c") != 0)
                continue;
            if (xc_pt.slen == 0)
                xc_pt = r.pt;
            PJ_TEST_EQ(pj_strcmp(&r.pt, &xc_pt), 0, NULL, return -4280);
        }
        PJ_TEST_TRUE(xc_pt.slen != 0 && pj_strcmp2(&xc_pt, "97") != 0,
                     NULL, return -4290);
        for (i = 0; i < m->desc.fmt_count; ++i) {
            if (pj_strcmp(&m->desc.fmt[i], &xc_pt) == 0)
                break;
        }
        PJ_TEST_TRUE(i < m->desc.fmt_count, NULL, return -4310);
        a = pjmedia_sdp_media_find_attr2(m, "rtpmap", &xc_pt);
        PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_rtpmap(a, &r), NULL,
                        return -4320);
        PJ_TEST_EQ(pj_strcmp2(&r.enc_name, "x-c"), 0, NULL, return -4330);
    }

    /* An answer keeps the second rtpmap of the format it drops (PT 100),
     * then symmetric PT moves the negotiated speex/8000 onto PT 100 too.
     * The answer's format must still resolve to speex/8000.
     */
    {
        static const char local_str[] =
            "v=0\r\n"
            "o=- 0 0 IN IP4 127.0.0.1\r\n"
            "s=-\r\n"
            "c=IN IP4 127.0.0.1\r\n"
            "t=0 0\r\n"
            "m=audio 4000 RTP/AVP 96 100\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=rtpmap:100 speex/16000\r\n"
            "a=rtpmap:100 speex/16000\r\n";
        static const char offer_str[] =
            "v=0\r\n"
            "o=- 1 1 IN IP4 127.0.0.2\r\n"
            "s=-\r\n"
            "c=IN IP4 127.0.0.2\r\n"
            "t=0 0\r\n"
            "m=audio 5000 RTP/AVP 100\r\n"
            "a=rtpmap:100 speex/8000\r\n";
        pjmedia_sdp_session *local, *offer;
        const pjmedia_sdp_session *active;
        const pjmedia_sdp_media *m;
        const pjmedia_sdp_attr *a;
        pjmedia_sdp_neg *neg;
        pjmedia_sdp_rtpmap r;
        char *b1, *b2;

        b1 = (char*)pj_pool_alloc(pool, sizeof(local_str));
        pj_memcpy(b1, local_str, sizeof(local_str));
        b2 = (char*)pj_pool_alloc(pool, sizeof(offer_str));
        pj_memcpy(b2, offer_str, sizeof(offer_str));

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                          &local), NULL, return -4400);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &offer), NULL, return -4410);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_remote_offer(pool, local,
                                                             offer, &neg),
                        NULL, return -4420);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                        return -4430);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active), NULL,
                        return -4440);

        m = active->media[0];
        PJ_TEST_EQ(m->desc.fmt_count, 1, NULL, return -4450);
        a = pjmedia_sdp_media_find_attr2(m, "rtpmap", &m->desc.fmt[0]);
        PJ_TEST_NOT_NULL(a, NULL, return -4460);
        PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_rtpmap(a, &r), NULL,
                        return -4470);
        PJ_TEST_EQ(r.clock_rate, 8000, NULL, return -4480);
    }

    return 0;
}

/* Check that each dynamic format of a media has an rtpmap that can be
 * parsed, and that each rtpmap and fmtp has a format.
 */
static int check_fmt_attrs(const pjmedia_sdp_media *m)
{
    unsigned i, j;

    for (i = 0; i < m->desc.fmt_count; ++i) {
        const pjmedia_sdp_attr *a;
        pjmedia_sdp_rtpmap r;

        if (pj_strtoul(&m->desc.fmt[i]) < 96)
            continue;
        a = pjmedia_sdp_media_find_attr2(m, "rtpmap", &m->desc.fmt[i]);
        PJ_TEST_NOT_NULL(a, NULL, return -4700);
        PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_rtpmap(a, &r), NULL,
                        return -4705);
    }

    for (i = 0; i < m->attr_count; ++i) {
        const pjmedia_sdp_attr *a = m->attr[i];

        if (pj_strcmp2(&a->name, "rtpmap") != 0 &&
            pj_strcmp2(&a->name, "fmtp") != 0)
        {
            continue;
        }
        for (j = 0; j < m->desc.fmt_count; ++j) {
            if (pj_strtoul(&m->desc.fmt[j]) == pj_strtoul(&a->value))
                break;
        }
        PJ_TEST_LT(j, m->desc.fmt_count, NULL, return -4710);
    }

    return 0;
}

/* A local SDP repeating a dynamic PT, answering an offer of that PT, must
 * give an answer that keeps the PT's rtpmap and fmtp, renumbered to the
 * offer's PT as a whole and parseable, so that a later re-offer of it can
 * be negotiated.
 */
static int sdp_neg_dup_dyn_pt_answerer_test(pj_pool_t *pool)
{
    static const struct {
        const char *local;
        const char *remote;
        const char *pt;
        const char *enc_name;
        pj_bool_t multi;
    } tests[] = {
        {
            "m=audio 4000 RTP/AVP 0 96 96\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n",
            "m=audio 5000 RTP/AVP 96\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n",
            "96", "speex"
        },
        /* Answered with the matched codec only, not another codec on the
         * same PT, also when the PT is not renumbered
         */
        {
            "m=audio 4000 RTP/AVP 0 96 96\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n"
            "a=rtpmap:96 speex/16000\r\n",
            "m=audio 5000 RTP/AVP 96\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n",
            "96", "speex"
        },
#if PJMEDIA_SDP_NEG_ANSWER_SYMMETRIC_PT
        /* A local PT spelled two ways is answered once, with multiple
         * codecs too
         */
        {
            "m=audio 4000 RTP/AVP 0 96 096\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n",
            "m=audio 5000 RTP/AVP 98 97\r\n"
            "a=rtpmap:98 speex/8000\r\n"
            "a=fmtp:98 vbr=on\r\n"
            "a=rtpmap:97 speex/8000\r\n"
            "a=fmtp:97 vbr=on\r\n",
            "98", "speex", PJ_TRUE
        },
        /* Renumbered to the offer's PT from a differently spelled one */
        {
            "m=audio 4000 RTP/AVP 0 096 96\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n",
            "m=audio 5000 RTP/AVP 100\r\n"
            "a=rtpmap:100 speex/8000\r\n"
            "a=fmtp:100 vbr=on\r\n",
            "100", "speex"
        },
        /* Renumbered with every rtpmap and fmtp of the PT */
        {
            "m=audio 4000 RTP/AVP 0 102 102\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:102 telephone-event/8000\r\n"
            "a=fmtp:102 0-15\r\n"
            "a=rtpmap:102 telephone-event/8000\r\n"
            "a=fmtp:102 0-15\r\n",
            "m=audio 5000 RTP/AVP 0 101\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:101 telephone-event/8000\r\n"
            "a=fmtp:101 0-15\r\n",
            "101", "telephone-event"
        },
        /* Renumbered with the matched codec only, not another codec on
         * the same PT
         */
        {
            "m=audio 4000 RTP/AVP 0 96 96\r\n"
            "a=rtpmap:0 PCMU/8000\r\n"
            "a=rtpmap:96 speex/8000\r\n"
            "a=fmtp:96 vbr=on\r\n"
            "a=rtpmap:96 speex/16000\r\n",
            "m=audio 5000 RTP/AVP 100\r\n"
            "a=rtpmap:100 speex/8000\r\n"
            "a=fmtp:100 vbr=on\r\n",
            "100", "speex"
        },
#endif
    };
    static const char local_hdr[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n";
    static const char remote_hdr[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n";
    unsigned t;

    for (t = 0; t < PJ_ARRAY_SIZE(tests); ++t) {
        int prefer_remote;

        for (prefer_remote = 0; prefer_remote < 2; ++prefer_remote) {
            pjmedia_sdp_session *local, *offer, *answer;
            const pjmedia_sdp_session *active, *reoffer;
            const pjmedia_sdp_media *m;
            const pjmedia_sdp_attr *a;
            pjmedia_sdp_rtpmap r;
            pjmedia_sdp_fmtp f;
            pjmedia_sdp_neg *neg;
            const pj_str_t pt = pj_str((char*)tests[t].pt);
            char *b1, *b2, *b3;
            pj_size_t len;
            unsigned i, n;
            int rc;

            len = sizeof(local_hdr) + pj_ansi_strlen(tests[t].local);
            b1 = (char*)pj_pool_alloc(pool, len);
            pj_ansi_snprintf(b1, len, "%s%s", local_hdr, tests[t].local);
            len = sizeof(remote_hdr) + pj_ansi_strlen(tests[t].remote);
            b2 = (char*)pj_pool_alloc(pool, len);
            pj_ansi_snprintf(b2, len, "%s%s", remote_hdr, tests[t].remote);
            b3 = (char*)pj_pool_alloc(pool, len);
            pj_memcpy(b3, b2, len);

            PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                              &local), NULL, return -4800);
            PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                              &offer), NULL, return -4805);
            PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b3, pj_ansi_strlen(b3),
                                              &answer), NULL, return -4810);
            PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_remote_offer(pool,
                                                                  local,
                                                                  offer,
                                                                  &neg),
                            NULL, return -4815);
            pjmedia_sdp_neg_set_answer_multiple_codecs(neg, tests[t].multi);
            pjmedia_sdp_neg_set_prefer_remote_codec_order(neg,
                                                          prefer_remote);
            PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                            return -4820);
            PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active),
                            NULL, return -4825);

            m = active->media[0];
            PJ_TEST_GT(m->desc.fmt_count, 0, NULL, return -4830);
            rc = check_fmt_attrs(m);
            if (rc != 0)
                return rc;

            /* The first rtpmap of the codec has the offer's PT. */
            for (i = 0; i < m->attr_count; ++i) {
                if (pj_strcmp2(&m->attr[i]->name, "rtpmap") != 0)
                    continue;
                PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_rtpmap(m->attr[i], &r),
                                NULL, return -4835);
                if (pj_strcmp2(&r.enc_name, tests[t].enc_name) == 0)
                    break;
            }
            PJ_TEST_LT(i, m->attr_count, NULL, return -4840);
            PJ_TEST_EQ(pj_strcmp(&r.pt, &pt), 0, NULL, return -4845);
            PJ_TEST_EQ(r.clock_rate, 8000, NULL, return -4850);
            for (i = 0, n = 0; i < m->desc.fmt_count; ++i) {
                if (pj_strcmp(&m->desc.fmt[i], &pt) == 0)
                    ++n;
            }
            PJ_TEST_EQ(n, 1, NULL, return -4852);

            a = pjmedia_sdp_media_find_attr2(m, "fmtp", &pt);
            PJ_TEST_NOT_NULL(a, NULL, return -4855);
            PJ_TEST_SUCCESS(pjmedia_sdp_attr_get_fmtp(a, &f), NULL,
                            return -4860);
            PJ_TEST_EQ(pj_strcmp(&f.fmt, &pt), 0, NULL, return -4865);

            PJ_TEST_SUCCESS(pjmedia_sdp_neg_send_local_offer(pool, neg,
                                                             &reoffer),
                            NULL, return -4870);
            PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg,
                                                              answer),
                            NULL, return -4875);
            PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                            return -4880);
        }
    }

    return 0;
}

/* Formats repeated in a local offer and matched by the answer, or
 * repeated in the answer, must not make either active SDP lose the
 * telephone-event, its rtpmap or its fmtp, nor keep an rtpmap or fmtp of
 * a removed PT.
 */
static int sdp_neg_dup_dyn_pt_te_test(pj_pool_t *pool)
{
    static const char *offers[] = {
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 96 96 97 97 101\r\n"
        "a=rtpmap:96 speex/8000\r\n"
        "a=rtpmap:97 speex/16000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0 0 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 96 97 101\r\n"
        "a=rtpmap:96 speex/8000\r\n"
        "a=rtpmap:97 speex/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",
    };
    static const char *answers[] = {
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 97 101\r\n"
        "a=rtpmap:97 speex/16000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0 101 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0 102 102 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:102 telephone-event/16000\r\n"
        "a=fmtp:102 0-15\r\n"
        "a=rtpmap:102 telephone-event/16000\r\n"
        "a=fmtp:102 0-15\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 96 101\r\n"
        "a=rtpmap:96 speex/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n",
    };
    const pj_str_t te_pt = { "101", 3 };
    unsigned t;

    for (t = 0; t < PJ_ARRAY_SIZE(offers); ++t) {
        pjmedia_sdp_session *offer, *answer;
        const pjmedia_sdp_session *active[2];
        pjmedia_sdp_neg *neg;
        char *b1, *b2;
        unsigned s;
        int rc;

        b1 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(offers[t]) + 1);
        pj_memcpy(b1, offers[t], pj_ansi_strlen(offers[t]) + 1);
        b2 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(answers[t]) + 1);
        pj_memcpy(b2, answers[t], pj_ansi_strlen(answers[t]) + 1);

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                          &offer), NULL, return -4600);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &answer), NULL, return -4610);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer,
                                                             &neg),
                        NULL, return -4620);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                        NULL, return -4630);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                        return -4640);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active[0]),
                        NULL, return -4650);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_remote(neg, &active[1]),
                        NULL, return -4660);

        for (s = 0; s < 2; ++s) {
            const pjmedia_sdp_media *m = active[s]->media[0];
            unsigned i;

            for (i = 0; i < m->desc.fmt_count; ++i) {
                if (pj_strcmp(&m->desc.fmt[i], &te_pt) == 0)
                    break;
            }
            PJ_TEST_LT(i, m->desc.fmt_count, NULL, return -4670);
            PJ_TEST_NOT_NULL(pjmedia_sdp_media_find_attr2(m, "fmtp",
                                                          &te_pt),
                             NULL, return -4680);
            rc = check_fmt_attrs(m);
            if (rc != 0)
                return rc;
        }
    }

    return 0;
}

/* An answer format whose rtpmap can't be parsed must not be matched, so
 * that no active SDP keeps a dynamic format without a valid rtpmap.
 */
static int sdp_neg_bad_rtpmap_answer_test(pj_pool_t *pool)
{
    static const char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 96 0 101\r\n"
        "a=rtpmap:96 speex/8000\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000\r\n"
        "a=fmtp:101 0-15\r\n";
    static const char *answers[] = {
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0 101\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:101 telephone-event/8000/\r\n"
        "a=fmtp:101 0-15\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 96 0\r\n"
        "a=rtpmap:96 speex/8000/\r\n"
        "a=rtpmap:0 PCMU/8000\r\n",
    };
    unsigned t;

    for (t = 0; t < PJ_ARRAY_SIZE(answers); ++t) {
        pjmedia_sdp_session *offer, *answer;
        const pjmedia_sdp_session *active[2];
        pjmedia_sdp_neg *neg;
        char *b1, *b2;
        unsigned s;
        int rc;

        b1 = (char*)pj_pool_alloc(pool, sizeof(offer_str));
        pj_memcpy(b1, offer_str, sizeof(offer_str));
        b2 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(answers[t]) + 1);
        pj_memcpy(b2, answers[t], pj_ansi_strlen(answers[t]) + 1);

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                          &offer), NULL, return -4900);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &answer), NULL, return -4905);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer,
                                                             &neg),
                        NULL, return -4910);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                        NULL, return -4915);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                        return -4920);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active[0]),
                        NULL, return -4925);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_remote(neg, &active[1]),
                        NULL, return -4930);

        for (s = 0; s < 2; ++s) {
            PJ_TEST_GT(active[s]->media[0]->desc.fmt_count, 0, NULL,
                       return -4935);
            rc = check_fmt_attrs(active[s]->media[0]);
            if (rc != 0)
                return rc;
        }
    }

    return 0;
}

/* A local offer repeating a dynamic PT in the m= line, spelled two ways,
 * must be negotiated whether or not the answer has a match for it,
 * keeping the rtpmap and fmtp of a matched PT and removing those of an
 * unmatched one.
 */
static int sdp_neg_dup_dyn_pt_test(pj_pool_t *pool)
{
    static const char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0 96 096\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "a=rtpmap:96 speex/8000\r\n"
        "a=fmtp:96 vbr=on\r\n";
    static const char *answers[] = {
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n",

        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 96\r\n"
        "a=rtpmap:96 speex/8000\r\n",
    };
    unsigned t;
    int rc;

    for (t = 0; t < PJ_ARRAY_SIZE(answers); ++t) {
        pjmedia_sdp_session *offer, *answer;
        const pjmedia_sdp_session *active;
        const pjmedia_sdp_media *m;
        pjmedia_sdp_neg *neg;
        char *b1, *b2;
        unsigned i;

        b1 = (char*)pj_pool_alloc(pool, sizeof(offer_str));
        pj_memcpy(b1, offer_str, sizeof(offer_str));
        b2 = (char*)pj_pool_alloc(pool, pj_ansi_strlen(answers[t]) + 1);
        pj_memcpy(b2, answers[t], pj_ansi_strlen(answers[t]) + 1);

        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b1, pj_ansi_strlen(b1),
                                          &offer), NULL, return -4500);
        PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, b2, pj_ansi_strlen(b2),
                                          &answer), NULL, return -4510);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer,
                                                             &neg),
                        NULL, return -4520);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                        NULL, return -4530);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                        return -4540);
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &active), NULL,
                        return -4550);

        m = active->media[0];
        PJ_TEST_GT(m->desc.fmt_count, 0, NULL, return -4560);
        for (i = 0; i < m->desc.fmt_count; ++i) {
            if (pj_strtoul(&m->desc.fmt[i]) < 96) {
                PJ_TEST_EQ(t, 0, NULL, return -4570);
                continue;
            }
            PJ_TEST_EQ(t, 1, NULL, return -4580);
            PJ_TEST_NOT_NULL(pjmedia_sdp_media_find_attr2(m, "fmtp",
                                                          &m->desc.fmt[i]),
                             NULL, return -4590);
        }
        rc = check_fmt_attrs(m);
        if (rc != 0)
            return rc;
    }

    rc = sdp_neg_dup_dyn_pt_te_test(pool);
    if (rc != 0)
        return rc;

    return sdp_neg_dup_dyn_pt_answerer_test(pool);
}

/*
 * An answer that leaves out a media line of the offer: the lines after it
 * must still be paired with the lines they were negotiated with.
 */
static int sdp_neg_missing_answer_media_test(pj_pool_t *pool)
{
    char offer_str[] =
        "v=0\r\n"
        "o=- 0 0 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "m=video 4002 RTP/AVP 34\r\n"
        "m=audio 4004 RTP/AVP 8\r\n";
    char answer_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.2\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.2\r\n"
        "t=0 0\r\n"
        "m=audio 5000 RTP/AVP 0\r\n"
        "m=audio 5004 RTP/AVP 0 8\r\n";
    pjmedia_sdp_session *offer, *answer;
    const pjmedia_sdp_session *local, *remote;
    pjmedia_sdp_neg *neg;

    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, offer_str,
                                      pj_ansi_strlen(offer_str), &offer),
                    NULL, return -5000);
    PJ_TEST_SUCCESS(pjmedia_sdp_parse(pool, answer_str,
                                      pj_ansi_strlen(answer_str), &answer),
                    NULL, return -5005);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_create_w_local_offer(pool, offer, &neg),
                    NULL, return -5010);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_set_remote_answer(pool, neg, answer),
                    NULL, return -5015);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_negotiate(pool, neg, 0), NULL,
                    return -5020);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(neg, &local), NULL,
                    return -5025);
    PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_remote(neg, &remote), NULL,
                    return -5030);

    PJ_TEST_EQ(local->media_count, 3, NULL, return -5035);
    PJ_TEST_EQ(remote->media_count, 3, NULL, return -5040);
    PJ_TEST_EQ(local->media[1]->desc.port, 0, NULL, return -5045);
    PJ_TEST_EQ(remote->media[1]->desc.port, 0, NULL, return -5050);
    PJ_TEST_EQ(pj_strcmp2(&remote->media[1]->desc.media, "video"), 0, NULL,
               return -5055);
    PJ_TEST_EQ(local->media[2]->desc.port, 4004, NULL, return -5060);
    PJ_TEST_EQ(remote->media[2]->desc.port, 5004, NULL, return -5065);

    /* Only the common format is left in both */
    PJ_TEST_EQ(remote->media[2]->desc.fmt_count, 1, NULL, return -5070);
    PJ_TEST_EQ(pj_strcmp2(&remote->media[2]->desc.fmt[0], "8"), 0, NULL,
               return -5075);
    return 0;
}

/* Matching AMR octet-align modifies the answer. It must not write past the
 * attribute array, nor toggle an octet-align without a value.
 */
static int sdp_neg_amr_modify_answer_test(pj_pool_t *pool)
{
    const pj_str_t rtpmap = { "96 AMR/8000", 11 };
    const pj_str_t offer_fmtp = { "96 octet-align=1", 16 };
    const pj_str_t empty_fmtp = { "96 octet-align=", 15 };
    unsigned free_cnt;
    pjmedia_sdp_media *offer, *answer;
    pjmedia_sdp_attr *a;

    offer = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
    offer->desc.fmt[offer->desc.fmt_count++] = pj_str("96");
    pjmedia_sdp_media_add_attr(offer,
                    pjmedia_sdp_attr_create(pool, "rtpmap", &rtpmap));
    pjmedia_sdp_media_add_attr(offer,
                    pjmedia_sdp_attr_create(pool, "fmtp", &offer_fmtp));

    for (free_cnt = 0; free_cnt < 2; ++free_cnt) {
        answer = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
        answer->desc.fmt[answer->desc.fmt_count++] = pj_str("96");
        pjmedia_sdp_media_add_attr(answer,
                        pjmedia_sdp_attr_create(pool, "rtpmap", &rtpmap));
        while (answer->attr_count < PJMEDIA_MAX_SDP_ATTR - free_cnt) {
            pjmedia_sdp_media_add_attr(answer,
                        pjmedia_sdp_attr_create(pool, "x", NULL));
        }

        PJ_TEST_EQ(pjmedia_codec_amr_match_sdp(pool, offer, 0, answer, 0,
                            PJMEDIA_SDP_NEG_FMT_MATCH_ALLOW_MODIFY_ANSWER),
                   free_cnt ? PJ_SUCCESS : PJ_ETOOMANY, NULL, return -10);
        PJ_TEST_EQ(answer->attr_count, PJMEDIA_MAX_SDP_ATTR, NULL,
                   return -20);
    }

    answer = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
    answer->desc.fmt[answer->desc.fmt_count++] = pj_str("96");
    a = pjmedia_sdp_attr_create(pool, "fmtp", &empty_fmtp);
    pjmedia_sdp_media_add_attr(answer, a);
    PJ_TEST_EQ(pjmedia_codec_amr_match_sdp(pool, offer, 0, answer, 0,
                            PJMEDIA_SDP_NEG_FMT_MATCH_ALLOW_MODIFY_ANSWER),
               PJMEDIA_SDP_EINFMTP, NULL, return -30);
    PJ_TEST_EQ(a->value.ptr[a->value.slen], '\0', NULL, return -40);

    return 0;
}

int sdp_neg_test()
{
    unsigned i;
    int status;

    for (i=START_TEST; i<PJ_ARRAY_SIZE(test); ++i) {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_test", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE,"  test %d: %s", i, test[i].title));
        status = perform_test(pool, i);

        pj_pool_release(pool);

        if (status != 0) {
            return status;
        }
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_pt_repr", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_static_pt_repr_test"));
        status = sdp_neg_static_pt_repr_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_dup_fmt", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_dup_fmt_test"));
        status = sdp_neg_dup_fmt_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_dup_enc", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_dup_enc_name_test"));
        status = sdp_neg_dup_enc_name_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_passthrough", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_passthrough_test"));
        status = sdp_neg_passthrough_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_bundle", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_bundle_only_test"));
        status = sdp_neg_bundle_only_test(pool);
        if (status == 0) {
            PJ_LOG(3,(THIS_FILE, "  sdp_neg_bundle_only_invalid_test"));
            status = sdp_neg_bundle_only_invalid_test(pool);
        }
        if (status == 0) {
            PJ_LOG(3,(THIS_FILE, "  sdp_neg_bundle_only_relaxed_test"));
            status = sdp_neg_bundle_only_relaxed_test(pool);
        }
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_strict_val", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_strict_validate_test"));
        status = sdp_neg_strict_validate_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_no_active", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_no_active_test"));
        status = sdp_neg_no_active_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_no_codec_off", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_no_codec_offer_test"));
        status = sdp_neg_no_codec_offer_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_dup_rtpmap", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_dup_rtpmap_test"));
        status = sdp_neg_dup_rtpmap_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_dup_dyn_pt", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_dup_dyn_pt_test"));
        status = sdp_neg_dup_dyn_pt_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_bad_rtpmap", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_bad_rtpmap_answer_test"));
        status = sdp_neg_bad_rtpmap_answer_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_missing_answ", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_missing_answer_media_test"));
        status = sdp_neg_missing_answer_media_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    {
        pj_pool_t *pool;

        pool = pj_pool_create(mem, "sdp_neg_amr_modify", 4000, 4000, NULL);
        if (!pool)
            return PJ_ENOMEM;

        PJ_LOG(3,(THIS_FILE, "  sdp_neg_amr_modify_answer_test"));
        status = sdp_neg_amr_modify_answer_test(pool);
        pj_pool_release(pool);

        if (status != 0)
            return status;
    }

    return 0;
}
