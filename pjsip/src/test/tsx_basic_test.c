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
#include <pjsip.h>
#include <pjlib.h>

#define THIS_FILE   "tsx_basic_test.c"

struct send_request2_data
{
    pj_bool_t   cb_called;
    int         status_code;
};

static struct tsx_basic_test_global_t
{
    char TARGET_URI[PJSIP_MAX_URL_SIZE];
    char FROM_URI[PJSIP_MAX_URL_SIZE];
    pjsip_transport *tp;

    /* Must outlive the test function, as the callback may still be called
     * after the test returns, e.g. when the test fails to terminate the
     * transaction.
     */
    struct send_request2_data sr;
} g[MAX_TSX_TESTS];


/* Test transaction layer. */
static int tsx_layer_test(unsigned tid)
{
    pj_str_t target, from, tsx_key;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx, *found;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "  transaction layer test"));

    target = pj_str(g[tid].TARGET_URI);
    from = pj_str(g[tid].FROM_URI);

    status = pjsip_endpt_create_request(endpt, &pjsip_invite_method, &target,
                                        &from, &target, NULL, NULL, -1, NULL,
                                        &tdata);
    if (status != PJ_SUCCESS) {
        app_perror("  error: unable to create request", status);
        return -110;
    }

    status = pjsip_tsx_create_uac(NULL, tdata, &tsx);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create transaction", status);
        return -120;
    }

    if (g[tid].tp) {
        pjsip_tpselector tp_sel;

        pj_bzero(&tp_sel, sizeof(tp_sel));
        tp_sel.type = PJSIP_TPSELECTOR_TRANSPORT;
        tp_sel.u.transport = g[tid].tp;

        pjsip_tsx_set_transport(tsx, &tp_sel);
    }

    pj_strdup(tdata->pool, &tsx_key, &tsx->transaction_key);

    found = pjsip_tsx_layer_find_tsx(&tsx_key, PJ_FALSE);
    if (found != tsx) {
        return -130;
    }

    pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    flush_events(500);

    if (pjsip_tx_data_dec_ref(tdata) != PJSIP_EBUFDESTROYED) {
        return -140;
    }

    return 0;
}

/* Double terminate test. */
static int double_terminate(unsigned tid)
{
    pj_str_t target, from, tsx_key;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "  double terminate test"));

    target = pj_str(g[tid].TARGET_URI);
    from = pj_str(g[tid].FROM_URI);

    /* Create request. */
    status = pjsip_endpt_create_request(endpt, &pjsip_invite_method, &target,
                                        &from, &target, NULL, NULL, -1, NULL,
                                        &tdata);
    if (status != PJ_SUCCESS) {
        app_perror("  error: unable to create request", status);
        return -10;
    }

    /* Create transaction. */
    status = pjsip_tsx_create_uac(NULL, tdata, &tsx);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create transaction", status);
        return -20;
    }

    if (g[tid].tp) {
        pjsip_tpselector tp_sel;

        pj_bzero(&tp_sel, sizeof(tp_sel));
        tp_sel.type = PJSIP_TPSELECTOR_TRANSPORT;
        tp_sel.u.transport = g[tid].tp;

        pjsip_tsx_set_transport(tsx, &tp_sel);
    }

    /* Save transaction key for later. */
    pj_strdup_with_null(tdata->pool, &tsx_key, &tsx->transaction_key);

    /* Add reference to transmit buffer (tsx_send_msg() will dec txdata). */
    pjsip_tx_data_add_ref(tdata);

    /* Send message to start timeout timer. */
    status = pjsip_tsx_send_msg(tsx, NULL);

    /* Terminate transaction. */
    status = pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to terminate transaction", status);
        return -30;
    }

    tsx = pjsip_tsx_layer_find_tsx(&tsx_key, PJ_TRUE);
    if (tsx) {
        /* Terminate transaction again. */
        status = pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
        if (status != PJ_SUCCESS) {
            app_perror("   error: unable to terminate transaction", status);
            return -40;
        }
        pj_grp_lock_release(tsx->grp_lock);
    }

    flush_events(500);
    if (pjsip_tx_data_dec_ref(tdata) != PJSIP_EBUFDESTROYED) {
        return -50;
    }

    return PJ_SUCCESS;
}

static void send_request2_cb(void *token, pjsip_event *e)
{
    struct send_request2_data *sr = (struct send_request2_data*)token;

    sr->cb_called = PJ_TRUE;
    if (e->type == PJSIP_EVENT_TSX_STATE && e->body.tsx_state.tsx)
        sr->status_code = e->body.tsx_state.tsx->status_code;
}

/* Test terminating a request sent using pjsip_endpt_send_request2(), e.g.
 * to stop the retransmissions before any response is received.
 */
static int send_request2_test(unsigned tid)
{
    struct send_request2_data *sr = &g[tid].sr;
    pj_str_t target, from, tsx_key;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx = NULL;
    pjsip_tpselector tp_sel;
    pj_bool_t prev_discard;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  send request2 and terminate test"));

    target = pj_str(g[tid].TARGET_URI);
    from = pj_str(g[tid].FROM_URI);

    /* Discard the outgoing request, so it will never be answered. */
    pjsip_loop_set_discard(g[tid].tp, PJ_TRUE, &prev_discard);

    status = pjsip_endpt_create_request(endpt, &pjsip_options_method, &target,
                                        &from, &target, NULL, NULL, -1, NULL,
                                        &tdata);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create request", status);
        rc = -200;
        goto on_return;
    }

    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_TRANSPORT;
    tp_sel.u.transport = g[tid].tp;
    pjsip_tx_data_set_transport(tdata, &tp_sel);

    pj_bzero(sr, sizeof(*sr));

    status = pjsip_endpt_send_request2(endpt, tdata, -1, sr,
                                       &send_request2_cb, &tsx);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to send request", status);
        rc = -210;
        goto on_return;
    }

    if (tsx == NULL) {
        PJ_LOG(3,(THIS_FILE, "   error: transaction is not returned"));
        rc = -220;
        goto on_return;
    }

    /* Save the key, to verify that the transaction is unregistered later. */
    pj_strdup_with_null(tsx->pool, &tsx_key, &tsx->transaction_key);

    /* Nothing should complete the transaction by itself. */
    flush_events(100);
    if (sr->cb_called) {
        PJ_LOG(3,(THIS_FILE, "   error: transaction completed prematurely"));
        rc = -230;
        goto on_dec_ref;
    }

    status = pjsip_tsx_terminate_async(tsx, PJSIP_SC_REQUEST_TERMINATED);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to terminate transaction", status);
        rc = -240;
        goto on_dec_ref;
    }

    flush_events(1000);

    if (!sr->cb_called) {
        PJ_LOG(3,(THIS_FILE, "   error: callback is not called"));
        rc = -250;
        goto on_dec_ref;
    }

    if (sr->status_code != PJSIP_SC_REQUEST_TERMINATED) {
        PJ_LOG(3,(THIS_FILE, "   error: unexpected status code %d",
                  sr->status_code));
        rc = -260;
        goto on_dec_ref;
    }

    /* The transaction must have been unregistered from the transaction
     * layer, while our reference keeps the instance alive.
     */
    if (pjsip_tsx_layer_find_tsx2(&tsx_key, PJ_FALSE) != NULL) {
        PJ_LOG(3,(THIS_FILE, "   error: transaction is still registered"));
        rc = -270;
    }

on_dec_ref:
    pj_grp_lock_dec_ref(tsx->grp_lock);

on_return:
    pjsip_loop_set_discard(g[tid].tp, prev_discard, NULL);
    return rc;
}

static pj_bool_t answer_1xx_on_rx_request(pjsip_rx_data *rdata);
static void answer_1xx_on_tsx_state(pjsip_transaction *tsx, pjsip_event *e);

/* Whether to answer, whether with a final response after which the loop
 * transport fails, whether through a server transaction being terminated
 * asynchronously, and the provisional responses reported to the
 * transaction user.
 */
static pj_bool_t answer_1xx_respond;
static int answer_1xx_final;
static pjsip_transport *answer_1xx_tp;
static pj_bool_t answer_1xx_uas;
static unsigned answer_1xx_uas_delay;
static pjsip_transaction *answer_1xx_uas_tsx;
static unsigned answer_1xx_reported;

/* The client transaction, whose group lock guards the two above */
static pjsip_transaction *answer_1xx_uac_tsx;

/* Answers the requests of terminate_async_test() with 100, and an INVITE
 * also with 180, or only with 180 from a server transaction, or with a
 * final response, or drops them, and is the user of their transactions.
 */
static pjsip_module answer_1xx_mod =
{
    NULL, NULL,                         /* prev and next        */
    { "Answer-1xx", 10},                /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_UA_PROXY_LAYER-1,/* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &answer_1xx_on_rx_request,          /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    NULL,                               /* on_tx_request()      */
    NULL,                               /* on_tx_response()     */
    &answer_1xx_on_tsx_state,           /* on_tsx_state()       */
};

static pj_bool_t answer_1xx_on_rx_request(pjsip_rx_data *rdata)
{
    pjsip_sip_uri *from_uri;
    pjsip_transaction *uas;
    pjsip_tx_data *res;

    from_uri = (pjsip_sip_uri*)pjsip_uri_get_uri(rdata->msg_info.from->uri);
    if (pj_strcmp2(&from_uri->user, "tsx_basic_1xx"))
        return PJ_FALSE;

    if (!answer_1xx_respond)
        return PJ_TRUE;

    if (answer_1xx_final) {
        /* The ACK then fails at once */
        pjsip_endpt_respond_stateless(endpt, rdata, answer_1xx_final, NULL,
                                      NULL, NULL);
        pjsip_loop_set_failure(answer_1xx_tp, 1, NULL);
        return PJ_TRUE;
    }

    if (answer_1xx_uas) {
        /* Terminated before its 180 is sent */
        if (pjsip_tsx_create_uas(&answer_1xx_mod, rdata, &uas) != PJ_SUCCESS)
            return PJ_TRUE;
        pj_grp_lock_add_ref(uas->grp_lock);
        pj_grp_lock_acquire(answer_1xx_uac_tsx->grp_lock);
        answer_1xx_uas_tsx = uas;
        pj_grp_lock_release(answer_1xx_uac_tsx->grp_lock);
        pjsip_tsx_recv_msg(uas, rdata);
        if (pjsip_tsx_terminate_async2(uas, PJSIP_SC_REQUEST_TERMINATED,
                                       NULL, answer_1xx_uas_delay) !=
                PJ_SUCCESS ||
            pjsip_endpt_create_response(endpt, rdata, 180, NULL,
                                        &res) != PJ_SUCCESS)
        {
            return PJ_TRUE;
        }
        if (pjsip_tsx_send_msg(uas, res) != PJ_SUCCESS)
            pjsip_tx_data_dec_ref(res);
        return PJ_TRUE;
    }

    pjsip_endpt_respond_stateless(endpt, rdata, 100, NULL, NULL, NULL);
    if (rdata->msg_info.msg->line.req.method.id == PJSIP_INVITE_METHOD)
        pjsip_endpt_respond_stateless(endpt, rdata, 180, NULL, NULL, NULL);
    return PJ_TRUE;
}

static void answer_1xx_on_tsx_state(pjsip_transaction *tsx, pjsip_event *e)
{
    if (tsx->role == PJSIP_ROLE_UAC &&
        tsx->state == PJSIP_TSX_STATE_PROCEEDING &&
        e->body.tsx_state.type == PJSIP_EVENT_RX_MSG)
    {
        ++answer_1xx_reported;
    }
}

enum terminate_async_case
{
    TA_RETRANSMIT,      /* the request is retransmitted */
    TA_1XX,             /* the INVITE is answered with 100 and 180 */
    TA_SENDING,         /* still being sent, not answered */
    TA_SET_TIMEOUT,     /* as TA_1XX, then a timeout is set */
    TA_BEFORE_SEND,     /* terminated before it is sent */
    TA_UAS,             /* answered by a server transaction being
                         * terminated asynchronously, with 180 */
    TA_OPTIONS_1XX,     /* an OPTIONS answered with 100 */
    TA_SEND_FAIL,       /* as TA_SENDING, and the send fails */
    TA_SYNC_FAIL,       /* terminated before a send that fails at once */
    TA_RESEND_FAIL,     /* sent, then a manual resend fails at once */
    TA_ACK_FAIL,        /* the INVITE is answered with 486, and the ACK
                         * fails at once */
    TA_ACK_FAIL_486,    /* as TA_ACK_FAIL, terminated with 486 */
    TA_NEXT_ADDR,       /* the send fails and goes to the next address */
    TA_DISC_POSTED,     /* terminated after a disconnection is posted, on
                         * a transport of its own */
    TA_UAS_DISC         /* as TA_UAS, then the transport is disconnected;
                         * last, as it shuts the transport down */
};

/* The provisional responses reported, and the server transaction */
static unsigned answer_1xx_get(pjsip_transaction *tsx,
                               pjsip_transaction **uas)
{
    unsigned reported;

    pj_grp_lock_acquire(tsx->grp_lock);
    reported = answer_1xx_reported;
    if (uas)
        *uas = answer_1xx_uas_tsx;
    pj_grp_lock_release(tsx->grp_lock);
    return reported;
}

/* A request being terminated asynchronously must not be retransmitted, a
 * provisional response or a timeout must not cancel the termination, and a
 * transport failure reports the requested code unless a final response
 * came first.
 */
static int terminate_async_test(unsigned tid, enum terminate_async_case tc)
{
    static const char *title[] = { "retransmission", "provisional response",
                                   "pending send", "timeout set",
                                   "before sending", "server transaction",
                                   "provisional response to OPTIONS",
                                   "failed send", "failed send at once",
                                   "failed manual resend", "failed ACK",
                                   "failed ACK, terminated with 486",
                                   "next address",
                                   "transport disconnection posted",
                                   "transport disconnected" };
    char from_buf[PJSIP_MAX_URL_SIZE];
    char target_buf[PJSIP_MAX_URL_SIZE];
    pj_str_t target, from;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx = NULL;
    pjsip_transaction *uas;
    pjsip_transport *tp = g[tid].tp;
    pjsip_transport *own_tp = NULL;
    pjsip_tpselector tp_sel;
    pj_bool_t blackhole = (tc == TA_RETRANSMIT || tc == TA_BEFORE_SEND ||
                           tc == TA_SYNC_FAIL || tc == TA_RESEND_FAIL ||
                           tc == TA_NEXT_ADDR || tc == TA_DISC_POSTED);
    pj_bool_t uas_answers = (tc == TA_UAS || tc == TA_UAS_DISC);
    pj_bool_t ack_fails = (tc == TA_ACK_FAIL || tc == TA_ACK_FAIL_486);
    pj_bool_t invite = (tc == TA_1XX || tc == TA_SET_TIMEOUT || uas_answers ||
                        ack_fails);
    pj_bool_t answered = (invite || tc == TA_OPTIONS_1XX);
    unsigned expected_1xx = (ack_fails ? 0 :
                             invite && !uas_answers ? 2 : (answered ? 1 : 0));
    pj_bool_t before_send = (tc == TA_BEFORE_SEND || tc == TA_SYNC_FAIL);
    int term_code = (tc == TA_ACK_FAIL_486 ? PJSIP_SC_BUSY_HERE :
                     PJSIP_SC_REQUEST_TERMINATED);
    int expected_code = (ack_fails ? PJSIP_SC_TSX_TRANSPORT_ERROR :
                         PJSIP_SC_REQUEST_TERMINATED);
    int code_rc;
    unsigned term_delay;
    pj_bool_t sending = (tc == TA_SENDING || tc == TA_SEND_FAIL ||
                         tc == TA_NEXT_ADDR);
    pj_bool_t prev_discard;
    unsigned prev_recv_delay, prev_send_delay;
    int prev_failure;
    unsigned t1 = pjsip_cfg()->tsx.t1;
    unsigned waited, elapsed;
    pj_time_val term_time = {0, 0}, end_time;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  terminate async test: %s", title[tc]));

    /* Later when the test must act before the termination is due */
    term_delay = (tc == TA_SET_TIMEOUT || tc == TA_UAS_DISC ||
                  tc == TA_DISC_POSTED ? t1 * 8 : t1 * 4);

    /* The cases about the code of a failure have their own error code */
    switch (tc) {
    case TA_SYNC_FAIL:      code_rc = -470; break;
    case TA_RESEND_FAIL:    code_rc = -471; break;
    case TA_ACK_FAIL:       code_rc = -472; break;
    case TA_ACK_FAIL_486:   code_rc = -473; break;
    default:                code_rc = -450; break;
    }

    if (tc == TA_SYNC_FAIL) {
        /* Not for the loop transport selected below */
        pj_ansi_snprintf(target_buf, sizeof(target_buf),
                         "sip:tsx_basic_test@127.0.0.1:%d;transport=udp",
                         tsx_test[tid].port);
        target = pj_str(target_buf);
    } else {
        target = pj_str(g[tid].TARGET_URI);
    }
    if (tc == TA_DISC_POSTED) {
        PJ_TEST_SUCCESS(pjsip_loop_start(endpt, &own_tp), NULL, return -475);
        pjsip_transport_add_ref(own_tp);
        tp = own_tp;
    }
    if (!blackhole) {
        PJ_TEST_SUCCESS(pjsip_endpt_register_module(endpt, &answer_1xx_mod),
                        NULL, return -400);
        pj_ansi_snprintf(from_buf, sizeof(from_buf),
                         "sip:tsx_basic_1xx@127.0.0.1:%d;transport=%s",
                         tsx_test[tid].port, tsx_test[tid].tp_type);
        from = pj_str(from_buf);
    } else {
        from = pj_str(g[tid].FROM_URI);
    }

    /* The answer, and the end of the send, come after we start terminating */
    pjsip_loop_set_discard(tp, blackhole, &prev_discard);
    pjsip_loop_set_recv_delay(tp, blackhole ? 0 : t1 / 4, &prev_recv_delay);
    pjsip_loop_set_send_callback_delay(tp, sending ? t1 / 8 : 0,
                                       &prev_send_delay);
    pjsip_loop_set_failure(tp, tc == TA_SEND_FAIL || tc == TA_NEXT_ADDR,
                           &prev_failure);

    PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt,
                                               invite ? &pjsip_invite_method :
                                                   &pjsip_options_method,
                                               &target, &from, &target, NULL,
                                               NULL, -1, NULL, &tdata),
                    NULL, { rc = -405; goto on_return; });
    if (tc == TA_NEXT_ADDR) {
        /* Two addresses, as if resolved, the first one failing */
        pjsip_server_addresses *addr = &tdata->dest_info.addr;
        pj_str_t lo = pj_str("127.0.0.1");
        unsigned i;

        for (i = 0; i < 2; ++i) {
            addr->entry[i].type = PJSIP_TRANSPORT_LOOP_DGRAM;
            pj_sockaddr_init(pj_AF_INET(), &addr->entry[i].addr, &lo,
                             (pj_uint16_t)(tsx_test[tid].port + i));
            addr->entry[i].addr_len = sizeof(pj_sockaddr_in);
            addr->entry[i].name = lo;
        }
        addr->count = 2;
        tdata->dest_info.cur_addr = 0;
        tdata->dest_info.name = lo;
    }
    answer_1xx_respond = answered;
    answer_1xx_final = (ack_fails ? PJSIP_SC_BUSY_HERE : 0);
    answer_1xx_tp = tp;
    answer_1xx_uas_delay = (tc == TA_UAS_DISC ? t1 * 8 : t1 * 2);
    answer_1xx_uas = uas_answers;
    answer_1xx_uas_tsx = NULL;
    answer_1xx_reported = 0;
    PJ_TEST_SUCCESS(pjsip_tsx_create_uac(blackhole ? NULL : &answer_1xx_mod,
                                         tdata, &tsx), NULL,
                    { pjsip_tx_data_dec_ref(tdata); rc = -410;
                      goto on_return; });

    /* Keep the transaction to check it afterwards, even if a send fails */
    pj_grp_lock_add_ref(tsx->grp_lock);
    answer_1xx_uac_tsx = tsx;

    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.type = PJSIP_TPSELECTOR_TRANSPORT;
    tp_sel.u.transport = tp;
    PJ_TEST_SUCCESS(pjsip_tsx_set_transport(tsx, &tp_sel), NULL,
                    { pjsip_tx_data_dec_ref(tdata); rc = -415;
                      goto on_return; });

    /* Terminate after the first retransmission or the answer is due */
    if (before_send) {
        pj_gettickcount(&term_time);
        PJ_TEST_SUCCESS(pjsip_tsx_terminate_async2(tsx, term_code, NULL,
                                                   term_delay),
                        NULL, { pjsip_tx_data_dec_ref(tdata); rc = -418;
                                goto on_return; });
    }

    if (tc == TA_SYNC_FAIL) {
        status = pjsip_tsx_send_msg(tsx, NULL);
        if (status != PJ_SUCCESS)
            pjsip_tx_data_dec_ref(tdata);
        PJ_TEST_EQ(status, PJSIP_ETPNOTSUITABLE, NULL,
                   { rc = -476; goto on_return; });
    } else {
        PJ_TEST_SUCCESS(pjsip_tsx_send_msg(tsx, NULL), NULL,
                        { pjsip_tx_data_dec_ref(tdata); rc = -420;
                          goto on_return; });
    }

    /* Disconnected, with the event posted to the transaction. Hold the lock
     * so that no other thread processes it before the termination request.
     */
    pj_grp_lock_acquire(tsx->grp_lock);
    if (tc == TA_DISC_POSTED)
        pjsip_transport_shutdown2(tp, PJ_TRUE);

    status = PJ_SUCCESS;
    if (!before_send) {
        pj_gettickcount(&term_time);
        status = pjsip_tsx_terminate_async2(tsx, term_code, NULL, term_delay);
    }
    pj_grp_lock_release(tsx->grp_lock);
    PJ_TEST_SUCCESS(status, NULL, { rc = -430; goto on_return; });

    /* The next address works */
    if (tc == TA_NEXT_ADDR)
        pjsip_loop_set_failure(tp, 0, NULL);

    /* A manual resend fails at once */
    if (rc == 0 && tc == TA_RESEND_FAIL) {
        pjsip_loop_set_failure(tp, 1, NULL);
        pjsip_tx_data_add_ref(tdata);
        status = pjsip_tsx_retransmit_no_state(tsx, tdata);
        if (status == PJ_SUCCESS)
            rc = -477;
        else
            pjsip_tx_data_dec_ref(tdata);
    }

    /* The pending retransmission is cancelled */
    pj_grp_lock_acquire(tsx->grp_lock);
    if (pj_timer_entry_running(&tsx->retransmit_timer))
        rc = -432;
    pj_grp_lock_release(tsx->grp_lock);

    /* Once sent, the request is not to be retransmitted */
    flush_events(t1);
    pj_grp_lock_acquire(tsx->grp_lock);
    if (rc == 0 && (sending || tc == TA_BEFORE_SEND ||
                    tc == TA_OPTIONS_1XX) &&
        pj_timer_entry_running(&tsx->retransmit_timer))
    {
        rc = -435;
    }
    pj_grp_lock_release(tsx->grp_lock);

    /* The send went to the next address, the tdata still held by the
     * transaction.
     */
    if (rc == 0 && tc == TA_NEXT_ADDR) {
        pj_grp_lock_acquire(tsx->grp_lock);
        if (tsx->state >= PJSIP_TSX_STATE_TERMINATED)
            rc = -478;
        else if (tdata->dest_info.cur_addr != 1)
            rc = -479;
        pj_grp_lock_release(tsx->grp_lock);
    }

    /* A timeout set after the provisional responses, as when the INVITE
     * is cancelled, keeps the termination.
     */
    if (rc == 0 && tc == TA_SET_TIMEOUT) {
        for (waited = 0; waited < t1 * 3 && answer_1xx_get(tsx, NULL) < 2;
             waited += 10)
        {
            flush_events(10);
        }
        if (answer_1xx_get(tsx, NULL) < 2)
            rc = -436;
        else if (pjsip_tsx_set_timeout(tsx, 64 * t1) != PJ_EEXISTS)
            rc = -437;
    }

    /* A disconnection after the 180 ends both with the requested code */
    if (rc == 0 && tc == TA_UAS_DISC) {
        for (waited = 0; waited < t1 * 3 && answer_1xx_get(tsx, NULL) < 1;
             waited += 10)
        {
            flush_events(10);
        }
        if (answer_1xx_get(tsx, NULL) < 1)
            rc = -438;
        else
            pjsip_transport_shutdown2(g[tid].tp, PJ_TRUE);
    }

    /* Wait for the terminations, generously for slow runners, but well
     * before Timer B/F.
     */
    for (waited = 0; rc == 0 && waited < t1 * 32; waited += 100) {
        answer_1xx_get(tsx, &uas);
        if (tsx->state >= PJSIP_TSX_STATE_TERMINATED &&
            (!uas || uas->state >= PJSIP_TSX_STATE_TERMINATED))
        {
            break;
        }
        flush_events(100);
    }
    pj_gettickcount(&end_time);
    PJ_TIME_VAL_SUB(end_time, term_time);
    elapsed = (unsigned)PJ_TIME_VAL_MSEC(end_time);

    pj_grp_lock_acquire(tsx->grp_lock);
    /* After a failover, the termination still comes when requested */
    if (rc == 0 && tc == TA_NEXT_ADDR &&
        (tsx->state < PJSIP_TSX_STATE_TERMINATED || elapsed < term_delay / 2))
    {
        rc = -480;
    }
    /* A disconnection posted before is not delayed by the termination */
    if (rc == 0 && tc == TA_DISC_POSTED && elapsed >= term_delay / 2)
        rc = -481;
    if (rc == 0 && tsx->retransmit_count != 0)
        rc = -440;
    if (rc == 0 && tsx->state < PJSIP_TSX_STATE_TERMINATED)
        rc = -445;
    if (rc == 0 && tsx->status_code != expected_code)
        rc = code_rc;
    if (rc == 0 && answer_1xx_reported != expected_1xx)
        rc = -452;
    pj_grp_lock_release(tsx->grp_lock);

    answer_1xx_get(tsx, &uas);
    if (rc == 0 && uas_answers && !uas)
        rc = -455;
    if (uas) {
        pj_grp_lock_acquire(uas->grp_lock);
        if (rc == 0 && uas->state < PJSIP_TSX_STATE_TERMINATED)
            rc = -457;
        if (rc == 0 && uas->status_code != PJSIP_SC_REQUEST_TERMINATED)
            rc = -458;
        pj_grp_lock_release(uas->grp_lock);
        if (rc != 0)
            pjsip_tsx_terminate(uas, PJSIP_SC_REQUEST_TERMINATED);
        pj_grp_lock_dec_ref(uas->grp_lock);
        answer_1xx_uas_tsx = NULL;
    }

on_return:
    if (tsx) {
        if (rc != 0)
            pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
        pj_grp_lock_dec_ref(tsx->grp_lock);
    }
    pjsip_loop_set_failure(tp, prev_failure, NULL);
    pjsip_loop_set_send_callback_delay(tp, prev_send_delay, NULL);
    pjsip_loop_set_recv_delay(tp, prev_recv_delay, NULL);
    pjsip_loop_set_discard(tp, prev_discard, NULL);
    if (own_tp) {
        pjsip_transport_shutdown(own_tp);
        pjsip_transport_dec_ref(own_tp);
    }
    if (!blackhole) {
        PJ_TEST_SUCCESS(pjsip_endpt_unregister_module(endpt,
                                                      &answer_1xx_mod),
                        NULL, if (rc == 0) rc = -459);
    }
    return rc;
}

/* An asynchronous termination of a transaction already terminated must not
 * keep it from being destroyed.
 */
static int terminate_async_terminated_test(unsigned tid)
{
    pj_str_t target, from;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    unsigned t1 = pjsip_cfg()->tsx.t1;
    unsigned waited;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  terminate async test: already terminated"));

    target = pj_str(g[tid].TARGET_URI);
    from = pj_str(g[tid].FROM_URI);

    PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt, &pjsip_options_method,
                                               &target, &from, &target, NULL,
                                               NULL, -1, NULL, &tdata),
                    NULL, return -460);
    PJ_TEST_SUCCESS(pjsip_tsx_create_uac(NULL, tdata, &tsx), NULL,
                    { pjsip_tx_data_dec_ref(tdata); return -461; });
    pj_grp_lock_add_ref(tsx->grp_lock);

    /* Not sent, so only its destroy timer ends it */
    pjsip_tx_data_dec_ref(tdata);

    pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TIMEOUT);
    if (pjsip_tsx_terminate_async2(tsx, PJSIP_SC_REQUEST_TERMINATED, NULL,
                                   t1) != PJ_SUCCESS)
    {
        rc = -463;
    }

    for (waited = 0; rc == 0 && waited < t1 * 8 &&
                     tsx->state < PJSIP_TSX_STATE_DESTROYED; waited += 100)
    {
        flush_events(100);
    }

    pj_grp_lock_acquire(tsx->grp_lock);
    if (rc == 0 && tsx->state != PJSIP_TSX_STATE_DESTROYED)
        rc = -465;
    if (rc == 0 && tsx->status_code != PJSIP_SC_REQUEST_TIMEOUT)
        rc = -466;
    pj_grp_lock_release(tsx->grp_lock);
    pj_grp_lock_dec_ref(tsx->grp_lock);

    return rc;
}

int tsx_basic_test(unsigned tid)
{
    struct tsx_test_param *param = &tsx_test[tid];
    pjsip_transport *loop = NULL;
    int status;

    g[tid].tp = NULL;

    if (param->type == PJSIP_TRANSPORT_LOOP_DGRAM) {
        PJ_TEST_SUCCESS(pjsip_loop_start(endpt, &loop), NULL, return -10);
        pjsip_transport_add_ref(loop);
        g[tid].tp = loop;
    }
    pj_ansi_snprintf(g[tid].TARGET_URI, sizeof(g[tid].TARGET_URI),
                    "sip:tsx_basic_test@127.0.0.1:%d;transport=%s",
                    param->port, param->tp_type);
    pj_ansi_snprintf(g[tid].FROM_URI, sizeof(g[tid].FROM_URI),
                    "sip:tsx_basic_test@127.0.0.1:%d;transport=%s",
                    param->port, param->tp_type);

    status = tsx_layer_test(tid);
    if (status != 0)
        goto on_return;

    status = double_terminate(tid);
    if (status != 0)
        goto on_return;

    status = terminate_async_terminated_test(tid);
    if (status != 0)
        goto on_return;

    /* These tests need the loop transport to blackhole the request. */
    if (g[tid].tp) {
        int tc;

        status = send_request2_test(tid);
        if (status != 0)
            goto on_return;

        for (tc = TA_RETRANSMIT; tc <= TA_UAS_DISC; ++tc) {
            status = terminate_async_test(tid, (enum terminate_async_case)tc);
            if (status != 0)
                goto on_return;
        }
    }

    status = 0;

on_return:
    if (loop) {
        /* Order must be shutdown then dec_ref so it gets destroyed */
        pjsip_transport_shutdown(loop);
        pjsip_transport_dec_ref(loop);
        flush_events(500);
    }
    return status;
}

/**************************************************************************/

struct tsx_test_state
{
    pj_size_t pool_cnt;
};

static void save_tsx_test_state(struct tsx_test_state *st)
{
    st->pool_cnt = caching_pool.used_count;
}

static pj_status_t check_tsx_test_state(struct tsx_test_state *st)
{
    if (caching_pool.used_count > st->pool_cnt)
        return -1;

    return 0;
}

static void destroy_endpt()
{
    pjsip_endpt_destroy(endpt);
    endpt = NULL;
}

static pj_status_t init_endpt()
{
    pj_str_t ns = { "10.187.27.172", 13};       /* just a random, unreachable IP */
    pj_dns_resolver *resolver;
    pj_status_t rc;

    rc = pjsip_endpt_create(&caching_pool.factory, "endpt", &endpt);
    if (rc != PJ_SUCCESS) {
        app_perror("pjsip_endpt_create", rc);
        return rc;
    }

    /* Start transaction layer module. */
    rc = pjsip_tsx_layer_init_module(endpt);
    if (rc != PJ_SUCCESS) {
        app_perror("tsx_layer_init", rc);
        return rc;
    }

    rc = pjsip_udp_transport_start(endpt, NULL, NULL, 1,  NULL);
    if (rc != PJ_SUCCESS) {
        app_perror("udp init", rc);
        return rc;
    }

#if PJ_HAS_TCP
    rc = pjsip_tcp_transport_start(endpt, NULL, 1, NULL);
    if (rc != PJ_SUCCESS) {
        app_perror("tcp init", rc);
        return rc;
    }
#endif

    rc = pjsip_endpt_create_resolver(endpt, &resolver);
    if (rc != PJ_SUCCESS) {
        app_perror("create resolver", rc);
        return rc;
    }

    rc = pj_dns_resolver_set_ns(resolver, 1, &ns, NULL);
    if (rc != PJ_SUCCESS) {
        app_perror("set nameserver", rc);
        return rc;
    }

    rc = pjsip_endpt_set_resolver(endpt, resolver);
    if (rc != PJ_SUCCESS) {
        app_perror("set resolver", rc);
        return rc;
    }

    return PJ_SUCCESS;
}

static pj_status_t send_req(const char *uri, pjsip_tx_data **p_tdata)
{
    pj_str_t dst_uri = pj_str((char*)uri);
    pj_str_t from_uri = pj_str((char*)"<sip:user@host>");
    pjsip_tx_data *tdata;
    pj_status_t status;

    status = pjsip_endpt_create_request(endpt, &pjsip_options_method,
                                        &dst_uri, &from_uri, &dst_uri,
                                        NULL, NULL, -1, NULL,
                                        &tdata);
    if (status != PJ_SUCCESS)
        return status;

    status = pjsip_endpt_send_request(endpt, tdata, -1, NULL, NULL);
    if (status != PJ_SUCCESS)
        return status;

    if (p_tdata)
        *p_tdata = tdata;
    return PJ_SUCCESS;
}

static int tsx_create_and_send_req(void *arg)
{
    return send_req((const char*)arg, NULL);
}

static pj_bool_t held_tx_sent;

static pj_status_t held_on_tx_request(pjsip_tx_data *tdata)
{
    PJ_UNUSED_ARG(tdata);
    held_tx_sent = PJ_TRUE;
    return PJ_SUCCESS;
}

/* Sees whether the request goes out after the transaction layer is gone */
static pjsip_module mod_tx_watch =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-tx-watch", 12 },             /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER-4,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &held_on_tx_request,                /* on_tx_request()      */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static int tsx_send_req_held(void *arg)
{
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    pj_status_t status;

    pj_bzero(&held_query, sizeof(held_query));
    status = pjsip_endpt_register_module(endpt, &mod_tx_watch);
    if (status != PJ_SUCCESS)
        return status;
    status = pjsip_endpt_set_ext_resolver(endpt, &held_resolver);
    if (status != PJ_SUCCESS)
        return status;

    status = send_req((const char*)arg, &tdata);
    if (status != PJ_SUCCESS)
        return status;
    if (!held_query.cb)
        return PJ_EBUG;

    /* The held query keeps the request. Grow the transaction's pool past
     * the caching pool's largest size class, so that it is really freed
     * with the transaction and ASan sees a request still using it.
     */
    tsx = (pjsip_transaction*) tdata->mod_data[pjsip_tsx_layer_instance()->id];
    if (!tsx)
        return PJ_EBUG;
    if (!pj_pool_alloc(tsx->pool, PJTEST_TARGET_RAM_KB < 1024 ?
                                  72 * 1024 : 128 * 1024))
        return PJ_ENOMEM;
    return PJ_SUCCESS;
}

static pj_bool_t watched_tsx_destroyed;
static pj_bool_t held_tsx_alive_at_answer;

static void on_watched_tsx_destroy(void *arg)
{
    PJ_UNUSED_ARG(arg);
    watched_tsx_destroyed = PJ_TRUE;
}

/* Send with a transaction we watch, the query is never answered */
static int tsx_send_req_held_watch(void *arg)
{
    pj_str_t dst_uri = pj_str((char*)arg);
    pj_str_t from_uri = pj_str((char*)"<sip:user@host>");
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    pj_status_t status;

    pj_bzero(&held_query, sizeof(held_query));
    watched_tsx_destroyed = PJ_FALSE;
    status = pjsip_endpt_set_ext_resolver(endpt, &held_resolver);
    if (status != PJ_SUCCESS)
        return status;

    status = pjsip_endpt_create_request(endpt, &pjsip_options_method,
                                        &dst_uri, &from_uri, &dst_uri,
                                        NULL, NULL, -1, NULL, &tdata);
    if (status != PJ_SUCCESS)
        return status;

    status = pjsip_tsx_create_uac(NULL, tdata, &tsx);
    if (status != PJ_SUCCESS) {
        pjsip_tx_data_dec_ref(tdata);
        return status;
    }

    status = pj_grp_lock_add_handler(tsx->grp_lock, NULL, NULL,
                                     &on_watched_tsx_destroy);
    if (status == PJ_SUCCESS)
        status = pjsip_tsx_send_msg(tsx, NULL);
    if (status != PJ_SUCCESS) {
        pjsip_tx_data_dec_ref(tdata);
        pjsip_tsx_terminate(tsx, PJSIP_SC_INTERNAL_SERVER_ERROR);
        return status;
    }

    return held_query.cb ? PJ_SUCCESS : PJ_EBUG;
}

static void answer_held_resolved(void)
{
    held_query_answer(PJ_TRUE);
}

static pj_status_t held_on_stop(void)
{
    held_tsx_alive_at_answer = !watched_tsx_destroyed;
    held_query_answer(PJ_TRUE);
    return PJ_SUCCESS;
}

/* Answers the query after the transaction layer has stopped, before it is
 * unloaded, and sees what the layer lets through.
 */
static pjsip_module mod_held_answer =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-held-answer", 15 },          /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER-4,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    &held_on_stop,                      /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &held_on_tx_request,                /* on_tx_request()      */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static int tsx_send_req_held_stop(void *arg)
{
    pj_status_t status;

    held_tsx_alive_at_answer = PJ_FALSE;
    status = pjsip_endpt_register_module(endpt, &mod_held_answer);
    if (status != PJ_SUCCESS)
        return status;
    return tsx_send_req_held_watch(arg);
}

static void answer_held_unresolved(void)
{
    held_query_answer(PJ_FALSE);
}

int tsx_destroy_test()
{
    struct tsx_test_state state;
    struct test_desc
    {
        const char *title;
        int (*func)(void*);
        void *arg;
        int sleep_before_unload;
        int sleep_after_unload;
        void (*after_unload)(void);
        pj_bool_t tsx_destroyed_only;
        pj_bool_t answer_on_stop;
    } test_entries[] =
    {
        {
            "normal unable to resolve",
            &tsx_create_and_send_req,
            "sip:user@somehost",
            20000,
            1
        },
        {
            "resolve and destroy, wait",
            &tsx_create_and_send_req,
            "sip:user@somehost",
            1,
            20000
        },
        /* The layer is destroyed while the query is held (#2287) */
        {
            "resolve, destroy, resolved",
            &tsx_send_req_held,
            "sip:user@somehost",
            1,
            1,
            &answer_held_resolved
        },
        {
            "resolve, destroy, unresolved",
            &tsx_send_req_held,
            "sip:user@somehost",
            1,
            1,
            &answer_held_unresolved
        },
        /* The query is never answered: the transaction must still be
         * destroyed. The request leaks, so the pools are not counted.
         */
        {
            "resolve and destroy all",
            &tsx_send_req_held_watch,
            "sip:user@somehost",
            1,
            1,
            NULL,
            PJ_TRUE
        },
        /* The query is answered when the layer has stopped: the request
         * must not be sent, and its memory must still be there.
         */
        {
            "resolve, stop, resolved",
            &tsx_send_req_held_stop,
            "sip:user@somehost",
            1,
            1,
            NULL,
            PJ_TRUE,
            PJ_TRUE
        },
#if PJ_HAS_TCP && PJTEST_HAS_OUTSIDE_ROUTE
        /* The connection must still be in progress when the layer goes */
        {
            "tcp connect and destroy",
            &tsx_create_and_send_req,
            "sip:user@10.125.36.63:58517;transport=tcp",
            60000,
            1000
        },
        {
            "tcp connect and destroy 2",
            &tsx_create_and_send_req,
            "sip:user@10.125.36.63:58517;transport=tcp",
            1,
            60000
        },
#endif /* PJ_HAS_TCP && PJTEST_HAS_OUTSIDE_ROUTE */
    };
    int rc;
    unsigned i;
    const int INDENT = 2;

    pj_log_add_indent(INDENT);
    destroy_endpt();

    for (i=0; i<PJ_ARRAY_SIZE(test_entries); ++i) {
        struct test_desc *td = &test_entries[i];

        PJ_LOG(3,(THIS_FILE, "%s", td->title));

        pj_log_add_indent(INDENT);
        save_tsx_test_state(&state);

        rc = init_endpt();
        if (rc != PJ_SUCCESS) {
            pj_log_add_indent(-INDENT*2);
            return -10;
        }

        held_tx_sent = PJ_FALSE;
        rc = td->func(td->arg);
        if (rc != PJ_SUCCESS) {
            destroy_endpt();
            init_endpt();
            pj_log_add_indent(-INDENT*2);
            return -20;
        }

        flush_events(td->sleep_before_unload);
        if (!td->answer_on_stop)
            pjsip_tsx_layer_destroy();
        if (td->after_unload)
            (*td->after_unload)();
        flush_events(td->sleep_after_unload);
        destroy_endpt();

        if (td->tsx_destroyed_only) {
            rc = 0;
            if (!watched_tsx_destroyed)
                rc = -35;
            else if (held_tx_sent)
                rc = -36;
            else if (td->answer_on_stop && !held_tsx_alive_at_answer)
                rc = -37;
            if (rc != 0) {
                PJ_LOG(3,(THIS_FILE, "the transaction was not destroyed, "
                          "its request was sent, or it was destroyed "
                          "too early"));
                init_endpt();
                pj_log_add_indent(-INDENT*2);
                return rc;
            }
        } else if (held_tx_sent) {
            PJ_LOG(3,(THIS_FILE, "the request of the ended transaction "
                      "was sent"));
            init_endpt();
            pj_log_add_indent(-INDENT*2);
            return -38;
        } else {
            rc = check_tsx_test_state(&state);
            if (rc != PJ_SUCCESS) {
                init_endpt();
                pj_log_add_indent(-INDENT*2);
                return -30;
            }
        }

        pj_log_add_indent(-INDENT);
    }

    init_endpt();

    pj_log_add_indent(-INDENT);
    return 0;
}


#if PJ_HAS_TCP && PJ_HAS_THREADS
static volatile pj_bool_t poller_quit;

static int poller_proc(void *arg)
{
    PJ_UNUSED_ARG(arg);

    while (!poller_quit) {
        pj_time_val timeout = {0, 10};
        pjsip_endpt_handle_events(endpt, &timeout);
    }
    return 0;
}

/* Terminate a transaction while its send callback waits for its lock. Without
 * the fix the callback releases the transaction twice, which is caught by the
 * group lock assertion or by ASan; if it doesn't release it, the transaction
 * is never destroyed.
 */
int tsx_send_cb_terminate_test(unsigned tid)
{
    char uri[PJSIP_MAX_URL_SIZE];
    pj_str_t target;
    pjsip_tpselector tp_sel;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    int rc = 0;

    pj_ansi_snprintf(uri, sizeof(uri),
                     "sip:tsx_send_cb_test@127.0.0.1:%d;transport=tcp",
                     tsx_test[tid].port);
    target = pj_str(uri);

    PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt, &pjsip_invite_method,
                                               &target, &target, &target,
                                               NULL, NULL, -1, NULL, &tdata),
                    NULL, return -300);
    PJ_TEST_SUCCESS(pjsip_tsx_create_uac(NULL, tdata, &tsx), NULL,
                    { pjsip_tx_data_dec_ref(tdata); return -305; });
    watched_tsx_destroyed = PJ_FALSE;
    PJ_TEST_SUCCESS(pj_grp_lock_add_handler(tsx->grp_lock, NULL, NULL,
                                            &on_watched_tsx_destroy),
                    NULL, { rc = -307; goto on_error; });

    /* A new connection, so that the send waits for the connect */
    pj_bzero(&tp_sel, sizeof(tp_sel));
    tp_sel.disable_connection_reuse = PJ_TRUE;
    PJ_TEST_SUCCESS(pjsip_tsx_set_transport(tsx, &tp_sel), NULL,
                    { rc = -310; goto on_error; });

    pool = pjsip_endpt_create_pool(endpt, "tsxsendcb", 512, 512);
    PJ_TEST_NOT_NULL(pool, NULL, { rc = -312; goto on_error; });

    pjsip_tx_data_add_ref(tdata);

    pj_grp_lock_acquire(tsx->grp_lock);
    PJ_TEST_SUCCESS(pjsip_tsx_send_msg(tsx, NULL), NULL,
                    { pjsip_tx_data_dec_ref(tdata); rc = -315;
                      goto on_terminate; });
    PJ_TEST_TRUE(tdata->is_pending, "the send should wait for the connect",
                 { rc = -320; goto on_terminate; });

    poller_quit = PJ_FALSE;
    PJ_TEST_SUCCESS(pj_thread_create(pool, "tsxsendcb", &poller_proc, NULL,
                                     0, 0, &thread),
                    NULL, { rc = -325; goto on_terminate; });

    /* Let the poller complete the connect, then its send callback waits for
     * our lock. If it is slower, the test passes without reaching the race.
     */
    pj_thread_sleep(500);

on_terminate:
    pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    pj_grp_lock_release(tsx->grp_lock);

    if (thread) {
        flush_events(500);
        poller_quit = PJ_TRUE;
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    pj_pool_release(pool);

    flush_events(500);
    if (pjsip_tx_data_dec_ref(tdata) != PJSIP_EBUFDESTROYED && rc == 0)
        rc = -330;
    if (!watched_tsx_destroyed && rc == 0)
        rc = -335;

    return rc;

on_error:
    pjsip_tx_data_dec_ref(tdata);
    pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    return rc;
}
#endif
