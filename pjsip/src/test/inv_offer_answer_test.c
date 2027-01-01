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
#include <pjsip_ua.h>
#include <pjsip.h>
#include <pjmedia/errno.h>
#include <pjlib.h>

#define THIS_FILE   "inv_offer_answer_test.c"
#define TRACE_(x)   //PJ_LOG(3,x)

static char contact_buf[80];
static pj_str_t contact_uri;

static struct oa_sdp_t
{
    const char *offer;
    const char *answer;
    unsigned    pt_result;
} oa_sdp[] = 
{
    {
        /* Offer: */
        "v=0\r\n"
        "o=alice 1 1 IN IP4 host.anywhere.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.anywhere.com\r\n"
        "t=0 0\r\n"
        "m=audio 49170 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n",

        /* Answer: */
        "v=0\r\n"
        "o=bob 1 1 IN IP4 host.example.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.example.com\r\n"
        "t=0 0\r\n"
        "m=audio 49920 RTP/AVP 0\r\n"
        "a=rtpmap:0 PCMU/8000\r\n"
        "m=video 0 RTP/AVP 31\r\n",

        0
      },

      {
        /* Offer: */
        "v=0\r\n"
        "o=alice 2 2 IN IP4 host.anywhere.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.anywhere.com\r\n"
        "t=0 0\r\n"
        "m=audio 49170 RTP/AVP 8\r\n"
        "a=rtpmap:0 PCMA/8000\r\n",

        /* Answer: */
        "v=0\r\n"
        "o=bob 2 2 IN IP4 host.example.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.example.com\r\n"
        "t=0 0\r\n"
        "m=audio 49920 RTP/AVP 8\r\n"
        "a=rtpmap:0 PCMA/8000\r\n",

        8
      },

      {
        /* Offer: */
        "v=0\r\n"
        "o=alice 3 3 IN IP4 host.anywhere.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.anywhere.com\r\n"
        "t=0 0\r\n"
        "m=audio 49170 RTP/AVP 3\r\n",

        /* Answer: */
        "v=0\r\n"
        "o=bob 3 3 IN IP4 host.example.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.example.com\r\n"
        "t=0 0\r\n"
        "m=audio 49920 RTP/AVP 3\r\n",

        3
      },

      {
        /* Offer: */
        "v=0\r\n"
        "o=alice 4 4 IN IP4 host.anywhere.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.anywhere.com\r\n"
        "t=0 0\r\n"
        "m=audio 49170 RTP/AVP 4\r\n",

        /* Answer: */
        "v=0\r\n"
        "o=bob 4 4 IN IP4 host.example.com\r\n"
        "s= \r\n"
        "c=IN IP4 host.example.com\r\n"
        "t=0 0\r\n"
        "m=audio 49920 RTP/AVP 4\r\n",

        4
    }
};



typedef enum oa_t
{
    OFFERER_NONE,
    OFFERER_UAC,
    OFFERER_UAS
} oa_t;

typedef struct inv_test_param_t
{
    char       *title;
    unsigned    inv_option;
    pj_bool_t   need_established;
    unsigned    count;
    oa_t        oa[4];
    pj_bool_t   multipart_body;
    pj_bool_t   test_null_offer_reinvite;
    pj_bool_t   test_non_sdp_body_reinvite;
    pj_bool_t   test_reinvite_after_disconnect;
} inv_test_param_t;

typedef struct inv_test_t
{
    inv_test_param_t    param;
    pjsip_inv_session  *uac;
    pjsip_inv_session  *uas;

    pj_bool_t           complete;
    pj_bool_t           uas_complete,
                        uac_complete;

    unsigned            oa_index;
    unsigned            uac_update_cnt,
                        uas_update_cnt;
} inv_test_t;


/**************** GLOBALS ******************/
static inv_test_t   inv_test;
static unsigned     job_cnt;
static pj_bool_t    reject_null_offer;
static pj_bool_t    answer_reinvite_manually;
static pj_bool_t    expect_null_offer_response;
static pj_str_t     null_offer_call_id;
static pj_int32_t   null_offer_cseq;
static unsigned     null_offer_response_code;
static unsigned     null_offer_response_media_count;
static pj_bool_t    null_offer_response_has_sdp;
static unsigned    null_offer_create_offer_count;
static pj_status_t null_offer_reinvite_answer_status;

/* Set while waiting for the response to a re-INVITE sent after the call
 * has disconnected; disc_reinvite_code records that response's status.
 */
static pj_bool_t   capture_disc_reinvite;
static int         disc_reinvite_code;

typedef enum job_type
{
    SEND_OFFER,
    ESTABLISH_CALL
} job_type;

typedef struct job_t
{
    job_type        type;
    pjsip_role_e    who;
} job_t;

static job_t jobs[128];

/* Poll until the condition is met, or the time is up. Don't count polls:
 * they return early when there are events of other tests.
 */
#define WAIT_UNTIL(cond, max_msec) \
    do { \
        pj_time_val end_, now_; \
        pj_gettickcount(&end_); \
        end_.msec += (max_msec); \
        pj_time_val_normalize(&end_); \
        for (;;) { \
            if (cond) \
                break; \
            pj_gettickcount(&now_); \
            if (PJ_TIME_VAL_GTE(now_, end_)) \
                break; \
            flush_events(10); \
        } \
    } while (0)

#define MAX_WAIT_TIME           10000


/* Guards the jobs and the state in inv_test, which the callbacks change from
 * different worker threads. Not the critical section: the callbacks run with
 * the endpoint's module lock held, which another test may be waiting for
 * while in the critical section.
 */
static pj_pool_t *oa_pool;
static pj_mutex_t *oa_mutex;

/* Jobs are added by the callbacks, which may run in other threads */
static void add_job(job_type type, pjsip_role_e who)
{
    pj_mutex_lock(oa_mutex);
    pj_assert(job_cnt < PJ_ARRAY_SIZE(jobs));
    jobs[job_cnt].type = type;
    jobs[job_cnt].who = who;
    job_cnt++;
    pj_mutex_unlock(oa_mutex);
}

static pj_bool_t is_complete(void)
{
    pj_bool_t complete;

    pj_mutex_lock(oa_mutex);
    complete = inv_test.complete;
    pj_mutex_unlock(oa_mutex);

    return complete;
}

static pj_bool_t get_job(job_t *job)
{
    pj_bool_t found = PJ_FALSE;

    pj_mutex_lock(oa_mutex);
    if (job_cnt) {
        *job = jobs[0];
        pj_array_erase(jobs, sizeof(jobs[0]), job_cnt, 0);
        --job_cnt;
        found = PJ_TRUE;
    }
    pj_mutex_unlock(oa_mutex);

    return found;
}



/**************** UTILS ******************/
static pjmedia_sdp_session *create_sdp(pj_pool_t *pool, const char *body)
{
    pjmedia_sdp_session *sdp;
    pj_str_t dup;
    pj_status_t status;
    
    pj_strdup2_with_null(pool, &dup, body);
    status = pjmedia_sdp_parse(pool, dup.ptr, dup.slen, &sdp);
    pj_assert(status == PJ_SUCCESS);
    PJ_UNUSED_ARG(status);

    return sdp;
}

/**************** INVITE SESSION CALLBACKS ******************/
/* State of inv_restart_test() */
static struct restart_test_t
{
    pj_bool_t           active;
    unsigned            invite_cnt;         /* INVITEs received         */
    unsigned            update_cnt;         /* Caller's media updates   */
    unsigned            offer_cnt;          /* Offers the caller got    */
    pjsip_dialog       *callee_dlg[2];      /* Bare dialogs             */
    pjsip_tx_data      *final;              /* To the first INVITE      */
    pjsip_transaction  *callee_tsx;         /* Of the first INVITE      */
} restart;

/* What the callee has done with an INVITE when it is cancelled */
typedef enum cancel_answer
{
    CANCEL_NO_ANSWER,                   /* Nothing, it has kept the rdata   */
    CANCEL_UNSENT_ANSWER,               /* Created a 180, but not sent it   */
    CANCEL_SENT_ANSWER,                 /* Sent a 180                       */
    CANCEL_UNSENT_OK,                   /* Created a 200, but not sent it   */
    CANCEL_SENT_ANSWER_UNSENT_OK        /* The same after sending a 180     */
} cancel_answer;

/* State of inv_cancel_test() */
static struct cancel_test_t
{
    pj_bool_t           active;
    pj_bool_t           hold;           /* Callee doesn't answer            */
    cancel_answer       answer;
    pj_bool_t           set_sdp;        /* Callee sets its SDP answer       */
    pj_bool_t           no_offer;       /* re-INVITE has no SDP             */
    pj_bool_t           siprec;         /* re-INVITE has SIPREC metadata    */
    pjsip_rx_data      *rdata;          /* Kept INVITE                      */
    pjsip_tx_data      *unsent;
    pj_bool_t           received;       /* Callee has handled the INVITE    */
    int                 cancel_code;    /* Final responses                  */
    int                 inv_code;
} cancel_test;

/* State of inv_reliable_reinvite_test() */
static struct reliable_test_t
{
    pj_bool_t           active;
    pj_bool_t           no_prack;       /* Caller sends no PRACK            */
    int                 inv_code;       /* Final response                   */
} reliable_test;

static void on_rx_offer(pjsip_inv_session *inv,
                        const pjmedia_sdp_session *offer)
{
    pjmedia_sdp_session *sdp;

    PJ_UNUSED_ARG(offer);

    if (cancel_test.hold && !cancel_test.set_sdp)
        return;

    if (restart.active) {
        restart.offer_cnt++;
        return;
    }

    sdp = create_sdp(inv->dlg->pool, oa_sdp[inv_test.oa_index].answer);
    pjsip_inv_set_sdp_answer(inv, sdp);

    if (inv_test.oa_index == inv_test.param.count-1 &&
        inv_test.param.need_established) 
    {
        add_job(ESTABLISH_CALL, PJSIP_ROLE_UAS);
    }
}


static void on_create_offer(pjsip_inv_session *inv,
                            pjmedia_sdp_session **p_offer)
{
    PJ_UNUSED_ARG(inv);

    if (reject_null_offer) {
        ++null_offer_create_offer_count;
        *p_offer = NULL;
        return;
    }

    pj_assert(!"Should not happen");
}

/* Callee of inv_cancel_test(): keep an INVITE or re-INVITE unanswered */
static void cancel_hold_invite(pjsip_inv_session *inv, pjsip_rx_data *rdata)
{
    pjsip_tx_data *tdata;

    if (cancel_test.answer == CANCEL_NO_ANSWER) {
        PJ_TEST_SUCCESS(pjsip_rx_data_clone(rdata, 0, &cancel_test.rdata),
                        NULL, return);
    } else {
        PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv, rdata, 180, NULL, NULL,
                                                 &tdata),
                        NULL, return);
        if (cancel_test.answer == CANCEL_UNSENT_ANSWER) {
            cancel_test.unsent = tdata;
        } else if (cancel_test.answer == CANCEL_UNSENT_OK) {
            pjsip_tx_data_dec_ref(tdata);
        } else {
            PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv, tdata), NULL, return);
        }
        if (cancel_test.answer >= CANCEL_UNSENT_OK) {
            PJ_TEST_SUCCESS(pjsip_inv_answer(inv, 200, NULL,
                                             create_sdp(inv->dlg->pool,
                                                        oa_sdp[0].answer),
                                             &cancel_test.unsent),
                            NULL, return);
        }
    }
    if (cancel_test.siprec)
        PJ_TEST_NEQ(inv->siprec_metadata.slen, 0, "no metadata", return);
    cancel_test.received = PJ_TRUE;
}

/* Callee of inv_reliable_reinvite_test(): answer with 183 with SDP and 200 */
static void reliable_answer(pjsip_inv_session *inv, pjsip_rx_data *rdata)
{
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv, rdata, 183, NULL, NULL,
                                             &tdata),
                    NULL, return);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv, tdata), NULL, return);
    if (reliable_test.no_prack)
        return;

    /* Sent after the PRACK */
    PJ_TEST_SUCCESS(pjsip_inv_answer(inv, 200, NULL, NULL, &tdata), NULL,
                    return);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv, tdata), NULL, return);
}

static pj_status_t on_rx_reinvite(pjsip_inv_session *inv,
                                  const pjmedia_sdp_session *offer,
                                  pjsip_rx_data *rdata)
{
    pjsip_tx_data *tdata;
    pj_status_t status;

    if (reliable_test.active) {
        reliable_answer(inv, rdata);
        return PJ_SUCCESS;
    }

    if (cancel_test.hold) {
        cancel_hold_invite(inv, rdata);
        return PJ_SUCCESS;
    }

    if (!answer_reinvite_manually)
        return PJ_EINVALIDOP;

    if (offer || !pjsip_inv_has_pending_offerless_invite(inv)) {
        null_offer_reinvite_answer_status = PJ_EINVALIDOP;
        return PJ_EINVALIDOP;
    }

    status = pjsip_inv_initial_answer(inv, rdata, 100, NULL, NULL, &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_inv_send_msg(inv, tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_inv_answer(inv, 200, NULL, NULL, &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_inv_send_msg(inv, tdata);

    null_offer_reinvite_answer_status = status;
    return status;
}

static void on_tsx_state_changed(pjsip_inv_session *inv,
                                 pjsip_transaction *tsx, pjsip_event *e)
{
    pjsip_tx_data *tdata;

    if (!reliable_test.active || reliable_test.no_prack ||
        inv->state != PJSIP_INV_STATE_CONFIRMED ||
        tsx->role != PJSIP_ROLE_UAC ||
        tsx->method.id != PJSIP_INVITE_METHOD || tsx->status_code != 183 ||
        e->body.tsx_state.type != PJSIP_EVENT_RX_MSG)
    {
        return;
    }

    /* The invite session sends PRACK for the initial INVITE only */
    PJ_TEST_SUCCESS(pjsip_100rel_create_prack(inv,
                                              e->body.tsx_state.src.rdata,
                                              &tdata),
                    NULL, return);
    PJ_TEST_SUCCESS(pjsip_100rel_send_prack(inv, tdata), NULL, return);
}

static void on_media_update(pjsip_inv_session *inv_ses, 
                            pj_status_t status)
{
    pj_bool_t round_done;

    PJ_UNUSED_ARG(status);

    /* Keep oa_index, all offers of these tests are the same */
    if (cancel_test.active || reliable_test.active)
        return;

    if (restart.active) {
        restart.update_cnt++;
        return;
    }

    /* Caller and callee may be updated by different threads */
    pj_mutex_lock(oa_mutex);

    if (inv_ses == inv_test.uas) {
        inv_test.uas_update_cnt++;
        pj_assert(inv_test.uas_update_cnt - inv_test.uac_update_cnt <= 1);
        TRACE_((THIS_FILE, "      Callee media is established"));
    } else if (inv_ses == inv_test.uac) {
        inv_test.uac_update_cnt++;
        pj_assert(inv_test.uac_update_cnt - inv_test.uas_update_cnt <= 1);
        TRACE_((THIS_FILE, "      Caller media is established"));
        
    } else {
        pj_assert(!"Unknown session!");
    }

    round_done = (inv_test.uac_update_cnt == inv_test.uas_update_cnt);
    if (round_done)
        inv_test.oa_index++;
    pj_mutex_unlock(oa_mutex);

    if (round_done) {

        if (inv_test.oa_index < inv_test.param.count) {
            switch (inv_test.param.oa[inv_test.oa_index]) {
            case OFFERER_UAC:
                add_job(SEND_OFFER, PJSIP_ROLE_UAC);
                break;
            case OFFERER_UAS:
                add_job(SEND_OFFER, PJSIP_ROLE_UAS);
                break;
            default:
                pj_assert(!"Invalid oa");
            }
        }

        /* Special handling for standard offer/answer */
        if (inv_test.param.count == 1 &&
            inv_test.param.oa[0] == OFFERER_UAC &&
            inv_test.param.need_established)
        {
            add_job(ESTABLISH_CALL, PJSIP_ROLE_UAS);
            TRACE_((THIS_FILE, "      C+++"));
        }
    }
}

static void on_state_changed(pjsip_inv_session *inv, pjsip_event *e)
{
    const char *who = NULL;

    PJ_UNUSED_ARG(e);
    PJ_UNUSED_ARG(who);

    if (inv->state == PJSIP_INV_STATE_DISCONNECTED) {
        TRACE_((THIS_FILE, "      %s call disconnected",
                (inv==inv_test.uas ? "Callee" : "Caller")));
        return;
    }

    if (inv->state != PJSIP_INV_STATE_CONFIRMED)
        return;

    pj_mutex_lock(oa_mutex);
    if (inv == inv_test.uas) {
        inv_test.uas_complete = PJ_TRUE;
        who = "Callee";
    } else if (inv == inv_test.uac) {
        inv_test.uac_complete = PJ_TRUE;
        who = "Caller";
    } else
        pj_assert(!"No session");

    TRACE_((THIS_FILE, "      %s call is confirmed", who));

    if (inv_test.uac_complete && inv_test.uas_complete)
        inv_test.complete = PJ_TRUE;
    pj_mutex_unlock(oa_mutex);
}


/**************** MODULE TO RECEIVE INITIAL INVITE ******************/

/* State of inv_late_auth_test() */
static struct late_auth_test_t
{
    const pjsip_method  *method;            /* Of the request to hold     */
    pj_bool_t            hold;              /* Keep it unanswered         */
    pjsip_rx_data       *rdata;             /* The request held           */
    unsigned             resp_cnt;          /* Responses to the request   */
    unsigned             auth_cnt;          /* Requests with credentials  */

    /* Challenge deferred by the application */
    pjsip_auth_clt_sess *sess;
    void                *token;
    pjsip_tx_data       *tdata;
} late_auth;

/* Callee of inv_late_auth_test(): answer 200 */
static pj_bool_t late_auth_on_rx_invite(pjsip_rx_data *rdata)
{
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata,
                                         create_sdp(rdata->tp_info.pool,
                                                    oa_sdp[0].answer),
                                         0, &inv_test.uas),
                    NULL, {pjsip_dlg_dec_lock(dlg); return PJ_TRUE;});

    /* Keep the session readable after it disconnects */
    pjsip_inv_add_ref(inv_test.uas);
    pjsip_dlg_dec_lock(dlg);

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 200, NULL,
                                             NULL, &tdata),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return PJ_TRUE);
    return PJ_TRUE;
}

/* A request of the caller in inv_late_auth_test() is kept from the callee,
 * for the test to answer it later.
 */
static pj_bool_t late_auth_on_rx_msg(pjsip_rx_data *rdata)
{
    pjsip_msg *msg = rdata->msg_info.msg;

    if (!late_auth.method ||
        pjsip_method_cmp(&rdata->msg_info.cseq->method,
                         late_auth.method) != 0)
    {
        return PJ_FALSE;
    }

    if (msg->type == PJSIP_RESPONSE_MSG) {
        late_auth.resp_cnt++;
        return PJ_FALSE;
    }

    if (pjsip_msg_find_hdr(msg, PJSIP_H_AUTHORIZATION, NULL))
        late_auth.auth_cnt++;

    if (late_auth.hold && !late_auth.rdata &&
        pjsip_rx_data_clone(rdata, 0, &late_auth.rdata) != PJ_SUCCESS)
    {
        PJ_LOG(1,(THIS_FILE, "    unable to clone the request"));
        late_auth.rdata = NULL;
    }

    return PJ_TRUE;
}

/* The application defers the challenge, as an async authenticator would */
static pj_bool_t late_auth_on_challenge(
                            pjsip_auth_clt_sess *sess, void *token,
                            const pjsip_auth_clt_async_on_chal_param *param)
{
    pjsip_tx_data *tdata;

    if (pjsip_auth_clt_reinit_req(sess, param->rdata, param->tdata,
                                  &tdata) != PJ_SUCCESS)
    {
        return PJ_FALSE;
    }
    late_auth.sess = sess;
    late_auth.tdata = tdata;
    late_auth.token = token;
    return PJ_TRUE;
}

/* Challenge the request held */
static int late_auth_challenge(void)
{
    pjsip_www_authenticate_hdr *www_auth;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_endpt_create_response(endpt, late_auth.rdata,
                                                PJSIP_SC_UNAUTHORIZED, NULL,
                                                &tdata),
                    NULL, return -960);
    www_auth = pjsip_www_authenticate_hdr_create(tdata->pool);
    www_auth->scheme = pj_str("Digest");
    www_auth->challenge.digest.realm = pj_str("test");
    www_auth->challenge.digest.nonce = pj_str("0123456789abcdef");
    www_auth->challenge.digest.algorithm = pj_str("MD5");
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)www_auth);
    PJ_TEST_SUCCESS(pjsip_endpt_send_response2(endpt, late_auth.rdata, tdata,
                                               NULL, NULL),
                    NULL, { pjsip_tx_data_dec_ref(tdata); return -961; });
    return 0;
}

/* The callee ends the call, which destroys the caller's session */
static int late_auth_callee_bye(pjsip_dialog *dlg)
{
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_inv_end_session(inv_test.uas, PJSIP_SC_OK, NULL,
                                          &tdata),
                    NULL, return -940);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return -941);

    /* The stack drops its reference after setting the state: wait for the
     * thread processing the BYE to release the dialog.
     */
    WAIT_UNTIL(inv_test.uac->state == PJSIP_INV_STATE_DISCONNECTED,
               MAX_WAIT_TIME);
    pjsip_dlg_inc_lock(dlg);
    pjsip_dlg_dec_lock(dlg);
    PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_DISCONNECTED,
               "caller got no BYE", return -950);
    PJ_TEST_TRUE(inv_test.uac->ref_cnt == NULL,
                 "caller's session was not destroyed", return -951);
    return 0;
}

/* Callee of inv_ack_send_fail_test(): answer 200 with a Contact that the
 * caller can't route its ACK to.
 */
static pj_bool_t ack_fail_on_rx_invite(pjsip_rx_data *rdata)
{
    pj_str_t tel_contact = pj_str("<tel:+15550100>");
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &tel_contact,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata,
                                         create_sdp(rdata->tp_info.pool,
                                                    oa_sdp[0].answer),
                                         0, &inv_test.uas),
                    NULL, {pjsip_dlg_dec_lock(dlg); return PJ_TRUE;});
    pjsip_dlg_dec_lock(dlg);

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 200, NULL,
                                             NULL, &tdata),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return PJ_TRUE);
    return PJ_TRUE;
}

/* Callee of inv_refresh_before_ack_test(). For the first call, answer 200
 * with a Contact that the caller can't route its ACK to, and make the caller
 * the refresher. For the second, the caller has made the callee the
 * refresher and its ACK is dropped.
 */
static pj_bool_t refresh_on_rx_invite(pjsip_rx_data *rdata)
{
    pj_bool_t uac_refresher = (inv_test.uac != NULL);
    pj_str_t contact = uac_refresher ? pj_str("<tel:+15550100>") :
                                       contact_uri;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact, &dlg),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata,
                                         create_sdp(rdata->tp_info.pool,
                                                    oa_sdp[0].answer),
                                         uac_refresher ? 0 :
                                            PJSIP_INV_SUPPORT_TIMER,
                                         &inv_test.uas),
                    NULL, {pjsip_dlg_dec_lock(dlg); return PJ_TRUE;});
    pjsip_inv_add_ref(inv_test.uas);
    pjsip_dlg_dec_lock(dlg);

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 200, NULL,
                                             NULL, &tdata),
                    NULL, return PJ_TRUE);
    if (uac_refresher) {
        pjsip_sess_expires_hdr *se;
        pjsip_allow_hdr *allow;

        se = pjsip_sess_expires_hdr_create(tdata->pool);
        se->sess_expires = 90;
        se->refresher = pj_str("uac");
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)se);

        /* Without UPDATE, the refresh is a re-INVITE */
        allow = (pjsip_allow_hdr*)pjsip_msg_find_hdr(tdata->msg,
                                                     PJSIP_H_ALLOW, NULL);
        if (!allow) {
            allow = pjsip_allow_hdr_create(tdata->pool);
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)allow);
        }
        allow->count = 0;
        allow->values[allow->count++] = pj_str("INVITE");
    }
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return PJ_TRUE);
    return PJ_TRUE;
}

/* State of inv_no_neg_test(). The caller is a bare dialog, so that it can
 * send requests that its own invite session would not send.
 */
static struct no_neg_test_t
{
    pj_bool_t           offer_in_invite;    /* Callee answers in 183    */
    pj_bool_t           reliable;           /* Callee requires 100rel   */

    int                 prov_code;          /* 18x received by caller   */
    pj_uint32_t         rseq;
    pj_int32_t          inv_cseq;
    int                 inv_code;           /* Final response to INVITE */
    int                 req_code;           /* Final response to UPDATE or
                                               PRACK                    */
    pj_bool_t           req_resp_has_sdp;
    pj_bool_t           req_resp_has_se;

    pj_bool_t           timer;              /* Callee supports timers   */
    int                 refresh_cnt;        /* UPDATEs sent by callee   */
} no_neg;

/* Callee of inv_no_neg_test(): answer with 180 without SDP, or with 183
 * with SDP if the INVITE has an offer.
 */
static pj_bool_t no_neg_on_rx_invite(pjsip_rx_data *rdata)
{
    pjmedia_sdp_session *sdp = NULL;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    if (no_neg.offer_in_invite)
        sdp = create_sdp(rdata->tp_info.pool, oa_sdp[0].answer);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata, sdp,
                                         (no_neg.reliable ?
                                            PJSIP_INV_REQUIRE_100REL : 0) |
                                         (no_neg.timer ?
                                            PJSIP_INV_SUPPORT_TIMER : 0),
                                         &inv_test.uas),
                    NULL, {pjsip_dlg_dec_lock(dlg); return PJ_TRUE;});

    /* Keep the session readable after it disconnects */
    pjsip_inv_add_ref(inv_test.uas);
    pjsip_dlg_dec_lock(dlg);

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata,
                                             (sdp ? 183 : 180), NULL, NULL,
                                             &tdata),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return PJ_TRUE);
    return PJ_TRUE;
}

/* Caller of inv_no_neg_test(): reject the session refreshes of the callee,
 * first with 422, then with 488 as if an UPDATE without SDP is not supported.
 */
static void no_neg_on_tsx_state(pjsip_transaction *tsx, pjsip_event *e)
{
    pjsip_dialog *dlg = pjsip_tsx_get_dlg(tsx);
    pjsip_rx_data *rdata;
    pjsip_tx_data *tdata;
    int code;

    if (!no_neg.timer || !dlg || dlg->role != PJSIP_ROLE_UAC ||
        tsx->role != PJSIP_ROLE_UAS || tsx->state != PJSIP_TSX_STATE_TRYING ||
        pj_stricmp2(&tsx->method.name, "UPDATE"))
    {
        return;
    }

    rdata = e->body.tsx_state.src.rdata;
    code = (++no_neg.refresh_cnt == 1) ? PJSIP_SC_SESSION_TIMER_TOO_SMALL :
                                         PJSIP_SC_NOT_ACCEPTABLE_HERE;
    PJ_TEST_SUCCESS(pjsip_dlg_create_response(dlg, rdata, code, NULL, &tdata),
                    NULL, return);
    if (code == PJSIP_SC_SESSION_TIMER_TOO_SMALL) {
        pjsip_min_se_hdr *min_se = pjsip_min_se_hdr_create(tdata->pool);

        min_se->min_se = 120;
        pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)min_se);
    }
    PJ_TEST_SUCCESS(pjsip_dlg_send_response(dlg, tsx, tdata), NULL, return);
}

/* Caller of inv_no_neg_test(): record the responses */
static void no_neg_on_rx_response(pjsip_rx_data *rdata)
{
    pjsip_msg *msg = rdata->msg_info.msg;
    int code = msg->line.status.code;

    if (rdata->msg_info.cseq->method.id == PJSIP_INVITE_METHOD) {
        if (code > 100 && code < 200 && no_neg.prov_code == 0) {
            const pj_str_t rseq_name = { "RSeq", 4 };
            pjsip_generic_string_hdr *rseq;

            rseq = (pjsip_generic_string_hdr*)
                   pjsip_msg_find_hdr_by_name(msg, &rseq_name, NULL);
            if (rseq)
                no_neg.rseq = (pj_uint32_t)pj_strtoul(&rseq->hvalue);
            no_neg.inv_cseq = rdata->msg_info.cseq->cseq;
            no_neg.prov_code = code;
        } else if (code >= 200) {
            no_neg.inv_code = code;
        }
    } else if (code >= 200) {
        const pj_str_t se_name = { "Session-Expires", 15 };
        const pj_str_t se_sname = { "x", 1 };
        pjsip_rdata_sdp_info *sdp_info = pjsip_rdata_get_sdp_info(rdata);

        no_neg.req_resp_has_sdp = (sdp_info->sdp != NULL);
        no_neg.req_resp_has_se = (pjsip_msg_find_hdr_by_names(msg, &se_name,
                                                              &se_sname,
                                                              NULL) != NULL);
        no_neg.req_code = code;
    }
}

/* Callee of inv_target_hdr_test(): answer in an unreliable 183 */
static pj_bool_t target_hdr_on_rx_invite(pjsip_rx_data *rdata)
{
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata,
                                         create_sdp(rdata->tp_info.pool,
                                                    oa_sdp[0].answer),
                                         0, &inv_test.uas),
                    NULL, {pjsip_dlg_dec_lock(dlg); return PJ_TRUE;});

    /* Keep the session readable after it disconnects */
    pjsip_inv_add_ref(inv_test.uas);
    pjsip_dlg_dec_lock(dlg);

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 183, NULL,
                                             NULL, &tdata),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return PJ_TRUE);
    return PJ_TRUE;
}

/* State of inv_late_2xx_test(), counted from the messages received */
static struct late_2xx_test_t
{
    char                call_id_buf[80];
    pj_str_t            call_id;            /* Of the call being tested */
    unsigned            ok_cnt;             /* 200s to INVITE           */
    unsigned            ack_cnt;
} late_2xx;

/* Callee of inv_late_2xx_test(): offer in an unreliable 183 */
static pj_bool_t late_2xx_on_rx_invite(pjsip_rx_data *rdata)
{
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata,
                                         create_sdp(rdata->tp_info.pool,
                                                    oa_sdp[0].offer),
                                         0, &inv_test.uas),
                    NULL, {pjsip_dlg_dec_lock(dlg); return PJ_TRUE;});

    /* Keep the session readable after it disconnects */
    pjsip_inv_add_ref(inv_test.uas);
    pjsip_dlg_dec_lock(dlg);

    PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 183, NULL,
                                             NULL, &tdata),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                    return PJ_TRUE);
    return PJ_TRUE;
}

static pjsip_module mod_inv_oa_test;

/* State of inv_redirect_pending_test() */
static struct redirect_test_t
{
    pj_bool_t           pending;            /* Leave redirects pending  */
    unsigned            redirect_cnt;       /* on_redirected() calls    */
    pjsip_dialog       *callee_dlg;         /* The callee, a bare dialog*/
    pjsip_transaction  *callee_tsx;         /* Its INVITE transaction   */
    pjsip_tx_data      *redirect;           /* Its 302, sent later      */
    int                 req_code;           /* Final response to the
                                               callee's request         */
} redirect;

/* The caller asks the application, which decides later */
static pjsip_redirect_op on_redirected(pjsip_inv_session *inv,
                                       const pjsip_uri *target,
                                       const pjsip_event *e)
{
    PJ_UNUSED_ARG(inv);
    PJ_UNUSED_ARG(target);
    PJ_UNUSED_ARG(e);

    if (restart.active)
        return PJSIP_REDIRECT_ACCEPT;
    if (!redirect.pending)
        return PJSIP_REDIRECT_STOP;

    redirect.redirect_cnt++;
    return PJSIP_REDIRECT_PENDING;
}

/* Callee of inv_redirect_pending_test(): answer 180, and prepare a 302 for
 * the test to send. The dialog is kept for the callee's requests after the
 * 302.
 */
static pj_bool_t redirect_on_rx_invite(pjsip_rx_data *rdata)
{
    pjsip_contact_hdr *contact;
    pjsip_sip_uri *uri;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    pjsip_dlg_inc_session(dlg, &mod_inv_oa_test);
    redirect.callee_dlg = dlg;
    redirect.callee_tsx = pjsip_rdata_get_tsx(rdata);

    PJ_TEST_SUCCESS(pjsip_dlg_create_response(dlg, rdata, 302, NULL,
                                              &tdata),
                    NULL, { pjsip_dlg_dec_lock(dlg); return PJ_TRUE; });
    uri = pjsip_sip_uri_create(tdata->pool, PJ_FALSE);
    uri->user = pj_str("redirected");
    uri->host = pj_str("127.0.0.1");
    contact = pjsip_contact_hdr_create(tdata->pool);
    contact->uri = (pjsip_uri*)uri;
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)contact);
    redirect.redirect = tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_response(dlg, rdata, 180, NULL,
                                              &tdata),
                    NULL, { pjsip_dlg_dec_lock(dlg); return PJ_TRUE; });
    PJ_TEST_SUCCESS(pjsip_dlg_send_response(dlg, redirect.callee_tsx, tdata),
                    NULL, { pjsip_dlg_dec_lock(dlg); return PJ_TRUE; });
    pjsip_dlg_dec_lock(dlg);
    return PJ_TRUE;
}

/* Final response to a request of the callee in inv_redirect_pending_test() */
static void redirect_on_req_result(void *token, pjsip_event *e)
{
    PJ_UNUSED_ARG(token);

    if (e->type == PJSIP_EVENT_TSX_STATE)
        redirect.req_code = e->body.tsx_state.tsx->status_code;
}

/* Callee of inv_restart_test(): answer the first INVITE with a 183 with SDP,
 * and prepare a 302 or 401 for the test to send. Answer the next one 200.
 */
static pj_bool_t restart_on_rx_invite(pjsip_rx_data *rdata)
{
    pj_bool_t first = (restart.invite_cnt == 0);
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    if (restart.invite_cnt >= PJ_ARRAY_SIZE(restart.callee_dlg))
        return PJ_FALSE;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    pjsip_dlg_inc_session(dlg, &mod_inv_oa_test);
    restart.callee_dlg[restart.invite_cnt] = dlg;

    if (first) {
        restart.callee_tsx = pjsip_rdata_get_tsx(rdata);
        if (is_user_equal(rdata->msg_info.from, "inv_restart_302_test")) {
            pjsip_contact_hdr *contact;

            PJ_TEST_SUCCESS(pjsip_dlg_create_response(dlg, rdata, 302, NULL,
                                                      &tdata),
                            NULL, goto on_return);
            contact = pjsip_contact_hdr_create(tdata->pool);
            contact->uri = (pjsip_uri*)
                           pjsip_uri_clone(tdata->pool,
                                           rdata->msg_info.msg->
                                                line.req.uri);
            ((pjsip_sip_uri*)pjsip_uri_get_uri(contact->uri))->user =
                                                    pj_str("redirected");
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)contact);
        } else {
            pjsip_www_authenticate_hdr *hdr;

            PJ_TEST_SUCCESS(pjsip_dlg_create_response(dlg, rdata, 401, NULL,
                                                      &tdata),
                            NULL, goto on_return);
            hdr = pjsip_www_authenticate_hdr_create(tdata->pool);
            hdr->scheme = pj_str("Digest");
            hdr->challenge.digest.realm = pj_str("test");
            hdr->challenge.digest.nonce = pj_str("0123456789abcdef");
            hdr->challenge.digest.algorithm = pj_str("MD5");
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)hdr);
        }
        restart.final = tdata;
    }

    PJ_TEST_SUCCESS(pjsip_dlg_create_response(dlg, rdata, first ? 183 : 200,
                                              NULL, &tdata),
                    NULL, goto on_return);
    pjsip_create_sdp_body(tdata->pool,
                          create_sdp(tdata->pool, oa_sdp[0].answer),
                          &tdata->msg->body);
    PJ_TEST_SUCCESS(pjsip_dlg_send_response(dlg, pjsip_rdata_get_tsx(rdata),
                                            tdata),
                    NULL, goto on_return);

on_return:
    restart.invite_cnt++;
    pjsip_dlg_dec_lock(dlg);
    return PJ_TRUE;
}

/* Callee of inv_cancel_test() and inv_reliable_reinvite_test() */
static pj_bool_t cancel_on_rx_invite(pjsip_rx_data *rdata)
{
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(),
                                                      rdata, &contact_uri,
                                                      &dlg),
                    NULL, return PJ_TRUE);
    PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata,
                                         create_sdp(rdata->tp_info.pool,
                                                    oa_sdp[0].answer),
                                         reliable_test.active ?
                                            PJSIP_INV_REQUIRE_100REL : 0,
                                         &inv_test.uas),
                    NULL, goto on_return);
    pjsip_inv_add_ref(inv_test.uas);

    if (reliable_test.active) {
        reliable_answer(inv_test.uas, rdata);
    } else if (cancel_test.hold) {
        cancel_hold_invite(inv_test.uas, rdata);
    } else {
        PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 200,
                                                 NULL, NULL, &tdata),
                        NULL, goto on_return);
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                        goto on_return);
    }

on_return:
    pjsip_dlg_dec_lock(dlg);
    return PJ_TRUE;
}

static pj_bool_t on_rx_request(pjsip_rx_data *rdata)
{
    if (rdata->msg_info.msg->type == PJSIP_REQUEST_MSG &&
        rdata->msg_info.msg->line.req.method.id == PJSIP_INVITE_METHOD)
    {
        pjsip_dialog *dlg;
        pjmedia_sdp_session *sdp = NULL;
        pj_str_t uri;
        pjsip_tx_data *tdata;

        if (is_user_equal(rdata->msg_info.from, "inv_ack_fail_test"))
            return ack_fail_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_refresh_test"))
            return refresh_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_late_auth_test"))
            return late_auth_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_late_2xx_test"))
            return late_2xx_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_no_neg_test"))
            return no_neg_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_target_hdr_test"))
            return target_hdr_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_redirect_test"))
            return redirect_on_rx_invite(rdata);

        if (is_user_equal(rdata->msg_info.from, "inv_restart_302_test") ||
            is_user_equal(rdata->msg_info.from, "inv_restart_401_test"))
        {
            return restart_on_rx_invite(rdata);
        }

        if (is_user_equal(rdata->msg_info.from, "inv_cancel_test") ||
            is_user_equal(rdata->msg_info.from, "inv_reliable_test"))
        {
            return cancel_on_rx_invite(rdata);
        }

        if (!is_user_equal(rdata->msg_info.from, "inv_offer_answer_test"))
            return PJ_FALSE;

        /*
         * Create UAS
         */
        uri = contact_uri;
        PJ_TEST_SUCCESS(pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(), rdata,
                                                          &uri, &dlg),
                        NULL, { pj_assert(0); return PJ_FALSE; });

        if (inv_test.param.oa[0] == OFFERER_UAC)
            sdp = create_sdp(rdata->tp_info.pool, oa_sdp[0].answer);
        else if (inv_test.param.oa[0] == OFFERER_UAS)
            sdp = create_sdp(rdata->tp_info.pool, oa_sdp[0].offer);
        else
            pj_assert(!"Invalid offerer type");

        PJ_TEST_SUCCESS(pjsip_inv_create_uas(dlg, rdata, sdp,
                                             inv_test.param.inv_option,
                                             &inv_test.uas),
                        NULL, { pj_assert(0); return PJ_FALSE; });
        pjsip_dlg_dec_lock(dlg);

        TRACE_((THIS_FILE, "    Sending 183 with SDP"));

        /*
         * Answer with 183
         */
        PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas, rdata, 183,
                                                 NULL, NULL, &tdata),
                        NULL, { pj_assert(0); return PJ_FALSE; });

        /* Use multipart body, if configured */
        if (sdp && inv_test.param.multipart_body) {
             PJ_TEST_SUCCESS(pjsip_create_multipart_sdp_body(
                                tdata->pool,
                                pjmedia_sdp_session_clone(tdata->pool, sdp),
                                &tdata->msg->body),
                            NULL, { pj_assert(0); return PJ_FALSE; });
        }

        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata),
                        NULL, { pj_assert(0); return PJ_FALSE; });

        return PJ_TRUE;
    }

    return PJ_FALSE;
}

static pjsip_module mod_inv_oa_test =
{
    NULL, NULL,                     /* prev, next.              */
    { "mod-inv-oa-test", 15 },      /* Name.                    */
    -1,                             /* Id                       */
    PJSIP_MOD_PRIORITY_APPLICATION, /* Priority                 */
    NULL,                           /* load()                   */
    NULL,                           /* start()                  */
    NULL,                           /* stop()                   */
    NULL,                           /* unload()                 */
    &on_rx_request,                 /* on_rx_request()          */
    NULL,                           /* on_rx_response()         */
    NULL,                           /* on_tx_request.           */
    NULL,                           /* on_tx_response()         */
    &no_neg_on_tsx_state,           /* on_tsx_state()           */
};


/**************** THE TEST ******************/
static void run_job(job_t *j)
{
    pjsip_inv_session *inv;
    pjsip_tx_data *tdata;
    pjmedia_sdp_session *sdp;
    pj_status_t status;

    if (j->who == PJSIP_ROLE_UAC)
        inv = inv_test.uac;
    else
        inv = inv_test.uas;

    /* Its pool may be in use by a thread processing a message */
    pjsip_dlg_inc_lock(inv->dlg);

    switch (j->type) {
    case SEND_OFFER:
        sdp = create_sdp(inv->dlg->pool, oa_sdp[inv_test.oa_index].offer);

        TRACE_((THIS_FILE, "    Sending UPDATE with offer"));
        status = pjsip_inv_update(inv, NULL, sdp, &tdata);
        pj_assert(status == PJ_SUCCESS);

        status = pjsip_inv_send_msg(inv, tdata);
        pj_assert(status == PJ_SUCCESS);
        break;
    case ESTABLISH_CALL:
        TRACE_((THIS_FILE, "    Sending 200/OK"));
        status = pjsip_inv_answer(inv, 200, NULL, NULL, &tdata);
        pj_assert(status == PJ_SUCCESS);

        status = pjsip_inv_send_msg(inv, tdata);
        pj_assert(status == PJ_SUCCESS);
        break;
    }
    pjsip_dlg_dec_lock(inv->dlg);
    PJ_UNUSED_ARG(status);
}


static int perform_test(inv_test_param_t *param)
{
    pj_str_t uri;
    pjsip_dialog *dlg;
    pjmedia_sdp_session *sdp;
    pjsip_tx_data *tdata;
    pj_time_val end_time;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  %s", param->title));

    pj_bzero(&inv_test, sizeof(inv_test));
    pj_memcpy(&inv_test.param, param, sizeof(*param));
    job_cnt = 0;

    uri = contact_uri;

    /*
     * Create UAC
     */
    status = pjsip_dlg_create_uac(pjsip_ua_instance(), 
                                  &uri, &uri, &uri, &uri, &dlg);
    PJ_ASSERT_RETURN(status==PJ_SUCCESS, -10);

    if (inv_test.param.oa[0] == OFFERER_UAC)
        sdp = create_sdp(dlg->pool, oa_sdp[0].offer);
    else
        sdp = NULL;

    status = pjsip_inv_create_uac(dlg, sdp, inv_test.param.inv_option, &inv_test.uac);
    //inv_test.uac->create_multipart = param->multipart_body;
    PJ_ASSERT_RETURN(status==PJ_SUCCESS, -20);

    TRACE_((THIS_FILE, "    Sending INVITE %s offer", (sdp ? "with" : "without")));

    /*
     * Make call!
     */
    status = pjsip_inv_invite(inv_test.uac, &tdata);
    PJ_ASSERT_RETURN(status==PJ_SUCCESS, -30);

    /* Use multipart body, if configured */
    if (sdp && param->multipart_body) {
         status = pjsip_create_multipart_sdp_body(
                            tdata->pool,
                            pjmedia_sdp_session_clone(tdata->pool, sdp),
                            &tdata->msg->body);
    }
    PJ_ASSERT_RETURN(status==PJ_SUCCESS, -40);

    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata),
                    NULL, PJ_ASSERT_RETURN(0, -50));

    /*
     * Wait until test completes
     */
    pj_gettickcount(&end_time);
    end_time.sec += 40;
    while (!is_complete()) {
        pj_time_val delay = {0, 20}, now;
        job_t j;

        pjsip_endpt_handle_events(endpt, &delay);

        while (get_job(&j))
            run_job(&j);

        pj_gettickcount(&now);
        if (PJ_TIME_VAL_GTE(now, end_time)) {
            unsigned rounds;
            pj_bool_t uac_done, uas_done;

            /* The sessions may be gone, if the call has failed */
            pj_mutex_lock(oa_mutex);
            rounds = inv_test.oa_index;
            uac_done = inv_test.uac_complete;
            uas_done = inv_test.uas_complete;
            pj_mutex_unlock(oa_mutex);

            PJ_LOG(1,(THIS_FILE, "    timeout: %s, %u of %u rounds, caller %s,"
                      " callee %s", param->title, rounds, param->count,
                      uac_done ? "confirmed" : "not confirmed",
                      uas_done ? "confirmed" : "not confirmed"));
            return -55;
        }
    }

    flush_events(100);

    if (param->test_null_offer_reinvite ||
        param->test_non_sdp_body_reinvite ||
        param->test_reinvite_after_disconnect)
    {
        PJ_TEST_NOT_NULL(inv_test.uas, "callee session", return -56);
    }

    if (param->test_null_offer_reinvite ||
        param->test_non_sdp_body_reinvite)
    {
        const pjmedia_sdp_session *active_sdp = NULL;
        const pj_bool_t has_unknown_body =
            param->test_non_sdp_body_reinvite;
        unsigned active_media_count;

        status = pjmedia_sdp_neg_get_active_local(inv_test.uas->neg,
                                                   &active_sdp);
        if (status != PJ_SUCCESS || !active_sdp) {
            PJ_LOG(1, (THIS_FILE,
                       "    unable to get active local SDP before re-INVITE"));
            rc = -60;
        } else {
            active_media_count = active_sdp->media_count;
            reject_null_offer = PJ_TRUE;
            answer_reinvite_manually = !has_unknown_body;
            expect_null_offer_response = PJ_FALSE;
            null_offer_response_code = 0;
            null_offer_response_media_count = 0;
            null_offer_response_has_sdp = PJ_FALSE;
            null_offer_create_offer_count = 0;
            null_offer_reinvite_answer_status = PJ_EUNKNOWN;

            TRACE_((THIS_FILE, "    Sending offerless re-INVITE%s; app "
                               "declines to create offer",
                    has_unknown_body ? " with unknown body" : ""));
            status = pjsip_inv_reinvite(inv_test.uac, NULL, NULL, &tdata);
            if (status == PJ_SUCCESS && has_unknown_body) {
                pj_str_t type = pj_str("application");
                pj_str_t subtype = pj_str("isup");
                pj_str_t data = pj_str("dummy");

                tdata->msg->body = pjsip_msg_body_create(tdata->pool, &type,
                                                         &subtype, &data);
            }
            if (status == PJ_SUCCESS) {
                pjsip_cid_hdr *cid;
                pjsip_cseq_hdr *cseq;

                cid = (pjsip_cid_hdr*)
                      pjsip_msg_find_hdr(tdata->msg, PJSIP_H_CALL_ID, NULL);
                cseq = (pjsip_cseq_hdr*)
                       pjsip_msg_find_hdr(tdata->msg, PJSIP_H_CSEQ, NULL);
                pjsip_dlg_inc_lock(inv_test.uac->dlg);
                pj_strdup(inv_test.uac->dlg->pool, &null_offer_call_id,
                          &cid->id);
                pjsip_dlg_dec_lock(inv_test.uac->dlg);
                null_offer_cseq = cseq->cseq;
                expect_null_offer_response = PJ_TRUE;
                status = pjsip_inv_send_msg(inv_test.uac, tdata);
            }
            if (status != PJ_SUCCESS) {
                PJ_LOG(1, (THIS_FILE,
                           "    failed to send offerless re-INVITE (%d)",
                           status));
                rc = -61;
            } else {
                /* The callee's status is set after its 200 is sent */
                WAIT_UNTIL(null_offer_response_code != 0 &&
                           (!answer_reinvite_manually ||
                            null_offer_reinvite_answer_status !=
                                PJ_EUNKNOWN),
                           MAX_WAIT_TIME);

                if (null_offer_response_code != 200 ||
                    !null_offer_response_has_sdp ||
                    null_offer_response_media_count !=
                        active_media_count ||
                    null_offer_create_offer_count != 1)
                {
                    PJ_LOG(1, (THIS_FILE,
                               "    expected 200 with active SDP (%u media), "
                               "got %u with SDP=%d (%u media), callback=%u",
                               active_media_count,
                               null_offer_response_code,
                               null_offer_response_has_sdp,
                               null_offer_response_media_count,
                               null_offer_create_offer_count));
                    rc = -63;
                }
                if (answer_reinvite_manually &&
                    null_offer_reinvite_answer_status != PJ_SUCCESS)
                {
                    PJ_LOG(1, (THIS_FILE,
                               "    asynchronous re-INVITE answer failed (%d)",
                               null_offer_reinvite_answer_status));
                    rc = -64;
                }
            }

            reject_null_offer = PJ_FALSE;
            answer_reinvite_manually = PJ_FALSE;
            expect_null_offer_response = PJ_FALSE;
        }
    }

    if (param->test_reinvite_after_disconnect) {
        pjsip_dialog *uac_dlg = inv_test.uac->dlg;
        pjsip_dialog *uas_dlg = inv_test.uas->dlg;
        pjsip_method inv_method;
        pjsip_tx_data *reinv;

        /* Keep both dialogs alive past the hangup, as the transaction
         * absorbing 2xx retransmissions does in a real call. The invite
         * sessions are destroyed when they disconnect.
         */
        pjsip_dlg_inc_session(uac_dlg, &mod_inv_oa_test);
        pjsip_dlg_inc_session(uas_dlg, &mod_inv_oa_test);

        TRACE_((THIS_FILE, "    Disconnecting call before the re-INVITE"));
        PJ_TEST_SUCCESS(pjsip_inv_end_session(inv_test.uas, PJSIP_SC_DECLINE,
                                              0, &tdata),
                        NULL, { rc = -74; goto reinv_cleanup; });
        if (tdata) {
            PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata),
                            NULL, { rc = -75; goto reinv_cleanup; });
        }
        flush_events(500);

        /* The UAS invite session has ended but its dialog is still alive.
         * A re-INVITE must be answered with 481, not silently dropped.
         */
        capture_disc_reinvite = PJ_TRUE;
        disc_reinvite_code = 0;
        pjsip_method_set(&inv_method, PJSIP_INVITE_METHOD);

        TRACE_((THIS_FILE, "    Sending re-INVITE after disconnect"));
        PJ_TEST_SUCCESS(pjsip_dlg_create_request(uac_dlg, &inv_method, -1,
                                                 &reinv),
                        NULL, { rc = -70; goto reinv_cleanup; });
        PJ_TEST_SUCCESS(pjsip_dlg_send_request(uac_dlg, reinv, -1, NULL),
                        NULL, { rc = -71; goto reinv_cleanup; });

        WAIT_UNTIL(disc_reinvite_code != 0, MAX_WAIT_TIME);

        PJ_TEST_EQ(disc_reinvite_code, PJSIP_SC_CALL_TSX_DOES_NOT_EXIST,
                   "re-INVITE after disconnect", { rc = -72; });

reinv_cleanup:
        capture_disc_reinvite = PJ_FALSE;
        pjsip_dlg_dec_session(uac_dlg, &mod_inv_oa_test);
        pjsip_dlg_dec_session(uas_dlg, &mod_inv_oa_test);
        flush_events(500);
        return rc;
    }

    /*
     * Hangup
     */
    TRACE_((THIS_FILE, "    Disconnecting call"));
    status = pjsip_inv_end_session(inv_test.uas, PJSIP_SC_DECLINE, 0, &tdata);
    pj_assert(status == PJ_SUCCESS);

    if (tdata) {
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata),
                        NULL, pj_assert(0));
    }

    flush_events(500);

    return rc;
}


static pj_bool_t log_on_rx_msg(pjsip_rx_data *rdata)
{
    pjsip_msg *msg = rdata->msg_info.msg;
    char info[80];

    /* Drop the ACK, which a dialog without usage sends by itself, and the BYE
     * for the missing ACK, so that the callee keeps waiting.
     */
    if (msg->type == PJSIP_REQUEST_MSG &&
        ((msg->line.req.method.id == PJSIP_ACK_METHOD &&
          is_user_equal(rdata->msg_info.from, "inv_refresh_test")) ||
         (msg->line.req.method.id == PJSIP_BYE_METHOD &&
          is_user_equal(rdata->msg_info.to, "inv_refresh_test"))))
    {
        return PJ_TRUE;
    }

    if (is_user_equal(rdata->msg_info.from, "inv_late_auth_test"))
        return late_auth_on_rx_msg(rdata);

    if (is_user_equal(rdata->msg_info.from, "inv_no_neg_test")) {
        if (msg->type == PJSIP_RESPONSE_MSG)
            no_neg_on_rx_response(rdata);
        return PJ_FALSE;
    }

    if (is_user_equal(rdata->msg_info.from, "inv_late_2xx_test")) {
        if (pj_strcmp(&rdata->msg_info.cid->id, &late_2xx.call_id) != 0) {
            /* An earlier call of the test */
        } else if (msg->type == PJSIP_RESPONSE_MSG &&
            rdata->msg_info.cseq->method.id == PJSIP_INVITE_METHOD &&
            msg->line.status.code == 200)
        {
            late_2xx.ok_cnt++;
        } else if (msg->type == PJSIP_REQUEST_MSG &&
                   msg->line.req.method.id == PJSIP_ACK_METHOD)
        {
            late_2xx.ack_cnt++;
        }
        return PJ_FALSE;
    }

    if (is_user_equal(rdata->msg_info.from, "inv_reliable_test")) {
        if (msg->type == PJSIP_RESPONSE_MSG &&
            rdata->msg_info.cseq->method.id == PJSIP_INVITE_METHOD &&
            msg->line.status.code >= 200)
        {
            reliable_test.inv_code = msg->line.status.code;
        }
        return PJ_FALSE;
    }

    if (is_user_equal(rdata->msg_info.from, "inv_cancel_test")) {
        if (msg->type == PJSIP_RESPONSE_MSG && msg->line.status.code >= 200) {
            if (rdata->msg_info.cseq->method.id == PJSIP_INVITE_METHOD)
                cancel_test.inv_code = msg->line.status.code;
            else if (rdata->msg_info.cseq->method.id == PJSIP_CANCEL_METHOD)
                cancel_test.cancel_code = msg->line.status.code;
        }
        return PJ_FALSE;
    }

    if (!is_user_equal(rdata->msg_info.from, "inv_offer_answer_test"))
        return PJ_FALSE;

    if (expect_null_offer_response && msg->type == PJSIP_RESPONSE_MSG &&
        rdata->msg_info.cseq->method.id == PJSIP_INVITE_METHOD &&
        rdata->msg_info.cseq->cseq == null_offer_cseq &&
        pj_strcmp(&rdata->msg_info.cid->id, &null_offer_call_id) == 0 &&
        msg->line.status.code >= 200)
    {
        pjsip_rdata_sdp_info *sdp_info;

        sdp_info = pjsip_rdata_get_sdp_info(rdata);
        null_offer_response_has_sdp = sdp_info && sdp_info->sdp;
        null_offer_response_media_count = null_offer_response_has_sdp ?
                                         sdp_info->sdp->media_count : 0;
        null_offer_response_code = msg->line.status.code;
    }

    if (capture_disc_reinvite && msg->type == PJSIP_RESPONSE_MSG &&
        rdata->msg_info.cseq->method.id == PJSIP_INVITE_METHOD &&
        msg->line.status.code >= 200 && disc_reinvite_code == 0)
    {
        disc_reinvite_code = msg->line.status.code;
    }

    if (msg->type == PJSIP_REQUEST_MSG)
        pj_ansi_snprintf(info, sizeof(info), "%.*s", 
            (int)msg->line.req.method.name.slen,
            msg->line.req.method.name.ptr);
    else
        pj_ansi_snprintf(info, sizeof(info), "%d/%.*s",
            msg->line.status.code,
            (int)rdata->msg_info.cseq->method.name.slen,
            rdata->msg_info.cseq->method.name.ptr);

    TRACE_((THIS_FILE, "      Received %s %s sdp", info,
        (msg->body ? "with" : "without")));

    return PJ_FALSE;
}


/* Message logger module. */
static pjsip_module mod_msg_logger = 
{
    NULL, NULL,                         /* prev and next        */
    { "mod-msg-loggee", 14},            /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TRANSPORT_LAYER-1,/* Priority            */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &log_on_rx_msg,                     /* on_rx_request()      */
    &log_on_rx_msg,                     /* on_rx_response()     */
    NULL,                               /* on_tx_request()      */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static inv_test_param_t test_params[] =
{
/* Normal scenario:

                                UAC             UAS
    INVITE (offer)      -->
    200/INVITE (answer) <--
    ACK                 -->
 */
#if 1
    {
        "Standard INVITE with offer",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_FALSE
    },

    {
        "Offerless re-INVITE with NULL application offer",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_FALSE,
        PJ_TRUE
    },

    {
        "re-INVITE after the call has disconnected",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_FALSE,
        PJ_FALSE,
        PJ_FALSE,
        PJ_TRUE
    },

#if PJSIP_INV_ACCEPT_UNKNOWN_BODY
    {
        "Re-INVITE with unknown body offers active SDP",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_FALSE,
        PJ_FALSE,
        PJ_TRUE
    },
#endif

    {
        "Standard INVITE with offer, with 100rel",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_FALSE
    },
    {
        "Standard INVITE with offer, with Multipart",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_TRUE
    },

    {
        "Standard INVITE with offer, with 100rel, with Multipart",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        1,
        { OFFERER_UAC },
        PJ_TRUE
    },
#endif

/* Delayed offer:
                                UAC             UAS
    INVITE (no SDP)     -->
    200/INVITE (offer)  <--
    ACK (answer)        -->
 */
#if 1
    {
        "INVITE with no offer",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAS },
        PJ_FALSE
    },

    {
        "INVITE with no offer, with 100rel",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        1,
        { OFFERER_UAS },
        PJ_FALSE
    },
    {
        "INVITE with no offer, with Multipart",
        0,
        PJ_TRUE,
        1,
        { OFFERER_UAS },
        PJ_TRUE
    },

    {
        "INVITE with no offer, with 100rel, with Multipart",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        1,
        { OFFERER_UAS },
        PJ_TRUE
    },
#endif

/* Subsequent UAC offer with UPDATE:

                                UAC             UAS
    INVITE (offer)      -->
    180/rel (answer)    <--
    UPDATE (offer)      -->     inv_update()    on_rx_offer()
                                                set_sdp_answer()
    200/UPDATE (answer) <--
    200/INVITE          <--
    ACK -->
*/
#if 1
#if !PJSIP_INV_UPDATE_EARLY_CHECK_RELIABLE
    {
        "INVITE and UPDATE by UAC",
        0,
        PJ_TRUE,
        2,
        { OFFERER_UAC, OFFERER_UAC },
        PJ_FALSE
    },
#endif
    {
        "INVITE and UPDATE by UAC, with Multipart, with 100rel",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        2,
        { OFFERER_UAC, OFFERER_UAC },
        PJ_TRUE
    },
    {
        "INVITE and UPDATE by UAC, with 100rel",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        2,
        { OFFERER_UAC, OFFERER_UAC },
        PJ_FALSE
    },
#endif

/* Subsequent UAS offer with UPDATE:

    INVITE (offer       -->
    180/rel (answer)    <--
    UPDATE (offer)      <--                     inv_update()
                                on_rx_offer()
                                set_sdp_answer()
    200/UPDATE (answer) -->
    UPDATE (offer)      -->                     on_rx_offer()
                                                set_sdp_answer()
    200/UPDATE (answer) <--
    200/INVITE          <--
    ACK                 -->

 */

    {
        "INVITE and many UPDATE by UAC and UAS, with 100rel",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        4,
        { OFFERER_UAC, OFFERER_UAS, OFFERER_UAC, OFFERER_UAS }
    },
    {
        "INVITE and many UPDATE by UAC and UAS, with Multipart, with 100rel",
        PJSIP_INV_REQUIRE_100REL,
        PJ_TRUE,
        4,
        { OFFERER_UAC, OFFERER_UAS, OFFERER_UAC, OFFERER_UAS },
        PJ_TRUE
    },

};


static pjsip_dialog* on_dlg_forked(pjsip_dialog *first_set, pjsip_rx_data *res)
{
    PJ_UNUSED_ARG(first_set);
    PJ_UNUSED_ARG(res);

    return NULL;
}


static void on_new_session(pjsip_inv_session *inv, pjsip_event *e)
{
    PJ_UNUSED_ARG(inv);
    PJ_UNUSED_ARG(e);
}



/*
 * Regression test for the use-after-free in inv_session_destroy() (#5241).
 *
 * pjsip_inv_session is zalloc'd from dlg->pool, and so is inv->ref_cnt
 * (pjsip_inv_create_uac/uas). The session holds exactly one dialog session
 * count for its whole life, released by inv_session_destroy() through
 * pjsip_dlg_dec_session(). When that call takes dlg->sess_count to zero with
 * no transaction outstanding, pjsip_dlg_dec_lock() destroys the dialog and
 * releases dlg->pool synchronously, via dlg_on_destroy() on the group lock's
 * destroy list. Everything inv_session_destroy() reads from `inv` after that
 * point is read from freed memory.
 *
 * sip_inv.h documents no locking requirement on pjsip_inv_dec_ref(), so an
 * application that takes its own reference and drops the last one outside the
 * dialog lock, once the session is already DISCONNECTED, lands exactly there.
 * No second thread and no network are involved: this is an ordering defect,
 * not a race, so the test is deterministic.
 *
 * Detection is by AddressSanitizer, which pjsip-test already runs under in
 * CI. For ASan to see anything the dialog pool must be freed rather than
 * recycled, so the test first grows dlg->pool past the caching pool's largest
 * cached size -- see the comment on the pj_pool_alloc() below.
 */
static int inv_dec_ref_unlocked_test(void)
{
    pjsip_dialog *dlg;
    pjsip_inv_session *inv;
    pj_str_t uri = contact_uri;

    PJ_LOG(3,(THIS_FILE, "  dropping the last inv reference unlocked"));

    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(),
                                         &uri, &uri, &uri, &uri, &dlg),
                    NULL, return -400);

    /* pj_caching_pool recycles a released pool unless its capacity exceeds
     * the largest cached size, in which case cpool_release_pool() destroys it
     * outright. A recycled pool is only reset, so the stale reads still
     * return their old values and the defect stays invisible -- which is why
     * it has gone unnoticed. Grow the dialog pool past that bound so that the
     * release is a real free and the sanitizer can see the access.
     */
    PJ_TEST_NOT_NULL(pj_pool_alloc(dlg->pool, 128 * 1024), NULL, return -410);

    PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg, NULL, 0, &inv), NULL,
                    return -420);

    /* The invite session must be the dialog's only session holder, otherwise
     * the dec_session() below cannot reach zero and the test proves nothing. */
    PJ_TEST_EQ(dlg->sess_count, 1, "unexpected dialog session count",
               return -430);

    /* The application takes its own reference, as sip_inv.h invites it to. */
    PJ_TEST_SUCCESS(pjsip_inv_add_ref(inv), NULL, return -440);

    /* End the session. This drops the stack's own reference from
     * inv_set_state(), under the lock pjsip_inv_terminate() holds. */
    pjsip_inv_terminate(inv, PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
    PJ_TEST_EQ(dlg->sess_count, 1, "invite session count released too early",
               return -450);

    /* Drop the last reference with no dialog lock held. inv_session_destroy()
     * must not touch `inv` after pjsip_dlg_dec_session() has freed the dialog
     * that `inv` is allocated from. */
    PJ_TEST_EQ(pjsip_inv_dec_ref(inv), PJ_EGONE,
               "invite session was not destroyed", return -460);

    return 0;
}

/*
 * The callee controls the Contact of its 2xx, which is where the ACK goes
 * when there is no route set. Failing to send the ACK there (here to a tel:
 * URI) must not trip an assertion; the caller just stays in CONNECTING.
 */
static int inv_ack_send_fail_test(void)
{
    pj_str_t local = pj_str("sip:inv_ack_fail_test@127.0.0.1");
    pj_str_t target = contact_uri;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;
    unsigned i;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  2xx with a Contact the ACK can't be sent to"));

    pj_bzero(&inv_test, sizeof(inv_test));

    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local, &local,
                                         &target, &target, &dlg),
                    NULL, return -500);
    PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                         create_sdp(dlg->pool,
                                                    oa_sdp[0].offer),
                                         0, &inv_test.uac),
                    NULL, return -510);
    PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                    return -520);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                    return -530);

    for (i = 0; i < 50 &&
                inv_test.uac->state < PJSIP_INV_STATE_CONNECTING; ++i)
    {
        flush_events(20);
    }
    flush_events(100);

    PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_CONNECTING,
               "caller is not waiting with its ACK unsent", rc = -540);

    pjsip_inv_terminate(inv_test.uac, PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
    if (inv_test.uas) {
        pjsip_inv_terminate(inv_test.uas, PJSIP_SC_REQUEST_TERMINATED,
                            PJ_FALSE);
    }
    flush_events(100);

    return rc;
}

/*
 * A session refresh with re-INVITE that is due while the ACK has not been
 * sent (caller) or received (callee) must wait rather than trip an assertion.
 */
static int inv_refresh_before_ack_test(void)
{
    pj_str_t local = pj_str("sip:inv_refresh_test@127.0.0.1");
    pj_str_t target = contact_uri;
    pjsip_inv_session *uac = NULL, *uas = NULL;
    pjsip_dialog *dlg, *caller_dlg = NULL;
    pjsip_sess_expires_hdr *se;
    pjsip_tx_data *tdata;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  session refresh due before the ACK"));

    pj_bzero(&inv_test, sizeof(inv_test));

    /* The caller is the refresher, and can't send its ACK */
    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local, &local,
                                         &target, &target, &dlg),
                    NULL, return -550);
    PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                         create_sdp(dlg->pool,
                                                    oa_sdp[0].offer),
                                         PJSIP_INV_SUPPORT_TIMER,
                                         &inv_test.uac),
                    NULL, return -551);
    uac = inv_test.uac;
    pjsip_inv_add_ref(uac);
    PJ_TEST_SUCCESS(pjsip_timer_init_session(uac, NULL), NULL,
                    { rc = -552; goto on_return; });
    PJ_TEST_SUCCESS(pjsip_inv_invite(uac, &tdata), NULL,
                    { rc = -553; goto on_return; });
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(uac, tdata), NULL,
                    { rc = -554; goto on_return; });
    WAIT_UNTIL(uac->state >= PJSIP_INV_STATE_CONNECTING, MAX_WAIT_TIME);
    PJ_TEST_EQ(uac->state, PJSIP_INV_STATE_CONNECTING, NULL,
               { rc = -555; goto on_return; });

    /* This callee is no longer needed, and must not send a BYE */
    pjsip_inv_terminate(inv_test.uas, PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
    pjsip_inv_dec_ref(inv_test.uas);
    pj_bzero(&inv_test, sizeof(inv_test));

    /* The callee is the refresher. The caller is a bare dialog, which doesn't
     * send an Allow header with UPDATE.
     */
    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                         &contact_uri, &target, &target,
                                         &caller_dlg),
                    NULL, { rc = -560; goto on_return; });
    pjsip_dlg_inc_session(caller_dlg, &mod_inv_oa_test);
    PJ_TEST_SUCCESS(pjsip_dlg_create_request(caller_dlg,
                                             &pjsip_invite_method, -1,
                                             &tdata),
                    NULL, { rc = -561; goto on_return; });
    PJ_TEST_SUCCESS(pjsip_create_sdp_body(tdata->pool,
                                          create_sdp(tdata->pool,
                                                     oa_sdp[0].offer),
                                          &tdata->msg->body),
                    NULL, { pjsip_tx_data_dec_ref(tdata);
                            rc = -562; goto on_return; });
    se = pjsip_sess_expires_hdr_create(tdata->pool);
    se->sess_expires = 90;
    se->refresher = pj_str("uas");
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)se);
    PJ_TEST_SUCCESS(pjsip_dlg_send_request(caller_dlg, tdata, -1, NULL),
                    NULL, { rc = -563; goto on_return; });
    WAIT_UNTIL(inv_test.uas &&
               inv_test.uas->state >= PJSIP_INV_STATE_CONNECTING,
               MAX_WAIT_TIME);
    uas = inv_test.uas;
    PJ_TEST_NOT_NULL(uas, NULL, { rc = -564; goto on_return; });
    PJ_TEST_EQ(uas->state, PJSIP_INV_STATE_CONNECTING, NULL,
               { rc = -565; goto on_return; });

    /* The refreshes are due after half of Session-Expires (45 s) */
    flush_events(50000);
    PJ_TEST_EQ(uac->state, PJSIP_INV_STATE_CONNECTING, "caller", rc = -570);
    PJ_TEST_EQ(uas->state, PJSIP_INV_STATE_CONNECTING, "callee", rc = -571);

on_return:
    if (uac) {
        pjsip_inv_terminate(uac, PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
        pjsip_inv_dec_ref(uac);
    }
    if (inv_test.uas) {
        pjsip_inv_terminate(inv_test.uas, PJSIP_SC_REQUEST_TERMINATED,
                            PJ_FALSE);
        pjsip_inv_dec_ref(inv_test.uas);
    }
    if (caller_dlg)
        pjsip_dlg_dec_session(caller_dlg, &mod_inv_oa_test);
    flush_events(100);
    pj_bzero(&inv_test, sizeof(inv_test));

    return rc;
}

/*
 * UPDATE and PRACK that the callee receives before any offer has been sent
 * or received, i.e. while it has no SDP negotiator, or with a body that
 * doesn't leave its negotiator ready to negotiate, must be answered rather
 * than trip an assertion.
 */
typedef enum no_neg_body
{
    NO_NEG_BODY_NONE,
    NO_NEG_BODY_SDP,
    NO_NEG_BODY_OTHER
} no_neg_body;

static int inv_no_neg_test(void)
{
    struct test_vec
    {
        const char     *title;
        pj_bool_t       offer_in_invite;
        pj_bool_t       prack;              /* Otherwise UPDATE         */
        no_neg_body     body;
        int             exp_code;
        pj_bool_t       exp_answer;
        int             exp_inv_code;       /* 0: call still early      */
        pj_bool_t       timer;              /* Callee refreshes the session
                                               and is not offered SDP   */
    } test_vec[] =
    {
        { "UPDATE without body before any offer",
          PJ_FALSE, PJ_FALSE, NO_NEG_BODY_NONE,  200, PJ_FALSE, 0 },
        { "UPDATE with offer before any offer",
          PJ_FALSE, PJ_FALSE, NO_NEG_BODY_SDP,   200, PJ_TRUE,  0 },
        { "UPDATE with non-SDP body before any offer",
          PJ_FALSE, PJ_FALSE, NO_NEG_BODY_OTHER, 488, PJ_FALSE, 0 },
        { "PRACK with offer before any offer",
          PJ_FALSE, PJ_TRUE,  NO_NEG_BODY_SDP,   200, PJ_TRUE,  0 },
        { "PRACK with non-SDP body before any offer",
          PJ_FALSE, PJ_TRUE,  NO_NEG_BODY_OTHER, 200, PJ_FALSE, 488 },
        { "PRACK with non-SDP body after the answer",
          PJ_TRUE,  PJ_TRUE,  NO_NEG_BODY_OTHER, 200, PJ_FALSE, 488 },
        { "UPDATE without body before any offer, with session timer",
          PJ_FALSE, PJ_FALSE, NO_NEG_BODY_NONE,  200, PJ_FALSE, 0,
          PJ_TRUE },
    };
    static const pjsip_method update_method =
    {
        PJSIP_OTHER_METHOD,
        { "UPDATE", 6 }
    };
    pj_str_t local = pj_str("sip:inv_no_neg_test@127.0.0.1");
    pj_str_t target = contact_uri;
    unsigned i, j;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(test_vec) && rc == 0; ++i) {
        const struct test_vec *t = &test_vec[i];
        pjsip_dialog *dlg;
        pjsip_tx_data *tdata;

        PJ_LOG(3,(THIS_FILE, "  %s", t->title));

        pj_bzero(&inv_test, sizeof(inv_test));
        pj_bzero(&no_neg, sizeof(no_neg));
        no_neg.offer_in_invite = t->offer_in_invite;
        no_neg.reliable = t->prack;
        no_neg.timer = t->timer;

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &contact_uri, &target, &target,
                                             &dlg),
                        NULL, return -600);
        pjsip_dlg_inc_session(dlg, &mod_inv_oa_test);
        PJ_TEST_SUCCESS(pjsip_dlg_add_usage(dlg, &mod_inv_oa_test, NULL),
                        NULL, { rc = -605; goto on_error; });

        /* INVITE, with an offer only if the callee is to answer in 183 */
        PJ_TEST_SUCCESS(pjsip_dlg_create_request(dlg, &pjsip_invite_method,
                                                 -1, &tdata),
                        NULL, { rc = -610; goto on_error; });
        if (t->offer_in_invite) {
            PJ_TEST_SUCCESS(pjsip_create_sdp_body(tdata->pool,
                                create_sdp(tdata->pool, oa_sdp[0].offer),
                                &tdata->msg->body),
                            NULL, { pjsip_tx_data_dec_ref(tdata);
                                    rc = -611; goto on_error; });
        }
        if (t->timer) {
            /* Let the callee refresh with UPDATE */
            pjsip_allow_hdr *allow = pjsip_allow_hdr_create(tdata->pool);

            allow->values[allow->count++] = pj_str("INVITE");
            allow->values[allow->count++] = update_method.name;
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)allow);
        }
        PJ_TEST_SUCCESS(pjsip_dlg_send_request(dlg, tdata, -1, NULL),
                        NULL, { rc = -612; goto on_error; });

        /* The logger may see the 18x before the dialog does, in another
         * thread: wait until the dialog has the To tag for the request.
         */
        for (j = 0; j < 100 && dlg->state != PJSIP_DIALOG_STATE_ESTABLISHED;
             ++j)
        {
            flush_events(20);
        }
        PJ_TEST_EQ(no_neg.prov_code, (t->offer_in_invite ? 183 : 180),
                   "provisional response", { rc = -620; goto on_error; });
        if (t->prack) {
            PJ_TEST_NEQ(no_neg.rseq, 0, "RSeq", { rc = -621;
                                                  goto on_error; });
        }

        if (!t->offer_in_invite) {
            /* The callee can't offer in an UPDATE before any offer/answer */
            pjsip_inv_session *uas = inv_test.uas;
            pjsip_tx_data *upd = NULL;
            pj_status_t status;

            pjsip_dlg_inc_lock(uas->dlg);
            status = pjsip_inv_update(uas, NULL,
                                      create_sdp(uas->dlg->pool,
                                                 oa_sdp[0].offer), &upd);
            pjsip_dlg_dec_lock(uas->dlg);
            PJ_TEST_EQ(status, PJ_EINVALIDOP, "UPDATE without negotiator",
                       { if (upd) pjsip_tx_data_dec_ref(upd);
                         rc = -625; goto on_error; });
        }

        /* UPDATE or PRACK in the early dialog */
        PJ_TEST_SUCCESS(pjsip_dlg_create_request(dlg,
                                                 (t->prack ?
                                                    &pjsip_prack_method :
                                                    &update_method),
                                                 -1, &tdata),
                        NULL, { rc = -630; goto on_error; });
        if (t->prack) {
            const pj_str_t rack_name = { "RAck", 4 };
            char rack_buf[40];
            pj_str_t rack;

            pj_ansi_snprintf(rack_buf, sizeof(rack_buf), "%u %d INVITE",
                             no_neg.rseq, no_neg.inv_cseq);
            rack = pj_str(rack_buf);
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)
                              pjsip_generic_string_hdr_create(tdata->pool,
                                                              &rack_name,
                                                              &rack));
        }
        if (t->timer) {
            /* The callee is the refresher */
            pjsip_sess_expires_hdr *se;

            se = pjsip_sess_expires_hdr_create(tdata->pool);
            se->sess_expires = 90;
            se->refresher = pj_str("uas");
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)se);
        }
        if (t->body == NO_NEG_BODY_SDP) {
            PJ_TEST_SUCCESS(pjsip_create_sdp_body(tdata->pool,
                                create_sdp(tdata->pool, oa_sdp[0].offer),
                                &tdata->msg->body),
                            NULL, { pjsip_tx_data_dec_ref(tdata);
                                    rc = -631; goto on_error; });
        } else if (t->body == NO_NEG_BODY_OTHER) {
            pj_str_t type = pj_str("application");
            pj_str_t subtype = pj_str("isup");
            pj_str_t data = pj_str("dummy");

            tdata->msg->body = pjsip_msg_body_create(tdata->pool, &type,
                                                     &subtype, &data);
        }
        PJ_TEST_SUCCESS(pjsip_dlg_send_request(dlg, tdata, -1, NULL),
                        NULL, { rc = -632; goto on_error; });

        for (j = 0; j < 100 && (no_neg.req_code == 0 ||
                                no_neg.inv_code < t->exp_inv_code); ++j)
        {
            flush_events(20);
        }
        flush_events(100);

        PJ_TEST_EQ(no_neg.req_code, t->exp_code, t->title,
                   { rc = -640; goto on_error; });
        if (t->exp_answer) {
            PJ_TEST_TRUE(no_neg.req_resp_has_sdp, t->title,
                         { rc = -641; goto on_error; });
        }
        PJ_TEST_EQ(no_neg.inv_code, t->exp_inv_code, t->title,
                   { rc = -642; goto on_error; });

        if (t->exp_answer && !t->prack) {
            /* The offer/answer is done, so no more SDP in the answer */
            pjsip_inv_session *uas = inv_test.uas;
            pjsip_tx_data *ans = NULL;
            pj_status_t status;

            pjsip_dlg_inc_lock(uas->dlg);
            status = pjsip_inv_answer(uas, 200, NULL,
                                      create_sdp(uas->dlg->pool,
                                                 oa_sdp[0].offer), &ans);
            pjsip_dlg_dec_lock(uas->dlg);
            PJ_TEST_EQ(status, PJMEDIA_SDPNEG_EINSTATE, "answer with SDP",
                       { if (status == PJ_SUCCESS) pjsip_tx_data_dec_ref(ans);
                         rc = -647; goto on_error; });
        }

        if (t->timer) {
            /* The refresh is due after half of Session-Expires (45 s). It is
             * sent again after the 422, and postponed after the 488, as it
             * needs SDP then. The call must survive it.
             */
            PJ_TEST_TRUE(no_neg.req_resp_has_se, t->title,
                         { rc = -645; goto on_error; });
            flush_events(50000);
            PJ_TEST_EQ(no_neg.refresh_cnt, 2, t->title,
                       { rc = -646; goto on_error; });
            PJ_TEST_EQ(inv_test.uas->state, PJSIP_INV_STATE_EARLY,
                       t->title, { rc = -643; goto on_error; });
            PJ_TEST_EQ(no_neg.inv_code, 0, t->title,
                       { rc = -644; goto on_error; });
        }

on_error:
        if (inv_test.uas) {
            if (inv_test.uas->state != PJSIP_INV_STATE_DISCONNECTED &&
                pjsip_inv_end_session(inv_test.uas, PJSIP_SC_DECLINE, NULL,
                                      &tdata) == PJ_SUCCESS && tdata)
            {
                pjsip_inv_send_msg(inv_test.uas, tdata);
            }
            flush_events(100);
            pjsip_inv_dec_ref(inv_test.uas);
            inv_test.uas = NULL;
        }
        pjsip_dlg_dec_session(dlg, &mod_inv_oa_test);
        flush_events(100);
    }

    return rc;
}

/*
 * A Content-Type header in an INVITE with an SDP offer, such as one taken
 * from the target URI, must not hide the offer. The callee answers in an
 * unreliable 183 and then in a 200 with a changed answer, which the caller
 * negotiates again with its original offer.
 */
static int inv_target_hdr_test(void)
{
    struct test_vec
    {
        const char     *title;
        const char     *uri_hdr;            /* Header in the target URI */
        const char     *ctype;              /* Content-Type header type,
                                               subtype to add          */
        const char     *ctype_sub;
    } test_vec[] =
    {
        { "Content-Type in the target URI",
          "?Content-Type=text/plain", NULL, NULL },
        { "multipart Content-Type in the target URI",
          "?Content-Type=multipart/mixed", NULL, NULL },
        { "Content-Type header in the INVITE",
          "", "text", "plain" },
        { "multipart Content-Type header in the INVITE",
          "", "multipart", "mixed" },
    };
    pj_str_t local = pj_str("sip:inv_target_hdr_test@127.0.0.1");
    char target_buf[160];
    unsigned i, j;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(test_vec) && rc == 0; ++i) {
        const struct test_vec *t = &test_vec[i];
        const pjmedia_sdp_session *sdp;
        pjmedia_sdp_session *answer;
        pjsip_dialog *dlg;
        pjsip_tx_data *tdata;
        pj_str_t target;
        unsigned port;

        PJ_LOG(3,(THIS_FILE, "  %s", t->title));

        pj_bzero(&inv_test, sizeof(inv_test));

        pj_ansi_snprintf(target_buf, sizeof(target_buf), "%.*s%s",
                         (int)contact_uri.slen, contact_uri.ptr,
                         t->uri_hdr);
        target = pj_str(target_buf);

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &local, &target, &target,
                                             &dlg),
                        NULL, return -700);
        PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                             create_sdp(dlg->pool,
                                                        oa_sdp[0].offer),
                                             0, &inv_test.uac),
                        NULL, return -701);
        pjsip_inv_add_ref(inv_test.uac);

        PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                        { rc = -710; goto on_error; });
        if (t->ctype) {
            pjsip_ctype_hdr *ctype = pjsip_ctype_hdr_create(tdata->pool);

            pjsip_media_type_init2(&ctype->media, (char*)t->ctype,
                                   (char*)t->ctype_sub);
            pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)ctype);
        } else {
            PJ_TEST_TRUE(pjsip_msg_find_hdr(tdata->msg, PJSIP_H_CONTENT_TYPE,
                                            NULL) == NULL,
                         "Content-Type taken from the target URI",
                         { pjsip_tx_data_dec_ref(tdata);
                           rc = -711; goto on_error; });
        }
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -712; goto on_error; });

        for (j = 0; j < 100 && (!inv_test.uas ||
                                inv_test.uac->state !=
                                    PJSIP_INV_STATE_EARLY); ++j)
        {
            flush_events(20);
        }
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_EARLY,
                   "caller got no 183", { rc = -720; goto on_error; });
        PJ_TEST_NOT_NULL(inv_test.uas, NULL, { rc = -721; goto on_error; });

        /* 200 with a changed answer */
        PJ_TEST_SUCCESS(pjsip_inv_answer(inv_test.uas, 200, NULL, NULL,
                                         &tdata),
                        NULL, { rc = -730; goto on_error; });
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(inv_test.uas->neg,
                                                         &sdp),
                        NULL, { pjsip_tx_data_dec_ref(tdata);
                                rc = -731; goto on_error; });
        answer = pjmedia_sdp_session_clone(tdata->pool, sdp);
        answer->origin.version++;
        answer->media[0]->desc.port += 2;
        port = answer->media[0]->desc.port;
        PJ_TEST_SUCCESS(pjsip_create_sdp_body(tdata->pool, answer,
                                              &tdata->msg->body),
                        NULL, { pjsip_tx_data_dec_ref(tdata);
                                rc = -732; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                        { rc = -733; goto on_error; });

        for (j = 0; j < 100 && inv_test.uac->state !=
                                   PJSIP_INV_STATE_CONFIRMED; ++j)
        {
            flush_events(20);
        }
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_CONFIRMED, NULL,
                   { rc = -740; goto on_error; });
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_remote(inv_test.uac->neg,
                                                          &sdp),
                        NULL, { rc = -741; goto on_error; });
        PJ_TEST_EQ(sdp->media[0]->desc.port, port,
                   "changed answer not negotiated",
                   { rc = -742; goto on_error; });

on_error:
        if (inv_test.uac->state == PJSIP_INV_STATE_NULL) {
            /* INVITE not sent */
            pjsip_inv_terminate(inv_test.uac, PJSIP_SC_REQUEST_TERMINATED,
                                PJ_FALSE);
        } else if (inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED &&
                   pjsip_inv_end_session(inv_test.uac,
                                         PJSIP_SC_REQUEST_TERMINATED,
                                         NULL, &tdata) == PJ_SUCCESS &&
                   tdata)
        {
            pjsip_inv_send_msg(inv_test.uac, tdata);
        }
        flush_events(100);
        pjsip_inv_dec_ref(inv_test.uac);
        if (inv_test.uas) {
            pjsip_inv_dec_ref(inv_test.uas);
            inv_test.uas = NULL;
        }
        flush_events(100);
    }

    return rc;
}

/*
 * A request of the caller is challenged around the time the callee ends the
 * call, which destroys the caller's session, as nothing else references it.
 * The dialog stays for the transaction of the request, and the caller has a
 * credential for the challenge. The request must not be resent through the
 * session that is gone, nor the session disconnected again:
 *  - the challenge comes after the session is destroyed, or
 *  - it comes before, the application defers it, and answers or abandons it
 *    after the session is destroyed.
 */
static int inv_late_auth_test(void)
{
    enum { LATE_CHALLENGE, LATE_SEND, LATE_ABANDON };
    static const pjsip_method update_method =
    {
        PJSIP_OTHER_METHOD, { "UPDATE", 6 }
    };
    struct test_vec
    {
        const char     *title;
        int             type;
    } test_vec[] =
    {
        { "challenge to a request after the session is destroyed",
          LATE_CHALLENGE },
        { "deferred challenge answered after the session is destroyed",
          LATE_SEND },
        { "deferred BYE challenge abandoned after the session is destroyed",
          LATE_ABANDON },
    };
    pj_str_t local = pj_str("sip:inv_late_auth_test@127.0.0.1");
    pj_str_t target = contact_uri;
    char local_contact_buf[80];
    pj_str_t contact;
    unsigned i;
    int rc = 0;

    /* The callee sends its BYE to the caller's Contact */
    pj_ansi_snprintf(local_contact_buf, sizeof(local_contact_buf),
                     "sip:inv_late_auth_test@%s",
                     pj_ansi_strchr(contact_buf, '@') + 1);
    contact = pj_str(local_contact_buf);

    for (i = 0; i < PJ_ARRAY_SIZE(test_vec) && rc == 0; ++i) {
        const struct test_vec *t = &test_vec[i];
        pjsip_dialog *dlg;
        pjsip_cred_info cred;
        pjsip_tx_data *tdata;

        PJ_LOG(3,(THIS_FILE, "  %s", t->title));

        pj_bzero(&inv_test, sizeof(inv_test));
        pj_bzero(&late_auth, sizeof(late_auth));
        late_auth.method = (t->type == LATE_ABANDON) ?
                           pjsip_get_bye_method() : &update_method;
        late_auth.hold = PJ_TRUE;

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &contact, &target, &target,
                                             &dlg),
                        NULL, return -900);

        /* Keep the dialog, and with it the memory of its session, for the
         * test to check them after the session is destroyed.
         */
        pjsip_dlg_inc_session(dlg, &mod_inv_oa_test);

        pj_bzero(&cred, sizeof(cred));
        cred.realm = pj_str("*");
        cred.scheme = pj_str("digest");
        cred.username = pj_str("user");
        cred.data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
        cred.data = pj_str("secret");
        PJ_TEST_SUCCESS(pjsip_auth_clt_set_credentials(&dlg->auth_sess, 1,
                                                       &cred),
                        NULL, { rc = -901; goto on_error; });
        if (t->type != LATE_CHALLENGE) {
            pjsip_auth_clt_async_setting async_opt;

            pj_bzero(&async_opt, sizeof(async_opt));
            async_opt.cb = &late_auth_on_challenge;
            PJ_TEST_SUCCESS(pjsip_auth_clt_async_configure(&dlg->auth_sess,
                                                           &async_opt),
                            NULL, { rc = -902; goto on_error; });
        }

        PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                             create_sdp(dlg->pool,
                                                        oa_sdp[0].offer),
                                             0, &inv_test.uac),
                        NULL, { rc = -903; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                        { rc = -910; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -911; goto on_error; });

        WAIT_UNTIL(inv_test.uas &&
                   inv_test.uas->state == PJSIP_INV_STATE_CONFIRMED &&
                   inv_test.uac->state == PJSIP_INV_STATE_CONFIRMED,
                   MAX_WAIT_TIME);
        PJ_TEST_NOT_NULL(inv_test.uas, NULL, { rc = -920; goto on_error; });
        PJ_TEST_EQ(inv_test.uas->state, PJSIP_INV_STATE_CONFIRMED, NULL,
                   { rc = -921; goto on_error; });
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_CONFIRMED, NULL,
                   { rc = -922; goto on_error; });

        /* The caller's request, which the callee leaves unanswered */
        if (t->type == LATE_ABANDON) {
            PJ_TEST_SUCCESS(pjsip_inv_end_session(inv_test.uac, PJSIP_SC_OK,
                                                  NULL, &tdata),
                            NULL, { rc = -930; goto on_error; });
        } else {
            PJ_TEST_SUCCESS(pjsip_inv_update(inv_test.uac, NULL, NULL,
                                             &tdata),
                            NULL, { rc = -930; goto on_error; });
        }
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -931; goto on_error; });
        WAIT_UNTIL(late_auth.rdata, MAX_WAIT_TIME);
        PJ_TEST_NOT_NULL(late_auth.rdata, "callee got no request",
                         { rc = -932; goto on_error; });

        if (t->type == LATE_CHALLENGE) {
            rc = late_auth_callee_bye(dlg);
            if (rc != 0)
                goto on_error;
        }

        rc = late_auth_challenge();
        if (rc != 0)
            goto on_error;

        if (t->type == LATE_CHALLENGE) {
            /* Likewise, wait for the challenge to be processed */
            WAIT_UNTIL(late_auth.resp_cnt > 0, MAX_WAIT_TIME);
            PJ_TEST_GT(late_auth.resp_cnt, 0, "caller got no challenge",
                       { rc = -970; goto on_error; });
            flush_events(500);
            pjsip_dlg_inc_lock(dlg);
            pjsip_dlg_dec_lock(dlg);
        } else {
            pj_status_t status;

            WAIT_UNTIL(late_auth.token, MAX_WAIT_TIME);
            PJ_TEST_NOT_NULL(late_auth.token, "challenge was not deferred",
                             { rc = -971; goto on_error; });
            PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_CONFIRMED, NULL,
                       { rc = -972; goto on_error; });

            rc = late_auth_callee_bye(dlg);
            if (rc != 0)
                goto on_error;

            if (t->type == LATE_SEND) {
                status = pjsip_auth_clt_async_send_req(late_auth.sess,
                                                       late_auth.token,
                                                       late_auth.tdata);
                late_auth.token = NULL;
                PJ_TEST_EQ(status, PJSIP_ESESSIONTERMINATED,
                           "deferred challenge answered",
                           { rc = -973; goto on_error; });
            } else {
                pjsip_tx_data_dec_ref(late_auth.tdata);
                status = pjsip_auth_clt_async_abandon(late_auth.sess,
                                                      late_auth.token);
                late_auth.token = NULL;
                PJ_TEST_SUCCESS(status, NULL, { rc = -974; goto on_error; });
            }
            flush_events(100);
        }
        PJ_TEST_EQ(late_auth.auth_cnt, 0,
                   "request resent by the destroyed session",
                   { rc = -980; goto on_error; });

on_error:
        late_auth.hold = PJ_FALSE;
        if (late_auth.token) {
            pjsip_tx_data_dec_ref(late_auth.tdata);
            pjsip_auth_clt_async_abandon(late_auth.sess, late_auth.token);
            late_auth.token = NULL;
        }
        if (late_auth.rdata) {
            pjsip_rx_data_free_cloned(late_auth.rdata);
            late_auth.rdata = NULL;
        }
        if (inv_test.uac &&
            inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED)
        {
            pjsip_inv_terminate(inv_test.uac, PJSIP_SC_REQUEST_TERMINATED,
                                PJ_FALSE);
        }
        if (inv_test.uas) {
            if (inv_test.uas->state != PJSIP_INV_STATE_DISCONNECTED) {
                pjsip_inv_terminate(inv_test.uas,
                                    PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
            }
            pjsip_inv_dec_ref(inv_test.uas);
            inv_test.uas = NULL;
        }
        flush_events(100);
        pjsip_dlg_dec_session(dlg, &mod_inv_oa_test);
    }

    return rc;
}

/*
 * The caller answers the offer of an unreliable 183, but rejects the 200
 * that follows, as it lacks the session timer the caller requires. It ends
 * the call with BYE, without ACKing the 200 and so without sending its
 * answer. The callee keeps retransmitting the 200, which the caller must
 * still ACK once its session is disconnected, whether destroyed or still
 * referenced by the application, without negotiating the answer.
 */
static int inv_late_2xx_test(void)
{
    struct test_vec
    {
        const char     *title;
        pj_bool_t       destroy;            /* Release caller's session */
    } test_vec[] =
    {
        { "late 2xx after the caller's session is destroyed",  PJ_TRUE },
        { "late 2xx after the caller's session is disconnected", PJ_FALSE },
    };
    pj_str_t local = pj_str("sip:inv_late_2xx_test@127.0.0.1");
    pj_str_t target = contact_uri;
    unsigned i;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(test_vec) && rc == 0; ++i) {
        const struct test_vec *t = &test_vec[i];
        pj_bool_t uac_ref = PJ_FALSE;
        pjsip_dialog *dlg;
        pjsip_tx_data *tdata;

        PJ_LOG(3,(THIS_FILE, "  %s", t->title));

        pj_bzero(&inv_test, sizeof(inv_test));
        pj_bzero(&late_2xx, sizeof(late_2xx));
        late_2xx.call_id.ptr = late_2xx.call_id_buf;

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &local, &target, &target, &dlg),
                        NULL, return -800);
        pj_strncpy(&late_2xx.call_id, &dlg->call_id->id,
                   sizeof(late_2xx.call_id_buf));
        PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg, NULL,
                                             PJSIP_INV_SUPPORT_TIMER |
                                             PJSIP_INV_REQUIRE_TIMER,
                                             &inv_test.uac),
                        NULL, return -801);
        pjsip_inv_add_ref(inv_test.uac);
        uac_ref = PJ_TRUE;

        PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                        { rc = -810; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -811; goto on_error; });

        /* The state is set before the 183 is fully processed: wait for the
         * thread processing it to release the dialog.
         */
        WAIT_UNTIL(inv_test.uas &&
                   inv_test.uac->state == PJSIP_INV_STATE_EARLY,
                   MAX_WAIT_TIME);
        pjsip_dlg_inc_lock(dlg);
        pjsip_dlg_dec_lock(dlg);
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_EARLY,
                   "caller got no 183", { rc = -820; goto on_error; });
        PJ_TEST_NOT_NULL(inv_test.uas, NULL, { rc = -821; goto on_error; });
        PJ_TEST_NOT_NULL(inv_test.uac->neg, "caller got no offer",
                         { rc = -822; goto on_error; });
        PJ_TEST_EQ(pjmedia_sdp_neg_get_state(inv_test.uac->neg),
                   PJMEDIA_SDP_NEG_STATE_WAIT_NEGO, "caller has no answer",
                   { rc = -823; goto on_error; });

        PJ_TEST_SUCCESS(pjsip_inv_answer(inv_test.uas, 200, NULL, NULL,
                                         &tdata),
                        NULL, { rc = -830; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                        { rc = -831; goto on_error; });

        /* Likewise, the stack drops its reference after setting the state */
        WAIT_UNTIL(inv_test.uac->state == PJSIP_INV_STATE_DISCONNECTED,
                   MAX_WAIT_TIME);
        pjsip_dlg_inc_lock(dlg);
        pjsip_dlg_dec_lock(dlg);
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_DISCONNECTED,
                   "caller didn't end the call",
                   { rc = -840; goto on_error; });
        PJ_TEST_EQ(late_2xx.ack_cnt, 0, "caller ACKed the 200",
                   { rc = -841; goto on_error; });

        if (t->destroy) {
            /* Its dialog stays, for the BYE transaction, and receives the
             * retransmissions of the 200.
             */
            uac_ref = PJ_FALSE;
            PJ_TEST_EQ(pjsip_inv_dec_ref(inv_test.uac), PJ_EGONE,
                       "caller's session was not destroyed",
                       { rc = -850; goto on_error; });
        }

        WAIT_UNTIL(late_2xx.ack_cnt > 0, MAX_WAIT_TIME);
        PJ_TEST_GTE(late_2xx.ok_cnt, 2, "200 was not retransmitted",
                    { rc = -860; goto on_error; });
        PJ_TEST_GT(late_2xx.ack_cnt, 0, "late 200 was not ACKed",
                   { rc = -861; goto on_error; });
        PJ_TEST_EQ(inv_test.uac_update_cnt, 0,
                   "media update of the disconnected session",
                   { rc = -862; goto on_error; });

on_error:
        if (uac_ref) {
            if (inv_test.uac->state == PJSIP_INV_STATE_NULL) {
                pjsip_inv_terminate(inv_test.uac,
                                    PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
            } else if (inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED &&
                       pjsip_inv_end_session(inv_test.uac,
                                             PJSIP_SC_REQUEST_TERMINATED,
                                             NULL, &tdata) == PJ_SUCCESS &&
                       tdata)
            {
                pjsip_inv_send_msg(inv_test.uac, tdata);
            }
            flush_events(100);
            pjsip_inv_dec_ref(inv_test.uac);
        }
        if (inv_test.uas) {
            if (inv_test.uas->state != PJSIP_INV_STATE_DISCONNECTED) {
                pjsip_inv_terminate(inv_test.uas,
                                    PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
            }
            pjsip_inv_dec_ref(inv_test.uas);
            inv_test.uas = NULL;
        }
        flush_events(100);
    }

    return rc;
}

/*
 * The callee answers 180 and then 302, and the application of the caller
 * leaves the redirect pending. Its session has no INVITE transaction then,
 * but must handle a BYE or an INVITE of the callee, and its application
 * must be able to end it or stop the redirect. The redirect can't be
 * processed again afterwards, and the dialog session kept for it must be
 * released once.
 */
static int inv_redirect_pending_test(void)
{
    enum { CALLEE_BYE, CALLEE_INVITE, CALLER_END, CALLER_STOP };
    struct test_vec
    {
        const char     *title;
        int             type;
    } test_vec[] =
    {
        { "BYE from the callee while a redirect is pending", CALLEE_BYE },
        { "INVITE from the callee while a redirect is pending",
          CALLEE_INVITE },
        { "caller ends the session while a redirect is pending",
          CALLER_END },
        { "caller stops a pending redirect", CALLER_STOP },
    };
    pj_str_t local = pj_str("sip:inv_redirect_test@127.0.0.1");
    pj_str_t target = contact_uri;
    char local_contact_buf[80];
    pj_str_t contact;
    unsigned i;
    int rc = 0;

    /* The callee sends its requests to the caller's Contact */
    pj_ansi_snprintf(local_contact_buf, sizeof(local_contact_buf),
                     "sip:inv_redirect_test@%s",
                     pj_ansi_strchr(contact_buf, '@') + 1);
    contact = pj_str(local_contact_buf);

    for (i = 0; i < PJ_ARRAY_SIZE(test_vec) && rc == 0; ++i) {
        const struct test_vec *t = &test_vec[i];
        pjsip_dialog *dlg;
        pjsip_tx_data *tdata;
        pj_status_t status;

        PJ_LOG(3,(THIS_FILE, "  %s", t->title));

        pj_bzero(&inv_test, sizeof(inv_test));
        pj_bzero(&redirect, sizeof(redirect));
        redirect.pending = PJ_TRUE;

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &contact, &target, &target,
                                             &dlg),
                        NULL, return -1000);

        /* Keep the dialog, to check its session count after the session
         * is destroyed.
         */
        pjsip_dlg_inc_session(dlg, &mod_inv_oa_test);

        PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                             create_sdp(dlg->pool,
                                                        oa_sdp[0].offer),
                                             0, &inv_test.uac),
                        NULL, { rc = -1001; goto on_error; });
        pjsip_inv_add_ref(inv_test.uac);

        PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                        { rc = -1010; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -1011; goto on_error; });

        WAIT_UNTIL(redirect.redirect &&
                   inv_test.uac->state == PJSIP_INV_STATE_EARLY,
                   MAX_WAIT_TIME);
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_EARLY,
                   "caller got no 180", { rc = -1020; goto on_error; });

        tdata = redirect.redirect;
        redirect.redirect = NULL;
        PJ_TEST_SUCCESS(pjsip_dlg_send_response(redirect.callee_dlg,
                                                redirect.callee_tsx, tdata),
                        NULL, { rc = -1021; goto on_error; });
        WAIT_UNTIL(redirect.redirect_cnt > 0, MAX_WAIT_TIME);
        PJ_TEST_EQ(redirect.redirect_cnt, 1, "redirect not pending",
                   { rc = -1022; goto on_error; });
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_EARLY, NULL,
                   { rc = -1023; goto on_error; });

        if (t->type == CALLEE_BYE || t->type == CALLEE_INVITE) {
            PJ_TEST_SUCCESS(pjsip_dlg_create_request(
                                redirect.callee_dlg,
                                (t->type == CALLEE_BYE ?
                                    pjsip_get_bye_method() :
                                    pjsip_get_invite_method()),
                                -1, &tdata),
                            NULL, { rc = -1030; goto on_error; });
            PJ_TEST_SUCCESS(pjsip_endpt_send_request(endpt, tdata, -1, NULL,
                                                     &redirect_on_req_result),
                            NULL, { rc = -1031; goto on_error; });
            WAIT_UNTIL(redirect.req_code >= 200, MAX_WAIT_TIME);
        }

        if (t->type == CALLEE_BYE) {
            PJ_TEST_EQ(redirect.req_code, PJSIP_SC_OK, t->title,
                       { rc = -1032; goto on_error; });
        } else if (t->type == CALLEE_INVITE) {
            PJ_TEST_EQ(redirect.req_code, PJSIP_SC_REQUEST_PENDING, t->title,
                       { rc = -1033; goto on_error; });
            PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_EARLY, t->title,
                       { rc = -1034; goto on_error; });
        }

        if (t->type == CALLEE_INVITE || t->type == CALLER_END) {
            /* Nothing to CANCEL */
            tdata = NULL;
            PJ_TEST_SUCCESS(pjsip_inv_end_session(inv_test.uac,
                                                  PJSIP_SC_DECLINE, NULL,
                                                  &tdata),
                            t->title, { rc = -1040; goto on_error; });
            PJ_TEST_TRUE(tdata == NULL, "request to end the session",
                         { pjsip_tx_data_dec_ref(tdata);
                           rc = -1041; goto on_error; });
        } else if (t->type == CALLER_STOP) {
            PJ_TEST_SUCCESS(pjsip_inv_process_redirect(inv_test.uac,
                                                       PJSIP_REDIRECT_STOP,
                                                       NULL),
                            t->title, { rc = -1042; goto on_error; });
        }
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_DISCONNECTED,
                   t->title, { rc = -1050; goto on_error; });

        /* The redirect is no longer pending */
        status = pjsip_inv_process_redirect(inv_test.uac,
                                            PJSIP_REDIRECT_ACCEPT, NULL);
        PJ_TEST_EQ(status, PJ_EINVALIDOP, "redirect processed again",
                   { rc = -1051; goto on_error; });
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_DISCONNECTED,
                   t->title, { rc = -1052; goto on_error; });

        /* Destroy the session: only the test's dialog session remains */
        pjsip_inv_dec_ref(inv_test.uac);
        inv_test.uac = NULL;
        flush_events(100);
        pjsip_dlg_inc_lock(dlg);
        pjsip_dlg_dec_lock(dlg);
        PJ_TEST_EQ(dlg->sess_count, 1, "dialog session count",
                   { rc = -1053; goto on_error; });

on_error:
        redirect.pending = PJ_FALSE;
        if (redirect.redirect) {
            pjsip_tx_data_dec_ref(redirect.redirect);
            redirect.redirect = NULL;
        }
        if (inv_test.uac) {
            if (inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED) {
                pjsip_inv_terminate(inv_test.uac,
                                    PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
            }
            pjsip_inv_dec_ref(inv_test.uac);
            inv_test.uac = NULL;
        }
        flush_events(100);
        if (redirect.callee_dlg)
            pjsip_dlg_dec_session(redirect.callee_dlg, &mod_inv_oa_test);
        pjsip_dlg_dec_session(dlg, &mod_inv_oa_test);
    }

    return rc;
}

/*
 * The callee answers the offer in a 183, and then redirects or challenges the
 * INVITE. The caller sends its offer again, so the SDP in the 200 that
 * follows, here with more media lines than the offer, is an answer.
 */
static int inv_restart_test(void)
{
    char *locals[] = { "sip:inv_restart_302_test@127.0.0.1",
                       "sip:inv_restart_401_test@127.0.0.1" };
    unsigned i, j;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(locals) && rc == 0; ++i) {
        pj_str_t local = pj_str(locals[i]);
        pj_str_t target = contact_uri;
        const pjmedia_sdp_session *sdp = NULL;
        pjsip_cred_info cred;
        pjsip_dialog *dlg;
        pjsip_tx_data *tdata;

        PJ_LOG(3,(THIS_FILE, "  %s after early media",
                  (i == 0 ? "redirection" : "challenge")));

        pj_bzero(&inv_test, sizeof(inv_test));
        pj_bzero(&restart, sizeof(restart));
        restart.active = PJ_TRUE;

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &local, &target, &target, &dlg),
                        NULL, return -1100);
        pj_bzero(&cred, sizeof(cred));
        cred.realm = pj_str("*");
        cred.scheme = pj_str("digest");
        cred.username = pj_str("user");
        cred.data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
        cred.data = pj_str("password");
        pjsip_auth_clt_set_credentials(&dlg->auth_sess, 1, &cred);

        PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                             create_sdp(dlg->pool,
                                                        oa_sdp[0].offer),
                                             0, &inv_test.uac),
                        NULL, return -1101);
        pjsip_inv_add_ref(inv_test.uac);
        PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                        { rc = -1110; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -1111; goto on_error; });

        WAIT_UNTIL(restart.invite_cnt == 1 && restart.update_cnt == 1 &&
                   inv_test.uac->state == PJSIP_INV_STATE_EARLY,
                   MAX_WAIT_TIME);
        PJ_TEST_EQ(restart.update_cnt, 1, "no early media",
                   { rc = -1120; goto on_error; });
        PJ_TEST_NOT_NULL(restart.final, NULL,
                         { rc = -1121; goto on_error; });

        tdata = restart.final;
        restart.final = NULL;
        PJ_TEST_SUCCESS(pjsip_dlg_send_response(restart.callee_dlg[0],
                                                restart.callee_tsx, tdata),
                        NULL, { rc = -1122; goto on_error; });

        WAIT_UNTIL(inv_test.uac->state == PJSIP_INV_STATE_CONFIRMED,
                   MAX_WAIT_TIME);
        pjsip_dlg_inc_lock(dlg);
        pjsip_dlg_dec_lock(dlg);
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_CONFIRMED,
                   "call not confirmed", { rc = -1130; goto on_error; });
        PJ_TEST_EQ(restart.invite_cnt, 2, NULL,
                   { rc = -1131; goto on_error; });
        PJ_TEST_EQ(restart.offer_cnt, 0, "answer was taken as an offer",
                   { rc = -1132; goto on_error; });
        PJ_TEST_EQ(restart.update_cnt, 2, "answer was not negotiated",
                   { rc = -1133; goto on_error; });
        PJ_TEST_SUCCESS(pjmedia_sdp_neg_get_active_local(inv_test.uac->neg,
                                                         &sdp),
                        NULL, { rc = -1134; goto on_error; });
        PJ_TEST_EQ(sdp->media_count, 1, NULL,
                   { rc = -1135; goto on_error; });

on_error:
        if (restart.final)
            pjsip_tx_data_dec_ref(restart.final);
        if (inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED) {
            pjsip_inv_terminate(inv_test.uac, PJSIP_SC_REQUEST_TERMINATED,
                                PJ_FALSE);
        }
        pjsip_inv_dec_ref(inv_test.uac);
        inv_test.uac = NULL;
        flush_events(100);
        for (j = 0; j < PJ_ARRAY_SIZE(restart.callee_dlg); ++j) {
            if (restart.callee_dlg[j]) {
                pjsip_dlg_dec_session(restart.callee_dlg[j],
                                      &mod_inv_oa_test);
            }
        }
        restart.active = PJ_FALSE;
    }

    return rc;
}

/* The callee answers an INVITE after the 487, which must be refused */
static int cancel_late_answer(void)
{
    pjsip_inv_session *uas = inv_test.uas;
    pjsip_tx_data *tdata = NULL;
    pj_status_t status;

    if (cancel_test.unsent) {
        pjsip_tx_data_add_ref(cancel_test.unsent);
        PJ_TEST_EQ(pjsip_inv_send_msg(uas, cancel_test.unsent), PJ_EINVALIDOP,
                   "response after 487", return -1260);
    }

    status = pjsip_inv_answer(uas, 200, NULL, NULL, &tdata);
    PJ_TEST_EQ(status, PJ_EINVALIDOP, "answer after 487",
               { if (status == PJ_SUCCESS) pjsip_tx_data_dec_ref(tdata);
                 return -1261; });

    if (uas->state == PJSIP_INV_STATE_CONFIRMED) {
        PJ_TEST_EQ(pjmedia_sdp_neg_get_state(uas->neg),
                   PJMEDIA_SDP_NEG_STATE_DONE, "offer still pending",
                   return -1263);
        PJ_TEST_EQ(pjsip_inv_set_sdp_answer(uas,
                                            create_sdp(uas->dlg->pool,
                                                       oa_sdp[0].answer)),
                   PJMEDIA_SDPNEG_EINSTATE, "SDP answer after 487",
                   return -1262);
    }
    return 0;
}

/* The same while the callee has sent its own re-INVITE, with the CSeq of the
 * cancelled one.
 */
static int cancel_late_answer_glare(const pjsip_tx_data *invite)
{
    pjsip_inv_session *uas = inv_test.uas;
    const pjsip_cseq_hdr *cseq;
    pjsip_tx_data *tdata;

    cseq = (const pjsip_cseq_hdr*)
           pjsip_msg_find_hdr(invite->msg, PJSIP_H_CSEQ, NULL);
    pjsip_dlg_inc_lock(uas->dlg);
    uas->dlg->local.cseq = cseq->cseq;
    pjsip_dlg_dec_lock(uas->dlg);

    PJ_TEST_SUCCESS(pjsip_inv_reinvite(uas, NULL,
                                       create_sdp(uas->dlg->pool,
                                                  oa_sdp[0].answer),
                                       &tdata),
                    NULL, return -1270);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(uas, tdata), NULL, return -1271);

    pjsip_tx_data_add_ref(cancel_test.unsent);
    PJ_TEST_EQ(pjsip_inv_send_msg(uas, cancel_test.unsent), PJ_EINVALIDOP,
               "response during own re-INVITE", return -1272);

    WAIT_UNTIL(!uas->invite_tsx && !inv_test.uac->invite_tsx, MAX_WAIT_TIME);
    PJ_TEST_EQ(pjmedia_sdp_neg_get_state(uas->neg),
               PJMEDIA_SDP_NEG_STATE_DONE, "own re-INVITE", return -1273);
    return 0;
}

static void add_siprec_metadata(pjsip_tx_data *tdata)
{
    pj_str_t type = pj_str("application");
    pj_str_t subtype = pj_str("rs-metadata+xml");
    pj_str_t data = pj_str("<recording/>");
    pjsip_msg_body *body = pjsip_multipart_create(tdata->pool, NULL, NULL);
    pjsip_multipart_part *part;

    part = pjsip_multipart_create_part(tdata->pool);
    part->body = tdata->msg->body;
    pjsip_multipart_add_part(tdata->pool, body, part);
    part = pjsip_multipart_create_part(tdata->pool);
    part->body = pjsip_msg_body_create(tdata->pool, &type, &subtype, &data);
    pjsip_multipart_add_part(tdata->pool, body, part);
    tdata->msg->body = body;
}

/* Send an INVITE or re-INVITE that the callee keeps, and then cancel it */
static int cancel_held_invite(pjsip_tx_data *invite)
{
    pjsip_dialog *dlg = inv_test.uac->dlg;
    pjsip_tx_data *cancel;
    int rc = 0;

    cancel_test.hold = PJ_TRUE;
    cancel_test.received = PJ_FALSE;
    cancel_test.inv_code = cancel_test.cancel_code = 0;

    pjsip_tx_data_add_ref(invite);
    PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, invite), NULL,
                    { rc = -1210; goto on_return; });
    WAIT_UNTIL(cancel_test.received, MAX_WAIT_TIME);
    PJ_TEST_TRUE(cancel_test.received, "INVITE not received",
                 { rc = -1211; goto on_return; });
    cancel_test.hold = PJ_FALSE;

    /* pjsip_inv_end_session() would wait for a provisional response */
    PJ_TEST_SUCCESS(pjsip_endpt_create_cancel(endpt, invite, &cancel), NULL,
                    { rc = -1212; goto on_return; });
    PJ_TEST_SUCCESS(pjsip_dlg_send_request(dlg, cancel, -1, NULL), NULL,
                    { rc = -1213; goto on_return; });
    WAIT_UNTIL(cancel_test.cancel_code != 0, MAX_WAIT_TIME);
    PJ_TEST_EQ(cancel_test.cancel_code, 200, "response to CANCEL",
               { rc = -1214; goto on_return; });

    if (cancel_test.answer == CANCEL_NO_ANSWER) {
        /* The callee doesn't know yet, its answer is replaced with 487 */
        pjsip_tx_data *tdata = NULL;

        flush_events(100);
        PJ_TEST_EQ(cancel_test.inv_code, 0, "INVITE already answered",
                   { rc = -1215; goto on_return; });
        PJ_TEST_NOT_NULL(cancel_test.rdata, NULL,
                         { rc = -1216; goto on_return; });
        PJ_TEST_SUCCESS(pjsip_inv_initial_answer(inv_test.uas,
                                                 cancel_test.rdata, 180,
                                                 NULL, NULL, &tdata),
                        NULL, { rc = -1217; goto on_return; });
        if (cancel_test.no_offer) {
            /* Not sent, so the next one is replaced as well */
            cancel_test.unsent = tdata;
            PJ_TEST_SUCCESS(pjsip_inv_answer(inv_test.uas, 200, NULL,
                                             create_sdp(dlg->pool,
                                                        oa_sdp[0].answer),
                                             &tdata),
                            NULL, { rc = -1221; goto on_return; });
        }
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                        { rc = -1218; goto on_return; });

        /* Too late now, most likely not ACK-ed yet */
        rc = cancel_late_answer();
        if (rc != 0)
            goto on_return;
    }

    if (cancel_test.answer >= CANCEL_UNSENT_OK && !cancel_test.no_offer) {
        /* The callee uses the new SDP already, so it can still send the 200 */
        pjsip_tx_data *tdata = cancel_test.unsent;

        cancel_test.unsent = NULL;
        flush_events(100);
        PJ_TEST_EQ(cancel_test.inv_code, 0, "INVITE already answered",
                   { pjsip_tx_data_dec_ref(tdata);
                     rc = -1222; goto on_return; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uas, tdata), NULL,
                        { rc = -1223; goto on_return; });
        WAIT_UNTIL(cancel_test.inv_code != 0, MAX_WAIT_TIME);
        PJ_TEST_EQ(cancel_test.inv_code, 200, "response to INVITE",
                   { rc = -1224; goto on_return; });
        goto on_return;
    }

    WAIT_UNTIL(cancel_test.inv_code != 0, MAX_WAIT_TIME);
    PJ_TEST_EQ(cancel_test.inv_code, PJSIP_SC_REQUEST_TERMINATED,
               "response to INVITE", { rc = -1219; goto on_return; });
    if (cancel_test.siprec) {
        PJ_TEST_EQ(inv_test.uas->siprec_metadata.slen, 0,
                   "metadata still pending", { rc = -1225;
                                               goto on_return; });
    }

    /* Also after the ACK */
    WAIT_UNTIL(!inv_test.uas->invite_tsx, MAX_WAIT_TIME);
    PJ_TEST_EQ(inv_test.uas->invite_tsx, NULL, "no ACK",
               { rc = -1220; goto on_return; });
    rc = cancel_late_answer();
    if (rc == 0 && cancel_test.unsent &&
        inv_test.uas->state == PJSIP_INV_STATE_CONFIRMED)
    {
        rc = cancel_late_answer_glare(invite);
    }

on_return:
    cancel_test.hold = PJ_FALSE;
    pjsip_tx_data_dec_ref(invite);
    if (cancel_test.rdata) {
        pjsip_rx_data_free_cloned(cancel_test.rdata);
        cancel_test.rdata = NULL;
    }
    if (cancel_test.unsent) {
        pjsip_tx_data_dec_ref(cancel_test.unsent);
        cancel_test.unsent = NULL;
    }
    return rc;
}

/*
 * CANCEL for an INVITE or re-INVITE that the callee has not answered, or not
 * even sent any response to. It must be answered with 487. After a cancelled
 * re-INVITE the call must accept another one.
 */
static int inv_cancel_test(void)
{
    struct test_vec
    {
        const char     *title;
        pj_bool_t       reinvite;
        cancel_answer   answer;
        pj_bool_t       set_sdp;
        pj_bool_t       no_offer;
        pj_bool_t       siprec;
    } test_vec[] =
    {
        { "CANCEL before any response is created",
          PJ_FALSE, CANCEL_NO_ANSWER },
        { "CANCEL before any response is sent",
          PJ_FALSE, CANCEL_UNSENT_ANSWER },
        { "CANCEL after 180",
          PJ_FALSE, CANCEL_SENT_ANSWER },
        { "CANCEL of re-INVITE before any response is created",
          PJ_TRUE,  CANCEL_NO_ANSWER },
        { "CANCEL of re-INVITE before any response is sent",
          PJ_TRUE,  CANCEL_UNSENT_ANSWER },
        { "CANCEL of re-INVITE after 180",
          PJ_TRUE,  CANCEL_SENT_ANSWER },
        { "CANCEL of re-INVITE before any response is created, SDP is set",
          PJ_TRUE,  CANCEL_NO_ANSWER, PJ_TRUE },
        { "CANCEL of re-INVITE after 180, SDP is set",
          PJ_TRUE,  CANCEL_SENT_ANSWER, PJ_TRUE },
        { "CANCEL of re-INVITE without offer before any response is created",
          PJ_TRUE,  CANCEL_NO_ANSWER, PJ_FALSE, PJ_TRUE },
        { "CANCEL of re-INVITE without offer before the 200 is sent",
          PJ_TRUE,  CANCEL_UNSENT_OK, PJ_FALSE, PJ_TRUE },
        { "CANCEL of re-INVITE before the 200 is sent",
          PJ_TRUE,  CANCEL_UNSENT_OK },
        { "CANCEL of re-INVITE after 180, before the 200 is sent",
          PJ_TRUE,  CANCEL_SENT_ANSWER_UNSENT_OK },
#if PJSIP_HAS_SIPREC
        { "CANCEL of re-INVITE with SIPREC metadata",
          PJ_TRUE,  CANCEL_SENT_ANSWER, PJ_FALSE, PJ_FALSE, PJ_TRUE },
#endif
    };
    pj_str_t local = pj_str("sip:inv_cancel_test@127.0.0.1");
    pj_str_t target = contact_uri;
    unsigned i;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(test_vec) && rc == 0; ++i) {
        const struct test_vec *t = &test_vec[i];
        pjsip_dialog *dlg;
        pjsip_tx_data *tdata;

        PJ_LOG(3,(THIS_FILE, "  %s", t->title));

        pj_bzero(&inv_test, sizeof(inv_test));
        pj_bzero(&cancel_test, sizeof(cancel_test));
        cancel_test.active = PJ_TRUE;
        cancel_test.answer = t->answer;
        cancel_test.set_sdp = t->set_sdp;
        cancel_test.no_offer = t->no_offer;
        cancel_test.siprec = t->siprec;

        PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local,
                                             &target, &target, &target, &dlg),
                        NULL, return -1200);
        PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg,
                                             create_sdp(dlg->pool,
                                                        oa_sdp[0].offer),
                                             0, &inv_test.uac),
                        NULL, return -1201);
        pjsip_inv_add_ref(inv_test.uac);
        PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), NULL,
                        { rc = -1202; goto on_error; });

        if (!t->reinvite) {
            rc = cancel_held_invite(tdata);
            if (rc != 0)
                goto on_error;
            WAIT_UNTIL(inv_test.uas->state == PJSIP_INV_STATE_DISCONNECTED &&
                       inv_test.uac->state == PJSIP_INV_STATE_DISCONNECTED,
                       MAX_WAIT_TIME);
            PJ_TEST_EQ(inv_test.uas->state, PJSIP_INV_STATE_DISCONNECTED,
                       "callee still up", { rc = -1230; goto on_error; });
            PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_DISCONNECTED,
                       "caller still up", { rc = -1231; goto on_error; });
            goto on_error;
        }

        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -1240; goto on_error; });
        WAIT_UNTIL(inv_test.uas &&
                   inv_test.uas->state == PJSIP_INV_STATE_CONFIRMED &&
                   inv_test.uac->state == PJSIP_INV_STATE_CONFIRMED &&
                   !inv_test.uas->invite_tsx && !inv_test.uac->invite_tsx,
                   MAX_WAIT_TIME);
        PJ_TEST_SUCCESS(pjsip_inv_reinvite(inv_test.uac, NULL,
                                           t->no_offer ? NULL :
                                           create_sdp(dlg->pool,
                                                      oa_sdp[0].offer),
                                           &tdata),
                        NULL, { rc = -1241; goto on_error; });
        if (t->siprec) {
            inv_test.uas->options |= PJSIP_INV_REQUIRE_SIPREC;
            add_siprec_metadata(tdata);
        }
        rc = cancel_held_invite(tdata);
        if (rc != 0)
            goto on_error;

        /* The next one is answered as usual */
        WAIT_UNTIL(!inv_test.uas->invite_tsx && !inv_test.uac->invite_tsx,
                   MAX_WAIT_TIME);
        cancel_test.inv_code = 0;
        PJ_TEST_SUCCESS(pjsip_inv_reinvite(inv_test.uac, NULL,
                                           create_sdp(dlg->pool,
                                                      oa_sdp[0].offer),
                                           &tdata),
                        NULL, { rc = -1250; goto on_error; });
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), NULL,
                        { rc = -1251; goto on_error; });
        WAIT_UNTIL(cancel_test.inv_code != 0, MAX_WAIT_TIME);
        PJ_TEST_EQ(cancel_test.inv_code, 200, "re-INVITE after the cancelled",
                   { rc = -1252; goto on_error; });
        PJ_TEST_EQ(inv_test.uas->state, PJSIP_INV_STATE_CONFIRMED,
                   "call has ended", { rc = -1253; goto on_error; });

on_error:
        flush_events(100);
        if (inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED) {
            pjsip_inv_terminate(inv_test.uac, PJSIP_SC_REQUEST_TERMINATED,
                                PJ_FALSE);
        }
        pjsip_inv_dec_ref(inv_test.uac);
        inv_test.uac = NULL;
        if (inv_test.uas) {
            if (inv_test.uas->state != PJSIP_INV_STATE_DISCONNECTED) {
                pjsip_inv_terminate(inv_test.uas,
                                    PJSIP_SC_REQUEST_TERMINATED, PJ_FALSE);
            }
            pjsip_inv_dec_ref(inv_test.uas);
            inv_test.uas = NULL;
        }
        flush_events(100);
        cancel_test.active = PJ_FALSE;
    }

    return rc;
}

/*
 * The callee requires 100rel and answers an INVITE and re-INVITEs with a
 * reliable 183. A re-INVITE without PRACK is rejected with 504 after 32 s, and
 * the call stays up.
 */
static int inv_reliable_reinvite_test(void)
{
    static const struct test_step
    {
        const char *title;
        pj_bool_t   no_prack;
        int         exp_code;
        unsigned    max_wait;
    } steps[] =
    {
        { "INVITE",                PJ_FALSE, 200, MAX_WAIT_TIME },
        { "re-INVITE",             PJ_FALSE, 200, MAX_WAIT_TIME },
        { "re-INVITE, no PRACK",   PJ_TRUE,  504, 32000 + MAX_WAIT_TIME },
        { "re-INVITE after 504",   PJ_FALSE, 200, MAX_WAIT_TIME },
    };
    pj_str_t local = pj_str("sip:inv_reliable_test@127.0.0.1");
    pj_str_t target = contact_uri;
    pjsip_dialog *dlg;
    unsigned i;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  Reliable provisional response to re-INVITE"));

    pj_bzero(&inv_test, sizeof(inv_test));
    pj_bzero(&reliable_test, sizeof(reliable_test));
    reliable_test.active = PJ_TRUE;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local, &target,
                                         &target, &target, &dlg),
                    NULL, return -1300);
    PJ_TEST_SUCCESS(pjsip_inv_create_uac(dlg, create_sdp(dlg->pool,
                                                         oa_sdp[0].offer),
                                         PJSIP_INV_SUPPORT_100REL,
                                         &inv_test.uac),
                    NULL, return -1301);
    pjsip_inv_add_ref(inv_test.uac);

    for (i = 0; i < PJ_ARRAY_SIZE(steps); ++i) {
        const struct test_step *s = &steps[i];
        pjsip_tx_data *tdata;

        reliable_test.no_prack = s->no_prack;
        reliable_test.inv_code = 0;

        if (i == 0) {
            PJ_TEST_SUCCESS(pjsip_inv_invite(inv_test.uac, &tdata), s->title,
                            { rc = -1310; goto on_return; });
        } else {
            PJ_TEST_SUCCESS(pjsip_inv_reinvite(inv_test.uac, NULL,
                                               create_sdp(dlg->pool,
                                                          oa_sdp[0].offer),
                                               &tdata),
                            s->title, { rc = -1311; goto on_return; });
        }
        PJ_TEST_SUCCESS(pjsip_inv_send_msg(inv_test.uac, tdata), s->title,
                        { rc = -1312; goto on_return; });
        WAIT_UNTIL(reliable_test.inv_code != 0, s->max_wait);
        PJ_TEST_EQ(reliable_test.inv_code, s->exp_code, s->title,
                   { rc = -1313; goto on_return; });

        WAIT_UNTIL(inv_test.uas->state == PJSIP_INV_STATE_CONFIRMED &&
                   inv_test.uac->state == PJSIP_INV_STATE_CONFIRMED &&
                   !inv_test.uas->invite_tsx && !inv_test.uac->invite_tsx,
                   MAX_WAIT_TIME);
        PJ_TEST_EQ(inv_test.uas->state, PJSIP_INV_STATE_CONFIRMED, s->title,
                   { rc = -1315; goto on_return; });
        PJ_TEST_EQ(inv_test.uac->state, PJSIP_INV_STATE_CONFIRMED, s->title,
                   { rc = -1316; goto on_return; });
    }

on_return:
    flush_events(100);
    if (inv_test.uac->state != PJSIP_INV_STATE_DISCONNECTED) {
        pjsip_inv_terminate(inv_test.uac, PJSIP_SC_REQUEST_TERMINATED,
                            PJ_FALSE);
    }
    pjsip_inv_dec_ref(inv_test.uac);
    inv_test.uac = NULL;
    if (inv_test.uas) {
        if (inv_test.uas->state != PJSIP_INV_STATE_DISCONNECTED) {
            pjsip_inv_terminate(inv_test.uas, PJSIP_SC_REQUEST_TERMINATED,
                                PJ_FALSE);
        }
        pjsip_inv_dec_ref(inv_test.uas);
        inv_test.uas = NULL;
    }
    flush_events(100);
    reliable_test.active = PJ_FALSE;
    return rc;
}

int inv_offer_answer_test(void)
{
    unsigned i;
    int rc = 0;

    /* Init UA layer */
    {
        pjsip_ua_init_param ua_param;
        pj_bzero(&ua_param, sizeof(ua_param));
        ua_param.on_dlg_forked = &on_dlg_forked;
        PJ_TEST_SUCCESS(init_ua_layer(&ua_param), NULL, return -1);
    }

    /* Init inv-usage */
    {
        pjsip_inv_callback inv_cb;
        pj_bzero(&inv_cb, sizeof(inv_cb));
        inv_cb.on_media_update = &on_media_update;
        inv_cb.on_rx_offer = &on_rx_offer;
        inv_cb.on_rx_reinvite = &on_rx_reinvite;
        inv_cb.on_tsx_state_changed = &on_tsx_state_changed;
        inv_cb.on_create_offer = &on_create_offer;
        inv_cb.on_state_changed = &on_state_changed;
        inv_cb.on_new_session = &on_new_session;
        inv_cb.on_redirected = &on_redirected;
        PJ_TEST_SUCCESS(init_inv_usage(&inv_cb), NULL, return -1);
    }

    /* 100rel module */
    pjsip_100rel_init_module(endpt);

    /* Our module */
    pjsip_endpt_register_module(endpt, &mod_inv_oa_test);
    pjsip_endpt_register_module(endpt, &mod_msg_logger);

    /* Create SIP UDP transport on ephemeral port */
    {
        pj_sockaddr_in addr;
        pjsip_transport *tp;

        pj_sockaddr_in_init(&addr, NULL, 0);
        PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, &addr, NULL, 1, &tp),
                        NULL, return -5);

        /* Build contact URI from the assigned port */
        pj_ansi_snprintf(contact_buf, sizeof(contact_buf),
                         "sip:inv_offer_answer_test@127.0.0.1:%d",
                         tp->local_name.port);
        contact_uri = pj_str(contact_buf);
    }

    if (!oa_mutex) {
        oa_pool = pjsip_endpt_create_pool(endpt, "invoatest", 256, 256);
        PJ_TEST_NOT_NULL(oa_pool, NULL, return -6);
        PJ_TEST_SUCCESS(pj_mutex_create_simple(oa_pool, "invoatest",
                                               &oa_mutex),
                        NULL, return -7);
    }

    /* Do tests */
    for (i=0; i<PJ_ARRAY_SIZE(test_params); ++i) {
        rc = perform_test(&test_params[i]);
        if (rc != 0)
            goto on_return;
    }

    rc = inv_dec_ref_unlocked_test();
    if (rc != 0)
        goto on_return;

    rc = inv_ack_send_fail_test();
    if (rc != 0)
        goto on_return;

    rc = inv_refresh_before_ack_test();
    if (rc != 0)
        goto on_return;

    rc = inv_late_auth_test();
    if (rc != 0)
        goto on_return;

    rc = inv_no_neg_test();
    if (rc != 0)
        goto on_return;

    rc = inv_target_hdr_test();
    if (rc != 0)
        goto on_return;

    rc = inv_late_2xx_test();
    if (rc != 0)
        goto on_return;

    rc = inv_redirect_pending_test();
    if (rc != 0)
        goto on_return;

    rc = inv_restart_test();
    if (rc != 0)
        goto on_return;

    rc = inv_cancel_test();
    if (rc != 0)
        goto on_return;

    rc = inv_reliable_reinvite_test();
    if (rc != 0)
        goto on_return;

on_return:
    /* On failure a call may still be up and call back later */
    if (rc == 0) {
        pj_mutex_destroy(oa_mutex);
        oa_mutex = NULL;
        pjsip_endpt_release_pool(endpt, oa_pool);
        oa_pool = NULL;
    }
    return rc;
}
