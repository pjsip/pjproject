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

/*
 * pjsua-level regression tests for the call media-count bounds checks that
 * prevent overflowing the fixed-size per-call media arrays
 * (pjsua_call.media[PJSUA_MAX_CALL_MEDIA]), RFC2543 call hold on an SDP
 * that carries no connection line, and the "smart media update" comparison
 * that decides whether a renegotiation has to restart a running stream.
 *
 * Scenarios covered:
 *   1. Outgoing pjsua_call_make_call() rejects a call setting whose media
 *      count exceeds PJSUA_MAX_CALL_MEDIA (per-field and combined-sum),
 *      returning PJ_ETOOMANY, while a setting exactly at the limit is
 *      accepted.
 *   2. Incoming pjsua_call_answer2() rejects an over-limit setting with
 *      PJ_ETOOMANY on the first answer, then accepts a valid one.
 *   3. A re-INVITE that keeps existing (retained) m-lines and appends new
 *      media of a different type is rejected with PJ_ETOOMANY when the
 *      resulting count would overflow, even though the requested setting
 *      alone is within the limit (apply_call_setting() accepts it). This is
 *      the reinit/reoffer path in pjsua_media_channel_init().
 *   4. RFC2543 call hold (PJSUA_CALL_HOLD_TYPE_RFC2543) of a call whose local
 *      SDP has neither a session-level nor a media-level connection line:
 *      modify_sdp_of_call_hold() must create one to hold the 0.0.0.0 address
 *      instead of dereferencing NULL.
 *   5. A no-op re-INVITE on a call whose remote m= line advertises
 *      a=rtcp-mux, while the account leaves enable_rtcp_mux disabled, must
 *      NOT tear down and recreate the audio stream.
 *   6. Narrowing the media direction while answering a re-INVITE (via
 *      PJSUA_CALL_SET_MEDIA_DIR in on_call_rx_reinvite) must actually restart
 *      the running stream, so the live stream's direction and the direction
 *      reported by pjsua_call_get_info() agree.
 *   7. An initial offerless INVITE can be answered with an application SDP
 *      offer, followed by the SDP answer in ACK, synchronously or deferred.
 *      An offer in an unreliable 183 is rejected without changing call state.
 *   8. An offerless re-INVITE can receive a late SDP offer in the 2xx response
 *      and complete negotiation with the SDP answer in ACK, synchronously or
 *      deferred. A supplied sendonly offer must survive in the callee's local
 *      and caller's remote SDP instead of falling back to the active offer.
 *   9. An application-supplied initial local offer must match the prepared
 *      media slots and must not mutate call state when rejected.
 *  10. Supplying SDP with a final error response must not change call state
 *      or prevent subsequent re-INVITEs.
 *  11. A 200 sent from the EARLY state callback, i.e. while the reliable
 *      180 that triggered the callback is being sent, must stop the
 *      retransmission of that 180, also while the ACK is late.
 *  12. A video keyframe-missing event must not make the media event thread
 *      wait for PJSUA_LOCK: a thread holding it may be unsubscribing from
 *      media events (e.g. to destroy a video stream), which waits for the
 *      running event callback.
 *
 * Scenarios 5 and 6 are two symptoms of one defect: apply_med_update() derives
 * the stream info from the negotiated SDP, then adjusts it (RTCP mux off when
 * not enabled locally, direction narrowed to the configured default). If the
 * copy handed to is_media_changed() is taken before those adjustments, the
 * comparison runs against values that never reach the stream. Scenario 5 is
 * the false-positive half (a restart that should not happen), scenario 6 the
 * false-negative half (a restart that must happen but does not).
 *
 * The over-limit settings are rejected before any media is instantiated, so
 * the tests use text media (txt_cnt) as the "second" media type: this keeps
 * the tests independent of whether video is compiled in, and no text media
 * is ever actually created (the settings are rejected first).
 */

#include "test.h"
#include <pjsua-lib/pjsua.h>
#include <pjsua-lib/pjsua_internal.h>
#include <pjsip.h>
#include <pjlib.h>
#include <stdlib.h>

#define THIS_FILE   "pjsua_call_test.c"

/* UDPTL ports used by the app-managed T.38 test: the port the (simulated)
 * gateway offers, and the different one the answering app terminates on.
 */
#define OFFER_UDPTL_PORT    4000
#define APP_UDPTL_PORT      4002

/* SIP user for the loopback account. */
#define TEST_USER   "pjsua-call-test"

#define TEST_TIMEOUT_MSEC                8000
#define TEST_POLL_MSEC                     50
#define MEDIA_SETTLE_MSEC                 500
#define IOQUEUE_CLEANUP_MARGIN_MSEC       200

static const char app_managed_audio_sdp[] =
    "v=0\r\n"
    "o=- 1 1 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "c=IN IP4 127.0.0.1\r\n"
    "t=0 0\r\n"
    "m=audio 4000 RTP/AVP 0\r\n";

static const char app_managed_audio_reoffer_sdp[] =
    "v=0\r\n"
    "o=- 1 2 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "c=IN IP4 127.0.0.1\r\n"
    "t=0 0\r\n"
    "m=audio 4002 RTP/AVP 0\r\n";

static const char app_managed_two_audio_sdp[] =
    "v=0\r\n"
    "o=- 1 1 IN IP4 127.0.0.1\r\n"
    "s=-\r\n"
    "c=IN IP4 127.0.0.1\r\n"
    "t=0 0\r\n"
    "m=audio 4000 RTP/AVP 0\r\n"
    "m=audio 4002 RTP/AVP 0\r\n";


/* pjmedia globals (defined in endpoint.c; config.h only doc-comments them). */
extern pj_bool_t pjmedia_add_rtpmap_for_static_pt;
extern pj_bool_t pjmedia_add_bandwidth_tias_in_sdp;

/*****************************************************************************
 * Message size saver
 *
 * The tests in this file check what happens when you try to establish calls
 * with the maximum number of media allowed.
 * With the defaults that are currently in place,
 * this causes INVITE messages to become so large that they exceed
 * the default max packet length (PJSIP_MAX_PKT_LEN)
 * which causes wrong failures.
 * We tweak the library settings here to bring down the payload size
 * and restore the settings after the tests so we don't affect other tests.
 *****************************************************************************/
typedef struct msg_size_saved
{
    pj_bool_t        disable_tcp_switch;
    pj_bool_t        compact_form;
    pj_bool_t        rtpmap_static;
    pj_bool_t        bandw_tias;
    pj_bool_t        tel_event;
    pjsua_codec_info codecs[PJMEDIA_CODEC_MGR_MAX_CODECS];
    unsigned         codec_count;
} msg_size_saved;

/* Tweak library settings in order to bring down payload size */
static void minimize_msg_size(msg_size_saved *sv)
{
    pjmedia_endpt *pjendpt = pjsua_get_pjmedia_endpt();
    const pj_bool_t no = PJ_FALSE;
    const pj_str_t all = pj_str("*");
    const pj_str_t pcmu = pj_str("PCMU/8000");

    /* get the current settings... */
    sv->disable_tcp_switch  = pjsip_cfg()->endpt.disable_tcp_switch;
    sv->compact_form        = pjsip_cfg()->endpt.use_compact_form;
    sv->rtpmap_static       = pjmedia_add_rtpmap_for_static_pt;
    sv->bandw_tias          = pjmedia_add_bandwidth_tias_in_sdp;
    pjmedia_endpt_get_flag(pjendpt, PJMEDIA_ENDPT_HAS_TELEPHONE_EVENT_FLAG,
                           &sv->tel_event);
    sv->codec_count = PJ_ARRAY_SIZE(sv->codecs);
    if (pjsua_enum_codecs(sv->codecs, &sv->codec_count) != PJ_SUCCESS)
        sv->codec_count = 0;

    /* apply settings */
    pjsip_cfg()->endpt.disable_tcp_switch   = PJ_TRUE;
    pjsip_cfg()->endpt.use_compact_form     = PJ_TRUE;
    pjmedia_add_rtpmap_for_static_pt        = PJ_FALSE;
    pjmedia_add_bandwidth_tias_in_sdp       = PJ_FALSE;
    pjmedia_endpt_set_flag(pjendpt, PJMEDIA_ENDPT_HAS_TELEPHONE_EVENT_FLAG, &no);
    /* codec wise, we'll disable everything and allow only PCMU */
    pjsua_codec_set_priority(&all,  PJMEDIA_CODEC_PRIO_DISABLED);
    pjsua_codec_set_priority(&pcmu, PJMEDIA_CODEC_PRIO_HIGHEST);
}

/* Restore original settings, so other tests are not affected */
static void restore_msg_size(const msg_size_saved *sv)
{
    pjmedia_endpt *pjendpt = pjsua_get_pjmedia_endpt();
    unsigned i;
    pjsip_cfg()->endpt.disable_tcp_switch   = sv->disable_tcp_switch;
    pjsip_cfg()->endpt.use_compact_form     = sv->compact_form;
    pjmedia_add_rtpmap_for_static_pt        = sv->rtpmap_static;
    pjmedia_add_bandwidth_tias_in_sdp       = sv->bandw_tias;
    pjmedia_endpt_set_flag(pjendpt, PJMEDIA_ENDPT_HAS_TELEPHONE_EVENT_FLAG,
                           &sv->tel_event);
    for (i = 0; i < sv->codec_count; ++i) {
        pjsua_codec_set_priority(&sv->codecs[i].codec_id,
                                 sv->codecs[i].priority);
    }
}

/*****************************************************************************
 * Shared test state
 *****************************************************************************/

static struct
{
    pjsua_acc_id  acc_id;
    char          self_uri[128];
    /* Result recorded by on_incoming_call when it probes answer2 with an
     * over-limit setting. Initialized to PJ_SUCCESS (an unexpected value)
     * so the main flow can detect the callback actually ran. */
    pj_status_t   answer2_overlimit_status;
    pj_bool_t     incoming_seen;
    pj_bool_t     idle_sound_ringing;
    pj_atomic_t  *idle_sound_frames;
    pj_bool_t     early_update_armed;
    int           early_update_code;
    pj_bool_t     rejected_seen;
    int           rejected_code;
    pj_ssize_t    rejected_local_slen;
    pj_ssize_t    rejected_remote_slen;
    /* Incoming (callee) leg of the most recent self-call. */
    pjsua_call_id incoming_call_id;
    pj_bool_t     initial_app_managed_armed;
    pj_bool_t     initial_app_managed_seen;
    pj_bool_t     initial_app_managed_remote_offer;
    pj_status_t   initial_app_managed_plain_status;
    pj_status_t   initial_app_managed_progress_status;
    pj_status_t   initial_app_managed_invalid_status;
    pj_status_t   initial_app_managed_oversize_status;
    pj_status_t   initial_app_managed_answer_status;
    int           initial_app_managed_mismatch_result;
    pj_bool_t     first_class_offer_armed;
    pjsua_call_id first_class_offer_caller;
    pjsua_call_id first_class_offer_callee;
    pj_status_t   first_class_set_status;
    unsigned      first_class_offer_count;
    int           first_class_reinv_code;
    int           first_class_update_code;
    unsigned      first_class_expected_port;
    pj_bool_t     offerless_reinv_armed;
    pj_bool_t     offerless_reinv_seen;
    pj_status_t   offerless_reinv_set_status;
    pjsip_status_code managed_reinv_response;
    int           managed_refer_code;
    pj_bool_t     async_sdp_armed;
    pjsua_call_id async_sdp_callee;
    pj_pool_t    *async_sdp_pool;
    pjmedia_sdp_session *async_sdp_answer;
    unsigned      async_sdp_count;
    pj_bool_t     update_reinvite_armed;
    pj_bool_t     update_reinvite_seen;
    pjsua_call_id update_reinvite_caller;
    pj_status_t   update_reinvite_status;
    pj_bool_t     late_offer_armed;
    pj_bool_t     skip_answer2_overlimit_probe;
    pjmedia_sdp_session *late_offer_sdp;
    pjsua_call_id late_offer_caller;
    unsigned      late_offer_initial_med_cnt;
    pj_status_t   late_offer_answer_status;
    pj_status_t   late_offer_ack_status;
    pj_bool_t     late_offer_ack_seen;
    pj_status_t   late_offer_cross_call_ack_status;
    pj_bool_t     late_offer_async_answer;
    pj_bool_t     late_offer_async_ack;
    pjmedia_sdp_session *late_offer_ack_sdp;
    int           late_offer_ack_cseq;
    pj_bool_t     late_offer_reinvite_armed;
    pjsua_call_id late_offer_reinvite_callee;
    pj_bool_t     late_offer_reinvite_seen;
    pj_bool_t     late_offer_fail_answer;
    pj_bool_t     late_offer_answer_failed;
    /* When set, on_call_sdp_created appends an m=application line to the
     * local SDP offer, so the peer establishes a call holding a media slot
     * whose type is neither audio, video nor text. */
    pj_bool_t     inject_app_mline;
    /* When set, on_call_sdp_created removes every connection line (session
     * and media level) from the local offer created for strip_conn_call_id,
     * so the call-hold SDP modification runs on an SDP with no c= line. */
    pj_bool_t     strip_conn_in_offer;
    pjsua_call_id strip_conn_call_id;
    /* Recorded by on_call_rx_offer while expect_hold_offer is set: whether
     * the offer received by the peer leg was seen at all, and whether every
     * m= line in it resolves to a connection line holding 0.0.0.0. */
    pj_bool_t     expect_hold_offer;
    pj_bool_t     hold_offer_seen;
    pj_bool_t     hold_offer_conn_ok;

    /* ---- smart-media-update tests (scenarios 5 and 6) ---- */

    /* When set, on_call_sdp_created adds a=rtcp-mux to every m= line of every
     * local SDP it creates, offers and answers alike. Since the tests place
     * loopback calls, whatever we emit is also what the peer leg parses as
     * the remote SDP, which is the only thing stream_info_from_sdp() looks at
     * when it sets pjmedia_stream_info.rtcp_mux. */
    pj_bool_t     inject_rtcp_mux;
    /* Set by on_call_rx_offer when it sees a re-INVITE offer that really
     * carries a=rtcp-mux, i.e. proof the attribute survived to the peer. */
    pj_bool_t     rx_offer_had_rtcp_mux;
    /* When set, on_call_sdp_created alters the DTLS fingerprint of every
     * offer, so it no longer matches the certificate of the offerer. */
    pj_bool_t     tamper_dtls_fprint;

    /* Per-call audio stream lifecycle counters, maintained by
     * on_stream_created2()/on_stream_destroyed(). A stream restart shows up
     * as one extra destroy plus one extra create on the affected leg. */
    unsigned      strm_created[PJSUA_MAX_CALLS];
    unsigned      strm_destroyed[PJSUA_MAX_CALLS];
    /* Per-call count of completed media updates (on_call_media_state), used
     * to wait for a renegotiation to finish without sleeping. */
    unsigned      med_state_cnt[PJSUA_MAX_CALLS];
    unsigned      med_state_target;

    /* When armed, on_call_rx_reinvite takes over answering the re-INVITE on
     * narrow_dir_call_id and requests a receive-only media direction. */
    pj_bool_t     narrow_dir_armed;
    pjsua_call_id narrow_dir_call_id;
    pj_bool_t     narrow_dir_reinvite_seen;

    /* ---- media not managed by pjsua (T.38) ---- */

    /* When armed, on_call_sdp_created turns the first m= line of every offer
     * created on app_med_caller into T.38 (image/udptl), on_call_rx_reinvite
     * on app_med_callee records the offer and, if app_med_take_over is set,
     * defers the answer to the test, and on_call_tsx_state records the final
     * status of the re-INVITE transaction on app_med_caller. */
    pj_bool_t     app_med_armed;
    pj_bool_t     app_med_take_over;
    pjsua_call_id app_med_caller;
    pjsua_call_id app_med_callee;
    pj_bool_t     app_med_reinvite_seen;
    int           app_med_reinv_code;
    pj_pool_t    *app_med_pool;
    pjmedia_sdp_session *app_med_offer;
    /* When set together with app_med_armed, on_call_sdp_created instead
     * deactivates every m-line of the offer (port 0, no appended line),
     * i.e. an offer with no active media at all, for
     * test_async_reoffer_no_active_media().
     */
    pj_bool_t     app_med_zero_media;
    /* ---- app-managed offerless INVITE (3PCC) ---- */

    /* When armed, on_incoming_call records that the offerless INVITE left the
     * negotiator unset, that answering without application SDP is rejected,
     * and that supplying it with pjsua_call_set_sdp() then succeeds.
     * on_call_rx_offer answers the offer the caller receives in the 200.
     */
    pj_bool_t     offerless_armed;
    pj_bool_t     offerless_neg_null;
    pj_bool_t     offerless_neg_still_null;
    pj_status_t   offerless_progress_status;
    pj_bool_t     app_managed_bodyless_progress_seen;
    pj_status_t   offerless_ringing_status;
    pj_status_t   offerless_plain_status;
    pj_status_t   offerless_set_status;
    pj_status_t   offerless_caller_set_status;
    pj_status_t   offerless_answer_status;
    pj_status_t   offerless_rollback_status;
    pj_bool_t     offerless_rollback_neg_null;
    pj_status_t   offerless_retry_plain_status;

    pj_bool_t     uas_offer_armed;
    pj_status_t   uas_offer_answer_status;

    pj_bool_t     answer_rollback_armed;
    pj_bool_t     answer_rollback_inject;
    pj_bool_t     answer_rollback_reject;
    pjsua_call_id answer_rollback_caller;
    pjsua_call_id answer_rollback_callee;
    pj_status_t   answer_rollback_set_status;
    int           answer_rollback_reinv_code;
    /* Snapshot of med_state_cnt[], to wait for the next media update. */
    unsigned      med_state_base[PJSUA_MAX_CALLS];

    /* ---- incoming INVITE/Replaces vs. account-default app-managed ---- */

    /* When armed, on_call_transfer_request2 adds PJSUA_CALL_NO_SDP_OFFER
     * to the new call's setting, so that the attended-transfer-triggered
     * outgoing INVITE (with a Replaces header) is not itself blocked by
     * the "app-managed call needs an application SDP offer" guard in
     * pjsua_call_make_call2() -- what's under test is call-replace
     * rejection, not that unrelated guard.
     */
    pj_bool_t     xfer_replaces_armed;
    /* The four call legs already known to the test (the replaced call D's
     * two legs and the transferor/transferee call T's two legs). Recorded
     * so on_call_tsx_state can recognize the new, transferee-placed
     * outgoing call as "none of these".
     */
    pjsua_call_id xfer_d_caller;
    pjsua_call_id xfer_d_callee;
    pjsua_call_id xfer_t_caller;
    pjsua_call_id xfer_t_callee;
    /* Recorded by on_call_tsx_state: the transferee-placed call's id and
     * the final status code of its (replace) INVITE transaction. */
    pjsua_call_id xfer_replaces_new_call;
    int           xfer_replaces_new_code;

    /* ---- offerless re-INVITE applies app opt changes ---- */

    /* When armed, on_call_rx_reinvite records that it was entered for an
     * offerless re-INVITE on offerless_opt_callee, sets a media direction
     * change on "opt", and either accepts (default) or rejects (per
     * offerless_opt_reject) the re-INVITE -- in both cases, call->opt
     * must only reflect that change if the re-INVITE was accepted.
     */
    pj_bool_t     offerless_opt_armed;
    pjsua_call_id offerless_opt_callee;
    pj_bool_t     offerless_opt_reject;
    pj_bool_t     offerless_opt_overlimit;
    pj_bool_t     offerless_opt_seen;

    /* ---- final response from the EARLY state callback ---- */

    /* When armed, on_call_state answers the incoming call with 200 once it
     * reaches EARLY, on_tx_ringing counts the 180 responses sent,
     * retransmissions included, and on_rx_ack drops incoming ACKs while
     * early_final_drop_ack is set.
     */
    pj_bool_t     early_final_armed;
    pj_bool_t     early_final_drop_ack;
    pj_status_t   early_final_status;
    unsigned      early_final_ringing_cnt;

    /* ---- video keyframe request ---- */

    /* When armed, on_incoming_call answers with video and on_call_tsx_state
     * records the final response to the outgoing INFO.
     */
    pj_bool_t     keyframe_armed;
    int           keyframe_info_code;
    pj_atomic_t  *keyframe_cb_entered;
} g_ctx;

static pj_status_t parse_sdp_text(pj_pool_t *pool, const char *text,
                                  pjmedia_sdp_session **sdp)
{
    pj_size_t len;
    char *buf;

    PJ_ASSERT_RETURN(pool && text && sdp, PJ_EINVAL);

    len = pj_ansi_strlen(text);
    buf = (char*)pj_pool_alloc(pool, len + 1);
    if (!buf)
        return PJ_ENOMEM;

    pj_memcpy(buf, text, len + 1);
    return pjmedia_sdp_parse(pool, buf, len, sdp);
}

static pj_status_t initial_offer_media_tp_pending(pjsua_call_id call_id,
                                                   const pjsua_med_tp_state_info *info)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(info);
    return PJ_SUCCESS;
}

static int check_initial_local_offer(pjsua_call *call,
                                     const pjsua_call_setting *opt,
                                     const pjmedia_sdp_session *sdp,
                                     pj_status_t expected,
                                     int test_id)
{
    pjsua_call_setting saved_opt = call->opt;
    unsigned saved_med_prov_cnt = call->med_prov_cnt;
    pjsua_med_tp_state_cb saved_med_ch_cb = call->med_ch_cb;
    pjmedia_sdp_session *saved_answer_sdp = call->answer_sdp;
    pjsua_call_media saved_media[PJSUA_MAX_CALL_MEDIA];
    pj_status_t status;

    pj_memcpy(saved_media, call->media_prov, sizeof(saved_media));
    status = pjsua_call_validate_initial_local_offer(call, opt, sdp);
    if (status != expected ||
        pj_memcmp(&call->opt, &saved_opt, sizeof(saved_opt)) != 0 ||
        call->med_prov_cnt != saved_med_prov_cnt ||
        call->med_ch_cb != saved_med_ch_cb ||
        call->answer_sdp != saved_answer_sdp ||
        pj_memcmp(call->media_prov, saved_media, sizeof(saved_media)) != 0)
    {
        PJ_LOG(1, (THIS_FILE,
                   "Initial local SDP validation case %d: expected %d, got %d "
                   "or mutated call media state",
                   test_id, expected, status));
        return -test_id;
    }

    return 0;
}

static int test_initial_local_offer_validation(void)
{
    static const char offer_text[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=offer-test\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "m=video 4002 RTP/AVP 96\r\n"
        "a=rtpmap:96 H264/90000\r\n"
        "m=text 4004 RTP/AVP 98\r\n"
        "a=rtpmap:98 t140/1000\r\n";
    pj_pool_t *pool;
    pjmedia_sdp_session *sdp;
    pjsua_call call;
    pjsip_inv_session inv;
    pjsua_call_setting opt;
    pjmedia_transport *fake_tp = (pjmedia_transport*)&call;
    int rc;

    pool = pjsua_pool_create("sdp-media-test", 2048, 2048);
    if (!pool)
        return -2010;
    rc = parse_sdp_text(pool, offer_text, &sdp);
    if (rc != PJ_SUCCESS) {
        pj_pool_release(pool);
        return -2011;
    }

    pj_bzero(&call, sizeof(call));
    pjsua_call_setting_default(&call.opt);
    call.opt.aud_cnt = 1;
    call.opt.vid_cnt = 0;
    call.opt.txt_cnt = 0;
    sdp->media_count = 1;

    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2012);
    if (rc != 0)
        goto on_return;

    sdp->media_count = 2;
    rc = check_initial_local_offer(&call, NULL, sdp,
                                   PJMEDIA_SDPNEG_EMISMEDIA, 2013);
    if (rc != 0)
        goto on_return;

    opt = call.opt;
    opt.aud_cnt = 2;
    rc = check_initial_local_offer(&call, &opt,
                                   sdp, PJ_SUCCESS, 2014);
    if (rc != 0)
        goto on_return;

    opt = call.opt;
    opt.aud_cnt = PJSUA_MAX_CALL_MEDIA + 1;
    rc = check_initial_local_offer(&call, &opt, sdp, PJ_ETOOMANY, 2026);
    if (rc != 0)
        goto on_return;
    call.opt_inited = PJ_TRUE;
    opt = call.opt;
    opt.aud_cnt = 2;
    rc = check_initial_local_offer(&call, &opt, sdp,
                                   PJMEDIA_SDPNEG_EMISMEDIA, 2027);
    call.opt_inited = PJ_FALSE;
    if (rc != 0)
        goto on_return;

#if PJMEDIA_HAS_VIDEO
    opt = call.opt;
    opt.vid_cnt = 1;
    rc = check_initial_local_offer(&call, &opt, sdp, PJ_SUCCESS, 2015);
    if (rc != 0)
        goto on_return;
    opt.vid_cnt = 0;
#else
    {
        pjmedia_sdp_media *tmp = sdp->media[1];
        sdp->media[1] = sdp->media[2];
        sdp->media[2] = tmp;
    }
#endif

    call.opt.flag = PJSUA_CALL_INCLUDE_DISABLED_MEDIA;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2016);
    if (rc != 0)
        goto on_return;
    sdp->media[1]->desc.port = 0;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2017);
    if (rc != 0)
        goto on_return;
    sdp->media[1]->desc.port = 4002;
    call.opt.flag = 0;

#if !PJMEDIA_HAS_VIDEO
    {
        pjmedia_sdp_media *tmp = sdp->media[1];
        sdp->media[1] = sdp->media[2];
        sdp->media[2] = tmp;
    }
#endif

    call.med_prov_cnt = 1;
    call.media_prov[0].type = PJMEDIA_TYPE_AUDIO;
    call.media_prov[0].tp = fake_tp;
    call.media_prov[0].tp_st = PJSUA_MED_TP_INIT;
    rc = check_initial_local_offer(&call, NULL, sdp,
                                   PJMEDIA_SDPNEG_EMISMEDIA, 2018);
    if (rc != 0)
        goto on_return;
    sdp->media_count = 1;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2019);
    if (rc != 0)
        goto on_return;

    if (PJSUA_MAX_CALL_MEDIA + 1 <= PJMEDIA_MAX_SDP_MEDIA) {
        sdp->media_count = PJSUA_MAX_CALL_MEDIA + 1;
        rc = check_initial_local_offer(&call, NULL, sdp, PJ_ETOOMANY,
                                       2028);
        sdp->media_count = 1;
        if (rc != 0)
            goto on_return;
    }

    {
        pjmedia_sdp_media *audio = sdp->media[0];
        sdp->media[0] = sdp->media[1];
        sdp->media[1] = audio;
    }
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2020);
    {
        pjmedia_sdp_media *video = sdp->media[0];
        sdp->media[0] = sdp->media[1];
        sdp->media[1] = video;
    }
    if (rc != 0)
        goto on_return;

    call.media_prov[0].tp_st = PJSUA_MED_TP_DISABLED;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2021);
    if (rc != 0)
        goto on_return;
    sdp->media[0]->desc.port = 0;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2022);
    sdp->media[0]->desc.port = 4000;
    if (rc != 0)
        goto on_return;

    call.media_prov[0].tp_st = PJSUA_MED_TP_INIT;
    call.media_prov[0].tp = NULL;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2023);
    if (rc != 0)
        goto on_return;
    call.med_ch_cb = &initial_offer_media_tp_pending;
    rc = check_initial_local_offer(&call, NULL, sdp, PJ_SUCCESS, 2024);
    if (rc != 0)
        goto on_return;

    sdp->media_count = 2;
    rc = check_initial_local_offer(&call, NULL, sdp,
                                   PJMEDIA_SDPNEG_EMISMEDIA, 2025);
    if (rc != 0)
        goto on_return;

    pj_bzero(&inv, sizeof(inv));
    inv.state = PJSIP_INV_STATE_CONFIRMED;
    call.inv = &inv;
    call.med_ch_cb = NULL;
    call.med_prov_cnt = 0;
    sdp->media_count = 1;
    rc = check_initial_local_offer(&call, NULL, sdp,
                                   PJMEDIA_SDPNEG_EMISMEDIA, 2029);
    if (rc != 0)
        goto on_return;

    call.med_prov_cnt = 1;
    opt = call.opt;
    opt.aud_cnt = 2;
    sdp->media_count = 2;
    rc = check_initial_local_offer(&call, &opt, sdp,
                                   PJMEDIA_SDPNEG_EMISMEDIA, 2030);

on_return:
    pj_pool_release(pool);
    return rc;
}

static pjmedia_sdp_session *create_oversized_sdp(
                                      pj_pool_t *pool,
                                      const pjmedia_sdp_session *sdp)
{
    pjmedia_sdp_session *oversized;

    oversized = pjmedia_sdp_session_clone(pool, sdp);
    while (oversized->media_count <= PJSUA_MAX_CALL_MEDIA &&
           oversized->media_count < PJMEDIA_MAX_SDP_MEDIA)
    {
        oversized->media[oversized->media_count] =
            pjmedia_sdp_media_clone(pool, oversized->media[0]);
        ++oversized->media_count;
    }

    if (oversized->media_count <= PJSUA_MAX_CALL_MEDIA)
        oversized->media_count = PJSUA_MAX_CALL_MEDIA + 1;

    return oversized;
}

static pjmedia_sdp_session *create_missing_conn_sdp(
                                      pj_pool_t *pool,
                                      const pjmedia_sdp_session *sdp)
{
    pjmedia_sdp_session *invalid;
    unsigned i;

    invalid = pjmedia_sdp_session_clone(pool, sdp);
    invalid->conn = NULL;
    for (i = 0; i < invalid->media_count; ++i)
        invalid->media[i]->conn = NULL;

    return invalid;
}

static pjmedia_sdp_session *create_missing_rtpmap_sdp(
                                      pj_pool_t *pool,
                                      const pjmedia_sdp_session *sdp)
{
    pjmedia_sdp_session *invalid;

    invalid = pjmedia_sdp_session_clone(pool, sdp);
    invalid->media[0]->desc.fmt[0] = pj_str("96");

    return invalid;
}


static int check_app_answer_media_count(pjsua_call_id call_id, pj_pool_t *pool,
                                        const pjmedia_sdp_session *sdp,
                                        pj_bool_t extra_media)
{
    pjsip_inv_session *inv = pjsua_var.calls[call_id].inv;
    pjmedia_sdp_neg *neg = inv->neg;
    pjmedia_sdp_neg_state state = pjmedia_sdp_neg_get_state(neg);
    pjmedia_sdp_session *answer = pjmedia_sdp_session_clone(pool, sdp);
    const pjmedia_sdp_session *old_local = NULL, *local;
    pjsip_transaction *tsx = inv->invite_tsx;
    int code = tsx->status_code;
    pj_status_t status;

    if (state == PJMEDIA_SDP_NEG_STATE_WAIT_NEGO &&
        pjmedia_sdp_neg_get_neg_local(neg, &old_local) != PJ_SUCCESS)
    {
        return -1970;
    }
    if (extra_media) {
        answer->media[answer->media_count] =
            pjmedia_sdp_media_clone(pool, answer->media[0]);
        ++answer->media_count;
    } else {
        --answer->media_count;
    }
    status = pjsua_call_set_sdp(call_id, answer);
    if (status != PJMEDIA_SDPNEG_EMISMEDIA || inv->neg != neg ||
        pjmedia_sdp_neg_get_state(neg) != state)
    {
        return -1971;
    }
    status = pjsua_call_answer_with_sdp(call_id, answer, NULL, PJSIP_SC_OK,
                                       NULL, NULL);
    if (status != PJMEDIA_SDPNEG_EMISMEDIA || inv->neg != neg ||
        pjmedia_sdp_neg_get_state(neg) != state || inv->invite_tsx != tsx ||
        tsx->status_code != code)
    {
        return -1972;
    }
    if (old_local &&
        (pjmedia_sdp_neg_get_neg_local(neg, &local) != PJ_SUCCESS ||
         local != old_local))
    {
        return -1973;
    }
    return 0;
}

/*****************************************************************************
 * Callbacks
 *****************************************************************************/

/* Auto-answer incoming calls. First probe that an over-limit setting is
 * rejected by answer2() (recorded for the main flow to assert), then answer
 * with a valid single-audio setting to establish the call.
 *
 * For SIPREC tests, record whether the call was accepted or rejected.
 */
static void on_incoming_call(pjsua_acc_id acc_id, pjsua_call_id call_id,
                             pjsip_rx_data *rdata)
{
    static const char app_managed_sdp[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4002 RTP/AVP 0\r\n"
        "m=audio 4004 RTP/AVP 0\r\n";
    pjsua_call_setting opt;
    pjmedia_sdp_session *sdp;
    pjmedia_sdp_session *invalid;
    pjmedia_sdp_session *oversized;
    pj_pool_t *pool;
    pj_status_t status;

    PJ_UNUSED_ARG(acc_id);
    PJ_UNUSED_ARG(rdata);

    g_ctx.incoming_call_id = call_id;

    if (g_ctx.idle_sound_ringing || g_ctx.early_update_armed) {
        g_ctx.incoming_seen = PJ_TRUE;
        pjsua_call_answer(call_id, PJSIP_SC_RINGING, NULL, NULL);
        return;
    }

    if (g_ctx.late_offer_armed) {
        g_ctx.late_offer_initial_med_cnt =
            pjsua_var.calls[call_id].med_cnt;
        g_ctx.late_offer_answer_status = PJ_EPENDING;
        if (!g_ctx.late_offer_async_answer) {
            g_ctx.late_offer_answer_status =
                pjsua_call_answer_with_sdp(call_id, g_ctx.late_offer_sdp,
                                           NULL, 200, NULL, NULL);
            if (!pjsua_var.calls[call_id].med_ch_cb &&
                pjsua_var.calls[call_id].answer_sdp)
            {
                g_ctx.late_offer_answer_status = PJ_EBUG;
            }
        }
        g_ctx.incoming_seen = PJ_TRUE;
        return;
    }

    if (g_ctx.uas_offer_armed) {
        g_ctx.incoming_seen = PJ_TRUE;
        return;
    }

    if (g_ctx.offerless_armed) {
        pjsua_call *call = &pjsua_var.calls[call_id];

        g_ctx.offerless_neg_null = (call->inv && call->inv->neg == NULL);
        g_ctx.offerless_progress_status =
            pjsua_call_answer(call_id, PJSIP_SC_PROGRESS, NULL, NULL);
        g_ctx.offerless_neg_still_null =
            (call->inv && call->inv->neg == NULL);
        g_ctx.offerless_plain_status =
            pjsua_call_answer(call_id, 200, NULL, NULL);

        pool = pjsua_pool_create("offerless-app-managed", 4096, 4096);
        if (!pool) {
            g_ctx.offerless_answer_status = PJ_ENOMEM;
            return;
        }

        status = parse_sdp_text(pool, app_managed_sdp, &sdp);
        if (status == PJ_SUCCESS) {
            opt = call->opt;
            opt.aud_cnt = PJSUA_MAX_CALL_MEDIA + 1;
            g_ctx.offerless_rollback_status =
                pjsua_call_answer_with_sdp(call_id, sdp, &opt,
                                           PJSIP_SC_OK, NULL, NULL);
            g_ctx.offerless_rollback_neg_null =
                (call->inv && call->inv->neg == NULL);
            g_ctx.offerless_retry_plain_status =
                pjsua_call_answer(call_id, PJSIP_SC_OK, NULL, NULL);
            opt = call->opt;
            g_ctx.offerless_ringing_status =
                pjsua_call_answer2(call_id, &opt, PJSIP_SC_RINGING,
                                   NULL, NULL);
            g_ctx.offerless_set_status = pjsua_call_set_sdp(call_id, sdp);
            status = pjsua_call_answer(call_id, 200, NULL, NULL);
        }
        g_ctx.offerless_answer_status = status;
        pj_pool_release(pool);
        return;
    }

    if (g_ctx.initial_app_managed_armed) {
        pjsua_call *call = &pjsua_var.calls[call_id];

        g_ctx.initial_app_managed_seen = PJ_TRUE;
        g_ctx.initial_app_managed_remote_offer =
            call->inv && call->inv->neg &&
            pjmedia_sdp_neg_get_state(call->inv->neg) ==
                PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER;
        g_ctx.initial_app_managed_progress_status =
            pjsua_call_answer(call_id, PJSIP_SC_PROGRESS, NULL, NULL);
        g_ctx.initial_app_managed_plain_status =
            pjsua_call_answer2(call_id, NULL, 200, NULL, NULL);

        pool = pjsua_pool_create("initial-app-managed", 4096, 4096);
        if (!pool) {
            g_ctx.initial_app_managed_answer_status = PJ_ENOMEM;
            return;
        }

        status = parse_sdp_text(pool, app_managed_sdp, &sdp);
        if (status == PJ_SUCCESS) {
            invalid = create_missing_conn_sdp(pool, sdp);
            g_ctx.initial_app_managed_invalid_status =
                pjsua_call_answer_with_sdp(call_id, invalid, NULL, 200,
                                           NULL, NULL);
            oversized = create_oversized_sdp(pool, sdp);
            if (oversized) {
                g_ctx.initial_app_managed_oversize_status =
                    pjsua_call_answer_with_sdp(call_id, oversized, NULL, 200,
                                               NULL, NULL);
            }
            g_ctx.initial_app_managed_mismatch_result =
                check_app_answer_media_count(call_id, pool, sdp, PJ_FALSE);
            if (g_ctx.initial_app_managed_mismatch_result == 0) {
                g_ctx.initial_app_managed_mismatch_result =
                    check_app_answer_media_count(call_id, pool, sdp, PJ_TRUE);
            }
            if (g_ctx.initial_app_managed_mismatch_result == 0) {
                status = pjsua_call_set_sdp(call_id, sdp);
                if (status != PJ_SUCCESS) {
                    g_ctx.initial_app_managed_mismatch_result = -1974;
                } else {
                    g_ctx.initial_app_managed_mismatch_result =
                        check_app_answer_media_count(call_id, pool, sdp,
                                                      PJ_FALSE);
                }
            }
            if (g_ctx.initial_app_managed_mismatch_result == 0) {
                g_ctx.initial_app_managed_mismatch_result =
                    check_app_answer_media_count(call_id, pool, sdp, PJ_TRUE);
            }
            status = pjsua_call_answer_with_sdp(call_id, sdp, NULL, 200,
                                                NULL, NULL);
        }
        g_ctx.initial_app_managed_answer_status = status;
        pj_pool_release(pool);
        return;
    }

    if (g_ctx.keyframe_armed) {
        pjsua_call_setting_default(&opt);
        opt.vid_cnt = 1;
        pjsua_call_answer2(call_id, &opt, 200, NULL, NULL);
        g_ctx.incoming_seen = PJ_TRUE;
        return;
    }

    if (!g_ctx.skip_answer2_overlimit_probe) {
        /* Probe: over-limit audio count must be rejected. answer2() leaves
         * call->opt_inited FALSE on failure, so the valid answer below still
         * applies.
         */
        pjsua_call_setting_default(&opt);
        opt.aud_cnt = PJSUA_MAX_CALL_MEDIA + 1;
        opt.vid_cnt = 0;
        opt.txt_cnt = 0;
        g_ctx.answer2_overlimit_status =
            pjsua_call_answer2(call_id, &opt, 200, NULL, NULL);
    }

    /* Establish the call with a valid single-audio setting. */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_answer2(call_id, &opt, 200, NULL, NULL);
    if (status != PJ_SUCCESS)
        PJ_PERROR(1, (THIS_FILE, status, "  valid answer2 failed"));

    g_ctx.incoming_seen = PJ_TRUE;
}

static void on_rejected_incoming_call(
                        const pjsua_on_rejected_incoming_call_param *param)
{
    g_ctx.rejected_code = param->st_code;
    g_ctx.rejected_local_slen = param->local_info.slen;
    g_ctx.rejected_remote_slen = param->remote_info.slen;
    g_ctx.rejected_seen = PJ_TRUE;
}

static pj_bool_t on_call_send_ack(pjsua_call_id call_id,
                                  pjsip_rx_data *rdata)
{
    pjsua_call *call;
    const pjmedia_sdp_session *remote_sdp;
    pjmedia_sdp_session *local_sdp = NULL;
    pj_status_t status;

    if (!g_ctx.late_offer_armed || call_id != g_ctx.late_offer_caller)
        return PJ_FALSE;

    g_ctx.late_offer_ack_seen = PJ_TRUE;
    g_ctx.late_offer_cross_call_ack_status = pjsua_call_send_ack(
        g_ctx.incoming_call_id, rdata->msg_info.cseq->cseq,
        g_ctx.late_offer_sdp);
    call = &pjsua_var.calls[call_id];
    status = pjmedia_sdp_neg_get_neg_remote(call->inv->neg, &remote_sdp);
    if (status == PJ_SUCCESS) {
        status = pjsua_media_channel_create_sdp(call_id, call->inv->pool,
                                                remote_sdp, &local_sdp, NULL);
    }
    if (status == PJ_SUCCESS) {
        if (g_ctx.late_offer_async_ack) {
            g_ctx.late_offer_ack_sdp = local_sdp;
            g_ctx.late_offer_ack_cseq = rdata->msg_info.cseq->cseq;
            g_ctx.late_offer_ack_status = PJ_EPENDING;
            return PJ_TRUE;
        }
        status = pjsua_call_send_ack(call_id,
                                     rdata->msg_info.cseq->cseq,
                                     local_sdp);
    }
    g_ctx.late_offer_ack_status = status;
    return status == PJ_SUCCESS;
}

static pj_status_t send_late_offer_ack(void)
{
    pj_status_t status;

    if (!g_ctx.late_offer_ack_sdp)
        return PJ_EINVALIDOP;

    status = pjsua_call_send_ack(g_ctx.late_offer_caller,
                                 g_ctx.late_offer_ack_cseq,
                                 g_ctx.late_offer_ack_sdp);
    g_ctx.late_offer_ack_status = status;
    g_ctx.late_offer_ack_sdp = NULL;
    return status;
}

static pj_bool_t late_offer_ack_received(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.late_offer_ack_seen;
}

static pj_bool_t late_offer_reinvite_received(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.late_offer_reinvite_seen;
}

/* Optionally append an m=application line to a locally-created SDP offer.
 * PJSUA syncs med_prov_cnt up to the callback's SDP media count, and the
 * remote peer that answers this offer keeps the extra m-line as a disabled
 * media slot of non-audio/video/text type. Only offers (rem_sdp == NULL) are
 * modified; answers are left untouched so negotiation succeeds.
 */
static void on_call_sdp_created(pjsua_call_id call_id,
                                pjmedia_sdp_session *sdp,
                                pj_pool_t *pool,
                                const pjmedia_sdp_session *rem_sdp)
{
    pjmedia_sdp_media *m;

    if (g_ctx.async_sdp_armed && call_id == g_ctx.async_sdp_callee &&
        rem_sdp != NULL)
    {
        g_ctx.async_sdp_answer =
            pjmedia_sdp_session_clone(g_ctx.async_sdp_pool, sdp);
        ++g_ctx.async_sdp_count;
    }

    /* Turn the offer of the armed caller leg into a T.38 handover offer: the
     * audio line is deactivated and an image/udptl line appended, which is
     * what a fax gateway sends. PJSUA syncs med_prov_cnt up to the media
     * count of the SDP this callback returns, so appending is supported.
     */
    if (g_ctx.app_med_armed && rem_sdp == NULL &&
        call_id == g_ctx.app_med_caller && sdp->media_count > 0 &&
        sdp->media_count < PJMEDIA_MAX_SDP_MEDIA)
    {
        if (g_ctx.app_med_zero_media) {
            /* Offer with no active media at all: deactivate every m-line,
             * don't append any (unlike the T.38 handover below).
             */
            unsigned i;
            for (i = 0; i < sdp->media_count; ++i)
                sdp->media[i]->desc.port = 0;
            return;
        }

        sdp->media[0]->desc.port = 0;

        m = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
        pj_strdup2(pool, &m->desc.media, "image");
        pj_strdup2(pool, &m->desc.transport, "udptl");
        m->desc.port = OFFER_UDPTL_PORT;
        m->desc.port_count = 1;
        m->desc.fmt_count = 1;
        pj_strdup2(pool, &m->desc.fmt[0], "t38");
        if (sdp->media[0]->conn)
            m->conn = pjmedia_sdp_conn_clone(pool, sdp->media[0]->conn);
        else if (sdp->conn)
            m->conn = pjmedia_sdp_conn_clone(pool, sdp->conn);

        sdp->media[sdp->media_count++] = m;
        return;
    }

    /* Advertise RTP/RTCP multiplexing on every m= line, in offers as well as
     * in answers, so both legs of a loopback call see a=rtcp-mux in the SDP
     * they parse as the remote one.
     */
    if (g_ctx.inject_rtcp_mux) {
        unsigned i;

        for (i = 0; i < sdp->media_count; ++i) {
            pjmedia_sdp_media *mm = sdp->media[i];

            if (pjmedia_sdp_attr_find2(mm->attr_count, mm->attr,
                                       "rtcp-mux", NULL))
            {
                continue;
            }
            if (mm->attr_count >= PJMEDIA_MAX_SDP_ATTR)
                continue;
            mm->attr[mm->attr_count++] =
                pjmedia_sdp_attr_create(pool, "rtcp-mux", NULL);
        }
    }

    /* Also make the offerer the DTLS client, so the answerer only checks the
     * certificate after it has answered and updated its media.
     */
    if (g_ctx.tamper_dtls_fprint && rem_sdp == NULL) {
        unsigned i;

        for (i = 0; i < sdp->media_count; ++i) {
            pjmedia_sdp_attr *a;

            a = pjmedia_sdp_media_find_attr2(sdp->media[i], "fingerprint",
                                             NULL);
            if (a && a->value.slen) {
                char *last = &a->value.ptr[a->value.slen - 1];
                *last = (char)(*last == '0' ? '1' : '0');
            }

            a = pjmedia_sdp_media_find_attr2(sdp->media[i], "setup", NULL);
            if (a)
                pj_strdup2(pool, &a->value, "active");
        }
    }

    /* Strip all connection lines from the offer of the designated call, so
     * modify_sdp_of_call_hold() finds neither a media- nor a session-level
     * c= line. Only offers are touched (rem_sdp == NULL).
     */
    if (g_ctx.strip_conn_in_offer && rem_sdp == NULL &&
        call_id == g_ctx.strip_conn_call_id)
    {
        unsigned i;

        sdp->conn = NULL;
        for (i = 0; i < sdp->media_count; ++i)
            sdp->media[i]->conn = NULL;
        return;
    }

    if (!g_ctx.inject_app_mline || rem_sdp != NULL)
        return;
    if (sdp->media_count >= PJMEDIA_MAX_SDP_MEDIA)
        return;

    m = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
    pj_strdup2(pool, &m->desc.media, "application");
    m->desc.port = 4000;
    pj_strdup2(pool, &m->desc.transport, "RTP/AVP");
    m->desc.fmt_count = 1;
    pj_strdup2(pool, &m->desc.fmt[0], "0");

    /* A connection line is required by SDP validation. Reuse the one from an
     * existing media (or the session), whichever is present.
     */
    if (sdp->media_count > 0 && sdp->media[0]->conn)
        m->conn = pjmedia_sdp_conn_clone(pool, sdp->media[0]->conn);
    else if (sdp->conn)
        m->conn = pjmedia_sdp_conn_clone(pool, sdp->conn);

    sdp->media[sdp->media_count++] = m;
}

/* Inspect the offer received by the peer leg of a hold re-INVITE. Records
 * whether every m= line resolves to a connection line carrying the RFC2543
 * hold address, which is what the SDP created by modify_sdp_of_call_hold()
 * must look like on the wire. The offer is always accepted (code is left at
 * 200) so the hold negotiation completes.
 */
static void on_call_rx_offer(pjsua_call_id call_id,
                             const pjmedia_sdp_session *offer,
                             void *reserved,
                             pjsip_status_code *code,
                             pjsua_call_setting *opt)
{
    unsigned i;
    pj_bool_t ok;

    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(reserved);
    PJ_UNUSED_ARG(code);

    if (g_ctx.uas_offer_armed) {
        g_ctx.uas_offer_answer_status = pjsua_call_set_sdp(call_id, offer);
        return;
    }

    if (g_ctx.offerless_reinv_armed &&
        call_id == g_ctx.first_class_offer_caller)
    {
        g_ctx.offerless_reinv_set_status =
            pjsua_call_set_sdp(call_id, offer);
        return;
    }

    if (g_ctx.first_class_offer_armed &&
        call_id == g_ctx.first_class_offer_callee)
    {
        g_ctx.first_class_set_status =
            pjsua_call_set_sdp(call_id, offer);
        ++g_ctx.first_class_offer_count;
        return;
    }

    if (g_ctx.offerless_armed && call_id != g_ctx.incoming_call_id) {
        g_ctx.offerless_caller_set_status = pjsua_call_set_sdp(call_id, offer);
        return;
    }

    if (g_ctx.answer_rollback_reject &&
        call_id == g_ctx.answer_rollback_callee)
    {
        g_ctx.answer_rollback_set_status =
            pjsua_call_set_sdp(call_id, offer);
        *code = PJSIP_SC_NOT_ACCEPTABLE_HERE;
        return;
    }

    if (g_ctx.answer_rollback_inject &&
        call_id == g_ctx.answer_rollback_callee)
    {
        g_ctx.answer_rollback_set_status =
            pjsip_inv_set_sdp_answer(pjsua_var.calls[call_id].inv, offer);
        opt->flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
        return;
    }

    /* Confirm the peer really receives a=rtcp-mux in the offer, so the
     * rtcp-mux sub-test cannot silently degrade into a no-op if the
     * injection above ever stops working.
     */
    if (g_ctx.inject_rtcp_mux && offer->media_count > 0 &&
        pjmedia_sdp_attr_find2(offer->media[0]->attr_count,
                               offer->media[0]->attr, "rtcp-mux", NULL))
    {
        g_ctx.rx_offer_had_rtcp_mux = PJ_TRUE;
    }

    if (!g_ctx.expect_hold_offer)
        return;

    ok = (offer->media_count > 0);
    for (i = 0; i < offer->media_count; ++i) {
        const pjmedia_sdp_conn *conn = offer->media[i]->conn;

        if (!conn)
            conn = offer->conn;
        if (!conn || pj_strcmp2(&conn->net_type, "IN") != 0 ||
            pj_strcmp2(&conn->addr_type, "IP4") != 0 ||
            pj_strcmp2(&conn->addr, "0.0.0.0") != 0)
        {
            ok = PJ_FALSE;
            break;
        }
    }

    g_ctx.hold_offer_conn_ok = ok;
    g_ctx.hold_offer_seen = PJ_TRUE;
}

/* Audio stream lifecycle bookkeeping. PJSUA only fires these for audio
 * streams, which is exactly the media the tests below assert on.
 */
static void on_stream_created2(pjsua_call_id call_id,
                               pjsua_on_stream_created_param *param)
{
    PJ_UNUSED_ARG(param);

    if (call_id >= 0 && call_id < (int)PJ_ARRAY_SIZE(g_ctx.strm_created))
        ++g_ctx.strm_created[call_id];
}

static void on_stream_destroyed(pjsua_call_id call_id,
                                pjmedia_stream *strm,
                                unsigned stream_idx)
{
    PJ_UNUSED_ARG(strm);
    PJ_UNUSED_ARG(stream_idx);

    if (call_id >= 0 && call_id < (int)PJ_ARRAY_SIZE(g_ctx.strm_destroyed))
        ++g_ctx.strm_destroyed[call_id];
}

/* Called once per completed media update on a leg, i.e. once the SDP
 * negotiation of an offer/answer round has been applied. Gives the tests a
 * deterministic "the renegotiation is done" signal instead of a fixed sleep.
 */
static void on_call_media_state(pjsua_call_id call_id)
{
    if (call_id >= 0 && call_id < (int)PJ_ARRAY_SIZE(g_ctx.med_state_cnt))
        ++g_ctx.med_state_cnt[call_id];
}

/* Take over answering the re-INVITE on the armed leg and request a
 * receive-only direction for the audio media.
 *
 * The answer is deliberately deferred (async = PJ_TRUE): PJSUA still builds
 * an answer before returning here, but discards it in that case, so the
 * direction requested through PJSUA_CALL_SET_MEDIA_DIR does not reach the
 * wire SDP by that route. The test supplies its own answer instead, one that
 * still says sendrecv and is otherwise identical to the SDP the running
 * stream was built from. The narrowing to recvonly then happens purely inside
 * apply_med_update(), which is the code path under test.
 */
static void on_call_rx_reinvite(pjsua_call_id call_id,
                                const pjmedia_sdp_session *offer,
                                pjsip_rx_data *rdata,
                                void *reserved,
                                pj_bool_t *async,
                                pjsip_status_code *code,
                                pjsua_call_setting *opt)
{
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(reserved);

    if (g_ctx.late_offer_reinvite_armed &&
        call_id == g_ctx.late_offer_reinvite_callee && !offer)
    {
        g_ctx.late_offer_reinvite_seen = PJ_TRUE;
        if (g_ctx.late_offer_async_answer)
            *async = PJ_TRUE;
        return;
    }

    if (g_ctx.offerless_armed && !offer && g_ctx.managed_reinv_response) {
        *code = g_ctx.managed_reinv_response;
        *async = PJ_FALSE;
        return;
    }

    if (g_ctx.uas_offer_armed && call_id == g_ctx.incoming_call_id) {
        *async = PJ_TRUE;
        return;
    }

    if (g_ctx.async_sdp_armed && call_id == g_ctx.async_sdp_callee) {
        *async = PJ_TRUE;
        return;
    }

    /* Offerless re-INVITE on an app-managed callee: edit "opt" (media
     * direction) and, per offerless_opt_reject, either accept or reject.
     * Either way, this callback must be the only place the change is
     * made -- pjsua_call_on_rx_reinvite() must not have touched call->opt
     * before invoking it, and must only persist the change if accepted.
     */
    if (g_ctx.offerless_opt_armed && call_id == g_ctx.offerless_opt_callee &&
        offer == NULL)
    {
        g_ctx.offerless_opt_seen = PJ_TRUE;
        opt->flag |= PJSUA_CALL_SET_MEDIA_DIR;
        opt->media_dir[0] = PJMEDIA_DIR_DECODING;
        if (g_ctx.offerless_opt_overlimit)
            opt->aud_cnt = PJSUA_MAX_CALL_MEDIA + 1;
        if (g_ctx.offerless_opt_reject)
            *code = PJSIP_SC_NOT_ACCEPTABLE_HERE;
        else
            *async = PJ_TRUE;
        return;
    }

    if (g_ctx.offerless_reinv_armed &&
        call_id == g_ctx.first_class_offer_callee && offer == NULL)
    {
        g_ctx.offerless_reinv_seen = PJ_TRUE;
        *async = PJ_TRUE;
        return;
    }

    /* T.38 offer on the armed callee leg: record it and, when taking over,
     * defer the answer to the test (see test_app_managed_media()).
     */
    if (g_ctx.app_med_armed && call_id == g_ctx.app_med_callee) {
        g_ctx.app_med_reinvite_seen = PJ_TRUE;
        if (g_ctx.app_med_take_over) {
            g_ctx.app_med_offer =
                pjmedia_sdp_session_clone(g_ctx.app_med_pool, offer);
            *async = PJ_TRUE;
            *code = PJSIP_SC_OK;
        }
        return;
    }

    /* One-shot: a second re-INVITE must not re-enter and leave the leg
     * with an offer nobody answers.
     */
    if (!g_ctx.narrow_dir_armed || g_ctx.narrow_dir_reinvite_seen ||
        call_id != g_ctx.narrow_dir_call_id)
    {
        return;
    }

    *async = PJ_TRUE;
    *code  = PJSIP_SC_OK;

    opt->flag |= PJSUA_CALL_SET_MEDIA_DIR;
    opt->media_dir[0] = PJMEDIA_DIR_DECODING;

    g_ctx.narrow_dir_reinvite_seen = PJ_TRUE;
}

/* Add PJSUA_CALL_NO_SDP_OFFER to the new call's setting when armed; see
 * g_ctx.xfer_replaces_armed.
 */
static void on_call_transfer_request2(pjsua_call_id call_id,
                                      const pj_str_t *dst,
                                      pjsip_status_code *code,
                                      pjsua_call_setting *opt)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(dst);
    PJ_UNUSED_ARG(code);

    if (g_ctx.xfer_replaces_armed)
        opt->flag |= PJSUA_CALL_NO_SDP_OFFER;
}

static void on_call_state(pjsua_call_id call_id, pjsip_event *e)
{
    pjsua_call_info ci;

    PJ_UNUSED_ARG(e);

    if (!g_ctx.early_final_armed ||
        g_ctx.early_final_status != PJ_EPENDING ||
        pjsua_call_get_info(call_id, &ci) != PJ_SUCCESS ||
        ci.role != PJSIP_ROLE_UAS || ci.state != PJSIP_INV_STATE_EARLY)
    {
        return;
    }

    g_ctx.early_final_status = pjsua_call_answer(call_id, PJSIP_SC_OK,
                                                 NULL, NULL);
}

static pj_bool_t on_rx_ack(pjsip_rx_data *rdata)
{
    return g_ctx.early_final_drop_ack &&
           rdata->msg_info.msg->line.req.method.id == PJSIP_ACK_METHOD;
}

static pj_status_t on_tx_ringing(pjsip_tx_data *tdata)
{
    if (g_ctx.early_final_armed &&
        tdata->msg->line.status.code == PJSIP_SC_RINGING)
    {
        ++g_ctx.early_final_ringing_cnt;
    }
    return PJ_SUCCESS;
}

static pjsip_module mod_early_final =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-early-final", 15 },          /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER - 1,   /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &on_rx_ack,                         /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    NULL,                               /* on_tx_request.       */
    &on_tx_ringing,                     /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

/* A response to an INFO that can't be sent: the caller's INFO carries a
 * Via maddr that the test's resolver fails at once.
 */
#define INFO_FAIL_HOST  "info-fail.invalid"

static struct {
    pj_bool_t       armed;
    pjsip_tx_data  *info;       /* The INFO with the changed Via */
    pjsip_tx_data  *res;        /* The failed response, one ref is ours */
    pj_bool_t       uac_done;   /* The caller's INFO transaction ended */
} g_info_fail;

static pj_status_t info_fail_on_tx_request(pjsip_tx_data *tdata)
{
    pjsip_via_hdr *via;

    if (!g_info_fail.armed ||
        pjsip_method_cmp(&tdata->msg->line.req.method,
                         &pjsip_info_method) != 0)
    {
        return PJ_SUCCESS;
    }

    /* No response will come back: end the INFO at its retransmission */
    if (tdata == g_info_fail.info)
        return PJ_ECANCELLED;

    via = (pjsip_via_hdr*)pjsip_msg_find_hdr(tdata->msg, PJSIP_H_VIA, NULL);
    if (via) {
        via->maddr_param = pj_str(INFO_FAIL_HOST);
        g_info_fail.info = tdata;
    }
    return PJ_SUCCESS;
}

static pjsip_module mod_info_fail =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-info-fail", 13 },            /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_APPLICATION,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &info_fail_on_tx_request,           /* on_tx_request.       */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

/* Fails INFO_FAIL_HOST at once. The other targets in this test are IP
 * addresses.
 */
static void info_fail_resolve(pjsip_resolver_t *resolver, pj_pool_t *pool,
                              const pjsip_host_info *target, void *token,
                              pjsip_resolver_callback *cb)
{
    pjsip_server_addresses svr;
    pjsip_transport_type_e type = target->type;
    unsigned port = target->addr.port;
    pj_status_t status;

    PJ_UNUSED_ARG(resolver);
    PJ_UNUSED_ARG(pool);

    if (pj_stricmp2(&target->addr.host, INFO_FAIL_HOST) == 0) {
        (*cb)(PJ_ERESOLVE, token, NULL);
        return;
    }

    pj_bzero(&svr, sizeof(svr));
    status = pj_sockaddr_parse(pj_AF_UNSPEC(), 0, &target->addr.host,
                               &svr.entry[0].addr);
    if (status != PJ_SUCCESS) {
        (*cb)(status, token, NULL);
        return;
    }
    if (type == PJSIP_TRANSPORT_UNSPECIFIED)
        type = PJSIP_TRANSPORT_UDP;
    if (svr.entry[0].addr.addr.sa_family == pj_AF_INET6())
        type = (pjsip_transport_type_e)(type | PJSIP_TRANSPORT_IPV6);
    if (port == 0)
        port = pjsip_transport_get_default_port_for_type(type);
    pj_sockaddr_set_port(&svr.entry[0].addr, (pj_uint16_t)port);

    svr.count = 1;
    svr.entry[0].name = target->addr.host;
    svr.entry[0].type = type;
    svr.entry[0].addr_len = pj_sockaddr_get_len(&svr.entry[0].addr);
    (*cb)(PJ_SUCCESS, token, &svr);
}

static pjsip_ext_resolver info_fail_resolver = { &info_fail_resolve };

static pj_bool_t info_fail_res_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_info_fail.res != NULL;
}

static pj_bool_t info_fail_res_released(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return pj_atomic_get(g_info_fail.res->ref_cnt) == 1;
}

static pj_bool_t info_fail_uac_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_info_fail.uac_done;
}

static void info_fail_on_dtmf_event(pjsua_call_id call_id,
                                    const pjsua_dtmf_event *event)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(event);
}

/* Record the final status of the re-INVITE sent on the armed caller leg. */
static void on_call_tsx_state(pjsua_call_id call_id,
                              pjsip_transaction *tsx,
                              pjsip_event *e)
{
    if (g_info_fail.armed &&
        tsx->state == PJSIP_TSX_STATE_TERMINATED &&
        pjsip_method_cmp(&tsx->method, &pjsip_info_method) == 0)
    {
        if (tsx->role == PJSIP_ROLE_UAC) {
            g_info_fail.uac_done = PJ_TRUE;
        } else if (!g_info_fail.res && e->type == PJSIP_EVENT_TSX_STATE &&
                   e->body.tsx_state.type == PJSIP_EVENT_TRANSPORT_ERROR &&
                   e->body.tsx_state.src.tdata)
        {
            g_info_fail.res = e->body.tsx_state.src.tdata;
            pjsip_tx_data_add_ref(g_info_fail.res);
        }
    }

    if (g_ctx.app_med_armed && call_id == g_ctx.app_med_caller &&
        tsx->role == PJSIP_ROLE_UAC && tsx->status_code >= 200 &&
        pj_stricmp2(&tsx->method.name, "REFER") == 0)
    {
        g_ctx.managed_refer_code = tsx->status_code;
    }

    if (g_ctx.keyframe_armed && tsx->role == PJSIP_ROLE_UAC &&
        tsx->status_code >= 200 &&
        pj_stricmp2(&tsx->method.name, "INFO") == 0)
    {
        g_ctx.keyframe_info_code = tsx->status_code;
    }

    if ((g_ctx.offerless_armed || g_ctx.initial_app_managed_armed) &&
        tsx->role == PJSIP_ROLE_UAC &&
        tsx->method.id == PJSIP_INVITE_METHOD &&
        tsx->status_code == PJSIP_SC_PROGRESS &&
        e->type == PJSIP_EVENT_TSX_STATE &&
        e->body.tsx_state.type == PJSIP_EVENT_RX_MSG &&
        e->body.tsx_state.src.rdata->msg_info.msg->body == NULL)
    {
        g_ctx.app_managed_bodyless_progress_seen = PJ_TRUE;
    }

    if (g_ctx.update_reinvite_armed &&
        call_id == g_ctx.update_reinvite_caller &&
        tsx->role == PJSIP_ROLE_UAC && tsx->status_code == PJSIP_SC_OK &&
        pj_stricmp2(&tsx->method.name, "UPDATE") == 0)
    {
        g_ctx.update_reinvite_armed = PJ_FALSE;
        g_ctx.update_reinvite_status =
            pjsua_call_reinvite2(call_id, NULL, NULL);
        g_ctx.update_reinvite_seen = PJ_TRUE;
    }

    if (g_ctx.app_med_armed && call_id == g_ctx.app_med_caller &&
        tsx->role == PJSIP_ROLE_UAC &&
        tsx->method.id == PJSIP_INVITE_METHOD &&
        tsx->status_code >= 200 && g_ctx.app_med_reinv_code == 0)
    {
        g_ctx.app_med_reinv_code = tsx->status_code;
    }

    /* The transferee-placed outgoing call carrying the Replaces header is
     * none of the four legs already known to the test; record its id and
     * the final status of its INVITE transaction.
     */
    if (g_ctx.xfer_replaces_armed &&
        tsx->role == PJSIP_ROLE_UAC && tsx->method.id == PJSIP_INVITE_METHOD &&
        tsx->status_code >= 200 && g_ctx.xfer_replaces_new_code == 0 &&
        call_id != g_ctx.xfer_d_caller && call_id != g_ctx.xfer_d_callee &&
        call_id != g_ctx.xfer_t_caller && call_id != g_ctx.xfer_t_callee)
    {
        g_ctx.xfer_replaces_new_call = call_id;
        g_ctx.xfer_replaces_new_code = tsx->status_code;
    }

    if (g_ctx.answer_rollback_armed &&
        call_id == g_ctx.answer_rollback_caller &&
        tsx->role == PJSIP_ROLE_UAC &&
        tsx->method.id == PJSIP_INVITE_METHOD &&
        tsx->status_code >= 200)
    {
        g_ctx.answer_rollback_reinv_code = tsx->status_code;
    }

    if (g_ctx.first_class_offer_armed &&
        call_id == g_ctx.first_class_offer_caller &&
        tsx->role == PJSIP_ROLE_UAC && tsx->status_code >= 200)
    {
        if (tsx->method.id == PJSIP_INVITE_METHOD)
            g_ctx.first_class_reinv_code = tsx->status_code;
        else if (pj_stricmp2(&tsx->method.name, "UPDATE") == 0)
            g_ctx.first_class_update_code = tsx->status_code;
    }
}


/*****************************************************************************
 * Helpers
 *****************************************************************************/

/* Pump the pjsua event loop until predicate() returns non-zero or
 * timeout_ms of wall-clock time has elapsed. Returns PJ_TRUE if the
 * predicate was satisfied. A NULL predicate simply pumps for the whole
 * timeout. Elapsed time is measured (not derived from the poll timeout,
 * which is only an upper bound), so the wait is robust on slow CI
 * runners and in busy periods where polls return early.
 */
static pj_bool_t wait_until(pj_bool_t (*predicate)(pjsua_call_id),
                            pjsua_call_id call_id, unsigned timeout_ms)
{
    pj_time_val t0, now;

    pj_gettimeofday(&t0);
    for (;;) {
        if (predicate && predicate(call_id))
            return PJ_TRUE;
        pj_gettimeofday(&now);
        PJ_TIME_VAL_SUB(now, t0);
        if ((unsigned)PJ_TIME_VAL_MSEC(now) >= timeout_ms)
            break;
        pjsua_handle_events(TEST_POLL_MSEC);
    }
    return predicate ? predicate(call_id) : PJ_FALSE;
}

/* Pump the pjsua event loop for timeout_ms of wall-clock time. */
static void pump_events(unsigned timeout_ms)
{
    (void)wait_until(NULL, PJSUA_INVALID_ID, timeout_ms);
}

static pj_bool_t hold_offer_processed(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.hold_offer_seen;
}

/* True once the given leg has completed at least g_ctx.med_state_target
 * media updates.
 */
static pj_bool_t media_state_reached(pjsua_call_id call_id)
{
    if (call_id < 0 || call_id >= (int)PJ_ARRAY_SIZE(g_ctx.med_state_cnt))
        return PJ_FALSE;
    return g_ctx.med_state_cnt[call_id] >= g_ctx.med_state_target;
}

static pj_bool_t reinvite_was_received(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.narrow_dir_reinvite_seen;
}

static pj_bool_t app_med_reinvite_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.app_med_reinvite_seen;
}

static pj_bool_t app_med_reinvite_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.app_med_reinv_code != 0;
}

static pj_bool_t answer_rollback_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.answer_rollback_reinv_code != 0;
}

/* True once the given leg's outstanding re-INVITE transaction (if any)
 * has concluded, i.e. inv->invite_tsx has been cleared again and the
 * negotiator is back in DONE state.
 */
static pj_bool_t reinvite_tsx_done(pjsua_call_id call_id)
{
    pjsip_inv_session *inv;

    if (call_id < 0 || call_id >= (int)pjsua_var.ua_cfg.max_calls)
        return PJ_FALSE;

    inv = pjsua_var.calls[call_id].inv;
    return inv && inv->invite_tsx == NULL && inv->neg &&
           pjmedia_sdp_neg_get_state(inv->neg) == PJMEDIA_SDP_NEG_STATE_DONE;
}

/* Same as reinvite_tsx_done() above, but for an outstanding UPDATE
 * transaction (inv->update_tsx) instead of a re-INVITE.
 */
static pj_bool_t update_tsx_done(pjsua_call_id call_id)
{
    pjsip_inv_session *inv;

    if (call_id < 0 || call_id >= (int)pjsua_var.ua_cfg.max_calls)
        return PJ_FALSE;

    inv = pjsua_var.calls[call_id].inv;
    return inv && inv->update_tsx == NULL && inv->neg &&
           pjmedia_sdp_neg_get_state(inv->neg) == PJMEDIA_SDP_NEG_STATE_DONE;
}

static pj_bool_t offerless_reinvite_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.offerless_reinv_seen;
}

static pj_bool_t offerless_opt_callback_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.offerless_opt_seen;
}

static pj_bool_t async_sdp_created(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.async_sdp_answer != NULL;
}

static pj_bool_t first_class_reinvite_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.first_class_reinv_code != 0;
}

static pj_bool_t first_class_sdp_applied(pjsua_call_id call_id)
{
    const pjmedia_sdp_session *local;
    const pjmedia_sdp_session *remote;
    pjsip_inv_session *caller_inv;
    pjsip_inv_session *callee_inv;

    PJ_UNUSED_ARG(call_id);

    caller_inv = pjsua_var.calls[g_ctx.first_class_offer_caller].inv;
    callee_inv = pjsua_var.calls[g_ctx.first_class_offer_callee].inv;
    if (!caller_inv || !caller_inv->neg || !callee_inv || !callee_inv->neg ||
        pjmedia_sdp_neg_get_state(caller_inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_state(callee_inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_active_local(caller_inv->neg, &local) !=
            PJ_SUCCESS ||
        pjmedia_sdp_neg_get_active_remote(callee_inv->neg, &remote) !=
            PJ_SUCCESS ||
        local->media_count < 1 || remote->media_count < 1)
    {
        return PJ_FALSE;
    }

    return local->media[0]->desc.port == g_ctx.first_class_expected_port &&
           remote->media[0]->desc.port == g_ctx.first_class_expected_port;
}

/* True once the given leg has completed a media update since the snapshot
 * taken into med_state_base[].
 */
static pj_bool_t media_state_advanced(pjsua_call_id call_id)
{
    if (call_id < 0 || call_id >= (int)PJ_ARRAY_SIZE(g_ctx.med_state_cnt))
        return PJ_FALSE;
    return g_ctx.med_state_cnt[call_id] > g_ctx.med_state_base[call_id];
}

static pj_bool_t xfer_replaces_new_call_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.xfer_replaces_new_code != 0;
}

static void replaces_request_cb(void *token, pjsip_event *event)
{
    pjsip_transaction *tsx;

    PJ_UNUSED_ARG(token);

    if (event->type != PJSIP_EVENT_TSX_STATE)
        return;

    tsx = event->body.tsx_state.tsx;
    if (tsx->status_code >= 200)
        g_ctx.xfer_replaces_new_code = tsx->status_code;
}

static pj_bool_t call_is_confirmed(pjsua_call_id call_id)
{
    pjsua_call_info ci;

    if (pjsua_call_get_info(call_id, &ci) != PJ_SUCCESS)
        return PJ_FALSE;
    return ci.state == PJSIP_INV_STATE_CONFIRMED;
}

static pj_status_t make_call_with_sdp(pjsua_acc_id acc_id,
                                      const pj_str_t *uri,
                                      const pjsua_call_setting *opt,
                                      const pjmedia_sdp_session *sdp,
                                      pjsua_call_id *call_id)
{
    pjsua_call_op_param param;

    pjsua_call_op_param_default(&param);
    param.opt = opt;
    param.sdp = sdp;
    return pjsua_call_make_call2(acc_id, uri, &param, call_id);
}

static pj_status_t reinvite_with_sdp(pjsua_call_id call_id,
                                     const pjsua_call_setting *opt,
                                     const pjmedia_sdp_session *sdp)
{
    pjsua_call_op_param param;

    pjsua_call_op_param_default(&param);
    param.opt = opt;
    param.sdp = sdp;
    return pjsua_call_reinvite3(call_id, &param);
}

static pj_status_t update_with_sdp(pjsua_call_id call_id,
                                   const pjsua_call_setting *opt,
                                   const pjmedia_sdp_session *sdp)
{
    pjsua_call_op_param param;

    pjsua_call_op_param_default(&param);
    param.opt = opt;
    param.sdp = sdp;
    return pjsua_call_update3(call_id, &param);
}

static pj_status_t establish_app_managed_self_call(
                                      const pjmedia_sdp_session *sdp,
                                      pjsua_call_id *caller,
                                      pjsua_call_id *callee)
{
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;

    g_ctx.initial_app_managed_armed = PJ_TRUE;
    g_ctx.initial_app_managed_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp, caller);
    if (status == PJ_SUCCESS &&
        (!wait_until(&call_is_confirmed, *caller, TEST_TIMEOUT_MSEC) ||
         !g_ctx.initial_app_managed_seen))
    {
        status = PJ_ETIMEDOUT;
    }
    if (status == PJ_SUCCESS) {
        *callee = g_ctx.incoming_call_id;
        if (!wait_until(&call_is_confirmed, *callee, TEST_TIMEOUT_MSEC))
            status = PJ_ETIMEDOUT;
    }
    g_ctx.initial_app_managed_armed = PJ_FALSE;
    return status;
}

static pj_bool_t call_media_slots_initialized(pjsua_call_id call_id,
                                              unsigned count)
{
    pjsua_call *call = &pjsua_var.calls[call_id];
    unsigned i;

    if (call->med_cnt < count || call->med_prov_cnt < count)
        return PJ_FALSE;

    for (i = 0; i < count; ++i) {
        pjsua_call_media *media = &call->media[i];
        pjsua_call_media *prov = &call->media_prov[i];

        if (media->call != call || media->idx != i ||
            media->strm.a.conf_slot != PJSUA_INVALID_ID ||
            !media->tp_auto_del || prov->call != call || prov->idx != i ||
            prov->strm.a.conf_slot != PJSUA_INVALID_ID ||
            !prov->tp_auto_del)
        {
            return PJ_FALSE;
        }
    }

    return PJ_TRUE;
}

/* Tear down every call and pump the event loop until none remain (or a
 * generous cap elapses). Re-issues hangup each round so a leg that only
 * materializes after the first hangup_all() (e.g. an auto-answered incoming
 * leg whose INVITE had not been polled yet) is also cleaned up.
 */
static void drain_all_calls(void)
{
    unsigned i;

    for (i = 0; i < 60 && pjsua_call_get_count() > 0; ++i) {
        pjsua_call_hangup_all();
        pjsua_handle_events(TEST_POLL_MSEC);
    }

    /* Closed media sockets keep their ioqueue slot for
     * PJ_IOQUEUE_KEY_FREE_DELAY msec (safe unregistration), and a max-media
     * loopback call uses 2 legs x PJSUA_MAX_CALL_MEDIA x 2 (RTP+RTCP) sockets
     * which equal the media ioqueue's whole capacity (PJ_IOQUEUE_MAX_HANDLES).
     * Wait out the delay so the slots are
     * recycled before the next sub-test creates new media sockets.
     */
    pump_events(PJ_IOQUEUE_KEY_FREE_DELAY + IOQUEUE_CLEANUP_MARGIN_MSEC);
}

#if PJSUA_HAS_SIPREC
/* Mark every live call as a recording session (PJSIP_INV_REQUIRE_SIPREC),
 * i.e. as if it had been established with Require: siprec. Metadata-only
 * UPDATE/re-INVITE is only accepted on recording sessions, ordinary calls
 * reject them with 488.
 */
static void siprec_test_mark_siprec_sessions(void)
{
    extern struct pjsua_data pjsua_var;
    unsigned i;

    for (i = 0; i < PJSUA_MAX_CALLS; ++i) {
        pjsua_call *call = &pjsua_var.calls[i];
        if (call->inv)
            call->inv->options |= PJSIP_INV_REQUIRE_SIPREC;
    }
}
#endif

/*****************************************************************************
 * Sub-tests
 *****************************************************************************/

static pj_bool_t idle_sound_is_closed(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return !pjsua_var.snd_is_on && pjsua_var.null_snd == NULL;
}

/* Both public null-device transition modes must honor idle auto-close. */
static int test_idle_sound_close(void)
{
    const pj_bool_t avoid_clock_gap[] = {PJ_FALSE, PJ_TRUE};
    int saved_delay = pjsua_var.media_cfg.snd_auto_close_time;
    int rc = -18007;
    unsigned i;

    PJ_LOG(3, (THIS_FILE, "  unused sound device closes"));
    pjsua_var.media_cfg.snd_auto_close_time = 0;
    for (i = 0; i < PJ_ARRAY_SIZE(avoid_clock_gap); ++i) {
        pjsua_null_snd_dev_param param;

        pjsua_null_snd_dev_param_default(&param);
        param.avoid_clock_gap = avoid_clock_gap[i];
        if (pjsua_set_null_snd_dev2(&param) != PJ_SUCCESS)
            goto on_return;
        if (!wait_until(&idle_sound_is_closed, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            PJ_LOG(1, (THIS_FILE, "    idle device stayed open (%s transition)",
                       avoid_clock_gap[i] ? "gapless" : "legacy"));
            rc = -18008;
            goto on_return;
        }
    }
    rc = 0;

on_return:
    pjsua_var.media_cfg.snd_auto_close_time = saved_delay;
    return rc;
}

static pj_status_t idle_sound_get_frame(pjmedia_port *port, pjmedia_frame *frame)
{
    pj_atomic_inc((pj_atomic_t*)port->port_data.pdata);
    frame->type = PJMEDIA_FRAME_TYPE_AUDIO;
    pj_bzero(frame->buf, frame->size);
    return PJ_SUCCESS;
}

static pj_bool_t idle_sound_has_frames(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return pj_atomic_get(g_ctx.idle_sound_frames) > 0;
}

static pj_bool_t idle_sound_is_disconnected(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return pjmedia_conf_get_connect_count(pjsua_var.mconf) == 0;
}

/* A zero-delay timer must not stop a clock before its queued conference
 * connection is applied, whether it is reopened internally or already open.
 * Count frames to detect a silent port.
 */
static int test_idle_sound_connect(void)
{
    const pj_bool_t already_open[] = {PJ_FALSE, PJ_TRUE};
    pj_pool_t *pool = pjsua_pool_create("idle-sound-test", 4096, 4096);
    pjmedia_port *port = NULL;
    pj_atomic_t *frames = NULL;
    pjsua_conf_port_id slot = PJSUA_INVALID_ID;
    int saved_delay = pjsua_var.media_cfg.snd_auto_close_time;
    int rc = -18001;
    unsigned i;

    PJ_LOG(3, (THIS_FILE, "  idle sound close during queued connect"));
    if (!pool)
        return rc;
    if (pj_atomic_create(pool, 0, &frames) != PJ_SUCCESS ||
        pjmedia_null_port_create(pool, pjsua_var.media_cfg.clock_rate,
                                pjsua_var.mconf_cfg.channel_count,
                                pjsua_var.mconf_cfg.samples_per_frame,
                                pjsua_var.mconf_cfg.bits_per_sample,
                                &port) != PJ_SUCCESS)
    {
        goto on_return;
    }
    g_ctx.idle_sound_frames = frames;
    port->port_data.pdata = frames;
    port->get_frame = &idle_sound_get_frame;
    if (pjsua_conf_add_port(pool, port, &slot) != PJ_SUCCESS)
        goto on_return;

    pjsua_var.media_cfg.snd_auto_close_time = 0;
    for (i = 0; i < PJ_ARRAY_SIZE(already_open); ++i) {
        pjsua_null_snd_dev_param param;

        PJ_LOG(3, (THIS_FILE, "    connect with %s device",
                   already_open[i] ? "already open" : "closed"));
        pjsua_null_snd_dev_param_default(&param);
        /* Verify that internal reopening preserves this option. */
        param.avoid_clock_gap = PJ_TRUE;
        if (pjsua_set_null_snd_dev2(&param) != PJ_SUCCESS)
            goto on_return;
        if (!wait_until(&idle_sound_is_closed, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            rc = -18002;
            goto on_return;
        }

        /* Reuse an open device with an idle timer pending in the second case.
         * Do not poll the timer before connecting.
         */
        if (already_open[i] && pjsua_set_null_snd_dev2(&param) != PJ_SUCCESS)
            goto on_return;

        if (pjsua_conf_connect(slot, 0) != PJ_SUCCESS)
            goto on_return;
        pjsua_handle_events(0);

        /* Require fresh frames after processing the due idle timer. */
        pj_atomic_set(frames, 0);
        if (!wait_until(&idle_sound_has_frames, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC) || !pjsua_var.snd_is_on)
        {
            PJ_LOG(1, (THIS_FILE, "    clock stopped (%s device)",
                       already_open[i] ? "already open" : "reopened"));
            rc = -18003;
            goto on_return;
        }
        if (!pjsua_var.snd_avoid_clock_gap) {
            PJ_LOG(1, (THIS_FILE, "    avoid_clock_gap=1 was not preserved"));
            rc = -18011;
            goto on_return;
        }
        if (pjsua_conf_disconnect(slot, 0) != PJ_SUCCESS)
            goto on_return;
        if (!wait_until(&idle_sound_is_disconnected, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            rc = -18009;
            goto on_return;
        }
    }
    rc = 0;

on_return:
    /* Keep a clock running until asynchronous port removal is applied,
     * including when testing a broken build that closed the clock early.
     */
    pjsua_var.media_cfg.snd_auto_close_time = -1;
    if (pjsua_set_null_snd_dev() != PJ_SUCCESS)
        PJ_LOG(2, (THIS_FILE, "    no null sound device for the cleanup"));
    if (slot != PJSUA_INVALID_ID)
        pjsua_conf_remove_port(slot);
    pump_events(MEDIA_SETTLE_MSEC);
    if (port)
        pjmedia_port_destroy(port);
    if (frames)
        pj_atomic_destroy(frames);
    g_ctx.idle_sound_frames = NULL;
    pj_pool_release(pool);
    pjsua_var.media_cfg.snd_auto_close_time = saved_delay;
    pjsua_check_snd_dev_idle();
    return rc;
}

static pj_bool_t idle_sound_call_is_ringing(pjsua_call_id call_id)
{
    pjsua_call_info ci;

    return pjsua_call_get_info(call_id, &ci) == PJ_SUCCESS &&
           ci.state == PJSIP_INV_STATE_EARLY &&
           ci.last_status == PJSIP_SC_RINGING;
}

static pj_bool_t idle_sound_timer_is_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return !pjsua_var.snd_idle_timer.id;
}

/* Call setup must keep sound open while ringing, both when it opens the
 * device internally and when it reuses a device with an idle timer armed.
 * After hangup, sound must still close when idle.
 */
static int test_idle_sound_call_setup(void)
{
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsua_call_id caller = PJSUA_INVALID_ID;
    int saved_delay = pjsua_var.media_cfg.snd_auto_close_time;
    int rc = -18004;
    unsigned i;

    PJ_LOG(3, (THIS_FILE, "  idle sound close during call setup"));
    g_ctx.idle_sound_ringing = PJ_TRUE;
    for (i = 0; i < 2; ++i) {
        PJ_LOG(3, (THIS_FILE, "    call with %s device",
                   i ? "already open" : "closed"));
        pjsua_var.media_cfg.snd_auto_close_time = 0;
        if (pjsua_set_null_snd_dev() != PJ_SUCCESS)
            goto on_return;
        if (!wait_until(&idle_sound_is_closed, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            goto on_return;
        }

        pjsua_var.media_cfg.snd_auto_close_time = 1;
        if (i != 0 &&
            pjsua_set_snd_dev(PJSUA_SND_NULL_DEV, PJSUA_SND_NULL_DEV) !=
                PJ_SUCCESS)
        {
            goto on_return;
        }

        caller = PJSUA_INVALID_ID;
        if (pjsua_call_make_call(g_ctx.acc_id, &uri, NULL, NULL, NULL,
                                 &caller) != PJ_SUCCESS)
        {
            goto on_return;
        }
        if (!wait_until(&idle_sound_call_is_ringing, caller, TEST_TIMEOUT_MSEC))
            goto on_return;

        /* Wait for any pending idle timer to finish, so a slow runner cannot
         * pass before the active-call check runs. No bridge connection should
         * keep the device open on its own.
         */
        if (!wait_until(&idle_sound_timer_is_done, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            PJ_LOG(1, (THIS_FILE, "    idle timer did not finish while ringing"));
            rc = -18010;
            goto on_return;
        }
        if (!pjsua_var.snd_is_on ||
            !idle_sound_call_is_ringing(caller) ||
            pjmedia_conf_get_connect_count(pjsua_var.mconf) != 0)
        {
            PJ_LOG(1, (THIS_FILE, "    sound closed while ringing (%s device)",
                       i ? "already open" : "reopened"));
            rc = -18005;
            goto on_return;
        }

        drain_all_calls();
        if (!wait_until(&idle_sound_is_closed, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            rc = -18006;
            goto on_return;
        }
    }
    rc = 0;

on_return:
    drain_all_calls();
    g_ctx.idle_sound_ringing = PJ_FALSE;
    pjsua_var.media_cfg.snd_auto_close_time = saved_delay;
    return rc;
}

/* Outgoing make_call() bounds. The rejected settings return before any
 * dialog/media is created, so no call slot leaks (make_call cleans up on
 * error).
 */
static int test_make_call_bounds(void)
{
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;

    PJ_LOG(3, (THIS_FILE, "  outgoing make_call bounds"));

    /* Per-field over limit -> PJ_ETOOMANY. */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = PJSUA_MAX_CALL_MEDIA + 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_ETOOMANY) {
        PJ_LOG(1, (THIS_FILE, "    expected PJ_ETOOMANY (aud over limit), "
                   "got %d", status));
        return -1100;
    }

    /* Combined sum over limit (aud == max, +1 text) -> PJ_ETOOMANY. */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = PJSUA_MAX_CALL_MEDIA;
    opt.vid_cnt = 0;
    opt.txt_cnt = 1;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_ETOOMANY) {
        PJ_LOG(1, (THIS_FILE, "    expected PJ_ETOOMANY (sum over limit), "
                   "got %d", status));
        return -1101;
    }

    /* Combined sum exactly at the limit is accepted (not rejected by the
     * bounds check). Tear the resulting call down immediately.
     */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = PJSUA_MAX_CALL_MEDIA;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    boundary count (== max) failed (%d)",
                   status));
        return -1102;
    }
    if (status == PJ_SUCCESS && cid != PJSUA_INVALID_ID)
        pjsua_call_hangup(cid, 0, NULL, NULL);

    /* Tear down the boundary call and its (possibly late) answered peer. */
    drain_all_calls();

    return 0;
}

/* Establish a loopback call, verifying answer2() rejects an over-limit
 * setting, then exercise the reinit/reoffer overflow guard: a re-INVITE
 * that disables the audio m-line and requests a full set of a second media
 * type would retain the audio line and append the new ones, overflowing the
 * media array; it must be rejected with PJ_ETOOMANY without crashing.
 */
static int test_reinvite_reinit_bounds(void)
{
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    pjsua_call_info ci;

    PJ_LOG(3, (THIS_FILE, "  answer2 bounds + reinit/reoffer overflow guard"));

    g_ctx.answer2_overlimit_status = PJ_SUCCESS;
    g_ctx.incoming_seen = PJ_FALSE;

    /* Place a single-audio call to ourselves; on_incoming_call answers it. */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        return -1200;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        pjsua_call_hangup_all();
        return -1201;
    }

    /* answer2() must have rejected the over-limit probe. */
    if (!g_ctx.incoming_seen) {
        PJ_LOG(1, (THIS_FILE, "    on_incoming_call never ran"));
        pjsua_call_hangup_all();
        return -1202;
    }
    if (g_ctx.answer2_overlimit_status != PJ_ETOOMANY) {
        PJ_LOG(1, (THIS_FILE, "    answer2 over-limit expected PJ_ETOOMANY, "
                   "got %d", g_ctx.answer2_overlimit_status));
        pjsua_call_hangup_all();
        return -1203;
    }

    /* Re-INVITE: disable audio and request PJSUA_MAX_CALL_MEDIA text m-lines.
     * apply_call_setting() accepts it (sum == max), but the existing audio
     * m-line is retained (media count never decreases) so the effective
     * count would be max+1. The reinit guard must reject with PJ_ETOOMANY.
     */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 0;
    opt.vid_cnt = 0;
    opt.txt_cnt = PJSUA_MAX_CALL_MEDIA;
    status = pjsua_call_reinvite2(cid, &opt, NULL);
    if (status != PJ_ETOOMANY) {
        PJ_LOG(1, (THIS_FILE, "    reinvite reinit-overflow expected "
                   "PJ_ETOOMANY, got %d", status));
        pjsua_call_hangup_all();
        return -1204;
    }

    /* The call must survive the rejected re-INVITE. */
    if (pjsua_call_get_info(cid, &ci) != PJ_SUCCESS ||
        ci.state != PJSIP_INV_STATE_CONFIRMED)
    {
        PJ_LOG(1, (THIS_FILE, "    call not alive after rejected reinvite"));
        pjsua_call_hangup_all();
        return -1205;
    }

    /* Clean up. */
    drain_all_calls();

    return 0;
}

static int test_app_managed_mode_immutability(void)
{
    pjsua_call_setting opt;
    pjsua_acc_config acc_cfg;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status, cancel_status;
    pjsip_tx_data *tdata = NULL;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee;
    const pjmedia_sdp_session *active;
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  app-managed mode immutability"));

    pool = pjsua_pool_create("app-managed-test", 4096, 4096);
    if (!pool)
        return -1250;

    g_ctx.incoming_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &caller);
    if (status != PJ_SUCCESS) {
        rc = -1251;
        goto on_return;
    }
    if (!wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.incoming_seen)
    {
        rc = -1252;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;

    status = pjmedia_sdp_neg_get_active_local(
                                pjsua_var.calls[caller].inv->neg, &active);
    if (status != PJ_SUCCESS ||
        pjsua_call_set_sdp(caller, active) != PJ_EINVALIDOP ||
        reinvite_with_sdp(caller, NULL, active) != PJ_EINVALIDOP ||
        update_with_sdp(caller, NULL, active) != PJ_EINVALIDOP)
    {
        rc = -1261;
        goto on_return;
    }

    status = pjmedia_sdp_neg_modify_local_offer2(
                            pjsua_var.calls[caller].inv->pool_prov,
                            pjsua_var.calls[caller].inv->neg,
                            pjsua_var.calls[caller].inv->sdp_neg_flags,
                            active);
    if (status != PJ_SUCCESS) {
        rc = -1262;
        goto on_return;
    }

    status = pjsip_inv_update(pjsua_var.calls[caller].inv, NULL, active,
                              &tdata);
    if (tdata)
        pjsip_tx_data_dec_ref(tdata);
    cancel_status = pjmedia_sdp_neg_cancel_offer(
                            pjsua_var.calls[caller].inv->neg);
    if (status != PJ_EINVALIDOP || cancel_status != PJ_SUCCESS)
    {
        rc = -1262;
        goto on_return;
    }

    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1253;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;

    acc_cfg.media_app_managed = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1254;
        goto on_return;
    }

    g_ctx.answer_rollback_armed = PJ_TRUE;
    g_ctx.answer_rollback_inject = PJ_FALSE;
    g_ctx.answer_rollback_caller = caller;
    g_ctx.answer_rollback_callee = callee;
    g_ctx.answer_rollback_reinv_code = 0;
    status = pjsua_call_reinvite2(caller, NULL, NULL);

    acc_cfg.media_app_managed = PJ_FALSE;
    pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);

    if (status != PJ_SUCCESS ||
        (pjsua_var.calls[caller].opt.flag &
         PJSUA_CALL_MEDIA_APP_MANAGED) != 0)
    {
        rc = -1255;
        goto on_return;
    }
    if (!wait_until(&answer_rollback_done, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.answer_rollback_reinv_code != PJSIP_SC_OK)
    {
        rc = -1256;
        goto on_return;
    }

    g_ctx.answer_rollback_inject = PJ_TRUE;
    g_ctx.answer_rollback_set_status = PJ_EUNKNOWN;
    g_ctx.answer_rollback_reinv_code = 0;
    status = pjsua_call_reinvite2(caller, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&answer_rollback_done, PJSUA_INVALID_ID, TEST_TIMEOUT_MSEC))
    {
        rc = -1257;
        goto on_return;
    }
    if (g_ctx.answer_rollback_set_status != PJ_SUCCESS ||
        g_ctx.answer_rollback_reinv_code !=
            PJSIP_SC_NOT_ACCEPTABLE_HERE)
    {
        rc = -1258;
        goto on_return;
    }
    if (!call_is_confirmed(caller) || !call_is_confirmed(callee)) {
        rc = -1259;
        goto on_return;
    }

    g_ctx.answer_rollback_inject = PJ_FALSE;
    g_ctx.answer_rollback_reinv_code = 0;
    status = pjsua_call_reinvite2(caller, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&answer_rollback_done, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.answer_rollback_reinv_code != PJSIP_SC_OK)
    {
        rc = -1260;
    }

on_return:
    if (acc_cfg_valid) {
        acc_cfg.media_app_managed = PJ_FALSE;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    g_ctx.answer_rollback_armed = PJ_FALSE;
    g_ctx.answer_rollback_inject = PJ_FALSE;
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

static int test_initial_app_managed_answer(void)
{
    static const char sdp_str[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n"
        "m=audio 4002 RTP/AVP 0\r\n";
    pjsua_acc_config acc_cfg;
    pjsua_call_setting opt;
    pjmedia_sdp_session *sdp;
    pjmedia_sdp_session *offer;
    pjmedia_sdp_session *invalid;
    pjmedia_sdp_session *oversized;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee = PJSUA_INVALID_ID;
    pjsua_call_id invalid_call = PJSUA_INVALID_ID;
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  initial app-managed SDP answer"));

    pool = pjsua_pool_create("initial-app-answer", 4096, 4096);
    if (!pool)
        return -1279;

    status = parse_sdp_text(pool, sdp_str, &sdp);
    if (status != PJ_SUCCESS) {
        rc = -1280;
        goto on_return;
    }

    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1281;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &invalid_call);
    if (status != PJ_EINVALIDOP || invalid_call != PJSUA_INVALID_ID) {
        rc = -1278;
        goto on_return;
    }
    opt.flag &= ~PJSUA_CALL_MEDIA_APP_MANAGED;

    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp,
                                &invalid_call);
    if (status != PJ_EINVALIDOP || invalid_call != PJSUA_INVALID_ID) {
        rc = -1282;
        goto on_return;
    }

    acc_cfg.media_app_managed = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1283;
        goto on_return;
    }

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &invalid_call);
    if (status != PJ_EINVALIDOP || invalid_call != PJSUA_INVALID_ID) {
        rc = -1277;
        goto on_return;
    }

    oversized = create_oversized_sdp(pool, sdp);
    if (!oversized) {
        rc = -1284;
        goto on_return;
    }

    opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
    opt.aud_cnt = 0;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    invalid = create_missing_conn_sdp(pool, sdp);
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, invalid,
                                &invalid_call);
    if (status != PJMEDIA_SDP_EMISSINGCONN ||
        invalid_call != PJSUA_INVALID_ID)
    {
        rc = -1285;
        goto on_return;
    }

    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, oversized,
                                &invalid_call);
    if (status != PJ_ETOOMANY || invalid_call != PJSUA_INVALID_ID) {
        rc = -1286;
        goto on_return;
    }

    g_ctx.initial_app_managed_armed = PJ_TRUE;
    g_ctx.initial_app_managed_seen = PJ_FALSE;
    g_ctx.initial_app_managed_remote_offer = PJ_FALSE;
    g_ctx.initial_app_managed_plain_status = PJ_SUCCESS;
    g_ctx.initial_app_managed_progress_status = PJ_EUNKNOWN;
    g_ctx.app_managed_bodyless_progress_seen = PJ_FALSE;
    g_ctx.initial_app_managed_invalid_status = PJ_SUCCESS;
    g_ctx.initial_app_managed_oversize_status = PJ_SUCCESS;
    g_ctx.initial_app_managed_answer_status = PJ_EUNKNOWN;
    g_ctx.initial_app_managed_mismatch_result = 0;

    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp, &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -1287;
        goto on_return;
    }

    /* The caller reaching CONFIRMED only means it has processed the 200
     * OK; the callee only reaches CONFIRMED once it has processed the
     * ACK, which is a separate, independently-scheduled packet. Wait for
     * it explicitly instead of assuming it is already done.
     */
    if (!wait_until(&call_is_confirmed, g_ctx.incoming_call_id,
                    TEST_TIMEOUT_MSEC))
    {
        rc = -1288;
        goto on_return;
    }

    if (!g_ctx.initial_app_managed_seen ||
        !g_ctx.initial_app_managed_remote_offer ||
        g_ctx.initial_app_managed_plain_status != PJ_EINVALIDOP ||
        g_ctx.initial_app_managed_progress_status != PJ_SUCCESS ||
        !g_ctx.app_managed_bodyless_progress_seen ||
        g_ctx.initial_app_managed_invalid_status !=
            PJMEDIA_SDP_EMISSINGCONN ||
        g_ctx.initial_app_managed_oversize_status != PJ_ETOOMANY ||
        g_ctx.initial_app_managed_answer_status != PJ_SUCCESS ||
        g_ctx.initial_app_managed_mismatch_result != 0 ||
        pjsua_var.calls[caller].med_cnt != 2 ||
        pjsua_var.calls[g_ctx.incoming_call_id].med_cnt != 2 ||
        pjsua_var.calls[caller].media[0].tp != NULL ||
        pjsua_var.calls[caller].media[1].tp != NULL ||
        pjsua_var.calls[g_ctx.incoming_call_id].media[0].tp != NULL ||
        pjsua_var.calls[g_ctx.incoming_call_id].media[1].tp != NULL ||
        !call_media_slots_initialized(caller, 2) ||
        !call_media_slots_initialized(g_ctx.incoming_call_id, 2))
    {
        rc = -1289;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;

    invalid = create_missing_rtpmap_sdp(pool, sdp);
    status = pjsua_call_set_sdp(caller, invalid);
    if (status != PJMEDIA_SDP_EMISSINGRTPMAP) {
        rc = -1290;
        goto on_return;
    }

    status = reinvite_with_sdp(caller, NULL, invalid);
    if (status != PJMEDIA_SDP_EMISSINGRTPMAP) {
        rc = -1291;
        goto on_return;
    }

    status = update_with_sdp(caller, NULL, invalid);
    if (status != PJMEDIA_SDP_EMISSINGRTPMAP) {
        rc = -1292;
        goto on_return;
    }

    status = pjsua_call_set_sdp(caller, oversized);
    if (status != PJ_ETOOMANY) {
        rc = -1293;
        goto on_return;
    }

    status = reinvite_with_sdp(caller, NULL, oversized);
    if (status != PJ_ETOOMANY) {
        rc = -1294;
        goto on_return;
    }

    status = update_with_sdp(caller, NULL, oversized);
    if (status != PJ_ETOOMANY) {
        rc = -1295;
        goto on_return;
    }

    g_ctx.first_class_offer_armed = PJ_TRUE;
    g_ctx.first_class_offer_caller = caller;
    g_ctx.first_class_offer_callee = callee;
    g_ctx.first_class_set_status = PJ_EUNKNOWN;
    g_ctx.first_class_offer_count = 0;
    g_ctx.first_class_reinv_code = 0;
    g_ctx.first_class_update_code = 0;

    offer = pjmedia_sdp_session_clone(pool, sdp);
    offer->media[0]->desc.port = 4100;
    offer->media[1]->desc.port = 4102;
    g_ctx.first_class_expected_port = 4100;
    status = reinvite_with_sdp(caller, NULL, offer);
    if (status != PJ_SUCCESS ||
        !wait_until(&first_class_sdp_applied, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.first_class_set_status != PJ_SUCCESS ||
        g_ctx.first_class_offer_count != 1 ||
        g_ctx.first_class_reinv_code != PJSIP_SC_OK)
    {
        rc = -1296;
        goto on_return;
    }
    PJ_LOG(3,(THIS_FILE, "    reinvite3/set_sdp answer applied"));

    offer = pjmedia_sdp_session_clone(pool, sdp);
    offer->media[0]->desc.port = 4200;
    offer->media[1]->desc.port = 4202;
    g_ctx.first_class_expected_port = 4200;
    g_ctx.first_class_set_status = PJ_EUNKNOWN;
    g_ctx.first_class_update_code = 0;
    status = pjsua_call_set_sdp(caller, offer);
    if (status == PJ_SUCCESS)
        status = pjsua_call_update(caller, 0, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&first_class_sdp_applied, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.first_class_set_status != PJ_SUCCESS ||
        g_ctx.first_class_offer_count != 2 ||
        g_ctx.first_class_update_code != PJSIP_SC_OK)
    {
        rc = -1297;
        goto on_return;
    }
    PJ_LOG(3,(THIS_FILE, "    set_sdp/update answer applied"));

    offer = pjmedia_sdp_session_clone(pool, sdp);
    offer->media[0]->desc.port = 4300;
    offer->media[1]->desc.port = 4302;
    g_ctx.first_class_expected_port = 4300;
    g_ctx.first_class_set_status = PJ_EUNKNOWN;
    g_ctx.first_class_update_code = 0;
    status = update_with_sdp(caller, NULL, offer);
    if (status != PJ_SUCCESS ||
        !wait_until(&first_class_sdp_applied, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.first_class_set_status != PJ_SUCCESS ||
        g_ctx.first_class_offer_count != 3 ||
        g_ctx.first_class_update_code != PJSIP_SC_OK)
    {
        rc = -1298;
        goto on_return;
    }
    PJ_LOG(3,(THIS_FILE, "    update3/set_sdp answer applied"));

    offer = pjmedia_sdp_session_clone(pool, sdp);
    offer->media[0]->desc.port = 0;
    offer->media[1]->desc.port = 0;
    g_ctx.first_class_expected_port = 0;
    g_ctx.first_class_set_status = PJ_EUNKNOWN;
    g_ctx.first_class_reinv_code = 0;
    status = reinvite_with_sdp(caller, NULL, offer);
    if (status != PJ_SUCCESS ||
        !wait_until(&first_class_sdp_applied, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.first_class_set_status != PJ_SUCCESS ||
        g_ctx.first_class_offer_count != 4 ||
        g_ctx.first_class_reinv_code != PJSIP_SC_OK)
    {
        rc = -1299;
        goto on_return;
    }
    PJ_LOG(3,(THIS_FILE, "    all-disabled app SDP offer applied"));

    offer = pjmedia_sdp_session_clone(pool, sdp);
    offer->media[0]->desc.port = 4400;
    offer->media[1]->desc.port = 4402;
    g_ctx.first_class_expected_port = 4400;
    g_ctx.first_class_reinv_code = 0;
    g_ctx.offerless_reinv_seen = PJ_FALSE;
    g_ctx.offerless_reinv_set_status = PJ_EUNKNOWN;
    g_ctx.offerless_reinv_armed = PJ_TRUE;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&offerless_reinvite_seen, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -1300;
        goto on_return;
    }
    status = pjsua_call_answer_with_sdp(callee, offer, NULL,
                                        PJSIP_SC_OK, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&first_class_sdp_applied, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.offerless_reinv_set_status != PJ_SUCCESS ||
        g_ctx.first_class_reinv_code != PJSIP_SC_OK)
    {
        rc = -1301;
        goto on_return;
    }
    PJ_LOG(3,(THIS_FILE, "    offerless re-INVITE app offer applied"));
    g_ctx.offerless_reinv_armed = PJ_FALSE;

    g_ctx.first_class_reinv_code = 0;
    g_ctx.offerless_armed = PJ_TRUE;
    g_ctx.offerless_caller_set_status = PJ_EUNKNOWN;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&first_class_reinvite_done, caller, TEST_TIMEOUT_MSEC) ||
        g_ctx.first_class_reinv_code != PJSIP_SC_OK ||
        g_ctx.offerless_caller_set_status != PJ_SUCCESS ||
        /* The callee negotiates the answer when it receives the ACK. */
        !wait_until(&first_class_sdp_applied, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1302;
        goto on_return;
    }
    PJ_LOG(3,(THIS_FILE, "    active app SDP re-offered automatically"));

    status = pjsua_call_set_hold(caller, NULL);
    if (status != PJ_EINVALIDOP)
        rc = -1303;

#if PJSUA_HAS_VIDEO
    {
        static const pjsua_call_vid_strm_op ops[] = {
            PJSUA_CALL_VID_STRM_ADD,
            PJSUA_CALL_VID_STRM_REMOVE,
            PJSUA_CALL_VID_STRM_CHANGE_DIR,
            PJSUA_CALL_VID_STRM_CHANGE_CAP_DEV,
            PJSUA_CALL_VID_STRM_START_TRANSMIT,
            PJSUA_CALL_VID_STRM_STOP_TRANSMIT,
            PJSUA_CALL_VID_STRM_SEND_KEYFRAME
        };
        unsigned i;

        for (i = 0; i < PJ_ARRAY_SIZE(ops); ++i) {
            status = pjsua_call_set_vid_strm(caller, ops[i], NULL);
            if (status != PJ_EINVALIDOP) {
                rc = -1304;
                goto on_return;
            }
        }
    }
#endif

on_return:
    g_ctx.initial_app_managed_armed = PJ_FALSE;
    g_ctx.first_class_offer_armed = PJ_FALSE;
    g_ctx.offerless_reinv_armed = PJ_FALSE;
    g_ctx.offerless_armed = PJ_FALSE;
    if (acc_cfg_valid) {
        acc_cfg.media_app_managed = PJ_FALSE;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

static int test_app_managed_offerless_invite(void)
{
    pjsua_acc_config acc_cfg;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  app-managed offerless INVITE (3PCC)"));

    pool = pjsua_pool_create("offerless-invite", 4096, 4096);
    if (!pool)
        return -1310;

    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1311;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;

    acc_cfg.media_app_managed = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1312;
        goto on_return;
    }

    g_ctx.offerless_armed = PJ_TRUE;
    g_ctx.offerless_neg_null = PJ_FALSE;
    g_ctx.offerless_neg_still_null = PJ_FALSE;
    g_ctx.offerless_progress_status = PJ_SUCCESS;
    g_ctx.app_managed_bodyless_progress_seen = PJ_FALSE;
    g_ctx.offerless_ringing_status = PJ_EUNKNOWN;
    g_ctx.offerless_plain_status = PJ_SUCCESS;
    g_ctx.offerless_set_status = PJ_EUNKNOWN;
    g_ctx.offerless_caller_set_status = PJ_EUNKNOWN;
    g_ctx.offerless_answer_status = PJ_EUNKNOWN;
    g_ctx.offerless_rollback_status = PJ_EUNKNOWN;
    g_ctx.offerless_rollback_neg_null = PJ_FALSE;
    g_ctx.offerless_retry_plain_status = PJ_SUCCESS;
    g_ctx.incoming_call_id = PJSUA_INVALID_ID;

    pjsua_call_setting_default(&opt);
    opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED | PJSUA_CALL_NO_SDP_OFFER;
    opt.aud_cnt = 0;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -1313;
        goto on_return;
    }

    if (!wait_until(&call_is_confirmed, g_ctx.incoming_call_id,
                    TEST_TIMEOUT_MSEC))
    {
        rc = -1314;
        goto on_return;
    }

    /* The INVITE carried no offer, so the callee's negotiator did not exist
     * yet. Answering with a code that carries SDP must then be rejected until
     * the application supplies its own offer.
     */
    if (!g_ctx.offerless_neg_null ||
        !g_ctx.offerless_neg_still_null ||
        g_ctx.offerless_progress_status != PJ_SUCCESS ||
        !g_ctx.app_managed_bodyless_progress_seen ||
        g_ctx.offerless_ringing_status != PJ_SUCCESS ||
        g_ctx.offerless_plain_status != PJ_EINVALIDOP ||
        g_ctx.offerless_rollback_status != PJ_ETOOMANY ||
        !g_ctx.offerless_rollback_neg_null ||
        g_ctx.offerless_retry_plain_status != PJ_EINVALIDOP ||
        g_ctx.offerless_set_status != PJ_SUCCESS ||
        g_ctx.offerless_answer_status != PJ_SUCCESS ||
        g_ctx.offerless_caller_set_status != PJ_SUCCESS)
    {
        rc = -1315;
        goto on_return;
    }

    /* The established call must carry the application's media, and PJSUA must
     * still own no media transport for it.
     */
    if (pjsua_var.calls[caller].med_cnt != 2 ||
        pjsua_var.calls[g_ctx.incoming_call_id].med_cnt != 2 ||
        pjsua_var.calls[caller].media[0].tp != NULL ||
    pjsua_var.calls[caller].media[1].tp != NULL ||
    pjsua_var.calls[g_ctx.incoming_call_id].media[0].tp != NULL ||
    pjsua_var.calls[g_ctx.incoming_call_id].media[1].tp != NULL)
    {
        rc = -1316;
        goto on_return;
    }

on_return:
    g_ctx.offerless_armed = PJ_FALSE;
    if (acc_cfg_valid) {
        acc_cfg.media_app_managed = PJ_FALSE;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

static void on_early_update_tsx(void *token, pjsip_event *e)
{
    PJ_UNUSED_ARG(token);

    if (e->type == PJSIP_EVENT_TSX_STATE)
        g_ctx.early_update_code = e->body.tsx_state.tsx->status_code;
}

static pj_bool_t early_update_answered(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.early_update_code >= 200;
}

/* The callee of an INVITE without offer creates its media only when it
 * answers the call, so an UPDATE with an offer while it is still ringing
 * can't be answered and must get 488.
 */
static int test_early_update_offer_before_media(void)
{
    static const pjsip_method UPDATE_METHOD = { PJSIP_OTHER_METHOD,
                                                {"UPDATE", 6}};
    static const char offer[] =
        "v=0\r\n"
        "o=- 1 1 IN IP4 127.0.0.1\r\n"
        "s=-\r\n"
        "c=IN IP4 127.0.0.1\r\n"
        "t=0 0\r\n"
        "m=audio 4000 RTP/AVP 0\r\n";
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_str_t type, subtype, text;
    pjsua_call_setting opt;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_info ci;
    pjsip_tx_data *tdata;
    pj_status_t status;
    int rc = -19001;

    PJ_LOG(3, (THIS_FILE, "  early UPDATE offer before the callee media"));

    g_ctx.early_update_armed = PJ_TRUE;
    g_ctx.early_update_code = 0;
    g_ctx.incoming_call_id = PJSUA_INVALID_ID;

    pjsua_call_setting_default(&opt);
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    if (pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                             &caller) != PJ_SUCCESS ||
        !wait_until(&idle_sound_call_is_ringing, caller, TEST_TIMEOUT_MSEC))
    {
        goto on_return;
    }

    if (g_ctx.incoming_call_id == PJSUA_INVALID_ID ||
        pjsua_var.calls[g_ctx.incoming_call_id].med_cnt != 0)
    {
        rc = -19002;
        goto on_return;
    }

    status = pjsip_dlg_create_request(pjsua_var.calls[caller].inv->dlg,
                                      &UPDATE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        rc = -19003;
        goto on_return;
    }
    tdata->msg->body = pjsip_msg_body_create(tdata->pool,
                                             pj_cstr(&type, "application"),
                                             pj_cstr(&subtype, "sdp"),
                                             pj_cstr(&text, offer));

    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1, NULL,
                                      &on_early_update_tsx);
    if (status != PJ_SUCCESS ||
        !wait_until(&early_update_answered, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC))
    {
        rc = -19004;
        goto on_return;
    }

    /* The rejected offer must not end the call */
    if (g_ctx.early_update_code != PJSIP_SC_NOT_ACCEPTABLE_HERE ||
        pjsua_call_get_info(g_ctx.incoming_call_id, &ci) != PJ_SUCCESS ||
        ci.state != PJSIP_INV_STATE_EARLY)
    {
        PJ_LOG(1, (THIS_FILE, "    UPDATE got %d, expecting 488",
                   g_ctx.early_update_code));
        rc = -19005;
        goto on_return;
    }

    rc = 0;

on_return:
    g_ctx.early_update_armed = PJ_FALSE;
    drain_all_calls();
    return rc;
}

static pj_bool_t rejected_call_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.rejected_seen;
}

/* An incoming call rejected for its invalid SDP, from a URI too long to be
 * printed: the rejected call callback must still get valid string lengths.
 */
static int test_rejected_call_long_uri(void)
{
    char user[PJSIP_MAX_URL_SIZE + 1];
    char from_buf[PJSIP_MAX_URL_SIZE + 32];
    pj_str_t target, from, type, subtype, text;
    pjsip_tx_data *tdata;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  rejected incoming call with a long From URI"));

    g_ctx.rejected_seen = PJ_FALSE;
    g_ctx.rejected_code = 0;
    g_ctx.rejected_local_slen = -1;
    g_ctx.rejected_remote_slen = -1;

    pj_memset(user, 'a', sizeof(user) - 1);
    user[sizeof(user) - 1] = '\0';
    pj_ansi_snprintf(from_buf, sizeof(from_buf), "sip:%s@127.0.0.1", user);

    target = pj_str(g_ctx.self_uri);
    from = pj_str(from_buf);
    status = pjsip_endpt_create_request(pjsua_var.endpt, &pjsip_invite_method,
                                        &target, &from, &target, &target,
                                        NULL, -1, NULL, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "    failed to create INVITE"));
        return -19101;
    }

    type = pj_str("application");
    subtype = pj_str("sdp");
    text = pj_str("x");
    tdata->msg->body = pjsip_msg_body_create(tdata->pool, &type, &subtype,
                                             &text);

    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&rejected_call_seen, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC))
    {
        rc = -19102;
        goto on_return;
    }

    if (g_ctx.rejected_code < 300 || g_ctx.rejected_local_slen <= 0 ||
        g_ctx.rejected_remote_slen != 0)
    {
        PJ_LOG(1, (THIS_FILE, "    rejected with %d, local_info.slen %d, "
                   "remote_info.slen %d", g_ctx.rejected_code,
                   (int)g_ctx.rejected_local_slen,
                   (int)g_ctx.rejected_remote_slen));
        rc = -19103;
        goto on_return;
    }

    rc = 0;

on_return:
    drain_all_calls();
    return rc;
}

static int test_outgoing_app_managed_reoffer_rejection(void)
{
    pjsua_call_setting opt;
    pjmedia_sdp_session *sdp;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  outgoing app-managed re-offer rejection"));

    pool = pjsua_pool_create("app-managed-uac", 4096, 4096);
    if (!pool)
        return -1270;

    status = parse_sdp_text(pool, app_managed_audio_sdp, &sdp);
    if (status != PJ_SUCCESS) {
        rc = -1271;
        goto on_return;
    }

    g_ctx.incoming_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp, &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.incoming_seen)
    {
        rc = -1272;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;
    if (!wait_until(&call_is_confirmed, callee, TEST_TIMEOUT_MSEC)) {
        rc = -1273;
        goto on_return;
    }

    g_ctx.answer_rollback_armed = PJ_TRUE;
    g_ctx.answer_rollback_inject = PJ_FALSE;
    g_ctx.answer_rollback_reject = PJ_TRUE;
    g_ctx.answer_rollback_caller = callee;
    g_ctx.answer_rollback_callee = caller;
    g_ctx.answer_rollback_set_status = PJ_EUNKNOWN;
    g_ctx.answer_rollback_reinv_code = 0;
    status = pjsua_call_reinvite2(callee, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&answer_rollback_done, PJSUA_INVALID_ID, TEST_TIMEOUT_MSEC))
    {
        rc = -1274;
        goto on_return;
    }
    if (g_ctx.answer_rollback_set_status != PJ_SUCCESS ||
        g_ctx.answer_rollback_reinv_code !=
            PJSIP_SC_NOT_ACCEPTABLE_HERE ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1275;
    }

on_return:
    g_ctx.answer_rollback_armed = PJ_FALSE;
    g_ctx.answer_rollback_inject = PJ_FALSE;
    g_ctx.answer_rollback_reject = PJ_FALSE;
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

/* A pending LOCAL_OFFER negotiator must not let a second, offerless UPDATE
 * reuse (and resend) the still-outstanding re-INVITE's offer: that would
 * overlap two offer-bearing transactions on the same dialog (RFC 3311
 * Section 5.1). Must be rejected with PJ_EINVALIDOP.
 */
static int test_outgoing_app_managed_overlapping_offer(void)
{
    pjsua_call_setting opt;
    pjmedia_sdp_session *sdp, *reinvite_sdp;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee;
    pjsip_inv_session *inv;
    pjsip_transaction *reinvite_tsx;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  outgoing app-managed overlapping offer "
                          "rejected"));

    pool = pjsua_pool_create("app-managed-overlap", 4096, 4096);
    if (!pool)
        return -1320;

    status = parse_sdp_text(pool, app_managed_audio_sdp, &sdp);
    if (status != PJ_SUCCESS) {
        rc = -1321;
        goto on_return;
    }

    status = parse_sdp_text(pool, app_managed_audio_reoffer_sdp,
                            &reinvite_sdp);
    if (status != PJ_SUCCESS) {
        rc = -1322;
        goto on_return;
    }

    g_ctx.incoming_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp, &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.incoming_seen)
    {
        rc = -1323;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;
    if (!wait_until(&call_is_confirmed, callee, TEST_TIMEOUT_MSEC)) {
        rc = -1324;
        goto on_return;
    }

    inv = pjsua_var.calls[caller].inv;

    /* Send a re-INVITE carrying a new offer, but don't pump the event
     * loop yet: the INVITE transaction stays outstanding, with the
     * negotiator parked in LOCAL_OFFER state and inv->invite_tsx set.
     */
    status = reinvite_with_sdp(caller, NULL, reinvite_sdp);
    if (status != PJ_SUCCESS || !inv->invite_tsx ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        rc = -1325;
        goto on_return;
    }
    reinvite_tsx = inv->invite_tsx;

    /* Attempting to send an UPDATE now (with no app-supplied offer, so
     * PJSUA falls back to the call's active/pending local SDP in
     * passthrough mode) must be rejected: the offer sent by the
     * re-INVITE above is still outstanding and must not be duplicated
     * into an overlapping UPDATE transaction.
     */
    status = update_with_sdp(caller, NULL, NULL);
    if (status != PJ_EINVALIDOP ||
        inv->invite_tsx != reinvite_tsx ||
        inv->update_tsx != NULL ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        rc = -1326;
        goto on_return;
    }

    /* Let the pending re-INVITE complete normally and confirm the call
     * is still healthy afterwards, and that the negotiator settles back
     * to DONE (i.e. the blocked UPDATE attempt left no side effect).
     */
    if (!wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1327;
        goto on_return;
    }

    /* The negotiator must now accept a fresh UPDATE again. */
    status = update_with_sdp(caller, NULL, NULL);
    if (status != PJ_SUCCESS) {
        rc = -1328;
        goto on_return;
    }
    if (!wait_until(&update_tsx_done, caller, TEST_TIMEOUT_MSEC)) {
        rc = -1329;
    }

on_return:
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

/* Mirror of test_outgoing_app_managed_overlapping_offer(), reversed: an
 * outstanding UPDATE offer must not be resent via a fallback re-INVITE.
 */
static int test_outgoing_app_managed_overlapping_reinvite(void)
{
    pjsua_call_setting opt;
    pjmedia_sdp_session *sdp, *update_sdp;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee;
    pjsip_inv_session *inv;
    pjsip_transaction *update_tsx;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  outgoing app-managed overlapping re-INVITE "
                          "rejected"));

    pool = pjsua_pool_create("app-managed-overlap-reinv", 4096, 4096);
    if (!pool)
        return -1330;

    status = parse_sdp_text(pool, app_managed_audio_sdp, &sdp);
    if (status != PJ_SUCCESS) {
        rc = -1331;
        goto on_return;
    }

    status = parse_sdp_text(pool, app_managed_audio_reoffer_sdp,
                            &update_sdp);
    if (status != PJ_SUCCESS) {
        rc = -1332;
        goto on_return;
    }

    g_ctx.incoming_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp, &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.incoming_seen)
    {
        rc = -1333;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;
    if (!wait_until(&call_is_confirmed, callee, TEST_TIMEOUT_MSEC)) {
        rc = -1334;
        goto on_return;
    }

    inv = pjsua_var.calls[caller].inv;

    /* Send an UPDATE carrying a new offer, but don't pump the event loop
     * yet: the UPDATE transaction stays outstanding, with the negotiator
     * parked in LOCAL_OFFER state and inv->update_tsx set.
     */
    status = update_with_sdp(caller, NULL, update_sdp);
    if (status != PJ_SUCCESS || !inv->update_tsx ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        rc = -1335;
        goto on_return;
    }
    update_tsx = inv->update_tsx;

    /* Attempting to send a re-INVITE now (with no app-supplied offer, so
     * PJSUA falls back to the call's active/pending local SDP in
     * passthrough mode) must be rejected: the offer sent by the UPDATE
     * above is still outstanding and must not be duplicated into an
     * overlapping re-INVITE transaction.
     */
    status = reinvite_with_sdp(caller, NULL, NULL);
    if (status != PJ_EINVALIDOP ||
        inv->update_tsx != update_tsx ||
        inv->invite_tsx != NULL ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        rc = -1336;
        goto on_return;
    }

    /* Let the pending UPDATE complete normally and confirm the call is
     * still healthy afterwards, and that the negotiator settles back to
     * DONE (i.e. the blocked re-INVITE attempt left no side effect).
     */
    if (!wait_until(&update_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1337;
        goto on_return;
    }

    /* The negotiator must now accept a fresh re-INVITE again. */
    status = reinvite_with_sdp(caller, NULL, NULL);
    if (status != PJ_SUCCESS) {
        rc = -1338;
    }

on_return:
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

/* An incoming INVITE/Replaces must be rejected as "app-managed" not only
 * when the replaced call's own flag is set, but also when the account's
 * media_app_managed default (inherited by the new call) is on, even if
 * the replaced call predates that default. Send the Replaces INVITE
 * directly so the test needs only the two existing call legs.
 */
static void on_call_replace_request2(pjsua_call_id call_id,
                                      pjsip_rx_data *rdata,
                                      int *code, pj_str_t *text,
                                      pjsua_call_setting *opt)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(code);
    PJ_UNUSED_ARG(text);
    opt->flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
}

static int test_incoming_app_managed_replaces_rejected_mode(pj_bool_t callback)
{
    pjsua_acc_config acc_cfg;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id d_caller = PJSUA_INVALID_ID, d_callee;
    pjsip_dialog *dlg;
    pjsip_contact_hdr *contact;
    pjsip_replaces_hdr *replaces;
    pjsip_tx_data *tdata;
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  incoming Replaces rejected for account-default "
                          "app-managed call"));

    pool = pjsua_pool_create("app-managed-replaces", 4096, 4096);
    if (!pool)
        return -1340;

    /* Call D: the call that will be targeted by Replaces. */
    g_ctx.incoming_seen = PJ_FALSE;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, NULL, NULL, NULL,
                                  &d_caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, d_caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.incoming_seen)
    {
        rc = -1341;
        goto on_return;
    }
    d_callee = g_ctx.incoming_call_id;
    if (!wait_until(&call_is_confirmed, d_callee, TEST_TIMEOUT_MSEC)) {
        rc = -1342;
        goto on_return;
    }

    /* Neither leg of D is app-managed of its own accord. */
    if ((pjsua_var.calls[d_caller].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) ||
        (pjsua_var.calls[d_callee].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
    {
        rc = -1345;
        goto on_return;
    }

    /* Switch the account default on with D already up.
     */
    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1346;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;
    acc_cfg.media_app_managed = !callback;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1347;
        goto on_return;
    }
    if (callback)
        pjsua_var.ua_cfg.cb.on_call_replace_request2 =
            &on_call_replace_request2;

    g_ctx.xfer_replaces_new_code = 0;

    /* Send directly: a REFER loopback would need five PJSUA call slots.
     */
    status = pjsip_endpt_create_request(pjsua_var.endpt,
                                       &pjsip_invite_method, &uri, &uri,
                                       &uri, NULL, NULL, -1, NULL, &tdata);
    if (status != PJ_SUCCESS) {
        rc = -1348;
        goto on_return;
    }

    contact = pjsip_contact_hdr_create(tdata->pool);
    contact->uri = pjsip_parse_uri(tdata->pool, g_ctx.self_uri,
                                   pj_ansi_strlen(g_ctx.self_uri), 0);
    if (!contact->uri) {
        pjsip_tx_data_dec_ref(tdata);
        rc = -1348;
        goto on_return;
    }
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)contact);

    dlg = pjsua_var.calls[d_callee].inv->dlg;
    pjsip_dlg_inc_lock(dlg);
    replaces = pjsip_replaces_hdr_create(tdata->pool);
    pj_strdup(tdata->pool, &replaces->call_id, &dlg->call_id->id);
    pj_strdup(tdata->pool, &replaces->to_tag, &dlg->local.info->tag);
    pj_strdup(tdata->pool, &replaces->from_tag, &dlg->remote.info->tag);
    pjsip_dlg_dec_lock(dlg);
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)replaces);

    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1, NULL,
                                      &replaces_request_cb);
    if (status != PJ_SUCCESS) {
        rc = -1348;
        goto on_return;
    }

    if (!wait_until(&xfer_replaces_new_call_done, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC))
    {
        rc = -1349;
        goto on_return;
    }

    if (g_ctx.xfer_replaces_new_code != PJSIP_SC_NOT_ACCEPTABLE_HERE) {
        PJ_LOG(1, (THIS_FILE, "    Replaces returned %d, expected 488",
                   g_ctx.xfer_replaces_new_code));
        rc = -1350;
        goto on_return;
    }

    /* D must be completely unaffected: still confirmed, not replaced. */
    if (!call_is_confirmed(d_caller) || !call_is_confirmed(d_callee))
        rc = -1351;

on_return:
    pjsua_var.ua_cfg.cb.on_call_replace_request2 = NULL;
    g_ctx.xfer_replaces_armed = PJ_FALSE;
    if (acc_cfg_valid) {
        acc_cfg.media_app_managed = PJ_FALSE;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

static int test_incoming_app_managed_replaces_rejected(void)
{
    int rc = test_incoming_app_managed_replaces_rejected_mode(PJ_FALSE);

    if (rc != 0)
        return rc;
    return test_incoming_app_managed_replaces_rejected_mode(PJ_TRUE);
}

/* App edits to "opt" in on_call_rx_reinvite for an offerless re-INVITE
 * must be applied via apply_call_setting(), and must not touch call->opt
 * unless the re-INVITE is accepted.
 */
static int test_offerless_reinvite_applies_opt(void)
{
    pjsua_call_setting opt;
    pjsua_acc_config acc_cfg;
    pjmedia_sdp_session *sdp;
    const pjmedia_sdp_session *active;
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee = PJSUA_INVALID_ID;
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  offerless re-INVITE applies app opt changes"));

    pool = pjsua_pool_create("offerless-reinvite-opt", 4096, 4096);
    if (!pool)
        return -1360;

    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1361;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;
    acc_cfg.media_app_managed = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1362;
        goto on_return;
    }

    status = parse_sdp_text(pool, app_managed_two_audio_sdp, &sdp);
    if (status == PJ_SUCCESS)
        status = establish_app_managed_self_call(sdp, &caller, &callee);
    if (status != PJ_SUCCESS) {
        rc = -1363;
        goto on_return;
    }
    if (!(pjsua_var.calls[caller].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) ||
        !(pjsua_var.calls[callee].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
    {
        /* Both legs must have inherited the account's app-managed default
         * for this test to actually exercise the fixed code path.
         */
        rc = -1365;
        goto on_return;
    }

    /* Rejected offerless re-INVITE: the callback still edits "opt" (media
     * direction) but also rejects. callee's call->opt must come out of
     * this completely unchanged.
     */
    g_ctx.offerless_opt_armed = PJ_TRUE;
    g_ctx.offerless_opt_callee = callee;
    g_ctx.offerless_opt_reject = PJ_TRUE;
    g_ctx.offerless_opt_seen = PJ_FALSE;
    g_ctx.first_class_offer_armed = PJ_TRUE;
    g_ctx.first_class_offer_caller = caller;
    g_ctx.first_class_offer_callee = callee;
    g_ctx.first_class_reinv_code = 0;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 0;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.offerless_opt_seen ||
        g_ctx.first_class_reinv_code != PJSIP_SC_NOT_ACCEPTABLE_HERE ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1366;
        goto on_return;
    }
    if (pjsua_var.calls[callee].opt.flag & PJSUA_CALL_SET_MEDIA_DIR) {
        rc = -1367;
        goto on_return;
    }

    g_ctx.offerless_opt_reject = PJ_FALSE;
    g_ctx.offerless_opt_overlimit = PJ_TRUE;
    g_ctx.offerless_opt_seen = PJ_FALSE;
    g_ctx.first_class_reinv_code = 0;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !g_ctx.offerless_opt_seen ||
        g_ctx.first_class_reinv_code != PJSIP_SC_NOT_ACCEPTABLE_HERE ||
        (pjsua_var.calls[callee].opt.flag & PJSUA_CALL_SET_MEDIA_DIR))
    {
        rc = -1370;
        goto on_return;
    }
    g_ctx.offerless_opt_overlimit = PJ_FALSE;

    /* Accepted offerless re-INVITE: the same media direction edit must now
     * show up on callee's call->opt.
     */
    g_ctx.offerless_opt_reject = PJ_FALSE;
    g_ctx.offerless_opt_seen = PJ_FALSE;
    g_ctx.first_class_reinv_code = 0;
    g_ctx.offerless_reinv_armed = PJ_TRUE;
    g_ctx.offerless_reinv_set_status = PJ_EUNKNOWN;

    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&offerless_opt_callback_seen, callee, TEST_TIMEOUT_MSEC) ||
        pjsua_var.calls[callee].opt.media_dir[0] != PJMEDIA_DIR_DECODING)
    {
        rc = -1368;
        goto on_return;
    }

    status = pjmedia_sdp_neg_get_active_local(
                                pjsua_var.calls[callee].inv->neg, &active);
    if (status == PJ_SUCCESS)
        status = pjsua_call_answer_with_sdp(callee, active, NULL,
                                           PJSIP_SC_OK, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        g_ctx.first_class_reinv_code != PJSIP_SC_OK ||
        g_ctx.offerless_reinv_set_status != PJ_SUCCESS ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1368;
        goto on_return;
    }
    if (pjsua_var.calls[callee].opt.media_dir[0] != PJMEDIA_DIR_DECODING)
        rc = -1369;

on_return:
    g_ctx.offerless_opt_armed = PJ_FALSE;
    g_ctx.offerless_opt_overlimit = PJ_FALSE;
    g_ctx.first_class_offer_armed = PJ_FALSE;
    g_ctx.offerless_reinv_armed = PJ_FALSE;
    if (acc_cfg_valid) {
        acc_cfg.media_app_managed = PJ_FALSE;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    drain_all_calls();
    pj_pool_release(pool);
    return rc;
}

/* Same reinit/reoffer overflow guard, but with an established call that holds
 * a media slot of non-audio/video/text type (an injected m=application line).
 * That slot counts toward the call's media total but is invisible to the
 * per-media-type totals, so a guard that only summed per-type counts would
 * under-count the existing media and still overflow. Here we keep the 1 audio
 * and request PJSUA_MAX_CALL_MEDIA-1 text m-lines: the per-type view is
 * 1 + (max-1) = max (looks acceptable), but the retained application m-line
 * makes the real count max+1, which must be rejected.
 */
static int test_reinit_bounds_untyped_mline(void)
{
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    pjsua_call_info ci;

    PJ_LOG(3, (THIS_FILE, "  reinit guard with untyped (application) m-line"));

    g_ctx.inject_app_mline = PJ_TRUE;

    /* Offer 1 audio + 1 application m-line to ourselves. */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        g_ctx.inject_app_mline = PJ_FALSE;
        drain_all_calls();
        return -1300;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        g_ctx.inject_app_mline = PJ_FALSE;
        drain_all_calls();
        return -1301;
    }

    /* Stop injecting; the reinvite below must not add further m-lines. */
    g_ctx.inject_app_mline = PJ_FALSE;

    /* Sanity/diagnostic: the call should now carry the extra m-line. The
     * assertion below is self-validating regardless (PJ_ETOOMANY is only
     * returned when the retained untyped slot pushes the count over max).
     */
    if (pjsua_call_get_info(cid, &ci) == PJ_SUCCESS) {
        PJ_LOG(3, (THIS_FILE, "    established with media_cnt=%u",
                   ci.media_cnt));
    }

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = PJSUA_MAX_CALL_MEDIA - 1;
    status = pjsua_call_reinvite2(cid, &opt, NULL);
    if (status != PJ_ETOOMANY) {
        PJ_LOG(1, (THIS_FILE, "    reinit overflow with untyped m-line "
                   "expected PJ_ETOOMANY, got %d", status));
        drain_all_calls();
        return -1302;
    }

    if (pjsua_call_get_info(cid, &ci) != PJ_SUCCESS ||
        ci.state != PJSIP_INV_STATE_CONFIRMED)
    {
        PJ_LOG(1, (THIS_FILE, "    call not alive after rejected reinvite"));
        drain_all_calls();
        return -1303;
    }

    drain_all_calls();
    return 0;
}

#if PJSUA_HAS_SIPREC
/* Helper to create SDP with label attribute. */
static pjmedia_sdp_session *create_siprec_sdp(pj_pool_t *pool)
{
    pjmedia_sdp_session *sdp;
    pjmedia_sdp_media *m;
    pjmedia_sdp_attr *a;
    pjmedia_sdp_conn *conn;

    sdp = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_session);
    pj_strdup2(pool, &sdp->origin.user, "-");
    sdp->origin.version = 0;
    sdp->origin.id = 0;
    pj_strdup2(pool, &sdp->origin.net_type, "IN");
    pj_strdup2(pool, &sdp->origin.addr_type, "IP4");
    pj_strdup2(pool, &sdp->origin.addr, "127.0.0.1");
    sdp->name = pj_str("SIPREC Test");

    /* Add connection line at session level. */
    conn = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_conn);
    pj_strdup2(pool, &conn->net_type, "IN");
    pj_strdup2(pool, &conn->addr_type, "IP4");
    pj_strdup2(pool, &conn->addr, "127.0.0.1");
    sdp->conn = conn;

    sdp->time.start = 0;
    sdp->time.stop = 0;
    sdp->media_count = 1;

    m = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
    pj_strdup2(pool, &m->desc.media, "audio");
    m->desc.port = 4000;
    pj_strdup2(pool, &m->desc.transport, "RTP/AVP");
    m->desc.fmt_count = 1;
    pj_strdup2(pool, &m->desc.fmt[0], "0");

    /* Add connection line at media level. */
    conn = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_conn);
    pj_strdup2(pool, &conn->net_type, "IN");
    pj_strdup2(pool, &conn->addr_type, "IP4");
    pj_strdup2(pool, &conn->addr, "127.0.0.1");
    m->conn = conn;

    /* Add label attribute (required for SIPREC). */
    {
        pj_str_t label_str = pj_str("1");
        a = pjmedia_sdp_attr_create(pool, "label", &label_str);
    }
    m->attr[m->attr_count++] = a;

    sdp->media[0] = m;
    return sdp;
}

/* State for SIPREC tests to track response code. */
static struct {
    pj_bool_t request_seen;
    int        response_code;
    /* Initial/mid-dialog metadata notifications from pjsua layer. */
    unsigned   metadata_notified_count;
    int        metadata_last_call;
    pj_bool_t  metadata_rdata_valid;
    char       metadata_last_text[256];
} g_siprec_test_ctx;

/* Capture SIPREC metadata notifications delivered to the application. */
static void on_call_siprec_metadata_update(pjsua_call_id call_id,
                                           const pj_str_t *old_metadata,
                                           const pj_str_t *new_metadata,
                                           pjsip_rx_data *rdata)
{
    unsigned n;

    PJ_UNUSED_ARG(old_metadata);

    g_siprec_test_ctx.metadata_notified_count++;
    g_siprec_test_ctx.metadata_last_call = call_id;
    g_siprec_test_ctx.metadata_rdata_valid = (rdata != NULL);

    if (new_metadata && new_metadata->ptr && new_metadata->slen > 0) {
        n = new_metadata->slen;
        if (n > sizeof(g_siprec_test_ctx.metadata_last_text) - 1)
            n = sizeof(g_siprec_test_ctx.metadata_last_text) - 1;
        pj_memcpy(g_siprec_test_ctx.metadata_last_text, new_metadata->ptr, n);
        g_siprec_test_ctx.metadata_last_text[n] = '\0';
    } else {
        g_siprec_test_ctx.metadata_last_text[0] = '\0';
    }

    PJ_LOG(3,(THIS_FILE, "    on_call_siprec_metadata_update call=%d len=%u",
              call_id, (unsigned)(new_metadata ? new_metadata->slen : 0)));
}

/* Predicate to check if SIPREC response has been received */
static pj_bool_t siprec_response_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_siprec_test_ctx.request_seen;
}

/* Callback for SIPREC test stateful requests to capture response status */
static void siprec_test_request_cb(void *token, pjsip_event *e)
{
    PJ_UNUSED_ARG(token);

    if (e->type == PJSIP_EVENT_TSX_STATE) {
        pjsip_transaction *tsx = e->body.tsx_state.tsx;

        if (tsx && tsx->status_code > 0) {
            g_siprec_test_ctx.request_seen = PJ_TRUE;
            g_siprec_test_ctx.response_code = tsx->status_code;
            PJ_LOG(3,(THIS_FILE, "    SIPREC test response received: %d",
                     tsx->status_code));
        }
    }
}

/* Test 1: SIPREC INVITE with direct application/sdp body (non-multipart)
 * using default (PJ_FALSE) config. Should be accepted.
 */
static int test_siprec_non_multipart_accepted(void)
{
    extern struct pjsua_data pjsua_var; /* From pjsua_internal.h */
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_uri *target;
    pj_str_t target_str;
    pjsip_contact_hdr *contact_hdr;
    pj_str_t str_src = pj_str("+sip.src");
    pjmedia_sdp_session *sdp;
    pj_status_t status;
    pj_str_t sdp_str;
    char sdp_buf[2048];
    pjsip_msg_body *body;

    PJ_LOG(3, (THIS_FILE, "  SIPREC non-multipart (direct SDP) acceptance"));

    /* Enable SIPREC support on the account. */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    pool = pjsua_pool_create("siprec-test1", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        return -1400;
    }

    /* Create target URI. */
    target_str = pj_str(g_ctx.self_uri);
    target = pjsip_parse_uri(pool, target_str.ptr, target_str.slen, 0);
    if (!target) {
        PJ_LOG(1, (THIS_FILE, "    failed to parse target URI"));
        pj_pool_release(pool);
        return -1401;
    }

    /* Create INVITE request. */
    status = pjsip_endpt_create_request(pjsua_var.endpt, &pjsip_invite_method,
                                        &target_str, &target_str, &target_str,
                                        NULL, NULL, -1, NULL, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create INVITE (%d)", status));
        pj_pool_release(pool);
        return -1402;
    }

    /* Add Require: siprec header. */
    {
        pj_str_t hname = pj_str("Require");
        pj_str_t hvalue = pj_str("siprec");
        pjsip_generic_string_hdr *req_hdr =
            pjsip_generic_string_hdr_create(tdata->pool, &hname, &hvalue);
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)req_hdr);
    }

    /* Add Contact header with +sip.src parameter. */
    contact_hdr = pjsip_contact_hdr_create(tdata->pool);
    contact_hdr->uri = pjsip_parse_uri(tdata->pool, g_ctx.self_uri,
                                       pj_ansi_strlen(g_ctx.self_uri), 0);
    if (contact_hdr->uri) {
        pjsip_param *param = PJ_POOL_ALLOC_T(pool, pjsip_param);
        param->name = str_src;
        param->value.slen = 0;
        pj_list_push_back(&contact_hdr->other_param, param);
    }
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)contact_hdr);

    /* Create SDP body with label attribute. */
    sdp = create_siprec_sdp(pool);
    status = pjmedia_sdp_print(sdp, sdp_buf, sizeof(sdp_buf));
    if (status < 1) {
        PJ_LOG(1, (THIS_FILE, "    failed to print SDP"));
        pjsip_tx_data_dec_ref(tdata);
        pj_pool_release(pool);
        return -1403;
    }

    /* Set application/sdp content type (direct SDP, not multipart). */
    sdp_str.ptr = (char*)pj_pool_alloc(pool, status);
    pj_memcpy(sdp_str.ptr, sdp_buf, status);
    sdp_str.slen = status;

    body = PJ_POOL_ZALLOC_T(tdata->pool, pjsip_msg_body);
    pj_strdup2(tdata->pool, &body->content_type.type, "application");
    pj_strdup2(tdata->pool, &body->content_type.subtype, "sdp");
    body->data = sdp_str.ptr;
    body->len = sdp_str.slen;
    body->print_body = &pjsip_print_text_body;
    tdata->msg->body = body;

    /* Send the request. */
    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                       NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send INVITE (%d)", status));
        pj_pool_release(pool);
        return -1404;
    }

    /* Wait for response. */
    PJ_LOG(3,(THIS_FILE, "    Waiting for SIPREC response..."));
    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for SIPREC response"));
        pj_pool_release(pool);
        pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
        drain_all_calls();
        return -1405;
    }

    pj_pool_release(pool);

    /* Restore SIPREC setting. */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;

    /* Cleanup any auto-answered call. */
    drain_all_calls();

    if (g_siprec_test_ctx.response_code < 200 ||
        g_siprec_test_ctx.response_code >= 300) {
        PJ_LOG(1, (THIS_FILE, "    expected 2xx, got %d",
                   g_siprec_test_ctx.response_code));
        return -1406;
    }

    return 0;
}

/* Test 2: SIPREC INVITE without rs-metadata using PJ_TRUE config.
 * Should be rejected with 400 Bad Request.
 */
static int test_siprec_no_metadata_rejected(void)
{
    extern struct pjsua_data pjsua_var;
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_uri *target;
    pj_str_t target_str;
    pj_str_t siprec_str = pj_str("siprec");
    pj_str_t src_str = pj_str("+sip.src");
    pjmedia_sdp_session *sdp;
    pjsip_msg_body *sdp_body, *multipart_body;
    pjsip_multipart_part *sdp_part;
    pjsip_multipart_part *dummy_part;
    pj_status_t status;
    pj_bool_t restore_setting = PJ_FALSE;
    char sdp_buf[2048];

    PJ_LOG(3, (THIS_FILE, "  SIPREC without rs-metadata rejection (strict)"));

    /* Enable SIPREC support on the account. */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;

    /* Save and enable strict metadata requirement. */
    if (!pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata) {
        pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_TRUE;
        restore_setting = PJ_TRUE;
    }

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    pool = pjsua_pool_create("siprec-test2", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        if (restore_setting)
            pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
        return -1500;
    }

    /* Create target URI. */
    target_str = pj_str(g_ctx.self_uri);
    target = pjsip_parse_uri(pool, target_str.ptr, target_str.slen, 0);
    if (!target) {
        PJ_LOG(1, (THIS_FILE, "    failed to parse target URI"));
        pj_pool_release(pool);
        if (restore_setting)
            pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
        return -1501;
    }

    /* Create INVITE request. */
    status = pjsip_endpt_create_request(pjsua_var.endpt, &pjsip_invite_method,
                                        &target_str, &target_str, &target_str,
                                        NULL, NULL, -1, NULL, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create INVITE (%d)", status));
        pj_pool_release(pool);
        if (restore_setting)
            pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
        return -1502;
    }

    /* Add Require: siprec header. */
    {
        pj_str_t hname = pj_str("Require");
        pjsip_generic_string_hdr *req_hdr =
            pjsip_generic_string_hdr_create(tdata->pool, &hname, &siprec_str);
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)req_hdr);
    }

    /* Add Contact header with +sip.src parameter. */
    {
        pjsip_contact_hdr *contact_hdr = pjsip_contact_hdr_create(tdata->pool);
        contact_hdr->uri = pjsip_parse_uri(tdata->pool, g_ctx.self_uri,
                                           pj_ansi_strlen(g_ctx.self_uri), 0);
        if (contact_hdr->uri) {
            pjsip_param *new_param = PJ_POOL_ALLOC_T(pool, pjsip_param);
            new_param->name = src_str;
            new_param->value.slen = 0;
            pj_list_push_back(&contact_hdr->other_param, new_param);
        }
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)contact_hdr);
    }

    /* Create multipart body with SDP but no rs-metadata. */
    multipart_body = pjsip_multipart_create(tdata->pool, NULL, NULL);

    /* Create SDP part. */
    sdp = create_siprec_sdp(pool);
    status = pjmedia_sdp_print(sdp, sdp_buf, sizeof(sdp_buf));
    if (status < 1) {
        PJ_LOG(1, (THIS_FILE, "    failed to print SDP"));
        pjsip_tx_data_dec_ref(tdata);
        pj_pool_release(pool);
        if (restore_setting)
            pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
        return -1503;
    }

    sdp_body = PJ_POOL_ZALLOC_T(tdata->pool, pjsip_msg_body);
    pj_strdup2(tdata->pool, &sdp_body->content_type.type, "application");
    pj_strdup2(tdata->pool, &sdp_body->content_type.subtype, "sdp");
    sdp_body->data = pj_pool_alloc(tdata->pool, status);
    pj_memcpy(sdp_body->data, sdp_buf, status);
    sdp_body->len = status;
    sdp_body->print_body = &pjsip_print_text_body;

    sdp_part = pjsip_multipart_create_part(tdata->pool);
    sdp_part->body = sdp_body;
    pjsip_multipart_add_part(tdata->pool, multipart_body, sdp_part);

    /* Add a dummy text part (not rs-metadata). */
    {
        pjsip_msg_body *text_body = PJ_POOL_ZALLOC_T(tdata->pool, pjsip_msg_body);
        pj_strdup2(tdata->pool, &text_body->content_type.type, "text");
        pj_strdup2(tdata->pool, &text_body->content_type.subtype, "plain");
        text_body->data = pj_pool_alloc(tdata->pool, 5);
        pj_memcpy(text_body->data, "dummy", 5);
        text_body->len = 5;
        text_body->print_body = &pjsip_print_text_body;

        dummy_part = pjsip_multipart_create_part(tdata->pool);
        dummy_part->body = text_body;
        pjsip_multipart_add_part(tdata->pool, multipart_body, dummy_part);
    }

    tdata->msg->body = multipart_body;

    /* Send the request. */
    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                       NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send INVITE (%d)", status));
        pj_pool_release(pool);
        if (restore_setting)
            pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
        return -1504;
    }

    /* Wait for response. */
    PJ_LOG(3,(THIS_FILE, "    Waiting for SIPREC response..."));
    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for SIPREC response"));
        pj_pool_release(pool);
        pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
        if (restore_setting)
            pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
        return -1505;
    }

    pj_pool_release(pool);

    /* Restore original settings. */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
    if (restore_setting)
        pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;

    if (g_siprec_test_ctx.response_code != 400) {
        PJ_LOG(1, (THIS_FILE, "    expected 400 Bad Request, got %d",
                   g_siprec_test_ctx.response_code));
        return -1506;
    }

    return 0;
}

/* Test 2b: SIPREC INVITE with rs-metadata must notify the application via
 * on_call_siprec_metadata_update() (initial metadata notification).
 */
static int test_siprec_initial_metadata_notified(void)
{
    extern struct pjsua_data pjsua_var;
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pj_str_t target_str;
    pj_str_t siprec_str = pj_str("siprec");
    pj_str_t src_str = pj_str("+sip.src");
    pjmedia_sdp_session *sdp;
    pjsip_msg_body *sdp_body, *metadata_body, *multipart_body;
    pjsip_multipart_part *sdp_part, *metadata_part;
    pj_status_t status;
    char sdp_buf[2048];

    PJ_LOG(3, (THIS_FILE, "  SIPREC initial metadata notification"));

    /* Enable SIPREC support with optional metadata */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;
    g_siprec_test_ctx.metadata_notified_count = 0;
    g_siprec_test_ctx.metadata_last_call = PJSUA_INVALID_ID;
    g_siprec_test_ctx.metadata_rdata_valid = PJ_FALSE;

    pool = pjsua_pool_create("siprec-test2b", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        return -1550;
    }

    /* Create target URI. */
    target_str = pj_str(g_ctx.self_uri);

    /* Create INVITE request. */
    status = pjsip_endpt_create_request(pjsua_var.endpt, &pjsip_invite_method,
                                        &target_str, &target_str, &target_str,
                                        NULL, NULL, -1, NULL, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create INVITE (%d)", status));
        pj_pool_release(pool);
        return -1552;
    }

    /* Add Require: siprec header. */
    {
        pj_str_t hname = pj_str("Require");
        pjsip_generic_string_hdr *req_hdr =
            pjsip_generic_string_hdr_create(tdata->pool, &hname, &siprec_str);
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)req_hdr);
    }

    /* Add Contact header with +sip.src parameter. */
    {
        pjsip_contact_hdr *contact_hdr = pjsip_contact_hdr_create(tdata->pool);
        contact_hdr->uri = pjsip_parse_uri(tdata->pool, g_ctx.self_uri,
                                           pj_ansi_strlen(g_ctx.self_uri), 0);
        if (contact_hdr->uri) {
            pjsip_param *new_param = PJ_POOL_ALLOC_T(pool, pjsip_param);
            new_param->name = src_str;
            new_param->value.slen = 0;
            pj_list_push_back(&contact_hdr->other_param, new_param);
        }
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)contact_hdr);
    }

    /* Create multipart body with SDP and rs-metadata parts. */
    multipart_body = pjsip_multipart_create(tdata->pool, NULL, NULL);

    sdp = create_siprec_sdp(pool);
    status = pjmedia_sdp_print(sdp, sdp_buf, sizeof(sdp_buf));
    if (status < 1) {
        PJ_LOG(1, (THIS_FILE, "    failed to print SDP"));
        pjsip_tx_data_dec_ref(tdata);
        pj_pool_release(pool);
        return -1553;
    }

    sdp_body = PJ_POOL_ZALLOC_T(tdata->pool, pjsip_msg_body);
    pj_strdup2(tdata->pool, &sdp_body->content_type.type, "application");
    pj_strdup2(tdata->pool, &sdp_body->content_type.subtype, "sdp");
    sdp_body->data = pj_pool_alloc(tdata->pool, status);
    pj_memcpy(sdp_body->data, sdp_buf, status);
    sdp_body->len = status;
    sdp_body->print_body = &pjsip_print_text_body;

    sdp_part = pjsip_multipart_create_part(tdata->pool);
    sdp_part->body = sdp_body;
    pjsip_multipart_add_part(tdata->pool, multipart_body, sdp_part);

    {
        pj_str_t metadata_xml = pj_str(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            "<recording xmlns='urn:ietf:params:xml:ns:recording:1'>"
            "<datamode>complete</datamode>"
            "</recording>"
        );
        pj_str_t type = pj_str("application");
        pj_str_t subtype = pj_str("rs-metadata+xml");

        metadata_body = pjsip_msg_body_create(tdata->pool, &type, &subtype,
                                              &metadata_xml);
        metadata_part = pjsip_multipart_create_part(tdata->pool);
        metadata_part->body = metadata_body;
        pjsip_multipart_add_part(tdata->pool, multipart_body, metadata_part);
    }

    tdata->msg->body = multipart_body;

    /* Send the request. */
    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                       NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send INVITE (%d)", status));
        pj_pool_release(pool);
        return -1554;
    }

    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for SIPREC response"));
        pj_pool_release(pool);
        pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
        drain_all_calls();
        return -1555;
    }

    pj_pool_release(pool);

    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;

    drain_all_calls();

    if (g_siprec_test_ctx.response_code < 200 ||
        g_siprec_test_ctx.response_code >= 300) {
        PJ_LOG(1, (THIS_FILE, "    expected 2xx, got %d",
                   g_siprec_test_ctx.response_code));
        return -1556;
    }

    /* The application must have received the initial metadata
     * notification for the incoming call.
     */
    if (g_siprec_test_ctx.metadata_notified_count == 0) {
        PJ_LOG(1, (THIS_FILE,
                   "    on_call_siprec_metadata_update not notified"));
        return -1557;
    }
    if (!g_siprec_test_ctx.metadata_rdata_valid) {
        PJ_LOG(1, (THIS_FILE, "    metadata notification had no rdata"));
        return -1558;
    }
    if (!pj_ansi_strstr(g_siprec_test_ctx.metadata_last_text, "recording")) {
        PJ_LOG(1, (THIS_FILE, "    unexpected metadata content '%s'",
                   g_siprec_test_ctx.metadata_last_text));
        return -1559;
    }

    return 0;
}

/* Test 3: SIPREC metadata-only UPDATE with multipart body (no SDP).
 * Per RFC 7866 §7.1, a mid-dialog UPDATE can contain rs-metadata
 * without SDP. This test verifies that such requests are accepted
 * with 200 OK when siprec_require_metadata is disabled.
 */
static int test_siprec_metadata_only_update_multipart(void)
{
    extern struct pjsua_data pjsua_var;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_dialog *dlg;
    static const pjsip_method UPDATE_METHOD = { PJSIP_OTHER_METHOD, {"UPDATE", 6}};
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    int rc = 0;
    pjsip_msg_body *metadata_body;
    pjsip_multipart_part *metadata_part;
    pj_str_t metadata_xml;
    pjsip_media_type multipart_ct;
    pj_str_t boundary;

    PJ_LOG(3, (THIS_FILE, "  SIPREC metadata-only UPDATE (multipart)"));

    /* Enable SIPREC support with optional metadata */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -1600;
        goto on_return;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -1601;
        goto on_return;
    }

    /* Get dialog for sending UPDATE */
    if (!pjsua_var.calls[cid].inv || !pjsua_var.calls[cid].inv->dlg) {
        PJ_LOG(1, (THIS_FILE, "    failed to get dialog"));
        rc = -1602;
        goto on_return;
    }
    dlg = pjsua_var.calls[cid].inv->dlg;

    /* The metadata-only UPDATE is only accepted on a recording session. */
    siprec_test_mark_siprec_sessions();

    pool = pjsua_pool_create("siprec-update1", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        rc = -1603;
        goto on_return;
    }

    /* Create simple rs-metadata XML */
    metadata_xml = pj_str(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<recording xmlns='urn:ietf:params:xml:ns:recording:1'>"
        "<datamode>complete</datamode>"
        "</recording>"
    );

    /* Create empty multipart body */
    pjsip_media_type_init2(&multipart_ct, "multipart", "mixed");
    boundary = pj_str("boundary123");
    metadata_body = pjsip_multipart_create(pool, &multipart_ct, &boundary);

    /* Create rs-metadata part */
    {
        pj_str_t type = pj_str("application");
        pj_str_t subtype = pj_str("rs-metadata+xml");
        metadata_part = pjsip_multipart_create_part(pool);
        metadata_part->body = pjsip_msg_body_create(pool, &type, &subtype,
                                                     &metadata_xml);
    }

    /* Add metadata part to multipart body */
    pjsip_multipart_add_part(pool, metadata_body, metadata_part);

    /* Create UPDATE request */
    status = pjsip_dlg_create_request(dlg, &UPDATE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create UPDATE (%d)", status));
        rc = -1604;
        goto cleanup_pool;
    }

    /* Set multipart body */
    tdata->msg->body = metadata_body;

    /* Send UPDATE statefully with callback to capture response */
    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                       NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send UPDATE (%d)", status));
        rc = -1606;
        goto cleanup_pool;
    }

    /* Wait for the response to be received */
    PJ_LOG(3,(THIS_FILE, "    Waiting for SIPREC UPDATE response..."));
    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for SIPREC UPDATE response"));
        rc = -1607;
        goto cleanup_pool;
    }

    PJ_LOG(3,(THIS_FILE, "    SIPREC UPDATE response received: %d",
             g_siprec_test_ctx.response_code));

    /* Verify call is still established after metadata UPDATE */
    {
        pjsua_call_info ci;
        if (pjsua_call_get_count() == 0 ||
            pjsua_call_get_info(cid, &ci) != PJ_SUCCESS ||
            ci.state != PJSIP_INV_STATE_CONFIRMED) {
            PJ_LOG(1, (THIS_FILE, "    call not established after UPDATE"));
            rc = -1608;
            goto cleanup_pool;
        }
    }

    PJ_LOG(3,(THIS_FILE, "    call still established after metadata UPDATE"));

cleanup_pool:
    pj_pool_release(pool);

on_return:
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
    drain_all_calls();

    if (rc != 0)
        return rc;

    if (g_siprec_test_ctx.response_code < 200 ||
        g_siprec_test_ctx.response_code >= 300) {
        PJ_LOG(1, (THIS_FILE, "    expected 2xx, got %d",
                   g_siprec_test_ctx.response_code));
        return -1609;
    }

    return 0;
}

/* Test 4: SIPREC metadata-only UPDATE with single-part rs-metadata body.
 * Per RFC 7866 §7.1, a mid-dialog UPDATE can contain a single-part
 * rs-metadata document. This test verifies that such requests are
 * accepted with 200 OK.
 */
static int test_siprec_metadata_only_update_singlepart(void)
{
    extern struct pjsua_data pjsua_var;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_dialog *dlg;
    static const pjsip_method UPDATE_METHOD = { PJSIP_OTHER_METHOD, {"UPDATE", 6}};
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    int rc = 0;
    pjsip_msg_body *metadata_body;
    pj_str_t metadata_xml;
    pj_str_t metadata_type;
    pj_str_t metadata_subtype;

    PJ_LOG(3, (THIS_FILE, "  SIPREC metadata-only UPDATE (single-part)"));

    /* Enable SIPREC support with optional metadata */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -1700;
        goto on_return;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -1701;
        goto on_return;
    }

    /* Get dialog for sending UPDATE */
    if (!pjsua_var.calls[cid].inv || !pjsua_var.calls[cid].inv->dlg) {
        PJ_LOG(1, (THIS_FILE, "    failed to get dialog"));
        rc = -1702;
        goto on_return;
    }
    dlg = pjsua_var.calls[cid].inv->dlg;

    /* The metadata-only UPDATE is only accepted on a recording session. */
    siprec_test_mark_siprec_sessions();

    pool = pjsua_pool_create("siprec-update2", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        rc = -1703;
        goto on_return;
    }

    /* Create simple rs-metadata XML */
    metadata_xml = pj_str(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<recording xmlns='urn:ietf:params:xml:ns:recording:1'>"
        "<datamode>complete</datamode>"
        "</recording>"
    );

    /* Create single-part rs-metadata body */
    metadata_type = pj_str("application");
    metadata_subtype = pj_str("rs-metadata+xml");
    metadata_body = pjsip_msg_body_create(pool,
                                          &metadata_type,
                                          &metadata_subtype,
                                          &metadata_xml);

    /* Create UPDATE request */
    status = pjsip_dlg_create_request(dlg, &UPDATE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create UPDATE (%d)", status));
        rc = -1704;
        goto cleanup_pool;
    }

    /* Set single-part body */
    tdata->msg->body = metadata_body;

    /* Send UPDATE statefully - response will be handled by invite session */
    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                       NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send UPDATE (%d)", status));
        rc = -1706;
        goto cleanup_pool;
    }

    /* Wait for the response to be received */
    PJ_LOG(3,(THIS_FILE, "    Waiting for SIPREC UPDATE response..."));
    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for SIPREC UPDATE response"));
        rc = -1707;
        goto cleanup_pool;
    }

    PJ_LOG(3,(THIS_FILE, "    SIPREC UPDATE response received: %d",
             g_siprec_test_ctx.response_code));

    /* Verify call is still established after metadata UPDATE */
    {
        pjsua_call_info ci;
        if (pjsua_call_get_count() == 0 ||
            pjsua_call_get_info(cid, &ci) != PJ_SUCCESS ||
            ci.state != PJSIP_INV_STATE_CONFIRMED) {
            PJ_LOG(1, (THIS_FILE, "    call not established after UPDATE"));
            rc = -1708;
            goto cleanup_pool;
        }
    }

    PJ_LOG(3,(THIS_FILE, "    call still established after metadata UPDATE"));

cleanup_pool:
    pj_pool_release(pool);

on_return:
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
    drain_all_calls();

    if (rc != 0)
        return rc;

    if (g_siprec_test_ctx.response_code < 200 ||
        g_siprec_test_ctx.response_code >= 300) {
        PJ_LOG(1, (THIS_FILE, "    expected 2xx, got %d",
                   g_siprec_test_ctx.response_code));
        return -1709;
    }

    return 0;
}

/* Test 5: SIPREC metadata UPDATE with alternate content.
 * This test verifies that metadata UPDATE requests are accepted
 * regardless of the specific metadata XML content. The rs-metadata
 * body is passed through without parsing of individual elements
 * (datamode parsing is deferred per RFC 7865 TODO).
 *
 * This test uses a different XML payload than Test 4 to verify
 * that acceptance is based on content-type, not content values.
 */
static int test_siprec_datamode_partial_element(void)
{
    extern struct pjsua_data pjsua_var;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_dialog *dlg;
    static const pjsip_method UPDATE_METHOD = { PJSIP_OTHER_METHOD, {"UPDATE", 6}};
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    int rc = 0;
    pjsip_msg_body *metadata_body;
    pj_str_t metadata_xml;
    pj_str_t metadata_type;
    pj_str_t metadata_subtype;

    PJ_LOG(3, (THIS_FILE, "  SIPREC datamode=partial element parsing"));

    /* Enable SIPREC support with optional metadata */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -1800;
        goto on_return;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -1801;
        goto on_return;
    }

    /* Get dialog for sending UPDATE */
    if (!pjsua_var.calls[cid].inv || !pjsua_var.calls[cid].inv->dlg) {
        PJ_LOG(1, (THIS_FILE, "    failed to get dialog"));
        rc = -1802;
        goto on_return;
    }
    dlg = pjsua_var.calls[cid].inv->dlg;

    /* The metadata-only UPDATE is only accepted on a recording session. */
    siprec_test_mark_siprec_sessions();

    pool = pjsua_pool_create("siprec-update3", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        rc = -1803;
        goto on_return;
    }

    /* Create rs-metadata with datamode=partial (lowercase element) */
    metadata_xml = pj_str(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<recording xmlns='urn:ietf:params:xml:ns:recording:1'>"
        "<datamode>partial</datamode>"
        "</recording>"
    );

    /* Create single-part rs-metadata body */
    metadata_type = pj_str("application");
    metadata_subtype = pj_str("rs-metadata+xml");
    metadata_body = pjsip_msg_body_create(pool,
                                          &metadata_type,
                                          &metadata_subtype,
                                          &metadata_xml);

    /* Create UPDATE request */
    status = pjsip_dlg_create_request(dlg, &UPDATE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create UPDATE (%d)", status));
        rc = -1804;
        goto cleanup_pool;
    }

    /* Set body */
    tdata->msg->body = metadata_body;

    /* Send UPDATE statefully - response will be handled by invite session */
    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                       NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send UPDATE (%d)", status));
        rc = -1806;
        goto cleanup_pool;
    }

    /* Wait for the response to be received */
    PJ_LOG(3,(THIS_FILE, "    Waiting for SIPREC UPDATE response..."));
    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for SIPREC UPDATE response"));
        rc = -1807;
        goto cleanup_pool;
    }

    PJ_LOG(3,(THIS_FILE, "    SIPREC UPDATE response received: %d",
             g_siprec_test_ctx.response_code));

    /* Verify call is still established after metadata UPDATE */
    {
        pjsua_call_info ci;
        if (pjsua_call_get_count() == 0 ||
            pjsua_call_get_info(cid, &ci) != PJ_SUCCESS ||
            ci.state != PJSIP_INV_STATE_CONFIRMED) {
            PJ_LOG(1, (THIS_FILE, "    call not established after UPDATE"));
            rc = -1808;
            goto cleanup_pool;
        }
    }

    PJ_LOG(3,(THIS_FILE, "    call still established after metadata UPDATE"));

cleanup_pool:
    pj_pool_release(pool);

on_return:
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
    drain_all_calls();

    if (rc != 0)
        return rc;

    if (g_siprec_test_ctx.response_code < 200 ||
        g_siprec_test_ctx.response_code >= 300) {
        PJ_LOG(1, (THIS_FILE, "    expected 2xx, got %d",
                   g_siprec_test_ctx.response_code));
        return -1809;
    }

    return 0;
}

/* Test: mid-dialog requests with an unrecognized content-type must be
 * rejected. Pre-PR pjsip rejected them via inv_check_sdp_in_incoming_msg()
 * (488 for UPDATE, 415 for re-INVITE when PJSIP_INV_ACCEPT_UNKNOWN_BODY is
 * disabled); this must still hold even when SIPREC is enabled.
 */
static int test_siprec_unknown_body_rejected(void)
{
    extern struct pjsua_data pjsua_var;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_dialog *dlg;
    static const pjsip_method UPDATE_METHOD = { PJSIP_OTHER_METHOD,
                                                {"UPDATE", 6}};
    static const pjsip_method INVITE_METHOD = { PJSIP_INVITE_METHOD,
                                                {"INVITE", 6}};
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    int rc = 0;
    pjsip_msg_body *body;
    pj_str_t bogus_data;
    pj_str_t type;
    pj_str_t subtype;

    PJ_LOG(3, (THIS_FILE, "  SIPREC unknown content-type rejection"));

    /* Enable SIPREC support with optional metadata */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;

    pool = pjsua_pool_create("siprec-unknown-body", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        return -1900;
    }

    bogus_data = pj_str("not-sdp-not-metadata");
    type = pj_str("application");
    subtype = pj_str("octet-stream");
    body = pjsip_msg_body_create(pool, &type, &subtype, &bogus_data);
    if (!body) {
        PJ_LOG(1, (THIS_FILE, "    failed to create body"));
        pj_pool_release(pool);
        return -1901;
    }

    /* Phase 1: UPDATE with unknown content-type must be rejected with 488 */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -1902;
        goto on_return;
    }
    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -1903;
        goto on_return;
    }
    dlg = pjsua_var.calls[cid].inv->dlg;

    /* Rejection must also happen on a recording session. */
    siprec_test_mark_siprec_sessions();

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    status = pjsip_dlg_create_request(dlg, &UPDATE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create UPDATE (%d)", status));
        rc = -1904;
        goto on_return;
    }
    tdata->msg->body = body;

    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                      NULL, &siprec_test_request_cb);
    if (status == PJ_SUCCESS &&
        wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000))
    {
        if (g_siprec_test_ctx.response_code != 488) {
            PJ_LOG(1, (THIS_FILE,
                       "    bogus UPDATE expected 488, got %d",
                       g_siprec_test_ctx.response_code));
            rc = -1905;
        } else {
            PJ_LOG(3,(THIS_FILE,
                      "    bogus UPDATE rejected with 488 as expected"));
        }
    } else {
        PJ_LOG(1, (THIS_FILE, "    no response to bogus UPDATE"));
        rc = -1906;
    }

    drain_all_calls();
    cid = PJSUA_INVALID_ID;
    if (rc != 0)
        goto on_return;

    /* Phase 2: re-INVITE with unknown content-type must be rejected with 415 */
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -1907;
        goto on_return;
    }
    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -1908;
        goto on_return;
    }
    dlg = pjsua_var.calls[cid].inv->dlg;

    /* Rejection must also happen on a recording session. */
    siprec_test_mark_siprec_sessions();

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    status = pjsip_dlg_create_request(dlg, &INVITE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create re-INVITE (%d)", status));
        rc = -1909;
        goto on_return;
    }
    tdata->msg->body = body;

    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                      NULL, &siprec_test_request_cb);
    if (status == PJ_SUCCESS &&
        wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000))
    {
        if (g_siprec_test_ctx.response_code != 415) {
            PJ_LOG(1, (THIS_FILE,
                       "    bogus re-INVITE expected 415, got %d",
                       g_siprec_test_ctx.response_code));
            rc = -1910;
        } else {
            PJ_LOG(3,(THIS_FILE,
                      "    bogus re-INVITE rejected with 415 as expected"));
        }
    } else {
        PJ_LOG(1, (THIS_FILE, "    no response to bogus re-INVITE"));
        rc = -1911;
    }

on_return:
    if (cid != PJSUA_INVALID_ID)
        pjsua_call_hangup(cid, 0, NULL, NULL);

    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
    drain_all_calls();
    pj_pool_release(pool);

    return rc;
}

/* Test: metadata-only re-INVITE (multipart body carrying an rs-metadata
 * part, RFC 7866 §7.1) is accepted with 200 OK without SDP renegotiation.
 */
static int test_siprec_metadata_only_reinvite_multipart(void)
{
    extern struct pjsua_data pjsua_var;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsip_tx_data *tdata;
    pj_pool_t *pool;
    pjsip_dialog *dlg;
    static const pjsip_method INVITE_METHOD = { PJSIP_INVITE_METHOD,
                                                {"INVITE", 6}};
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    int rc = 0;
    pjsip_msg_body *metadata_body;
    pjsip_multipart_part *metadata_part;
    pj_str_t metadata_xml;
    pjsip_media_type multipart_ct;
    pj_str_t boundary;

    PJ_LOG(3, (THIS_FILE, "  SIPREC metadata-only re-INVITE (multipart)"));

    /* Enable SIPREC support with optional metadata */
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_OPTIONAL;

    g_siprec_test_ctx.request_seen = PJ_FALSE;
    g_siprec_test_ctx.response_code = 0;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -2000;
        goto on_return;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -2001;
        goto on_return;
    }

    dlg = pjsua_var.calls[cid].inv->dlg;

    /* The metadata-only re-INVITE is only accepted on a recording
     * session. */
    siprec_test_mark_siprec_sessions();

    pool = pjsua_pool_create("siprec-reinvite", 4096, 4096);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        rc = -2002;
        goto on_return;
    }

    metadata_xml = pj_str(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<recording xmlns='urn:ietf:params:xml:ns:recording:1'>"
        "<datamode>complete</datamode>"
        "</recording>"
    );

    pjsip_media_type_init2(&multipart_ct, "multipart", "mixed");
    boundary = pj_str("boundary456");
    metadata_body = pjsip_multipart_create(pool, &multipart_ct, &boundary);

    {
        pj_str_t type = pj_str("application");
        pj_str_t subtype = pj_str("rs-metadata+xml");
        metadata_part = pjsip_multipart_create_part(pool);
        metadata_part->body = pjsip_msg_body_create(pool, &type, &subtype,
                                                    &metadata_xml);
    }
    pjsip_multipart_add_part(pool, metadata_body, metadata_part);

    status = pjsip_dlg_create_request(dlg, &INVITE_METHOD, -1, &tdata);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to create re-INVITE (%d)", status));
        rc = -2003;
        goto cleanup_pool;
    }
    tdata->msg->body = metadata_body;

    status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                      NULL, &siprec_test_request_cb);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    failed to send re-INVITE (%d)", status));
        rc = -2004;
        goto cleanup_pool;
    }

    if (!wait_until(&siprec_response_seen, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    timeout waiting for re-INVITE response"));
        rc = -2005;
        goto cleanup_pool;
    }

cleanup_pool:
    pj_pool_release(pool);

on_return:
    pjsua_var.acc[g_ctx.acc_id].cfg.use_siprec = PJSUA_SIP_SIPREC_INACTIVE;
    pjsua_var.acc[g_ctx.acc_id].cfg.siprec_require_metadata = PJ_FALSE;
    drain_all_calls();

    if (rc != 0)
        return rc;

    if (g_siprec_test_ctx.response_code < 200 ||
        g_siprec_test_ctx.response_code >= 300) {
        PJ_LOG(1, (THIS_FILE, "    expected 2xx, got %d",
                   g_siprec_test_ctx.response_code));
        return -2006;
    }

    return 0;
}

#endif

/* RFC2543 call hold of a call whose local SDP has no connection line at all.
 *
 * With PJSUA_CALL_HOLD_TYPE_RFC2543, modify_sdp_of_call_hold() puts the hold
 * address into the media-level c= line, falling back to the session-level one.
 * Both can be missing, in which case the address used to be written through a
 * NULL pointer; a connection line has to be created instead.
 *
 * The conn-less SDP is produced through the public on_call_sdp_created()
 * callback, which is invoked by pjsua_media_channel_create_sdp() before
 * create_sdp_of_call_hold() applies the hold modification. The assertions are
 * end-to-end rather than on internals: pjsua_call_set_hold() must succeed
 * (an SDP whose m= line resolves to no c= line at all fails
 * pjmedia_sdp_validate() with PJMEDIA_SDP_EMISSINGCONN, so a re-INVITE that
 * merely skipped the missing line would be rejected here), and the offer that
 * reaches the peer must carry the 0.0.0.0 hold address.
 */
static int test_rfc2543_hold_without_conn(void)
{
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsua_call_hold_type saved_hold_type;
    pj_status_t status;
    pjsua_call_id cid = PJSUA_INVALID_ID;
    pjsua_call_info ci;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  RFC2543 hold with no c= line in the local SDP"));

    /* pjsua_call.call_hold_type is captured from the account when the call is
     * created, so switch the account over before placing the call.
     */
    saved_hold_type = pjsua_var.acc[g_ctx.acc_id].cfg.call_hold_type;
    pjsua_var.acc[g_ctx.acc_id].cfg.call_hold_type =
                                            PJSUA_CALL_HOLD_TYPE_RFC2543;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL, &cid);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        rc = -1400;
        goto on_return;
    }

    if (!wait_until(&call_is_confirmed, cid, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    call did not reach CONFIRMED in time"));
        rc = -1401;
        goto on_return;
    }

    /* Hold, with every c= line removed from the hold offer. */
    g_ctx.strip_conn_call_id = cid;
    g_ctx.strip_conn_in_offer = PJ_TRUE;
    g_ctx.expect_hold_offer = PJ_TRUE;
    g_ctx.hold_offer_seen = PJ_FALSE;
    g_ctx.hold_offer_conn_ok = PJ_FALSE;

    /* The hold SDP is created synchronously here, so the stripping only
     * applies to this one offer.
     */
    status = pjsua_call_set_hold(cid, NULL);
    g_ctx.strip_conn_in_offer = PJ_FALSE;
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    set_hold failed (%d)", status));
        rc = -1402;
        goto on_return;
    }

    if (!wait_until(&hold_offer_processed, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    peer never received the hold offer"));
        rc = -1403;
        goto on_return;
    }

    if (!g_ctx.hold_offer_conn_ok) {
        PJ_LOG(1, (THIS_FILE, "    hold offer has no c= line with 0.0.0.0"));
        rc = -1404;
        goto on_return;
    }

    /* The call must survive the hold. */
    if (pjsua_call_get_info(cid, &ci) != PJ_SUCCESS ||
        ci.state != PJSIP_INV_STATE_CONFIRMED)
    {
        PJ_LOG(1, (THIS_FILE, "    call not alive after hold"));
        rc = -1405;
        goto on_return;
    }

on_return:
    g_ctx.strip_conn_in_offer = PJ_FALSE;
    g_ctx.expect_hold_offer = PJ_FALSE;
    pjsua_var.acc[g_ctx.acc_id].cfg.call_hold_type = saved_hold_type;
    drain_all_calls();

    return rc;
}


/* Place a single-audio loopback call and wait until both legs are confirmed
 * and their initial media update has completed, so each leg is running
 * exactly one audio stream. Resets the per-call stream and media-update
 * counters first, so the caller can reason about them in absolute terms.
 * Returns 0 on success, or a negative code derived from err_base.
 */
static int establish_self_call(pjsua_call_id *p_caller,
                               pjsua_call_id *p_callee,
                               int err_base)
{
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID;

    g_ctx.incoming_call_id = PJSUA_INVALID_ID;
    pj_bzero(g_ctx.strm_created, sizeof(g_ctx.strm_created));
    pj_bzero(g_ctx.strm_destroyed, sizeof(g_ctx.strm_destroyed));
    pj_bzero(g_ctx.med_state_cnt, sizeof(g_ctx.med_state_cnt));

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &caller);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    make_call failed (%d)", status));
        return err_base - 0;
    }

    if (!wait_until(&call_is_confirmed, caller, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    caller leg did not reach CONFIRMED"));
        return err_base - 1;
    }

    if (g_ctx.incoming_call_id == PJSUA_INVALID_ID ||
        g_ctx.incoming_call_id == caller)
    {
        PJ_LOG(1, (THIS_FILE, "    callee leg was not identified"));
        return err_base - 2;
    }

    if (!wait_until(&call_is_confirmed, g_ctx.incoming_call_id, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    callee leg did not reach CONFIRMED"));
        return err_base - 3;
    }

    g_ctx.med_state_target = 1;
    if (!wait_until(&media_state_reached, caller, 8000) ||
        !wait_until(&media_state_reached, g_ctx.incoming_call_id, 8000))
    {
        PJ_LOG(1, (THIS_FILE, "    initial media update did not complete"));
        return err_base - 4;
    }

    if (g_ctx.strm_created[caller] != 1 ||
        g_ctx.strm_created[g_ctx.incoming_call_id] != 1)
    {
        PJ_LOG(1, (THIS_FILE, "    expected one audio stream per leg, got "
                   "caller=%u callee=%u", g_ctx.strm_created[caller],
                   g_ctx.strm_created[g_ctx.incoming_call_id]));
        return err_base - 5;
    }

    *p_caller = caller;
    *p_callee = g_ctx.incoming_call_id;
    return 0;
}


/* A no-op re-INVITE must not restart the audio stream just because the remote
 * SDP advertises a=rtcp-mux that we do not accept.
 *
 * pjmedia_stream_info_from_sdp() sets pjmedia_stream_info.rtcp_mux purely from
 * the remote m= line, and apply_med_update() then clears it again because the
 * account leaves enable_rtcp_mux off. The stream is created from the corrected
 * info, so the value is_media_changed() compares against is PJ_FALSE. Compare
 * the uncorrected PJ_TRUE with it and every single renegotiation with such a
 * peer looks like a media change, tearing the stream down and rebuilding it
 * for nothing.
 *
 * The assertion is made on the public on_stream_created2()/on_stream_destroyed()
 * callbacks: on an unchanged media the counters must not move on either leg.
 */
static int test_rtcp_mux_no_spurious_restart(void)
{
    pjsua_call_setting opt;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    unsigned created_a = 0, created_b = 0;
    unsigned destroyed_a = 0, destroyed_b = 0;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  no media restart on a no-op re-INVITE with "
               "remote a=rtcp-mux"));

    g_ctx.inject_rtcp_mux = PJ_TRUE;
    g_ctx.rx_offer_had_rtcp_mux = PJ_FALSE;

    rc = establish_self_call(&caller, &callee, -1600);
    if (rc != 0)
        goto on_return;

    if (caller < 0 || callee < 0) {
        rc = -1609;
        goto on_return;
    }

    created_a   = g_ctx.strm_created[caller];
    destroyed_a = g_ctx.strm_destroyed[caller];
    created_b   = g_ctx.strm_created[callee];
    destroyed_b = g_ctx.strm_destroyed[callee];

    /* A re-INVITE that changes nothing whatsoever. */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 failed (%d)", status));
        rc = -1610;
        goto on_return;
    }

    g_ctx.med_state_target = 2;
    if (!wait_until(&media_state_reached, callee, 8000) ||
        !wait_until(&media_state_reached, caller, 8000))
    {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE media update did not complete"));
        rc = -1611;
        goto on_return;
    }

    /* Give a teardown that trails the media update a chance to be seen. */
    pump_events(MEDIA_SETTLE_MSEC);

    /* Guard against the test quietly degrading into a no-op. */
    if (!g_ctx.rx_offer_had_rtcp_mux) {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE offer carried no a=rtcp-mux"));
        rc = -1612;
        goto on_return;
    }

    if (g_ctx.strm_created[caller]   != created_a ||
        g_ctx.strm_destroyed[caller] != destroyed_a ||
        g_ctx.strm_created[callee]   != created_b ||
        g_ctx.strm_destroyed[callee] != destroyed_b)
    {
        PJ_LOG(1, (THIS_FILE,
                   "    audio stream restarted on a no-op re-INVITE: caller "
                   "created %u->%u destroyed %u->%u, callee created %u->%u "
                   "destroyed %u->%u",
                   created_a, g_ctx.strm_created[caller],
                   destroyed_a, g_ctx.strm_destroyed[caller],
                   created_b, g_ctx.strm_created[callee],
                   destroyed_b, g_ctx.strm_destroyed[callee]));
        rc = -1613;
        goto on_return;
    }

on_return:
    g_ctx.inject_rtcp_mux = PJ_FALSE;
    g_ctx.rx_offer_had_rtcp_mux = PJ_FALSE;
    drain_all_calls();

    return rc;
}


/* Get the ICE ufrag and count the candidates of an RTP/RTCP component in the
 * active local SDP of a call.
 */
static pj_status_t get_local_ice_info(pjsua_call_id call_id, char *ufrag,
                                      unsigned ufrag_size,
                                      unsigned cand_cnt[2])
{
    const pjmedia_sdp_session *sdp;
    const pjmedia_sdp_media *m;
    const pjmedia_sdp_attr *attr;
    pj_status_t status;
    unsigned i;

    cand_cnt[0] = cand_cnt[1] = 0;
    ufrag[0] = '\0';

    status = pjmedia_sdp_neg_get_active_local(
                                pjsua_var.calls[call_id].inv->neg, &sdp);
    if (status != PJ_SUCCESS)
        return status;
    if (sdp->media_count == 0)
        return PJ_ENOTFOUND;

    m = sdp->media[0];
    attr = pjmedia_sdp_attr_find2(m->attr_count, m->attr, "ice-ufrag", NULL);
    if (!attr || attr->value.slen >= (pj_ssize_t)ufrag_size)
        return PJ_ENOTFOUND;
    pj_memcpy(ufrag, attr->value.ptr, attr->value.slen);
    ufrag[attr->value.slen] = '\0';

    for (i = 0; i < m->attr_count; ++i) {
        const pj_str_t *val = &m->attr[i]->value;
        const char *p;

        if (pj_strcmp2(&m->attr[i]->name, "candidate") != 0)
            continue;

        /* The component ID follows the foundation */
        p = pj_strchr(val, ' ');
        if (p && p + 1 < val->ptr + val->slen) {
            if (p[1] == '1')
                ++cand_cnt[0];
            else if (p[1] == '2')
                ++cand_cnt[1];
        }
    }

    return PJ_SUCCESS;
}


/* With ICE and RTP/RTCP multiplexing, the RTCP component is removed from the
 * ICE transport of the callee. An offerless re-INVITE then makes the callee
 * restart ICE and create an offer, which must not refer to that component.
 */
static int test_ice_rtcp_mux_offerless_reinvite(void)
{
    pjsua_call_setting opt;
    pjsua_acc_config acc_cfg, orig_cfg;
    pj_pool_t *pool;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    char ufrag[2][64];
    unsigned cand_cnt[2];
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  offerless re-INVITE with ICE and rtcp-mux"));

    pool = pjsua_pool_create("ice-rtcp-mux", 4096, 4096);
    if (!pool)
        return -19500;

    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &orig_cfg);
    if (status != PJ_SUCCESS) {
        rc = -19501;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;

    pjsua_acc_config_dup(pool, &acc_cfg, &orig_cfg);
    acc_cfg.ice_cfg_use = PJSUA_ICE_CONFIG_USE_CUSTOM;
    acc_cfg.ice_cfg.enable_ice = PJ_TRUE;
    /* The UPDATE sent when ICE completes would collide with the re-INVITE */
    acc_cfg.ice_cfg.ice_always_update = PJ_FALSE;
    acc_cfg.enable_rtcp_mux = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -19502;
        goto on_return;
    }

    rc = establish_self_call(&caller, &callee, -19520);
    if (rc != 0)
        goto on_return;

    /* Make sure that the call does use ICE with a single component */
    status = get_local_ice_info(callee, ufrag[0], sizeof(ufrag[0]), cand_cnt);
    if (status != PJ_SUCCESS || cand_cnt[0] == 0 || cand_cnt[1] != 0) {
        PJ_LOG(1, (THIS_FILE, "    unexpected ICE info in the answer: "
                   "status=%d, candidates=%u/%u", status, cand_cnt[0],
                   cand_cnt[1]));
        rc = -19503;
        goto on_return;
    }

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    pj_memcpy(g_ctx.med_state_base, g_ctx.med_state_cnt,
              sizeof(g_ctx.med_state_base));
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 failed (%d)", status));
        rc = -19504;
        goto on_return;
    }

    if (!wait_until(&media_state_advanced, callee, TEST_TIMEOUT_MSEC) ||
        !wait_until(&media_state_advanced, caller, TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE media update did not complete"));
        rc = -19505;
        goto on_return;
    }

    /* ICE must have been restarted, still with a single component */
    status = get_local_ice_info(callee, ufrag[1], sizeof(ufrag[1]), cand_cnt);
    if (status != PJ_SUCCESS || cand_cnt[0] == 0 || cand_cnt[1] != 0 ||
        pj_ansi_strcmp(ufrag[0], ufrag[1]) == 0)
    {
        PJ_LOG(1, (THIS_FILE, "    unexpected ICE info in the offer: "
                   "status=%d, candidates=%u/%u, ufrag %s -> %s", status,
                   cand_cnt[0], cand_cnt[1], ufrag[0], ufrag[1]));
        rc = -19506;
        goto on_return;
    }

on_return:
    drain_all_calls();
    if (acc_cfg_valid)
        pjsua_acc_modify(g_ctx.acc_id, &orig_cfg);
    pj_pool_release(pool);

    return rc;
}


#if defined(PJMEDIA_HAS_SRTP) && (PJMEDIA_HAS_SRTP != 0) && \
    defined(PJMEDIA_SRTP_HAS_DTLS) && (PJMEDIA_SRTP_HAS_DTLS != 0) && \
    (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL)

static pj_bool_t media_is_error(pjsua_call_id call_id)
{
    pjsua_call_info ci;

    return pjsua_call_get_info(call_id, &ci) == PJ_SUCCESS &&
           ci.media_cnt > 0 &&
           ci.media[0].status == PJSUA_CALL_MEDIA_ERROR;
}

/* Wrap the media transport in an adapter, as an application may */
static pjmedia_transport *create_adapter_tp(pjsua_call_id call_id,
                                            unsigned media_idx,
                                            pjmedia_transport *base_tp,
                                            unsigned flags)
{
    pjmedia_transport *adapter;

    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(media_idx);

    if (pjmedia_tp_adapter_create(pjsua_get_pjmedia_endpt(), NULL, base_tp,
                                  (flags & PJSUA_MED_TP_CLOSE_MEMBER) != 0,
                                  &adapter) != PJ_SUCCESS)
    {
        return NULL;
    }
    return adapter;
}

/* In a DTLS-SRTP call, the callee rejects the certificate of the caller,
 * which does not match the fingerprint in the offer. The call info must
 * show the call media in error, also when an adapter of the application
 * wraps the media transport, instead of active media that carries nothing.
 */
static int test_dtls_fprint_mismatch_media_error(pj_bool_t use_adapter,
                                                 int err_base)
{
    pjsua_acc_config acc_cfg;
    pjmedia_srtp_use prev_use_srtp;
    int prev_secure_signaling;
    pjsua_srtp_opt prev_srtp_opt;
    pj_bool_t acc_modified = PJ_FALSE;
    pj_pool_t *pool;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  DTLS-SRTP fingerprint mismatch shows as media "
               "error%s", use_adapter ? ", with a transport adapter" : ""));

    pool = pjsua_pool_create("dtlsfp", 1000, 1000);
    if (!pool)
        return err_base;

    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = err_base - 1;
        goto on_return;
    }

    prev_use_srtp = acc_cfg.use_srtp;
    prev_secure_signaling = acc_cfg.srtp_secure_signaling;
    prev_srtp_opt = acc_cfg.srtp_opt;

    acc_cfg.use_srtp = PJMEDIA_SRTP_MANDATORY;
    acc_cfg.srtp_secure_signaling = 0;
    acc_cfg.srtp_opt.keying_count = 1;
    acc_cfg.srtp_opt.keying[0] = PJMEDIA_SRTP_KEYING_DTLS_SRTP;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = err_base - 2;
        goto on_return;
    }
    acc_modified = PJ_TRUE;

    g_ctx.tamper_dtls_fprint = PJ_TRUE;
    if (use_adapter)
        pjsua_var.ua_cfg.cb.on_create_media_transport = &create_adapter_tp;

    rc = establish_self_call(&caller, &callee, err_base - 10);
    if (rc != 0)
        goto on_return;

    if (!wait_until(&media_is_error, callee, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    callee media not reported in error"));
        rc = err_base - 20;
        goto on_return;
    }

on_return:
    g_ctx.tamper_dtls_fprint = PJ_FALSE;
    drain_all_calls();
    pjsua_var.ua_cfg.cb.on_create_media_transport = NULL;
    if (acc_modified) {
        acc_cfg.use_srtp = prev_use_srtp;
        acc_cfg.srtp_secure_signaling = prev_secure_signaling;
        acc_cfg.srtp_opt = prev_srtp_opt;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    pj_pool_release(pool);

    return rc;
}

#endif  /* PJMEDIA_HAS_SRTP && PJMEDIA_SRTP_HAS_DTLS */


/* Narrowing the media direction while answering a re-INVITE must restart the
 * running stream.
 *
 * apply_med_update() narrows the negotiated direction down to the direction
 * configured for the call (PJSUA_CALL_SET_MEDIA_DIR), rewrites the a= line of
 * the SDP that goes on the wire, and stores the result in call_med->dir. If
 * is_media_changed() is handed a copy of the stream info taken before that
 * narrowing, the direction it compares is the pre-narrowing one, the media
 * looks unchanged, and the stream keeps running in its old direction - it
 * carries on transmitting although both call_med->dir and the SDP on the wire
 * say receive-only.
 *
 * The test drives exactly that situation and then asserts that the two public
 * views of the direction agree. Answering with the SDP the running stream was
 * built from (forced back to sendrecv) keeps every other field
 * is_media_changed() inspects bit-for-bit identical, so the direction is the
 * only thing that can possibly differ.
 */
static int test_dir_narrowing_restarts_stream(void)
{
    pjsua_call_setting opt;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pjsua_call_info ci;
    pjsua_stream_info psi;
    pj_pool_t *pool = NULL;
    pjmedia_sdp_session *answer = NULL;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  direction narrowing restarts the running "
               "stream"));

    g_ctx.narrow_dir_armed = PJ_FALSE;
    g_ctx.narrow_dir_call_id = PJSUA_INVALID_ID;
    g_ctx.narrow_dir_reinvite_seen = PJ_FALSE;

    rc = establish_self_call(&caller, &callee, -1700);
    if (rc != 0)
        goto on_return;

    if (caller < 0 || callee < 0) {
        rc = -1709;
        goto on_return;
    }

    /* Both legs are now running audio in ENCODING_DECODING. Arm the callee
     * leg and poke it with an ordinary no-op re-INVITE from the caller.
     */
    g_ctx.narrow_dir_call_id = callee;
    g_ctx.narrow_dir_armed = PJ_TRUE;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 failed (%d)", status));
        rc = -1710;
        goto on_return;
    }

    if (!wait_until(&reinvite_was_received, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    on_call_rx_reinvite never ran on the "
                   "callee leg"));
        rc = -1711;
        goto on_return;
    }

    /* Build the answer out of the SDP the running stream was negotiated
     * from, with the direction forced to sendrecv.
     */
    pool = pjsua_pool_create("dir-narrow-test", 1024, 1024);
    if (!pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        rc = -1712;
        goto on_return;
    }

    {
        const pjmedia_sdp_session *active = NULL;
        pjsip_inv_session *inv = pjsua_var.calls[callee].inv;
        pjmedia_sdp_media *m;

        if (!inv || !inv->neg ||
            pjmedia_sdp_neg_get_active_local(inv->neg, &active) != PJ_SUCCESS ||
            active == NULL || active->media_count < 1)
        {
            PJ_LOG(1, (THIS_FILE, "    no active local SDP on the callee leg"));
            rc = -1713;
            goto on_return;
        }

        answer = pjmedia_sdp_session_clone(pool, active);
        m = answer->media[0];
        pjmedia_sdp_media_remove_all_attr(m, "sendonly");
        pjmedia_sdp_media_remove_all_attr(m, "recvonly");
        pjmedia_sdp_media_remove_all_attr(m, "inactive");
        if (!pjmedia_sdp_attr_find2(m->attr_count, m->attr, "sendrecv", NULL) &&
            m->attr_count < PJMEDIA_MAX_SDP_ATTR)
        {
            m->attr[m->attr_count++] =
                pjmedia_sdp_attr_create(pool, "sendrecv", NULL);
        }
    }

    status = pjsua_call_answer_with_sdp(callee, answer, NULL, 200, NULL, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    answer_with_sdp failed (%d)", status));
        rc = -1714;
        goto on_return;
    }

    g_ctx.med_state_target = 2;
    if (!wait_until(&media_state_reached, callee, 8000) ||
        !wait_until(&media_state_reached, caller, 8000))
    {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE media update did not complete"));
        rc = -1715;
        goto on_return;
    }

    status = pjsua_call_get_info(callee, &ci);
    if (status != PJ_SUCCESS || ci.media_cnt < 1) {
        PJ_LOG(1, (THIS_FILE, "    call_get_info(callee) failed (%d)",
                   status));
        rc = -1716;
        goto on_return;
    }

    status = pjsua_call_get_stream_info(callee, 0, &psi);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    call_get_stream_info(callee) failed (%d)",
                   status));
        rc = -1717;
        goto on_return;
    }

    /* The direction PJSUA reports for the call media and the direction of the
     * stream that is actually running have to be the same one.
     */
    if (ci.media[0].dir != PJMEDIA_DIR_DECODING ||
        psi.info.aud.dir != PJMEDIA_DIR_DECODING)
    {
        PJ_LOG(1, (THIS_FILE, "    callee dir mismatch: call_info=%d "
                   "stream=%d, expected %d", ci.media[0].dir,
                   psi.info.aud.dir, PJMEDIA_DIR_DECODING));
        rc = -1718;
        goto on_return;
    }

    /* And that agreement has to come from an actual restart. */
    if (g_ctx.strm_destroyed[callee] != 1 || g_ctx.strm_created[callee] != 2) {
        PJ_LOG(1, (THIS_FILE, "    callee stream was not restarted exactly "
                   "once (created=%u destroyed=%u)",
                   g_ctx.strm_created[callee], g_ctx.strm_destroyed[callee]));
        rc = -1719;
        goto on_return;
    }

    /* Cross-check from the far side: the caller offered sendrecv, so it can
     * only have ended up send-only if the narrowed direction really made it
     * into the answer that went out on the wire.
     */
    status = pjsua_call_get_info(caller, &ci);
    if (status != PJ_SUCCESS || ci.media_cnt < 1) {
        PJ_LOG(1, (THIS_FILE, "    call_get_info(caller) failed (%d)",
                   status));
        rc = -1720;
        goto on_return;
    }
    if (ci.media[0].dir != PJMEDIA_DIR_ENCODING) {
        PJ_LOG(1, (THIS_FILE, "    caller dir is %d, expected %d",
                   ci.media[0].dir, PJMEDIA_DIR_ENCODING));
        rc = -1721;
        goto on_return;
    }

on_return:
    g_ctx.narrow_dir_armed = PJ_FALSE;
    g_ctx.narrow_dir_call_id = PJSUA_INVALID_ID;
    g_ctx.narrow_dir_reinvite_seen = PJ_FALSE;
    if (pool)
        pj_pool_release(pool);
    drain_all_calls();

    return rc;
}


/* Check the call is still confirmed, has exactly med_cnt media, and that
 * media[idx] has the given type and status.
 */
static int check_call_media(pjsua_call_id call_id, const char *leg,
                            unsigned med_cnt, unsigned idx,
                            pjmedia_type type, pjsua_call_media_status st,
                            int err)
{
    pjsua_call_info ci;
    pj_status_t status;

    status = pjsua_call_get_info(call_id, &ci);
    if (status != PJ_SUCCESS || ci.state != PJSIP_INV_STATE_CONFIRMED) {
        PJ_LOG(1, (THIS_FILE, "    %s leg not confirmed after re-INVITE "
                   "(status=%d)", leg, status));
        return err;
    }
    if (ci.media_cnt != med_cnt) {
        PJ_LOG(1, (THIS_FILE, "    %s leg has %u media, expected %u", leg,
                   ci.media_cnt, med_cnt));
        return err - 1;
    }
    if (ci.media[idx].type != type || ci.media[idx].status != st) {
        PJ_LOG(1, (THIS_FILE, "    %s leg media[%u]: type=%s status=%d, "
                   "expected type=%s status=%d", leg, idx,
                   pjmedia_type_name(ci.media[idx].type),
                   ci.media[idx].status, pjmedia_type_name(type), st));
        return err - 2;
    }
    return 0;
}

/* Media that pjsua does not manage (T.38 image/udptl) offered mid-call, by
 * turning the audio m-line of a re-INVITE into image/udptl.
 *
 * 1. Plain pjsua: the re-INVITE is rejected with 488 and the running audio is
 *    preserved on both legs, as before.
 * 2. App-managed: the callee takes over answering (on_call_rx_reinvite with
 *    async) and answers with an SDP keeping the image line active. Both legs
 *    must stay up with that slot reported as unmanaged (UNKNOWN/NONE), and
 *    the audio stream previously on the slot must be destroyed exactly once
 *    on each leg: when the answer arrives on the caller leg, and when the
 *    callee applies its own answer, the slot still carries the audio type and
 *    stream of the previous negotiation.
 */
static int test_app_managed_media(void)
{
    pjsua_call_setting opt;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pjmedia_sdp_session *answer;
    const pjmedia_sdp_session *active;
    pjsip_tsx_state_e tsx_state;
    unsigned i, img_idx;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  media not managed by pjsua (T.38) in re-INVITE"));

    g_ctx.app_med_pool = pjsua_pool_create("app-med-test", 1024, 1024);
    if (!g_ctx.app_med_pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        return -1800;
    }

    rc = establish_self_call(&caller, &callee, -1801);
    if (rc != 0)
        goto on_return;

    g_ctx.app_med_caller = caller;
    g_ctx.app_med_callee = callee;
    g_ctx.app_med_take_over = PJ_FALSE;
    g_ctx.app_med_reinvite_seen = PJ_FALSE;
    g_ctx.app_med_reinv_code = 0;
    g_ctx.app_med_offer = NULL;
    g_ctx.app_med_armed = PJ_TRUE;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    /* 1. Plain pjsua rejects the T.38 offer and keeps the audio. */
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 (T.38) failed (%d)", status));
        rc = -1810;
        goto on_return;
    }
    if (!wait_until(&app_med_reinvite_done, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    T.38 re-INVITE got no final response"));
        rc = -1811;
        goto on_return;
    }
    if (!g_ctx.app_med_reinvite_seen) {
        PJ_LOG(1, (THIS_FILE, "    on_call_rx_reinvite never ran on the "
                   "callee leg"));
        rc = -1812;
        goto on_return;
    }
    if (g_ctx.app_med_reinv_code != PJSIP_SC_NOT_ACCEPTABLE_HERE) {
        PJ_LOG(1, (THIS_FILE, "    plain pjsua answered the T.38 re-INVITE "
                   "with %d, expected 488", g_ctx.app_med_reinv_code));
        rc = -1813;
        goto on_return;
    }
    rc = check_call_media(callee, "callee", 1, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_ACTIVE, -1814);
    if (rc != 0)
        goto on_return;
    rc = check_call_media(caller, "caller", 1, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_ACTIVE, -1816);
    if (rc != 0)
        goto on_return;
    if (g_ctx.strm_destroyed[callee] != 0 || g_ctx.strm_destroyed[caller] != 0)
    {
        PJ_LOG(1, (THIS_FILE, "    audio stream destroyed by the rejected "
                   "re-INVITE (callee=%u caller=%u)",
                   g_ctx.strm_destroyed[callee],
                   g_ctx.strm_destroyed[caller]));
        rc = -1818;
        goto on_return;
    }

    /* 2. The callee answers the T.38 offer itself, keeping the line active. */
    g_ctx.app_med_take_over = PJ_TRUE;
    g_ctx.app_med_reinvite_seen = PJ_FALSE;
    g_ctx.app_med_reinv_code = 0;
    g_ctx.app_med_offer = NULL;
    pj_memcpy(g_ctx.med_state_base, g_ctx.med_state_cnt,
              sizeof(g_ctx.med_state_cnt));

    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 (T.38, app-managed) failed (%d)",
                   status));
        rc = -1820;
        goto on_return;
    }
    if (!wait_until(&app_med_reinvite_seen, PJSUA_INVALID_ID, 8000) ||
        g_ctx.app_med_offer == NULL)
    {
        PJ_LOG(1, (THIS_FILE, "    on_call_rx_reinvite never ran on the "
                   "callee leg"));
        rc = -1821;
        goto on_return;
    }

    /* Answer with the offer itself, moving the image line to the app's own
     * (fake) UDPTL port. The audio line stays deactivated, media[0] is that
     * zeroed audio line so the image has to be located by media name.
     */
    answer = pjmedia_sdp_session_clone(g_ctx.app_med_pool, g_ctx.app_med_offer);
    img_idx = answer->media_count;
    for (i = 0; i < answer->media_count; ++i) {
        if (pj_stricmp2(&answer->media[i]->desc.media, "image") == 0) {
            answer->media[i]->desc.port = APP_UDPTL_PORT;
            img_idx = i;
            break;
        }
    }
    if (img_idx >= answer->media_count) {
        PJ_LOG(1, (THIS_FILE, "    no image line in the offer to answer"));
        rc = -1821;
        goto on_return;
    }

    tsx_state = pjsua_var.calls[callee].inv->invite_tsx->state;
    pjsua_var.calls[callee].inv->invite_tsx->state =
        PJSIP_TSX_STATE_COMPLETED;
    status = pjsua_call_answer_with_sdp(callee, answer, NULL, 200, NULL, NULL);
    pjsua_var.calls[callee].inv->invite_tsx->state = tsx_state;
    if (status != PJ_EINVALIDOP ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER)
    {
        PJ_LOG(1, (THIS_FILE, "    failed answer_with_sdp was not rolled "
                   "back (%d)", status));
        rc = -1822;
        goto on_return;
    }

    status = pjsua_call_answer_with_sdp(callee, answer, NULL, 200, NULL, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    answer_with_sdp (T.38) failed (%d)",
                   status));
        rc = -1823;
        goto on_return;
    }

    if (!wait_until(&app_med_reinvite_done, PJSUA_INVALID_ID, 8000)) {
        PJ_LOG(1, (THIS_FILE, "    app-managed T.38 re-INVITE got no final "
                   "response"));
        rc = -1824;
        goto on_return;
    }
    if (g_ctx.app_med_reinv_code != PJSIP_SC_OK) {
        PJ_LOG(1, (THIS_FILE, "    app-managed T.38 re-INVITE answered with "
                   "%d, expected 200", g_ctx.app_med_reinv_code));
        rc = -1825;
        goto on_return;
    }
    if (!wait_until(&media_state_advanced, callee, 8000) ||
        !wait_until(&media_state_advanced, caller, 8000))
    {
        PJ_LOG(1, (THIS_FILE, "    app-managed T.38 media update did not "
                   "complete"));
        rc = -1826;
        goto on_return;
    }

    /* The audio line was deactivated by the offer, and the appended image
     * line is reported as media pjsua does not manage.
     */
    rc = check_call_media(callee, "callee", 2, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_NONE, -1826);
    if (rc != 0)
        goto on_return;
    rc = check_call_media(callee, "callee", 2, 1, PJMEDIA_TYPE_UNKNOWN,
                          PJSUA_CALL_MEDIA_NONE, -1830);
    if (rc != 0)
        goto on_return;
    rc = check_call_media(caller, "caller", 2, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_NONE, -1834);
    if (rc != 0)
        goto on_return;
    rc = check_call_media(caller, "caller", 2, 1, PJMEDIA_TYPE_UNKNOWN,
                          PJSUA_CALL_MEDIA_NONE, -1838);
    if (rc != 0)
        goto on_return;

    /* The app's own UDPTL port must be what actually went on the wire, i.e.
     * the answer was used as supplied and not normalized away.
     */
    if (pjmedia_sdp_neg_get_active_local(pjsua_var.calls[callee].inv->neg,
                                         &active) != PJ_SUCCESS ||
        img_idx >= active->media_count ||
        active->media[img_idx]->desc.port != APP_UDPTL_PORT)
    {
        PJ_LOG(1, (THIS_FILE, "    negotiated local SDP does not carry the "
                   "app's UDPTL port %d", APP_UDPTL_PORT));
        rc = -1840;
        goto on_return;
    }

    /* The audio stream that was on the slot must be gone, on both legs. */
    if (g_ctx.strm_destroyed[callee] != 1 || g_ctx.strm_created[callee] != 1 ||
        g_ctx.strm_destroyed[caller] != 1 || g_ctx.strm_created[caller] != 1)
    {
        PJ_LOG(1, (THIS_FILE, "    audio stream not destroyed exactly once: "
                   "callee created=%u destroyed=%u, caller created=%u "
                   "destroyed=%u",
                   g_ctx.strm_created[callee], g_ctx.strm_destroyed[callee],
                   g_ctx.strm_created[caller], g_ctx.strm_destroyed[caller]));
        rc = -1842;
        goto on_return;
    }

on_return:
    g_ctx.app_med_armed = PJ_FALSE;
    g_ctx.app_med_take_over = PJ_FALSE;
    g_ctx.app_med_offer = NULL;
    drain_all_calls();
    if (g_ctx.app_med_pool) {
        pj_pool_release(g_ctx.app_med_pool);
        g_ctx.app_med_pool = NULL;
    }

    return rc;
}

static pj_bool_t update_reinvite_seen(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.update_reinvite_seen;
}

static pj_bool_t uas_offer_received(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.incoming_seen;
}

static pj_bool_t uas_offer_negotiated(pjsua_call_id call_id)
{
    pjsip_inv_session *inv = pjsua_var.calls[call_id].inv;

    return inv && inv->neg &&
           pjmedia_sdp_neg_get_state(inv->neg) == PJMEDIA_SDP_NEG_STATE_DONE;
}

static pj_bool_t uas_reinvite_received(pjsua_call_id call_id)
{
    pjsip_inv_session *inv = pjsua_var.calls[call_id].inv;

    return inv && inv->invite_tsx &&
           inv->invite_tsx->role == PJSIP_ROLE_UAS;
}

static pj_bool_t managed_refer_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.managed_refer_code >= 200;
}

static pj_bool_t managed_offerless_pending(pjsua_call_id call_id)
{
    pjsip_inv_session *inv = pjsua_var.calls[call_id].inv;
    pj_bool_t pending;

    if (!inv)
        return PJ_FALSE;
    pjsip_dlg_inc_lock(inv->dlg);
    pending = pjsip_inv_has_pending_offerless_invite(inv);
    pjsip_dlg_dec_lock(inv->dlg);
    return pending;
}

static int test_managed_reinvite_responses(pjsua_call_id caller,
                                          pjsua_call_id callee,
                                          const pjsua_call_setting *opt)
{
    const pjsip_status_code codes[] = {
        PJSIP_SC_RINGING, PJSIP_SC_ACCEPTED, PJSIP_SC_NOT_ACCEPTABLE_HERE
    };
    pjsip_tx_data *tdata;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    unsigned i;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(codes); ++i) {
        g_ctx.managed_reinv_response = codes[i];
        g_ctx.app_med_reinv_code = 0;
        status = pjsua_call_reinvite2(caller, opt, NULL);
        if (status != PJ_SUCCESS ||
            !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
            !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
            g_ctx.app_med_reinv_code !=
                (i == 0 ? PJSIP_SC_INTERNAL_SERVER_ERROR :
                 i == 1 ? PJSIP_SC_OK : PJSIP_SC_NOT_ACCEPTABLE_HERE) ||
            managed_offerless_pending(callee) ||
            !call_is_confirmed(caller) || !call_is_confirmed(callee))
        {
            rc = -1990;
            goto on_return;
        }
    }
    g_ctx.managed_reinv_response = 0;
    g_ctx.uas_offer_armed = PJ_TRUE;
    g_ctx.app_med_reinv_code = 0;
    status = pjsua_call_reinvite2(caller, opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&managed_offerless_pending, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -1991;
        goto on_return;
    }
    status = pjsip_endpt_create_cancel(
                        pjsua_var.endpt,
                        pjsua_var.calls[caller].inv->invite_tsx->last_tx,
                        &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_endpt_send_request(pjsua_var.endpt, tdata, -1,
                                          NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
        g_ctx.app_med_reinv_code != PJSIP_SC_REQUEST_TERMINATED ||
        managed_offerless_pending(callee))
    {
        rc = -1992;
        goto on_return;
    }
    g_ctx.uas_offer_armed = PJ_FALSE;
    g_ctx.managed_refer_code = 0;
    status = pjsua_call_xfer(caller, &uri, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&managed_refer_done, caller, TEST_TIMEOUT_MSEC) ||
        g_ctx.managed_refer_code != PJSIP_SC_NOT_ACCEPTABLE_HERE ||
        pjsua_call_get_count() != 2 ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1993;
    }

on_return:
    g_ctx.managed_reinv_response = 0;
    g_ctx.uas_offer_armed = PJ_FALSE;
    return rc;
}

static int test_app_managed_reoffers_preserve_media_count(unsigned count,
                                                         pj_bool_t inactive)
{
    pj_pool_t *pool;
    pjmedia_sdp_session *sdp, *short_offer;
    const pjmedia_sdp_session *old_local, *active_local;
    pjsua_acc_config saved_acc_cfg, acc_cfg;
    pjsua_call_setting opt, rejected_opt, saved_opt;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    pj_bool_t acc_changed = PJ_FALSE;
    unsigned i;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  app-managed reoffers preserve %u media slots",
                        count));
    pool = pjsua_pool_create("managed-media-count", 4096, 4096);
    if (!pool)
        return -1980;
    status = parse_sdp_text(pool, app_managed_audio_sdp, &sdp);
    if (status != PJ_SUCCESS ||
        pjsua_acc_get_config(g_ctx.acc_id, pool, &saved_acc_cfg) != PJ_SUCCESS ||
        pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg) != PJ_SUCCESS)
    {
        rc = -1981;
        goto on_return;
    }
    for (i = sdp->media_count; i < count; ++i)
        sdp->media[i] = pjmedia_sdp_media_clone(pool, sdp->media[0]);
    sdp->media_count = count;
    if (inactive) {
        for (i = 0; i < count; ++i)
            sdp->media[i]->desc.port = 0;
    }
    acc_cfg.media_app_managed = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1982;
        goto on_return;
    }
    acc_changed = PJ_TRUE;
    g_ctx.uas_offer_armed = PJ_TRUE;
    g_ctx.incoming_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    opt.vid_cnt = opt.txt_cnt = 0;
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt, sdp, &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&uas_offer_received, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -1983;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;
    saved_opt = pjsua_var.calls[callee].opt;
    rejected_opt = opt;
    rejected_opt.aud_cnt = 0;
    status = pjsua_call_answer2(callee, &rejected_opt, PJSIP_SC_OK,
                               NULL, NULL);
    if (status != PJ_EINVALIDOP ||
        pjsua_var.calls[callee].opt_inited ||
        pj_memcmp(&pjsua_var.calls[callee].opt, &saved_opt,
                  sizeof(saved_opt)) != 0)
    {
        rc = -1989;
        goto on_return;
    }
    status = pjsua_call_answer_with_sdp(callee, sdp, &opt, PJSIP_SC_OK,
                                       NULL, NULL);
    if (status != PJ_SUCCESS ||
        !pjsua_var.calls[callee].opt_inited ||
        pjsua_var.calls[callee].opt.aud_cnt != opt.aud_cnt ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&call_is_confirmed, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -1984;
        goto on_return;
    }
    g_ctx.uas_offer_armed = PJ_FALSE;
    if (inactive) {
        if (pjsua_var.calls[caller].med_cnt != count ||
            pjsua_var.calls[callee].med_cnt != count ||
            pjsua_var.calls[caller].audio_idx != -1 ||
            pjsua_var.calls[callee].audio_idx != -1)
        {
            rc = -1996;
        }
        for (i = 0; i < count; ++i) {
            if (pjsua_var.calls[caller].media[i].tp ||
                pjsua_var.calls[callee].media[i].tp ||
                pjsua_var.calls[caller].media[i].state !=
                    PJSUA_CALL_MEDIA_NONE ||
                pjsua_var.calls[callee].media[i].state !=
                    PJSUA_CALL_MEDIA_NONE)
            {
                rc = -1997;
            }
        }
        goto on_return;
    }
    status = pjmedia_sdp_neg_get_active_local(pjsua_var.calls[caller].inv->neg,
                                             &old_local);
    if (status != PJ_SUCCESS) {
        rc = -1994;
        goto on_return;
    }
    short_offer = pjmedia_sdp_session_clone(pool, sdp);
    --short_offer->media_count;
    status = pjsua_call_set_sdp(caller, sdp);
    if (status != PJ_SUCCESS ||
        pjsua_call_set_sdp(caller, NULL) != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_active_local(pjsua_var.calls[caller].inv->neg,
                                         &active_local) != PJ_SUCCESS ||
        active_local != old_local ||
        pjsua_call_set_sdp(caller, NULL) != PJ_EINVALIDOP)
    {
        rc = -1998;
        goto on_return;
    }
    for (i = 0; i < 3; ++i) {
        if (i == 0)
            status = reinvite_with_sdp(caller, &opt, short_offer);
        else if (i == 1)
            status = update_with_sdp(caller, &opt, short_offer);
        else
            status = pjsua_call_set_sdp(caller, short_offer);
        if (status != PJMEDIA_SDPNEG_EMISMEDIA ||
            pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
                PJMEDIA_SDP_NEG_STATE_DONE ||
            pjmedia_sdp_neg_get_active_local(pjsua_var.calls[caller].inv->neg,
                                             &active_local) != PJ_SUCCESS ||
            active_local != old_local ||
            pjsua_var.calls[caller].inv->invite_tsx ||
            pjsua_var.calls[caller].med_cnt != count ||
            pjsua_var.calls[caller].med_prov_cnt != count)
        {
            rc = -1995;
            goto on_return;
        }
    }
    g_ctx.first_class_offer_armed = PJ_TRUE;
    g_ctx.first_class_offer_caller = caller;
    g_ctx.first_class_offer_callee = callee;
    for (i = 0; i < 8; ++i) {
        if (i % 2 == 0) {
            status = reinvite_with_sdp(caller, &opt, i < 4 ? sdp : NULL);
            if (status == PJ_SUCCESS &&
                !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC))
                status = PJ_ETIMEDOUT;
        } else {
            status = update_with_sdp(caller, &opt, i < 4 ? sdp : NULL);
            if (status == PJ_SUCCESS &&
                !wait_until(&update_tsx_done, caller, TEST_TIMEOUT_MSEC))
                status = PJ_ETIMEDOUT;
        }
        if (status != PJ_SUCCESS ||
            pjsua_var.calls[caller].med_cnt != count ||
            pjsua_var.calls[caller].med_prov_cnt != count ||
            pjsua_var.calls[callee].med_cnt != count ||
            pjsua_var.calls[callee].med_prov_cnt != count)
        {
            rc = -1985;
            goto on_return;
        }
    }
    g_ctx.first_class_offer_armed = PJ_FALSE;
    g_ctx.offerless_armed = PJ_TRUE;
    g_ctx.app_med_armed = PJ_TRUE;
    g_ctx.app_med_caller = caller;
    g_ctx.app_med_reinv_code = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
        g_ctx.app_med_reinv_code != PJSIP_SC_OK ||
        g_ctx.offerless_caller_set_status != PJ_SUCCESS ||
        pjsua_var.calls[caller].med_cnt != count ||
        pjsua_var.calls[caller].med_prov_cnt != count ||
        pjsua_var.calls[callee].med_cnt != count ||
        pjsua_var.calls[callee].med_prov_cnt != count ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1986;
    }
    if (rc == 0)
        rc = test_managed_reinvite_responses(caller, callee, &opt);
    for (i = 0; i < count && rc == 0; ++i) {
        if (pjsua_var.calls[caller].media[i].tp ||
            pjsua_var.calls[caller].media_prov[i].tp ||
            pjsua_var.calls[callee].media[i].tp ||
            pjsua_var.calls[callee].media_prov[i].tp)
        {
            rc = -1988;
        }
    }

on_return:
    g_ctx.uas_offer_armed = PJ_FALSE;
    g_ctx.first_class_offer_armed = PJ_FALSE;
    g_ctx.offerless_armed = PJ_FALSE;
    g_ctx.app_med_armed = PJ_FALSE;
    drain_all_calls();
    if (acc_changed) {
        status = pjsua_acc_modify(g_ctx.acc_id, &saved_acc_cfg);
        if (status != PJ_SUCCESS && rc == 0)
            rc = -1987;
    }
    pj_pool_release(pool);
    return rc;
}

static pj_bool_t reliable_early_sdp_done(pjsua_call_id call_id)
{
    pjsip_inv_session *inv = pjsua_var.calls[call_id].inv;

    return inv && inv->state == PJSIP_INV_STATE_EARLY &&
           inv->sdp_done_early_rel && inv->neg &&
           pjmedia_sdp_neg_get_state(inv->neg) == PJMEDIA_SDP_NEG_STATE_DONE;
}

static int test_app_managed_response_offer_blocks_update(pj_bool_t queued,
                                                        pj_bool_t initial_offer)
{
    pjsua_acc_config acc_cfg, saved_acc_cfg;
    pjsua_call_setting opt, answer_opt;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pj_pool_t *pool;
    pjmedia_sdp_session *sdp, *different_offer, *matching_offer;
    const pjmedia_sdp_session *pending_offer;
    pjsip_tx_data *tdata = NULL;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_str_t part_type = pj_str("text"), part_subtype = pj_str("plain");
    pj_str_t part_text = pj_str("UPDATE offer tracking");
    pjsua_msg_data msg_data;
    pjsip_multipart_part *part;
    pjsua_call_op_param param;
    pjsip_inv_session *inv;
    pjsip_transaction *tsx;
    pj_status_t status;
    pj_bool_t acc_changed = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  app-managed response offers block UPDATE "
                        "until ACK/PRACK (queued=%d)", queued));
    pool = pjsua_pool_create("uas-offer-test", 4096, 4096);
    if (!pool)
        return -1950;
    status = parse_sdp_text(pool, app_managed_audio_sdp, &sdp);
    if (status != PJ_SUCCESS) {
        rc = -1951;
        goto on_return;
    }
    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &saved_acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1952;
        goto on_return;
    }
    status = pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1952;
        goto on_return;
    }
    acc_cfg.media_app_managed = PJ_TRUE;
    acc_cfg.require_100rel = PJSUA_100REL_MANDATORY;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1953;
        goto on_return;
    }
    acc_changed = PJ_TRUE;
    g_ctx.uas_offer_armed = PJ_TRUE;
    g_ctx.incoming_seen = PJ_FALSE;
    g_ctx.uas_offer_answer_status = PJ_EUNKNOWN;
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = opt.vid_cnt = opt.txt_cnt = 0;
    if (!initial_offer)
        opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    answer_opt = opt;
    answer_opt.flag &= ~PJSUA_CALL_NO_SDP_OFFER;
    status = make_call_with_sdp(g_ctx.acc_id, &uri, &opt,
                                initial_offer ? sdp : NULL, &caller);
    if (status == PJ_SUCCESS && !initial_offer &&
        (pjsua_call_set_sdp(caller, sdp) != PJ_EINVALIDOP ||
         pjsua_var.calls[caller].inv->neg))
    {
        rc = -1973;
        goto on_return;
    }
    if (status != PJ_SUCCESS ||
        !wait_until(&uas_offer_received, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -1954;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;
    inv = pjsua_var.calls[callee].inv;
    if (!initial_offer &&
        (update_with_sdp(caller, &answer_opt, sdp) != PJ_EINVALIDOP ||
         reinvite_with_sdp(caller, &answer_opt, sdp) != PJSIP_ESESSIONSTATE ||
         pjsua_var.calls[caller].inv->neg))
    {
        rc = -1975;
        goto on_return;
    }
    if (queued) {
        status = pjsua_call_answer2(callee, &answer_opt, PJSIP_SC_RINGING,
                                   NULL, NULL);
        if (status != PJ_SUCCESS || !inv->invite_tsx->last_tx ||
            inv->invite_tsx->last_tx->msg->body != NULL)
        {
            rc = -1955;
            goto on_return;
        }
    }
    status = pjsua_call_answer_with_sdp(callee, sdp, &answer_opt,
                                       PJSIP_SC_PROGRESS, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !(inv->options & PJSIP_INV_REQUIRE_100REL) ||
        (queued &&
         (inv->invite_tsx->status_code != PJSIP_SC_RINGING ||
          inv->invite_tsx->last_tx->msg->body != NULL)) ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            (initial_offer ? PJMEDIA_SDP_NEG_STATE_DONE :
                             PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER))
    {
        rc = -1955;
        goto on_return;
    }
    tsx = inv->invite_tsx;
    /* No polling: the 183 offer is sent or queued, but not acknowledged. */
    if (!initial_offer) {
        status = pjsua_call_update(callee, 0, NULL);
        if (status != PJ_EINVALIDOP || inv->invite_tsx != tsx ||
            inv->update_tsx ||
            pjmedia_sdp_neg_get_state(inv->neg) !=
                PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
        {
            rc = -1956;
            goto on_return;
        }
    }
    if (!wait_until(&uas_offer_negotiated, callee, TEST_TIMEOUT_MSEC) ||
        (initial_offer &&
         !wait_until(&reliable_early_sdp_done, caller, TEST_TIMEOUT_MSEC)) ||
        (!initial_offer && g_ctx.uas_offer_answer_status != PJ_SUCCESS) ||
        (!initial_offer && !inv->sdp_done_early_rel) ||
        inv->state != PJSIP_INV_STATE_EARLY ||
        inv->invite_tsx != tsx)
    {
        rc = -1957;
        goto on_return;
    }
    if (initial_offer) {
        status = pjsua_call_answer_with_sdp(callee, sdp, &answer_opt,
                                           PJSIP_SC_OK, NULL, NULL);
        if (status != PJ_EINVALIDOP ||
            inv->invite_tsx != tsx || tsx->status_code >= 200 ||
            pjmedia_sdp_neg_get_state(inv->neg) !=
                PJMEDIA_SDP_NEG_STATE_DONE)
        {
            rc = -1972;
            goto on_return;
        }
        status = pjsua_call_set_sdp(caller, sdp);
        if (status != PJ_SUCCESS ||
            pjmedia_sdp_neg_get_neg_local(pjsua_var.calls[caller].inv->neg,
                                          &pending_offer) != PJ_SUCCESS)
        {
            rc = -1968;
            goto on_return;
        }
        different_offer = pjmedia_sdp_session_clone(pool, pending_offer);
        ++different_offer->media[0]->desc.port;
        status = pjsip_inv_update(pjsua_var.calls[caller].inv, NULL,
                                  different_offer, &tdata);
        if (status != PJMEDIA_SDPNEG_EINSTATE || tdata ||
            pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
                PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
        {
            rc = -1969;
            goto on_return;
        }
        matching_offer = pjmedia_sdp_session_clone(pool, sdp);
        matching_offer->origin.id += 100;
        matching_offer->origin.version += 100;
        status = pjsip_inv_update(pjsua_var.calls[caller].inv, NULL,
                                  matching_offer, &tdata);
        if (status != PJ_SUCCESS || !tdata) {
            rc = -1970;
            goto on_return;
        }
        pjsip_tx_data_dec_ref(tdata);
        tdata = NULL;
        pjsua_msg_data_init(&msg_data);
        pjsip_media_type_init2(&msg_data.multipart_ctype, "multipart", "mixed");
        part = pjsip_multipart_create_part(pool);
        part->body = pjsip_msg_body_create(pool, &part_type, &part_subtype,
                                           &part_text);
        pj_list_push_back(&msg_data.multipart_parts, part);
        pjsua_call_op_param_default(&param);
        param.msg_data = &msg_data;
        status = pjsua_call_update3(caller, &param);
        if (status != PJ_SUCCESS ||
            !pjsua_var.calls[caller].inv->update_tsx ||
            pj_stricmp2(&pjsua_var.calls[caller].inv->update_tsx->
                         last_tx->msg->body->content_type.type,
                         "multipart") != 0 ||
            pjsip_inv_reinvite(pjsua_var.calls[caller].inv, NULL, NULL,
                               &tdata) != PJ_EINVALIDOP ||
            pjsua_call_set_sdp(caller, NULL) != PJ_EINVALIDOP ||
            pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
                PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER ||
            pjsua_call_update(caller, 0, NULL) != PJ_EINVALIDOP)
        {
            rc = -1974;
            goto on_return;
        }
        if (status != PJ_SUCCESS ||
            !wait_until(&update_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
            !pjsua_var.calls[caller].inv->invite_tsx ||
            pjsua_var.calls[caller].inv->state != PJSIP_INV_STATE_EARLY ||
            g_ctx.uas_offer_answer_status != PJ_SUCCESS)
        {
            rc = -1971;
            goto on_return;
        }
    }

    {
        /* An incoming INVITE must not block a new offer after PRACK. */
        status = pjsua_call_set_sdp(callee, sdp);
        if (status == PJ_SUCCESS)
            status = pjsua_call_update(callee, 0, NULL);
        if (status != PJ_SUCCESS ||
            !wait_until(&update_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
            inv->invite_tsx != tsx ||
            g_ctx.uas_offer_answer_status != PJ_SUCCESS)
        {
            rc = -1958;
            goto on_return;
        }
    }
    status = pjsua_call_answer(callee, PJSIP_SC_OK, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&call_is_confirmed, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -1959;
        goto on_return;
    }

    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        pjsua_call_set_sdp(caller, sdp) != PJ_EINVALIDOP ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        !wait_until(&uas_reinvite_received, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -1960;
        goto on_return;
    }
    g_ctx.uas_offer_answer_status = PJ_EUNKNOWN;
    tsx = inv->invite_tsx;
    status = pjsua_call_answer2(callee, NULL, PJSIP_SC_OK, NULL, NULL);
    if (status != PJ_EINVALIDOP || inv->invite_tsx != tsx ||
        tsx->status_code >= 200 ||
        pjmedia_sdp_neg_get_state(inv->neg) != PJMEDIA_SDP_NEG_STATE_DONE)
    {
        rc = -1967;
        goto on_return;
    }
    status = pjsua_call_answer_with_sdp(callee, sdp, &answer_opt, PJSIP_SC_OK,
                                       NULL, NULL);
    if (status != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        rc = -1961;
        goto on_return;
    }
    tsx = inv->invite_tsx;
    /* No polling: the 200 offer has not received its ACK. */
    status = pjsua_call_update(callee, 0, NULL);
    if (status != PJ_EINVALIDOP || inv->invite_tsx != tsx ||
        inv->update_tsx ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        rc = -1962;
        goto on_return;
    }
    if (!wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
        g_ctx.uas_offer_answer_status != PJ_SUCCESS)
    {
        rc = -1963;
        goto on_return;
    }
    status = pjsua_call_update(callee, 0, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&update_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        rc = -1964;
    }

on_return:
    if (tdata)
        pjsip_tx_data_dec_ref(tdata);
    g_ctx.uas_offer_armed = PJ_FALSE;
    drain_all_calls();
    if (acc_changed) {
        status = pjsua_acc_modify(g_ctx.acc_id, &saved_acc_cfg);
        if (status != PJ_SUCCESS && rc == 0)
            rc = -1965;
    }
    pj_pool_release(pool);
    return rc;
}

/* Answer the incoming call with 200 from the EARLY state callback, which
 * runs while its reliable 180 (without SDP) is being sent. The 200 drops the
 * pending 180, which must then not be retransmitted, even before the ACK
 * arrives (ACKs are dropped meanwhile).
 */
static int test_final_answer_in_early_callback(void)
{
    pjsua_acc_config acc_cfg, saved_acc_cfg;
    pjsua_call_setting opt;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_pool_t *pool;
    pj_status_t status;
    pj_bool_t acc_changed = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  200 from the EARLY state callback stops the "
                         "reliable 180"));
    pool = pjsua_pool_create("early-final-test", 1024, 1024);
    if (!pool)
        return -2100;
    if (pjsua_acc_get_config(g_ctx.acc_id, pool, &saved_acc_cfg) !=
            PJ_SUCCESS ||
        pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg) != PJ_SUCCESS)
    {
        rc = -2101;
        goto on_return;
    }
    acc_cfg.require_100rel = PJSUA_100REL_MANDATORY;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -2102;
        goto on_return;
    }
    acc_changed = PJ_TRUE;

    g_ctx.uas_offer_armed = PJ_TRUE;
    g_ctx.incoming_seen = PJ_FALSE;
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &caller);
    if (status != PJ_SUCCESS ||
        !wait_until(&uas_offer_received, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -2103;
        goto on_return;
    }

    g_ctx.early_final_status = PJ_EPENDING;
    g_ctx.early_final_ringing_cnt = 0;
    g_ctx.early_final_drop_ack = PJ_TRUE;
    g_ctx.early_final_armed = PJ_TRUE;
    status = pjsua_call_answer(g_ctx.incoming_call_id, PJSIP_SC_RINGING,
                               NULL, NULL);
    if (status != PJ_SUCCESS || g_ctx.early_final_status != PJ_SUCCESS) {
        rc = -2104;
        goto on_return;
    }

    /* The first retransmission would be sent after 2 * T1 */
    pump_events(4 * pjsip_cfg()->tsx.t1 + 1000);
    g_ctx.early_final_drop_ack = PJ_FALSE;
    if (g_ctx.early_final_ringing_cnt != 1) {
        PJ_LOG(1,(THIS_FILE, "    180 sent %u times",
                  g_ctx.early_final_ringing_cnt));
        rc = -2105;
    }

on_return:
    g_ctx.early_final_drop_ack = PJ_FALSE;
    g_ctx.early_final_armed = PJ_FALSE;
    g_ctx.uas_offer_armed = PJ_FALSE;
    drain_all_calls();
    if (acc_changed) {
        status = pjsua_acc_modify(g_ctx.acc_id, &saved_acc_cfg);
        if (status != PJ_SUCCESS && rc == 0)
            rc = -2106;
    }
    pj_pool_release(pool);
    return rc;
}

static int test_hold_during_sdpless_update_and_reinvite_on_update_response(void)
{
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pjsua_call_setting opt;
    pj_status_t status;
    unsigned i;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  UPDATE offer transaction tracking"));

    rc = establish_self_call(&caller, &callee, -1940);
    if (rc != 0)
        goto on_return;

    pjsua_call_setting_default(&opt);
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_update2(caller, &opt, NULL);
    if (status != PJ_SUCCESS || pjsua_var.calls[caller].inv->update_tsx) {
        rc = -1941;
        goto on_return;
    }

    /* No event pumping: the SDP-less UPDATE is still outstanding. */
    status = pjsua_call_set_hold(caller, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -1942;
        goto on_return;
    }
    pjsua_call_setting_default(&opt);
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_UNHOLD;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC))
    {
        rc = -1943;
        goto on_return;
    }

    for (i = 0; i < 2; ++i) {
        g_ctx.update_reinvite_caller = caller;
        g_ctx.update_reinvite_seen = PJ_FALSE;
        g_ctx.update_reinvite_status = PJ_EUNKNOWN;
        g_ctx.update_reinvite_armed = PJ_TRUE;
        pjsua_call_setting_default(&opt);
        opt.vid_cnt = 0;
        opt.txt_cnt = 0;
        if (i == 0)
            opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
        status = pjsua_call_update2(caller, &opt, NULL);
        if (status != PJ_SUCCESS ||
            !wait_until(&update_reinvite_seen, caller, TEST_TIMEOUT_MSEC) ||
            g_ctx.update_reinvite_status != PJ_SUCCESS ||
            !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC))
        {
            PJ_LOG(1, (THIS_FILE, "    re-INVITE from UPDATE callback "
                       "failed (SDP=%u, status=%d)",
                       i, g_ctx.update_reinvite_status));
            rc = -1944;
            goto on_return;
        }
    }
    rc = check_call_media(caller, "caller", 1, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_ACTIVE, -1945);
    if (rc == 0)
        rc = check_call_media(callee, "callee", 1, 0, PJMEDIA_TYPE_AUDIO,
                              PJSUA_CALL_MEDIA_ACTIVE, -1948);

on_return:
    g_ctx.update_reinvite_armed = PJ_FALSE;
    drain_all_calls();
    return rc;
}

/* Ordinary async re-INVITEs still encode transport SDP and notify the app
 * before the app supplies its final answer.
 */
static int test_async_reinvite_creates_sdp(void)
{
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pj_status_t status;
    pjsip_transaction *tsx;
    pjsip_tx_data *tdata = NULL;
    pjmedia_sdp_neg_state neg_state;
    int rc;

    rc = test_app_managed_reoffers_preserve_media_count(0, PJ_TRUE);
    if (rc != 0)
        return rc;
    rc = test_app_managed_reoffers_preserve_media_count(2, PJ_TRUE);
    if (rc != 0)
        return rc;
    rc = test_app_managed_reoffers_preserve_media_count(2, PJ_FALSE);
    if (rc != 0)
        return rc;
    rc = test_app_managed_reoffers_preserve_media_count(PJSUA_MAX_CALL_MEDIA,
                                                       PJ_FALSE);
    if (rc != 0)
        return rc;
    rc = test_app_managed_response_offer_blocks_update(PJ_FALSE, PJ_FALSE);
    if (rc != 0)
        return rc;
    rc = test_app_managed_response_offer_blocks_update(PJ_TRUE, PJ_FALSE);
    if (rc != 0)
        return rc;
    rc = test_app_managed_response_offer_blocks_update(PJ_FALSE, PJ_TRUE);
    if (rc != 0)
        return rc;

    rc = test_hold_during_sdpless_update_and_reinvite_on_update_response();
    if (rc != 0)
        return rc;

    PJ_LOG(3, (THIS_FILE, "  ordinary async re-INVITE generates SDP"));

    rc = establish_self_call(&caller, &callee, -1930);
    if (rc != 0)
        goto on_return;

    if ((pjsua_var.calls[caller].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) ||
        (pjsua_var.calls[callee].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
    {
        rc = -1931;
        goto on_return;
    }

    pjsua_var.calls[callee].offer_app_managed = PJ_TRUE;
    if (pjsua_call_media_is_app_managed(&pjsua_var.calls[callee])) {
        pjsua_var.calls[callee].offer_app_managed = PJ_FALSE;
        rc = -1975;
        goto on_return;
    }
    pjsua_var.calls[callee].offer_app_managed = PJ_FALSE;

    g_ctx.async_sdp_pool = pjsua_pool_create("async-sdp-test", 4096, 4096);
    if (!g_ctx.async_sdp_pool) {
        rc = -1932;
        goto on_return;
    }
    g_ctx.async_sdp_callee = callee;
    g_ctx.async_sdp_answer = NULL;
    g_ctx.async_sdp_count = 0;
    g_ctx.async_sdp_armed = PJ_TRUE;

    status = pjsua_call_reinvite2(caller, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&async_sdp_created, callee, TEST_TIMEOUT_MSEC) ||
        g_ctx.async_sdp_count != 1 ||
        !pjsua_var.calls[callee].inv->invite_tsx ||
        pjsua_var.calls[callee].inv->invite_tsx->status_code >= 200)
    {
        PJ_LOG(1, (THIS_FILE, "    async re-INVITE did not generate an "
                   "answer before the final response (status=%d, count=%u)",
                   status, g_ctx.async_sdp_count));
        rc = -1933;
        goto on_return;
    }

    tsx = pjsua_var.calls[callee].inv->invite_tsx;
    neg_state = pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg);
    status = pjsip_inv_reinvite(pjsua_var.calls[callee].inv, NULL,
                               g_ctx.async_sdp_answer, &tdata);
    if (status != PJ_EINVALIDOP || tdata ||
        pjsua_var.calls[callee].inv->invite_tsx != tsx ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg) != neg_state)
    {
        if (tdata)
            pjsip_tx_data_dec_ref(tdata);
        rc = -1966;
        goto on_return;
    }
    status = pjsua_call_reinvite2(callee, NULL, NULL);
    if (status != PJ_EINVALIDOP ||
        pjsua_var.calls[callee].inv->invite_tsx != tsx ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg) != neg_state)
    {
        rc = -1966;
        goto on_return;
    }

    status = pjsua_call_answer_with_sdp(callee, g_ctx.async_sdp_answer,
                                       NULL, PJSIP_SC_OK, NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    async re-INVITE answer failed (%d)",
                   status));
        rc = -1934;
        goto on_return;
    }
    rc = check_call_media(caller, "caller", 1, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_ACTIVE, -1935);
    if (rc == 0)
        rc = check_call_media(callee, "callee", 1, 0, PJMEDIA_TYPE_AUDIO,
                              PJSUA_CALL_MEDIA_ACTIVE, -1938);

on_return:
    g_ctx.async_sdp_armed = PJ_FALSE;
    drain_all_calls();
    g_ctx.async_sdp_answer = NULL;
    if (g_ctx.async_sdp_pool) {
        pj_pool_release(g_ctx.async_sdp_pool);
        g_ctx.async_sdp_pool = NULL;
    }
    return rc;
}

/* An async re-offer with no active media must still get 488 (the #5068
 * T.38 exception requires sdp_has_active_media()), while a persistently
 * app-managed call (PJSUA_CALL_MEDIA_APP_MANAGED) must accept it
 * unconditionally, since the application owns all of its media.
 *
 * 1. Ordinary call + async take-over: same offer as test_app_managed_media()
 *    but with no active media -> still rejected with 488, audio preserved.
 * 2. Persistently app-managed call (account default): same offer reaches
 *    the negotiator unrejected, left for the app to answer.
 */
static int test_async_reoffer_no_active_media(void)
{
    pjsua_call_setting opt;
    pjsua_acc_config acc_cfg;
    pj_status_t status;
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pjmedia_sdp_session *answer, *sdp;
    pj_bool_t acc_cfg_valid = PJ_FALSE;
    int rc;

    rc = test_async_reinvite_creates_sdp();
    if (rc != 0)
        return rc;

    PJ_LOG(3, (THIS_FILE, "  async re-offer with no active media"));

    g_ctx.app_med_pool = pjsua_pool_create("no-active-media-test", 1024, 1024);
    if (!g_ctx.app_med_pool) {
        PJ_LOG(1, (THIS_FILE, "    failed to create pool"));
        return -1900;
    }

    rc = establish_self_call(&caller, &callee, -1901);
    if (rc != 0)
        goto on_return;

    g_ctx.app_med_caller = caller;
    g_ctx.app_med_callee = callee;
    g_ctx.app_med_take_over = PJ_TRUE;
    g_ctx.app_med_zero_media = PJ_TRUE;
    g_ctx.app_med_reinvite_seen = PJ_FALSE;
    g_ctx.app_med_reinv_code = 0;
    g_ctx.app_med_offer = NULL;
    g_ctx.app_med_armed = PJ_TRUE;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;

    /* 1. Ordinary call: must still be rejected with 488. */
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 (no active media) failed (%d)",
                   status));
        rc = -1910;
        goto on_return;
    }
    if (!wait_until(&app_med_reinvite_done, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE got no final response"));
        rc = -1911;
        goto on_return;
    }
    if (!g_ctx.app_med_reinvite_seen) {
        PJ_LOG(1, (THIS_FILE, "    on_call_rx_reinvite never ran on the "
                   "callee leg"));
        rc = -1912;
        goto on_return;
    }
    if (g_ctx.app_med_reinv_code != PJSIP_SC_NOT_ACCEPTABLE_HERE) {
        PJ_LOG(1, (THIS_FILE, "    ordinary call accepted an async "
                   "re-offer with no active media (%d), expected 488",
                   g_ctx.app_med_reinv_code));
        rc = -1913;
        goto on_return;
    }
    rc = check_call_media(callee, "callee", 1, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_ACTIVE, -1914);
    if (rc != 0)
        goto on_return;
    rc = check_call_media(caller, "caller", 1, 0, PJMEDIA_TYPE_AUDIO,
                          PJSUA_CALL_MEDIA_ACTIVE, -1916);
    if (rc != 0)
        goto on_return;

    g_ctx.app_med_armed = PJ_FALSE;
    drain_all_calls();
    caller = callee = PJSUA_INVALID_ID;

    /* 2. Persistently app-managed call (account default on both legs): the
     * same offer must not be auto-rejected.
     */
    status = pjsua_acc_get_config(g_ctx.acc_id, g_ctx.app_med_pool, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1920;
        goto on_return;
    }
    acc_cfg_valid = PJ_TRUE;
    acc_cfg.media_app_managed = PJ_TRUE;
    status = pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    if (status != PJ_SUCCESS) {
        rc = -1921;
        goto on_return;
    }

    status = parse_sdp_text(g_ctx.app_med_pool,
                            app_managed_two_audio_sdp, &sdp);
    if (status == PJ_SUCCESS)
        status = establish_app_managed_self_call(sdp, &caller, &callee);
    if (status != PJ_SUCCESS) {
        rc = -1922;
        goto on_return;
    }

    if (!(pjsua_var.calls[caller].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) ||
        !(pjsua_var.calls[callee].opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
    {
        /* Both legs must have inherited the account's app-managed default
         * for this test to actually exercise the fixed code path.
         */
        rc = -1923;
        goto on_return;
    }

    g_ctx.app_med_caller = caller;
    g_ctx.app_med_callee = callee;
    g_ctx.app_med_take_over = PJ_TRUE;
    g_ctx.app_med_zero_media = PJ_TRUE;
    g_ctx.app_med_reinvite_seen = PJ_FALSE;
    g_ctx.app_med_reinv_code = 0;
    g_ctx.app_med_offer = NULL;
    g_ctx.app_med_armed = PJ_TRUE;

    answer = pjmedia_sdp_session_clone(g_ctx.app_med_pool, sdp);
    answer->media[0]->desc.port = 0;
    answer->media[1]->desc.port = 0;
    status = reinvite_with_sdp(caller, &opt, answer);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 (app-managed, no active "
                   "media) failed (%d)", status));
        rc = -1924;
        goto on_return;
    }
    if (!wait_until(&app_med_reinvite_seen, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC) ||
        g_ctx.app_med_offer == NULL)
    {
        PJ_LOG(1, (THIS_FILE, "    on_call_rx_reinvite never ran on the "
                   "callee leg"));
        rc = -1925;
        goto on_return;
    }

    /* The offer reached the negotiator (i.e. apply_call_setting() did not
     * reject it for lacking active media): answer with the same
     * all-ports-zero SDP, a legal "all media deactivated" answer.
     */
    answer = pjmedia_sdp_session_clone(g_ctx.app_med_pool, g_ctx.app_med_offer);
    status = pjsua_call_answer_with_sdp(callee, answer, NULL, 200, NULL, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    answer_with_sdp (no active media) "
                   "failed (%d)", status));
        rc = -1926;
        goto on_return;
    }

    if (!wait_until(&app_med_reinvite_done, PJSUA_INVALID_ID,
                    TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    app-managed re-INVITE got no final "
                   "response"));
        rc = -1927;
        goto on_return;
    }
    if (g_ctx.app_med_reinv_code != PJSIP_SC_OK) {
        PJ_LOG(1, (THIS_FILE, "    app-managed call rejected its own "
                   "no-active-media answer (%d), expected 200",
                   g_ctx.app_med_reinv_code));
        rc = -1928;
        goto on_return;
    }

on_return:
    g_ctx.app_med_armed = PJ_FALSE;
    g_ctx.app_med_take_over = PJ_FALSE;
    g_ctx.app_med_zero_media = PJ_FALSE;
    g_ctx.app_med_offer = NULL;
    drain_all_calls();
    if (acc_cfg_valid) {
        acc_cfg.media_app_managed = PJ_FALSE;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    if (g_ctx.app_med_pool) {
        pj_pool_release(g_ctx.app_med_pool);
        g_ctx.app_med_pool = NULL;
    }

    return rc;
}


/*****************************************************************************
 * Main entry point
 *****************************************************************************/
static int test_answer_with_pending_local_offer(void)
{
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pjsip_inv_session *inv;
    const pjmedia_sdp_session *active = NULL;
    const pjmedia_sdp_session *pending = NULL;
    const pjmedia_sdp_session *retained = NULL;
    pj_status_t status;
    int rc;

    rc = establish_self_call(&caller, &callee, -1900);
    if (rc != 0)
        goto on_return;

    inv = pjsua_var.calls[callee].inv;
    status = pjmedia_sdp_neg_get_active_local(inv->neg, &active);
    if (status != PJ_SUCCESS) {
        rc = -1910;
        goto on_return;
    }

    status = pjsip_inv_set_local_sdp(inv, active);
    if (status != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_neg_local(inv->neg, &pending) != PJ_SUCCESS)
    {
        rc = -1911;
        goto on_return;
    }

    status = pjsua_call_answer_with_sdp(callee, active, NULL, 200, NULL, NULL);
    if (status != PJMEDIA_SDPNEG_EINSTATE ||
        pjmedia_sdp_neg_get_state(inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER ||
        pjmedia_sdp_neg_get_neg_local(inv->neg, &retained) != PJ_SUCCESS ||
        retained != pending)
    {
        rc = -1912;
        goto on_return;
    }

on_return:
    drain_all_calls();
    return rc;
}

static pj_pool_t *(*late_offer_create_pool)(pj_pool_factory *factory,
                                           const char *name,
                                           pj_size_t initial_size,
                                           pj_size_t increment_size,
                                           pj_size_t alignment,
                                           pj_pool_callback *callback);

static pj_pool_t *late_offer_fail_create_pool(pj_pool_factory *factory,
                                             const char *name,
                                             pj_size_t initial_size,
                                             pj_size_t increment_size,
                                             pj_size_t alignment,
                                             pj_pool_callback *callback)
{
    /* Fail response cloning only after the supplied offer is installed. */
    if (g_ctx.late_offer_fail_answer &&
        g_ctx.incoming_call_id != PJSUA_INVALID_ID &&
        name && pj_ansi_strncmp(name, "tdta", 4) == 0)
    {
        pjsip_inv_session *inv =
            pjsua_var.calls[g_ctx.incoming_call_id].inv;

        if (inv && inv->last_answer && inv->neg &&
            pjmedia_sdp_neg_get_state(inv->neg) ==
                PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
        {
            g_ctx.late_offer_fail_answer = PJ_FALSE;
            g_ctx.late_offer_answer_failed = PJ_TRUE;
            return NULL;
        }
    }
    return late_offer_create_pool(factory, name, initial_size, increment_size,
                                   alignment, callback);
}

static pj_bool_t late_offer_answer_failed(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.late_offer_answer_failed;
}

static int test_initial_late_sdp_offer(pj_bool_t async_answer,
                                       pj_bool_t async_ack,
                                       pj_bool_t fail_answer)
{
    pjsua_call_id seed_caller = PJSUA_INVALID_ID;
    pjsua_call_id seed_callee = PJSUA_INVALID_ID;
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee = PJSUA_INVALID_ID;
    pjsua_call_setting opt;
    pjsip_inv_session *inv;
    const pjmedia_sdp_session *seed_sdp = NULL;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  initial late SDP offer (answer=%s ACK=%s fail=%d)",
               async_answer ? "async" : "sync",
               async_ack ? "async" : "sync", fail_answer));

    g_ctx.skip_answer2_overlimit_probe = PJ_TRUE;
    rc = establish_self_call(&seed_caller, &seed_callee, -1930);
    g_ctx.skip_answer2_overlimit_probe = PJ_FALSE;
    if (rc != 0)
        goto on_return;

    inv = pjsua_var.calls[seed_callee].inv;
    status = pjmedia_sdp_neg_get_active_local(inv->neg, &seed_sdp);
    if (status != PJ_SUCCESS) {
        rc = -1936;
        goto on_return;
    }
    g_ctx.late_offer_sdp = pjmedia_sdp_session_clone(pjsua_var.pool,
                                                     seed_sdp);
    if (!g_ctx.late_offer_sdp) {
        rc = -1937;
        goto on_return;
    }
    drain_all_calls();

    g_ctx.late_offer_armed = PJ_TRUE;
    g_ctx.incoming_seen = PJ_FALSE;
    g_ctx.incoming_call_id = PJSUA_INVALID_ID;
    g_ctx.late_offer_caller = PJSUA_INVALID_ID;
    g_ctx.late_offer_initial_med_cnt = 1;
    g_ctx.late_offer_answer_status = PJ_EUNKNOWN;
    g_ctx.late_offer_ack_status = PJ_EUNKNOWN;
    g_ctx.late_offer_cross_call_ack_status = PJ_EUNKNOWN;
    g_ctx.late_offer_ack_seen = PJ_FALSE;
    g_ctx.late_offer_async_answer = async_answer;
    g_ctx.late_offer_async_ack = async_ack;
    g_ctx.late_offer_ack_sdp = NULL;
    pj_bzero(g_ctx.med_state_cnt, sizeof(g_ctx.med_state_cnt));
    g_ctx.late_offer_fail_answer = fail_answer;
    g_ctx.late_offer_answer_failed = PJ_FALSE;
    if (fail_answer) {
        late_offer_create_pool = pjsua_var.cp.factory.create_pool;
        pjsua_var.cp.factory.create_pool = &late_offer_fail_create_pool;
    }

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &caller);
    if (status != PJ_SUCCESS) {
        rc = -1938;
        goto on_return;
    }
    g_ctx.late_offer_caller = caller;

    if (async_answer) {
        if (!wait_until(&uas_offer_received, caller, 8000)) {
            rc = -1943;
            goto on_return;
        }
        callee = g_ctx.incoming_call_id;
        {
            pjsip_tx_data *last_tx;
            pjsip_tx_data *last_answer;
            pj_bool_t opt_inited;
            unsigned med_prov_cnt;

            inv = pjsua_var.calls[callee].inv;
            last_tx = inv->invite_tsx->last_tx;
            last_answer = inv->last_answer;
            opt_inited = pjsua_var.calls[callee].opt_inited;
            med_prov_cnt = pjsua_var.calls[callee].med_prov_cnt;
            if ((pjsua_var.calls[callee].opt.flag &
                 PJSUA_CALL_MEDIA_APP_MANAGED) ||
                (inv->options & PJSIP_INV_REQUIRE_100REL) || inv->neg)
            {
                PJ_LOG(1, (THIS_FILE,
                           "  Invalid unreliable SDP offer test setup"));
                rc = -2032;
                goto on_return;
            }
            status = pjsua_call_answer_with_sdp(callee, g_ctx.late_offer_sdp,
                                               NULL, PJSIP_SC_PROGRESS,
                                               NULL, NULL);
            if (status != PJ_EINVALIDOP || inv->neg ||
                inv->invite_tsx->last_tx != last_tx ||
                inv->last_answer != last_answer ||
                pjsua_var.calls[callee].answer_sdp ||
                pjsua_var.calls[callee].med_ch_cb ||
                pjsua_var.calls[callee].opt_inited != opt_inited ||
                pjsua_var.calls[callee].med_prov_cnt != med_prov_cnt)
            {
                PJ_LOG(1, (THIS_FILE,
                           "  Unreliable SDP offer: expected %d, got %d "
                           "or mutated call state", PJ_EINVALIDOP, status));
                rc = -2033;
                goto on_return;
            }

            pjsua_var.calls[callee].med_ch_cb = &initial_offer_media_tp_pending;
            status = pjsua_call_answer_with_sdp(callee, g_ctx.late_offer_sdp,
                                               NULL, PJSIP_SC_OK, NULL, NULL);
            if (pjsua_var.calls[callee].med_ch_cb !=
                &initial_offer_media_tp_pending)
            {
                status = PJ_EBUG;
            }
            pjsua_var.calls[callee].med_ch_cb = NULL;
            if (status != PJ_EBUSY || inv->neg ||
                inv->invite_tsx->last_tx != last_tx ||
                inv->last_answer != last_answer ||
                pjsua_var.calls[callee].answer_sdp ||
                pjsua_var.calls[callee].opt_inited != opt_inited ||
                pjsua_var.calls[callee].med_prov_cnt != med_prov_cnt)
            {
                PJ_LOG(1, (THIS_FILE,
                           "  SDP offer during media init: expected %d, got "
                           "%d or mutated call state", PJ_EBUSY, status));
                rc = -2054;
                goto on_return;
            }
        }
        g_ctx.late_offer_answer_status =
            pjsua_call_answer_with_sdp(callee, g_ctx.late_offer_sdp,
                                       NULL, PJSIP_SC_OK, NULL, NULL);
        if (!pjsua_var.calls[callee].med_ch_cb &&
            pjsua_var.calls[callee].answer_sdp)
        {
            g_ctx.late_offer_answer_status = PJ_EBUG;
        }
        if (g_ctx.late_offer_answer_status != PJ_SUCCESS &&
            g_ctx.late_offer_answer_status != PJ_EPENDING &&
            !(fail_answer && g_ctx.late_offer_answer_status == PJ_ENOMEM))
        {
            rc = -1944;
            goto on_return;
        }
    }

    if (fail_answer) {
        if (!wait_until(&late_offer_answer_failed, caller, 8000)) {
            rc = -2051;
            goto on_return;
        }
        callee = g_ctx.incoming_call_id;
        inv = pjsua_var.calls[callee].inv;
        if (!inv || inv->neg || pjsua_var.calls[callee].answer_sdp ||
            pjsua_var.calls[callee].med_ch_cb)
        {
            PJ_LOG(1, (THIS_FILE, "    failed answer left pending SDP"));
            rc = -2052;
            goto on_return;
        }
        g_ctx.late_offer_answer_status =
            pjsua_call_answer_with_sdp(callee, g_ctx.late_offer_sdp,
                                       NULL, PJSIP_SC_OK, NULL, NULL);
        if (g_ctx.late_offer_answer_status != PJ_SUCCESS &&
            g_ctx.late_offer_answer_status != PJ_EPENDING)
        {
            PJ_LOG(1, (THIS_FILE, "    retry after failed answer failed (%d)",
                       g_ctx.late_offer_answer_status));
            rc = -2053;
            goto on_return;
        }
    }

    if (async_ack) {
        if (!wait_until(&late_offer_ack_received, caller, 8000) ||
            g_ctx.late_offer_ack_status != PJ_EPENDING ||
            send_late_offer_ack() != PJ_SUCCESS)
        {
            rc = -1945;
            goto on_return;
        }
    }

    if (!wait_until(&call_is_confirmed, caller, 8000)) {
        rc = -1939;
        goto on_return;
    }
    callee = g_ctx.incoming_call_id;
    if (callee == PJSUA_INVALID_ID ||
        !wait_until(&call_is_confirmed, callee, 8000))
    {
        rc = -1940;
        goto on_return;
    }

    g_ctx.med_state_target = 1;
    if (!wait_until(&media_state_reached, caller, 8000) ||
        !wait_until(&media_state_reached, callee, 8000))
    {
        rc = -1941;
        goto on_return;
    }

    if (!g_ctx.incoming_seen || g_ctx.late_offer_initial_med_cnt != 0 ||
        (g_ctx.late_offer_answer_status != PJ_SUCCESS &&
         g_ctx.late_offer_answer_status != PJ_EPENDING) ||
        !g_ctx.late_offer_ack_seen ||
        g_ctx.late_offer_ack_status != PJ_SUCCESS ||
        g_ctx.late_offer_cross_call_ack_status != PJ_EINVALIDOP ||
        pjsua_var.calls[callee].answer_sdp != NULL ||
        pjsua_var.calls[callee].med_cnt == 0 ||
        pjsua_var.calls[caller].med_cnt == 0 ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE)
    {
        PJ_LOG(1, (THIS_FILE, "    late SDP offer flow failed: initial media="
                   "%u answer=%d ACK seen=%d ACK status=%d callee media=%u",
                   g_ctx.late_offer_initial_med_cnt,
                   g_ctx.late_offer_answer_status,
                   g_ctx.late_offer_ack_seen,
                   g_ctx.late_offer_ack_status,
                   pjsua_var.calls[callee].med_cnt));
        rc = -1942;
    }

on_return:
    if (fail_answer && late_offer_create_pool) {
        pjsua_var.cp.factory.create_pool = late_offer_create_pool;
        late_offer_create_pool = NULL;
    }
    g_ctx.late_offer_fail_answer = PJ_FALSE;
    g_ctx.late_offer_armed = PJ_FALSE;
    g_ctx.late_offer_async_answer = PJ_FALSE;
    g_ctx.late_offer_async_ack = PJ_FALSE;
    g_ctx.late_offer_ack_sdp = NULL;
    g_ctx.late_offer_sdp = NULL;
    drain_all_calls();
    return rc;
}

static int test_sdp_error_response(void)
{
    static const unsigned codes[] = { 300, 488, 699 };
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee = PJSUA_INVALID_ID;
    pjsua_call_setting opt;
    pjsua_call *call;
    pjmedia_sdp_neg *neg;
    pjsip_transaction *tsx;
    const pjmedia_sdp_session *active;
    unsigned i, med_prov_cnt;
    int status_code;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  SDP in final error response"));

    g_ctx.skip_answer2_overlimit_probe = PJ_TRUE;
    rc = establish_self_call(&caller, &callee, -2040);
    g_ctx.skip_answer2_overlimit_probe = PJ_FALSE;
    if (rc != 0)
        goto on_return;

    g_ctx.late_offer_reinvite_armed = PJ_TRUE;
    g_ctx.late_offer_reinvite_callee = callee;
    g_ctx.late_offer_reinvite_seen = PJ_FALSE;
    g_ctx.late_offer_async_answer = PJ_TRUE;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&late_offer_reinvite_received, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -2046;
        goto on_return;
    }

    call = &pjsua_var.calls[callee];
    neg = call->inv->neg;
    tsx = call->inv->invite_tsx;
    med_prov_cnt = call->med_prov_cnt;
    status_code = tsx->status_code;
    status = pjmedia_sdp_neg_get_active_local(neg, &active);
    if (status != PJ_SUCCESS) {
        rc = -2047;
        goto on_return;
    }

    for (i = 0; i < PJ_ARRAY_SIZE(codes); ++i) {
        status = pjsua_call_answer_with_sdp(callee, active, NULL, codes[i],
                                            NULL, NULL);
        if (status != PJ_EINVALIDOP ||
            call->inv->neg != neg ||
            pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE ||
            call->med_prov_cnt != med_prov_cnt ||
            call->inv->invite_tsx != tsx || tsx->status_code != status_code)
        {
            PJ_LOG(1, (THIS_FILE, "    SDP with response %u was not rejected "
                       "without changing call state (%d)", codes[i], status));
            rc = -2048;
            goto on_return;
        }
    }

    status = pjsua_call_answer(callee, PJSIP_SC_NOT_ACCEPTABLE_HERE,
                               NULL, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC))
    {
        rc = -2049;
        goto on_return;
    }

    g_ctx.late_offer_reinvite_armed = PJ_FALSE;
    status = pjsua_call_reinvite(callee, 0, NULL);
    if (status != PJ_SUCCESS ||
        !wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee))
    {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE after rejection failed (%d)",
                   status));
        rc = -2050;
    }

on_return:
    g_ctx.late_offer_reinvite_armed = PJ_FALSE;
    g_ctx.late_offer_reinvite_callee = PJSUA_INVALID_ID;
    g_ctx.late_offer_async_answer = PJ_FALSE;
    drain_all_calls();
    return rc;
}

static int test_late_sdp_reinvite(pj_bool_t async_answer,
                                  pj_bool_t async_ack,
                                  pj_bool_t custom_offer)
{
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee = PJSUA_INVALID_ID;
    pjsua_call_setting opt;
    const pjmedia_sdp_session *active;
    unsigned callee_streams_created;
    unsigned callee_streams_destroyed;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  late SDP re-INVITE (answer=%s ACK=%s offer=%s)",
               async_answer ? "async" : "sync",
               async_ack ? "async" : "sync",
               custom_offer ? "sendonly" : "unchanged"));

    g_ctx.skip_answer2_overlimit_probe = PJ_TRUE;
    rc = establish_self_call(&caller, &callee, -1960);
    g_ctx.skip_answer2_overlimit_probe = PJ_FALSE;
    if (rc != 0)
        goto on_return;

    if (caller < 0 || callee < 0) {
        rc = -1979;
        goto on_return;
    }

    callee_streams_created = g_ctx.strm_created[callee];
    callee_streams_destroyed = g_ctx.strm_destroyed[callee];

    g_ctx.late_offer_armed = PJ_TRUE;
    g_ctx.late_offer_caller = caller;
    g_ctx.late_offer_ack_status = PJ_EUNKNOWN;
    g_ctx.late_offer_ack_seen = PJ_FALSE;
    g_ctx.late_offer_async_answer = async_answer;
    g_ctx.late_offer_async_ack = async_ack;
    g_ctx.late_offer_ack_sdp = NULL;
    g_ctx.late_offer_reinvite_armed = PJ_TRUE;
    g_ctx.late_offer_reinvite_callee = callee;
    g_ctx.late_offer_reinvite_seen = PJ_FALSE;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        rc = -1966;
        goto on_return;
    }

    if (!wait_until(&late_offer_reinvite_received, callee,
                    TEST_TIMEOUT_MSEC))
    {
        rc = -1967;
        goto on_return;
    }

    if (async_answer) {
        status = pjmedia_sdp_neg_get_active_local(
                                    pjsua_var.calls[callee].inv->neg,
                                    &active);
        if (status == PJ_SUCCESS) {
            pjsua_call *call = &pjsua_var.calls[callee];
            pjmedia_sdp_neg *neg = call->inv->neg;
            pjsip_transaction *tsx = call->inv->invite_tsx;
            unsigned med_prov_cnt = call->med_prov_cnt;
            int status_code = tsx->status_code;
            pjmedia_sdp_session *extra =
                pjmedia_sdp_session_clone(call->inv->pool_prov, active);

            extra->media[extra->media_count] =
                pjmedia_sdp_media_clone(call->inv->pool_prov,
                                        extra->media[0]);
            ++extra->media_count;
            status = pjsua_call_answer_with_sdp(callee, extra, NULL,
                                               PJSIP_SC_OK, NULL, NULL);
            if (status != PJMEDIA_SDPNEG_EMISMEDIA ||
                call->inv->neg != neg ||
                pjmedia_sdp_neg_get_state(neg) != PJMEDIA_SDP_NEG_STATE_DONE ||
                call->med_prov_cnt != med_prov_cnt ||
                call->inv->invite_tsx != tsx || tsx->status_code != status_code)
            {
                rc = -2031;
                goto on_return;
            }
            if (custom_offer) {
                pjmedia_sdp_session *offer;
                pjmedia_sdp_media *media;

                if (!active->media_count ||
                    pj_strcmp2(&active->media[0]->desc.media, "audio") != 0 ||
                    !active->media[0]->desc.port)
                {
                    PJ_LOG(1, (THIS_FILE, "    no active audio to modify"));
                    rc = -2050;
                    goto on_return;
                }
                media = active->media[0];
                if (pjmedia_sdp_attr_find2(media->attr_count, media->attr,
                                           "sendonly", NULL) ||
                    pjmedia_sdp_attr_find2(media->attr_count, media->attr,
                                           "recvonly", NULL) ||
                    pjmedia_sdp_attr_find2(media->attr_count, media->attr,
                                           "inactive", NULL) ||
                    pjmedia_sdp_attr_find2(active->attr_count, active->attr,
                                           "sendonly", NULL) ||
                    pjmedia_sdp_attr_find2(active->attr_count, active->attr,
                                           "recvonly", NULL) ||
                    pjmedia_sdp_attr_find2(active->attr_count, active->attr,
                                           "inactive", NULL))
                {
                    PJ_LOG(1, (THIS_FILE, "    expected sendrecv audio"));
                    rc = -2051;
                    goto on_return;
                }

                offer = pjmedia_sdp_session_clone(call->inv->pool_prov,
                                                  active);
                media = offer->media[0];
                pjmedia_sdp_media_remove_all_attr(media, "sendrecv");
                pjmedia_sdp_media_remove_all_attr(media, "sendonly");
                pjmedia_sdp_media_remove_all_attr(media, "recvonly");
                pjmedia_sdp_media_remove_all_attr(media, "inactive");
                if (media->attr_count >= PJMEDIA_MAX_SDP_ATTR) {
                    PJ_LOG(1, (THIS_FILE, "    no room for SDP direction"));
                    rc = -2052;
                    goto on_return;
                }
                media->attr[media->attr_count++] =
                    pjmedia_sdp_attr_create(call->inv->pool_prov,
                                            "sendonly", NULL);
                active = offer;
            }
            status = pjsua_call_answer_with_sdp(callee, active, NULL,
                                                PJSIP_SC_OK, NULL, NULL);
        }
        if (status != PJ_SUCCESS && status != PJ_EPENDING) {
            rc = -1968;
            goto on_return;
        }
    }

    if (async_ack &&
        (!wait_until(&late_offer_ack_received, caller, TEST_TIMEOUT_MSEC) ||
         g_ctx.late_offer_ack_status != PJ_EPENDING ||
         send_late_offer_ack() != PJ_SUCCESS))
    {
        rc = -1969;
        goto on_return;
    }

    if (!wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC) ||
        !g_ctx.late_offer_reinvite_seen || !g_ctx.late_offer_ack_seen ||
        g_ctx.late_offer_ack_status != PJ_SUCCESS ||
        !call_is_confirmed(caller) || !call_is_confirmed(callee) ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE)
    {
        PJ_LOG(1, (THIS_FILE, "    late SDP re-INVITE failed: NULL offer="
                   "%d ACK seen=%d ACK status=%d caller confirmed=%d "
                   "callee confirmed=%d",
                   g_ctx.late_offer_reinvite_seen,
                   g_ctx.late_offer_ack_seen,
                   g_ctx.late_offer_ack_status,
                   call_is_confirmed(caller), call_is_confirmed(callee)));
        rc = -1967;
    }

    if (rc == 0 && custom_offer) {
        const pjmedia_sdp_session *local, *remote;

        if (pjmedia_sdp_neg_get_active_local(pjsua_var.calls[callee].inv->neg,
                                             &local) != PJ_SUCCESS ||
            pjmedia_sdp_neg_get_active_remote(pjsua_var.calls[caller].inv->neg,
                                              &remote) != PJ_SUCCESS ||
            !local->media_count || !remote->media_count ||
            !local->media[0]->desc.port || !remote->media[0]->desc.port ||
            !pjmedia_sdp_attr_find2(local->media[0]->attr_count,
                                    local->media[0]->attr, "sendonly", NULL) ||
            !pjmedia_sdp_attr_find2(remote->media[0]->attr_count,
                                    remote->media[0]->attr, "sendonly", NULL))
        {
            PJ_LOG(1, (THIS_FILE, "    application sendonly offer missing "
                       "from callee local or caller remote SDP"));
            rc = -2053;
        }
    }

    if (rc == 0 && !custom_offer &&
        (g_ctx.strm_created[callee] != callee_streams_created ||
         g_ctx.strm_destroyed[callee] != callee_streams_destroyed))
    {
        PJ_LOG(1, (THIS_FILE, "    unchanged offerless re-INVITE restarted "
                   "callee media streams (created=%u/%u destroyed=%u/%u)",
                   g_ctx.strm_created[callee], callee_streams_created,
                   g_ctx.strm_destroyed[callee], callee_streams_destroyed));
        rc = -1970;
    }

on_return:
    g_ctx.late_offer_armed = PJ_FALSE;
    g_ctx.late_offer_async_answer = PJ_FALSE;
    g_ctx.late_offer_async_ack = PJ_FALSE;
    g_ctx.late_offer_ack_sdp = NULL;
    g_ctx.late_offer_reinvite_armed = PJ_FALSE;
    g_ctx.late_offer_reinvite_callee = PJSUA_INVALID_ID;
    drain_all_calls();
    return rc;
}


/* STUN waits of the media creation (#5380).
 *
 * The STUN server is a bound UDP socket that never answers, so the
 * resolution stays pending until the test cancels it.
 */
static pj_bool_t stun_sessions_gone(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return pj_list_empty(&pjsua_var.stun_res);
}

/* Bind a UDP socket on 127.0.0.1 for a STUN server and print its address */
static pj_status_t stun_srv_sock_create(pj_sock_t *p_sock, char *srv_buf,
                                        unsigned buf_len)
{
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    pj_status_t status;

    status = pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, p_sock);
    if (status != PJ_SUCCESS) {
        *p_sock = PJ_INVALID_SOCKET;
        return status;
    }
    pj_sockaddr_in_init(&addr, NULL, 0);
    addr.sin_addr.s_addr = pj_htonl(0x7f000001);
    status = pj_sock_bind(*p_sock, &addr, sizeof(addr));
    if (status == PJ_SUCCESS)
        status = pj_sock_getsockname(*p_sock, &addr, &addr_len);
    if (status == PJ_SUCCESS) {
        pj_ansi_snprintf(srv_buf, buf_len, "127.0.0.1:%u",
                         pj_ntohs(addr.sin_port));
    }
    return status;
}

/* Point pjsua at a silent STUN server and start resolving it */
static pj_status_t silent_stun_start(pj_sock_t *p_sock)
{
    char srv_buf[32];
    pj_str_t srv;
    pj_status_t status;

    status = stun_srv_sock_create(p_sock, srv_buf, sizeof(srv_buf));
    if (status != PJ_SUCCESS)
        return status;

    srv = pj_str(srv_buf);
    return pjsua_update_stun_servers(1, &srv, PJ_FALSE);
}

/* Stop the resolution and clear the STUN servers. A cancelled resolution
 * keeps its STUN socket until the request times out, and destroying it then
 * would end the next test's wait, so wait for that too.
 */
static pj_bool_t silent_stun_stop(pj_sock_t sock)
{
    pj_bool_t gone;

    pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
    gone = wait_until(&stun_sessions_gone, PJSUA_INVALID_ID,
                      3 * TEST_TIMEOUT_MSEC);
    /* The API can't clear the STUN servers */
    pjsua_var.ua_cfg.stun_srv_cnt = 0;
    pjsua_var.stun_status = PJ_SUCCESS;
    pj_bzero(&pjsua_var.stun_srv, sizeof(pjsua_var.stun_srv));
    if (sock != PJ_INVALID_SOCKET)
        pj_sock_close(sock);
    return gone;
}

static struct {
    pjsua_call_id   caller;
    pjsua_call_id   callee;

    /* Other operations during the wait */
    pj_bool_t       ops_done;
    pj_status_t     reinvite_status;
    pj_status_t     update_status;
    pj_status_t     update_nosdp_status;
    pj_status_t     hold_status;
} g_stun_wait;

static void stun_wait_hangup_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);
    pjsua_call_hangup(g_stun_wait.callee, 0, NULL, NULL);
}

static void stun_wait_ops_cb(void *user_data)
{
    pjsua_call_setting opt;

    PJ_UNUSED_ARG(user_data);

    g_stun_wait.reinvite_status =
        pjsua_call_reinvite2(g_stun_wait.caller, NULL, NULL);
    g_stun_wait.update_status =
        pjsua_call_update2(g_stun_wait.caller, NULL, NULL);
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag = PJSUA_CALL_NO_SDP_OFFER;
    g_stun_wait.update_nosdp_status =
        pjsua_call_update2(g_stun_wait.caller, &opt, NULL);
    g_stun_wait.hold_status = pjsua_call_set_hold(g_stun_wait.caller, NULL);
    g_stun_wait.ops_done = PJ_TRUE;

    pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
}

/* Turn ICE on or off for an account (off is the tests' default) */
static pj_status_t acc_set_ice(pjsua_acc_id acc_id, pj_bool_t enable)
{
    pjsua_acc_config acc_cfg;
    pj_pool_t *pool;
    pj_status_t status;

    pool = pjsua_pool_create("accice", 512, 512);
    if (!pool)
        return PJ_ENOMEM;
    status = pjsua_acc_get_config(acc_id, pool, &acc_cfg);
    if (status == PJ_SUCCESS) {
        acc_cfg.ice_cfg_use = enable ? PJSUA_ICE_CONFIG_USE_CUSTOM :
                                       PJSUA_ICE_CONFIG_USE_DEFAULT;
        acc_cfg.ice_cfg.enable_ice = enable;
        status = pjsua_acc_modify(acc_id, &acc_cfg);
    }
    pj_pool_release(pool);
    return status;
}

static pj_status_t acc_set_media_stun(pjsua_acc_id acc_id,
                                      pjsua_stun_use use)
{
    pjsua_acc_config acc_cfg;
    pj_pool_t *pool;
    pj_status_t status;

    pool = pjsua_pool_create("accstun", 512, 512);
    if (!pool)
        return PJ_ENOMEM;
    status = pjsua_acc_get_config(acc_id, pool, &acc_cfg);
    if (status == PJ_SUCCESS) {
        acc_cfg.media_stun_use = use;
        status = pjsua_acc_modify(acc_id, &acc_cfg);
    }
    pj_pool_release(pool);
    return status;
}

static pj_status_t stun_wait_reinit(pjsua_call_id call_id)
{
    pjsua_call_setting opt;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag = PJSUA_CALL_REINIT_MEDIA;
    return pjsua_call_reinvite2(call_id, &opt, NULL);
}

static void stun_wait_reset_ctx(void)
{
    pj_bzero(&g_stun_wait, sizeof(g_stun_wait));
    g_stun_wait.caller = g_stun_wait.callee = PJSUA_INVALID_ID;
}

/* A call that ends while its re-INVITE waits for the STUN resolution. With
 * no worker thread the wait polls the endpoint itself, so the BYE from the
 * peer is handled inside the wait and resets the call. The wait must then
 * end without waiting for STUN, and the re-INVITE fail with PJ_ECANCELLED
 * instead of carrying on with call->inv NULL.
 */
static int test_stun_wait_remote_bye(pj_bool_t restart, pj_bool_t ice,
                                     int err_base)
{
    pj_bool_t acc_modified = PJ_FALSE;
    pj_bool_t saved_ignore_failure = pjsua_var.ua_cfg.stun_ignore_failure;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  remote BYE during the STUN wait of a re-INVITE "
               "(%s resolution%s)", restart ? "restarted" : "pending",
               ice ? ", ICE" : ""));

    stun_wait_reset_ctx();
    rc = establish_self_call(&g_stun_wait.caller, &g_stun_wait.callee,
                             err_base);
    if (rc != 0)
        goto on_return;

    /* With a fatal STUN failure the media creation fails on its own after
     * the wait, and the re-INVITE never reaches the reset call.
     */
    pjsua_var.ua_cfg.stun_ignore_failure = PJ_TRUE;

    if (silent_stun_start(&sock) != PJ_SUCCESS) {
        rc = err_base - 10;
        goto on_return;
    }

    if (ice) {
        /* The re-INVITE creates ICE transports, which wait for the STUN
         * resolution in create_ice_media_transport().
         */
        if (acc_set_ice(g_ctx.acc_id, PJ_TRUE) != PJ_SUCCESS) {
            rc = err_base - 18;
            goto on_return;
        }
        acc_modified = PJ_TRUE;
    }

    if (restart) {
        /* Fail it first, so that the media creation restarts the resolution
         * (PJSUA_STUN_RETRY_ON_FAILURE).
         */
        pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
        if (pjsua_var.stun_status == PJ_EPENDING ||
            pjsua_var.stun_status == PJ_SUCCESS)
        {
            rc = err_base - 13;
            goto on_return;
        }
    }

    status = pjsua_schedule_timer2(&stun_wait_hangup_cb, NULL,
                                   TEST_POLL_MSEC);
    if (status != PJ_SUCCESS) {
        rc = err_base - 20;
        goto on_return;
    }

    status = stun_wait_reinit(g_stun_wait.caller);

    if (pjsua_var.calls[g_stun_wait.caller].inv != NULL) {
        PJ_LOG(1, (THIS_FILE, "    the BYE was not handled during the wait"));
        rc = err_base - 14;
        goto on_return;
    }
    if (status != PJ_ECANCELLED) {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE expected PJ_ECANCELLED, got %d",
                   status));
        rc = err_base - 15;
        goto on_return;
    }
    if (pjsua_var.stun_status != PJ_EPENDING) {
        PJ_LOG(1, (THIS_FILE, "    the wait went on until the resolution "
                   "ended (%d)", pjsua_var.stun_status));
        rc = err_base - 23;
        goto on_return;
    }

on_return:
    if (!silent_stun_stop(sock) && rc == 0)
        rc = err_base - 22;
    pjsua_var.ua_cfg.stun_ignore_failure = saved_ignore_failure;
    drain_all_calls();
    if (acc_modified && acc_set_ice(g_ctx.acc_id, PJ_FALSE) != PJ_SUCCESS &&
        rc == 0)
    {
        rc = err_base - 21;
    }
    if (rc == 0 && pjsua_call_get_count() != 0) {
        PJ_LOG(1, (THIS_FILE, "    %u calls left", pjsua_call_get_count()));
        rc = err_base - 16;
    }
    return rc;
}

/* While a re-INVITE waits for STUN with the locks released, another
 * re-INVITE, UPDATE (also without SDP) or hold of the same call must be
 * refused, as when ICE is being added (#1738). Without that they would
 * start a second media init on the same provisional media.
 */
static int test_stun_wait_other_ops(int err_base)
{
    pj_bool_t saved_ignore_failure = pjsua_var.ua_cfg.stun_ignore_failure;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  re-INVITE, UPDATE and hold during the STUN wait "
               "of a re-INVITE"));

    stun_wait_reset_ctx();
    rc = establish_self_call(&g_stun_wait.caller, &g_stun_wait.callee,
                             err_base);
    if (rc != 0)
        goto on_return;

    /* The waiting re-INVITE goes on after the cancelled resolution */
    pjsua_var.ua_cfg.stun_ignore_failure = PJ_TRUE;

    if (silent_stun_start(&sock) != PJ_SUCCESS) {
        rc = err_base - 10;
        goto on_return;
    }

    status = pjsua_schedule_timer2(&stun_wait_ops_cb, NULL, TEST_POLL_MSEC);
    if (status != PJ_SUCCESS) {
        rc = err_base - 11;
        goto on_return;
    }

    status = stun_wait_reinit(g_stun_wait.caller);

    if (!g_stun_wait.ops_done) {
        PJ_LOG(1, (THIS_FILE, "    the operations didn't run during the "
                   "wait"));
        rc = err_base - 12;
        goto on_return;
    }
    if (g_stun_wait.reinvite_status != PJ_EINVALIDOP ||
        g_stun_wait.update_status != PJ_EINVALIDOP ||
        g_stun_wait.update_nosdp_status != PJ_EINVALIDOP ||
        g_stun_wait.hold_status != PJ_EINVALIDOP)
    {
        PJ_LOG(1, (THIS_FILE, "    expected PJ_EINVALIDOP, got re-INVITE %d, "
                   "UPDATE %d, UPDATE without SDP %d, hold %d",
                   g_stun_wait.reinvite_status, g_stun_wait.update_status,
                   g_stun_wait.update_nosdp_status,
                   g_stun_wait.hold_status));
        rc = err_base - 13;
        goto on_return;
    }
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    the waiting re-INVITE failed (%d)",
                   status));
        rc = err_base - 14;
        goto on_return;
    }

on_return:
    if (!silent_stun_stop(sock) && rc == 0)
        rc = err_base - 15;
    pjsua_var.ua_cfg.stun_ignore_failure = saved_ignore_failure;
    drain_all_calls();
    return rc;
}


static pj_bool_t stun_wait_reoffer_waiting;

static pj_bool_t stun_wait_reoffer_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return stun_wait_reoffer_waiting && pjsua_call_get_count() == 0;
}

static void stun_wait_reoffer_bye_cb(void *user_data)
{
    pj_bool_t med_wait;

    PJ_UNUSED_ARG(user_data);

    /* The callee handles the re-offer and waits for STUN meanwhile */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    med_wait = pjsua_var.calls[g_stun_wait.callee].med_wait;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    if (!med_wait) {
        pjsua_schedule_timer2(&stun_wait_reoffer_bye_cb, NULL,
                              TEST_POLL_MSEC);
        return;
    }
    stun_wait_reoffer_waiting = PJ_TRUE;
    pjsua_call_hangup(g_stun_wait.caller, 0, NULL, NULL);
}

/* A remote re-offer handled under its transaction lock: the callee's media
 * init waits for STUN, and the peer's BYE is handled inside that wait. The
 * callee must stop and answer the re-offer, not carry on with a reset call.
 */
static int test_stun_wait_reoffer_bye(int err_base)
{
    pj_bool_t saved_ignore_failure = pjsua_var.ua_cfg.stun_ignore_failure;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pjsua_call_setting opt;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  remote BYE during the STUN wait of a remote "
               "re-offer"));

    stun_wait_reset_ctx();
    stun_wait_reoffer_waiting = PJ_FALSE;
    rc = establish_self_call(&g_stun_wait.caller, &g_stun_wait.callee,
                             err_base);
    if (rc != 0)
        goto on_return;
    pjsua_var.ua_cfg.stun_ignore_failure = PJ_TRUE;

    /* The re-offer adds a line, so the callee creates a transport for it.
     * The caller's own new line is ready before STUN is configured.
     */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 2;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_reinvite2(g_stun_wait.caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        rc = err_base - 10;
        goto on_return;
    }
    if (silent_stun_start(&sock) != PJ_SUCCESS ||
        pjsua_schedule_timer2(&stun_wait_reoffer_bye_cb, NULL,
                              TEST_POLL_MSEC) != PJ_SUCCESS)
    {
        rc = err_base - 11;
        goto on_return;
    }

    wait_until(&stun_wait_reoffer_done, PJSUA_INVALID_ID, TEST_TIMEOUT_MSEC);
    if (!stun_wait_reoffer_waiting) {
        PJ_LOG(1, (THIS_FILE, "    the callee didn't wait for STUN"));
        rc = err_base - 12;
        goto on_return;
    }
    if (pjsua_call_get_count() != 0) {
        PJ_LOG(1, (THIS_FILE, "    %u calls left", pjsua_call_get_count()));
        rc = err_base - 13;
        goto on_return;
    }

on_return:
    if (!silent_stun_stop(sock) && rc == 0)
        rc = err_base - 14;
    pjsua_var.ua_cfg.stun_ignore_failure = saved_ignore_failure;
    drain_all_calls();
    return rc;
}


static pj_bool_t app_cancel_seen;

static void app_cancel_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);
    app_cancel_seen = (pjsua_var.stun_status == PJ_EPENDING);
    pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
}

/* The app cancels the STUN resolution while a re-INVITE waits for it. The
 * re-INVITE fails with PJ_ECANCELLED, but the call is still up, so its
 * settings must be restored as for any failed re-INVITE.
 */
static int test_stun_wait_app_cancel(int err_base)
{
    pj_bool_t saved_ignore_failure = pjsua_var.ua_cfg.stun_ignore_failure;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pjsua_call_setting opt;
    unsigned aud_cnt;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  STUN resolution cancelled by the app during "
               "the wait of a re-INVITE"));

    stun_wait_reset_ctx();
    app_cancel_seen = PJ_FALSE;
    rc = establish_self_call(&g_stun_wait.caller, &g_stun_wait.callee,
                             err_base);
    if (rc != 0)
        goto on_return;

    /* The cancelled resolution then fails the media init */
    pjsua_var.ua_cfg.stun_ignore_failure = PJ_FALSE;
    if (silent_stun_start(&sock) != PJ_SUCCESS ||
        pjsua_schedule_timer2(&app_cancel_cb, NULL,
                              TEST_POLL_MSEC) != PJ_SUCCESS)
    {
        rc = err_base - 10;
        goto on_return;
    }

    aud_cnt = pjsua_var.calls[g_stun_wait.caller].opt.aud_cnt;
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = aud_cnt + 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag = PJSUA_CALL_REINIT_MEDIA;
    status = pjsua_call_reinvite2(g_stun_wait.caller, &opt, NULL);

    if (!app_cancel_seen) {
        PJ_LOG(1, (THIS_FILE, "    the re-INVITE didn't wait for STUN"));
        rc = err_base - 11;
        goto on_return;
    }
    if (status != PJ_ECANCELLED) {
        PJ_LOG(1, (THIS_FILE, "    expected PJ_ECANCELLED, got %d", status));
        rc = err_base - 12;
        goto on_return;
    }
    if (!call_is_confirmed(g_stun_wait.caller)) {
        PJ_LOG(1, (THIS_FILE, "    the call didn't stay up"));
        rc = err_base - 13;
        goto on_return;
    }
    if (pjsua_var.calls[g_stun_wait.caller].opt.aud_cnt != aud_cnt) {
        PJ_LOG(1, (THIS_FILE, "    the call settings weren't restored "
                   "(aud_cnt %u, was %u)",
                   pjsua_var.calls[g_stun_wait.caller].opt.aud_cnt, aud_cnt));
        rc = err_base - 14;
        goto on_return;
    }

on_return:
    if (!silent_stun_stop(sock) && rc == 0)
        rc = err_base - 15;
    pjsua_var.ua_cfg.stun_ignore_failure = saved_ignore_failure;
    drain_all_calls();
    return rc;
}

/* A re-INVITE that reinitializes the media, without an SDP, while the
 * call's hold re-INVITE is still unanswered: it is refused before the media
 * is touched. Its answer could otherwise arrive while the sync ICE wait has
 * released the dialog and update the media being reinitialized.
 */
static int test_reinvite_while_offer_pending(int err_base)
{
    pjsua_call *call;
    pjmedia_transport *tp;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  media reinit refused while an offer is "
               "pending"));

    stun_wait_reset_ctx();
    rc = establish_self_call(&g_stun_wait.caller, &g_stun_wait.callee,
                             err_base);
    if (rc != 0)
        goto on_return;

    call = &pjsua_var.calls[g_stun_wait.caller];
    tp = call->media[0].tp;
    status = pjsua_call_set_hold(g_stun_wait.caller, NULL);
    if (status != PJ_SUCCESS ||
        pjmedia_sdp_neg_get_state(call->inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        PJ_LOG(1, (THIS_FILE, "    hold: status %d", status));
        rc = err_base - 10;
        goto on_return;
    }

    status = pjsua_call_reinvite(g_stun_wait.caller,
                                 PJSUA_CALL_REINIT_MEDIA, NULL);
    if (status != PJ_EINVALIDOP) {
        PJ_LOG(1, (THIS_FILE, "    expected PJ_EINVALIDOP, got %d", status));
        rc = err_base - 11;
        goto on_return;
    }
    if (call->media[0].tp != tp) {
        PJ_LOG(1, (THIS_FILE, "    the media was reinitialized"));
        rc = err_base - 12;
        goto on_return;
    }

    /* Nor an UPDATE without an SDP that adds a line */
    {
        pjsua_call_setting opt;

        opt = call->opt;
        opt.aud_cnt = call->opt.aud_cnt + 1;
        opt.flag = PJSUA_CALL_NO_SDP_OFFER;
        status = pjsua_call_update2(g_stun_wait.caller, &opt, NULL);
        if (status != PJ_EINVALIDOP || call->med_prov_cnt != call->med_cnt) {
            PJ_LOG(1, (THIS_FILE, "    UPDATE without SDP: status %d, "
                       "media %u/%u", status, call->med_prov_cnt,
                       call->med_cnt));
            rc = err_base - 14;
            goto on_return;
        }
    }
    if (!wait_until(&call_is_confirmed, g_stun_wait.caller,
                    TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 13;
        goto on_return;
    }

on_return:
    drain_all_calls();
    return rc;
}

static struct {
    int         phase;
    pj_bool_t   seen;
    pj_bool_t   pjsua_locked;
} g_incoming_wait;

/* Phase 0: the caller's make call waits; fail the resolution so it goes
 * on. Phase 1: the callee's media init (incoming, not answered) restarts
 * and waits for it: note whether it kept the locks, then end the wait.
 */
static void incoming_wait_cb(void *user_data)
{
    unsigned i;

    PJ_UNUSED_ARG(user_data);

    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        pjsua_call *call = &pjsua_var.calls[i];
        unsigned med_init_cnt;
        pj_bool_t med_wait;

        pj_mutex_lock(pjsua_var.call_owner_mutex);
        med_init_cnt = call->med_init_cnt;
        med_wait = call->med_wait;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);

        if (med_init_cnt == 0)
            continue;
        if (g_incoming_wait.phase == 0 && call->inv == NULL && med_wait) {
            pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
            g_incoming_wait.phase = 1;
            break;
        }
        if (g_incoming_wait.phase == 1 && call->inv &&
            call->inv->role == PJSIP_ROLE_UAS &&
            pjsua_var.stun_status == PJ_EPENDING)
        {
            g_incoming_wait.seen = PJ_TRUE;
            g_incoming_wait.pjsua_locked = PJSUA_LOCK_IS_LOCKED();
            pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
            g_incoming_wait.phase = 2;
            return;
        }
    }
    if (g_incoming_wait.phase < 2)
        pjsua_schedule_timer2(&incoming_wait_cb, NULL, TEST_POLL_MSEC / 5);
}

/* An incoming call that isn't answered yet keeps its locks while its media
 * init waits for STUN, as agreed; make call releases them.
 */
static int test_stun_wait_incoming_keeps_locks(int err_base)
{
    pj_bool_t saved_ignore_failure = pjsua_var.ua_cfg.stun_ignore_failure;
    pj_sock_t sock = PJ_INVALID_SOCKET;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  incoming call keeps its locks during the STUN "
               "wait"));

    pj_bzero(&g_incoming_wait, sizeof(g_incoming_wait));
    pjsua_var.ua_cfg.stun_ignore_failure = PJ_TRUE;
    if (silent_stun_start(&sock) != PJ_SUCCESS ||
        pjsua_schedule_timer2(&incoming_wait_cb, NULL,
                              TEST_POLL_MSEC / 5) != PJ_SUCCESS)
    {
        rc = err_base;
        goto on_return;
    }

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                                  &caller);
    if (status != PJ_SUCCESS) {
        rc = err_base - 1;
        goto on_return;
    }
    if (!wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 2;
        goto on_return;
    }
    if (!g_incoming_wait.seen) {
        PJ_LOG(1, (THIS_FILE, "    the incoming call didn't wait for STUN"));
        rc = err_base - 3;
        goto on_return;
    }
    if (!g_incoming_wait.pjsua_locked) {
        PJ_LOG(1, (THIS_FILE, "    the incoming call released its locks"));
        rc = err_base - 4;
        goto on_return;
    }

on_return:
    g_incoming_wait.phase = 2;
    if (!silent_stun_stop(sock) && rc == 0)
        rc = err_base - 5;
    pjsua_var.ua_cfg.stun_ignore_failure = saved_ignore_failure;
    drain_all_calls();
    return rc;
}

#if PJSUA_HAS_VIDEO
/* Wraps pjsua's media event callback to signal that it has started. */
static pj_status_t on_test_media_event(pjmedia_event *event, void *user_data)
{
    pj_atomic_set(g_ctx.keyframe_cb_entered, 1);
    return call_media_on_event(event, user_data);
}

static pj_bool_t keyframe_info_done(pjsua_call_id call_id)
{
    PJ_UNUSED_ARG(call_id);
    return g_ctx.keyframe_info_code != 0;
}

/* Scenario 12: post a keyframe-missing event of a call's video stream while
 * holding PJSUA_LOCK and, once the event callback has started, time
 * unsubscribing it, which waits for the callback to return. The keyframe
 * request must still be sent via SIP INFO.
 */
static int test_keyframe_req_while_locked(int err_base)
{
    pjsua_acc_config acc_cfg;
    pjsua_call_setting opt;
    pj_str_t uri = pj_str(g_ctx.self_uri);
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjmedia_vid_dev_index rend_id, saved_rend_id = 0;
    pjsua_call_media *call_med = NULL;
    pjmedia_vid_stream *strm = NULL;
    pjmedia_event event;
    pj_timestamp t0, t1;
    pj_bool_t acc_modified = PJ_FALSE;
    pj_bool_t entered;
    pj_pool_t *pool;
    unsigned i, elapsed;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  video keyframe request while PJSUA_LOCK is held"));

    if (pjmedia_vid_dev_lookup("Null", "Null renderer", &rend_id) !=
        PJ_SUCCESS)
    {
        PJ_LOG(3, (THIS_FILE, "    skipped: no null renderer"));
        return 0;
    }

    pool = pjsua_pool_create("keyframe-req", 1024, 1024);
    if (!pool)
        return err_base - 1;
    if (pj_atomic_create(pool, 0, &g_ctx.keyframe_cb_entered) != PJ_SUCCESS) {
        pj_pool_release(pool);
        return err_base - 1;
    }

    /* Render the received video on the null renderer. */
    if (pjsua_acc_get_config(g_ctx.acc_id, pool, &acc_cfg) != PJ_SUCCESS) {
        rc = err_base - 2;
        goto on_return;
    }
    saved_rend_id = acc_cfg.vid_rend_dev;
    acc_cfg.vid_rend_dev = rend_id;
    if (pjsua_acc_modify(g_ctx.acc_id, &acc_cfg) != PJ_SUCCESS) {
        rc = err_base - 3;
        goto on_return;
    }
    acc_modified = PJ_TRUE;

    g_ctx.keyframe_armed = PJ_TRUE;
    g_ctx.keyframe_info_code = 0;
    pjsua_call_setting_default(&opt);
    opt.vid_cnt = 1;
    if (pjsua_call_make_call(g_ctx.acc_id, &uri, &opt, NULL, NULL,
                             &caller) != PJ_SUCCESS ||
        !wait_until(&call_is_confirmed, caller, TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 4;
        goto on_return;
    }

    for (i = 0; i < pjsua_var.calls[caller].med_cnt; ++i) {
        call_med = &pjsua_var.calls[caller].media[i];
        if (call_med->type == PJMEDIA_TYPE_VIDEO && call_med->strm.v.stream) {
            strm = call_med->strm.v.stream;
            /* Make sure the request is not rate-limited. */
            pj_bzero(&call_med->last_req_keyframe,
                     sizeof(call_med->last_req_keyframe));
            break;
        }
    }
    if (!strm) {
        PJ_LOG(3, (THIS_FILE, "    skipped: no video stream"));
        goto on_return;
    }

    /* Run pjsua's callback for the stream's events via the wrapper. */
    pjmedia_event_unsubscribe(NULL, &call_media_on_event, call_med, strm);
    if (pjmedia_event_subscribe(NULL, &on_test_media_event, call_med,
                                strm) != PJ_SUCCESS)
    {
        pjmedia_event_subscribe(NULL, &call_media_on_event, call_med, strm);
        rc = err_base - 5;
        goto on_return;
    }

    PJSUA_LOCK();
    pjmedia_event_init(&event, PJMEDIA_EVENT_KEYFRAME_MISSING, NULL, strm);
    pjmedia_event_publish(NULL, strm, &event,
                          PJMEDIA_EVENT_PUBLISH_POST_EVENT);
    for (i = 0; i < TEST_TIMEOUT_MSEC / 10 &&
                !pj_atomic_get(g_ctx.keyframe_cb_entered); ++i)
    {
        pj_thread_sleep(10);
    }
    entered = pj_atomic_get(g_ctx.keyframe_cb_entered) != 0;
    pj_get_timestamp(&t0);
    pjmedia_event_unsubscribe(NULL, &on_test_media_event, call_med, strm);
    pj_get_timestamp(&t1);
    PJSUA_UNLOCK();
    pjmedia_event_subscribe(NULL, &call_media_on_event, call_med, strm);

    if (!entered) {
        PJ_LOG(1, (THIS_FILE, "    the event callback did not run"));
        rc = err_base - 6;
        goto on_return;
    }

    elapsed = pj_elapsed_msec(&t0, &t1);
    if (elapsed >= PJSUA_ACQUIRE_CALL_TIMEOUT / 2) {
        PJ_LOG(1, (THIS_FILE, "    unsubscribing waited %u ms for the event "
                   "callback", elapsed));
        rc = err_base - 7;
        goto on_return;
    }

    if (!wait_until(&keyframe_info_done, caller, TEST_TIMEOUT_MSEC) ||
        g_ctx.keyframe_info_code != PJSIP_SC_OK)
    {
        PJ_LOG(1, (THIS_FILE, "    keyframe request INFO got %d",
                   g_ctx.keyframe_info_code));
        rc = err_base - 8;
    }

on_return:
    drain_all_calls();
    g_ctx.keyframe_armed = PJ_FALSE;
    if (acc_modified) {
        acc_cfg.vid_rend_dev = saved_rend_id;
        pjsua_acc_modify(g_ctx.acc_id, &acc_cfg);
    }
    pj_atomic_destroy(g_ctx.keyframe_cb_entered);
    g_ctx.keyframe_cb_entered = NULL;
    pj_pool_release(pool);
    return rc;
}
#endif

/* The response to an incoming INFO whose send fails at once must be
 * released: for an INFO pjsua doesn't handle (400) and for a DTMF one (200).
 */
static int test_info_response_send_failure(int err_base)
{
    pjsip_endpoint *endpt = pjsua_get_pjsip_endpt();
    pj_bool_t ext_set = PJ_FALSE;
    void (*saved_dtmf_event)(pjsua_call_id, const pjsua_dtmf_event *);
    pjsua_call_id caller = PJSUA_INVALID_ID, callee = PJSUA_INVALID_ID;
    pjsua_call_send_dtmf_param dp;
    unsigned round;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  response to an INFO that can't be sent"));

    /* Setting an external resolver would destroy it */
    if (pjsip_endpt_get_resolver(endpt)) {
        PJ_LOG(3, (THIS_FILE, "    skipped: a DNS resolver is set"));
        return 0;
    }
    saved_dtmf_event = pjsua_var.ua_cfg.cb.on_dtmf_event;

    rc = establish_self_call(&caller, &callee, err_base - 20);
    if (rc != 0)
        goto on_return;

    if (pjsip_endpt_set_ext_resolver(endpt, &info_fail_resolver) !=
        PJ_SUCCESS)
    {
        rc = err_base - 2;
        goto on_return;
    }
    ext_set = PJ_TRUE;

    for (round = 0; round < 2; ++round) {
        /* Round 0: no DTMF callback, 400. Round 1: DTMF handled, 200. */
        pjsua_var.ua_cfg.cb.on_dtmf_event = round ?
                                            &info_fail_on_dtmf_event : NULL;
        pj_bzero(&g_info_fail, sizeof(g_info_fail));
        g_info_fail.armed = PJ_TRUE;

        pjsua_call_send_dtmf_param_default(&dp);
        dp.method = PJSUA_DTMF_METHOD_SIP_INFO;
        dp.digits = pj_str("1");
        if (pjsua_call_send_dtmf(caller, &dp) != PJ_SUCCESS) {
            rc = err_base - 3 - (int)round * 5;
            goto on_return;
        }

        if (!wait_until(&info_fail_res_seen, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            PJ_LOG(1, (THIS_FILE, "    round %u: the response send did not "
                       "fail", round));
            rc = err_base - 4 - (int)round * 5;
            goto on_return;
        }

        /* Only our reference may be left */
        if (!wait_until(&info_fail_res_released, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            PJ_LOG(1, (THIS_FILE, "    round %u: the response was not "
                       "released (ref count %ld)", round,
                       (long)pj_atomic_get(g_info_fail.res->ref_cnt)));
            rc = err_base - 5 - (int)round * 5;
            goto on_return;
        }
        pjsip_tx_data_dec_ref(g_info_fail.res);
        g_info_fail.res = NULL;

        if (!wait_until(&info_fail_uac_done, PJSUA_INVALID_ID,
                        TEST_TIMEOUT_MSEC))
        {
            rc = err_base - 6 - (int)round * 5;
            goto on_return;
        }
    }

on_return:
    g_info_fail.armed = PJ_FALSE;
    if (g_info_fail.res) {
        pjsip_tx_data_dec_ref(g_info_fail.res);
        g_info_fail.res = NULL;
    }
    pjsua_var.ua_cfg.cb.on_dtmf_event = saved_dtmf_event;
    if (ext_set)
        pjsip_endpt_set_ext_resolver(endpt, NULL);
    drain_all_calls();
    return rc;
}

int pjsua_call_test(void)
{
    extern pjsip_endpoint *endpt;       /* test framework endpoint */
    extern pj_caching_pool  caching_pool;
    msg_size_saved          lib_settings;
    pjsua_config            ua_cfg;
    pjsua_logging_config    log_cfg;
    pjsua_media_config      media_cfg;
    pjsua_transport_config  tp_cfg;
    pjsua_transport_id      tp_id;
    pj_uint16_t             port;
    pj_status_t             status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "pjsua call media-count bounds test"));
    pj_bzero(&lib_settings, sizeof(lib_settings));

    /* pjsua creates its own endpoint and registers the (singleton) tsx layer
     * module; destroy the framework endpoint first to avoid the duplicate
     * registration assert, and recreate it afterwards. Same pattern as
     * pjsua_auth_test.c.
     */
    pjsip_endpt_destroy(endpt);
    endpt = NULL;

    status = pjsua_create();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_create failed (%d)", status));
        rc = -2001;
        goto on_restore;
    }

    pjsua_config_default(&ua_cfg);
    ua_cfg.cb.on_incoming_call = &on_incoming_call;
    ua_cfg.cb.on_rejected_incoming_call = &on_rejected_incoming_call;
#if PJSUA_HAS_SIPREC
    ua_cfg.cb.on_call_siprec_metadata_update =
        &on_call_siprec_metadata_update;
#endif
    ua_cfg.cb.on_call_sdp_created = &on_call_sdp_created;
    ua_cfg.cb.on_call_rx_offer = &on_call_rx_offer;
    /* Registering on_call_rx_reinvite is what makes PJSUA wire up the invite
     * session's on_rx_reinvite hook, which the direction-narrowing test needs
     * in order to answer a re-INVITE itself. The callback stays inert unless
     * that test arms it, and leaving async at PJ_FALSE keeps on_call_rx_offer
     * in the loop for the other sub-tests. */
    ua_cfg.cb.on_call_rx_reinvite = &on_call_rx_reinvite;
    ua_cfg.cb.on_call_transfer_request2 = &on_call_transfer_request2;
    ua_cfg.cb.on_stream_created2 = &on_stream_created2;
    ua_cfg.cb.on_stream_destroyed = &on_stream_destroyed;
    ua_cfg.cb.on_call_media_state = &on_call_media_state;
    ua_cfg.cb.on_call_tsx_state = &on_call_tsx_state;
    ua_cfg.cb.on_call_state = &on_call_state;
    /* Single-threaded: event pumping happens on this thread, so callbacks
     * run here too and no locking races arise in the test itself. */
    ua_cfg.thread_cnt = 0;

    /* Make sure PRACK and session timer are off and don't bother with SRTP */
    ua_cfg.require_100rel   = PJSUA_100REL_NOT_USED;
    ua_cfg.use_timer        = PJSUA_SIP_TIMER_INACTIVE;
    ua_cfg.use_srtp         = PJMEDIA_SRTP_DISABLED;

    pjsua_logging_config_default(&log_cfg);
    log_cfg.level         = 3;
    log_cfg.console_level = 3;

    pjsua_media_config_default(&media_cfg);
    media_cfg.no_vad        = PJ_TRUE;
    media_cfg.enable_ice    = PJ_FALSE;

    status = pjsua_init(&ua_cfg, &log_cfg, &media_cfg);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_init failed (%d)", status));
        pjsua_destroy();
        rc = -2002;
        goto on_restore;
    }

    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                         &mod_early_final);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  register_module failed (%d)", status));
        pjsua_destroy();
        rc = -2008;
        goto on_restore;
    }

    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                         &mod_info_fail);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  register_module failed (%d)", status));
        pjsua_destroy();
        rc = -2009;
        goto on_restore;
    }

    pjsua_transport_config_default(&tp_cfg);
    tp_cfg.port = 0;    /* ephemeral */
    status = pjsua_transport_create(PJSIP_TRANSPORT_UDP, &tp_cfg, &tp_id);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  transport_create failed (%d)", status));
        pjsua_destroy();
        rc = -2003;
        goto on_restore;
    }

    status = pjsua_start();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_start failed (%d)", status));
        pjsua_destroy();
        rc = -2004;
        goto on_restore;
    }

    /* Use a null (dummy) sound device so calls with audio can be set up on
     * hosts/CI without real audio hardware.
     */
    status = pjsua_set_null_snd_dev();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  set_null_snd_dev failed (%d)", status));
        pjsua_destroy();
        rc = -2005;
        goto on_restore;
    }

    /* Local account bound to the UDP transport, and a self URI to dial. */
    status = pjsua_acc_add_local(tp_id, PJ_TRUE, &g_ctx.acc_id);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  acc_add_local failed (%d)", status));
        pjsua_destroy();
        rc = -2006;
        goto on_restore;
    }

    {
        pjsua_transport_info ti;
        status = pjsua_transport_get_info(tp_id, &ti);
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  transport_get_info failed (%d)", status));
            pjsua_destroy();
            rc = -2007;
            goto on_restore;
        }
        port = pj_sockaddr_get_port(&ti.local_addr);
    }
    pj_ansi_snprintf(g_ctx.self_uri, sizeof(g_ctx.self_uri),
                     "sip:%s@127.0.0.1:%u", TEST_USER, (unsigned)port);

    /* Adjust library settings to bring down the payload size before
     * running the sub-tests.
     */
    minimize_msg_size(&lib_settings);

    /* ---- Run sub-tests ---- */
    rc = test_idle_sound_close();
    if (rc != 0) goto on_return;

    rc = test_idle_sound_connect();
    if (rc != 0) goto on_return;

    rc = test_idle_sound_call_setup();
    if (rc != 0) goto on_return;

    rc = test_initial_local_offer_validation();
    if (rc != 0) goto on_return;

    rc = test_make_call_bounds();
    if (rc != 0) goto on_return;

    rc = test_reinvite_reinit_bounds();
    if (rc != 0) goto on_return;

    rc = test_app_managed_mode_immutability();
    if (rc != 0) goto on_return;

    rc = test_initial_app_managed_answer();
    if (rc != 0) goto on_return;

    rc = test_app_managed_offerless_invite();
    if (rc != 0) goto on_return;

    rc = test_early_update_offer_before_media();
    if (rc != 0) goto on_return;

    rc = test_rejected_call_long_uri();
    if (rc != 0) goto on_return;

    rc = test_outgoing_app_managed_reoffer_rejection();
    if (rc != 0) goto on_return;

    rc = test_outgoing_app_managed_overlapping_offer();
    if (rc != 0) goto on_return;

    rc = test_outgoing_app_managed_overlapping_reinvite();
    if (rc != 0) goto on_return;

    rc = test_incoming_app_managed_replaces_rejected();
    if (rc != 0) goto on_return;

    rc = test_offerless_reinvite_applies_opt();
    if (rc != 0) goto on_return;

    rc = test_reinit_bounds_untyped_mline();
    if (rc != 0) goto on_return;

#if PJSUA_HAS_SIPREC
    /* SIPREC metadata validation tests. Only run when SIPREC is enabled
     * at build time (PJSUA_HAS_SIPREC=1). Tests verify siprec_require_metadata
     * parameter behavior for interoperability (PJ_FALSE) vs strict (PJ_TRUE) modes.
     */
    rc = test_siprec_non_multipart_accepted();
    if (rc != 0) goto on_return;

    rc = test_siprec_no_metadata_rejected();
    if (rc != 0) goto on_return;

    rc = test_siprec_initial_metadata_notified();
    if (rc != 0) goto on_return;

    /* SIPREC mid-dialog UPDATE tests. These tests verify RFC 7866 §7.1
     * metadata-only UPDATE handling and datamode element parsing.
     */
    rc = test_siprec_metadata_only_update_multipart();
    if (rc != 0) goto on_return;

    rc = test_siprec_metadata_only_update_singlepart();
    if (rc != 0) goto on_return;

    rc = test_siprec_datamode_partial_element();
    if (rc != 0) goto on_return;

    /* Unknown content-type bodies must still be rejected even when SIPREC
     * is enabled, and metadata-only re-INVITEs must be accepted (RFC 7866
     * §7.1).
     */
    rc = test_siprec_unknown_body_rejected();
    if (rc != 0) goto on_return;

    rc = test_siprec_metadata_only_reinvite_multipart();
    if (rc != 0) goto on_return;
#endif

    rc = test_rfc2543_hold_without_conn();
    if (rc != 0) goto on_return;

    rc = test_rtcp_mux_no_spurious_restart();
    if (rc != 0) goto on_return;

    rc = test_ice_rtcp_mux_offerless_reinvite();
    if (rc != 0) goto on_return;

#if defined(PJMEDIA_HAS_SRTP) && (PJMEDIA_HAS_SRTP != 0) && \
    defined(PJMEDIA_SRTP_HAS_DTLS) && (PJMEDIA_SRTP_HAS_DTLS != 0) && \
    (PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_OPENSSL)
    rc = test_dtls_fprint_mismatch_media_error(PJ_FALSE, -19200);
    if (rc != 0) goto on_return;

    rc = test_dtls_fprint_mismatch_media_error(PJ_TRUE, -19300);
    if (rc != 0) goto on_return;
#endif

    rc = test_dir_narrowing_restarts_stream();
    if (rc != 0) goto on_return;

    rc = test_app_managed_media();
    if (rc != 0) goto on_return;

    rc = test_async_reoffer_no_active_media();
    if (rc != 0) goto on_return;

    rc = test_answer_with_pending_local_offer();
    if (rc != 0) goto on_return;

    rc = test_final_answer_in_early_callback();
    if (rc != 0) goto on_return;

    rc = test_stun_wait_remote_bye(PJ_FALSE, PJ_FALSE, -9000);
    if (rc != 0) goto on_return;

    rc = test_stun_wait_remote_bye(PJ_TRUE, PJ_FALSE, -9100);
    if (rc != 0) goto on_return;

    rc = test_stun_wait_remote_bye(PJ_FALSE, PJ_TRUE, -9200);
    if (rc != 0) goto on_return;

    rc = test_stun_wait_other_ops(-9300);
    if (rc != 0) goto on_return;

    rc = test_stun_wait_reoffer_bye(-9400);
    if (rc != 0) goto on_return;

    rc = test_stun_wait_incoming_keeps_locks(-9500);
    if (rc != 0) goto on_return;

    rc = test_stun_wait_app_cancel(-9550);
    if (rc != 0) goto on_return;

    rc = test_reinvite_while_offer_pending(-9580);
    if (rc != 0) goto on_return;

#if PJSUA_HAS_VIDEO
    rc = test_keyframe_req_while_locked(-8000);
    if (rc != 0) goto on_return;
#endif

    rc = test_info_response_send_failure(-19400);
    if (rc != 0) goto on_return;


on_return:
    drain_all_calls();
    restore_msg_size(&lib_settings);
    pjsua_destroy2(PJSUA_DESTROY_NO_RX_MSG);

on_restore:
    /* Recreate the framework endpoint + tsx layer for subsequent tests. */
    status = pjsip_endpt_create(&caching_pool.factory, "endpt", &endpt);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "Error recreating endpoint"));
        return -1000;
    }
    status = pjsip_tsx_layer_init_module(endpt);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "Error re-initializing tsx layer"));
    }

    return rc;
}

/* Test that offerless re-INVITE does not invoke the callback when
 * notify_offerless_reinvite is off.
 */
static int test_offerless_reinvite_callback_off(void)
{
    pjsua_call_id caller = PJSUA_INVALID_ID;
    pjsua_call_id callee = PJSUA_INVALID_ID;
    pjsua_call_setting opt;
    const pjmedia_sdp_session *remote;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE,
               "  offerless re-INVITE with notify_offerless_reinvite=OFF: "
               "callback should NOT be invoked"));

    rc = establish_self_call(&caller, &callee, -2060);
    if (rc != 0)
        goto on_return;

    g_ctx.late_offer_reinvite_armed = PJ_TRUE;
    g_ctx.late_offer_reinvite_callee = callee;
    g_ctx.late_offer_reinvite_seen = PJ_FALSE;
    g_ctx.late_offer_async_answer = PJ_FALSE;

    /* Send offerless re-INVITE */
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    opt.flag |= PJSUA_CALL_NO_SDP_OFFER;
    status = pjsua_call_reinvite2(caller, &opt, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    reinvite2 failed: %d", status));
        rc = -2061;
        goto on_return;
    }

    /* Wait for re-INVITE to complete */
    if (!wait_until(&reinvite_tsx_done, caller, TEST_TIMEOUT_MSEC) ||
        !wait_until(&reinvite_tsx_done, callee, TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE transaction timeout"));
        rc = -2062;
        goto on_return;
    }

    /* With notify_offerless_reinvite=OFF, callback should NOT fire */
    if (g_ctx.late_offer_reinvite_seen) {
        PJ_LOG(1, (THIS_FILE, "    ERROR: callback was invoked with "
                   "notify_offerless_reinvite=OFF (should be disabled)"));
        rc = -2063;
        goto on_return;
    }

    /* Verify both calls are still confirmed */
    if (!call_is_confirmed(caller) || !call_is_confirmed(callee)) {
        PJ_LOG(1, (THIS_FILE, "    calls not confirmed after re-INVITE"));
        rc = -2064;
        goto on_return;
    }

    /* Verify SDP negotiation is complete */
    if (pjmedia_sdp_neg_get_state(pjsua_var.calls[caller].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE ||
        pjmedia_sdp_neg_get_state(pjsua_var.calls[callee].inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_DONE)
    {
        PJ_LOG(1, (THIS_FILE, "    SDP negotiation not done"));
        rc = -2065;
        goto on_return;
    }

    status = pjmedia_sdp_neg_get_active_remote(
                                    pjsua_var.calls[caller].inv->neg, &remote);
    if (status != PJ_SUCCESS || !remote->media_count) {
        PJ_LOG(1, (THIS_FILE,
                   "    200 response offer missing from remote SDP"));
        rc = -2066;
        goto on_return;
    }

on_return:
    g_ctx.late_offer_reinvite_armed = PJ_FALSE;
    g_ctx.late_offer_reinvite_callee = PJSUA_INVALID_ID;
    drain_all_calls();
    return rc;
}

int pjsua_late_sdp_offer_test(void)
{
    extern pjsip_endpoint *endpt;
    extern pj_caching_pool caching_pool;
    msg_size_saved lib_settings;
    pjsua_config ua_cfg;
    pjsua_logging_config log_cfg;
    pjsua_media_config media_cfg;
    pjsua_transport_config tp_cfg;
    pjsua_transport_id tp_id;
    pj_uint16_t port;
    pj_status_t status;
    pj_bool_t settings_saved = PJ_FALSE;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "pjsua late SDP offer tests"));
    pj_bzero(&lib_settings, sizeof(lib_settings));

    /* PJSUA registers the on_send_ack hook globally, so isolate this test in
     * its own instance instead of changing ACK handling in other call tests.
     */
    pjsip_endpt_destroy(endpt);
    endpt = NULL;

    status = pjsua_create();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_create failed (%d)", status));
        rc = -1950;
        goto on_restore;
    }

    pjsua_config_default(&ua_cfg);
    ua_cfg.cb.on_incoming_call = &on_incoming_call;
    ua_cfg.cb.on_call_send_ack = &on_call_send_ack;
    ua_cfg.cb.on_call_rx_reinvite = &on_call_rx_reinvite;
    ua_cfg.notify_offerless_reinvite = PJ_TRUE;
    ua_cfg.cb.on_stream_created2 = &on_stream_created2;
    ua_cfg.cb.on_stream_destroyed = &on_stream_destroyed;
    ua_cfg.cb.on_call_media_state = &on_call_media_state;
    ua_cfg.thread_cnt = 0;
    ua_cfg.require_100rel = PJSUA_100REL_NOT_USED;
    ua_cfg.use_timer = PJSUA_SIP_TIMER_INACTIVE;
    ua_cfg.use_srtp = PJMEDIA_SRTP_DISABLED;

    pjsua_logging_config_default(&log_cfg);
    log_cfg.level = 3;
    log_cfg.console_level = 3;

    pjsua_media_config_default(&media_cfg);
    media_cfg.no_vad = PJ_TRUE;
    media_cfg.enable_ice = PJ_FALSE;

    status = pjsua_init(&ua_cfg, &log_cfg, &media_cfg);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_init failed (%d)", status));
        pjsua_destroy();
        rc = -1951;
        goto on_restore;
    }

    pjsua_transport_config_default(&tp_cfg);
    tp_cfg.port = 0;
    status = pjsua_transport_create(PJSIP_TRANSPORT_UDP, &tp_cfg, &tp_id);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  transport_create failed (%d)", status));
        pjsua_destroy();
        rc = -1952;
        goto on_restore;
    }

    status = pjsua_start();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_start failed (%d)", status));
        pjsua_destroy();
        rc = -1953;
        goto on_restore;
    }

    status = pjsua_set_null_snd_dev();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  set_null_snd_dev failed (%d)", status));
        pjsua_destroy();
        rc = -1954;
        goto on_restore;
    }

    status = pjsua_acc_add_local(tp_id, PJ_TRUE, &g_ctx.acc_id);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  acc_add_local failed (%d)", status));
        pjsua_destroy();
        rc = -1955;
        goto on_restore;
    }

    {
        pjsua_transport_info ti;
        status = pjsua_transport_get_info(tp_id, &ti);
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  transport_get_info failed (%d)", status));
            pjsua_destroy();
            rc = -1956;
            goto on_restore;
        }
        port = pj_sockaddr_get_port(&ti.local_addr);
    }
    pj_ansi_snprintf(g_ctx.self_uri, sizeof(g_ctx.self_uri),
                     "sip:%s@127.0.0.1:%u", TEST_USER, (unsigned)port);

    minimize_msg_size(&lib_settings);
    settings_saved = PJ_TRUE;
    g_ctx.late_offer_armed = PJ_FALSE;
    g_ctx.med_state_target = 1;

    rc = test_initial_late_sdp_offer(PJ_FALSE, PJ_FALSE, PJ_FALSE);
    if (rc == 0)
        rc = test_initial_late_sdp_offer(PJ_TRUE, PJ_FALSE, PJ_FALSE);
    if (rc == 0)
        rc = test_initial_late_sdp_offer(PJ_FALSE, PJ_TRUE, PJ_FALSE);
    if (rc == 0)
        rc = test_initial_late_sdp_offer(PJ_TRUE, PJ_TRUE, PJ_FALSE);
    if (rc == 0)
        rc = test_initial_late_sdp_offer(PJ_TRUE, PJ_FALSE, PJ_TRUE);
    if (rc == 0)
        rc = test_late_sdp_reinvite(PJ_FALSE, PJ_FALSE, PJ_FALSE);
    if (rc == 0)
        rc = test_late_sdp_reinvite(PJ_TRUE, PJ_FALSE, PJ_FALSE);
    if (rc == 0)
        rc = test_late_sdp_reinvite(PJ_FALSE, PJ_TRUE, PJ_FALSE);
    if (rc == 0)
        rc = test_late_sdp_reinvite(PJ_TRUE, PJ_TRUE, PJ_FALSE);
    if (rc == 0)
        rc = test_late_sdp_reinvite(PJ_TRUE, PJ_FALSE, PJ_TRUE);
    if (rc == 0)
        rc = test_late_sdp_reinvite(PJ_TRUE, PJ_TRUE, PJ_TRUE);
    if (rc == 0)
        rc = test_sdp_error_response();

    drain_all_calls();
    if (settings_saved)
        restore_msg_size(&lib_settings);
    pjsua_destroy2(PJSUA_DESTROY_NO_RX_MSG);

    /* Test with notify_offerless_reinvite disabled (default/PJ_FALSE).
     * Verifies that callback is NOT invoked when option is OFF.
     */
    if (rc == 0) {
        status = pjsua_create();
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  pjsua_create failed (%d)", status));
            rc = -2067;
            goto on_restore;
        }

        pjsua_config_default(&ua_cfg);
        ua_cfg.cb.on_incoming_call = &on_incoming_call;
        ua_cfg.cb.on_call_rx_reinvite = &on_call_rx_reinvite;
        ua_cfg.notify_offerless_reinvite = PJ_FALSE;  /* Default: OFF */
        ua_cfg.cb.on_stream_created2 = &on_stream_created2;
        ua_cfg.cb.on_stream_destroyed = &on_stream_destroyed;
        ua_cfg.cb.on_call_media_state = &on_call_media_state;
        ua_cfg.thread_cnt = 0;
        ua_cfg.require_100rel = PJSUA_100REL_NOT_USED;
        ua_cfg.use_timer = PJSUA_SIP_TIMER_INACTIVE;
        ua_cfg.use_srtp = PJMEDIA_SRTP_DISABLED;

        pjsua_logging_config_default(&log_cfg);
        log_cfg.level = 3;
        log_cfg.console_level = 3;

        pjsua_media_config_default(&media_cfg);
        media_cfg.no_vad = PJ_TRUE;
        media_cfg.enable_ice = PJ_FALSE;

        status = pjsua_init(&ua_cfg, &log_cfg, &media_cfg);
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  pjsua_init failed (%d)", status));
            pjsua_destroy();
            rc = -2068;
            goto on_restore;
        }

        pjsua_transport_config_default(&tp_cfg);
        tp_cfg.port = 0;
        status = pjsua_transport_create(PJSIP_TRANSPORT_UDP, &tp_cfg, &tp_id);
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  transport_create failed (%d)", status));
            pjsua_destroy();
            rc = -2069;
            goto on_restore;
        }

        pj_bzero(&g_ctx, sizeof(g_ctx));

        status = pjsua_start();
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  pjsua_start failed (%d)", status));
            pjsua_destroy();
            rc = -2070;
            goto on_restore;
        }

        status = pjsua_set_null_snd_dev();
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  set_null_snd_dev failed (%d)", status));
            pjsua_destroy();
            rc = -2071;
            goto on_restore;
        }

        {
            pjsua_transport_info ti;

            status = pjsua_transport_get_info(tp_id, &ti);
            if (status != PJ_SUCCESS) {
                PJ_LOG(1, (THIS_FILE,
                           "  transport_get_info failed (%d)", status));
                pjsua_destroy();
                rc = -2072;
                goto on_restore;
            }
            port = pj_sockaddr_get_port(&ti.local_addr);
        }

        status = pjsua_acc_add_local(tp_id, PJ_TRUE, &g_ctx.acc_id);
        if (status != PJ_SUCCESS) {
            PJ_LOG(1, (THIS_FILE, "  acc_add_local failed (%d)", status));
            pjsua_destroy();
            rc = -2073;
            goto on_restore;
        }

        pj_ansi_snprintf(g_ctx.self_uri, sizeof(g_ctx.self_uri),
                         "sip:%s@127.0.0.1:%u", TEST_USER, (unsigned)port);

        g_ctx.med_state_target = 1;

        /* Run test with option OFF: callback should NOT be invoked */
        rc = test_offerless_reinvite_callback_off();

        pjsua_destroy2(PJSUA_DESTROY_NO_RX_MSG);
    }

on_restore:
    status = pjsip_endpt_create(&caching_pool.factory, "endpt", &endpt);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "Error recreating endpoint"));
        return -1957;
    }
    status = pjsip_tsx_layer_init_module(endpt);
    if (status != PJ_SUCCESS)
        PJ_PERROR(1, (THIS_FILE, status, "Error re-initializing tsx layer"));

    return rc;
}


/*
 * STUN waits with a worker thread (#5380): a call can be hung up while its
 * media creation waits, and the worker goes on while make call waits.
 */
#if PJ_HAS_THREADS

#define TH_CALLEE_USER      "stun-wait-callee"

static struct {
    pjsua_acc_id    caller_acc;
    pjsua_acc_id    callee_acc;
    char            callee_uri[80];
    pjsua_call_id   caller;
    pjsua_call_id   callee;

    pj_bool_t       reinvite_done;
    pj_status_t     reinvite_status;
    pj_bool_t       worker_locked;
    pj_bool_t       probe_stop;
    pj_bool_t       probe_failed;
    unsigned        answer_aud_cnt;
    pj_time_val     reinvite_end;
    pj_bool_t       acc_deleted;
    pj_status_t     acc_del_status;
    pj_bool_t       ip_changed;
    pj_bool_t       make_call_probe_armed;

    /* Make call from a callback with another call's dialog held */
    pjsip_dialog   *held_dlg;
    pjsua_call_id   cb_call;
    pj_status_t     cb_call_status;
    pj_bool_t       cb_call_done;
    pj_bool_t       redial_armed;

    /* on_call_state calls for one call */
    pjsua_call_id   state_call;
    unsigned        state_cnt;

    /* An INVITE with Replaces and the status code that ended it, and the
     * replaced dialog's Call-ID, local and remote tags
     */
    pjsua_call_id   rep_call;
    int             rep_code;
    char            rep_dlg_buf[3][128];
    pj_str_t        rep_dlg_id[3];

    /* The replacing call as received, the user data it had when it ended,
     * and the replaced call's owner, released as pjsua2 does when the
     * application deletes the Call on DISCONNECTED
     */
    pjsua_call_id   rep_uas;
    pj_bool_t       rep_uas_ended;
    void           *rep_uas_data;
    int             rep_owner;
    pj_bool_t       rep_owner_armed;

    /* The owner is deleted while its call's user data is passed on */
    pj_bool_t       own_armed;
    pjsua_call_id   own_parent;
    pj_sem_t       *own_start;
    pj_sem_t       *own_held;
    pj_sem_t       *own_done;

    /* The replaced call's dialog held by a thread that then takes the PJSUA
     * lock, while the INVITE with Replaces is checked or answered; and a
     * second thread polling the events.
     */
    pjsip_inv_session *rep_inv;
    pj_bool_t       rep_check_armed;
    pj_bool_t       rep_answer_armed;
    pj_bool_t       rep_send;
    pj_bool_t       rep_held_done;
    pj_bool_t       poll_run;
    pj_bool_t       poll_quit;

    /* INVITEs sent with pjsip only: the final status of a call that waits
     * for STUN, and of an INVITE with Replaces and whether it had a
     * Retry-After; and the status that answers incoming calls, if not 200
     */
    int             wait_code;
    int             rep2_code;
    pj_bool_t       rep2_retry_after;
    int             answer_code;

    /* A re-INVITE from the app's on_transport_state */
    pj_bool_t       tp_cb_armed;
    pj_bool_t       tp_cb_done;

    /* Watchdog for the deadlock cases */
    pj_thread_t    *watchdog;
    pj_bool_t       watchdog_done;
    const char     *watchdog_case;

    /* IP change of an account registered over TCP */
    pjsua_transport_id tcp_tp;
    unsigned        tcp_port;
    pjsua_acc_id    tcp_acc;
    pj_bool_t       ip_change_reinvited;
    pj_status_t     ip_change_status;
    pj_bool_t       ip_change_done;

    /* STUN server that answers stun_answers binding requests, then goes
     * silent.
     */
    pj_pool_t      *stun_pool;
    pj_sock_t       stun_sock;
    pj_thread_t    *stun_thread;
    pj_bool_t       stun_quit;
    int             stun_answers;
} g_th;

static pj_bool_t th_wait(pj_bool_t (*pred)(void), unsigned timeout_ms)
{
    pj_time_val t0, now;

    pj_gettickcount(&t0);
    for (;;) {
        if (pred())
            return PJ_TRUE;
        pj_gettickcount(&now);
        PJ_TIME_VAL_SUB(now, t0);
        if ((unsigned)PJ_TIME_VAL_MSEC(now) >= timeout_ms)
            return pred();
        pj_thread_sleep(10);
    }
}

static pj_bool_t th_call_confirmed(pjsua_call_id call_id)
{
    pjsua_call_info ci;

    return call_id != PJSUA_INVALID_ID &&
           pjsua_call_get_info(call_id, &ci) == PJ_SUCCESS &&
           ci.state == PJSIP_INV_STATE_CONFIRMED;
}

static pj_bool_t th_calls_confirmed(void)
{
    return th_call_confirmed(g_th.caller) && th_call_confirmed(g_th.callee);
}

/* Read a call's med_wait as the library writes it */
static pj_bool_t call_med_wait(pjsua_call_id call_id)
{
    pj_bool_t med_wait;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    med_wait = pjsua_var.calls[call_id].med_wait;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    return med_wait;
}

static pj_bool_t th_caller_waiting(void)
{
    return call_med_wait(g_th.caller);
}

static pj_bool_t th_caller_reset(void)
{
    return pjsua_var.calls[g_th.caller].inv == NULL;
}

/* The ICE transport of the re-INVITE is gathering candidates */
static pj_bool_t th_caller_ice_pending(void)
{
    const pjsua_call_media *call_med;

    call_med = &pjsua_var.calls[g_th.caller].media_prov[0];

    return call_med->tp != NULL && call_med->tp_ready == PJ_EPENDING;
}

static pj_bool_t th_reinvite_done(void)
{
    return g_th.reinvite_done;
}

static pj_bool_t th_no_calls(void)
{
    return pjsua_call_get_count() == 0;
}

static pj_bool_t th_stun_resolved(void)
{
    return pjsua_var.stun_status != PJ_EPENDING;
}

static pj_bool_t th_stun_sessions_gone(void)
{
    return stun_sessions_gone(PJSUA_INVALID_ID);
}

static void th_on_incoming_call(pjsua_acc_id acc_id, pjsua_call_id call_id,
                                pjsip_rx_data *rdata)
{
    pjsua_call_setting opt;

    PJ_UNUSED_ARG(acc_id);
    PJ_UNUSED_ARG(rdata);

    if (g_th.callee == PJSUA_INVALID_ID)
        g_th.callee = call_id;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = g_th.answer_aud_cnt ? g_th.answer_aud_cnt : 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    pjsua_call_answer2(call_id, &opt,
                       g_th.answer_code ? g_th.answer_code : 200, NULL, NULL);
}

static int th_stun_server_proc(void *arg)
{
    PJ_UNUSED_ARG(arg);

    while (!g_th.stun_quit) {
        pj_fd_set_t rset;
        pj_time_val timeout = {0, 20};
        pj_uint8_t buf[512];
        pj_ssize_t len = sizeof(buf);
        pj_sockaddr src;
        int src_len = sizeof(src);
        pj_stun_msg *req, *resp;
        pj_size_t resp_len;

        PJ_FD_ZERO(&rset);
        PJ_FD_SET(g_th.stun_sock, &rset);
        if (pj_sock_select((int)g_th.stun_sock + 1, &rset, NULL, NULL,
                           &timeout) <= 0)
        {
            continue;
        }
        if (pj_sock_recvfrom(g_th.stun_sock, buf, &len, 0, &src,
                             &src_len) != PJ_SUCCESS ||
            g_th.stun_answers <= 0)
        {
            continue;
        }

        if (pj_stun_msg_decode(g_th.stun_pool, buf, len,
                               PJ_STUN_IS_DATAGRAM | PJ_STUN_CHECK_PACKET,
                               &req, NULL, NULL) != PJ_SUCCESS ||
            req->hdr.type != PJ_STUN_BINDING_REQUEST ||
            pj_stun_msg_create_response(g_th.stun_pool, req, 0, NULL,
                                        &resp) != PJ_SUCCESS ||
            pj_stun_msg_add_sockaddr_attr(g_th.stun_pool, resp,
                                          PJ_STUN_ATTR_XOR_MAPPED_ADDR,
                                          PJ_TRUE, &src,
                                          src_len) != PJ_SUCCESS ||
            pj_stun_msg_encode(resp, buf, sizeof(buf), 0, NULL,
                               &resp_len) != PJ_SUCCESS)
        {
            continue;
        }

        len = (pj_ssize_t)resp_len;
        pj_sock_sendto(g_th.stun_sock, buf, &len, 0, &src, src_len);
        --g_th.stun_answers;
    }

    return 0;
}

/* Start the STUN server and, if resolve, the resolution. Otherwise the
 * server is set as if its last resolution had failed.
 */
static pj_status_t th_stun_start2(int answers, pj_bool_t resolve)
{
    char srv_buf[32];
    pj_str_t srv;
    pj_status_t status;

    g_th.stun_answers = answers;
    g_th.stun_quit = PJ_FALSE;
    g_th.stun_pool = pj_pool_create(&caching_pool.factory, "thstun", 4000,
                                    4000, NULL);
    if (!g_th.stun_pool)
        return PJ_ENOMEM;

    status = stun_srv_sock_create(&g_th.stun_sock, srv_buf, sizeof(srv_buf));
    if (status == PJ_SUCCESS) {
        status = pj_thread_create(g_th.stun_pool, "thstun",
                                  &th_stun_server_proc, NULL, 0, 0,
                                  &g_th.stun_thread);
    }
    if (status != PJ_SUCCESS)
        return status;

    srv = pj_str(srv_buf);
    if (!resolve) {
        PJSUA_LOCK();
        pjsua_var.ua_cfg.stun_srv_cnt = 1;
        if (pj_strcmp(&pjsua_var.ua_cfg.stun_srv[0], &srv))
            pj_strdup(pjsua_var.pool, &pjsua_var.ua_cfg.stun_srv[0], &srv);
        pjsua_var.stun_status = PJNATH_ESTUNTIMEDOUT;
        PJSUA_UNLOCK();
        return PJ_SUCCESS;
    }
    return pjsua_update_stun_servers(1, &srv, PJ_FALSE);
}

static pj_status_t th_stun_start(int answers)
{
    return th_stun_start2(answers, PJ_TRUE);
}

/* Stop the STUN server. Doesn't touch pjsua, which may be gone. */
static void th_stun_server_stop(void)
{
    g_th.stun_quit = PJ_TRUE;
    if (g_th.stun_thread) {
        pj_thread_join(g_th.stun_thread);
        pj_thread_destroy(g_th.stun_thread);
        g_th.stun_thread = NULL;
    }
    if (g_th.stun_sock != PJ_INVALID_SOCKET) {
        pj_sock_close(g_th.stun_sock);
        g_th.stun_sock = PJ_INVALID_SOCKET;
    }
    if (g_th.stun_pool) {
        pj_pool_release(g_th.stun_pool);
        g_th.stun_pool = NULL;
    }
}

/* Stop the resolution, the server, and clear the STUN servers */
static pj_bool_t th_stun_stop(void)
{
    pj_bool_t gone;

    pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
    gone = th_wait(&th_stun_sessions_gone, 3 * TEST_TIMEOUT_MSEC);
    th_stun_server_stop();

    PJSUA_LOCK();
    pjsua_var.ua_cfg.stun_srv_cnt = 0;
    pjsua_var.stun_status = PJ_SUCCESS;
    pj_bzero(&pjsua_var.stun_srv, sizeof(pjsua_var.stun_srv));
    PJSUA_UNLOCK();

    return gone;
}

static pj_status_t th_make_call(pjsua_call_id *p_call_id)
{
    pj_str_t uri = pj_str(g_th.callee_uri);
    pjsua_call_setting opt;

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    return pjsua_call_make_call(g_th.caller_acc, &uri, &opt, NULL, NULL,
                                p_call_id);
}

static int th_establish_call(int err_base)
{
    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    if (th_make_call(&g_th.caller) != PJ_SUCCESS)
        return err_base;
    if (!th_wait(&th_calls_confirmed, TEST_TIMEOUT_MSEC))
        return err_base - 1;
    return 0;
}

static void th_end_calls(void)
{
    pjsua_call_hangup_all();
    if (!th_wait(&th_no_calls, TEST_TIMEOUT_MSEC))
        PJ_LOG(2, (THIS_FILE, "    calls still active after hangup"));
}

/* The re-INVITE as the IP change sends it, through the API that takes the
 * call's current setting
 */
static void th_reinvite_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);
    g_th.reinvite_status = pjsua_call_reinvite(g_th.caller,
                                               PJSUA_CALL_REINIT_MEDIA, NULL);
    g_th.reinvite_done = PJ_TRUE;
}

static int th_reinvite_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    g_th.reinvite_status = stun_wait_reinit(g_th.caller);
    pj_gettickcount(&g_th.reinvite_end);
    g_th.reinvite_done = PJ_TRUE;
    return 0;
}

/* The re-INVITE as the IP change without re-registration sends it, with
 * the PJSUA lock held twice (handle_ip_change_on_acc() and
 * pjsua_acc_handle_call_on_ip_change()).
 */
static void th_reinvite_nested_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);
    PJSUA_LOCK();
    PJSUA_LOCK();
    g_th.reinvite_status = stun_wait_reinit(g_th.caller);
    PJSUA_UNLOCK();
    PJSUA_UNLOCK();
    g_th.reinvite_done = PJ_TRUE;
}

enum th_wait_point
{
    TH_WAIT_RESOLUTION,
    TH_WAIT_RESOLUTION_ICE,
    TH_WAIT_MAPPED_ADDR,
    TH_WAIT_ICE_INIT
};

/* Case A of #5380: the IP change re-INVITE runs on the only worker and
 * waits for STUN. A hangup from the app meanwhile must not time out on the
 * locks the worker holds.
 */
static int th_test_hangup_during_wait(enum th_wait_point point, int err_base)
{
    static const char *names[] = { "STUN resolution",
                                   "STUN resolution (ICE)",
                                   "STUN mapped address",
                                   "ICE candidate" };
    pj_bool_t acc_modified = PJ_FALSE;
    pj_pool_t *thread_pool = NULL;
    pj_thread_t *thread = NULL;
    pj_time_val hangup_time;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  hangup during the %s wait of a re-INVITE",
               names[point]));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    if (point == TH_WAIT_RESOLUTION_ICE || point == TH_WAIT_ICE_INIT) {
        if (acc_set_ice(g_th.caller_acc, PJ_TRUE) != PJ_SUCCESS) {
            rc = err_base - 12;
            goto on_return;
        }
        acc_modified = PJ_TRUE;
    }

    /* For the mapped address query and the ICE candidate gathering the
     * server answers the resolution, then the queries go unanswered.
     */
    status = th_stun_start(point == TH_WAIT_MAPPED_ADDR ||
                           point == TH_WAIT_ICE_INIT ? 1 : 0);
    if (status != PJ_SUCCESS) {
        rc = err_base - 13;
        goto on_return;
    }
    if ((point == TH_WAIT_MAPPED_ADDR || point == TH_WAIT_ICE_INIT) &&
        (!th_wait(&th_stun_resolved, TEST_TIMEOUT_MSEC) ||
         pjsua_var.stun_status != PJ_SUCCESS))
    {
        PJ_LOG(1, (THIS_FILE, "    STUN resolution failed (%d)",
                   pjsua_var.stun_status));
        rc = err_base - 14;
        goto on_return;
    }

    /* The mapped address query doesn't poll, so it runs on an app thread
     * while the worker handles the hangup.
     */
    g_th.reinvite_done = PJ_FALSE;
    if (point == TH_WAIT_MAPPED_ADDR) {
        thread_pool = pj_pool_create(&caching_pool.factory, "threinv", 1000,
                                     1000, NULL);
        status = thread_pool ? pj_thread_create(thread_pool, "threinv",
                                                &th_reinvite_thread, NULL, 0,
                                                0, &thread) : PJ_ENOMEM;
    } else {
        status = pjsua_schedule_timer2(point == TH_WAIT_ICE_INIT ?
                                           &th_reinvite_nested_cb :
                                           &th_reinvite_cb, NULL, 0);
    }
    if (status != PJ_SUCCESS) {
        rc = err_base - 15;
        goto on_return;
    }
    if (!th_wait(point == TH_WAIT_ICE_INIT ? &th_caller_ice_pending :
                                             &th_caller_waiting,
                 TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    the re-INVITE didn't wait for STUN"));
        rc = err_base - 16;
        goto on_return;
    }

    /* A STUN wait keeps the call's dialog, so nothing else reaches the
     * media being initialized; the sync ICE wait releases it, as before.
     */
    {
        pjsip_dialog *dlg = pjsua_var.calls[g_th.caller].inv->dlg;
        pj_bool_t dlg_free = PJ_FALSE;
        unsigned i;

        /* The ICE wait releases the dialog once its loop starts; a STUN
         * wait keeps it throughout
         */
        for (i = 0; i < (point == TH_WAIT_ICE_INIT ? 100 : 10); ++i) {
            if (i)
                pj_thread_sleep(20);
            dlg_free = (pjsip_dlg_try_inc_lock(dlg) == PJ_SUCCESS);
            if (dlg_free) {
                pjsip_dlg_dec_lock(dlg);
                break;
            }
        }
        if (dlg_free != (point == TH_WAIT_ICE_INIT)) {
            PJ_LOG(1, (THIS_FILE, "    the dialog is %s during the wait",
                       dlg_free ? "free" : "locked"));
            rc = err_base - 26;
            goto on_return;
        }
    }

    pj_gettickcount(&hangup_time);
    status = pjsua_call_hangup(g_th.caller, 0, NULL, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    hangup during the wait failed (%d)",
                   status));
        rc = err_base - 17;
        goto on_return;
    }

    if (!th_wait(&th_reinvite_done, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 18;
        goto on_return;
    }
    /* The hangup ends the ICE wait, not the ICE timeout (about 8 s); the
     * resolution waits are checked by the resolution's state below
     */
    if (point == TH_WAIT_ICE_INIT) {
        pj_time_val now;

        pj_gettickcount(&now);
        PJ_TIME_VAL_SUB(now, hangup_time);
        if (PJ_TIME_VAL_MSEC(now) > 5000) {
            PJ_LOG(1, (THIS_FILE, "    the re-INVITE ended %ld ms after the "
                       "hangup", (long)PJ_TIME_VAL_MSEC(now)));
            rc = err_base - 27;
            goto on_return;
        }
    }
    if (g_th.reinvite_status != PJ_ECANCELLED) {
        PJ_LOG(1, (THIS_FILE, "    re-INVITE expected PJ_ECANCELLED, got %d",
                   g_th.reinvite_status));
        rc = err_base - 19;
        goto on_return;
    }
    /* The hangup ends the resolution wait, not the resolution */
    if ((point == TH_WAIT_RESOLUTION || point == TH_WAIT_RESOLUTION_ICE) &&
        pjsua_var.stun_status != PJ_EPENDING)
    {
        PJ_LOG(1, (THIS_FILE, "    the wait went on until the resolution "
                   "ended (%d)", pjsua_var.stun_status));
        rc = err_base - 24;
        goto on_return;
    }
    if (!th_wait(point == TH_WAIT_MAPPED_ADDR ? &th_caller_reset :
                                                &th_no_calls,
                 TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 20;
        goto on_return;
    }

on_return:
    if (!th_wait(&th_reinvite_done, TEST_TIMEOUT_MSEC))
        PJ_LOG(2, (THIS_FILE, "    re-INVITE not done at cleanup"));
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (thread_pool)
        pj_pool_release(thread_pool);
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 21;
    th_end_calls();
    if (acc_modified && acc_set_ice(g_th.caller_acc, PJ_FALSE) != PJ_SUCCESS &&
        rc == 0)
    {
        rc = err_base - 22;
    }
    return rc;
}

/* A deadlock shows as a hung suite: report it and abort instead */
static int th_watchdog_proc(void *arg)
{
    unsigned i, steps = (unsigned)(pj_size_t)arg / 100;

    for (i = 0; i < steps && !g_th.watchdog_done; ++i)
        pj_thread_sleep(100);
    if (!g_th.watchdog_done) {
        PJ_LOG(1, (THIS_FILE, "    %s: no progress, deadlock? Aborting",
                   g_th.watchdog_case));
        abort();
    }
    return 0;
}

static void th_watchdog_start(pj_pool_t *pool, const char *name,
                              unsigned msec)
{
    g_th.watchdog_done = PJ_FALSE;
    g_th.watchdog_case = name;
    if (pj_thread_create(pool, "thwatch", &th_watchdog_proc,
                         (void*)(pj_size_t)msec, 0, 0,
                         &g_th.watchdog) != PJ_SUCCESS)
    {
        g_th.watchdog = NULL;
    }
}

static void th_watchdog_stop(void)
{
    g_th.watchdog_done = PJ_TRUE;
    if (g_th.watchdog) {
        pj_thread_join(g_th.watchdog);
        pj_thread_destroy(g_th.watchdog);
        g_th.watchdog = NULL;
    }
}

static void th_on_ip_change_progress(pjsua_ip_change_op op,
                                     pj_status_t status,
                                     const pjsua_ip_change_op_info *info)
{
    if (op == PJSUA_IP_CHANGE_OP_ACC_REINVITE_CALLS &&
        info->acc_reinvite_calls.acc_id == g_th.tcp_acc)
    {
        g_th.ip_change_status = status;
        g_th.ip_change_reinvited = PJ_TRUE;
    } else if (op == PJSUA_IP_CHANGE_OP_COMPLETED) {
        g_th.ip_change_done = PJ_TRUE;
    }
}

static pj_bool_t th_ip_change_done(void)
{
    return g_th.ip_change_done;
}

/* The REGISTER is out on a TCP transport (this pjsua doesn't answer it) */
static pj_bool_t th_tcp_acc_tried(void)
{
    pjsip_regc_info info;
    pj_bool_t sent = PJ_FALSE;

    PJSUA_LOCK();
    if (pjsua_var.acc[g_th.tcp_acc].regc) {
        pjsip_regc_get_info(pjsua_var.acc[g_th.tcp_acc].regc, &info);
        sent = (info.transport != NULL);
    }
    PJSUA_UNLOCK();
    return sent;
}

static int th_ip_change_thread(void *arg)
{
    pjsua_ip_change_param param;

    pjsua_ip_change_param_default(&param);
    param.restart_listener = PJ_FALSE;
    param.shutdown_transport = (arg != NULL);
    pjsua_handle_ip_change(&param);
    return 0;
}

/* The IP change of an account registered over TCP without contact rewrite,
 * through pjsua_call_reinvite() with the call's dialog held.
 * Without shutdown_transport the account shuts its transport down itself,
 * and the shutdown notifies it with the transport manager locked, so the
 * re-INVITEs run there.
 */
static int th_test_ip_change_tcp(pj_bool_t shutdown_all, pj_bool_t update,
                                 int err_base)
{
    char uri_buf[80];
    pj_str_t uri;
    pjsua_call_setting opt;
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  hangup during the STUN wait of the IP change "
               "%s of a TCP account (%s)", update ? "UPDATE" : "re-INVITE",
               shutdown_all ? "all transports shut down" :
                              "account shuts its transport down"));

    /* A previous IP change released the REGISTER transport; register
     * again (the previous REGISTER may still be ending)
     */
    if (!th_tcp_acc_tried()) {
        pj_time_val t0, now;

        pj_gettickcount(&t0);
        while (pjsua_acc_set_registration(g_th.tcp_acc, PJ_TRUE) ==
               PJSIP_EBUSY)
        {
            pj_gettickcount(&now);
            PJ_TIME_VAL_SUB(now, t0);
            if (PJ_TIME_VAL_MSEC(now) >= TEST_TIMEOUT_MSEC)
                break;
            pj_thread_sleep(50);
        }
    }
    if (!th_wait(&th_tcp_acc_tried, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the TCP account didn't register"));
        rc = err_base;
        goto on_return;
    }

    pj_ansi_snprintf(uri_buf, sizeof(uri_buf),
                     "sip:%s@127.0.0.1:%u;transport=tcp", TH_CALLEE_USER,
                     g_th.tcp_port);
    uri = pj_str(uri_buf);
    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    status = pjsua_call_make_call(g_th.tcp_acc, &uri, &opt, NULL, NULL,
                                  &g_th.caller);
    if (status != PJ_SUCCESS ||
        !th_wait(&th_calls_confirmed, TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 1;
        goto on_return;
    }

    status = th_stun_start(0);
    if (status != PJ_SUCCESS) {
        rc = err_base - 2;
        goto on_return;
    }

    /* With UPDATE: pjsua_call_update() must not hold the dialog either, and
     * the cancelled UPDATE isn't retried as a re-INVITE.
     */
    PJSUA_LOCK();
    pjsua_var.acc[g_th.tcp_acc].cfg.ip_change_cfg.reinv_use_update = update;
    PJSUA_UNLOCK();

    g_th.ip_change_reinvited = g_th.ip_change_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "thipc", 1000, 1000, NULL);
    if (pool)
        th_watchdog_start(pool, "IP change of a TCP account", 60000);
    status = pool ? pj_thread_create(pool, "thipc", &th_ip_change_thread,
                                     shutdown_all ? (void*)&g_th : NULL, 0, 0,
                                     &thread) : PJ_ENOMEM;
    if (status != PJ_SUCCESS) {
        rc = err_base - 3;
        goto on_return;
    }
    if (!th_wait(&th_caller_waiting, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the IP change re-INVITE didn't wait for "
                   "STUN"));
        rc = err_base - 4;
        goto on_return;
    }

    status = pjsua_call_hangup(g_th.caller, 0, NULL, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    hangup during the wait failed (%d)",
                   status));
        rc = err_base - 5;
        goto on_return;
    }
    if (!th_wait(&th_ip_change_done, TEST_TIMEOUT_MSEC) ||
        !g_th.ip_change_reinvited ||
        g_th.ip_change_status != PJ_ECANCELLED)
    {
        PJ_LOG(1, (THIS_FILE, "    IP change re-INVITE: reported %d, "
                   "status %d", g_th.ip_change_reinvited,
                   g_th.ip_change_status));
        rc = err_base - 6;
        goto on_return;
    }

on_return:
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    PJSUA_LOCK();
    pjsua_var.acc[g_th.tcp_acc].cfg.ip_change_cfg.reinv_use_update = PJ_FALSE;
    PJSUA_UNLOCK();
    if (pool)
        pj_pool_release(pool);
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 7;
    th_end_calls();
    return rc;
}



static void th_on_transport_state(pjsip_transport *tp,
                                  pjsip_transport_state state,
                                  const pjsip_transport_state_info *info)
{
    PJ_UNUSED_ARG(tp);
    PJ_UNUSED_ARG(info);

    if (g_th.tp_cb_armed && state == PJSIP_TP_STATE_DISCONNECTED) {
        g_th.tp_cb_armed = PJ_FALSE;
        pjsua_call_reinvite(g_th.caller, PJSUA_CALL_REINIT_MEDIA, NULL);
        g_th.tp_cb_done = PJ_TRUE;
    }
}

static pj_bool_t th_caller_in_med_init(void)
{
    unsigned cnt;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    cnt = pjsua_var.calls[g_th.caller].med_init_cnt;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    return cnt > 0;
}

static pj_bool_t th_tp_cb_done(void)
{
    return g_th.tp_cb_done;
}

/* The app re-INVITEs from its on_transport_state, which runs here with
 * PJSUA_LOCK held by the IP change. A hangup from another thread meanwhile
 * ends the re-INVITE's STUN wait and hangs the call up.
 */
static int th_test_tp_state_cb_reinvite(int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    unsigned saved_flags;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  hangup during the STUN wait of a re-INVITE from "
               "the app's on_transport_state"));

    saved_flags = pjsua_var.acc[g_th.caller_acc].cfg.ip_change_cfg.
                                                            reinvite_flags;
    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    /* The REGISTER of the TCP account gives a TCP transport to shut down */
    if ((!th_tcp_acc_tried() &&
         pjsua_acc_set_registration(g_th.tcp_acc, PJ_TRUE) != PJ_SUCCESS) ||
        !th_wait(&th_tcp_acc_tried, TEST_TIMEOUT_MSEC) ||
        th_stun_start(0) != PJ_SUCCESS)
    {
        rc = err_base - 2;
        goto on_return;
    }

    /* Only the app re-INVITEs this call */
    PJSUA_LOCK();
    pjsua_var.acc[g_th.caller_acc].cfg.ip_change_cfg.reinvite_flags = 0;
    PJSUA_UNLOCK();

    g_th.tp_cb_done = PJ_FALSE;
    g_th.tp_cb_armed = PJ_TRUE;
    pool = pj_pool_create(&caching_pool.factory, "thtpcb", 1000, 1000, NULL);
    if (pool)
        th_watchdog_start(pool, "re-INVITE from on_transport_state", 60000);
    if (!pool || pj_thread_create(pool, "thtpcb", &th_ip_change_thread,
                                  (void*)&g_th, 0, 0, &thread) != PJ_SUCCESS)
    {
        rc = err_base - 3;
        goto on_return;
    }
    if (!th_wait(&th_caller_in_med_init, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 4;
        goto on_return;
    }

    if (pjsua_call_hangup(g_th.caller, 0, NULL, NULL) != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    the hangup failed"));
        rc = err_base - 7;
        goto on_return;
    }
    if (!th_wait(&th_tp_cb_done, 3 * TEST_TIMEOUT_MSEC)) {
        rc = err_base - 5;
        goto on_return;
    }
    if (!th_wait(&th_caller_reset, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 8;
        goto on_return;
    }

on_return:
    g_th.tp_cb_armed = PJ_FALSE;
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    if (pool)
        pj_pool_release(pool);
    PJSUA_LOCK();
    pjsua_var.acc[g_th.caller_acc].cfg.ip_change_cfg.reinvite_flags =
                                                                saved_flags;
    PJSUA_UNLOCK();
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 6;
    th_end_calls();
    return rc;
}

/* The call being made, while its media init waits with the locks released */
static pjsua_call_id th_make_call_waiting(void)
{
    unsigned i;

    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if (pjsua_var.calls[i].inv == NULL &&
            pjsua_var.calls[i].async_call.dlg != NULL &&
            call_med_wait((pjsua_call_id)i))
        {
            return (pjsua_call_id)i;
        }
    }
    return PJSUA_INVALID_ID;
}

static int th_ice2_phase;

/* Drives the ICE two lines case from the worker:
 * 0: line 0 waits for STUN -> fail the resolution;
 * 1: line 0 goes on (its ICE transport gathers), line 1 restarts the
 *    resolution;
 * 2+: line 1 waits for it: give line 0's completion time to try, then end
 *     the wait.
 */
static void th_ice2_cb(void *user_data)
{
    pj_bool_t waiting = (th_make_call_waiting() != PJSUA_INVALID_ID);

    PJ_UNUSED_ARG(user_data);

    if (th_ice2_phase == 0 && waiting) {
        pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
        th_ice2_phase = 1;
    } else if (th_ice2_phase == 1 && waiting &&
               pjsua_var.stun_status == PJ_EPENDING)
    {
        th_ice2_phase = 2;
    } else if (th_ice2_phase >= 2 && waiting) {
        if (++th_ice2_phase > 30) {
            pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
            th_ice2_phase = -1;
            return;
        }
    } else if (th_ice2_phase < 0) {
        return;
    }
    pjsua_schedule_timer2(&th_ice2_cb, NULL, 10);
}

/* Make call with ICE and two audio lines: line 1 waits for the restarted
 * resolution with the locks released while line 0's ICE transport is ready.
 * Line 0's completion must not finish the media init meanwhile.
 */
static int th_test_ice_two_lines(int err_base)
{
    pj_str_t uri = pj_str(g_th.callee_uri);
    pjsua_call_setting opt;
    pjsua_call *call;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  make call with ICE and two lines, the second "
               "waiting for STUN"));

    if (acc_set_ice(g_th.caller_acc, PJ_TRUE) != PJ_SUCCESS)
        return err_base - 1;

    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    g_th.answer_aud_cnt = 2;
    status = th_stun_start(0);
    th_ice2_phase = 0;
    if (status == PJ_SUCCESS)
        status = pjsua_schedule_timer2(&th_ice2_cb, NULL, 10);
    if (status != PJ_SUCCESS) {
        rc = err_base - 2;
        goto on_return;
    }

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 2;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    status = pjsua_call_make_call(g_th.caller_acc, &uri, &opt, NULL, NULL,
                                  &g_th.caller);
    if (status != PJ_SUCCESS ||
        !th_wait(&th_calls_confirmed, TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d", status));
        rc = err_base - 3;
        goto on_return;
    }
    if (th_ice2_phase != -1) {
        PJ_LOG(1, (THIS_FILE, "    the second line didn't wait"));
        rc = err_base - 4;
        goto on_return;
    }

    /* Both lines got their transport before the INVITE went out */
    call = &pjsua_var.calls[g_th.caller];
    if (call->med_cnt != 2 || !call->media[0].tp || !call->media[1].tp) {
        PJ_LOG(1, (THIS_FILE, "    media: count %u, transports %p %p",
                   call->med_cnt, call->media[0].tp, call->media[1].tp));
        rc = err_base - 5;
        goto on_return;
    }

on_return:
    th_ice2_phase = -1;
    g_th.answer_aud_cnt = 0;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 6;
    th_end_calls();
    if (acc_set_ice(g_th.caller_acc, PJ_FALSE) != PJ_SUCCESS && rc == 0)
        rc = err_base - 7;
    return rc;
}

/* An incoming call, other than the test's, whose media is being created */
static pj_bool_t th_replacing_call_pending(void)
{
    unsigned i;

    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if ((int)i != g_th.caller && (int)i != g_th.callee &&
            (int)i != g_th.rep_call && pjsua_var.calls[i].inv &&
            pjsua_var.calls[i].med_ch_cb)
        {
            return PJ_TRUE;
        }
    }
    return PJ_FALSE;
}

static pj_bool_t th_rep_call_ended(void)
{
    return g_th.rep_code != 0;
}

static pj_bool_t th_replaced_dlg_gone(void)
{
    return pjsip_ua_find_dialog(&g_th.rep_dlg_id[0], &g_th.rep_dlg_id[1],
                                &g_th.rep_dlg_id[2], PJ_FALSE) == NULL;
}

/* Save the dialog ID of the call to replace */
static void th_save_replaced_dlg_id(pjsua_call_id call_id)
{
    const pjsip_dialog *dlg;
    const pj_str_t *dlg_id[3];
    unsigned i;

    dlg = pjsua_var.calls[call_id].inv->dlg;
    dlg_id[0] = &dlg->call_id->id;
    dlg_id[1] = &dlg->local.info->tag;
    dlg_id[2] = &dlg->remote.info->tag;
    for (i = 0; i < 3; ++i) {
        g_th.rep_dlg_id[i].ptr = g_th.rep_dlg_buf[i];
        pj_strncpy(&g_th.rep_dlg_id[i], dlg_id[i],
                   sizeof(g_th.rep_dlg_buf[i]));
    }
}

/* Make a call that replaces the call whose dialog ID is saved */
static pj_status_t th_send_replacing_call(pj_bool_t tcp)
{
    char uri_buf[80];
    pj_str_t uri = pj_str(g_th.callee_uri);
    pj_str_t hname = pj_str("Replaces");
    pj_str_t hvalue;
    char hval_buf[512];
    pjsip_generic_string_hdr rep_hdr;
    pjsua_msg_data msg_data;
    pjsua_call_setting opt;

    pj_ansi_snprintf(hval_buf, sizeof(hval_buf),
                     "%.*s;to-tag=%.*s;from-tag=%.*s",
                     (int)g_th.rep_dlg_id[0].slen, g_th.rep_dlg_id[0].ptr,
                     (int)g_th.rep_dlg_id[1].slen, g_th.rep_dlg_id[1].ptr,
                     (int)g_th.rep_dlg_id[2].slen, g_th.rep_dlg_id[2].ptr);
    hvalue = pj_str(hval_buf);
    pjsip_generic_string_hdr_init2(&rep_hdr, &hname, &hvalue);
    pjsua_msg_data_init(&msg_data);
    pj_list_push_back(&msg_data.hdr_list, &rep_hdr);

    if (tcp) {
        pj_ansi_snprintf(uri_buf, sizeof(uri_buf),
                         "sip:%s@127.0.0.1:%u;transport=tcp", TH_CALLEE_USER,
                         g_th.tcp_port);
        uri = pj_str(uri_buf);
    }

    pjsua_call_setting_default(&opt);
    opt.aud_cnt = 1;
    opt.vid_cnt = 0;
    opt.txt_cnt = 0;
    g_th.rep_code = 0;
    return pjsua_call_make_call(g_th.callee_acc, &uri, &opt, NULL,
                                &msg_data, &g_th.rep_call);
}

/* Make a call that replaces the caller's call */
static pj_status_t th_make_replacing_call(pj_bool_t tcp)
{
    th_save_replaced_dlg_id(g_th.caller);
    return th_send_replacing_call(tcp);
}

/* An INVITE with Replaces whose media waits for ICE candidates while the
 * replaced call ends and its dialog is destroyed: once the media is ready,
 * the replacement must be declined, as the replaced call and its call slot
 * are gone.
 */
static int th_test_replaces_during_ice_init(int err_base)
{
    unsigned t4 = pjsip_cfg()->tsx.t4;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  INVITE with Replaces waiting for ICE while the "
               "replaced call ends"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    /* The replacing call takes the replaced call's account, whose ICE
     * candidates wait for the STUN server: it answers the resolution only.
     */
    if (acc_set_ice(g_th.caller_acc, PJ_TRUE) != PJ_SUCCESS ||
        th_stun_start(1) != PJ_SUCCESS ||
        !th_wait(&th_stun_resolved, TEST_TIMEOUT_MSEC) ||
        pjsua_var.stun_status != PJ_SUCCESS)
    {
        rc = err_base - 10;
        goto on_return;
    }

    if (th_make_replacing_call(PJ_FALSE) != PJ_SUCCESS) {
        rc = err_base - 11;
        goto on_return;
    }
    if (!th_wait(&th_replacing_call_pending, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the replacing call didn't wait for ICE"));
        rc = err_base - 12;
        goto on_return;
    }

    /* A short Timer K destroys the dialog soon after its BYE completes */
    pjsip_tsx_set_timers(0, 0, 200, 0);
    if (pjsua_call_hangup(g_th.caller, 0, NULL, NULL) != PJ_SUCCESS ||
        !th_wait(&th_caller_reset, TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 13;
        goto on_return;
    }
    if (!th_wait(&th_replaced_dlg_gone, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the replaced dialog wasn't destroyed"));
        rc = err_base - 14;
        goto on_return;
    }

    /* Answer the retransmitted binding requests */
    g_th.stun_answers = 10;
    if (!th_wait(&th_rep_call_ended, 2 * TEST_TIMEOUT_MSEC) ||
        g_th.rep_code != PJSIP_SC_DECLINE)
    {
        PJ_LOG(1, (THIS_FILE, "    the replacing call ended with %d, "
                   "expected %d", g_th.rep_code, PJSIP_SC_DECLINE));
        rc = err_base - 15;
        goto on_return;
    }

on_return:
    pjsip_tsx_set_timers(0, 0, t4, 0);
    g_th.rep_call = PJSUA_INVALID_ID;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 16;
    th_end_calls();
    if (acc_set_ice(g_th.caller_acc, PJ_FALSE) != PJ_SUCCESS && rc == 0)
        rc = err_base - 17;
    return rc;
}

/* The replacing call as received is waiting for its media */
static pj_bool_t th_replacing_call_waiting(void)
{
    unsigned i;

    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if ((int)i != g_th.caller && (int)i != g_th.callee &&
            (int)i != g_th.rep_call && call_med_wait(i))
        {
            g_th.rep_uas = i;
            return PJ_TRUE;
        }
    }
    return PJ_FALSE;
}

static pj_bool_t th_rep_uas_waiting(void)
{
    return call_med_wait(g_th.rep_uas);
}

/* Lets the replacing call take the replaced call's user data */
static void th_on_call_replace_request2(pjsua_call_id call_id,
                                        pjsip_rx_data *rdata,
                                        int *st_code,
                                        pj_str_t *st_text,
                                        pjsua_call_setting *opt)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(st_code);
    PJ_UNUSED_ARG(st_text);
    PJ_UNUSED_ARG(opt);
}

/* Run by the worker while it waits for STUN */
static void th_hangup_caller_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);
    pjsua_call_hangup(g_th.caller, 0, NULL, NULL);
}

/* Make call releases the PJSUA lock to report the CALLING state. The worker
 * may take it then for the INVITE, which keeps it while it waits for STUN:
 * make call returns only after the wait, so make it on an app thread.
 */
static int th_make_replacing_call_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    g_th.cb_call_status = th_make_replacing_call(PJ_TRUE);
    return 0;
}

/* The replacing call couldn't be made */
static pj_bool_t th_replacing_call_failed(void)
{
    pj_status_t status = g_th.cb_call_status;

    return status != PJ_EPENDING && status != PJ_SUCCESS;
}

static pj_bool_t th_replacing_call_waiting_or_failed(void)
{
    return th_replacing_call_failed() || th_replacing_call_waiting();
}

/* As th_test_replaces_during_ice_init(), with the media of the replacing
 * call waiting for a STUN resolution in the worker, which handles the
 * events meanwhile, such as the replaced call's hangup. The replacing call
 * takes the replaced call's user data, as a pjsua2 Call, which must not be
 * left to it once released.
 */
static int th_test_replaces_during_stun_wait(int err_base)
{
    unsigned t4 = pjsip_cfg()->tsx.t4;
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  INVITE with Replaces waiting for STUN while the "
               "replaced call ends"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    /* The replacing call takes the replaced call's account, which retries
     * the failed resolution, with a server that doesn't answer yet.
     */
    if (th_stun_start2(0, PJ_FALSE) != PJ_SUCCESS) {
        rc = err_base - 10;
        goto on_return;
    }

    pjsua_call_set_user_data(g_th.caller, &g_th.rep_owner);
    pjsua_var.ua_cfg.cb.on_call_replace_request2 =
                                            &th_on_call_replace_request2;
    g_th.rep_uas_ended = PJ_FALSE;
    g_th.rep_uas_data = NULL;
    g_th.rep_owner_armed = PJ_TRUE;

    /* Over TCP: the worker handles it on the TCP transport, so it can still
     * receive the replaced call's BYE on the UDP transport while it waits
     */
    g_th.cb_call_status = PJ_EPENDING;
    pool = pj_pool_create(&caching_pool.factory, "threp", 1000, 1000, NULL);
    if (!pool ||
        pj_thread_create(pool, "threp", &th_make_replacing_call_thread, NULL,
                         0, 0, &thread) != PJ_SUCCESS)
    {
        rc = err_base - 11;
        goto on_return;
    }
    if (!th_wait(&th_replacing_call_waiting_or_failed, TEST_TIMEOUT_MSEC) ||
        th_replacing_call_failed())
    {
        if (th_replacing_call_failed()) {
            rc = err_base - 11;
        } else {
            PJ_LOG(1, (THIS_FILE, "    the replacing call didn't wait for "
                       "STUN"));
            rc = err_base - 12;
        }
        goto on_return;
    }

    /* A short Timer K destroys the dialog soon after its BYE completes */
    pjsip_tsx_set_timers(0, 0, 200, 0);
    if (pjsua_schedule_timer2(&th_hangup_caller_cb, NULL, 0) != PJ_SUCCESS ||
        !th_wait(&th_replaced_dlg_gone, TEST_TIMEOUT_MSEC))
    {
        PJ_LOG(1, (THIS_FILE, "    the replaced dialog wasn't destroyed"));
        rc = err_base - 13;
        goto on_return;
    }
    if (!th_rep_uas_waiting()) {
        PJ_LOG(1, (THIS_FILE, "    the wait ended before the replaced "
                   "dialog was destroyed"));
        rc = err_base - 14;
        goto on_return;
    }

    /* Answer the retransmitted binding requests */
    g_th.stun_answers = 10;
    if (!th_wait(&th_rep_call_ended, 2 * TEST_TIMEOUT_MSEC) ||
        g_th.rep_code != PJSIP_SC_DECLINE)
    {
        PJ_LOG(1, (THIS_FILE, "    the replacing call ended with %d, "
                   "expected %d", g_th.rep_code, PJSIP_SC_DECLINE));
        rc = err_base - 15;
        goto on_return;
    }
    if (!g_th.rep_uas_ended || g_th.rep_uas_data == &g_th.rep_owner) {
        PJ_LOG(1, (THIS_FILE, "    the replacing call kept the released "
                   "owner"));
        rc = err_base - 16;
        goto on_return;
    }

on_return:
    pjsua_var.ua_cfg.cb.on_call_replace_request2 = NULL;
    g_th.rep_owner_armed = PJ_FALSE;
    pjsip_tsx_set_timers(0, 0, t4, 0);
    if (thread) {
        /* Returns once the wait has ended, at most at its deadline */
        pj_thread_join(thread);
        pj_thread_destroy(thread);
        if (g_th.cb_call_status != PJ_SUCCESS && rc == 0)
            rc = err_base - 11;
    }
    if (pool)
        pj_pool_release(pool);
    g_th.rep_call = PJSUA_INVALID_ID;
    g_th.rep_uas = PJSUA_INVALID_ID;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 17;
    th_end_calls();
    return rc;
}

/* The re-INVITE as the IP change loop sends it, with the PJSUA lock held
 * across the loop. On an app thread, so the worker stays free.
 */
static int th_reinvite_locked_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    PJSUA_LOCK();
    g_th.reinvite_status = stun_wait_reinit(g_th.caller);
    PJSUA_UNLOCK();
    g_th.reinvite_done = PJ_TRUE;
    return 0;
}

static pj_bool_t th_callee_reset(void)
{
    return pjsua_var.calls[g_th.callee].inv == NULL;
}

/* Case A with two calls: while the IP change loop's re-INVITE of one call
 * waits for STUN with the PJSUA lock held, the app hangs up another call.
 * The hangup can't lock that call in time: it is deferred, and done once
 * the lock is released.
 */
static int th_test_hangup_other_call_during_wait(int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pj_time_val start, now;
    pj_bool_t deferred;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  hangup of another call while a re-INVITE waits "
               "for STUN with the PJSUA lock held"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    g_th.reinvite_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "thlocked", 1000, 1000,
                          NULL);
    if (!pool || th_stun_start(0) != PJ_SUCCESS ||
        pj_thread_create(pool, "thlocked", &th_reinvite_locked_thread, NULL,
                         0, 0, &thread) != PJ_SUCCESS)
    {
        rc = err_base - 10;
        goto on_return;
    }
    if (!th_wait(&th_caller_waiting, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 11;
        goto on_return;
    }

    pj_gettickcount(&start);
    status = pjsua_call_hangup(g_th.callee, 0, NULL, NULL);
    pj_gettickcount(&now);
    PJ_TIME_VAL_SUB(now, start);
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    deferred = pjsua_var.calls[g_th.callee].hangup_req.pending;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    if (status != PJ_SUCCESS || PJ_TIME_VAL_MSEC(now) > TEST_TIMEOUT_MSEC ||
        !deferred || g_th.reinvite_done)
    {
        PJ_LOG(1, (THIS_FILE, "    hangup: status %d after %ld ms, %s",
                   status, (long)PJ_TIME_VAL_MSEC(now),
                   deferred ? "deferred" : "not deferred"));
        rc = err_base - 12;
        goto on_return;
    }
    if (!th_wait(&th_reinvite_done, 2 * TEST_TIMEOUT_MSEC)) {
        rc = err_base - 13;
        goto on_return;
    }
    if (!th_wait(&th_callee_reset, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the other call wasn't hung up"));
        rc = err_base - 14;
        goto on_return;
    }

on_return:
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (pool)
        pj_pool_release(pool);
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 15;
    th_end_calls();
    return rc;
}

/* Handles the caller account's calls for an IP change once make call
 * waits for STUN
 */
static void th_ip_change_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);

    if (!g_th.make_call_probe_armed)
        return;
    if (th_make_call_waiting() == PJSUA_INVALID_ID) {
        if (pjsua_schedule_timer2(&th_ip_change_cb, NULL, 10) != PJ_SUCCESS)
            g_th.ip_changed = PJ_TRUE;
        return;
    }
    pjsua_acc_handle_call_on_ip_change(&pjsua_var.acc[g_th.caller_acc]);
    g_th.ip_changed = PJ_TRUE;
}

/* An IP change of the account while make call waits for STUN: the call has
 * no inv for the IP change loop yet, so its wait ends instead and make call
 * fails, rather than sending the INVITE with the old Contact. On master the
 * loop would hang the call up once make call returned.
 */
static int th_test_ip_change_during_make_call(int err_base)
{
    pj_time_val start, now;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  IP change while make call waits for STUN"));

    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    g_th.ip_changed = PJ_FALSE;
    g_th.make_call_probe_armed = PJ_TRUE;
    if (th_stun_start(0) != PJ_SUCCESS ||
        pjsua_schedule_timer2(&th_ip_change_cb, NULL, 10) != PJ_SUCCESS)
    {
        rc = err_base - 1;
        goto on_return;
    }

    pj_gettickcount(&start);
    status = th_make_call(&g_th.caller);
    pj_gettickcount(&now);
    PJ_TIME_VAL_SUB(now, start);

    if (!g_th.ip_changed) {
        rc = err_base - 2;
        goto on_return;
    }
    if (status != PJ_ECANCELLED || PJ_TIME_VAL_MSEC(now) > TEST_TIMEOUT_MSEC) {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d after %ld ms",
                   status, (long)PJ_TIME_VAL_MSEC(now)));
        rc = err_base - 3;
        goto on_return;
    }

on_return:
    g_th.make_call_probe_armed = PJ_FALSE;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 4;
    th_end_calls();
    return rc;
}

/* Deletes the caller's account once make call waits for STUN */
static void th_acc_del_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);

    if (!g_th.make_call_probe_armed)
        return;
    if (th_make_call_waiting() == PJSUA_INVALID_ID) {
        if (pjsua_schedule_timer2(&th_acc_del_cb, NULL, 10) != PJ_SUCCESS)
            g_th.acc_deleted = PJ_TRUE;
        return;
    }
    g_th.acc_del_status = pjsua_acc_del(g_th.caller_acc);
    g_th.acc_deleted = PJ_TRUE;
}

/* A forced pjsua_acc_del() while make call waits for STUN with its lock
 * released: the wait ends, and make call doesn't go on with the deleted
 * account and its freed settings. Deletes the caller's account.
 */
static int th_test_acc_del_during_make_call(int err_base)
{
    pj_time_val start, now;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  account deleted while make call waits for "
               "STUN"));

    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    g_th.acc_deleted = PJ_FALSE;
    g_th.acc_del_status = PJ_EUNKNOWN;
    g_th.make_call_probe_armed = PJ_TRUE;
    if (th_stun_start(0) != PJ_SUCCESS ||
        pjsua_schedule_timer2(&th_acc_del_cb, NULL, 10) != PJ_SUCCESS)
    {
        rc = err_base - 1;
        goto on_return;
    }

    pj_gettickcount(&start);
    status = th_make_call(&g_th.caller);
    pj_gettickcount(&now);
    PJ_TIME_VAL_SUB(now, start);

    if (!g_th.acc_deleted || g_th.acc_del_status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    the account wasn't deleted (%d)",
                   g_th.acc_del_status));
        rc = err_base - 2;
        goto on_return;
    }
    if (status != PJ_ECANCELLED || PJ_TIME_VAL_MSEC(now) > TEST_TIMEOUT_MSEC) {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d after %ld ms",
                   status, (long)PJ_TIME_VAL_MSEC(now)));
        rc = err_base - 3;
        goto on_return;
    }

on_return:
    g_th.make_call_probe_armed = PJ_FALSE;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 4;
    th_end_calls();
    return rc;
}

/* Runs on the worker: takes the PJSUA lock, and once that happens while
 * make call is running (it holds the lock except while it waits for STUN),
 * ends the wait.
 */
static void th_lock_probe_cb(void *user_data)
{
    pj_bool_t locked_in_op;

    PJ_UNUSED_ARG(user_data);

    if (g_th.probe_stop)
        return;

    PJSUA_LOCK();
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    locked_in_op = (pjsua_var.med_init_cnt > 0);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    PJSUA_UNLOCK();
    if (!locked_in_op) {
        if (pjsua_schedule_timer2(&th_lock_probe_cb, NULL, 10) != PJ_SUCCESS)
            g_th.probe_failed = PJ_TRUE;
        return;
    }

    g_th.worker_locked = PJ_TRUE;
    pjsua_cancel_stun_resolution(NULL, PJ_TRUE);
}

/* Case B of #5380: make call waits for a pending STUN resolution. The worker
 * must still get the PJSUA lock meanwhile, e.g. for a REGISTER response.
 * With restart (and outer_lock), the last resolution failed instead, and make
 * call starts one itself, as PJSUA_STUN_RETRY_ON_FAILURE does.
 */
static int th_test_make_call_during_resolution(pj_bool_t outer_lock,
                                               pj_bool_t restart,
                                               int err_base)
{
    pj_status_t expected;
    pj_bool_t locked;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, restart ?
               "  make call keeps the lock and restarts a failed STUN "
               "resolution" : outer_lock ?
               "  make call keeps the lock its caller holds while it waits "
               "for STUN" :
               "  worker takes the lock while make call waits for STUN"));

    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    status = th_stun_start2(0, !restart);
    if (status != PJ_SUCCESS) {
        rc = err_base;
        goto on_return;
    }

    g_th.worker_locked = PJ_FALSE;
    g_th.probe_stop = PJ_FALSE;
    g_th.probe_failed = PJ_FALSE;
    status = pjsua_schedule_timer2(&th_lock_probe_cb, NULL, 10);
    if (status != PJ_SUCCESS) {
        rc = err_base - 1;
        goto on_return;
    }

    /* As from a pjsua callback, e.g. on_reg_state(): only make call's own
     * lock may be released
     */
    if (outer_lock)
        PJSUA_LOCK();
    status = th_make_call(&g_th.caller);
    if (outer_lock)
        PJSUA_UNLOCK();
    locked = g_th.worker_locked;

    if (locked == outer_lock || g_th.probe_failed) {
        PJ_LOG(1, (THIS_FILE, "    the worker %s the lock while make call "
                   "waited", locked ? "got" : "didn't get"));
        rc = err_base - 2;
        goto on_return;
    }
    /* With the lock kept, the resolution times out. As on master, the
     * call fails if it waited for a pending resolution, and goes on with
     * stun_ignore_failure if it started the resolution itself.
     */
    expected = (outer_lock && !restart) ? PJ_ETIMEDOUT : PJ_SUCCESS;
    if (status != expected) {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d", status));
        rc = err_base - 3;
        goto on_return;
    }
    if (expected == PJ_SUCCESS &&
        !th_wait(&th_calls_confirmed, TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 4;
        goto on_return;
    }

on_return:
    /* Stop the probe if it's still rescheduling itself */
    g_th.probe_stop = PJ_TRUE;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 5;
    th_end_calls();
    return rc;
}


/* Makes a call on the worker with the established call's dialog held, as
 * on_call_transferred() does for a REFER
 */
static void th_make_call_dlg_cb(void *user_data)
{
    PJ_UNUSED_ARG(user_data);

    pjsip_dlg_inc_lock(g_th.held_dlg);
    g_th.cb_call_status = th_make_call(&g_th.cb_call);
    pjsip_dlg_dec_lock(g_th.held_dlg);
    g_th.cb_call_done = PJ_TRUE;
}

/* Redials from the DISCONNECTED of the established call, as an app does */
static void th_on_call_state(pjsua_call_id call_id, pjsip_event *e)
{
    PJ_UNUSED_ARG(e);

    if (g_th.rep_check_armed && call_id == g_th.caller) {
        pjsua_call_info ci;
        pj_time_val t0, now;
        unsigned held = 0;

        /* Called with the dialog held: let the INVITE with Replaces be
         * sent, give the worker time to check it, holding the PJSUA lock
         * for a while if it waits there for the dialog, and take that lock.
         */
        g_th.rep_check_armed = PJ_FALSE;
        g_th.rep_send = PJ_TRUE;
        /* Limited by time, as the sleeps may take much longer on a busy host */
        pj_gettickcount(&t0);
        do {
            if (pjsua_var.mutex_owner == pjsua_var.thread[0])
                ++held;
            else
                held = 0;
            pj_thread_sleep(10);
            pj_gettickcount(&now);
            PJ_TIME_VAL_SUB(now, t0);
        } while (held < 20 && PJ_TIME_VAL_MSEC(now) < 2000);
        pjsua_call_get_info(call_id, &ci);
        g_th.rep_held_done = PJ_TRUE;
    }

    if (call_id == g_th.state_call)
        ++g_th.state_cnt;
    if (call_id == g_th.rep_call || call_id == g_th.rep_uas ||
        (g_th.rep_owner_armed && call_id == g_th.caller))
    {
        pjsua_call_info ci;

        if (pjsua_call_get_info(call_id, &ci) == PJ_SUCCESS &&
            ci.state == PJSIP_INV_STATE_DISCONNECTED)
        {
            if (call_id == g_th.rep_call)
                g_th.rep_code = ci.last_status;
            if (call_id == g_th.rep_uas) {
                g_th.rep_uas_data = pjsua_call_get_user_data(call_id);
                g_th.rep_uas_ended = PJ_TRUE;
            }
            if (g_th.rep_owner_armed && call_id == g_th.caller) {
                /* The application deletes the Call */
                g_th.rep_owner_armed = PJ_FALSE;
                pjsua_call_detach_disconnected_owner(call_id,
                                                     &g_th.rep_owner);
                pjsua_call_release_owner(call_id, &g_th.rep_owner);
            }
        }
    }
    if (g_th.redial_armed && call_id == g_th.caller) {
        g_th.redial_armed = PJ_FALSE;
        g_th.cb_call_status = th_make_call(&g_th.cb_call);
        g_th.cb_call_done = PJ_TRUE;
    }
}

/* An app thread hangs up the established call: on_call_state() runs here
 * with its dialog held
 */
static int th_hangup_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    pjsua_call_hangup(g_th.caller, 0, NULL, NULL);
    return 0;
}

static int th_make_call_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    g_th.cb_call_status = th_make_call(&g_th.cb_call);
    g_th.cb_call_done = PJ_TRUE;
    return 0;
}

static pj_bool_t th_cb_call_waiting(void)
{
    return th_make_call_waiting() != PJSUA_INVALID_ID;
}

static pj_bool_t th_cb_call_done(void)
{
    return g_th.cb_call_done;
}

/* Make call from a pjsua callback that holds another call's dialog: its
 * STUN wait must keep the PJSUA lock. Released, a thread taking the PJSUA
 * lock and then that dialog (an INVITE with Replaces) would deadlock with
 * make call's relock for the whole wait.
 * - from_hangup FALSE: on the worker, as on_call_transferred() does.
 * - from_hangup TRUE: from on_call_state(), which pjsua_call_hangup() calls
 *   on the app's thread.
 */
static int th_test_make_call_in_callback(pj_bool_t from_hangup, int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pj_bool_t scheduled = PJ_FALSE, released = PJ_FALSE;
    unsigned i;
    int rc;

    PJ_LOG(3, (THIS_FILE, from_hangup ?
               "  make call from on_call_state of an app's hangup keeps the "
               "lock while it waits for STUN" :
               "  make call from a callback holding a dialog keeps the lock "
               "while it waits for STUN"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    g_th.held_dlg = pjsua_var.calls[g_th.caller].inv->dlg;
    g_th.cb_call = PJSUA_INVALID_ID;
    g_th.cb_call_status = PJ_EUNKNOWN;
    g_th.cb_call_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "thmkcb", 1000, 1000, NULL);
    if (!pool || th_stun_start(0) != PJ_SUCCESS) {
        rc = err_base - 10;
        goto on_return;
    }
    th_watchdog_start(pool, "make call from a callback", 60000);
    if (from_hangup) {
        g_th.redial_armed = PJ_TRUE;
        if (pj_thread_create(pool, "thmkcb", &th_hangup_thread, NULL, 0, 0,
                             &thread) != PJ_SUCCESS)
        {
            g_th.redial_armed = PJ_FALSE;
            rc = err_base - 16;
            goto on_return;
        }
    } else if (pjsua_schedule_timer2(&th_make_call_dlg_cb, NULL, 10) !=
               PJ_SUCCESS)
    {
        rc = err_base - 17;
        goto on_return;
    }
    scheduled = PJ_TRUE;
    if (!th_wait(&th_cb_call_waiting, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 11;
        goto on_return;
    }

    for (i = 0; i < 30 && !released; ++i) {
        if (PJSUA_TRY_LOCK() == PJ_SUCCESS) {
            released = th_cb_call_waiting();
            PJSUA_UNLOCK();
        }
        pj_thread_sleep(10);
    }
    g_th.stun_answers = 100;
    if (released) {
        PJ_LOG(1, (THIS_FILE, "    the wait released the PJSUA lock"));
        rc = err_base - 12;
        goto on_return;
    }

    /* On an app thread the wait keeps the PJSUA lock, so if the worker
     * needs it the resolution times out, as on master
     */
    if (!th_wait(&th_cb_call_done, TEST_TIMEOUT_MSEC +
                 (from_hangup ? pjsua_stun_resolve_max_wait() : 0)))
    {
        rc = err_base - 13;
        goto on_return;
    }
    if (g_th.cb_call_status != PJ_SUCCESS &&
        !(from_hangup && g_th.cb_call_status == PJ_ETIMEDOUT))
    {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d",
                   g_th.cb_call_status));
        rc = err_base - 14;
        goto on_return;
    }

on_return:
    if (scheduled && !g_th.cb_call_done) {
        g_th.stun_answers = 100;
        if (!th_wait(&th_cb_call_done, 3 * TEST_TIMEOUT_MSEC))
            PJ_LOG(2, (THIS_FILE, "    make call callback not done"));
    }
    g_th.redial_armed = PJ_FALSE;
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    if (pool)
        pj_pool_release(pool);
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 15;
    th_end_calls();
    return rc;
}

static pj_bool_t th_rep_send(void)
{
    return g_th.rep_send;
}

static pj_bool_t th_rep_held_done(void)
{
    return g_th.rep_held_done;
}

/* An INVITE with Replaces arrives while an app thread hangs up the replaced
 * call and takes the PJSUA lock in its on_call_state(), as
 * pjsua_call_get_info() does, with the dialog held: the Replaces header
 * must be checked without the PJSUA lock.
 */
static int th_test_replaces_check_dlg_held(int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  INVITE with Replaces while the replaced call "
               "is hung up with its dialog held"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    th_save_replaced_dlg_id(g_th.caller);
    g_th.rep_send = PJ_FALSE;
    g_th.rep_held_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "threpchk", 1000, 1000,
                          NULL);
    if (!pool) {
        rc = err_base - 10;
        goto on_return;
    }
    th_watchdog_start(pool, "Replaces check with the dialog held", 30000);
    g_th.rep_check_armed = PJ_TRUE;
    if (pj_thread_create(pool, "threpchk", &th_hangup_thread, NULL, 0, 0,
                         &thread) != PJ_SUCCESS)
    {
        rc = err_base - 11;
        goto on_return;
    }
    if (!th_wait(&th_rep_send, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 12;
        goto on_return;
    }
    if (th_send_replacing_call(PJ_TRUE) != PJ_SUCCESS) {
        rc = err_base - 13;
        goto on_return;
    }
    if (!th_wait(&th_rep_held_done, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    on_call_state() didn't get the lock"));
        rc = err_base - 14;
        goto on_return;
    }
    if (!th_wait(&th_rep_call_ended, TEST_TIMEOUT_MSEC) ||
        (g_th.rep_code != PJSIP_SC_DECLINE &&
         g_th.rep_code != PJSIP_SC_CALL_TSX_DOES_NOT_EXIST))
    {
        PJ_LOG(1, (THIS_FILE, "    the replacing call ended with %d, "
                   "expected %d or %d", g_th.rep_code, PJSIP_SC_DECLINE,
                   PJSIP_SC_CALL_TSX_DOES_NOT_EXIST));
        rc = err_base - 15;
        goto on_return;
    }

on_return:
    g_th.rep_check_armed = PJ_FALSE;
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    if (pool)
        pj_pool_release(pool);
    g_th.rep_call = PJSUA_INVALID_ID;
    th_end_calls();
    return rc;
}

/* Handles the events next to the worker, once poll_run is set */
static int th_poll_proc(void *arg)
{
    PJ_UNUSED_ARG(arg);

    while (!g_th.poll_quit) {
        if (g_th.poll_run)
            pjsua_handle_events(10);
        else
            pj_thread_sleep(10);
    }
    return 0;
}

/* Runs on the worker with the PJSUA lock held. The other end hangs up the
 * replaced call, the callee's, and the poller handles its BYE, which holds
 * the replaced dialog and waits for the PJSUA lock.
 */
static void th_on_call_replaced(pjsua_call_id old_call_id,
                                pjsua_call_id new_call_id)
{
    unsigned i;

    PJ_UNUSED_ARG(old_call_id);

    if (!g_th.rep_answer_armed)
        return;
    g_th.rep_answer_armed = PJ_FALSE;
    g_th.rep_uas = new_call_id;

    /* The BYE waits on the UDP transport until the poller runs */
    pjsua_call_hangup(g_th.caller, 0, NULL, NULL);
    g_th.poll_run = PJ_TRUE;
    for (i = 0; i < 300; ++i) {
        if (g_th.rep_inv->state >= PJSIP_INV_STATE_DISCONNECTED)
            break;
        pj_thread_sleep(10);
    }
    pj_thread_sleep(100);
    g_th.rep_held_done = PJ_TRUE;
}

static pj_bool_t th_rep_calls_confirmed(void)
{
    return th_call_confirmed(g_th.rep_call) &&
           th_call_confirmed(g_th.rep_uas);
}

/* The replaced call's BYE is handled on another thread while the INVITE
 * with Replaces is answered: the replaced call must be ended without the
 * PJSUA lock, which that thread waits for with the replaced dialog held.
 */
static int th_test_replaces_bye_while_answering(int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *poller = NULL;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  BYE of the replaced call while the replacing "
               "call is answered"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    g_th.poll_run = PJ_FALSE;
    g_th.poll_quit = PJ_FALSE;
    g_th.rep_held_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "threpbye", 1000, 1000,
                          NULL);
    if (!pool || pj_thread_create(pool, "threpbye", &th_poll_proc, NULL, 0,
                                  0, &poller) != PJ_SUCCESS)
    {
        rc = err_base - 10;
        goto on_return;
    }
    th_watchdog_start(pool, "BYE of the replaced call while answering",
                      30000);
    /* The callee's call: the caller's account, bound to the UDP transport,
     * would give the replacing call a Contact that TCP can't reach
     */
    th_save_replaced_dlg_id(g_th.callee);
    g_th.rep_inv = pjsua_var.calls[g_th.callee].inv;
    g_th.rep_answer_armed = PJ_TRUE;
    pjsua_var.ua_cfg.cb.on_call_replaced = &th_on_call_replaced;

    /* Over TCP, so the poller reads the BYE on the UDP transport */
    if (th_send_replacing_call(PJ_TRUE) != PJ_SUCCESS) {
        rc = err_base - 11;
        goto on_return;
    }
    if (!th_wait(&th_rep_held_done, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the replacement wasn't processed"));
        rc = err_base - 12;
        goto on_return;
    }
    if (!th_wait(&th_callee_reset, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the replaced call didn't end"));
        rc = err_base - 13;
        goto on_return;
    }
    if (!th_wait(&th_rep_calls_confirmed, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the replacing call wasn't answered"));
        rc = err_base - 14;
        goto on_return;
    }

on_return:
    pjsua_var.ua_cfg.cb.on_call_replaced = NULL;
    g_th.rep_answer_armed = PJ_FALSE;
    if (poller) {
        g_th.poll_quit = PJ_TRUE;
        pj_thread_join(poller);
        pj_thread_destroy(poller);
    }
    th_watchdog_stop();
    if (pool)
        pj_pool_release(pool);
    g_th.rep_call = PJSUA_INVALID_ID;
    g_th.rep_uas = PJSUA_INVALID_ID;
    th_end_calls();
    return rc;
}

#if PJ_HAS_SEMAPHORE
/* Clears the owner as pjsua_call_release_owner() does, once the worker has
 * had time to block on the mutex that guards it. Nothing tells when it does:
 * if it takes longer, the test misses a stale owner, but it can't fail
 * without one.
 */
static int th_own_release_thread(void *arg)
{
    PJ_UNUSED_ARG(arg);

    pj_sem_wait(g_th.own_start);
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    pj_sem_post(g_th.own_held);
    pj_thread_sleep(300);
    pjsua_var.calls[g_th.own_parent].user_data = NULL;
    pj_sem_post(g_th.own_done);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    return 0;
}

/* Called right before the library passes on the user data */
static void th_own_on_pass(void)
{
    if (g_th.own_armed) {
        g_th.own_armed = PJ_FALSE;
        pj_sem_post(g_th.own_start);
        pj_sem_wait(g_th.own_held);
    }
}

static void th_own_on_replace_request2(pjsua_call_id call_id,
                                       pjsip_rx_data *rdata,
                                       int *st_code,
                                       pj_str_t *st_text,
                                       pjsua_call_setting *opt)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(st_code);
    PJ_UNUSED_ARG(st_text);
    PJ_UNUSED_ARG(opt);
    th_own_on_pass();
}

static void th_own_on_transfer_request(pjsua_call_id call_id,
                                       const pj_str_t *dst,
                                       pjsip_status_code *code)
{
    PJ_UNUSED_ARG(call_id);
    PJ_UNUSED_ARG(dst);
    PJ_UNUSED_ARG(code);
    th_own_on_pass();
}

/* Both ends of the new call are confirmed */
static pj_bool_t th_own_new_call_confirmed(void)
{
    unsigned i, cnt = 0;

    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if ((int)i != g_th.caller && (int)i != g_th.callee &&
            pjsua_call_is_active(i) && th_call_confirmed(i))
        {
            ++cnt;
        }
    }
    return cnt == 2;
}

/* A call that replaces another, or is made for its transfer, gets its user
 * data, but not when the owner is deleted meanwhile: the call would keep a
 * pointer to the deleted owner.
 */
static int th_test_inherit_owner(pj_bool_t transfer, pj_bool_t release,
                                 int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pj_str_t dst = pj_str(g_th.callee_uri);
    pj_status_t status;
    unsigned i, cnt = 0;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  %s call gets the user data%s",
               transfer ? "transferred" : "replacing",
               release ? ", its owner is deleted meanwhile" : ""));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    g_th.own_parent = transfer ? g_th.caller : g_th.callee;
    pjsua_call_set_user_data(g_th.own_parent, &g_th.rep_owner);

    if (release) {
        pool = pj_pool_create(&caching_pool.factory, "thown", 1000, 1000,
                              NULL);
        if (!pool ||
            pj_sem_create(pool, "thown", 0, 2, &g_th.own_start) ||
            pj_sem_create(pool, "thown", 0, 1, &g_th.own_held) ||
            pj_sem_create(pool, "thown", 0, 1, &g_th.own_done) ||
            pj_thread_create(pool, "thown", &th_own_release_thread, NULL,
                             0, 0, &thread) != PJ_SUCCESS)
        {
            rc = err_base - 2;
            goto on_return;
        }
        g_th.own_armed = PJ_TRUE;
    }

    if (transfer) {
        pjsua_var.ua_cfg.cb.on_call_transfer_request =
                                                &th_own_on_transfer_request;
        status = pjsua_call_xfer(g_th.callee, &dst, NULL);
    } else {
        pjsua_var.ua_cfg.cb.on_call_replace_request2 =
                                                &th_own_on_replace_request2;
        th_save_replaced_dlg_id(g_th.callee);
        status = th_send_replacing_call(PJ_TRUE);
    }
    if (status != PJ_SUCCESS) {
        rc = err_base - 3;
        goto on_return;
    }
    if (!th_wait(&th_own_new_call_confirmed, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the new call wasn't confirmed"));
        rc = err_base - 4;
        goto on_return;
    }
    if (release && pj_sem_trywait(g_th.own_done) != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    the owner wasn't deleted meanwhile"));
        rc = err_base - 5;
        goto on_return;
    }

    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if ((int)i != g_th.own_parent &&
            pjsua_call_get_user_data(i) == &g_th.rep_owner)
        {
            ++cnt;
        }
    }
    if (cnt != (release ? 0U : 1U)) {
        PJ_LOG(1, (THIS_FILE, "    %u new call(s) with the owner, expected "
                   "%d", cnt, release ? 0 : 1));
        rc = err_base - 6;
    }

on_return:
    if (thread) {
        pj_sem_post(g_th.own_start);
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    g_th.own_armed = PJ_FALSE;
    if (g_th.own_start)
        pj_sem_destroy(g_th.own_start);
    if (g_th.own_held)
        pj_sem_destroy(g_th.own_held);
    if (g_th.own_done)
        pj_sem_destroy(g_th.own_done);
    g_th.own_start = g_th.own_held = g_th.own_done = NULL;
    if (pool)
        pj_pool_release(pool);
    pjsua_var.ua_cfg.cb.on_call_transfer_request = NULL;
    pjsua_var.ua_cfg.cb.on_call_replace_request2 = NULL;
    g_th.rep_call = PJSUA_INVALID_ID;
    th_end_calls();
    return rc;
}
#endif  /* PJ_HAS_SEMAPHORE */

/* Final responses to the INVITEs sent by th_send_invite() */
static void th_invite_tsx_cb(void *token, pjsip_event *e)
{
    int *code = (int*)token;

    if (e->type != PJSIP_EVENT_TSX_STATE)
        return;
    if (code == &g_th.rep2_code &&
        e->body.tsx_state.type == PJSIP_EVENT_RX_MSG)
    {
        const pjsip_msg *msg = e->body.tsx_state.src.rdata->msg_info.msg;

        g_th.rep2_retry_after =
                pjsip_msg_find_hdr(msg, PJSIP_H_RETRY_AFTER, NULL) != NULL;
    }
    *code = e->body.tsx_state.tsx->status_code;
}

static pj_bool_t th_wait_call_ended(void)
{
    return g_th.wait_code != 0;
}

static pj_bool_t th_rep2_answered(void)
{
    return g_th.rep2_code != 0;
}

/* An INVITE sent with pjsip only, as pjsua can't make a call while the
 * worker holds its lock, and without media of its own: over UDP with
 * Replaces for the saved dialog, or over TCP with an offer
 */
static pj_status_t th_send_invite(pj_bool_t replaces, int *code)
{
    static const char sdp[] = "v=0\r\n"
                              "o=- 0 0 IN IP4 127.0.0.1\r\n"
                              "s=-\r\n"
                              "c=IN IP4 127.0.0.1\r\n"
                              "t=0 0\r\n"
                              "m=audio 4000 RTP/AVP 0\r\n";
    pjsip_endpoint *endpt = pjsua_get_pjsip_endpt();
    pj_str_t from = pj_str("<sip:th-sender@127.0.0.1>");
    pj_str_t target;
    char uri_buf[80];
    pjsip_tx_data *tdata;
    pj_status_t status;

    if (replaces) {
        target = pj_str(g_th.callee_uri);
    } else {
        pj_ansi_snprintf(uri_buf, sizeof(uri_buf),
                         "sip:%s@127.0.0.1:%u;transport=tcp", TH_CALLEE_USER,
                         g_th.tcp_port);
        target = pj_str(uri_buf);
    }
    status = pjsip_endpt_create_request(endpt, &pjsip_invite_method, &target,
                                        &from, &target, &from, NULL, -1,
                                        NULL, &tdata);
    if (status != PJ_SUCCESS)
        return status;

    if (replaces) {
        pj_str_t hname = pj_str("Replaces");
        pj_str_t hvalue;
        char hval_buf[512];
        pjsip_generic_string_hdr *hdr;

        pj_ansi_snprintf(hval_buf, sizeof(hval_buf),
                         "%.*s;to-tag=%.*s;from-tag=%.*s",
                         (int)g_th.rep_dlg_id[0].slen, g_th.rep_dlg_id[0].ptr,
                         (int)g_th.rep_dlg_id[1].slen, g_th.rep_dlg_id[1].ptr,
                         (int)g_th.rep_dlg_id[2].slen, g_th.rep_dlg_id[2].ptr);
        hvalue = pj_str(hval_buf);
        hdr = pjsip_generic_string_hdr_create(tdata->pool, &hname, &hvalue);
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)hdr);
        g_th.rep2_retry_after = PJ_FALSE;
    } else {
        pj_str_t type = pj_str("application");
        pj_str_t subtype = pj_str("sdp");
        pj_str_t text = pj_str((char*)sdp);

        tdata->msg->body = pjsip_msg_body_create(tdata->pool, &type,
                                                 &subtype, &text);
    }

    *code = 0;
    return pjsip_endpt_send_request(endpt, tdata, -1, code,
                                    &th_invite_tsx_cb);
}

/* As th_test_replaces_check_dlg_held(), while the worker waits for STUN
 * for another incoming call and keeps the PJSUA lock meanwhile: the INVITE
 * with Replaces that it handles in that wait mustn't wait for the dialog.
 */
static int th_test_replaces_in_locked_wait(int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  INVITE with Replaces handled in a STUN wait "
               "that keeps the PJSUA lock"));

    rc = th_establish_call(err_base);
    if (rc != 0)
        goto on_return;

    /* The call that waits goes to the callee's account, with STUN for its
     * media as by default: it retries the failed resolution, with a server
     * that doesn't answer yet. Answered with 486, which ends it once the
     * wait is over.
     */
    if (acc_set_media_stun(g_th.callee_acc, PJSUA_STUN_RETRY_ON_FAILURE) !=
            PJ_SUCCESS ||
        th_stun_start2(0, PJ_FALSE) != PJ_SUCCESS)
    {
        rc = err_base - 10;
        goto on_return;
    }
    g_th.answer_code = PJSIP_SC_BUSY_HERE;

    th_save_replaced_dlg_id(g_th.caller);
    g_th.rep_send = PJ_FALSE;
    g_th.rep_held_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "threpwt", 1000, 1000,
                          NULL);
    if (!pool) {
        rc = err_base - 11;
        goto on_return;
    }
    th_watchdog_start(pool, "Replaces in a wait with the PJSUA lock", 30000);

    /* An app thread hangs up the call, with its dialog held in
     * on_call_state() until it gets the PJSUA lock
     */
    g_th.rep_check_armed = PJ_TRUE;
    if (pj_thread_create(pool, "threpwt", &th_hangup_thread, NULL, 0, 0,
                         &thread) != PJ_SUCCESS)
    {
        rc = err_base - 12;
        goto on_return;
    }
    if (!th_wait(&th_rep_send, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 13;
        goto on_return;
    }

    /* Over TCP, so that the worker can still receive on UDP while it
     * waits
     */
    if (th_send_invite(PJ_FALSE, &g_th.wait_code) != PJ_SUCCESS) {
        rc = err_base - 14;
        goto on_return;
    }
    if (!th_wait(&th_replacing_call_waiting, TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    the call didn't wait for STUN"));
        rc = err_base - 15;
        goto on_return;
    }

    if (th_send_invite(PJ_TRUE, &g_th.rep2_code) != PJ_SUCCESS) {
        rc = err_base - 16;
        goto on_return;
    }
    if (!th_wait(&th_rep2_answered, TEST_TIMEOUT_MSEC) ||
        g_th.rep2_code != PJSIP_SC_INTERNAL_SERVER_ERROR ||
        !g_th.rep2_retry_after)
    {
        PJ_LOG(1, (THIS_FILE, "    the INVITE with Replaces got %d (with "
                   "Retry-After: %d), expected 500 with Retry-After",
                   g_th.rep2_code, g_th.rep2_retry_after));
        rc = err_base - 17;
        goto on_return;
    }

    /* Let the wait end */
    g_th.stun_answers = 10;
    if (!th_wait(&th_rep_held_done, 2 * TEST_TIMEOUT_MSEC)) {
        PJ_LOG(1, (THIS_FILE, "    on_call_state() didn't get the lock"));
        rc = err_base - 18;
        goto on_return;
    }
    if (!th_wait(&th_wait_call_ended, 2 * TEST_TIMEOUT_MSEC) ||
        g_th.wait_code != PJSIP_SC_BUSY_HERE)
    {
        PJ_LOG(1, (THIS_FILE, "    the waiting call ended with %d, "
                   "expected %d", g_th.wait_code, PJSIP_SC_BUSY_HERE));
        rc = err_base - 19;
        goto on_return;
    }

on_return:
    g_th.rep_check_armed = PJ_FALSE;
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    if (pool)
        pj_pool_release(pool);
    g_th.answer_code = 0;
    g_th.rep_uas = PJSUA_INVALID_ID;
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 20;
    th_end_calls();
    if (acc_set_media_stun(g_th.callee_acc, PJSUA_STUN_USE_DISABLED) !=
            PJ_SUCCESS && rc == 0)
    {
        rc = err_base - 21;
    }
    return rc;
}

static pjsua_call_id th_noinv_call;

static pj_bool_t th_noinv_call_freed(void)
{
    return pjsua_var.calls[th_noinv_call].inv == NULL &&
           pjsua_var.calls[th_noinv_call].async_call.dlg == NULL;
}

/* The call APIs that need an INVITE session refuse a call that has none yet:
 * one that make call is creating while its STUN wait has released the locks,
 * or one whose ICE transport is still gathering candidates. Without the
 * refusal each of them dereferences the NULL INVITE session. Hold, re-INVITE
 * and UPDATE aren't listed: the pending media init refuses them anyway.
 */
static int th_test_api_without_inv(pj_bool_t ice, int err_base)
{
    pj_str_t method = pj_str("INFO");
    pj_str_t dest = pj_str(g_th.callee_uri);
    pj_str_t text = pj_str("hello");
    pj_status_t st[7];
    pj_bool_t acc_modified = PJ_FALSE;
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pjsua_call_id call_id;
    pj_status_t status;
    unsigned i;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  call APIs refuse a call without INVITE session "
               "(%s)", ice ? "ICE gathering" : "make call waits for STUN"));

    g_th.caller = g_th.callee = PJSUA_INVALID_ID;
    g_th.cb_call = PJSUA_INVALID_ID;
    g_th.cb_call_status = PJ_EUNKNOWN;
    g_th.cb_call_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "thnoinv", 1000, 1000, NULL);
    if (!pool) {
        rc = err_base;
        goto on_return;
    }
    th_watchdog_start(pool, "call APIs without INVITE session", 60000);

    if (ice) {
        /* The server answers the resolution, then the ICE gathering goes
         * unanswered, so make call returns with the media pending.
         */
        if (acc_set_ice(g_th.caller_acc, PJ_TRUE) != PJ_SUCCESS) {
            rc = err_base - 1;
            goto on_return;
        }
        acc_modified = PJ_TRUE;
        if (th_stun_start(1) != PJ_SUCCESS ||
            !th_wait(&th_stun_resolved, TEST_TIMEOUT_MSEC) ||
            pjsua_var.stun_status != PJ_SUCCESS)
        {
            rc = err_base - 2;
            goto on_return;
        }
        status = th_make_call(&g_th.caller);
        if (status != PJ_SUCCESS ||
            !th_wait(&th_caller_ice_pending, TEST_TIMEOUT_MSEC))
        {
            PJ_LOG(1, (THIS_FILE, "    make call: status %d", status));
            rc = err_base - 3;
            goto on_return;
        }
        call_id = g_th.caller;
    } else {
        if (th_stun_start(0) != PJ_SUCCESS) {
            rc = err_base - 2;
            goto on_return;
        }
        if (pj_thread_create(pool, "thnoinv", &th_make_call_thread, NULL,
                             0, 0, &thread) != PJ_SUCCESS ||
            !th_wait(&th_cb_call_waiting, TEST_TIMEOUT_MSEC))
        {
            rc = err_base - 3;
            goto on_return;
        }
        call_id = th_make_call_waiting();
    }
    if (call_id == PJSUA_INVALID_ID || pjsua_var.calls[call_id].inv) {
        rc = err_base - 4;
        goto on_return;
    }

    st[0] = pjsua_call_send_request(call_id, &method, NULL);
    st[1] = pjsua_call_xfer(call_id, &dest, NULL);
    st[2] = pjsua_call_send_im(call_id, NULL, &text, NULL, NULL);
    st[3] = pjsua_call_send_typing_ind(call_id, PJ_TRUE, NULL);
    st[4] = pjsua_call_process_redirect(call_id, PJSIP_REDIRECT_REJECT);
    st[5] = pjsua_call_answer(call_id, 200, NULL, NULL);
    st[6] = pjsua_call_answer_with_sdp(call_id, NULL, NULL, 200, NULL, NULL);
    for (i = 0; i < PJ_ARRAY_SIZE(st); ++i) {
        if (st[i] != PJ_EINVALIDOP) {
            PJ_LOG(1, (THIS_FILE, "    API %u: status %d", i, st[i]));
            rc = err_base - 5;
            goto on_return;
        }
    }

    if (pjsua_call_hangup(call_id, 0, NULL, NULL) != PJ_SUCCESS) {
        rc = err_base - 6;
        goto on_return;
    }
    if (!ice && (!th_wait(&th_cb_call_done, TEST_TIMEOUT_MSEC) ||
                 g_th.cb_call_status != PJ_ECANCELLED))
    {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d",
                   g_th.cb_call_status));
        rc = err_base - 7;
        goto on_return;
    }
    /* With ICE, the slot is freed once the gathering times out */
    th_noinv_call = call_id;
    if (!th_wait(&th_noinv_call_freed, 3 * TEST_TIMEOUT_MSEC)) {
        rc = err_base - 8;
        goto on_return;
    }

on_return:
    if (thread) {
        if (!g_th.cb_call_done)
            g_th.stun_answers = 100;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    if (pool)
        pj_pool_release(pool);
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 9;
    th_end_calls();
    if (acc_modified && acc_set_ice(g_th.caller_acc, PJ_FALSE) != PJ_SUCCESS &&
        rc == 0)
    {
        rc = err_base - 10;
    }
    return rc;
}

/* Hangup of the call that make call is creating, while its STUN wait has
 * released the locks: make call gives up with PJ_ECANCELLED, and the call
 * is reported disconnected once.
 */
static int th_test_hangup_own_make_call(int err_base)
{
    pj_pool_t *pool = NULL;
    pj_thread_t *thread = NULL;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  hangup of the call make call creates while it "
               "waits for STUN"));

    g_th.cb_call = PJSUA_INVALID_ID;
    g_th.cb_call_status = PJ_EUNKNOWN;
    g_th.cb_call_done = PJ_FALSE;
    pool = pj_pool_create(&caching_pool.factory, "thmkhup", 1000, 1000, NULL);
    if (!pool || th_stun_start(0) != PJ_SUCCESS) {
        rc = err_base;
        goto on_return;
    }
    th_watchdog_start(pool, "hangup of make call's call", 60000);
    if (pj_thread_create(pool, "thmkhup", &th_make_call_thread, NULL, 0, 0,
                         &thread) != PJ_SUCCESS)
    {
        rc = err_base - 1;
        goto on_return;
    }
    if (!th_wait(&th_cb_call_waiting, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 2;
        goto on_return;
    }

    g_th.state_cnt = 0;
    g_th.state_call = th_make_call_waiting();
    if (g_th.state_call == PJSUA_INVALID_ID) {
        rc = err_base - 9;
        goto on_return;
    }
    status = pjsua_call_hangup(g_th.state_call, 0, NULL, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "    the hangup failed (%d)", status));
        rc = err_base - 3;
        goto on_return;
    }
    if (!th_wait(&th_cb_call_done, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 4;
        goto on_return;
    }
    if (g_th.cb_call_status != PJ_ECANCELLED) {
        PJ_LOG(1, (THIS_FILE, "    make call: status %d",
                   g_th.cb_call_status));
        rc = err_base - 5;
        goto on_return;
    }
    if (!th_wait(&th_no_calls, TEST_TIMEOUT_MSEC)) {
        rc = err_base - 6;
        goto on_return;
    }
    if (g_th.state_cnt != 1) {
        PJ_LOG(1, (THIS_FILE, "    %u on_call_state calls", g_th.state_cnt));
        rc = err_base - 7;
        goto on_return;
    }

on_return:
    if (thread) {
        if (!g_th.cb_call_done)
            g_th.stun_answers = 100;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    th_watchdog_stop();
    g_th.state_call = PJSUA_INVALID_ID;
    if (pool)
        pj_pool_release(pool);
    if (!th_stun_stop() && rc == 0)
        rc = err_base - 8;
    th_end_calls();
    return rc;
}

/* pjsua_destroy() while an app thread waits with the locks released:
 * destroy must wait for it instead of freeing the endpoint under it.
 * - The mapped address query can't be cut short.
 * - The resolution wait must end on its own once the library is closing:
 *   with PJSUA_DESTROY_NO_TX_MSG no hangup ends it.
 * - With ICE and PJSUA_DESTROY_NO_TX_MSG nothing resets the call, so the
 *   ICE wait must end on its own once the library is closing.
 * This destroys pjsua.
 */
enum th_destroy_point
{
    TH_DESTROY_MAPPED_ADDR,
    TH_DESTROY_RESOLUTION,
    TH_DESTROY_ICE_NO_TX
};

static int th_test_destroy_during_wait(enum th_destroy_point point,
                                       int err_base)
{
    static const char *names[] = {
        "pjsua_destroy() during the STUN mapped address",
        "pjsua_destroy2(NO_TX_MSG) during the STUN resolution",
        "pjsua_destroy2(NO_TX_MSG) during the ICE candidate" };
    pj_bool_t ice_no_tx = (point == TH_DESTROY_ICE_NO_TX);
    pj_time_val destroy_start;
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    pj_status_t status;
    int rc;

    PJ_LOG(3, (THIS_FILE, "  %s wait of a re-INVITE", names[point]));

    pool = pj_pool_create(&caching_pool.factory, "thdestroy", 1000, 1000,
                          NULL);
    if (!pool) {
        pjsua_destroy();
        return err_base;
    }

    rc = th_establish_call(err_base - 1);
    if (rc != 0)
        goto on_return;

    if (ice_no_tx) {
        if (acc_set_ice(g_th.caller_acc, PJ_TRUE) != PJ_SUCCESS) {
            rc = err_base - 15;
            goto on_return;
        }
    }

    /* The server answers the resolution, then the queries go unanswered;
     * or it stays silent, so the re-INVITE waits for the resolution.
     */
    status = th_stun_start(point == TH_DESTROY_RESOLUTION ? 0 : 1);
    if (status != PJ_SUCCESS) {
        rc = err_base - 10;
        goto on_return;
    }
    if (point != TH_DESTROY_RESOLUTION &&
        (!th_wait(&th_stun_resolved, TEST_TIMEOUT_MSEC) ||
         pjsua_var.stun_status != PJ_SUCCESS))
    {
        rc = err_base - 14;
        goto on_return;
    }

    g_th.reinvite_done = PJ_FALSE;
    status = pj_thread_create(pool, "threinv", &th_reinvite_thread, NULL, 0,
                              0, &thread);
    if (status != PJ_SUCCESS) {
        rc = err_base - 11;
        goto on_return;
    }
    if (!th_wait(ice_no_tx ? &th_caller_ice_pending : &th_caller_waiting,
                 TEST_TIMEOUT_MSEC))
    {
        rc = err_base - 12;
        goto on_return;
    }

on_return:
    pj_gettickcount(&destroy_start);
    pjsua_destroy2(point != TH_DESTROY_MAPPED_ADDR ? PJSUA_DESTROY_NO_TX_MSG :
                                                     0);
    if (thread) {
        pj_thread_join(thread);
        pj_thread_destroy(thread);
        if (rc == 0 && g_th.reinvite_status != PJ_ECANCELLED) {
            PJ_LOG(1, (THIS_FILE, "    re-INVITE expected PJ_ECANCELLED, "
                       "got %d", g_th.reinvite_status));
            rc = err_base - 13;
        }
        /* The resolution wait ends on CLOSING, not with the resolution
         * (about 8 s); the margin is wide for slow runners.
         */
        if (rc == 0 && point == TH_DESTROY_RESOLUTION) {
            pj_time_val elapsed = g_th.reinvite_end;

            PJ_TIME_VAL_SUB(elapsed, destroy_start);
            if (PJ_TIME_VAL_MSEC(elapsed) > 5000) {
                PJ_LOG(1, (THIS_FILE, "    the wait went on until the "
                           "resolution ended"));
                rc = err_base - 16;
            }
        }
    }
    th_stun_server_stop();
    pj_pool_release(pool);
    return rc;
}

/* Create and start pjsua for the tests with a worker thread */
static pj_status_t th_init(void)
{
    pjsua_config            ua_cfg;
    pjsua_logging_config    log_cfg;
    pjsua_media_config      media_cfg;
    pjsua_transport_config  tp_cfg;
    pjsua_transport_id      tp_id;
    pjsua_transport_info    ti;
    pjsua_acc_config        acc_cfg;
    char                    acc_id[80];
    pj_status_t             status;

    pj_bzero(&g_th, sizeof(g_th));
    g_th.stun_sock = PJ_INVALID_SOCKET;
    g_th.state_call = PJSUA_INVALID_ID;
    g_th.rep_call = PJSUA_INVALID_ID;
    g_th.rep_uas = PJSUA_INVALID_ID;

    status = pjsua_create();
    if (status != PJ_SUCCESS)
        return status;

    pjsua_config_default(&ua_cfg);
    ua_cfg.cb.on_incoming_call = &th_on_incoming_call;
    ua_cfg.cb.on_ip_change_progress = &th_on_ip_change_progress;
    ua_cfg.cb.on_transport_state = &th_on_transport_state;
    ua_cfg.cb.on_call_state = &th_on_call_state;
    ua_cfg.thread_cnt = 1;
    ua_cfg.nat_type_in_sdp = 0;
    ua_cfg.require_100rel = PJSUA_100REL_NOT_USED;
    ua_cfg.use_timer = PJSUA_SIP_TIMER_INACTIVE;
    ua_cfg.use_srtp = PJMEDIA_SRTP_DISABLED;

    pjsua_logging_config_default(&log_cfg);
    log_cfg.level = 3;
    log_cfg.console_level = 3;

    pjsua_media_config_default(&media_cfg);
    media_cfg.no_vad = PJ_TRUE;
    media_cfg.enable_ice = PJ_FALSE;

    status = pjsua_init(&ua_cfg, &log_cfg, &media_cfg);
    if (status == PJ_SUCCESS) {
        pjsua_transport_config_default(&tp_cfg);
        status = pjsua_transport_create(PJSIP_TRANSPORT_UDP, &tp_cfg,
                                        &tp_id);
    }
    if (status == PJ_SUCCESS)
        status = pjsua_start();
    if (status == PJ_SUCCESS)
        status = pjsua_set_null_snd_dev();
    if (status == PJ_SUCCESS)
        status = pjsua_acc_add_local(tp_id, PJ_TRUE, &g_th.caller_acc);
    if (status == PJ_SUCCESS)
        status = pjsua_transport_get_info(tp_id, &ti);
    if (status == PJ_SUCCESS) {
        /* The callee doesn't use STUN, only the caller waits */
        pj_ansi_snprintf(acc_id, sizeof(acc_id), "sip:%s@127.0.0.1:%u",
                         TH_CALLEE_USER,
                         (unsigned)pj_sockaddr_get_port(&ti.local_addr));
        pj_ansi_strxcpy(g_th.callee_uri, acc_id, sizeof(g_th.callee_uri));
        pjsua_acc_config_default(&acc_cfg);
        acc_cfg.id = pj_str(acc_id);
        acc_cfg.register_on_acc_add = PJ_FALSE;
        acc_cfg.media_stun_use = PJSUA_STUN_USE_DISABLED;
        /* Only the caller's account re-INVITEs on IP change */
        acc_cfg.ip_change_cfg.reinvite_flags = 0;
        status = pjsua_acc_add(&acc_cfg, PJ_FALSE, &g_th.callee_acc);
    }
    if (status == PJ_SUCCESS) {
        pjsua_transport_info tcp_ti;

        pjsua_transport_config_default(&tp_cfg);
        status = pjsua_transport_create(PJSIP_TRANSPORT_TCP, &tp_cfg,
                                        &g_th.tcp_tp);
        if (status == PJ_SUCCESS)
            status = pjsua_transport_get_info(g_th.tcp_tp, &tcp_ti);
        if (status == PJ_SUCCESS)
            g_th.tcp_port = pj_sockaddr_get_port(&tcp_ti.local_addr);
    }
    if (status == PJ_SUCCESS) {
        /* Registers to this pjsua over TCP, which doesn't answer; the
         * pending REGISTER is enough for the IP change to shut the
         * transport down.
         */
        char reg_uri[64];

        pj_ansi_snprintf(acc_id, sizeof(acc_id),
                         "sip:stun-wait-tcp@127.0.0.1:%u;transport=tcp",
                         g_th.tcp_port);
        pj_ansi_snprintf(reg_uri, sizeof(reg_uri),
                         "sip:127.0.0.1:%u;transport=tcp", g_th.tcp_port);
        pjsua_acc_config_default(&acc_cfg);
        acc_cfg.id = pj_str(acc_id);
        acc_cfg.reg_uri = pj_str(reg_uri);
        acc_cfg.transport_id = g_th.tcp_tp;
        acc_cfg.allow_contact_rewrite = PJ_FALSE;
        acc_cfg.reg_retry_interval = 0;
        status = pjsua_acc_add(&acc_cfg, PJ_FALSE, &g_th.tcp_acc);
    }
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "  pjsua setup failed"));
        pjsua_destroy();
    }
    return status;
}

int pjsua_stun_wait_test(void)
{
    extern pjsip_endpoint *endpt;       /* test framework endpoint */
    pj_status_t             status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "pjsua STUN wait test with a worker thread"));

    /* See pjsua_call_test() */
    pjsip_endpt_destroy(endpt);
    endpt = NULL;

    if (th_init() != PJ_SUCCESS) {
        rc = -9601;
        goto on_restore;
    }

    rc = th_test_hangup_during_wait(TH_WAIT_RESOLUTION, -9610);
    if (rc == 0)
        rc = th_test_hangup_during_wait(TH_WAIT_RESOLUTION_ICE, -9640);
    if (rc == 0)
        rc = th_test_hangup_during_wait(TH_WAIT_MAPPED_ADDR, -9670);
    if (rc == 0)
        rc = th_test_hangup_during_wait(TH_WAIT_ICE_INIT, -9740);
    if (rc == 0)
        rc = th_test_ip_change_tcp(PJ_FALSE, PJ_FALSE, -9770);
    if (rc == 0)
        rc = th_test_ip_change_tcp(PJ_TRUE, PJ_FALSE, -9780);
    if (rc == 0)
        rc = th_test_ip_change_tcp(PJ_FALSE, PJ_TRUE, -9860);
    if (rc == 0)
        rc = th_test_tp_state_cb_reinvite(-9850);
    if (rc == 0)
        rc = th_test_hangup_other_call_during_wait(-9890);
    if (rc == 0)
        rc = th_test_make_call_during_resolution(PJ_FALSE, PJ_FALSE, -9700);
    if (rc == 0)
        rc = th_test_make_call_during_resolution(PJ_TRUE, PJ_FALSE, -9880);
    if (rc == 0)
        rc = th_test_make_call_during_resolution(PJ_TRUE, PJ_TRUE, -10060);
    if (rc == 0)
        rc = th_test_make_call_in_callback(PJ_FALSE, -9960);
    if (rc == 0)
        rc = th_test_make_call_in_callback(PJ_TRUE, -9980);
    if (rc == 0)
        rc = th_test_hangup_own_make_call(-10000);
    if (rc == 0)
        rc = th_test_api_without_inv(PJ_FALSE, -10020);
    if (rc == 0)
        rc = th_test_api_without_inv(PJ_TRUE, -10040);
    if (rc == 0)
        rc = th_test_ip_change_during_make_call(-9940);
    if (rc == 0)
        rc = th_test_ice_two_lines(-9810);
    if (rc == 0)
        rc = th_test_replaces_during_ice_init(-10100);
    if (rc == 0)
        rc = th_test_replaces_during_stun_wait(-10120);
    if (rc == 0)
        rc = th_test_replaces_check_dlg_held(-10140);
    if (rc == 0)
        rc = th_test_replaces_bye_while_answering(-10160);
    if (rc == 0)
        rc = th_test_replaces_in_locked_wait(-10180);
#if PJ_HAS_SEMAPHORE
    if (rc == 0)
        rc = th_test_inherit_owner(PJ_FALSE, PJ_FALSE, -10210);
    if (rc == 0)
        rc = th_test_inherit_owner(PJ_FALSE, PJ_TRUE, -10220);
    if (rc == 0)
        rc = th_test_inherit_owner(PJ_TRUE, PJ_FALSE, -10230);
    if (rc == 0)
        rc = th_test_inherit_owner(PJ_TRUE, PJ_TRUE, -10240);
#endif

    if (rc == 0) {
        /* Destroys pjsua */
        rc = th_test_destroy_during_wait(TH_DESTROY_MAPPED_ADDR, -9720);
    } else {
        pjsua_destroy();
    }

    /* The other destroy cases, each on a new pjsua */
    if (rc == 0) {
        if (th_init() != PJ_SUCCESS)
            rc = -9602;
        else
            rc = th_test_destroy_during_wait(TH_DESTROY_RESOLUTION, -9830);
    }
    if (rc == 0) {
        if (th_init() != PJ_SUCCESS) {
            rc = -9604;
        } else {
            rc = th_test_acc_del_during_make_call(-9920);
            pjsua_destroy();
        }
    }
    if (rc == 0) {
        if (th_init() != PJ_SUCCESS)
            rc = -9603;
        else
            rc = th_test_destroy_during_wait(TH_DESTROY_ICE_NO_TX, -9790);
    }

on_restore:
    status = pjsip_endpt_create(&caching_pool.factory, "endpt", &endpt);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(1, (THIS_FILE, status, "Error recreating endpoint"));
        return -1000;
    }
    status = pjsip_tsx_layer_init_module(endpt);
    if (status != PJ_SUCCESS)
        PJ_PERROR(1, (THIS_FILE, status, "Error re-initializing tsx layer"));

    return rc;
}

#endif  /* PJ_HAS_THREADS */
