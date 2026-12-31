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
#include <pjsua-lib/pjsua.h>
#include <pjsua-lib/pjsua_internal.h>


#define THIS_FILE               "pjsua_call.c"


/* Retry interval of sending re-INVITE for locking a codec when remote
 * SDP answer contains multiple codec, in milliseconds.
 */
#define LOCK_CODEC_RETRY_INTERVAL   200

/*
 * Max UPDATE/re-INVITE retry to lock codec
 */
#define LOCK_CODEC_MAX_RETRY         5

/* Determine whether we should restart ICE upon receiving a re-INVITE
 * with no SDP.
 */
#define RESTART_ICE_ON_REINVITE      1

/* Retry interval of trying to hangup a call. */
#define CALL_HANGUP_RETRY_INTERVAL   5000

/* Max number of hangup retries. */
#define CALL_HANGUP_MAX_RETRY        4

static long ack_callback_inv_tls = -1;

/* Set while this thread handles pjsua's events or transport callback */
static long in_events_tls = -1;
static long call_owner_tls = -1;

pj_status_t pjsua_call_owner_scope_begin(pjsua_call_owner_scope *scope,
                                        pjsua_call_id call_id,
                                        const void *owner)
{
    if (call_owner_tls == -1)
        return PJ_EINVALIDOP;

    scope->call_id = call_id;
    scope->owner = owner;
    scope->previous = pj_thread_local_get(call_owner_tls);
    return pj_thread_local_set(call_owner_tls, scope);
}

void pjsua_call_owner_scope_end(pjsua_call_owner_scope *scope)
{
    if (call_owner_tls != -1 &&
        pj_thread_local_get(call_owner_tls) == scope)
    {
        pj_thread_local_set(call_owner_tls, scope->previous);
    }
}

/* Consume the scope before logging or any callback can reenter a C API. */
PJ_INLINE(const void *) take_call_owner(pjsua_call_id call_id)
{
    pjsua_call_owner_scope *scope;
    const void *owner;

    if (call_owner_tls == -1)
        return NULL;
    scope = pj_thread_local_get(call_owner_tls);
    if (!scope || scope->call_id != call_id)
        return NULL;

    owner = scope->owner;
    scope->owner = NULL;
    return owner;
}

/* Caller holds call_owner_mutex. */
PJ_INLINE(pj_status_t) check_call_owner(const pjsua_call *call,
                                        const void *owner,
                                        pj_bool_t for_hangup)
{
    if (!owner || call->user_data == owner)
        return PJ_SUCCESS;
    if (for_hangup && !call->user_data && call->hangup_owner == owner)
        return PJ_EIGNORED;
    return PJSIP_ESESSIONTERMINATED;
}

/*
 * The INFO method.
 */
const pjsip_method pjsip_info_method =
{
    PJSIP_OTHER_METHOD,
    { "INFO", 4 }
};

/* UPDATE method */
static const pjsip_method pjsip_update_method =
{
    PJSIP_OTHER_METHOD,
    { "UPDATE", 6 }
};

/* This callback receives notification from invite session when the
 * session state has changed.
 */
static void pjsua_call_on_state_changed(pjsip_inv_session *inv,
                                        pjsip_event *e);

/* This callback is called by invite session framework when UAC session
 * has forked.
 */
static void pjsua_call_on_forked( pjsip_inv_session *inv,
                                  pjsip_event *e);

/*
 * Callback to be called when SDP offer/answer negotiation has just completed
 * in the session. This function will start/update media if negotiation
 * has succeeded.
 */
static void pjsua_call_on_media_update(pjsip_inv_session *inv,
                                       pj_status_t status);

/*
 * Called when session received new offer.
 */
static void pjsua_call_on_rx_offer(pjsip_inv_session *inv,
                                struct pjsip_inv_on_rx_offer_cb_param *param);

/*
 * Called when receiving re-INVITE.
 */
static pj_status_t pjsua_call_on_rx_reinvite(pjsip_inv_session *inv,
                                             const pjmedia_sdp_session *offer,
                                             pjsip_rx_data *rdata);

/*
 * Called to generate new offer.
 */
static void pjsua_call_on_create_offer(pjsip_inv_session *inv,
                                       pjmedia_sdp_session **offer);

/*
 * This callback is called when transaction state has changed in INVITE
 * session. We use this to trap:
 *  - incoming REFER request.
 *  - incoming MESSAGE request.
 */
static void pjsua_call_on_tsx_state_changed(pjsip_inv_session *inv,
                                            pjsip_transaction *tsx,
                                            pjsip_event *e);

/*
 * Redirection handler.
 */
static pjsip_redirect_op pjsua_call_on_redirected(pjsip_inv_session *inv,
                                                  const pjsip_uri *target,
                                                  const pjsip_event *e);

/*
 * UAC transaction termination override handler.
 */
static pj_bool_t pjsua_call_on_uac_tsx_terminate_session(
                                            pjsip_inv_session *inv,
                                            pjsip_transaction *tsx,
                                            pjsip_event *e);

/*
 * This callback is called by the invite session framework when it needs to
 * send an ACK request for the 2xx response of INVITE, and the application
 * has asked to handle the ACK transmission manually.
 */
static void pjsua_call_on_send_ack(pjsip_inv_session *inv,
                                   pjsip_rx_data *rdata);

#if PJSUA_HAS_SIPREC
/*
 * SIPREC metadata verification handler.
 */
static pj_status_t pjsua_call_on_verify_siprec_update(
                                    pjsip_inv_session *inv,
                                    struct pjsip_inv_on_verify_siprec_cb_param *param);

/*
 * SIPREC metadata update notification handler.
 */
static void pjsua_call_on_siprec_metadata_update(
                                    pjsip_inv_session *inv,
                                    struct pjsip_inv_on_siprec_metadata_cb_param *param);
#endif


/* Create SDP for call hold. */
static pj_status_t create_sdp_of_call_hold(pjsua_call *call,
                                           pjmedia_sdp_session **p_sdp);

/*
 * Callback called by event framework when the xfer subscription state
 * has changed.
 */
static void xfer_client_on_evsub_state( pjsip_evsub *sub, pjsip_event *event);
static void xfer_server_on_evsub_state( pjsip_evsub *sub, pjsip_event *event);

/* Timer callback to send re-INVITE/UPDATE to lock codec or ICE update */
static void reinv_timer_cb(pj_timer_heap_t *th, pj_timer_entry *entry);

/* Timer callback to hangup the call */
static void hangup_timer_cb(pj_timer_heap_t *th, pj_timer_entry *entry);

/* Check and send reinvite for lock codec and ICE update */
static pj_status_t process_pending_reinvite(pjsua_call *call);

/* Timer callbacks for trickle ICE */
static void trickle_ice_send_sip_info(pj_timer_heap_t *th,
                                      struct pj_timer_entry *te);
static void trickle_ice_retrans_18x(pj_timer_heap_t *th,
                                    struct pj_timer_entry *te);

/* End call session */
static pj_status_t call_inv_end_session(pjsua_call *call,
                                        unsigned code,
                                        const pj_str_t *reason,
                                        const pjsua_msg_data *msg_data);

/*
 * Reset call descriptor.
 */
static void reset_call(pjsua_call_id id)
{
    pjsua_call *call = &pjsua_var.calls[id];
    unsigned med_init_cnt;
    pj_bool_t med_wait;
    pj_pool_t *hangup_req_pool;
    unsigned i;

    if (call->incoming_data) {
        pjsip_rx_data_free_cloned(call->incoming_data);
        call->incoming_data = NULL;
    }

    /* The media init that was to process a call replace won't run */
    if (call->async_call.replaced_dlg) {
        pj_grp_lock_dec_ref(pjsip_dlg_get_lock(call->async_call.replaced_dlg));
        call->async_call.replaced_dlg = NULL;
    }

    /* A deleted owner may be releasing the call at the same time */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    /* A media init still running owns the slot. A deferred hangup is
     * dropped: its timer finds nothing pending.
     */
    med_init_cnt = call->med_init_cnt;
    med_wait = call->med_wait;
    hangup_req_pool = call->hangup_req.pool;
    pj_bzero(call, sizeof(*call));
    call->index = id;
    call->med_init_cnt = med_init_cnt;
    call->med_wait = med_wait;
    call->last_text.ptr = call->last_text_buf_;
    call->cname.ptr = call->cname_buf;
    call->cname.slen = sizeof(call->cname_buf);
    for (i=0; i<PJ_ARRAY_SIZE(call->media); ++i) {
        pjsua_call_media *call_med = &call->media[i];
        call_med->ssrc = pj_rand();
        call_med->strm.a.conf_slot = PJSUA_INVALID_ID;
        call_med->strm.v.cap_win_id = PJSUA_INVALID_ID;
        call_med->strm.v.rdr_win_id = PJSUA_INVALID_ID;
        call_med->strm.v.strm_dec_slot = PJSUA_INVALID_ID;
        call_med->strm.v.strm_enc_slot = PJSUA_INVALID_ID;
        call_med->call = call;
        call_med->idx = i;
        call_med->tp_auto_del = PJ_TRUE;
    }
    pj_memcpy(call->media_prov, call->media, sizeof(call->media));
    pjsua_call_setting_default(&call->opt);
    pj_timer_entry_init(&call->reinv_timer, PJ_FALSE,
                        (void*)(pj_size_t)id, &reinv_timer_cb);
    pj_bzero(&call->trickle_ice, sizeof(call->trickle_ice));
    pj_timer_entry_init(&call->trickle_ice.timer, 0,
                        (void*)(pj_size_t)id, &trickle_ice_send_sip_info);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    if (hangup_req_pool)
        pj_pool_release(hangup_req_pool);
}

/* pjsua_media_init_cancelled() under call_owner_mutex: a hangup may set
 * the call's hangup_req meanwhile
 */
static pj_bool_t call_media_init_cancelled(const pjsua_call *call)
{
    pj_bool_t cancelled;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    cancelled = pjsua_media_init_cancelled(call);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    return cancelled;
}

/* Mark this thread as handling pjsua's events, its transport state
 * callback or a call state callback, where a callback may hold a dialog
 * or the transport manager: make call's wait mustn't release its locks
 * then. Returns the previous mark, to be restored afterwards.
 */
pj_bool_t pjsua_call_set_in_events(pj_bool_t in_events)
{
    pj_bool_t prev;

    if (in_events_tls == -1)
        return PJ_FALSE;
    prev = pj_thread_local_get(in_events_tls) != NULL;
    pj_thread_local_set(in_events_tls, in_events? (void*)&pjsua_var : NULL);
    return prev;
}

pj_bool_t pjsua_call_in_events(void)
{
    return in_events_tls != -1 && pj_thread_local_get(in_events_tls) != NULL;
}

/* Report the call state with the mark set: the callback may also run on an
 * app thread, e.g. from pjsua_call_hangup(), with a dialog held.
 */
static void call_report_state(pjsua_call_id call_id, pjsip_event *e)
{
    pj_bool_t prev_mark = pjsua_call_set_in_events(PJ_TRUE);

    (*pjsua_var.ua_cfg.cb.on_call_state)(call_id, e);
    pjsua_call_set_in_events(prev_mark);
}

/* Bracket a media init that may wait for STUN (#5380): the slot stays
 * reserved and pjsua_destroy() waits for it. Called with the dialog held,
 * so it uses the leaf call_owner_mutex.
 */
void pjsua_call_med_init_begin(pjsua_call *call)
{
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    ++call->med_init_cnt;
    ++pjsua_var.med_init_cnt;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
}

void pjsua_call_med_init_end(pjsua_call *call)
{
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    pj_assert(call->med_init_cnt > 0 && pjsua_var.med_init_cnt > 0);
    if (call->med_init_cnt > 0)
        --call->med_init_cnt;
    if (pjsua_var.med_init_cnt > 0)
        --pjsua_var.med_init_cnt;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
}

/* Get DTMF method type name */
static const char* get_dtmf_method_name(int type)
{
    switch (type) {
        case PJSUA_DTMF_METHOD_RFC2833:   
            return "RFC2833";
        case PJSUA_DTMF_METHOD_SIP_INFO:  
            return "SIP INFO";
    }
    return "(Unknown)";
}

/*
 * Init call subsystem.
 */
pj_status_t pjsua_call_subsys_init(const pjsua_config *cfg)
{
    pjsip_inv_callback inv_cb;
    unsigned i;
    const pj_str_t str_norefersub = { "norefersub", 10 };
    const pj_str_t str_trickle_ice = { "trickle-ice", 11 };
    pj_status_t status;

    /* Copy config */
    pjsua_config_dup(pjsua_var.pool, &pjsua_var.ua_cfg, cfg);

    if (pjsua_var.ua_cfg.cb.on_call_send_ack) {
        status = pj_thread_local_alloc(&ack_callback_inv_tls);
        if (status != PJ_SUCCESS)
            return status;
    }

    status = pj_thread_local_alloc(&in_events_tls);
    if (status != PJ_SUCCESS)
        return status;
    status = pj_thread_local_alloc(&call_owner_tls);
    if (status != PJ_SUCCESS)
        return status;

    /* Verify settings */
    if (pjsua_var.ua_cfg.max_calls > PJSUA_MAX_CALLS) 
        pjsua_var.ua_cfg.max_calls = PJSUA_MAX_CALLS;
    
    pjsua_var.calls = (pjsua_call *)pj_pool_zalloc(pjsua_var.pool,
                                                   sizeof(pjsua_call) *
                                                   pjsua_var.ua_cfg.max_calls);
    if (!pjsua_var.calls)
        return PJ_ENOMEM;

    /* Init calls array. */
    for (i = 0U; i < pjsua_var.ua_cfg.max_calls; ++i)
        reset_call(i);

    /* Check the route URI's and force loose route if required */
    for (i=0; i<pjsua_var.ua_cfg.outbound_proxy_cnt; ++i) {
        status = normalize_route_uri(pjsua_var.pool,
                                     &pjsua_var.ua_cfg.outbound_proxy[i]);
        if (status != PJ_SUCCESS)
            return status;
    }

    /* Initialize invite session callback. */
    pj_bzero(&inv_cb, sizeof(inv_cb));
    inv_cb.on_state_changed = &pjsua_call_on_state_changed;
    inv_cb.on_new_session = &pjsua_call_on_forked;
    inv_cb.on_media_update = &pjsua_call_on_media_update;
    inv_cb.on_rx_offer2 = &pjsua_call_on_rx_offer;
    inv_cb.on_create_offer = &pjsua_call_on_create_offer;
    inv_cb.on_tsx_state_changed = &pjsua_call_on_tsx_state_changed;
    inv_cb.on_redirected = &pjsua_call_on_redirected;
    inv_cb.on_rx_reinvite = &pjsua_call_on_rx_reinvite;
    if (pjsua_var.ua_cfg.cb.on_call_send_ack) {
        inv_cb.on_send_ack = &pjsua_call_on_send_ack;
    }
    if (pjsua_var.ua_cfg.cb.on_call_tsx_terminate_session) {
        inv_cb.on_uac_tsx_terminate_session =
                                    &pjsua_call_on_uac_tsx_terminate_session;
    }

#if PJSUA_HAS_SIPREC
    inv_cb.on_verify_siprec_update = &pjsua_call_on_verify_siprec_update;
    if (pjsua_var.ua_cfg.cb.on_call_siprec_metadata_update) {
        inv_cb.on_siprec_metadata_update = &pjsua_call_on_siprec_metadata_update;
    }
#endif

    /* Initialize invite session module: */
    status = pjsip_inv_usage_init(pjsua_var.endpt, &inv_cb);
    PJ_ASSERT_RETURN(status == PJ_SUCCESS, status);

    /* Add "norefersub" in Supported header */
    if (pjsua_var.ua_cfg.no_refer_sub) {
        pjsip_endpt_add_capability(pjsua_var.endpt, NULL, PJSIP_H_SUPPORTED,
                                   NULL, 1, &str_norefersub);
    }

    /* Add "INFO" in Allow header, for DTMF and video key frame request. */
    pjsip_endpt_add_capability(pjsua_var.endpt, NULL, PJSIP_H_ALLOW,
                               NULL, 1, &pjsip_info_method.name);

    /* Add "trickle-ice" in Supported header */
    pjsip_endpt_add_capability(pjsua_var.endpt, NULL, PJSIP_H_SUPPORTED,
                               NULL, 1, &str_trickle_ice);

    return status;
}


/*
 * Start call subsystem.
 */
pj_status_t pjsua_call_subsys_start(void)
{
    /* Nothing to do */
    return PJ_SUCCESS;
}


/* Destroy call subsystem resources. */
void pjsua_call_subsys_destroy(void)
{
    if (call_owner_tls != -1) {
        pj_thread_local_free(call_owner_tls);
        call_owner_tls = -1;
    }
    if (in_events_tls != -1) {
        pj_thread_local_free(in_events_tls);
        in_events_tls = -1;
    }
    if (ack_callback_inv_tls != -1) {
        pj_thread_local_free(ack_callback_inv_tls);
        ack_callback_inv_tls = -1;
    }
}


/*
 * Get maximum number of calls configured in pjsua.
 */
PJ_DEF(unsigned) pjsua_call_get_max_count(void)
{
    return pjsua_var.ua_cfg.max_calls;
}


/*
 * Get number of currently active calls.
 */
PJ_DEF(unsigned) pjsua_call_get_count(void)
{
    return pjsua_var.call_cnt;
}


/*
 * Enum calls.
 */
PJ_DEF(pj_status_t) pjsua_enum_calls( pjsua_call_id ids[],
                                      unsigned *count)
{
    unsigned i, c;

    PJ_ASSERT_RETURN(ids && *count, PJ_EINVAL);

    PJSUA_LOCK();

    for (i=0, c=0; c<*count && i<pjsua_var.ua_cfg.max_calls; ++i) {
        if (!pjsua_var.calls[i].inv)
            continue;
        ids[c] = i;
        ++c;
    }

    *count = c;

    PJSUA_UNLOCK();

    return PJ_SUCCESS;
}


/* A media init still running keeps the slot reserved */
static pj_bool_t call_slot_is_free(const pjsua_call *call)
{
    unsigned med_init_cnt;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    med_init_cnt = call->med_init_cnt;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return call->inv == NULL && call->async_call.dlg == NULL &&
           med_init_cnt == 0;
}

/* Allocate one call id */
static pjsua_call_id alloc_call_id(void)
{
    pjsua_call_id cid;

#if 1
    /* New algorithm: round-robin */
    if (pjsua_var.next_call_id >= (int)pjsua_var.ua_cfg.max_calls ||
        pjsua_var.next_call_id < 0)
    {
        pjsua_var.next_call_id = 0;
    }

    for (cid=pjsua_var.next_call_id;
         cid<(int)pjsua_var.ua_cfg.max_calls;
         ++cid)
    {
        if (call_slot_is_free(&pjsua_var.calls[cid])) {
            ++pjsua_var.next_call_id;
            return cid;
        }
    }

    for (cid=0; cid < pjsua_var.next_call_id; ++cid) {
        if (call_slot_is_free(&pjsua_var.calls[cid])) {
            ++pjsua_var.next_call_id;
            return cid;
        }
    }

#else
    /* Old algorithm */
    for (cid=0; cid<(int)pjsua_var.ua_cfg.max_calls; ++cid) {
        if (pjsua_var.calls[cid].inv == NULL)
            return cid;
    }
#endif

    return PJSUA_INVALID_ID;
}

/* Get signaling secure level.
 * Return:
 *  0: if signaling is not secure
 *  1: if TLS transport is used for immediate hop
 *  2: if end-to-end signaling is secure.
 */
static int get_secure_level(pjsua_acc_id acc_id, const pj_str_t *dst_uri)
{
    const pj_str_t tls = pj_str(";transport=tls");
    const pj_str_t sips = pj_str("sips:");
    pjsua_acc *acc = &pjsua_var.acc[acc_id];

    if (pj_stristr(dst_uri, &sips))
        return 2;

    if (!pj_list_empty(&acc->route_set)) {
        pjsip_route_hdr *r = acc->route_set.next;
        pjsip_uri *uri = r->name_addr.uri;
        pjsip_sip_uri *sip_uri;

        sip_uri = (pjsip_sip_uri*)pjsip_uri_get_uri(uri);
        if (pj_stricmp2(&sip_uri->transport_param, "tls")==0)
            return 1;

    } else {
        if (pj_stristr(dst_uri, &tls))
            return 1;
    }

    return 0;
}

/*
static int call_get_secure_level(pjsua_call *call)
{
    if (call->inv->dlg->secure)
        return 2;

    if (!pj_list_empty(&call->inv->dlg->route_set)) {
        pjsip_route_hdr *r = call->inv->dlg->route_set.next;
        pjsip_uri *uri = r->name_addr.uri;
        pjsip_sip_uri *sip_uri;

        if (!PJSIP_URI_SCHEME_IS_SIP(uri) && !PJSIP_URI_SCHEME_IS_SIPS(uri))
            return 0;
        sip_uri = (pjsip_sip_uri*)pjsip_uri_get_uri(uri);
        if (pj_stricmp2(&sip_uri->transport_param, "tls")==0)
            return 1;

    } else {
        pjsip_sip_uri *sip_uri;

        if (PJSIP_URI_SCHEME_IS_SIPS(call->inv->dlg->target))
            return 2;
        if (!PJSIP_URI_SCHEME_IS_SIP(call->inv->dlg->target))
            return 0;

        sip_uri = (pjsip_sip_uri*) pjsip_uri_get_uri(call->inv->dlg->target);
        if (pj_stricmp2(&sip_uri->transport_param, "tls")==0)
            return 1;
    }

    return 0;
}
*/

/* Outgoing call callback when media transport creation is completed. */
static pj_status_t
on_make_call_med_tp_complete(pjsua_call_id call_id,
                             const pjsua_med_tp_state_info *info)
{
    pjmedia_sdp_session *offer = NULL;
    pjsip_inv_session *inv = NULL;
    pjsua_call *call;
    pjsua_acc *acc;
    pjsip_dialog *dlg;
    unsigned options = 0;
    pjsip_tx_data *tdata;
    pj_bool_t cb_called = PJ_FALSE;
    pjsip_tpselector tp_sel;
    pj_status_t status = (info? info->status: PJ_SUCCESS);

    /* Get call, account, and dialog */
    PJ_ASSERT_RETURN(call_id != PJSUA_INVALID_ID, PJ_EINVAL);
    call = &pjsua_var.calls[call_id];
    acc = &pjsua_var.acc[call->acc_id];
    dlg = call->async_call.dlg;

    PJSUA_LOCK();

    /* Increment the dialog's lock otherwise when invite session creation
     * fails the dialog will be destroyed prematurely.
     */
    pjsip_dlg_inc_lock(dlg);

    /* Decrement dialog session. */
    pjsip_dlg_dec_session(dlg, &pjsua_var.mod);

    if (status != PJ_SUCCESS) {
        pj_str_t err_str;
        pj_ssize_t title_len;

        call->last_code = PJSIP_SC_TEMPORARILY_UNAVAILABLE;
        pj_strcpy2(&call->last_text, "Media init error: ");

        title_len = call->last_text.slen;
        err_str = pj_strerror(status, call->last_text_buf_ + title_len,
                              sizeof(call->last_text_buf_) - title_len);
        call->last_text.slen += err_str.slen;

        pjsua_perror(THIS_FILE, "Error initializing media channel", status);
        goto on_error;
    }

    /* pjsua_media_channel_deinit() has been called or
     * call has been hung up.
     */
    if (call->async_call.med_ch_deinit ||
        call->async_call.call_var.out_call.hangup)
    {
        PJ_LOG(4,(THIS_FILE, "Call has been hung up or media channel has "
                             "been deinitialized"));
        goto on_error;
    }

    /* Create offer */
    offer = call->async_call.call_var.out_call.local_sdp;
    if (!offer && (call->opt.flag & PJSUA_CALL_NO_SDP_OFFER) == 0) {
        status = pjsua_media_channel_create_sdp(call->index, dlg->pool, NULL,
                                                &offer, NULL);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Error initializing media channel", status);
            goto on_error;
        }
    }

    /* Create the INVITE session: */
    options |= PJSIP_INV_SUPPORT_100REL;
    if (acc->cfg.require_100rel == PJSUA_100REL_MANDATORY)
        options |= PJSIP_INV_REQUIRE_100REL;
    if (acc->cfg.use_timer != PJSUA_SIP_TIMER_INACTIVE) {
        options |= PJSIP_INV_SUPPORT_TIMER;
        if (acc->cfg.use_timer == PJSUA_SIP_TIMER_REQUIRED)
            options |= PJSIP_INV_REQUIRE_TIMER;
        else if (acc->cfg.use_timer == PJSUA_SIP_TIMER_ALWAYS)
            options |= PJSIP_INV_ALWAYS_USE_TIMER;
    }
    if (acc->cfg.ice_cfg.enable_ice &&
        acc->cfg.ice_cfg.ice_opt.trickle != PJ_ICE_SESS_TRICKLE_DISABLED)
    {
        options |= PJSIP_INV_SUPPORT_TRICKLE_ICE;
    }
    if (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED)
        options |= PJSIP_INV_SDP_PASSTHROUGH;

    status = pjsip_inv_create_uac( dlg, offer, options, &inv);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Invite session creation failed", status);
        goto on_error;
    }

    /* Init Session Timers */
    status = pjsip_timer_init_session(inv, &acc->cfg.timer_setting);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Session Timer init failed", status);
        goto on_error;
    }

    /* Create and associate our data in the session. */
    call->inv = inv;

    dlg->mod_data[pjsua_var.mod.id] = call;
    inv->mod_data[pjsua_var.mod.id] = call;

    /* Set dialog's transport based on acc's config. */
    pjsua_init_tpselector(call->acc_id, &tp_sel);
    pjsip_dlg_set_transport(dlg, &tp_sel);

    /* Set dialog Route-Set: */
    if (!pj_list_empty(&acc->route_set))
        pjsip_dlg_set_route_set(dlg, &acc->route_set);


    /* Set credentials: */
    if (acc->cred_cnt) {
        pjsip_auth_clt_set_credentials( &dlg->auth_sess,
                                        acc->cred_cnt, acc->cred);
    }

    /* Set authentication preference */
    pjsip_auth_clt_set_prefs(&dlg->auth_sess, &acc->cfg.auth_pref);

    /* Create initial INVITE: */

    status = pjsip_inv_invite(inv, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create initial INVITE request",
                     status);
        goto on_error;
    }


    /* Add additional headers etc */

    pjsua_process_msg_data( tdata,
                            call->async_call.call_var.out_call.msg_data);

    /* Must increment call counter now */
    ++pjsua_var.call_cnt;

    /* Send initial INVITE: */

    status = pjsip_inv_send_msg(inv, tdata);
    if (status != PJ_SUCCESS) {
        cb_called = PJ_TRUE;

        /* If call inv hasn't been cleared from on_call_state(DISCONNECTED),
         * we clear it here.
         */
        if (call->inv) {
            pjsip_inv_terminate(inv, PJSIP_SC_OK, PJ_FALSE);
            --pjsua_var.call_cnt;
        }

        call->inv = inv = NULL;
        goto on_error;
    }

    /* Done. */
    call->med_ch_cb = NULL;

    pjsip_dlg_dec_lock(dlg);
    PJSUA_UNLOCK();

    return PJ_SUCCESS;

on_error:
    if (inv == NULL && call_id != -1 && !cb_called &&
        !call->hanging_up &&
        pjsua_var.ua_cfg.cb.on_call_state)
    {
        /* Use user event rather than NULL to avoid crash in
         * unsuspecting app.
         */
        pjsip_event user_event;
        PJSIP_EVENT_INIT_USER(user_event, 0, 0, 0, 0);

        call_report_state(call_id, &user_event);
    }

    /* This may destroy the dialog */
    pjsip_dlg_dec_lock(dlg);
    call->async_call.dlg = NULL;

    if (inv != NULL) {
        pjsip_inv_terminate(inv, PJSIP_SC_OK, PJ_FALSE);
        call->inv = NULL;
    }

    if (call_id != -1) {
        pjsua_media_channel_deinit(call_id);
        reset_call(call_id);
    }

    call->med_ch_cb = NULL;

    pjsua_check_snd_dev_idle();

    PJSUA_UNLOCK();
    return status;
}


/*
 * Cleanup call setting flag to avoid one time flags, such as
 * PJSUA_CALL_UNHOLD, PJSUA_CALL_UPDATE_CONTACT, or
 * PJSUA_CALL_NO_SDP_OFFER, to be sticky (ticket #1793).
 */
void pjsua_call_cleanup_flag(pjsua_call_setting *opt)
{
    opt->flag &= ~(PJSUA_CALL_UNHOLD | PJSUA_CALL_UPDATE_CONTACT |
                   PJSUA_CALL_NO_SDP_OFFER | PJSUA_CALL_REINIT_MEDIA |
                   PJSUA_CALL_UPDATE_VIA | PJSUA_CALL_SET_MEDIA_DIR);
}


/*
 * Initialize call settings based on account ID.
 */
PJ_DEF(void) pjsua_call_setting_default(pjsua_call_setting *opt)
{
    unsigned i;

    pj_assert(opt);

    pj_bzero(opt, sizeof(*opt));
    opt->flag = 0; //PJSUA_CALL_INCLUDE_DISABLED_MEDIA;
    opt->aud_cnt = 1;
    opt->txt_cnt = 1;

#if defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)
    opt->vid_cnt = 1;
    opt->req_keyframe_method = PJSUA_VID_REQ_KEYFRAME_SIP_INFO |
                               PJSUA_VID_REQ_KEYFRAME_RTCP_PLI;
#endif

    for (i = 0; i < PJMEDIA_MAX_SDP_MEDIA; i++) {
        opt->media_dir[i] = PJMEDIA_DIR_ENCODING_DECODING;
    }
}

PJ_DEF(void) pjsua_call_op_param_default(pjsua_call_op_param *param)
{
    pj_bzero(param, sizeof(*param));
}

/* 
 * Initialize pjsua_call_send_dtmf_param default values. 
 */
PJ_DEF(void) pjsua_call_send_dtmf_param_default(
                                             pjsua_call_send_dtmf_param *param)
{
    pj_bzero(param, sizeof(*param));
    param->duration = PJSUA_CALL_SEND_DTMF_DURATION_DEFAULT;
}

/*
 * Initialize pjsua_call_send_text_param default values.
 */
PJ_DEF(void) pjsua_call_send_text_param_default(
                                             pjsua_call_send_text_param *param)
{
    pj_bzero(param, sizeof(*param));
    param->med_idx = -1;
}

/* True if the given account's configuration defaults new calls to
 * app-managed media.
 */
static pj_bool_t acc_media_app_managed_default(pjsua_acc_id acc_id)
{
    return acc_id != PJSUA_INVALID_ID &&
           pjsua_var.acc[acc_id].cfg.media_app_managed;
}

/* Apply the account media-app-managed default. */
static void apply_acc_media_app_managed_default(pjsua_call *call)
{
    if (acc_media_app_managed_default(call->acc_id))
        call->opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;
}

static pj_status_t validate_app_sdp(const pjmedia_sdp_session *sdp,
                                   const pjsip_inv_session *inv)
{
    pj_status_t status;
    const pjmedia_sdp_session *offer;

    if (sdp && sdp->media_count > PJSUA_MAX_CALL_MEDIA) {
        PJ_LOG(1,(THIS_FILE, "Application SDP media count %u exceeds "
                  "maximum %u", sdp->media_count, PJSUA_MAX_CALL_MEDIA));
        return PJ_ETOOMANY;
    }

    if (sdp) {
        status = pjmedia_sdp_validate(sdp);
        if (status != PJ_SUCCESS) {
            PJ_PERROR(1,(THIS_FILE, status, "Invalid application SDP"));
            return status;
        }
        if (inv && inv->neg &&
            (pjmedia_sdp_neg_get_state(inv->neg) ==
                PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER ||
             pjmedia_sdp_neg_get_state(inv->neg) ==
                PJMEDIA_SDP_NEG_STATE_WAIT_NEGO))
        {
            status = pjmedia_sdp_neg_get_neg_remote(inv->neg, &offer);
            if (status != PJ_SUCCESS) {
                PJ_PERROR(1,(THIS_FILE, status, "Unable to get remote offer"));
                return status;
            }
            if (sdp->media_count != offer->media_count) {
                PJ_LOG(1,(THIS_FILE, "Application SDP answer media count %u "
                          "does not match offer count %u",
                          sdp->media_count, offer->media_count));
                return PJMEDIA_SDPNEG_EMISMEDIA;
            }
        }
    }

    return PJ_SUCCESS;
}

static pj_status_t validate_managed_sdp(pj_bool_t media_app_managed,
                                        const pjmedia_sdp_session *sdp,
                                        const pjsip_inv_session *inv)
{
    if (sdp && !media_app_managed) {
        PJ_LOG(3,(THIS_FILE, "Application SDP requires app-managed media"));
        return PJ_EINVALIDOP;
    }

    return validate_app_sdp(sdp, inv);
}

pj_status_t pjsua_call_validate_initial_local_offer(
                                      const pjsua_call *call,
                                      const pjsua_call_setting *opt,
                                      const pjmedia_sdp_session *sdp)
{
    const pjsua_call_setting *effective_opt =
        (opt && !call->opt_inited) ? opt : &call->opt;
    unsigned media_count = 0;
    pj_bool_t prepared = call->med_ch_cb || call->med_prov_cnt != 0 ||
                         (call->inv &&
                          call->inv->state == PJSIP_INV_STATE_CONFIRMED);
    pj_status_t status = validate_app_sdp(sdp, NULL);

    if (status != PJ_SUCCESS)
        return status;

    if (prepared) {
        media_count = call->med_prov_cnt;
    } else {
        if (effective_opt->flag & PJSUA_CALL_MEDIA_APP_MANAGED)
            return PJ_EINVALIDOP;
        if (effective_opt->aud_cnt > PJSUA_MAX_CALL_MEDIA ||
            effective_opt->vid_cnt > PJSUA_MAX_CALL_MEDIA ||
            effective_opt->txt_cnt > PJSUA_MAX_CALL_MEDIA ||
            effective_opt->aud_cnt + effective_opt->vid_cnt +
                effective_opt->txt_cnt > PJSUA_MAX_CALL_MEDIA)
        {
            return PJ_ETOOMANY;
        }

        media_count = effective_opt->aud_cnt + effective_opt->vid_cnt +
                      effective_opt->txt_cnt;

        if (effective_opt->flag & PJSUA_CALL_INCLUDE_DISABLED_MEDIA) {
            if (!effective_opt->aud_cnt && media_count < PJSUA_MAX_CALL_MEDIA)
                ++media_count;
#if PJMEDIA_HAS_VIDEO
            if (!effective_opt->vid_cnt && media_count < PJSUA_MAX_CALL_MEDIA)
                ++media_count;
#endif
            if (!effective_opt->txt_cnt && media_count < PJSUA_MAX_CALL_MEDIA)
                ++media_count;
        }
    }

    return sdp->media_count > media_count ? PJMEDIA_SDPNEG_EMISMEDIA :
                                            PJ_SUCCESS;
}

/* The custom Call-ID is only used by make_call() and its string belongs to
 * the application, so the call must not keep it.
 */
static void clear_custom_call_id(pjsua_call *call)
{
    pj_bzero(&call->opt.custom_call_id, sizeof(call->opt.custom_call_id));
}

static pj_status_t apply_call_setting(pjsua_call *call,
                                      const pjsua_call_setting *opt,
                                      const pjmedia_sdp_session *rem_sdp)
{
    pjsua_call_setting prev_opt;
    pj_bool_t media_app_managed;
    pj_status_t status;

    pj_assert(call);

    /* Remember the current setting so it can be restored if re-initializing
     * the media channel below fails: a rejected re-offer must not leave the
     * call holding a setting it never applied (which could e.g. drop media on
     * the next re-offer).
     */
    prev_opt = call->opt;
    media_app_managed =
                (prev_opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) != 0;

    if (call->inv && opt &&
        (opt->flag & PJSUA_CALL_MEDIA_APP_MANAGED) &&
        !(prev_opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
    {
        return PJ_EINVALIDOP;
    }

    /* Reject media counts exceeding the fixed call-media array. */
    if (opt &&
        (opt->aud_cnt > PJSUA_MAX_CALL_MEDIA ||
         opt->vid_cnt > PJSUA_MAX_CALL_MEDIA ||
         opt->txt_cnt > PJSUA_MAX_CALL_MEDIA ||
         opt->aud_cnt + opt->vid_cnt + opt->txt_cnt > PJSUA_MAX_CALL_MEDIA))
    {
        PJ_LOG(1,(THIS_FILE, "Rejecting call setting: requested media count "
                  "(aud=%u vid=%u txt=%u) exceeds maximum per call (%d)",
                  opt->aud_cnt, opt->vid_cnt, opt->txt_cnt,
                  PJSUA_MAX_CALL_MEDIA));
        return PJ_ETOOMANY;
    }

    if (!opt) {
        pjsua_call_cleanup_flag(&call->opt);
    } else {
        call->opt = *opt;
        clear_custom_call_id(call);
    }
    if (media_app_managed)
        call->opt.flag |= PJSUA_CALL_MEDIA_APP_MANAGED;

#if !PJMEDIA_HAS_VIDEO
    pj_assert(call->opt.vid_cnt == 0);
#endif

    /* The deinit below may also wait (video) */
    pjsua_call_med_init_begin(call);

    if (call->opt.flag & PJSUA_CALL_REINIT_MEDIA) {
        pj_bool_t had_inv = (call->inv != NULL);

        PJ_LOG(4, (THIS_FILE, "PJSUA_CALL_REINIT_MEDIA"));
        pjsua_media_channel_deinit(call->index);
        if (had_inv && !call->inv) {
            /* The call ended meanwhile */
            status = PJ_ECANCELLED;
            goto on_return;
        }
    }

    /* If call is established or media channel hasn't been initialized,
     * reinit media channel.
     */
    if (call->inv &&
        ((call->inv->state == PJSIP_INV_STATE_CONNECTING &&
          call->med_cnt == 0) ||
         (call->inv->state == PJSIP_INV_STATE_CONFIRMED) ||
         (call->opt.flag & PJSUA_CALL_REINIT_MEDIA)))
    {
        pjsip_role_e role = rem_sdp? PJSIP_ROLE_UAS : PJSIP_ROLE_UAC;

        status = pjsua_media_channel_init(call->index, role,
                                          call->secure_level,
                                          call->inv->pool_prov,
                                          rem_sdp, NULL,
                                          PJ_FALSE, NULL);
        if (status != PJ_SUCCESS) {
            /* The call ended meanwhile, already logged; the slot may be
             * reset, don't restore its setting.
             */
            if (status != PJ_ECANCELLED ||
                !call_media_init_cancelled(call))
            {
                pjsua_perror(THIS_FILE, "Error re-initializing media channel",
                             status);
                call->opt = prev_opt;
            }
            goto on_return;
        }
    }
    status = PJ_SUCCESS;

on_return:
    pjsua_call_med_init_end(call);
    return status;
}

static void dlg_set_via(pjsip_dialog *dlg, pjsua_acc *acc)
{
    if (acc->cfg.allow_via_rewrite && acc->via_addr.host.slen > 0) {
        pjsip_dlg_set_via_sent_by(dlg, &acc->via_addr, acc->via_tp);
    } else if (!pjsua_sip_acc_is_using_stun(acc->index) &&
               !pjsua_sip_acc_is_using_upnp(acc->index))
    {
        /* Choose local interface to use in Via if acc is not using STUN nor
         * UPnP. See https://github.com/pjsip/pjproject/issues/1804
         * The address is selected toward the actual next hop (account outbound
         * proxy if set, else the dialog's remote target); reliable transports
         * are skipped and resolved at send time.
         */
        pjsip_host_port via_addr;
        const void *via_tp;

        if (pjsua_acc_get_uac_dlg_addr(acc->index, dlg->pool, dlg, &via_addr,
                                       NULL, NULL, &via_tp) == PJ_SUCCESS)
        {
            pjsip_dlg_set_via_sent_by(dlg, &via_addr,
                                      (pjsip_transport*)via_tp);
        }
    }
}


static pj_status_t dlg_set_target(pjsip_dialog *dlg, const pj_str_t *target)
{
    pjsip_uri *target_uri;
    pj_str_t tmp;
    pj_status_t status;

    /* Parse target & verify */
    pj_strdup_with_null(dlg->pool, &tmp, target);
    target_uri = pjsip_parse_uri(dlg->pool, tmp.ptr, tmp.slen, 0);
    if (!target_uri) {
        return PJSIP_EINVALIDURI;
    }
    if (!PJSIP_URI_SCHEME_IS_SIP(target_uri) &&
        !PJSIP_URI_SCHEME_IS_SIPS(target_uri))
    {
        return PJSIP_EINVALIDSCHEME;
    }

    /* Add the new target */
    status = pjsip_target_set_add_uri(&dlg->target_set, dlg->pool,
                                      target_uri, 0);
    if (status != PJ_SUCCESS)
        return status;

    /* Set it as current target */
    status = pjsip_target_set_set_current(&dlg->target_set,
                            pjsip_target_set_get_next(&dlg->target_set));
    if (status != PJ_SUCCESS)
        return status;

    /* Update dialog target URI */
    dlg->target = target_uri;

    return PJ_SUCCESS;
}


/* Get account contact for call and update dialog transport */
void call_update_contact(pjsua_call *call, pj_str_t **new_contact)
{
    pjsip_tpselector tp_sel;
    pjsua_acc *acc = &pjsua_var.acc[call->acc_id];

    if (acc->cfg.force_contact.slen)
        *new_contact = &acc->cfg.force_contact;
    else if (acc->contact.slen)
        *new_contact = &acc->contact;
    else {
        /* Non-registering account */
        pjsip_dialog *dlg = call->inv->dlg;
        pj_str_t tmp_contact;
        pj_status_t status;

        status = pjsua_acc_create_uac_contact(dlg->pool,
                                              &tmp_contact,
                                              acc->index,
                                              &dlg->remote.info_str);
        if (status == PJ_SUCCESS) {
            *new_contact = PJ_POOL_ZALLOC_T(dlg->pool, pj_str_t);
            **new_contact = tmp_contact;
        } else {
            PJ_PERROR(3,(THIS_FILE, status,
                         "Call %d: failed creating contact "
                         "for contact update", call->index));
        }
    }


    /* When contact is changed, the account transport may have been
     * changed too, so let's update the dialog's transport too.
     */
    pjsua_init_tpselector(call->acc_id, &tp_sel);
    pjsip_dlg_set_transport(call->inv->dlg, &tp_sel);
}



/*
 * Make outgoing call to the specified URI using the specified account.
 */
PJ_DEF(pj_status_t) pjsua_call_make_call(pjsua_acc_id acc_id,
                                         const pj_str_t *dest_uri,
                                         const pjsua_call_setting *opt,
                                         void *user_data,
                                         const pjsua_msg_data *msg_data,
                                         pjsua_call_id *p_call_id)
{
    pjsua_call_op_param param;

    pjsua_call_op_param_default(&param);
    param.opt = opt;
    param.user_data = user_data;
    param.msg_data = msg_data;
    return pjsua_call_make_call2(acc_id, dest_uri, &param, p_call_id);
}

/* Give a call the user data of the call it replaces or was transferred from.
 * It is read and stored in one step: once the owner is deleted, see
 * pjsua_call_release_owner(), no call may still get it. The call's callbacks
 * are detached if its parent's are, see Call::detachCallbacks(). Returns
 * PJ_FALSE if the owner was detached and is gone: nothing could take the
 * call, nor hang it up.
 */
static pj_bool_t inherit_user_data(pjsua_call *call, const pjsua_call *parent)
{
    pj_bool_t ok;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    ok = parent->user_data || !parent->cb_detached;
    pjsua_call_change_owner(call, parent->user_data);
    call->cb_detached = parent->cb_detached;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return ok;
}

/* If parent is set, the call takes its user data instead of param's. */
static pj_status_t make_call(pjsua_acc_id acc_id,
                             const pj_str_t *dest_uri,
                             const pjsua_call_op_param *param,
                             const pjsua_call *parent,
                             pjsua_call_id *p_call_id)
{
    const pjsua_call_setting *opt = param ? param->opt : NULL;
    const pjmedia_sdp_session *sdp = param ? param->sdp : NULL;
    void *user_data = param ? param->user_data : NULL;
    const pjsua_msg_data *msg_data = param ? param->msg_data : NULL;
    pj_pool_t *tmp_pool = NULL;
    pjsip_dialog *dlg = NULL;
    pjsua_acc *acc;
    pjsua_call *call = NULL;
    int call_id = -1;
    pj_str_t contact;
    pj_bool_t media_app_managed;
    pj_bool_t outer_lock, med_bracket = PJ_FALSE;
    pj_status_t status;

    /* Check that account is valid */
    PJ_ASSERT_RETURN(acc_id>=0 && acc_id<(int)PJ_ARRAY_SIZE(pjsua_var.acc),
                     PJ_EINVAL);

    /* Check arguments */
    PJ_ASSERT_RETURN(dest_uri, PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Making call with acc #%d to %.*s", acc_id,
              (int)dest_uri->slen, dest_uri->ptr));

    pj_log_push_indent();

    /* Only a lock of its own may be released while it waits for STUN */
    outer_lock = PJSUA_LOCK_IS_LOCKED();
    PJSUA_LOCK();

    acc = &pjsua_var.acc[acc_id];
    if (!acc->valid) {
        pjsua_perror(THIS_FILE, "Unable to make call because account "
                     "is not valid", PJ_EINVALIDOP);
        status = PJ_EINVALIDOP;
        goto on_error;
    }

    media_app_managed =
                    acc->cfg.media_app_managed ||
                    (opt && (opt->flag & PJSUA_CALL_MEDIA_APP_MANAGED));
    status = validate_managed_sdp(media_app_managed, sdp, NULL);
    if (status != PJ_SUCCESS)
        goto on_error;

    if (media_app_managed && !sdp &&
        (!opt || (opt->flag & PJSUA_CALL_NO_SDP_OFFER) == 0))
    {
        PJ_LOG(3,(THIS_FILE, "Application SDP offer required for "
                             "app-managed call"));
        status = PJ_EINVALIDOP;
        goto on_error;
    }

    /* Find free call slot. */
    call_id = alloc_call_id();

    if (call_id == PJSUA_INVALID_ID) {
        pjsua_perror(THIS_FILE, "Error making call", PJ_ETOOMANY);
        status = PJ_ETOOMANY;
        goto on_error;
    }

    /* Clear call descriptor */
    reset_call(call_id);

    call = &pjsua_var.calls[call_id];

    /* Associate session with account */
    call->acc_id = acc_id;
    call->call_hold_type = acc->cfg.call_hold_type;
    apply_acc_media_app_managed_default(call);

    /* Generate per-session RTCP CNAME, according to RFC 7022. */
    pj_create_random_string(call->cname_buf, call->cname.slen);

    /* Apply call setting */
    status = apply_call_setting(call, opt, NULL);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Failed to apply call setting", status);
        goto on_error;
    } else if (!opt) {
        opt = &call->opt;
    }
    if (sdp && (call->opt.flag & PJSUA_CALL_NO_SDP_OFFER)) {
        status = PJ_EINVAL;
        goto on_error;
    }
    
    /* Create sound port if none is instantiated, to check if sound device
     * can be used. But only do this with the conference bridge, as with
     * audio switchboard (i.e. APS-Direct), we can only open the sound
     * device once the correct format has been known
     */
    if (!(call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) &&
        !pjsua_var.is_mswitch && pjsua_var.snd_port==NULL &&
        pjsua_var.null_snd==NULL && !pjsua_var.no_snd && call->opt.aud_cnt > 0)
    {
        status = pjsua_set_snd_dev_internal(pjsua_var.cap_dev,
                                            pjsua_var.play_dev);
        if (status != PJ_SUCCESS)
            goto on_error;
    }

    /* Create temporary pool */
    tmp_pool = pjsua_pool_create("tmpcall10", 512, 256);

    /* Verify that destination URI is valid before calling
     * pjsua_acc_create_uac_contact, or otherwise there
     * a misleading "Invalid Contact URI" error will be printed
     * when pjsua_acc_create_uac_contact() fails.
     */
    if (1) {
        pjsip_uri *uri;
        pj_str_t dup;

        pj_strdup_with_null(tmp_pool, &dup, dest_uri);
        uri = pjsip_parse_uri(tmp_pool, dup.ptr, dup.slen, 0);

        if (uri == NULL) {
            pjsua_perror(THIS_FILE, "Unable to make call",
                         PJSIP_EINVALIDREQURI);
            status = PJSIP_EINVALIDREQURI;
            goto on_error;
        }

        /* Verify contact URI if provided */
        if (msg_data && msg_data->contact_uri.slen) {
            pj_strdup_with_null(tmp_pool, &dup, &msg_data->contact_uri);
            uri = pjsip_parse_uri(tmp_pool, dup.ptr, dup.slen, 0);
            if (uri == NULL) {
                pjsua_perror(THIS_FILE, "Invalid contact URI",
                             PJSIP_EINVALIDREQURI);
                status = PJSIP_EINVALIDREQURI;
                goto on_error;
            }
        }

        /* Verify local URI if provided */
        if (msg_data && msg_data->local_uri.slen) {
            pj_strdup_with_null(tmp_pool, &dup, &msg_data->local_uri);
            uri = pjsip_parse_uri(tmp_pool, dup.ptr, dup.slen, 0);
            if (uri == NULL) {
                pjsua_perror(THIS_FILE, "Invalid local URI",
                             PJSIP_EINVALIDREQURI);
                status = PJSIP_EINVALIDREQURI;
                goto on_error;
            }
        }
    }

    /* Mark call start time. */
    pj_gettimeofday(&call->start_time);

    /* Reset first response time */
    call->res_time.sec = 0;

    /* Create suitable Contact header unless a Contact header has been
     * set in the account or message data.
     */
    if (msg_data && msg_data->contact_uri.slen) {
        contact = msg_data->contact_uri;
    } else if (acc->contact.slen) {
        contact = acc->contact;
    } else {
        status = pjsua_acc_create_uac_contact(tmp_pool, &contact,
                                              acc_id, dest_uri);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to generate Contact header",
                         status);
            goto on_error;
        }
    }

    /* Create outgoing dialog: */
    status = pjsip_dlg_create_uac( pjsip_ua_instance(),
                                   (msg_data && msg_data->local_uri.slen?
                                    &msg_data->local_uri: &acc->cfg.id),
                                   &contact,
                                   dest_uri,
                                   (msg_data && msg_data->target_uri.slen?
                                    &msg_data->target_uri: dest_uri),
                                   &dlg);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Dialog creation failed", status);
        goto on_error;
    }

    /*
     * Use pre defined Call-ID to be sent out with INVITE as opposed
     * to using a randomly generated Call-ID
     */

    if( opt->custom_call_id.slen > 0 ){
        pj_strdup(dlg->pool, &dlg->call_id->id, &opt->custom_call_id);
        PJ_LOG(4,(THIS_FILE, "Set user defined "
                             "Call-ID (%.*s)",
                  (int)dlg->call_id->id.slen, dlg->call_id->id.ptr  ));
    }

    /* Increment the dialog's lock otherwise when invite session creation
     * fails the dialog will be destroyed prematurely.
     */
    pjsip_dlg_inc_lock(dlg);

    dlg_set_via(dlg, acc);

    if (acc->cfg.use_shared_auth) {
        pjsip_dlg_set_auth_sess(dlg, &acc->shared_auth_sess);
    } else if (pjsua_var.ua_cfg.cb.on_auth_challenge) {
        pjsip_auth_clt_async_setting async_opt;
        pj_bzero(&async_opt, sizeof(async_opt));
        async_opt.cb = &pjsua_auth_on_challenge;
        async_opt.user_data = (void*)(pj_ssize_t)acc->index;
        pjsip_auth_clt_async_configure(&dlg->auth_sess, &async_opt);
    }

    /* Calculate call's secure level */
    call->secure_level = get_secure_level(acc_id, dest_uri);

    /* Attach user data */
    if (parent) {
        if (!inherit_user_data(call, parent)) {
            PJ_LOG(3,(THIS_FILE, "Not making the transferred call, the "
                                 "owner of call %d is gone", parent->index));
            status = PJ_EGONE;
            goto on_error;
        }
    } else {
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        call->user_data = user_data;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
    }

    /* Store variables required for the callback after the async
     * media transport creation is completed.
     */
    if (msg_data) {
        call->async_call.call_var.out_call.msg_data = pjsua_msg_data_clone(
                                                          dlg->pool, msg_data);
    }
    if (sdp) {
        call->async_call.call_var.out_call.local_sdp =
            pjmedia_sdp_session_clone(dlg->pool, sdp);
    }
    call->async_call.dlg = dlg;

    /* Temporarily increment dialog session. Without this, dialog will be
     * prematurely destroyed if dec_lock() is called on the dialog before
     * the invite session is created.
     */
    pjsip_dlg_inc_session(dlg, &pjsua_var.mod);

    if ((call->opt.flag & PJSUA_CALL_NO_SDP_OFFER) == 0 &&
        !(sdp && (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED)))
    {
        /* Init media channel. If its wait may release the lock,
         * pjsua_destroy() waits until make call has cleaned up.
         */
        call->med_unlock_pjsua = !outer_lock;
        if (!outer_lock && !pjsua_call_in_events()) {
            pjsua_call_med_init_begin(call);
            med_bracket = PJ_TRUE;
        }
        call->med_acc_gen = acc->gen;
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        call->med_acc_ip_change = acc->ip_change_cnt;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
        status = pjsua_media_channel_init(call->index, PJSIP_ROLE_UAC,
                                          call->secure_level, dlg->pool,
                                          NULL, NULL, PJ_TRUE,
                                          &on_make_call_med_tp_complete);
        call->med_unlock_pjsua = PJ_FALSE;
    }
    if (status == PJ_SUCCESS) {
        status = on_make_call_med_tp_complete(call->index, NULL);
        if (status != PJ_SUCCESS)
            goto on_error;
    } else if (status != PJ_EPENDING) {
        /* Not when the call ended during the wait, logged there */
        if (status != PJ_ECANCELLED || !call_media_init_cancelled(call)) {
            pjsua_perror(THIS_FILE, "Error initializing media channel",
                         status);
        }
        pjsip_dlg_dec_session(dlg, &pjsua_var.mod);
        goto on_error;
    }

    /* Done. */

    if (p_call_id)
        *p_call_id = call_id;

    pjsip_dlg_dec_lock(dlg);
    pj_pool_release(tmp_pool);
    PJSUA_UNLOCK();
    if (med_bracket)
        pjsua_call_med_init_end(call);

    pj_log_pop_indent();

    return PJ_SUCCESS;


on_error:
    if (dlg && call) {
        /* This may destroy the dialog */
        pjsip_dlg_dec_lock(dlg);
        call->async_call.dlg = NULL;
    }

    if (call_id != -1) {
        pjsua_media_channel_deinit(call_id);
        reset_call(call_id);
    }

    pjsua_check_snd_dev_idle();

    if (tmp_pool)
        pj_pool_release(tmp_pool);
    PJSUA_UNLOCK();
    if (med_bracket)
        pjsua_call_med_init_end(call);

    pj_log_pop_indent();
    return status;
}

PJ_DEF(pj_status_t) pjsua_call_make_call2(
                                         pjsua_acc_id acc_id,
                                         const pj_str_t *dest_uri,
                                         const pjsua_call_op_param *param,
                                         pjsua_call_id *p_call_id)
{
    return make_call(acc_id, dest_uri, param, NULL, p_call_id);
}


/* Get the NAT type information in remote's SDP */
static void update_remote_nat_type(pjsua_call *call,
                                   const pjmedia_sdp_session *sdp)
{
    const pjmedia_sdp_attr *xnat;

    xnat = pjmedia_sdp_attr_find2(sdp->attr_count, sdp->attr, "X-nat", NULL);
    if (xnat && xnat->value.slen > 0) {
        int type = xnat->value.ptr[0] - '0';
        if (type < 0 || type > PJ_STUN_NAT_TYPE_PORT_RESTRICTED)
            type = PJ_STUN_NAT_TYPE_UNKNOWN;
        call->rem_nat_type = (pj_stun_nat_type) type;
    } else {
        call->rem_nat_type = PJ_STUN_NAT_TYPE_UNKNOWN;
    }

    PJ_LOG(5,(THIS_FILE, "Call %d: remote NAT type is %d (%s)", call->index,
              call->rem_nat_type, pj_stun_get_nat_name(call->rem_nat_type)));
}


static pj_status_t process_incoming_call_replace(pjsua_call *call,
                                                 pjsip_dialog *replaced_dlg)
{
    pjsip_inv_session *replaced_inv;
    struct pjsua_call *replaced_call;
    pj_grp_lock_t *replaced_lock;
    unsigned num_locks;
    pjsip_tx_data *tdata = NULL;
    pj_status_t status = PJ_SUCCESS;

    /* Get the invite session in the dialog */
    replaced_inv = pjsip_dlg_get_inv_session(replaced_dlg);

    /* Get the replaced call instance */
    replaced_call = (pjsua_call*) replaced_dlg->mod_data[pjsua_var.mod.id];

    /* The replaced call may have been hung up or ended after the request
     * was checked, e.g. while the media transport was being created. Once
     * it has ended, its call slot may hold another call.
     */
    if (!replaced_inv || !replaced_call || replaced_call->inv != replaced_inv ||
        replaced_inv->state >= PJSIP_INV_STATE_DISCONNECTED ||
        replaced_call->hanging_up)
    {
        PJ_LOG(3,(THIS_FILE, "Declining replacement call %d, the replaced "
                             "call has ended or is being hung up",
                             call->index));

        status = pjsip_inv_answer(call->inv, PJSIP_SC_DECLINE, NULL, NULL,
                                  &tdata);
        if (status == PJ_SUCCESS && tdata)
            status = pjsip_inv_send_msg(call->inv, tdata);

        if (status != PJ_SUCCESS)
            pjsua_perror(THIS_FILE, "Error declining session", status);

        return status;
    }

    /* Notify application */
    if (pjsua_var.ua_cfg.cb.on_call_replaced)
        pjsua_var.ua_cfg.cb.on_call_replaced(replaced_call->index,
                                             call->index);

    if (replaced_call->inv->state <= PJSIP_INV_STATE_EARLY &&
        replaced_call->inv->role != PJSIP_ROLE_UAC)
    {
        if (replaced_call->last_code > 100 && replaced_call->last_code < 200)
        {
            pjsip_status_code code = replaced_call->last_code;
            pj_str_t *text = &replaced_call->last_text;

            PJ_LOG(4,(THIS_FILE, "Answering replacement call %d with %d/%.*s",
                                 call->index, code, (int)text->slen, text->ptr));

            /* Answer the new call with last response in the replaced call */
            status = pjsip_inv_answer(call->inv, code, text, NULL, &tdata);
        }
    } else {
        PJ_LOG(4,(THIS_FILE, "Answering replacement call %d with 200/OK",
                             call->index));

        /* Answer the new call with 200 response */
        status = pjsip_inv_answer(call->inv, 200, NULL, NULL, &tdata);
    }

    if (status == PJ_SUCCESS && tdata)
        status = pjsip_inv_send_msg(call->inv, tdata);

    if (status != PJ_SUCCESS)
        pjsua_perror(THIS_FILE, "Error answering session", status);

    /* Note that inv may be invalid if 200/OK has caused error in
     * starting the media.
     */

    /* Disconnect replaced invite session. The PJSUA lock is taken after
     * the dialog lock, e.g. when the call is disconnected, so release it
     * before locking the replaced dialog. Lock its group lock only, as the
     * dialog may have been destroyed (our reference keeps its memory), and
     * check again whether the call has ended.
     */
    replaced_lock = pjsip_dlg_get_lock(replaced_dlg);
    num_locks = PJSUA_RELEASE_LOCK();
    pj_grp_lock_acquire(replaced_lock);

    if (replaced_inv->state < PJSIP_INV_STATE_DISCONNECTED) {
        PJ_LOG(4,(THIS_FILE, "Disconnecting replaced call %d",
                             replaced_call->index));

        status = pjsip_inv_end_session(replaced_inv, PJSIP_SC_GONE, NULL,
                                       &tdata);
        if (status == PJ_SUCCESS && tdata)
            status = pjsip_inv_send_msg(replaced_inv, tdata);

        if (status != PJ_SUCCESS)
            pjsua_perror(THIS_FILE, "Error terminating session", status);
    }

    pj_grp_lock_release(replaced_lock);
    PJSUA_RELOCK(num_locks);

    return status;
}


static void process_pending_call_answer(pjsua_call *call)
{
    struct call_answer *answer, *next;

    /* No initial answer yet, this function should be called again later */
    if (call->inv && !call->inv->last_answer)
        return;

    answer = call->async_call.call_var.inc_call.answers.next;
    while (answer != &call->async_call.call_var.inc_call.answers) {
        next = answer->next;
        pjsua_call_answer2(call->index, answer->opt, answer->code,
                           answer->reason, answer->msg_data);

        /* Call might have been disconnected if application is answering
         * with 200/OK and the media failed to start.
         * See pjsua_call_answer() below.
         */
        if (!call->inv || !call->inv->pool_prov)
            break;

        pj_list_erase(answer);
        answer = next;
    }
}

static pj_status_t process_pending_call_hangup(pjsua_call *call)
{
    pjsip_dialog *dlg = NULL;
    pj_status_t status;

    PJ_LOG(4,(THIS_FILE, "Call %d processing pending hangup: code=%d..",
                         call->index, call->last_code));
    pj_log_push_indent();

    status = acquire_call_dlg("pending_hangup()", call->index, &call, &dlg);
    if (status != PJ_SUCCESS) {
        PJ_LOG(3, (THIS_FILE, "Call %d failed to process pending hangup",
                              call->index));
        goto on_return;
    }

    pjsua_media_channel_deinit(call->index);
    pjsua_check_snd_dev_idle();

    if (call->inv)
        call_inv_end_session(call, call->last_code, &call->last_text, NULL);

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}

#if !PJSUA_MEDIA_HAS_PJMEDIA
/* Check whether an rtpmap/fmtp attribute value refers to the given payload
 * type (SDP format). The attribute value must begin with the payload type
 * token followed by whitespace or end-of-string. An empty fmt never matches.
 */
static pj_bool_t attr_matches_fmt(const pj_str_t *attr_val,
                                  const pj_str_t *fmt)
{
    if (fmt->slen == 0)
        return PJ_FALSE;

    return (attr_val->slen >= fmt->slen &&
            pj_memcmp(attr_val->ptr, fmt->ptr, fmt->slen) == 0 &&
            (attr_val->slen == fmt->slen ||
             pj_isspace((unsigned char)attr_val->ptr[fmt->slen])));
}
#endif

pj_status_t create_temp_sdp(pj_pool_t *pool,
                            const pjmedia_sdp_session *rem_sdp,
                            pjmedia_sdp_session **p_sdp)
{
    const pj_str_t STR_AUDIO = { "audio", 5 };
    const pj_str_t STR_VIDEO = { "video", 5 };
    const pj_str_t STR_TEXT  = { "text", 4 };
    const pj_str_t STR_IP6 = { "IP6", 3};

    pjmedia_sdp_session *sdp;
    pj_sockaddr origin;
    pj_uint16_t tmp_port = 50123;
    pj_status_t status = PJ_SUCCESS;
    pj_str_t tmp_st;
    unsigned i = 0;
    pj_bool_t sess_use_ipv4 = PJ_TRUE;

    /* Get one address to use in the origin field */
    pj_sockaddr_init(PJ_AF_INET, &origin, pj_strset2(&tmp_st, "127.0.0.1"), 0);

    /* Create the base (blank) SDP */
    status = pjmedia_endpt_create_base_sdp(pjsua_var.med_endpt, pool, NULL,
                                           &origin, &sdp);
    if (status != PJ_SUCCESS)
        return status;

    if (rem_sdp->conn && pj_stricmp(&rem_sdp->conn->addr_type, &STR_IP6)==0) {
        sess_use_ipv4 = PJ_FALSE;
    }

    for (; i< rem_sdp->media_count ; ++i) {
        pjmedia_sdp_media *m = NULL;
        pjmedia_sock_info sock_info;
        pj_bool_t med_use_ipv4 = sess_use_ipv4;

        if (rem_sdp->media[i]->conn && 
            pj_stricmp(&rem_sdp->media[i]->conn->addr_type, &STR_IP6) == 0) 
        {
            med_use_ipv4 = PJ_FALSE;
        }

        pj_sockaddr_init(med_use_ipv4?PJ_AF_INET:PJ_AF_INET6, 
                         &sock_info.rtp_addr_name, 
                         med_use_ipv4?pj_strset2(&tmp_st, "127.0.0.1"):
                                      pj_strset2(&tmp_st, "::1"), 
                         rem_sdp->media[i]->desc.port? (tmp_port++):0);

        pj_sockaddr_init(med_use_ipv4?PJ_AF_INET:PJ_AF_INET6, 
                         &sock_info.rtcp_addr_name, 
                         med_use_ipv4?pj_strset2(&tmp_st, "127.0.0.1"):
                                      pj_strset2(&tmp_st, "::1"), 
                         rem_sdp->media[i]->desc.port? (tmp_port++):0);

        if (pj_stricmp(&rem_sdp->media[i]->desc.media, &STR_AUDIO)==0) {
            m = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
            status = pjmedia_endpt_create_audio_sdp(pjsua_var.med_endpt,
                                                    pool, &sock_info, 0, &m);

            if (status != PJ_SUCCESS)
                return status;
        
        } else if (pj_stricmp(&rem_sdp->media[i]->desc.media, &STR_VIDEO)==0) {
#if defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)
            m = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
            status = pjmedia_endpt_create_video_sdp(pjsua_var.med_endpt, pool,
                                                    &sock_info, 0, &m);
            if (status != PJ_SUCCESS)
                return status;
#else       
            m = pjmedia_sdp_media_clone_deactivate(pool, rem_sdp->media[i]);
#endif      
        } else if (pj_stricmp(&rem_sdp->media[i]->desc.media, &STR_TEXT)==0) {
            m = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_media);
            status = pjmedia_endpt_create_text_sdp(pjsua_var.med_endpt,
                                                   pool, &sock_info, 0, &m);

            if (status != PJ_SUCCESS)
                return status;

        } else {
            m = pjmedia_sdp_media_clone_deactivate(pool, rem_sdp->media[i]);
        }

        /* Add connection line, if none */
        if (m->conn == NULL && sdp->conn == NULL) {
            m->conn = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_conn);
            m->conn->net_type = pj_str("IN");
            if (med_use_ipv4) {
                m->conn->addr_type = pj_str("IP4");
                m->conn->addr = pj_str("127.0.0.1");
            } else {
                m->conn->addr_type = pj_str("IP6");
                m->conn->addr = pj_str("::1");
            }
        }

        /* Disable media if it has zero format/codec */
        if (m->desc.fmt_count == 0) {
#if PJSUA_MEDIA_HAS_PJMEDIA
            m->desc.fmt[m->desc.fmt_count++] = pj_str("0");
            pjmedia_sdp_media_deactivate(pool, m);
#else
            /* For 3rd-party media (empty codec registry), copy formats and
             * matching rtpmap/fmtp attributes from the remote offer so the
             * temporary answer remains valid for
             * pjsip_inv_verify_request3().
             */
            {
                const pjmedia_sdp_media *rem_m = rem_sdp->media[i];
                const pj_str_t STR_RTPMAP = { "rtpmap", 6 };
                const pj_str_t STR_FMTP   = { "fmtp",   4 };
                unsigned j, k;
                for (j = 0; j < rem_m->desc.fmt_count &&
                     m->desc.fmt_count < PJMEDIA_MAX_SDP_FMT; ++j)
                {
                    pj_strdup(pool, &m->desc.fmt[m->desc.fmt_count],
                              &rem_m->desc.fmt[j]);
                    ++m->desc.fmt_count;
                }
                for (j = 0; j < rem_m->attr_count &&
                     m->attr_count < PJMEDIA_MAX_SDP_ATTR; ++j)
                {
                    const pjmedia_sdp_attr *rem_attr = rem_m->attr[j];
                    const pj_str_t *attr_val;
                    pj_bool_t match = PJ_FALSE;
                    if (pj_stricmp(&rem_attr->name, &STR_RTPMAP) != 0 &&
                        pj_stricmp(&rem_attr->name, &STR_FMTP) != 0)
                    {
                        continue;
                    }
                    attr_val = &rem_attr->value;
                    for (k = 0; k < m->desc.fmt_count; ++k) {
                        if (attr_matches_fmt(attr_val, &m->desc.fmt[k])) {
                            match = PJ_TRUE;
                            break;
                        }
                    }
                    if (match) {
                        m->attr[m->attr_count++] =
                            pjmedia_sdp_attr_clone(pool, rem_attr);
                    }
                }
            }
#endif
        }

        sdp->media[sdp->media_count++] = m;
    }      

    *p_sdp = sdp;
    return PJ_SUCCESS;
}

static pj_status_t verify_request(const pjsua_call *call,
                                  pjsip_rx_data *rdata,
                                  pj_bool_t use_tmp_sdp,
                                  int *sip_err_code,
                                  pjsip_tx_data **response)
{
    const pjmedia_sdp_session *offer = NULL;
    pjmedia_sdp_session *answer = NULL;
    int err_code = 0;
    pj_status_t status;
    
    /* Get remote SDP offer (if any). */
    if (call->inv->neg &&
        pjmedia_sdp_neg_get_neg_remote(call->inv->neg, &offer) != PJ_SUCCESS)
    {
        offer = NULL;
    }

    if (pjsua_call_media_is_app_managed(call)) {
        status = PJ_SUCCESS;
    } else if (use_tmp_sdp) {
        if (offer == NULL)
            return PJ_SUCCESS;

        /* Create temporary SDP to check for codec support and capability 
         * to handle the required SIP extensions.
         */
        status = create_temp_sdp(call->inv->pool_prov, offer, &answer);

        if (status != PJ_SUCCESS) {
            err_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            pjsua_perror(THIS_FILE, "Error creating SDP answer", status);
        }
    } else {
        status = pjsua_media_channel_create_sdp(call->index,
                                                call->async_call.dlg->pool,
                                                offer, &answer, sip_err_code);

        if (status != PJ_SUCCESS) {
            err_code = *sip_err_code;
            pjsua_perror(THIS_FILE, "Error creating SDP answer", status);
        } else {
            status = pjsip_inv_set_local_sdp(call->inv, answer);
            if (status != PJ_SUCCESS) {
                err_code = PJSIP_SC_NOT_ACCEPTABLE_HERE;                
                pjsua_perror(THIS_FILE, "Error setting local SDP", status);
            }
        }
    }

    if (status == PJ_SUCCESS) {
        unsigned options = 0;
        pjsip_tx_data *tx_data_resp = NULL;

        /* Add SIPREC support to prevent the "bad extension" error */
        options |= PJSIP_INV_SUPPORT_SIPREC;

        /* Verify that we can handle the request. */
        status = pjsip_inv_verify_request3(rdata,
                                           call->inv->pool_prov, &options, 
                                           offer, answer, NULL, 
                                           pjsua_var.endpt, &tx_data_resp);
        if (status != PJ_SUCCESS) {
            /*
             * No we can't handle the incoming INVITE request.
             */
            pjsua_perror(THIS_FILE, "Request verification failed", status);

            if (tx_data_resp)
                err_code = tx_data_resp->msg->line.status.code;
            else
                err_code = PJSIP_SC_NOT_ACCEPTABLE_HERE;

            if (response)
                *response = tx_data_resp;
        }
    }

    if (sip_err_code && status != PJ_SUCCESS)
        *sip_err_code = err_code? err_code:PJSIP_ERRNO_TO_SIP_STATUS(status);

    return status;
}

static void rejected_incoming_call_cb(pjsua_call_id call_id,
                                      pjsip_rx_data *rdata,
                                      pjsip_tx_data *tdata,
                                      int st_code,
                                      pj_str_t *st_text)
{
    pjsip_from_hdr *from_hdr = NULL;
    pjsip_to_hdr *to_hdr = NULL;
    pjsip_sip_uri *uri;
    pjsua_on_rejected_incoming_call_param param;

    if (!pjsua_var.ua_cfg.cb.on_rejected_incoming_call)
        return;

    pj_bzero(&param, sizeof(pjsua_on_rejected_incoming_call_param));
    param.call_id = call_id;
    param.st_code = st_code;
    if (rdata) {
        param.rdata = rdata;
        to_hdr = rdata->msg_info.to;
        from_hdr = rdata->msg_info.from;
    } else if (tdata) {
        pjsip_msg *msg = tdata->msg;
        to_hdr = PJSIP_MSG_TO_HDR(msg);
        from_hdr = PJSIP_MSG_FROM_HDR(msg);
    }

    if (to_hdr) {
        param.local_info.ptr = param.buf_.local_info;
        uri = (pjsip_sip_uri*)pjsip_uri_get_uri(to_hdr->uri);
        param.local_info.slen = pjsip_uri_print(PJSIP_URI_IN_FROMTO_HDR,
                                                uri,
                                                param.buf_.local_info,
                                                sizeof(param.buf_.local_info));
        if (param.local_info.slen < 0)
            param.local_info.slen = 0;
    }
    if (from_hdr) {
        param.remote_info.ptr = param.buf_.remote_info;
        uri = (pjsip_sip_uri*)pjsip_uri_get_uri(from_hdr->uri);
        param.remote_info.slen = pjsip_uri_print(PJSIP_URI_IN_FROMTO_HDR,
                                               uri,
                                               param.buf_.remote_info,
                                               sizeof(param.buf_.remote_info));
        if (param.remote_info.slen < 0)
            param.remote_info.slen = 0;
    }

    if (st_text && st_text->slen) {
        pj_strassign(&param.st_text, st_text);
    } else {
        param.st_text = *pjsip_get_status_text(st_code);
    }

    pjsua_var.ua_cfg.cb.on_rejected_incoming_call(&param);
}

/* Incoming call callback when media transport creation is completed. */
static pj_status_t
on_incoming_call_med_tp_complete2(pjsua_call_id call_id,
                                  const pjsua_med_tp_state_info *info,
                                  pjsip_rx_data *rdata,
                                  int *sip_err_code,
                                  pjsip_tx_data **tdata)
{
    pjsua_call *call = &pjsua_var.calls[call_id];
    pjsip_dialog *dlg = call->async_call.dlg;    
    pjsip_dialog *replaced_dlg;
    pj_status_t status = (info? info->status: PJ_SUCCESS);
    int err_code = (info? info->sip_err_code: 0);
    pjsip_tx_data *response = NULL;

    PJSUA_LOCK();

    /* Take over the reference to the dialog of a pending call replace */
    replaced_dlg = call->async_call.replaced_dlg;
    call->async_call.replaced_dlg = NULL;

    /* Increment the dialog's lock to prevent it to be destroyed prematurely,
     * such as in case of transport error.
     */
    pjsip_dlg_inc_lock(dlg);

    /* Decrement dialog session. */
    pjsip_dlg_dec_session(dlg, &pjsua_var.mod);    

    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error initializing media channel", status);
        goto on_return;
    }

    /* pjsua_media_channel_deinit() has been called. */
    if (call->async_call.med_ch_deinit) {
        pjsua_media_channel_deinit(call->index);
        call->med_ch_cb = NULL;
        if (replaced_dlg)
            pj_grp_lock_dec_ref(pjsip_dlg_get_lock(replaced_dlg));
        pjsip_dlg_dec_lock(dlg);
        PJSUA_UNLOCK();
        return PJ_SUCCESS;
    }

    status = verify_request(call, rdata, PJ_FALSE, &err_code, &response);

on_return:
    if (status != PJ_SUCCESS) {
        if (err_code == 0)
            err_code = PJSIP_ERRNO_TO_SIP_STATUS(status);

        if (sip_err_code)
            *sip_err_code = err_code;

        /* If the callback is called from pjsua_call_on_incoming(), the
         * invite's state is PJSIP_INV_STATE_NULL, so the invite session
         * will be terminated later, otherwise we end the session here.
         */
        if (call->inv->state > PJSIP_INV_STATE_NULL) {            
            pj_status_t status_ = PJ_SUCCESS;
            pj_str_t reason = pj_str("");

            if (response == NULL) {
                reason = pj_str("Failed creating media transport");
                status_ = pjsip_inv_end_session(call->inv, err_code, &reason,
                                                &response);
            }

            if (status_ == PJ_SUCCESS && response)
                status_ = pjsip_inv_send_msg(call->inv, response);

            if ((err_code / 100 != 1) && (err_code / 100 != 2)) {
                rejected_incoming_call_cb(call->index, rdata, response, 
                                          err_code, &reason);
            }
        }
        pjsua_media_channel_deinit(call->index);
    }

    /* Set the callback to NULL to indicate that the async operation
     * has completed.
     */
    call->med_ch_cb = NULL;

    /* Finish any pending process */
    if (status == PJ_SUCCESS) {
        if (replaced_dlg) {
            /* Process pending call replace */
            process_incoming_call_replace(call, replaced_dlg);
        } else {
            /* Process pending call answers */
            process_pending_call_answer(call);
        }
    }

    if (replaced_dlg)
        pj_grp_lock_dec_ref(pjsip_dlg_get_lock(replaced_dlg));

    pjsip_dlg_dec_lock(dlg);

    if (tdata)
        *tdata = response;
    
    PJSUA_UNLOCK();
    return status;
}

static pj_status_t
on_incoming_call_med_tp_complete(pjsua_call_id call_id,
                                 const pjsua_med_tp_state_info *info)
{
    return on_incoming_call_med_tp_complete2(call_id, info, NULL, NULL, NULL);
}

/**
 * Handle incoming INVITE request.
 * Called by pjsua_core.c
 */
pj_bool_t pjsua_call_on_incoming(pjsip_rx_data *rdata)
{
    pj_str_t contact;
    pjsip_dialog *dlg = pjsip_rdata_get_dlg(rdata);
    pjsip_dialog *replaced_dlg = NULL;
    pjsip_transaction *tsx = pjsip_rdata_get_tsx(rdata);
    pjsip_msg *msg = rdata->msg_info.msg;
    pjsip_tx_data *response = NULL;
    static const pj_str_t STR_REPLACES = { "Replaces", 8 };
    pjsip_tx_data *rep_response = NULL;
    pj_status_t rep_status;
    unsigned options = 0;
    pjsip_inv_session *inv = NULL;
    int acc_id;
    pjsua_call *call = NULL;
    int call_id = PJSUA_INVALID_ID;
    int sip_err_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
    pjmedia_sdp_session *offer=NULL;
    pj_bool_t should_dec_dlg = PJ_FALSE;
    pjsip_tpselector tp_sel;
    pj_str_t st_reason = pj_str("");
    int ret_st_code = 0;
    pj_status_t status;
#if PJSUA_HAS_SIPREC
    pjsip_siprec_verify_setting siprec_setting;
    pj_str_t temp_siprec_metadata = {NULL, 0};
#endif

    /* Don't want to handle anything but INVITE */
    if (msg->line.req.method.id != PJSIP_INVITE_METHOD)
        return PJ_FALSE;

    /* Don't want to handle anything that's already associated with
     * existing dialog or transaction.
     */
    if (dlg || tsx)
        return PJ_FALSE;

    /* Don't want to accept the call if shutdown is in progress */
    if (pjsua_var.thread_quit_flag) {
        pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata,
                                      PJSIP_SC_TEMPORARILY_UNAVAILABLE, NULL,
                                      NULL, NULL);
        return PJ_TRUE;
    }

    PJ_LOG(4,(THIS_FILE, "Incoming %s", rdata->msg_info.info));
    pj_log_push_indent();

    /* Check INVITE request for Replaces header. If Replaces header is
     * present, the function will make sure that we can handle the request.
     * It locks the replaced dialog, so call it before taking the PJSUA
     * lock: the lock order is dialog, then PJSUA lock.
     *
     * The PJSUA lock is still held here if an outer frame of this thread
     * handles events with it, e.g. the STUN wait of an incoming call on the
     * only worker, or the sync ICE wait of a re-INVITE. The replaced dialog
     * mustn't be waited for then, as its holder may wait for the PJSUA lock:
     * answer 500 with Retry-After, as for an INVITE that can't be handled
     * yet (RFC 3261 Section 14.2).
     */
    if (PJSUA_LOCK_IS_LOCKED() &&
        pjsip_msg_find_hdr_by_name(msg, &STR_REPLACES, NULL))
    {
        PJ_LOG(3,(THIS_FILE, "INVITE with Replaces received while this "
                             "thread holds the PJSUA lock, asking to retry "
                             "later"));
        rep_status = pjsip_endpt_create_response(pjsua_var.endpt, rdata,
                                            PJSIP_SC_INTERNAL_SERVER_ERROR,
                                            NULL, &rep_response);
        if (rep_status == PJ_SUCCESS) {
            pjsip_retry_after_hdr *ra_hdr;

            ra_hdr = pjsip_retry_after_hdr_create(rep_response->pool,
                                                  1 + pj_rand() % 10);
            pjsip_msg_add_hdr(rep_response->msg, (pjsip_hdr*)ra_hdr);
            rep_status = PJSIP_ERRNO_FROM_SIP_STATUS(
                                            PJSIP_SC_INTERNAL_SERVER_ERROR);
        }
    } else {
        rep_status = pjsip_replaces_verify_request(rdata, &replaced_dlg,
                                                   PJ_TRUE, &rep_response);
        if (rep_status == PJ_SUCCESS && replaced_dlg) {
            /* Events may be handled before this request is done, e.g.
             * while the media waits for the STUN server, so the replaced
             * call may end and its dialog be destroyed: keep the dialog's
             * memory until the replacement is processed. The reference is
             * released at on_return, or by the call that takes it over in
             * async_call.replaced_dlg.
             */
            pj_grp_lock_add_ref(pjsip_dlg_get_lock(replaced_dlg));
            pjsip_dlg_dec_lock(replaced_dlg);
        }
    }

    PJSUA_LOCK();

    /* Find free call slot. */
    call_id = alloc_call_id();

    if (call_id == PJSUA_INVALID_ID) {
        if (rep_response)
            pjsip_tx_data_dec_ref(rep_response);
        ret_st_code = PJSIP_SC_BUSY_HERE;
        pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata, ret_st_code, 
                                      NULL, NULL, NULL);
        PJ_LOG(2,(THIS_FILE,
                  "Unable to accept incoming call (too many calls)"));
        goto on_return;
    }

    /* Clear call descriptor */
    reset_call(call_id);

    call = &pjsua_var.calls[call_id];

    /* Generate per-session RTCP CNAME, according to RFC 7022. */
    pj_create_random_string(call->cname_buf, call->cname.slen);

    /* Mark call start time. */
    pj_gettimeofday(&call->start_time);

    status = rep_status;
    response = rep_response;
    if (status != PJ_SUCCESS) {
        /*
         * Something wrong with the Replaces header.
         */
        if (response) {
            pjsip_response_addr res_addr;
            ret_st_code = response->msg->line.status.code;

            pjsip_get_response_addr(response->pool, rdata, &res_addr);
            status = pjsip_endpt_send_response(pjsua_var.endpt, &res_addr, 
                                               response, NULL, NULL);
            if (status != PJ_SUCCESS) pjsip_tx_data_dec_ref(response);
        } else {
            ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            /* Respond with 500 (Internal Server Error) */
            pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata, ret_st_code, 
                                          NULL, NULL, NULL);
        }

        goto on_return;
    }

    if (replaced_dlg) {
        const pjsip_inv_session *replaced_inv =
                        pjsip_dlg_get_inv_session(replaced_dlg);
        const pjsua_call *replaced_call = (const pjsua_call*)
                        replaced_dlg->mod_data[pjsua_var.mod.id];

        /* Decline Replaces for a call that is being hung up, as for a
         * terminated dialog (RFC 3891 Section 3). The call may also have
         * ended since the check above, and its slot hold another call.
         */
        if (!replaced_inv || !replaced_call ||
            replaced_call->inv != replaced_inv ||
            replaced_inv->state >= PJSIP_INV_STATE_DISCONNECTED ||
            replaced_call->hanging_up)
        {
            int st_code = PJSIP_SC_DECLINE;
            pj_str_t st_text = *pjsip_get_status_text(st_code);

            PJ_LOG(3,(THIS_FILE, "Declining Replaces, the replaced call has "
                                 "ended or is being hung up"));
            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata,
                                st_code, &st_text, NULL, NULL, NULL);
            ret_st_code = st_code;
            goto on_return;
        }

        /* Reject Replaces for app-managed calls, as no app SDP is
         * available.
         */
        if ((replaced_call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) ||
            acc_media_app_managed_default(replaced_call->acc_id))
        {
            int st_code = PJSIP_SC_NOT_ACCEPTABLE_HERE;
            pj_str_t st_text = *pjsip_get_status_text(st_code);

            PJ_LOG(3,(THIS_FILE, "Rejecting Replaces for app-managed "
                                 "call %d", replaced_call->index));
            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata,
                                st_code, &st_text, NULL, NULL, NULL);
            ret_st_code = st_code;
            goto on_return;
        }
    }

    /* If this INVITE request contains Replaces header, notify application
     * about the request so that application can do subsequent checking
     * if it wants to.
     */
    if (replaced_dlg != NULL &&
        (pjsua_var.ua_cfg.cb.on_call_replace_request ||
         pjsua_var.ua_cfg.cb.on_call_replace_request2))
    {
        pjsua_call *replaced_call;
        int st_code = 200;
        pj_str_t st_text = { "OK", 2 };

        /* Get the replaced call instance */
        replaced_call = (pjsua_call*) replaced_dlg->mod_data[pjsua_var.mod.id];

        call->replacing = PJ_TRUE;

        /* Copy call setting from the replaced call */
        call->opt = replaced_call->opt;
        pjsua_call_cleanup_flag(&call->opt);

        /* Notify application */
        if (!replaced_call->hanging_up &&
            pjsua_var.ua_cfg.cb.on_call_replace_request)
        {
            pjsua_var.ua_cfg.cb.on_call_replace_request(replaced_call->index,
                                                        rdata,
                                                        &st_code, &st_text);
        }

        if (!replaced_call->hanging_up &&
            pjsua_var.ua_cfg.cb.on_call_replace_request2)
        {
            /* Reserve the slot, the callback may release the PJSUA lock */
            pjsua_call_med_init_begin(call);
            pjsua_var.ua_cfg.cb.on_call_replace_request2(replaced_call->index,
                                                         rdata,
                                                         &st_code, &st_text,
                                                         &call->opt);
            pjsua_call_med_init_end(call);
            clear_custom_call_id(call);
        }

        /* Must specify final response */
        PJ_ASSERT_ON_FAIL(st_code >= 200, st_code = 200);

        if (st_code < 300 &&
            (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
        {
            PJ_LOG(3,(THIS_FILE, "Rejecting Replaces with application-managed "
                                 "callback settings"));
            st_code = PJSIP_SC_NOT_ACCEPTABLE_HERE;
            st_text = *pjsip_get_status_text(st_code);
        }

        /* Check if application rejects this request. */
        if (st_code >= 300) {

            if (st_text.slen == 2)
                st_text = *pjsip_get_status_text(st_code);

            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata,
                                st_code, &st_text, NULL, NULL, NULL);
            ret_st_code = st_code;
            goto on_return;
        }

        /* Set the user_data of the new call to the existing/parent call,
         * it is needed by PJSUA2 to update its states. While PJSUA app can
         * always override it anytime.
         */
        if (!inherit_user_data(call, replaced_call)) {
            st_code = PJSIP_SC_DECLINE;
            st_text = *pjsip_get_status_text(st_code);
            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata,
                                st_code, &st_text, NULL, NULL, NULL);
            ret_st_code = st_code;
            goto on_return;
        }
    }

    if (!replaced_dlg) {
        /* Clone rdata — needed for on_incoming_call callback.
         * Without it, incoming_data stays NULL and on_incoming_call
         * is silently skipped, so reject the call on failure.
         */
        status = pjsip_rx_data_clone(rdata, 0, &call->incoming_data);
        if (status != PJ_SUCCESS) {
            PJ_PERROR(1, (THIS_FILE, status,
                          "Failed to clone rdata for incoming call"));
            ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata,
                                          ret_st_code, NULL, NULL, NULL);
            goto on_return;
        }
    }

    /*
     * Get which account is most likely to be associated with this incoming
     * call. We need the account to find which contact URI to put for
     * the call.
     */
    if (replaced_dlg) {
        /* For call replace, use the same account as the replaced call */
        pjsua_call *replaced_call;
        replaced_call = (pjsua_call*)replaced_dlg->mod_data[pjsua_var.mod.id];
        acc_id = call->acc_id = replaced_call->acc_id;
    } else {
        acc_id = call->acc_id = pjsua_acc_find_for_incoming(rdata);
        if (acc_id == PJSUA_INVALID_ID) {
            ret_st_code = PJSIP_SC_TEMPORARILY_UNAVAILABLE;
            pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata, ret_st_code,
                                          NULL, NULL, NULL);

            PJ_LOG(2,(THIS_FILE,
                      "Unable to accept incoming call (no available account)"));

            goto on_return;
        }
    }
    call->call_hold_type = pjsua_var.acc[acc_id].cfg.call_hold_type;

    /* Apply the account default before creating the invite session. */
    apply_acc_media_app_managed_default(call);

    /* Get call's secure level */
    if (PJSIP_URI_SCHEME_IS_SIPS(rdata->msg_info.msg->line.req.uri))
        call->secure_level = 2;
    else if (PJSIP_TRANSPORT_IS_SECURE(rdata->tp_info.transport))
        call->secure_level = 1;
    else
        call->secure_level = 0;

    /* Parse SDP from incoming request */
    if (rdata->msg_info.msg->body) {
        pjsip_rdata_sdp_info *sdp_info;

        sdp_info = pjsip_rdata_get_sdp_info(rdata);
        offer = sdp_info->sdp;

        status = sdp_info->sdp_err;
        if (status==PJ_SUCCESS && sdp_info->sdp==NULL && 
            !PJSIP_INV_ACCEPT_UNKNOWN_BODY)
        {
            if (sdp_info->body.ptr == NULL) {
                status = PJSIP_ERRNO_FROM_SIP_STATUS(
                                               PJSIP_SC_UNSUPPORTED_MEDIA_TYPE);
            } else {
                status = PJSIP_ERRNO_FROM_SIP_STATUS(PJSIP_SC_NOT_ACCEPTABLE);
            }
        }

        if (status != PJ_SUCCESS) {
            pjsip_hdr hdr_list;

            /* Check if body really contains SDP. */
            if (sdp_info->body.ptr == NULL) {
                /* Couldn't find "application/sdp" */
                pjsip_accept_hdr *acc;          

                pjsua_perror(THIS_FILE, "Unknown Content-Type in incoming "\
                             "INVITE", status);

                /* Add Accept header to response */
                acc = pjsip_accept_hdr_create(rdata->tp_info.pool);
                PJ_ASSERT_RETURN(acc, PJ_ENOMEM);
                acc->values[acc->count++] = pj_str("application/sdp");
                pj_list_init(&hdr_list);
                pj_list_push_back(&hdr_list, acc);
                ret_st_code = PJSIP_SC_UNSUPPORTED_MEDIA_TYPE;

                pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata, ret_st_code, 
                                    NULL, &hdr_list, NULL, NULL);
            } else {
                pjsip_warning_hdr *w;
                st_reason = pj_str("Bad SDP");

                pjsua_perror(THIS_FILE, "Bad SDP in incoming INVITE",
                             status);

                w = pjsip_warning_hdr_create_from_status(rdata->tp_info.pool,
                                              pjsip_endpt_name(pjsua_var.endpt),
                                              status);
                pj_list_init(&hdr_list);
                pj_list_push_back(&hdr_list, w);
                ret_st_code = PJSIP_SC_BAD_REQUEST;

                pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata, ret_st_code,
                                    &st_reason, &hdr_list, NULL, NULL);
            }
            goto on_return;
        }

        /* Do quick checks on SDP before passing it to transports. More elabore
         * checks will be done in pjsip_inv_verify_request2() below.
         */
        if (offer && offer->media_count == 0 &&
            !pjsua_call_media_is_app_managed(call))
        {
            st_reason = pj_str("Missing media in SDP");
            ret_st_code = PJSIP_SC_BAD_REQUEST;

            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata, ret_st_code, 
                                &st_reason, NULL, NULL, NULL);
            goto on_return;
        }

    } else {
        offer = NULL;
    }

    /* Verify that we can handle the request. */
    options |= PJSIP_INV_SUPPORT_100REL;
    options |= PJSIP_INV_SUPPORT_TIMER;

#if PJSUA_HAS_SIPREC

    if(pjsua_var.acc[acc_id].cfg.use_siprec != PJSUA_SIP_SIPREC_INACTIVE){
        options |= PJSIP_INV_SUPPORT_SIPREC;
        if(pjsua_var.acc[acc_id].cfg.use_siprec == PJSUA_SIP_SIPREC_MANDATORY){
            options |= PJSIP_INV_REQUIRE_SIPREC;
        }
    }

    /* Check if the INVITE request is a siprec
     * this function add PJSIP_INV_REQUIRE_SIPREC to options
     * and returns the value PJ_SUCCESS
     */
    pjsip_siprec_verify_setting_default(&siprec_setting);
    siprec_setting.require_label = pjsua_var.acc[acc_id].cfg.siprec_require_label;
    siprec_setting.require_metadata = pjsua_var.acc[acc_id].cfg.siprec_require_metadata;

    status = pjsip_siprec_verify_request(rdata, &temp_siprec_metadata, offer,
                                &options, NULL, pjsua_var.endpt, &response,
                                &siprec_setting);

    if(status != PJ_SUCCESS){
        /*
         * No we can't handle the incoming INVITE request.
         */
        if (response) {
            pjsip_response_addr res_addr;
            ret_st_code = response->msg->line.status.code;

            pjsip_get_response_addr(response->pool, rdata, &res_addr);
            status = pjsip_endpt_send_response(pjsua_var.endpt, &res_addr, 
                                               response, NULL, NULL);
            if (status != PJ_SUCCESS) pjsip_tx_data_dec_ref(response);

        } else {
            /* Respond with 500 (Internal Server Error) */
            ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata, ret_st_code, 
                                NULL, NULL, NULL, NULL);
        }

        goto on_return;
    }

    /*
     * Note: temp_siprec_metadata from pjsip_siprec_verify_request points
     * to data in rdata message body, which is temporary. We'll copy to the
     * invite session's permanent pool after call->inv is assigned.
     */

#endif

    if (pjsua_var.acc[acc_id].cfg.require_100rel == PJSUA_100REL_MANDATORY)
        options |= PJSIP_INV_REQUIRE_100REL;
    if (pjsua_var.acc[acc_id].cfg.ice_cfg.enable_ice) {
        options |= PJSIP_INV_SUPPORT_ICE;
        if (pjsua_var.acc[acc_id].cfg.ice_cfg.ice_opt.trickle !=
            PJ_ICE_SESS_TRICKLE_DISABLED)
        {
            options |= PJSIP_INV_SUPPORT_TRICKLE_ICE;
        }
    }
    if (pjsua_var.acc[acc_id].cfg.use_timer == PJSUA_SIP_TIMER_REQUIRED)
        options |= PJSIP_INV_REQUIRE_TIMER;
    else if (pjsua_var.acc[acc_id].cfg.use_timer == PJSUA_SIP_TIMER_ALWAYS)
        options |= PJSIP_INV_ALWAYS_USE_TIMER;

    status = pjsip_inv_verify_request2(rdata, &options, offer, NULL, NULL,
                                       pjsua_var.endpt, &response);
    if (status != PJ_SUCCESS) {

        /*
         * No we can't handle the incoming INVITE request.
         */
        if (response) {
            pjsip_response_addr res_addr;
            ret_st_code = response->msg->line.status.code;

            pjsip_get_response_addr(response->pool, rdata, &res_addr);
            status = pjsip_endpt_send_response(pjsua_var.endpt, &res_addr, 
                                               response, NULL, NULL);
            if (status != PJ_SUCCESS) pjsip_tx_data_dec_ref(response);

        } else {
            /* Respond with 500 (Internal Server Error) */
            ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata, ret_st_code, 
                                NULL, NULL, NULL, NULL);
        }

        goto on_return;
    }

    /* Get suitable Contact header */
    if (pjsua_var.acc[acc_id].contact.slen) {
        contact = pjsua_var.acc[acc_id].contact;
    } else {
        status = pjsua_acc_create_uas_contact(rdata->tp_info.pool, &contact,
                                              acc_id, rdata);
        if (status != PJ_SUCCESS) {
            ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            pjsua_perror(THIS_FILE, "Unable to generate Contact header",
                         status);
            pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata, ret_st_code, 
                                          NULL, NULL, NULL);
            goto on_return;
        }
    }

    /* Create dialog: */
    status = pjsip_dlg_create_uas_and_inc_lock( pjsip_ua_instance(), rdata,
                                                &contact, &dlg);
    if (status != PJ_SUCCESS) {
        ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
        pjsip_endpt_respond_stateless(pjsua_var.endpt, rdata, ret_st_code, 
                                      NULL, NULL, NULL);
        goto on_return;
    }

    if (pjsua_var.acc[acc_id].cfg.allow_via_rewrite &&
        pjsua_var.acc[acc_id].via_addr.host.slen > 0)
    {
        pjsip_dlg_set_via_sent_by(dlg, &pjsua_var.acc[acc_id].via_addr,
                                  pjsua_var.acc[acc_id].via_tp);
    } else if (!pjsua_sip_acc_is_using_stun(acc_id) &&
               !pjsua_sip_acc_is_using_upnp(acc_id))
    {
        /* Choose local interface to use in Via if acc is not using STUN nor
         * UPnP. See https://github.com/pjsip/pjproject/issues/1804
         * The address is selected toward the dialog's actual next hop (route
         * set from Record-Route, else the remote target); reliable transports
         * are skipped and resolved at send time.
         */
        pjsip_host_port via_addr;
        const void *via_tp;

        if (pjsua_acc_get_uas_addr(acc_id, dlg->pool, dlg, &via_addr,
                                   NULL, NULL, &via_tp) == PJ_SUCCESS)
        {
            pjsip_dlg_set_via_sent_by(dlg, &via_addr,
                                      (pjsip_transport*)via_tp);
        }
    }

    /* Set credentials */
    if (pjsua_var.acc[acc_id].cred_cnt) {
        pjsip_auth_clt_set_credentials(&dlg->auth_sess,
                                       pjsua_var.acc[acc_id].cred_cnt,
                                       pjsua_var.acc[acc_id].cred);
    }

    /* Set shared or non-shared async auth for incoming call dialog */
    if (pjsua_var.acc[acc_id].cfg.use_shared_auth) {
        pjsip_dlg_set_auth_sess(dlg,
                                &pjsua_var.acc[acc_id].shared_auth_sess);
    } else if (pjsua_var.ua_cfg.cb.on_auth_challenge) {
        pjsip_auth_clt_async_setting async_opt;
        pj_bzero(&async_opt, sizeof(async_opt));
        async_opt.cb = &pjsua_auth_on_challenge;
        async_opt.user_data = (void*)(pj_ssize_t)acc_id;
        pjsip_auth_clt_async_configure(&dlg->auth_sess, &async_opt);
    }

    /* Set preference */
    pjsip_auth_clt_set_prefs(&dlg->auth_sess,
                             &pjsua_var.acc[acc_id].cfg.auth_pref);

    /* Disable Session Timers if not prefered and the incoming INVITE request
     * did not require it.
     */
    if (pjsua_var.acc[acc_id].cfg.use_timer == PJSUA_SIP_TIMER_INACTIVE &&
        (options & PJSIP_INV_REQUIRE_TIMER) == 0)
    {
        options &= ~(PJSIP_INV_SUPPORT_TIMER);
    }

    /* If 100rel is optional and UAC supports it, use it. */
    if ((options & PJSIP_INV_REQUIRE_100REL)==0 &&
        pjsua_var.acc[acc_id].cfg.require_100rel == PJSUA_100REL_OPTIONAL)
    {
        const pj_str_t token = { "100rel", 6};
        pjsip_dialog_cap_status cap_status;

        cap_status = pjsip_dlg_remote_has_cap(dlg, PJSIP_H_SUPPORTED, NULL,
                                              &token);
        if (cap_status == PJSIP_DIALOG_CAP_SUPPORTED)
            options |= PJSIP_INV_REQUIRE_100REL;
    }
    if (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED)
        options |= PJSIP_INV_SDP_PASSTHROUGH;

    /* Create invite session: */
    status = pjsip_inv_create_uas( dlg, rdata, NULL, options, &inv);
    if (status != PJ_SUCCESS) {
        pjsip_hdr hdr_list;
        pjsip_warning_hdr *w;

        w = pjsip_warning_hdr_create_from_status(dlg->pool,
                                                 pjsip_endpt_name(pjsua_var.endpt),
                                                 status);
        pj_list_init(&hdr_list);
        pj_list_push_back(&hdr_list, w);
        ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
        pjsip_dlg_respond(dlg, rdata, ret_st_code, NULL, &hdr_list, NULL);

        /* Can't terminate dialog because transaction is in progress.
        pjsip_dlg_terminate(dlg);
         */
        goto on_return;
    }

    /* Set dialog's transport based on acc's config. */
    pjsua_init_tpselector(acc_id, &tp_sel);
    pjsip_dlg_set_transport(dlg, &tp_sel);

    /* Create and attach pjsua_var data to the dialog */
    call->inv = inv;

#if PJSUA_HAS_SIPREC
    /*
     * Copy metadata to invite session's permanent pool.
     * The metadata from pjsip_siprec_verify_request points to data in
     * rdata message body, which is temporary. Now that call->inv is assigned,
     * we copy to the permanent pool for the call lifetime.
     */
    if (temp_siprec_metadata.slen > 0) {
        call->siprec_metadata.ptr = (char*)pj_pool_alloc(call->inv->pool,
                                                         temp_siprec_metadata.slen);
        pj_memcpy(call->siprec_metadata.ptr, temp_siprec_metadata.ptr,
                 temp_siprec_metadata.slen);
        call->siprec_metadata.slen = temp_siprec_metadata.slen;
        call->siprec_metadata_cap = temp_siprec_metadata.slen;
    }
#endif

    /* Store variables required for the callback after the async
     * media transport creation is completed.
     */
    call->async_call.dlg = dlg;
    pj_list_init(&call->async_call.call_var.inc_call.answers);

    pjsip_dlg_inc_session(dlg, &pjsua_var.mod);
    should_dec_dlg = PJ_TRUE;

    /* Init media channel, only when there is offer or call replace request.
     * For incoming call without SDP offer, media channel init will be done
     * in pjsua_call_answer(), see ticket #1526.
     */
    if (offer || replaced_dlg) {

        /* This is only for initial verification, it will check the SDP for
         * codec support and the capability to handle the required
         * SIP extensions.
         */
        status = verify_request(call, rdata, PJ_TRUE, &sip_err_code, 
                                &response);

        if (status != PJ_SUCCESS) {
            pjsip_dlg_inc_lock(dlg);

            if (response) {
                ret_st_code = response->msg->line.status.code;

                pjsip_dlg_send_response(dlg, call->inv->invite_tsx, response);
            } else {
                ret_st_code = sip_err_code;

                pjsip_dlg_respond(dlg, rdata, sip_err_code, NULL, NULL, NULL);
            }
                
            if (call->inv->dlg) {
                pjsip_inv_terminate(call->inv, sip_err_code, PJ_FALSE);
            }
            pjsip_dlg_dec_lock(dlg);

            call->inv = NULL;
            call->async_call.dlg = NULL;
            goto on_return;
        }
        status = pjsua_media_channel_init(call->index, PJSIP_ROLE_UAS,
                                          call->secure_level,
                                          rdata->tp_info.pool,
                                          offer,
                                          &sip_err_code, PJ_TRUE,
                                          &on_incoming_call_med_tp_complete);
        if (status == PJ_EPENDING) {
            /* on_incoming_call_med_tp_complete() will call
             * pjsip_dlg_dec_session().
             */
            should_dec_dlg = PJ_FALSE;
        } else  if (status == PJ_SUCCESS) {
            /* on_incoming_call_med_tp_complete2() will call
             * pjsip_dlg_dec_session().
             */
            should_dec_dlg = PJ_FALSE;

            status = on_incoming_call_med_tp_complete2(call_id, NULL, 
                                                       rdata, &sip_err_code, 
                                                       &response);
            if (status != PJ_SUCCESS) {         
                /* Since the call invite's state is still PJSIP_INV_STATE_NULL,
                 * the invite session was not ended in
                 * on_incoming_call_med_tp_complete(), so we need to send
                 * a response message and terminate the invite here.
                 */
                pjsip_dlg_inc_lock(dlg);

                if (response) {
                    ret_st_code = response->msg->line.status.code;

                    pjsip_dlg_send_response(dlg, call->inv->invite_tsx, 
                                            response);

                } else {
                    ret_st_code = sip_err_code;

                    pjsip_dlg_respond(dlg, rdata, sip_err_code, NULL, NULL, 
                                      NULL);
                }               

                if (call->inv && call->inv->dlg) {
                    pjsip_inv_terminate(call->inv, sip_err_code, PJ_FALSE);
                }
                pjsip_dlg_dec_lock(dlg);

                call->inv = NULL;
                call->async_call.dlg = NULL;
                goto on_return;
            }
        } else if (status != PJ_EPENDING) {
            pjsua_perror(THIS_FILE, "Error initializing media channel", status);
            
            pjsip_dlg_inc_lock(dlg);
            ret_st_code = sip_err_code;
            pjsip_dlg_respond(dlg, rdata, sip_err_code, NULL, NULL, NULL);
            if (call->inv->dlg) {
                pjsip_inv_terminate(call->inv, sip_err_code, PJ_FALSE);
            }
            pjsip_dlg_dec_lock(dlg);

            call->inv = NULL;
            call->async_call.dlg = NULL;
            goto on_return;
        }
    }

    /* Create answer */
/*
    status = pjsua_media_channel_create_sdp(call->index, rdata->tp_info.pool,
                                            offer, &answer, &sip_err_code);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error creating SDP answer", status);
        pjsip_endpt_respond(pjsua_var.endpt, NULL, rdata,
                            sip_err_code, NULL, NULL, NULL, NULL);
        goto on_return;
    }
*/

    /* Init Session Timers */
    status = pjsip_timer_init_session(inv,
                                    &pjsua_var.acc[acc_id].cfg.timer_setting);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Session Timer init failed", status);
        ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
        pjsip_dlg_respond(dlg, rdata, ret_st_code, NULL, NULL, NULL);
        pjsip_inv_terminate(inv, ret_st_code, PJ_FALSE);

        pjsua_media_channel_deinit(call->index);
        call->inv = NULL;
        call->async_call.dlg = NULL;

        goto on_return;
    }

    /* Update NAT type of remote endpoint, only when there is SDP in
     * incoming INVITE!
     */
    if (pjsua_var.ua_cfg.nat_type_in_sdp && inv->neg &&
        pjmedia_sdp_neg_get_state(inv->neg) > PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        const pjmedia_sdp_session *remote_sdp;

        if (pjmedia_sdp_neg_get_neg_remote(inv->neg, &remote_sdp)==PJ_SUCCESS)
            update_remote_nat_type(call, remote_sdp);
    }

    /* Must answer with some response to initial INVITE. We'll do this before
     * attaching the call to the invite session/dialog, so that the application
     * will not get notification about this event (on another scenario, it is
     * also possible that inv_send_msg() fails and causes the invite session to
     * be disconnected. If we have the call attached at this time, this will
     * cause the disconnection callback to be called before on_incoming_call()
     * callback is called, which is not right).
     */
    status = pjsip_inv_initial_answer(inv, rdata,
                                      100, NULL, NULL, &response);
    if (status != PJ_SUCCESS) {
        if (response == NULL) {
            pjsua_perror(THIS_FILE, "Unable to send answer to incoming INVITE",
                         status);
            ret_st_code = PJSIP_SC_INTERNAL_SERVER_ERROR;
            pjsip_dlg_respond(dlg, rdata, ret_st_code, NULL, NULL, NULL);
            pjsip_inv_terminate(inv, ret_st_code, PJ_FALSE);
        } else {
            ret_st_code = response->msg->line.status.code;

            pjsip_inv_send_msg(inv, response);
            pjsip_inv_terminate(inv, ret_st_code, PJ_FALSE);
        }
        pjsua_media_channel_deinit(call->index);
        call->inv = NULL;
        call->async_call.dlg = NULL;
        goto on_return;

    } else {
#if !PJSUA_DISABLE_AUTO_SEND_100
        status = pjsip_inv_send_msg(inv, response);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to send 100 response", status);
            pjsua_media_channel_deinit(call->index);
            call->inv = NULL;
            call->async_call.dlg = NULL;
            goto on_return;
        }
#endif
    }

    /* Only do this after sending 100/Trying (really! see the long comment
     * above)
     */
    if (dlg->mod_data[pjsua_var.mod.id] == NULL) {
        /* In PJSUA2, on_incoming_call() may be called from 
         * on_create_media_transport() hence this might already set
         * to allow notification about fail events via on_call_state() and
         * on_call_tsx_state().
         */
        dlg->mod_data[pjsua_var.mod.id] = call;
        inv->mod_data[pjsua_var.mod.id] = call;
        ++pjsua_var.call_cnt;
    }

    /* Check if this request should replace existing call */
    if (replaced_dlg) {
        /* Process call replace. If the media channel init has been completed,
         * just process now, otherwise, just queue the replaced dialog so
         * it will be processed once the media channel async init is finished
         * successfully.
         */
        if (call->med_ch_cb == NULL) {
            process_incoming_call_replace(call, replaced_dlg);
        } else {
            /* The call takes over the dialog reference */
            call->async_call.replaced_dlg = replaced_dlg;
            replaced_dlg = NULL;
        }
    } else {
        /* Notify application if on_incoming_call() is overriden,
         * otherwise hangup the call with 480
         */
        if (pjsua_var.ua_cfg.cb.on_incoming_call) {
            /* For PJSUA2, avoid invoking this callback again when it has been
             * invoked from on_create_media_transport().
             */
            if (call->incoming_data) {
                pjsua_var.ua_cfg.cb.on_incoming_call(acc_id, call_id, rdata);
            }

            /* Notes:
             * - the call might be reset when it's rejected or hangup
             * by application from the callback.
             * - onIncomingCall() may be simulated by onCreateMediaTransport()
             * when media init is done synchrounously (see #1916). And if app
             * happens to answer/hangup the call from the callback, the 
             * answer/hangup should have been delayed (see #1923), 
             * so let's process the answer/hangup now.
             */

            if (call->async_call.call_var.inc_call.hangup) {
                process_pending_call_hangup(call);
            } else if (call->med_ch_cb == NULL && call->inv) {
                process_pending_call_answer(call);
            }
        } else {
            pjsua_call_hangup(call_id, PJSIP_SC_TEMPORARILY_UNAVAILABLE,
                              NULL, NULL);
        }
    }

#if PJSUA_HAS_SIPREC
    /* Notify application about initial SIPREC metadata from INVITE.
     * This is done after on_incoming_call() and any deferred answer/
     * hangup have been processed, so the notification is skipped when
     * the call was hung up. The call may not be answered yet (deferred
     * answer or pending media channel init), which is intentional so
     * the initial metadata is always delivered exactly once. Unlike
     * mid-dialog updates, it does not wait for the request to be
     * accepted. This is the initial metadata, so old_metadata is NULL.
     */
    if (call && call->inv &&
        call->inv->state < PJSIP_INV_STATE_DISCONNECTED &&
        call->siprec_metadata.slen > 0 &&
        pjsua_var.ua_cfg.cb.on_call_siprec_metadata_update)
    {
        /* Prefer the cloned rdata. Calls that replace another call (via a
         * Replaces header) have no cloned rdata, so pass the original one;
         * like other pjsua callbacks, it stays valid during the callback.
         */
        pjsip_rx_data *siprec_rdata = call->incoming_data ?
                                      call->incoming_data : rdata;

        (*pjsua_var.ua_cfg.cb.on_call_siprec_metadata_update)(
            call->index, NULL, &call->siprec_metadata, siprec_rdata);
    }
#endif


    /* This INVITE request has been handled. */
on_return:
    if (dlg) {
        if (should_dec_dlg)
            pjsip_dlg_dec_session(dlg, &pjsua_var.mod);

        pjsip_dlg_dec_lock(dlg);
    }

    if (replaced_dlg)
        pj_grp_lock_dec_ref(pjsip_dlg_get_lock(replaced_dlg));

    if (call && call->incoming_data) {
        pjsip_rx_data_free_cloned(call->incoming_data);
        call->incoming_data = NULL;
    }

    if ((ret_st_code != 0) && (ret_st_code / 100 != 1) && 
        (ret_st_code / 100 != 2)) 
    {
        rejected_incoming_call_cb(call_id, rdata, NULL, ret_st_code, 
                                  &st_reason);
    }
    
    pj_log_pop_indent();
    PJSUA_UNLOCK();
    return PJ_TRUE;
}



/*
 * Check if the specified call has active INVITE session and the INVITE
 * session has not been disconnected.
 */
PJ_DEF(pj_bool_t) pjsua_call_is_active(pjsua_call_id call_id)
{
    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    return !pjsua_var.calls[call_id].hanging_up &&
           pjsua_var.calls[call_id].inv != NULL &&
           pjsua_var.calls[call_id].inv->state != PJSIP_INV_STATE_DISCONNECTED;
}


/* Try to pin the dialog. Owner validation is part of successful acquisition.
 * The owner mutex is a leaf and must be released before returning here.
 */
static pj_status_t try_acquire_call_lock(pjsua_call_id call_id,
                                         pj_bool_t no_inv_ok,
                                         const void *owner,
                                         pj_bool_t for_hangup,
                                         pjsua_call **p_call,
                                         pjsip_dialog **p_dlg,
                                         pj_bool_t *has_pjsua_lock)
{
    pjsua_call *call;
    pjsip_dialog *dlg;
    pj_status_t status = PJ_SUCCESS;

    if (has_pjsua_lock)
        *has_pjsua_lock = PJ_FALSE;
    if (PJSUA_TRY_LOCK() != PJ_SUCCESS)
        return PJ_ETIMEDOUT;
    if (has_pjsua_lock)
        *has_pjsua_lock = PJ_TRUE;

    call = &pjsua_var.calls[call_id];
    dlg = call->inv ? call->inv->dlg : call->async_call.dlg;
    if (!dlg) {
        PJSUA_UNLOCK();
        return PJSIP_ESESSIONTERMINATED;
    }
    if (pjsip_dlg_try_inc_lock(dlg) != PJ_SUCCESS) {
        PJSUA_UNLOCK();
        return PJ_ETIMEDOUT;
    }

    if (owner) {
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        status = check_call_owner(call, owner, for_hangup);
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
    }
    if (status == PJ_SUCCESS && !no_inv_ok && !call->inv)
        status = PJ_EINVALIDOP;

    if (status != PJ_SUCCESS) {
        pjsip_dlg_dec_lock(dlg);
        PJSUA_UNLOCK();
        return status;
    }
    PJSUA_UNLOCK();

    *p_call = call;
    *p_dlg = dlg;
    return PJ_SUCCESS;
}

/* Unless no_inv_ok, refuse a call that has no INVITE session yet. */
static pj_status_t acquire_call_lock(const char *title,
                                     pjsua_call_id call_id,
                                     pj_bool_t no_inv_ok,
                                     const void *owner,
                                     pjsua_call **p_call,
                                     pjsip_dialog **p_dlg)
{
    unsigned retry;
    pj_bool_t has_pjsua_lock = PJ_FALSE;
    pj_status_t status;
    pj_time_val time_start, timeout;

    pj_gettimeofday(&time_start);
    timeout.sec = 0;
    timeout.msec = PJSUA_ACQUIRE_CALL_TIMEOUT;
    pj_time_val_normalize(&timeout);

    for (retry = 0; ; ++retry) {
        if (retry % 10 == 9) {
            pj_time_val dtime;

            pj_gettimeofday(&dtime);
            PJ_TIME_VAL_SUB(dtime, time_start);
            if (!PJ_TIME_VAL_LT(dtime, timeout))
                break;
        }

        status = try_acquire_call_lock(call_id, no_inv_ok, owner, PJ_FALSE,
                                        p_call, p_dlg, &has_pjsua_lock);
        if (status != PJ_ETIMEDOUT) {
            if (status == PJSIP_ESESSIONTERMINATED)
                PJ_LOG(3,(THIS_FILE, "Call %d unavailable in %s",
                          call_id, title));
            else if (status == PJ_EINVALIDOP)
                PJ_LOG(3,(THIS_FILE, "Call %d has no INVITE session yet in %s",
                          call_id, title));
            return status;
        }
        pj_thread_sleep(retry/10);
    }

    if (has_pjsua_lock == PJ_FALSE)
        PJ_LOG(1,(THIS_FILE, "Timed-out trying to acquire PJSUA mutex "
                             "(possibly system has deadlocked) in %s",
                             title));
    else
        PJ_LOG(1,(THIS_FILE, "Timed-out trying to acquire dialog mutex "
                             "(possibly system has deadlocked) in %s",
                             title));
    return PJ_ETIMEDOUT;
}

pj_status_t acquire_call(const char *title,
                         pjsua_call_id call_id,
                         pjsua_call **p_call,
                         pjsip_dialog **p_dlg)
{
    return acquire_call_lock(title, call_id, PJ_FALSE, NULL, p_call, p_dlg);
}

pj_status_t acquire_call_dlg(const char *title,
                             pjsua_call_id call_id,
                             pjsua_call **p_call,
                             pjsip_dialog **p_dlg)
{
    return acquire_call_lock(title, call_id, PJ_TRUE, NULL, p_call, p_dlg);
}


/*
 * Obtain detail information about the specified call.
 */
PJ_DEF(pj_status_t) pjsua_call_get_info( pjsua_call_id call_id,
                                         pjsua_call_info *info)
{
    pjsua_call *call;
    pjsip_dialog *dlg;
    unsigned mi;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    pj_bzero(info, sizeof(*info));

    /* Use PJSUA_LOCK() instead of acquire_call():
     *  https://github.com/pjsip/pjproject/issues/1371
     */
    PJSUA_LOCK();

    call = &pjsua_var.calls[call_id];
    dlg = (call->inv ? call->inv->dlg : call->async_call.dlg);
    if (!dlg) {
        PJSUA_UNLOCK();
        return PJSIP_ESESSIONTERMINATED;
    }

    /* id and role */
    info->id = call_id;
    info->role = dlg->role;
    info->acc_id = call->acc_id;

    /* local info */
    info->local_info.ptr = info->buf_.local_info;
    pj_strncpy(&info->local_info, &dlg->local.info_str,
               sizeof(info->buf_.local_info));

    /* local contact */
    info->local_contact.ptr = info->buf_.local_contact;
    info->local_contact.slen = pjsip_uri_print(PJSIP_URI_IN_CONTACT_HDR,
                                               dlg->local.contact->uri,
                                               info->local_contact.ptr,
                                               sizeof(info->buf_.local_contact));
    if (info->local_contact.slen < 0)
        info->local_contact.slen = 0;

    /* remote info */
    info->remote_info.ptr = info->buf_.remote_info;
    pj_strncpy(&info->remote_info, &dlg->remote.info_str,
               sizeof(info->buf_.remote_info));

    /* remote contact */
    if (dlg->remote.contact) {
        int len;
        info->remote_contact.ptr = info->buf_.remote_contact;
        len = pjsip_uri_print(PJSIP_URI_IN_CONTACT_HDR,
                              dlg->remote.contact->uri,
                              info->remote_contact.ptr,
                              sizeof(info->buf_.remote_contact));
        if (len < 0) len = 0;
        info->remote_contact.slen = len;
    } else {
        info->remote_contact.slen = 0;
    }

    /* call id */
    info->call_id.ptr = info->buf_.call_id;
    pj_strncpy(&info->call_id, &dlg->call_id->id,
               sizeof(info->buf_.call_id));

    /* call setting */
    pj_memcpy(&info->setting, &call->opt, sizeof(call->opt));

    /* state, state_text */
    if (call->hanging_up) {
        info->state = PJSIP_INV_STATE_DISCONNECTED;
    } else if (call->inv) {
        info->state = call->inv->state;
        if (call->inv->role == PJSIP_ROLE_UAS &&
            info->state == PJSIP_INV_STATE_NULL)
        {
            info->state = PJSIP_INV_STATE_INCOMING;
        }
    } else if (call->async_call.dlg && call->last_code==0) {
        info->state = PJSIP_INV_STATE_NULL;
    } else {
        info->state = PJSIP_INV_STATE_DISCONNECTED;
    }
    info->state_text = pj_str((char*)pjsip_inv_state_name(info->state));

    /* If call is disconnected, set the last_status from the cause code */
    if (call->inv && call->inv->state >= PJSIP_INV_STATE_DISCONNECTED) {
        /* last_status, last_status_text */
        info->last_status = call->inv->cause;

        info->last_status_text.ptr = info->buf_.last_status_text;
        pj_strncpy(&info->last_status_text, &call->inv->cause_text,
                   sizeof(info->buf_.last_status_text));
    } else {
        /* last_status, last_status_text */
        info->last_status = call->last_code;

        info->last_status_text.ptr = info->buf_.last_status_text;
        pj_strncpy(&info->last_status_text, &call->last_text,
                   sizeof(info->buf_.last_status_text));
    }

    /* Audio & video count offered by remote */
    info->rem_offerer   = call->rem_offerer;
    if (call->rem_offerer) {
        info->rem_aud_cnt = call->rem_aud_cnt;
        info->rem_vid_cnt = call->rem_vid_cnt;
        info->rem_txt_cnt = call->rem_txt_cnt;
    }

    /* Build array of active media info */
    info->media_cnt = 0;
    for (mi=0; mi < call->med_cnt &&
               info->media_cnt < PJ_ARRAY_SIZE(info->media); ++mi)
    {
        pjsua_call_media *call_med = &call->media[mi];

        info->media[info->media_cnt].index = mi;
        info->media[info->media_cnt].status = call_med->state;
        info->media[info->media_cnt].dir = call_med->dir;
        info->media[info->media_cnt].type = call_med->type;

        if (call_med->type == PJMEDIA_TYPE_AUDIO) {
            info->media[info->media_cnt].stream.aud.conf_slot =
                                                call_med->strm.a.conf_slot;
        } else if (call_med->type == PJMEDIA_TYPE_VIDEO) {
            pjmedia_vid_dev_index cap_dev = PJMEDIA_VID_INVALID_DEV;

            info->media[info->media_cnt].stream.vid.win_in =
                                                call_med->strm.v.rdr_win_id;

            info->media[info->media_cnt].stream.vid.dec_slot =
                                                call_med->strm.v.strm_dec_slot;
            info->media[info->media_cnt].stream.vid.enc_slot =
                                                call_med->strm.v.strm_enc_slot;

            if (call_med->strm.v.cap_win_id != PJSUA_INVALID_ID) {
                cap_dev = call_med->strm.v.cap_dev;
            }
            info->media[info->media_cnt].stream.vid.cap_dev = cap_dev;
        } else if (call_med->type == PJMEDIA_TYPE_TEXT) {
        } else if (call_med->type == PJMEDIA_TYPE_UNKNOWN) {
            /* Media that pjsua does not manage as a stream, e.g. app-managed
             * T.38. Report it, the app needs to see the media it owns.
             */
        } else {
            continue;
        }
        ++info->media_cnt;
    }

    if (call->audio_idx != -1) {
        info->media_status = call->media[call->audio_idx].state;
        info->media_dir = call->media[call->audio_idx].dir;
        info->conf_slot = call->media[call->audio_idx].strm.a.conf_slot;
    } else {
        info->media_status = PJSUA_CALL_MEDIA_NONE;
        info->media_dir = PJMEDIA_DIR_NONE;
        info->conf_slot = PJSUA_INVALID_ID;
    }

    /* Build array of provisional media info */
    info->prov_media_cnt = 0;
    for (mi=0; mi < call->med_prov_cnt &&
               info->prov_media_cnt < PJ_ARRAY_SIZE(info->prov_media); ++mi)
    {
        pjsua_call_media *call_med = &call->media_prov[mi];

        info->prov_media[info->prov_media_cnt].index = mi;
        info->prov_media[info->prov_media_cnt].status = call_med->state;
        info->prov_media[info->prov_media_cnt].dir = call_med->dir;
        info->prov_media[info->prov_media_cnt].type = call_med->type;
        if (call_med->type == PJMEDIA_TYPE_AUDIO) {
            info->prov_media[info->prov_media_cnt].stream.aud.conf_slot =
                                                call_med->strm.a.conf_slot;
        } else if (call_med->type == PJMEDIA_TYPE_VIDEO) {
            pjmedia_vid_dev_index cap_dev = PJMEDIA_VID_INVALID_DEV;

            info->prov_media[info->prov_media_cnt].stream.vid.win_in =
                                                call_med->strm.v.rdr_win_id;

            if (call_med->strm.v.cap_win_id != PJSUA_INVALID_ID) {
                cap_dev = call_med->strm.v.cap_dev;
            }
            info->prov_media[info->prov_media_cnt].stream.vid.cap_dev=cap_dev;
        } else if (call_med->type == PJMEDIA_TYPE_TEXT) {
        } else if (call_med->type == PJMEDIA_TYPE_UNKNOWN) {
            /* Media that pjsua does not manage as a stream, e.g. app-managed
             * T.38. Report it, the app needs to see the media it owns.
             */
        } else {
            continue;
        }
        ++info->prov_media_cnt;
    }

    /* calculate duration */
    if (info->state >= PJSIP_INV_STATE_DISCONNECTED) {

        info->total_duration = call->dis_time;
        PJ_TIME_VAL_SUB(info->total_duration, call->start_time);

        if (call->conn_time.sec) {
            info->connect_duration = call->dis_time;
            PJ_TIME_VAL_SUB(info->connect_duration, call->conn_time);
        }

    } else if (info->state == PJSIP_INV_STATE_CONFIRMED) {

        pj_gettimeofday(&info->total_duration);
        PJ_TIME_VAL_SUB(info->total_duration, call->start_time);

        pj_gettimeofday(&info->connect_duration);
        PJ_TIME_VAL_SUB(info->connect_duration, call->conn_time);

    } else {
        pj_gettimeofday(&info->total_duration);
        PJ_TIME_VAL_SUB(info->total_duration, call->start_time);
    }

    PJSUA_UNLOCK();

    return PJ_SUCCESS;
}

/*
 * Check if call remote peer support the specified capability.
 */
PJ_DEF(pjsip_dialog_cap_status) pjsua_call_remote_has_cap(
                                                    pjsua_call_id call_id,
                                                    int htype,
                                                    const pj_str_t *hname,
                                                    const pj_str_t *token)
{
    pjsua_call *call;
    pjsip_dialog *dlg;
    pj_status_t status;
    pjsip_dialog_cap_status cap_status;

    status = acquire_call_dlg("pjsua_call_peer_has_cap()", call_id,
                              &call, &dlg);
    if (status != PJ_SUCCESS)
        return PJSIP_DIALOG_CAP_UNKNOWN;

    cap_status = pjsip_dlg_remote_has_cap(dlg, htype, hname, token);

    pjsip_dlg_dec_lock(dlg);

    return cap_status;
}


/*
 * Attach application specific data to the call.
 */
PJ_DEF(pj_status_t) pjsua_call_set_user_data( pjsua_call_id call_id,
                                              void *user_data)
{
    pjsua_call *call;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    call = &pjsua_var.calls[call_id];
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    pjsua_call_change_owner(call, user_data);
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return PJ_SUCCESS;
}


void pjsua_call_detach_disconnected_owner(pjsua_call_id call_id,
                                          const void *owner)
{
    pjsua_call *call;

    PJ_ASSERT_ON_FAIL(owner && call_id >= 0 &&
                      call_id < (int)pjsua_var.ua_cfg.max_calls, return);

    call = &pjsua_var.calls[call_id];
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    if (call->user_data == owner) {
        call->hangup_owner = owner;
        call->user_data = NULL;
    }
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
}


/*
 * Get user data attached to the call.
 */
PJ_DEF(void*) pjsua_call_get_user_data(pjsua_call_id call_id)
{
    void *user_data;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     NULL);
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    user_data = pjsua_var.calls[call_id].user_data;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    return user_data;
}


/*
 * Get remote's NAT type.
 */
PJ_DEF(pj_status_t) pjsua_call_get_rem_nat_type(pjsua_call_id call_id,
                                                pj_stun_nat_type *p_type)
{
    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(p_type != NULL, PJ_EINVAL);

    *p_type = pjsua_var.calls[call_id].rem_nat_type;
    return PJ_SUCCESS;
}


/*
 * Get media transport info for the specified media index.
 */
PJ_DEF(pj_status_t)
pjsua_call_get_med_transport_info(pjsua_call_id call_id,
                                  unsigned med_idx,
                                  pjmedia_transport_info *t)
{
    pjsua_call *call;
    pjsua_call_media *call_med;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(t, PJ_EINVAL);

    PJSUA_LOCK();

    call = &pjsua_var.calls[call_id];

    if (med_idx >= call->med_cnt) {
        PJSUA_UNLOCK();
        return PJ_EINVAL;
    }

    call_med = &call->media[med_idx];

    pjmedia_transport_info_init(t);
    status = pjmedia_transport_get_info(call_med->tp, t);

    PJSUA_UNLOCK();
    return status;
}


/* Media channel init callback for pjsua_call_answer(). */
static pj_status_t
on_answer_call_med_tp_complete(pjsua_call_id call_id,
                               const pjsua_med_tp_state_info *info)
{
    pjsua_call *call = &pjsua_var.calls[call_id];
    pjmedia_sdp_session *sdp;
    int sip_err_code = (info? info->sip_err_code: 0);
    pj_status_t status = (info? info->status: PJ_SUCCESS);

    PJSUA_LOCK();

    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error initializing media channel", status);
        goto on_return;
    }

    /* pjsua_media_channel_deinit() has been called. */
    if (call->async_call.med_ch_deinit) {
        pjsua_media_channel_deinit(call->index);
        call->med_ch_cb = NULL;
        call->answer_sdp = NULL;
        PJSUA_UNLOCK();
        return PJ_SUCCESS;
    }

    if (call->answer_sdp) {
        sdp = call->answer_sdp;
        call->answer_sdp = NULL;
    } else {
        status = pjsua_media_channel_create_sdp(call_id,
                                                call->async_call.dlg->pool,
                                                NULL, &sdp, &sip_err_code);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Error creating SDP answer", status);
            goto on_return;
        }
    }

    status = pjsip_inv_set_local_sdp(call->inv, sdp);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error setting local SDP", status);
        sip_err_code = PJSIP_SC_NOT_ACCEPTABLE_HERE;
        goto on_return;
    }

on_return:
    if (status != PJ_SUCCESS) {
        call->answer_sdp = NULL;

        /* If the callback is called from pjsua_call_on_incoming(), the
         * invite's state is PJSIP_INV_STATE_NULL, so the invite session
         * will be terminated later, otherwise we end the session here.
         */
        if (call->inv->state > PJSIP_INV_STATE_NULL) {
            pjsip_tx_data *tdata;
            pj_status_t status_;
            pj_str_t reason = pj_str("Failed creating media transport");

            if (sip_err_code == 0)
                sip_err_code = PJSIP_ERRNO_TO_SIP_STATUS(status);

            status_ = pjsip_inv_end_session(call->inv, sip_err_code, &reason,
                                            &tdata);
            if (status_ == PJ_SUCCESS && tdata)
                status_ = pjsip_inv_send_msg(call->inv, tdata);
        }

        pjsua_media_channel_deinit(call->index);
    }

    /* Set the callback to NULL to indicate that the async operation
     * has completed.
     */
    call->med_ch_cb = NULL;

    /* Finish any pending process */
    if (status == PJ_SUCCESS) {
        /* Process pending call answers */
        process_pending_call_answer(call);
    }

    PJSUA_UNLOCK();
    return status;
}

static pj_bool_t has_pending_local_answer(const pjsip_inv_session *inv)
{
    return inv && inv->neg &&
           pjmedia_sdp_neg_get_state(inv->neg) ==
               PJMEDIA_SDP_NEG_STATE_WAIT_NEGO &&
           pjmedia_sdp_neg_has_local_answer(inv->neg);
}

static void cancel_pending_local_answer(pjsip_inv_session *inv)
{
    pj_status_t status;

    if (!has_pending_local_answer(inv))
        return;

    status = pjmedia_sdp_neg_cancel_local_answer(inv->neg);
    if (status != PJ_SUCCESS)
        pjsua_perror(THIS_FILE, "Unable to cancel SDP answer", status);
}


/*
 * Send response to incoming INVITE request.
 */
PJ_DEF(pj_status_t) pjsua_call_answer( pjsua_call_id call_id,
                                       unsigned code,
                                       const pj_str_t *reason,
                                       const pjsua_msg_data *msg_data)
{
    return pjsua_call_answer2(call_id, NULL, code, reason, msg_data);
}


/*
 * Send response to incoming INVITE request.
 */
static pj_status_t call_answer_locked(pjsua_call *call, pjsip_dialog *dlg,
                                      const pjsua_call_setting *opt,
                                      unsigned code, const pj_str_t *reason,
                                      const pjsua_msg_data *msg_data,
                                      pjmedia_sdp_session *pending_sdp)
{
    pjsua_call_id call_id = call->index;
    pjsip_inv_session *inv = call->inv;
    pjsip_tx_data *tdata;
    pj_bool_t answer_sdp_handed_off = PJ_FALSE;
    pj_status_t status = PJ_SUCCESS;

    PJ_LOG(4,(THIS_FILE, "Answering call %d: code=%d", call_id, code));
    pj_log_push_indent();

    if (!call->inv->invite_tsx ||
        call->inv->invite_tsx->role != PJSIP_ROLE_UAS ||
        call->inv->invite_tsx->state >= PJSIP_TSX_STATE_COMPLETED)
    {
        PJ_LOG(3,(THIS_FILE, "Unable to answer call (no incoming INVITE or "
                             "already answered)"));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    if ((code/100 == 2 ||
         (code == PJSIP_SC_PROGRESS &&
          (call->inv->options & PJSIP_INV_REQUIRE_100REL))) &&
        (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) &&
        (!call->inv->neg ||
         pjmedia_sdp_neg_get_state(call->inv->neg) ==
            PJMEDIA_SDP_NEG_STATE_NULL ||
         pjmedia_sdp_neg_get_state(call->inv->neg) ==
            PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER ||
         (pjsip_inv_has_pending_offerless_invite(call->inv) &&
          pjmedia_sdp_neg_get_state(call->inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)))
    {
        PJ_LOG(3,(THIS_FILE, "Application SDP required to answer "
                             "app-managed call %d with %d", call_id, code));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    /* Apply call setting, only if status code is 1xx or 2xx. */
    if (opt && code < 300) {
        /* Check if it has not been set previously or it is different to
         * the previous one.
         */
        if (!call->opt_inited) {
            status = apply_call_setting(call, opt, NULL);
            if (status != PJ_SUCCESS) {
                pjsua_perror(THIS_FILE, "Failed to apply call setting", status);
                goto on_return;
            }
            call->opt_inited = PJ_TRUE;
        } else if (pj_memcmp(opt, &call->opt, sizeof(*opt)) != 0) {
            /* Warn application about call setting inconsistency */
            PJ_LOG(2,(THIS_FILE, "The call setting changes is ignored."));
        }
    }

    PJSUA_LOCK();

    /* Ticket #1526: When the incoming call contains no SDP offer, the media
     * channel may have not been initialized at this stage. The media channel
     * will be initialized here (along with SDP local offer generation) when
     * the following conditions are met:
     * - no pending media channel init
     * - local SDP has not been generated
     * - call setting has just been set
     * - an SDP offer was supplied or needs to be created
     * - answer code 183 or 2xx is issued
     */
    if (!(call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) &&
        !call->med_ch_cb &&
        (pending_sdp || call->opt_inited || (code==183 || code/100==2)) &&
        (!call->inv->neg ||
         pjmedia_sdp_neg_get_state(call->inv->neg) ==
                PJMEDIA_SDP_NEG_STATE_NULL))
    {
        if (pending_sdp) {
            if (call->answer_sdp) {
                PJSUA_UNLOCK();
                status = PJ_EBUSY;
                goto on_return;
            }
            call->answer_sdp = pending_sdp;
        }

        /* Mark call setting as initialized as it is just about to be used
         * for initializing the media channel.
         */
        call->opt_inited = PJ_TRUE;

        status = pjsua_media_channel_init(call->index, PJSIP_ROLE_UAC,
                                          call->secure_level,
                                          dlg->pool,
                                          NULL, NULL, PJ_TRUE,
                                          &on_answer_call_med_tp_complete);
        if (status == PJ_SUCCESS) {
            status = on_answer_call_med_tp_complete(call->index, NULL);
            if (status != PJ_SUCCESS) {
                PJSUA_UNLOCK();
                goto on_return;
            }
        } else if (status == PJ_EPENDING) {
            answer_sdp_handed_off = PJ_TRUE;
        } else {
            /* Not when the call ended during the wait, logged there */
            if (status != PJ_ECANCELLED || !call_media_init_cancelled(call)) {
                pjsua_perror(THIS_FILE, "Error initializing media channel",
                             status);
            }
            PJSUA_UNLOCK();
            goto on_return;
        }
    }

    /* If media transport creation is not yet completed, we will answer
     * the call in the media transport creation callback instead.
     * Or if initial answer is not sent yet, we will answer the call after
     * initial answer is sent (see #1923).
     */
    if (call->med_ch_cb || !call->inv->last_answer) {
        struct call_answer *answer;

        PJ_LOG(4,(THIS_FILE, "Pending answering call %d upon completion "
                             "of media transport", call_id));

        answer = PJ_POOL_ZALLOC_T(call->inv->pool_prov, struct call_answer);
        answer->code = code;
        if (opt) {
            answer->opt = PJ_POOL_ZALLOC_T(call->inv->pool_prov,
                                           pjsua_call_setting);
            *answer->opt = *opt;
        }
        if (reason) {
            answer->reason = PJ_POOL_ZALLOC_T(call->inv->pool_prov, pj_str_t);
            pj_strdup(call->inv->pool_prov, answer->reason, reason);
        }
        if (msg_data) {
            answer->msg_data = pjsua_msg_data_clone(call->inv->pool_prov,
                                                    msg_data);
        }
        pj_list_push_back(&call->async_call.call_var.inc_call.answers,
            answer);
       
        PJSUA_UNLOCK();
        goto on_return;
    }

    PJSUA_UNLOCK();

    if (call->res_time.sec == 0)
        pj_gettimeofday(&call->res_time);

    if (reason && reason->slen == 0)
        reason = NULL;

    /* Create response message */
    status = pjsip_inv_answer(call->inv, code, reason, NULL, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error creating response",
                     status);
        goto on_return;
    }

    /* Call might have been disconnected if application is answering with
     * 200/OK and the media failed to start.
     */
    if (call->inv == NULL)
        goto on_return;

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the message */
    status = pjsip_inv_send_msg(call->inv, tdata);
    if (status != PJ_SUCCESS)
        pjsua_perror(THIS_FILE, "Error sending response",
                     status);

on_return:
    if (pending_sdp && !answer_sdp_handed_off &&
        call->inv == inv && call->answer_sdp == pending_sdp)
    {
        call->answer_sdp = NULL;
    }
    pj_log_pop_indent();
    return status;
}


/* Keep ownership validation, SDP staging, and rollback on one dialog. */
static pj_status_t answer_call(pjsua_call_id call_id, const void *owner,
                               pj_bool_t apply_sdp,
                               const pjmedia_sdp_session *sdp,
                               const pjsua_call_setting *opt,
                               unsigned code, const pj_str_t *reason,
                               const pjsua_msg_data *msg_data)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pjsip_inv_session *inv;
    pjmedia_sdp_neg *old_neg;
    pjmedia_sdp_neg_state neg_state;
    pj_bool_t app_managed;
    pj_bool_t local_offer;
    pj_status_t status, cancel_status;
    pjmedia_sdp_session *pending_sdp = NULL;
    const char *title = apply_sdp ? "pjsua_call_answer_with_sdp()" :
                                    "pjsua_call_answer()";

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    status = acquire_call_lock(title, call_id, PJ_FALSE, owner, &call, &dlg);
    if (status != PJ_SUCCESS)
        return status;

    if (!apply_sdp) {
        status = call_answer_locked(call, dlg, opt, code, reason, msg_data,
                                    NULL);
        goto on_return;
    }

    inv = call->inv;
    old_neg = inv->neg;
    app_managed = (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) != 0;

    if (app_managed) {
        if (inv->neg &&
            pjmedia_sdp_neg_get_state(inv->neg) ==
                PJMEDIA_SDP_NEG_STATE_DONE &&
            inv->invite_tsx && inv->invite_tsx->role == PJSIP_ROLE_UAS &&
            !pjsip_inv_has_pending_offerless_invite(inv))
        {
            PJ_LOG(3,(THIS_FILE, "INVITE offer/answer already completed; "
                                "answer without supplying new SDP"));
            pjsip_dlg_dec_lock(dlg);
            return PJ_EINVALIDOP;
        }
        status = validate_app_sdp(sdp, inv);
        if (status == PJ_SUCCESS)
            status = pjsip_inv_set_local_sdp(inv, sdp);
    } else {
        neg_state = inv->neg ? pjmedia_sdp_neg_get_state(inv->neg) :
                            PJMEDIA_SDP_NEG_STATE_NULL;
        local_offer = !inv->neg ||
                    neg_state == PJMEDIA_SDP_NEG_STATE_NULL ||
                    neg_state == PJMEDIA_SDP_NEG_STATE_DONE;

        if (sdp && local_offer && code >= 100 && code < 200 &&
            (code == 100 || code == 180 || code == 181 ||
            !(inv->options & PJSIP_INV_REQUIRE_100REL)))
        {
            PJ_LOG(3,(THIS_FILE, "Cannot send an SDP offer in unreliable "
                                "provisional response %u", code));
            pjsip_dlg_dec_lock(dlg);
            return PJ_EINVALIDOP;
        }

        if (sdp && code >= 300) {
            PJ_LOG(3,(THIS_FILE,
                      "Cannot supply SDP in final error response %u", code));
            pjsip_dlg_dec_lock(dlg);
            return PJ_EINVALIDOP;
        }

        if (code < 300 && sdp && local_offer)
        {
            if (call->med_ch_cb) {
                PJ_LOG(3,(THIS_FILE, "Cannot set SDP offer while media "
                                    "initialization is pending"));
                pjsip_dlg_dec_lock(dlg);
                return PJ_EBUSY;
            }

            status = pjsua_call_validate_initial_local_offer(call, opt, sdp);
            if (status != PJ_SUCCESS) {
                pjsua_perror(THIS_FILE, "SDP offer does not match call media",
                             status);
                pjsip_dlg_dec_lock(dlg);
                return status;
            }

            /* For an initial offerless INVITE, initialize media before
             * setting the supplied SDP offer.
             */
            if (neg_state == PJMEDIA_SDP_NEG_STATE_NULL)
            {
                if (call->answer_sdp) {
                    pjsip_dlg_dec_lock(dlg);
                    return PJ_EBUSY;
                }

                pending_sdp = pjmedia_sdp_session_clone(call->inv->pool, sdp);
                if (!pending_sdp) {
                    pjsip_dlg_dec_lock(dlg);
                    return PJ_ENOMEM;
                }
            }
        }

        if (!pending_sdp) {
            status = pjsip_inv_set_local_sdp(call->inv, sdp);
        }
    }

    if (status != PJ_SUCCESS)
        goto on_return;

    status = call_answer_locked(call, dlg, opt, code, reason, msg_data,
                                pending_sdp);

    if (status != PJ_SUCCESS && status != PJ_EPENDING && call->inv == inv) {
        if (!old_neg) {
            /* pjsip_inv_set_local_sdp() created this negotiator for our
             * offer. It never completed a round, so cancel_offer() would
             * leave it DONE with no active SDP; drop it instead.
             */
            inv->neg = NULL;
        } else if (has_pending_local_answer(call->inv)) {
            cancel_pending_local_answer(call->inv);
        } else if (call->inv && call->inv->neg &&
                   pjmedia_sdp_neg_get_state(call->inv->neg) ==
                       PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
        {
            cancel_status = pjmedia_sdp_neg_cancel_offer(call->inv->neg);
            if (cancel_status != PJ_SUCCESS) {
                pjsua_perror(THIS_FILE, "Unable to cancel SDP offer",
                             cancel_status);
            }
        }
    }

on_return:
    pjsip_dlg_dec_lock(dlg);
    return status;
}

PJ_DEF(pj_status_t) pjsua_call_answer2(pjsua_call_id call_id,
                                      const pjsua_call_setting *opt,
                                      unsigned code,
                                      const pj_str_t *reason,
                                      const pjsua_msg_data *msg_data)
{
    return answer_call(call_id, take_call_owner(call_id), PJ_FALSE, NULL,
                       opt, code, reason, msg_data);
}

PJ_DEF(pj_status_t)
pjsua_call_answer_with_sdp(pjsua_call_id call_id,
                          const pjmedia_sdp_session *sdp,
                          const pjsua_call_setting *opt,
                          unsigned code,
                          const pj_str_t *reason,
                          const pjsua_msg_data *msg_data)
{
    return answer_call(call_id, take_call_owner(call_id), PJ_TRUE, sdp,
                       opt, code, reason, msg_data);
}

static pj_status_t call_inv_send_ack(pjsip_inv_session *inv,
                                     int cseq,
                                     const pjmedia_sdp_session *sdp)
{
    pjsip_tx_data *tdata;
    pj_status_t status;
    pjmedia_sdp_neg_state neg_state;

    if (inv == NULL)
        return PJ_EINVAL;

    if (sdp) {
        if (inv->neg == NULL)
            return PJMEDIA_SDPNEG_EINSTATE;

        neg_state = pjmedia_sdp_neg_get_state(inv->neg);
        if (neg_state != PJMEDIA_SDP_NEG_STATE_REMOTE_OFFER &&
            neg_state != PJMEDIA_SDP_NEG_STATE_WAIT_NEGO)
            return PJMEDIA_SDPNEG_EINSTATE;

        status = pjsip_inv_set_sdp_answer(inv, sdp);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to set SDP answer for ACK",
                        status);
            goto on_return;
        }
    }

    status = pjsip_inv_create_ack(inv, cseq, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create ACK", status);
        goto on_return;
    }

    status = pjsip_inv_send_msg(inv, tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send ACK", status);
    }

on_return:
    return status;
}

/*
 * Create and send an ACK request for the 2xx response, optionally with an
 * SDP answer \a sdp attached to it.
 */
PJ_DEF(pj_status_t) pjsua_call_send_ack(pjsua_call_id call_id,
                                        int cseq,
                                        const pjmedia_sdp_session *sdp)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pjsip_inv_session *callback_inv = NULL;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Sending ACK for call %d", call_id));
    pj_log_push_indent();

    if (ack_callback_inv_tls != -1)
        callback_inv = (pjsip_inv_session*)
                       pj_thread_local_get(ack_callback_inv_tls);

    if (callback_inv) {
        call = (pjsua_call*) callback_inv->dlg->mod_data[pjsua_var.mod.id];
        if (!call || (pjsua_call_id)call->index != call_id) {
            status = PJ_EINVALIDOP;
            goto on_return;
        }
    } else {
        status = acquire_call("pjsua_call_send_ack()", call_id, &call, &dlg);
        if (status != PJ_SUCCESS) {
            goto on_return;
        }

        callback_inv = call->inv;
    }

    status = call_inv_send_ack(callback_inv, cseq, sdp);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send ACK", status);
    }

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


static pj_status_t call_inv_end_session(pjsua_call *call,
                                        unsigned code,
                                        const pj_str_t *reason,
                                        const pjsua_msg_data *msg_data)
{
    pjsip_tx_data *tdata;
    pj_status_t status;

    if (code==0) {
        if (call->inv->state == PJSIP_INV_STATE_CONFIRMED)
            code = PJSIP_SC_OK;
        else if (call->inv->role == PJSIP_ROLE_UAS)
            code = PJSIP_SC_DECLINE;
        else
            code = PJSIP_SC_REQUEST_TERMINATED;
    }

    /* Stop hangup timer, if it is active. */
    if (call->hangup_timer.id) {
        pjsua_cancel_timer(&call->hangup_timer);
        call->hangup_timer.id = PJ_FALSE;
    }

    status = pjsip_inv_end_session(call->inv, code, reason, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE,
                     "Failed to create end session message",
                     status);
        goto on_return;
    }

    /* pjsip_inv_end_session may return PJ_SUCCESS with NULL
     * as p_tdata when INVITE transaction has not been answered
     * with any provisional responses.
     */
    if (tdata == NULL) {
        goto on_return;
    }

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the message */
    status = pjsip_inv_send_msg(call->inv, tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE,
                     "Failed to send end session message",
                     status);
        goto on_return;
    }
    
on_return:
    /* Failure in pjsip_inv_send_msg() can cause
     * pjsua_call_on_state_changed() to be called and call to be reset,
     * so we need to check for call->inv as well.
     */
    if (status != PJ_SUCCESS && status != PJSIP_ESESSIONTERMINATED &&
        call->inv)
    {
        pj_time_val delay;

        /* Schedule a retry */
        if (call->hangup_retry >= CALL_HANGUP_MAX_RETRY) {
            /* Forcefully terminate the invite session. */
            PJ_LOG(1,(THIS_FILE,"Call %d: failed to hangup after %d retries, "
                                "terminating the session forcefully now!",
                                call->index, call->hangup_retry));
            pjsip_inv_terminate(call->inv, call->hangup_code, PJ_TRUE);
            return PJ_SUCCESS;
        }
            
        if (call->hangup_retry == 0) {
            pj_timer_entry_init(&call->hangup_timer, PJ_FALSE,
                                (void*)call, &hangup_timer_cb);

            call->hangup_code = code;
            if (reason) {
                pj_strdup(call->inv->pool_prov, &call->hangup_reason,
                          reason);
            }
            if (msg_data) {
                call->hangup_msg_data = pjsua_msg_data_clone(
                                            call->inv->pool_prov,
                                            msg_data);
            }
        }

        delay.sec = 0;
        delay.msec = CALL_HANGUP_RETRY_INTERVAL;
        pj_time_val_normalize(&delay);
        call->hangup_timer.id = PJ_TRUE;
        pjsua_schedule_timer(&call->hangup_timer, &delay);
        call->hangup_retry++;

        PJ_LOG(4, (THIS_FILE, "Will retry call %d hangup in %d msec",
                              call->index, CALL_HANGUP_RETRY_INTERVAL));
    }

    return PJ_SUCCESS;
}

/* Timer callback to hangup call */
static void hangup_timer_cb(pj_timer_heap_t *th, pj_timer_entry *entry)
{
    pjsua_call* call = (pjsua_call *)entry->user_data;
    pjsip_dialog *dlg;
    pj_status_t status;

    PJ_UNUSED_ARG(th);

    pj_log_push_indent();

    status = acquire_call("hangup_timer_cb()", call->index, &call, &dlg);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return;
    }

    call->hangup_timer.id = PJ_FALSE;
    call_inv_end_session(call, call->hangup_code, &call->hangup_reason,
                         call->hangup_msg_data);

    pjsip_dlg_dec_lock(dlg);

    pj_log_pop_indent();
}

/* Lock the call without waiting, PJ_ETIMEDOUT if it is busy */
static pj_status_t try_acquire_call(pjsua_call_id call_id,
                                    pjsua_call **p_call,
                                    pjsip_dialog **p_dlg)
{
    return try_acquire_call_lock(call_id, PJ_TRUE, NULL, PJ_FALSE,
                                  p_call, p_dlg, NULL);
}

/* How often a deferred hangup tries to lock its call */
#define HANGUP_REQ_INTERVAL     50

static pj_status_t call_hangup(pjsua_call_id call_id,
                               unsigned code,
                               const pj_str_t *reason,
                               const pjsua_msg_data *msg_data,
                               pj_bool_t released,
                               pj_bool_t no_wait,
                               pjsip_dialog *locked_dlg,
                               const void *owner);

/* The call's dialog, also while it creates its media before the INVITE */
static const pjsip_dialog *call_cur_dlg(const pjsua_call *call)
{
    return call->inv ? call->inv->dlg : call->async_call.dlg;
}

/* Hang up a call whose hangup was deferred, once its media init has
 * returned and the call can be locked
 */
static void hangup_req_timer_cb(void *user_data)
{
    pjsua_call_id call_id = (pjsua_call_id)(pj_ssize_t)user_data;
    pjsua_call *call = &pjsua_var.calls[call_id];
    struct pjsua_call_hangup_req req;
    pjsua_call *locked_call;
    pjsip_dialog *dlg;
    pj_bool_t pending, busy;
    pj_status_t status;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    pending = call->hangup_req.pending;
    busy = call->med_init_cnt > 0;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    if (!pending)
        return;

    if (busy || try_acquire_call(call_id, &locked_call, &dlg) != PJ_SUCCESS) {
        status = pjsua_schedule_timer2(&hangup_req_timer_cb, user_data,
                                       HANGUP_REQ_INTERVAL);
        if (status != PJ_SUCCESS) {
            /* Drop it, so that the call isn't left half hung up */
            PJ_PERROR(1,(THIS_FILE, status, "Deferred hangup of call %d "
                         "lost", call_id));
            pj_mutex_lock(pjsua_var.call_owner_mutex);
            req = call->hangup_req;
            pj_bzero(&call->hangup_req, sizeof(call->hangup_req));
            pj_mutex_unlock(pjsua_var.call_owner_mutex);
            if (req.pool)
                pj_pool_release(req.pool);
        }
        return;
    }

    /* With the dialog held the call can't be reset; a reset before
     * dropped the request, so a request now is this call's
     */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    req = call->hangup_req;
    pj_bzero(&call->hangup_req, sizeof(call->hangup_req));
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    if (!req.pending) {
        pjsip_dlg_dec_lock(dlg);
        return;
    }

    status = call_hangup(call_id, req.code,
                         req.reason.ptr ? &req.reason : NULL, req.msg_data,
                         req.released, PJ_FALSE, dlg, NULL);
    if (status != PJ_SUCCESS)
        PJ_PERROR(1,(THIS_FILE, status, "Deferred hangup of call %d failed",
                     call_id));
    pj_pool_release(req.pool);
}

/* Record a hangup that couldn't lock its call in time because a media init
 * waits for STUN (#5380): of this call, or of another one whose lock the
 * waiter's caller holds (the IP change loop). A timer hangs the call up
 * once it can.
 */
static pj_status_t call_defer_hangup(pjsua_call *call, unsigned code,
                                     const pj_str_t *reason,
                                     const pjsua_msg_data *msg_data,
                                     pj_bool_t released,
                                     const pjsip_dialog *dlg,
                                     const void *owner)
{
    pj_pool_t *pool;
    pj_str_t reason_copy;
    pjsua_msg_data *msg_data_copy = NULL;
    pj_bool_t pending;
    pj_status_t status;

    pool = pjsua_pool_create("hangupreq%p", 512, 512);
    if (!pool)
        return PJ_ENOMEM;
    pj_bzero(&reason_copy, sizeof(reason_copy));
    if (reason)
        pj_strdup(pool, &reason_copy, reason);
    if (msg_data)
        msg_data_copy = pjsua_msg_data_clone(pool, msg_data);

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    status = check_call_owner(call, owner, PJ_TRUE);
    if (status == PJ_SUCCESS && call_cur_dlg(call) != dlg)
        status = PJSIP_ESESSIONTERMINATED;
    if (status != PJ_SUCCESS) {
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
        pj_pool_release(pool);
        return status;
    }
    pending = call->hangup_req.pending;
    if (!pending) {
        /* The owner authorized this request above. Resetting the dialog
         * clears it, but releasing the Call object does not cancel it.
         */
        call->hangup_req.pending = PJ_TRUE;
        call->hangup_req.released = released;
        call->hangup_req.code = code;
        call->hangup_req.reason = reason_copy;
        call->hangup_req.msg_data = msg_data_copy;
        call->hangup_req.pool = pool;
        pool = NULL;
    }
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    if (pool) {
        /* Already deferred */
        pj_pool_release(pool);
        return PJ_SUCCESS;
    }

    status = pjsua_schedule_timer2(&hangup_req_timer_cb,
                                   (void*)(pj_ssize_t)call->index,
                                   HANGUP_REQ_INTERVAL);
    if (status != PJ_SUCCESS) {
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        if (call->hangup_req.pending) {
            pool = call->hangup_req.pool;
            call->hangup_req.pending = PJ_FALSE;
            call->hangup_req.pool = NULL;
        }
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
        if (pool)
            pj_pool_release(pool);
        return status;
    }

    PJ_LOG(4,(THIS_FILE, "Call %d hangup deferred until it can be locked",
              call->index));
    return PJ_SUCCESS;
}

/* Lock the call to hang it up. A STUN wait of the call holds its dialog:
 * ask it to end, then wait as acquire_call() does. If the call is still
 * locked once that time is up and a media init waits for STUN, defer the
 * hangup (PJ_EPENDING) instead of failing.
 */
static pj_status_t acquire_call_to_hangup(pjsua_call_id call_id,
                                          unsigned code,
                                          const pj_str_t *reason,
                                          const pjsua_msg_data *msg_data,
                                          pj_bool_t released,
                                          pj_bool_t no_wait,
                                          const void *owner,
                                          pjsua_call **p_call,
                                          pjsip_dialog **p_dlg)
{
    pjsua_call *call = &pjsua_var.calls[call_id];
    const pjsip_dialog *dlg = NULL, *cur_dlg;
    pj_time_val start, now;
    pj_bool_t waiting;
    unsigned retry;
    pj_status_t status;

    pj_gettickcount(&start);
    for (retry = 0; ; ++retry) {
        status = try_acquire_call_lock(call_id, PJ_TRUE, owner, PJ_TRUE,
                                        p_call, p_dlg, NULL);
        if (status != PJ_ETIMEDOUT)
            return status;

        /* The call this hangup is for: the slot may be reset meanwhile.
         * A call still creating its media has only the async dialog.
         */
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        /* Recheck the owner when queuing after this first check. */
        status = check_call_owner(call, owner, PJ_TRUE);
        if (status != PJ_SUCCESS) {
            pj_mutex_unlock(pjsua_var.call_owner_mutex);
            return status;
        }
        cur_dlg = call_cur_dlg(call);
        if (!dlg)
            dlg = cur_dlg;
        if (!owner && call->med_wait && cur_dlg && cur_dlg == dlg)
            call->hangup_req.stop = PJ_TRUE;
        waiting = cur_dlg && cur_dlg == dlg &&
                  (call->med_wait || call->hangup_req.stop ||
                   pjsua_var.med_wait_cnt > 0);
        pj_mutex_unlock(pjsua_var.call_owner_mutex);

        pj_gettickcount(&now);
        PJ_TIME_VAL_SUB(now, start);
        /* A scoped hangup waits to cancel media until the request is
         * authorized and queued. Setting stop during this retry could
         * abort media even if the owner changed before we queued it.
         */
        if ((owner && waiting) || no_wait ||
            PJ_TIME_VAL_MSEC(now) >= PJSUA_ACQUIRE_CALL_TIMEOUT)
        {
            if (!waiting)
                break;
            status = call_defer_hangup(call, code, reason, msg_data,
                                       released, dlg, owner);
            if (status == PJ_SUCCESS)
                return PJ_EPENDING;

            if (!owner) {
                /* No deferred request will clear the stop flag. */
                pj_mutex_lock(pjsua_var.call_owner_mutex);
                if (call_cur_dlg(call) == dlg)
                    call->hangup_req.stop = PJ_FALSE;
                pj_mutex_unlock(pjsua_var.call_owner_mutex);
            }
            return status;
        }
        pj_thread_sleep(retry/10);
    }

    if (!no_wait) {
        PJ_LOG(1,(THIS_FILE, "Timed-out trying to acquire call %d "
                             "(possibly system has deadlocked) in "
                             "pjsua_call_hangup()", call_id));
    }
    return PJ_ETIMEDOUT;
}

/*
 * Hangup call by using method that is appropriate according to the
 * call state. With released set, only a call whose owner has released it.
 */
static pj_status_t call_hangup(pjsua_call_id call_id,
                               unsigned code,
                               const pj_str_t *reason,
                               const pjsua_msg_data *msg_data,
                               pj_bool_t released,
                               pj_bool_t no_wait,
                               pjsip_dialog *locked_dlg,
                               const void *owner)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pj_status_t status;

    if (call_id<0 || call_id>=(int)pjsua_var.ua_cfg.max_calls) {
        PJ_LOG(1,(THIS_FILE, "pjsua_call_hangup(): invalid call id %d",
                             call_id));
    }

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    if (!released)
        PJ_LOG(4,(THIS_FILE, "Call %d hanging up: code=%d..", call_id, code));
    pj_log_push_indent();

    if (locked_dlg) {
        /* From the deferred hangup, which holds the dialog */
        call = &pjsua_var.calls[call_id];
        dlg = locked_dlg;
        status = PJ_SUCCESS;
    } else {
        status = acquire_call_to_hangup(call_id, code, reason, msg_data,
                                        released, no_wait, owner, &call,
                                        &dlg);
        if (status == PJ_EPENDING || status == PJ_EIGNORED) {
            status = PJ_SUCCESS;
            goto on_return;
        }
        if (status != PJ_SUCCESS)
            goto on_return;
    }

    /* The media init the hangup asked to end has returned */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    call->hangup_req.stop = PJ_FALSE;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    /* The slot can't be given to another call while the dialog is held,
     * and a new call doesn't have the flag.
     */
    if (released) {
        pj_bool_t owner_released;

        pj_mutex_lock(pjsua_var.call_owner_mutex);
        owner_released = call->owner_released;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
        if (!owner_released)
            goto on_return;
        if (call->inv && call->inv->state == PJSIP_INV_STATE_DISCONNECTED)
            goto on_return;
        PJ_LOG(4,(THIS_FILE, "Call %d hanging up: code=%d..", call_id, code));
    }

    if (!call->hanging_up) {
        pj_bool_t delay_hangup = PJ_FALSE;
        pjsip_event user_event;

        pj_gettimeofday(&call->dis_time);
        if (call->res_time.sec == 0)
            pj_gettimeofday(&call->res_time);

        if (code==0) {
            if (call->inv && call->inv->state == PJSIP_INV_STATE_CONFIRMED)
                code = PJSIP_SC_OK;
            else if (call->inv && call->inv->role == PJSIP_ROLE_UAS)
                code = PJSIP_SC_DECLINE;
            else
                code = PJSIP_SC_REQUEST_TERMINATED;
        }
        
        call->last_code = code;
        pj_strncpy(&call->last_text,
                   pjsip_get_status_text(call->last_code),
                   sizeof(call->last_text_buf_));

        /* Stop reinvite timer, if it is active. */
        if (call->reinv_timer.id) {
            pjsua_cancel_timer(&call->reinv_timer);
            call->reinv_timer.id = PJ_FALSE;
        }

        /* If media transport creation is not yet completed, we will continue
         * from the media transport creation callback instead.
         */
        if ((call->med_ch_cb && !call->inv) ||
            ((call->inv != NULL) &&
             (call->inv->state == PJSIP_INV_STATE_NULL)))
        {
            delay_hangup = PJ_TRUE;
            PJ_LOG(4,(THIS_FILE, "Will continue call %d hangup upon "
                                 "completion of media transport", call_id));

            if (call->inv && call->inv->role == PJSIP_ROLE_UAS)
                call->async_call.call_var.inc_call.hangup = PJ_TRUE;
            else
                call->async_call.call_var.out_call.hangup = PJ_TRUE;

            if (reason) {
                pj_strncpy(&call->last_text, reason,
                           sizeof(call->last_text_buf_));
            }
        } else {
            /* Destroy media session. */
            pjsua_media_channel_deinit(call_id);
        }
        call->hanging_up = PJ_TRUE;

        /* Keep the owner across DISCONNECTED. If the callback already
         * detached it, keep the owner recorded at detachment.
         */
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        if (call->user_data)
            call->hangup_owner = call->user_data;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);

        if (!delay_hangup)
            pjsua_check_snd_dev_idle();

        /* Call callback which will report DISCONNECTED state.
         * Use user event rather than NULL to avoid crash in
         * unsuspecting app.
         */
        PJSIP_EVENT_INIT_USER(user_event, 0, 0, 0, 0);
        if (pjsua_var.ua_cfg.cb.on_call_state) {
            call_report_state(call->index, &user_event);
        }

        if (call->inv && !delay_hangup) {
            call_inv_end_session(call, code, reason, msg_data);
        }
    } else {
        /* Already requested and on progress */
        PJ_LOG(4,(THIS_FILE, "Call %d hangup request ignored as "
                             "it is on progress", call_id));
    }

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Hangup call.
 */
PJ_DEF(pj_status_t) pjsua_call_hangup(pjsua_call_id call_id,
                                      unsigned code,
                                      const pj_str_t *reason,
                                      const pjsua_msg_data *msg_data)
{
    const void *owner = take_call_owner(call_id);

    return call_hangup(call_id, code, reason, msg_data, PJ_FALSE, PJ_FALSE,
                       NULL, owner);
}


static void hangup_released(void *user_data);

static void retry_hangup_released(pjsua_call_id call_id)
{
    pj_status_t status;

    status = pjsua_schedule_timer2(&hangup_released,
                                   (void*)(pj_ssize_t)call_id,
                                   CALL_HANGUP_RETRY_INTERVAL);
    if (status == PJ_SUCCESS) {
        PJ_LOG(4,(THIS_FILE, "Will retry call %d hangup in %d msec",
                             call_id, CALL_HANGUP_RETRY_INTERVAL));
    } else {
        PJ_PERROR(1,(THIS_FILE, status, "Call %d: failed to schedule hangup",
                     call_id));
    }
}

/* Hang up a call whose owner has released it, retry later while it is
 * busy. A retry doesn't wait for the lock, so the timer thread isn't held
 * up.
 */
static pj_status_t hangup_released_call(pjsua_call_id call_id,
                                        pj_bool_t no_wait)
{
    pj_bool_t retry;
    pj_status_t status;

    status = call_hangup(call_id, 0, NULL, NULL, PJ_TRUE, no_wait, NULL,
                         NULL);
    if (status != PJ_ETIMEDOUT)
        return status;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    retry = pjsua_var.calls[call_id].owner_released;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    if (retry)
        retry_hangup_released(call_id);
    return status;
}

static void hangup_released(void *user_data)
{
    /* While the library is being destroyed, it ends the calls itself */
    if (pjsua_get_state() >= PJSUA_STATE_CLOSING)
        return;

    hangup_released_call((pjsua_call_id)(pj_ssize_t)user_data, PJ_TRUE);
}


pj_status_t pjsua_call_release_owner(pjsua_call_id call_id, void *owner)
{
    pjsua_call *call;
    pj_bool_t hangup;
    pj_bool_t released = PJ_FALSE;
    pj_bool_t hangup_other[PJSUA_MAX_CALLS];
    unsigned i;

    PJ_ASSERT_RETURN(owner, PJ_EINVAL);
    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    call = &pjsua_var.calls[call_id];

    /* While the library is being destroyed, it ends the calls itself */
    hangup = (pjsua_get_state() < PJSUA_STATE_CLOSING);

    /* Already detached, e.g. on disconnect, if the owner doesn't match.
     * The slot is reset under the same mutex, so the flag can't be left
     * on a new call.
     */
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    if (call->hangup_owner == owner)
        call->hangup_owner = NULL;
    if (call->user_data == owner) {
        call->user_data = NULL;
        call->owner_released = hangup;
        released = hangup;
    }

    /* The owner is going away: another call may still refer to it, e.g. one
     * that replaces this call takes its user data until the application
     * gives it its own. Such a call is left without owner, not hung up,
     * unless it was taken from a detached owner, e.g. by a transfer accepted
     * while the owner was being detached: no owner can take it any more.
     */
    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        pjsua_call *other = &pjsua_var.calls[i];

        hangup_other[i] = PJ_FALSE;
        if ((int)i == call_id)
            continue;
        if (other->user_data == owner) {
            other->user_data = NULL;
            if (other->cb_detached && hangup) {
                other->owner_released = PJ_TRUE;
                hangup_other[i] = PJ_TRUE;
            }
        }
        if (other->hangup_owner == owner)
            other->hangup_owner = NULL;
    }
    pj_mutex_unlock(pjsua_var.call_owner_mutex);

    /* Without waiting, a busy call is retried later */
    for (i = 0; i < pjsua_var.ua_cfg.max_calls; ++i) {
        if (hangup_other[i])
            hangup_released_call(i, PJ_TRUE);
    }

    if (released && hangup_released_call(call_id, PJ_FALSE) == PJ_ETIMEDOUT)
        return PJ_ETIMEDOUT;
    return PJ_SUCCESS;
}


/*
 * Accept or reject redirection.
 */
PJ_DEF(pj_status_t) pjsua_call_process_redirect( pjsua_call_id call_id,
                                                 pjsip_redirect_op cmd)
{
    pjsua_call *call;
    pjsip_dialog *dlg;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    status = acquire_call("pjsua_call_process_redirect()", call_id,
                          &call, &dlg);
    if (status != PJ_SUCCESS)
        return status;

    status = pjsip_inv_process_redirect(call->inv, cmd, NULL);

    pjsip_dlg_dec_lock(dlg);

    return status;
}


/*
 * Put the specified call on hold.
 */
PJ_DEF(pj_status_t) pjsua_call_set_hold(pjsua_call_id call_id,
                                        const pjsua_msg_data *msg_data)
{
    return pjsua_call_set_hold2(call_id, 0, msg_data);
}

PJ_DEF(pj_status_t) pjsua_call_set_hold2(pjsua_call_id call_id,
                                         unsigned options,
                                         const pjsua_msg_data *msg_data)
{
    pjmedia_sdp_session *sdp;
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pjsip_tx_data *tdata;
    pj_str_t *new_contact = NULL;
    pjmedia_sdp_neg_state old_state;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Putting call %d on hold", call_id));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_set_hold()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (call->hanging_up) {
        PJ_LOG(3,(THIS_FILE, "Can not hold call %d while it is hanging up",
                  call_id));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    if (pjsua_call_media_is_changing(call)) {
        PJ_LOG(1,(THIS_FILE, "Unable to hold call" ERR_MEDIA_CHANGING));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    if (call->inv->state != PJSIP_INV_STATE_CONFIRMED) {
        PJ_LOG(3,(THIS_FILE, "Can not hold call that is not confirmed"));
        status = PJSIP_ESESSIONSTATE;
        goto on_return;
    }

    if (pjsua_call_media_is_app_managed(call)) {
        PJ_LOG(3,(THIS_FILE, "Application SDP is required to hold call"));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    /* As for a re-INVITE, see prepare_call_offer() */
    if (pjsua_call_offer_pending(call)) {
        PJ_LOG(3,(THIS_FILE, "Can not hold call while another offer is "
                             "pending"));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    /* We may need to re-initialize media before creating SDP */
    if (call->med_prov_cnt == 0) {
        status = apply_call_setting(call, &call->opt, NULL);
        if (status != PJ_SUCCESS)
            goto on_return;
    }

    status = create_sdp_of_call_hold(call, &sdp);
    if (status != PJ_SUCCESS)
        goto on_return;

    if ((options & PJSUA_CALL_UPDATE_CONTACT) &&
        pjsua_acc_is_valid(call->acc_id))
    {
        call_update_contact(call, &new_contact);
    }

    if ((options & PJSUA_CALL_UPDATE_VIA) &&
        pjsua_acc_is_valid(call->acc_id))
    {
        dlg_set_via(call->inv->dlg, &pjsua_var.acc[call->acc_id]);
    }

    if ((call->opt.flag & PJSUA_CALL_UPDATE_TARGET) &&
        msg_data && msg_data->target_uri.slen)
    {
        status = dlg_set_target(dlg, &msg_data->target_uri);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to set new target", status);
            goto on_return;
        }
    }

    /* Create re-INVITE with new offer */
    old_state = call->inv->neg ? pjmedia_sdp_neg_get_state(call->inv->neg) :
                                 PJMEDIA_SDP_NEG_STATE_NULL;
    status = pjsip_inv_reinvite( call->inv, new_contact, sdp, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create re-INVITE", status);
        goto on_return;
    }

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the request */
    status = pjsua_call_send_offer(call, tdata, old_state);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send re-INVITE", status);
        goto on_return;
    }

    /* Set flag that local put the call on hold */
    call->local_hold = PJ_TRUE;

    /* Clear unhold flag */
    call->opt.flag &= ~PJSUA_CALL_UNHOLD;

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Send re-INVITE (to release hold).
 */
PJ_DEF(pj_status_t) pjsua_call_reinvite( pjsua_call_id call_id,
                                         unsigned options,
                                         const pjsua_msg_data *msg_data)
{
    pjsua_call *call;
    pjsua_call_setting opt;
    pjsip_dialog *dlg = NULL;
    pj_status_t status;

    status = acquire_call("pjsua_call_reinvite()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (call->hanging_up) {
        PJ_LOG(3,(THIS_FILE,
                  "Can not re-INVITE call %d while it is hanging up",
                  call_id));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    opt = call->opt;
    opt.flag = options;
    status = pjsua_call_reinvite2(call_id, &opt, msg_data);

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    return status;
}


/*
 * Send re-INVITE (to release hold).
 */
PJ_DEF(pj_status_t) pjsua_call_reinvite2(pjsua_call_id call_id,
                                         const pjsua_call_setting *opt,
                                         const pjsua_msg_data *msg_data)
{
    pjsua_call_op_param param;

    pjsua_call_op_param_default(&param);
    param.opt = opt;
    param.msg_data = msg_data;
    return pjsua_call_reinvite3(call_id, &param);
}


static void cancel_created_local_offer(pjsua_call *call,
                                       pjmedia_sdp_neg_state old_state)
{
    pj_status_t status;

    if (!call->inv || !call->inv->neg ||
        old_state == PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER ||
        pjmedia_sdp_neg_get_state(call->inv->neg) !=
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
    {
        return;
    }

    status = pjmedia_sdp_neg_cancel_offer(call->inv->neg);
    if (status != PJ_SUCCESS) {
        PJ_PERROR(3,(THIS_FILE, status,
                     "Unable to cancel failed local SDP offer"));
    }
}

/* Restore the hold state, video count and media from before our failed offer */
static void call_offer_failed(pjsua_call *call, int reason)
{
    if (call->local_hold != call->offer_hold) {
        PJ_LOG(3,(THIS_FILE, call->offer_hold ?
                  "Error releasing hold on call %d (reason=%d)" :
                  "Error putting call %d on hold (reason=%d)",
                  call->index, reason));
        call->local_hold = call->offer_hold;
    }
    call->opt.vid_cnt = call->offer_vid_cnt;
    pjsua_media_prov_revert(call->index);
    call->offer_sent = PJ_FALSE;
}

/* Our offer has failed once the negotiator no longer waits for its answer */
static void call_check_offer(pjsua_call *call, int reason)
{
    if (call->offer_sent &&
        (!call->inv->neg ||
         pjmedia_sdp_neg_get_state(call->inv->neg) !=
             PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER))
    {
        call_offer_failed(call, reason);
    }
}

pj_status_t pjsua_call_send_offer(pjsua_call *call, pjsip_tx_data *tdata,
                                  pjmedia_sdp_neg_state old_state)
{
    pj_bool_t first = PJ_FALSE;
    pj_status_t status;

    if (!call->offer_sent && pjsip_tdata_get_sdp_info(tdata)->sdp) {
        call->offer_sent = PJ_TRUE;
        call->offer_hold = call->local_hold;
        call->offer_vid_cnt = call->opt.vid_cnt;
        first = PJ_TRUE;
    }

    status = pjsip_inv_send_msg(call->inv, tdata);
    if (status != PJ_SUCCESS) {
        cancel_created_local_offer(call, old_state);

        /* A send failure may have ended the call or the offer already */
        if (first && call->inv && call->offer_sent)
            call_offer_failed(call, 0);
    }
    return status;
}

static void rollback_failed_call_operation(pjsua_call *call,
                                           pjmedia_sdp_neg_state old_state,
                                           const pjsua_call_setting *old_opt)
{
    cancel_created_local_offer(call, old_state);
    call->opt = *old_opt;
}

static pj_status_t create_unsupplied_offer(
                                      pjsua_call *call,
                                      const pjmedia_sdp_session **offer,
                                      pjmedia_sdp_session **generated_offer)
{
    pj_status_t status;

    *offer = NULL;
    *generated_offer = NULL;

    if (pjsua_call_media_is_app_managed(call)) {
        if (call->opt.flag & PJSUA_CALL_NO_SDP_OFFER)
            return PJ_SUCCESS;
        if (!call->inv->neg)
            return PJ_EINVALIDOP;
        if (pjmedia_sdp_neg_get_state(call->inv->neg) ==
            PJMEDIA_SDP_NEG_STATE_LOCAL_OFFER)
        {
            return pjmedia_sdp_neg_get_neg_local(call->inv->neg, offer);
        }
        return pjmedia_sdp_neg_get_active_local(call->inv->neg, offer);
    }

    if (call->local_hold &&
        (call->opt.flag & PJSUA_CALL_UNHOLD) == 0)
    {
        status = create_sdp_of_call_hold(call, generated_offer);
    } else if ((call->opt.flag & PJSUA_CALL_NO_SDP_OFFER) == 0) {
        status = pjsua_media_channel_create_sdp(call->index,
                                                call->inv->pool_prov,
                                                NULL, generated_offer, NULL);
    } else {
        return PJ_SUCCESS;
    }

    if (status == PJ_SUCCESS)
        *offer = *generated_offer;
    return status;
}


static pj_status_t prepare_call_offer(pjsua_call *call,
                                      const pjsua_call_setting *opt,
                                      const pjmedia_sdp_session **sdp,
                                      pjsua_call_setting *old_opt,
                                      pjmedia_sdp_neg_state *old_neg_state)
{
    pjmedia_sdp_session *generated_sdp = NULL;
    pj_status_t status;

    if (*sdp && !call->inv->neg) {
        PJ_LOG(3,(THIS_FILE, "Can not set a new SDP offer before the initial "
                            "offer/answer negotiation"));
        return PJ_EINVALIDOP;
    }
    /* Also for an offer pjsua creates, or new media: the answer to the
     * pending offer could arrive while the sync ICE wait has released the
     * dialog, and update the media being initialized.
     */
    if ((*sdp ||
         (!pjsua_call_media_is_app_managed(call) &&
          (!opt || (opt->flag & PJSUA_CALL_NO_SDP_OFFER) == 0 ||
           (opt->flag & PJSUA_CALL_REINIT_MEDIA) ||
           (call->inv->state == PJSIP_INV_STATE_CONFIRMED &&
            (opt->aud_cnt != call->opt.aud_cnt ||
             opt->vid_cnt != call->opt.vid_cnt ||
             opt->txt_cnt != call->opt.txt_cnt))))) &&
        pjsua_call_offer_pending(call))
    {
        PJ_LOG(3,(THIS_FILE, "Can not set a new SDP offer while another "
                            "offer is pending"));
        return PJ_EINVALIDOP;
    }
    if (*sdp && opt && (opt->flag & PJSUA_CALL_NO_SDP_OFFER))
        return PJ_EINVAL;
    status = validate_managed_sdp(
                    (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) != 0,
                    *sdp, NULL);
    if (status != PJ_SUCCESS)
        return status;

    *old_opt = call->opt;
    status = apply_call_setting(call, opt, NULL);
    if (status != PJ_SUCCESS) {
        if (status != PJ_ECANCELLED)
            pjsua_perror(THIS_FILE, "Failed to apply call setting", status);
        return status;
    }
    *old_neg_state = call->inv->neg ?
        pjmedia_sdp_neg_get_state(call->inv->neg) : PJMEDIA_SDP_NEG_STATE_NULL;
    if (!*sdp)
        status = create_unsupplied_offer(call, sdp, &generated_sdp);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create SDP offer", status);
        rollback_failed_call_operation(call, *old_neg_state, old_opt);
    }
    return status;
}

/*
 * Send re-INVITE with an optional application-supplied SDP offer.
 */
PJ_DEF(pj_status_t) pjsua_call_reinvite3(
                                         pjsua_call_id call_id,
                                         const pjsua_call_op_param *param)
{
    const pjsua_call_setting *opt = param ? param->opt : NULL;
    const pjmedia_sdp_session *offer = param ? param->sdp : NULL;
    const pjsua_msg_data *msg_data = param ? param->msg_data : NULL;
    const pjmedia_sdp_session *sdp = offer;
    pj_str_t *new_contact = NULL;
    pjsip_tx_data *tdata;
    pjsua_call *call;
    pjsua_call_setting old_opt;
    pjsip_dialog *dlg = NULL;
    pjmedia_sdp_neg_state old_neg_state = PJMEDIA_SDP_NEG_STATE_NULL;
    pj_status_t status;


    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Sending re-INVITE on call %d", call_id));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_reinvite3()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (call->hanging_up) {
        PJ_LOG(3,(THIS_FILE,
                  "Can not re-INVITE call %d while it is hanging up",
                  call_id));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    if (pjsua_call_media_is_changing(call)) {
        PJ_LOG(1,(THIS_FILE, "Unable to reinvite" ERR_MEDIA_CHANGING));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    if (call->inv->state != PJSIP_INV_STATE_CONFIRMED) {
        PJ_LOG(3,(THIS_FILE, "Can not re-INVITE call that is not confirmed"));
        status = PJSIP_ESESSIONSTATE;
        goto on_return;
    }

    status = prepare_call_offer(call, opt, &sdp, &old_opt, &old_neg_state);
    if (status != PJ_SUCCESS)
        goto on_return;

    if ((call->opt.flag & PJSUA_CALL_UPDATE_CONTACT) &&
            pjsua_acc_is_valid(call->acc_id))
    {
        call_update_contact(call, &new_contact);
    }

    if ((call->opt.flag & PJSUA_CALL_UPDATE_VIA) &&
        pjsua_acc_is_valid(call->acc_id))
    {
        dlg_set_via(call->inv->dlg, &pjsua_var.acc[call->acc_id]);
    }

    if ((call->opt.flag & PJSUA_CALL_UPDATE_TARGET) &&
        msg_data && msg_data->target_uri.slen)
    {
        status = dlg_set_target(dlg, &msg_data->target_uri);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to set new target", status);
            goto on_error;
        }
    }

    /* Create re-INVITE with new offer */
    status = pjsip_inv_reinvite( call->inv, new_contact, sdp, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create re-INVITE", status);
        goto on_error;
    }

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the request */
    status = pjsua_call_send_offer(call, tdata, old_neg_state);
    if (status == PJ_SUCCESS &&
        ((call->opt.flag & PJSUA_CALL_UNHOLD) &&
         (call->opt.flag & PJSUA_CALL_NO_SDP_OFFER) == 0))
    {
        call->local_hold = PJ_FALSE;
    } else if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send re-INVITE", status);
        goto on_error;
    }
    goto on_return;

on_error:
    rollback_failed_call_operation(call, old_neg_state, &old_opt);
on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Set/replace/clear the call's local SDP directly, bypassing pjsua's own SDP
 * generation (on_call_sdp_created()).
 */
PJ_DEF(pj_status_t) pjsua_call_set_sdp(pjsua_call_id call_id,
                                       const pjmedia_sdp_session *sdp)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    PJ_LOG(4,(THIS_FILE, "%s local SDP on call %d",
                        sdp ? "Setting" : "Cancelling", call_id));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_set_sdp()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (!call->inv) {
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    status = validate_managed_sdp(
                    (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) != 0,
                    sdp, call->inv);
    if (status != PJ_SUCCESS)
        goto on_return;

    status = pjsip_inv_set_local_sdp(call->inv, sdp);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to set local SDP", status);
        goto on_return;
    }

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Send UPDATE request.
 */
PJ_DEF(pj_status_t) pjsua_call_update( pjsua_call_id call_id,
                                       unsigned options,
                                       const pjsua_msg_data *msg_data)
{
    pjsua_call *call;
    pjsua_call_setting opt;
    pjsip_dialog *dlg = NULL;
    pj_status_t status;

    status = acquire_call("pjsua_call_update()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (call->hanging_up) {
        PJ_LOG(3,(THIS_FILE,
                  "Can not send UPDATE on call %d while it is hanging up",
                  call_id));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    opt = call->opt;
    opt.flag = options;
    status = pjsua_call_update2(call_id, &opt, msg_data);

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    return status;
}


/*
 * Send UPDATE request.
 */
PJ_DEF(pj_status_t) pjsua_call_update2(pjsua_call_id call_id,
                                       const pjsua_call_setting *opt,
                                       const pjsua_msg_data *msg_data)
{
    pjsua_call_op_param param;

    pjsua_call_op_param_default(&param);
    param.opt = opt;
    param.msg_data = msg_data;
    return pjsua_call_update3(call_id, &param);
}


/*
 * Send UPDATE with an optional application-supplied SDP offer.
 */
PJ_DEF(pj_status_t) pjsua_call_update3(
                                       pjsua_call_id call_id,
                                       const pjsua_call_op_param *param)
{
    const pjsua_call_setting *opt = param ? param->opt : NULL;
    const pjmedia_sdp_session *offer = param ? param->sdp : NULL;
    const pjsua_msg_data *msg_data = param ? param->msg_data : NULL;
    const pjmedia_sdp_session *sdp = offer;
    pj_str_t *new_contact = NULL;
    pjsip_tx_data *tdata;
    pjsua_call *call;
    pjsua_call_setting old_opt;
    pjsip_dialog *dlg = NULL;
    pjmedia_sdp_neg_state old_neg_state = PJMEDIA_SDP_NEG_STATE_NULL;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Sending UPDATE on call %d", call_id));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_update3()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (call->hanging_up) {
        PJ_LOG(3,(THIS_FILE,
                  "Can not send UPDATE on call %d while it is hanging up",
                  call_id));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    /* UPDATE is sent within an early or confirmed dialog (RFC 3311) */
    if (dlg->state != PJSIP_DIALOG_STATE_ESTABLISHED) {
        PJ_LOG(3,(THIS_FILE,
                  "Can not send UPDATE on call %d before the dialog is "
                  "established", call_id));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    /* Don't check media changing if UPDATE is sent without SDP, unless a
     * media wait of the call is running (the sync ICE wait, or a polled
     * wait on this thread): the UPDATE would still initialize the media.
     */
    if (call->med_wait ||
        (pjsua_call_media_is_changing(call) &&
         (opt && opt->flag & PJSUA_CALL_NO_SDP_OFFER) == 0))
    {
        PJ_LOG(1,(THIS_FILE, "Unable to send UPDATE" ERR_MEDIA_CHANGING));
        status = PJ_EINVALIDOP;
        goto on_return;
    }

    status = prepare_call_offer(call, opt, &sdp, &old_opt, &old_neg_state);
    if (status != PJ_SUCCESS)
        goto on_return;

    if ((call->opt.flag & PJSUA_CALL_UPDATE_CONTACT) &&
            pjsua_acc_is_valid(call->acc_id))
    {
        call_update_contact(call, &new_contact);
    }

    if ((call->opt.flag & PJSUA_CALL_UPDATE_VIA) &&
        pjsua_acc_is_valid(call->acc_id))
    {
        dlg_set_via(call->inv->dlg, &pjsua_var.acc[call->acc_id]);
    }

    if ((call->opt.flag & PJSUA_CALL_UPDATE_TARGET) &&
        msg_data && msg_data->target_uri.slen)
    {
        status = dlg_set_target(dlg, &msg_data->target_uri);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to set new target", status);
            goto on_error;
        }
    }

    /* Create UPDATE with new offer */
    status = pjsip_inv_update(call->inv, new_contact, sdp, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create UPDATE request", status);
        goto on_error;
    }

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the request */
    status = pjsua_call_send_offer(call, tdata, old_neg_state);
    if (status == PJ_SUCCESS &&
        ((call->opt.flag & PJSUA_CALL_UNHOLD) &&
         (call->opt.flag & PJSUA_CALL_NO_SDP_OFFER) == 0))
    {
        call->local_hold = PJ_FALSE;
    } else if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send UPDATE request", status);
        goto on_error;
    }
    goto on_return;

on_error:
    rollback_failed_call_operation(call, old_neg_state, &old_opt);
on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Initiate call transfer to the specified address.
 */
PJ_DEF(pj_status_t) pjsua_call_xfer( pjsua_call_id call_id,
                                     const pj_str_t *dest,
                                     const pjsua_msg_data *msg_data)
{
    pjsip_evsub *sub;
    pjsip_tx_data *tdata;
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pjsip_generic_string_hdr *gs_hdr;
    const pj_str_t str_ref_by = { "Referred-By", 11 };
    struct pjsip_evsub_user xfer_cb;
    pj_status_t status;


    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls &&
                     dest, PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Transferring call %d to %.*s", call_id,
                         (int)dest->slen, dest->ptr));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_xfer()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Create xfer client subscription. */
    pj_bzero(&xfer_cb, sizeof(xfer_cb));
    xfer_cb.on_evsub_state = &xfer_client_on_evsub_state;

    status = pjsip_xfer_create_uac(call->inv->dlg, &xfer_cb, &sub);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create xfer", status);
        goto on_return;
    }

    /* Associate this call with the client subscription */
    pjsip_evsub_set_mod_data(sub, pjsua_var.mod.id, call);

    /*
     * Create REFER request.
     */
    status = pjsip_xfer_initiate(sub, dest, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create REFER request", status);
        goto on_return;
    }

    /* Add Referred-By header */
    gs_hdr = pjsip_generic_string_hdr_create(tdata->pool, &str_ref_by,
                                             &dlg->local.info_str);
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)gs_hdr);


    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send. */
    status = pjsip_xfer_send_request(sub, tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send REFER request", status);
        goto on_return;
    }

    /* For simplicity (that's what this program is intended to be!),
     * leave the original invite session as it is. More advanced application
     * may want to hold the INVITE, or terminate the invite, or whatever.
     */
on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;

}


/*
 * Initiate attended call transfer to the specified address.
 */
PJ_DEF(pj_status_t) pjsua_call_xfer_replaces( pjsua_call_id call_id,
                                              pjsua_call_id dest_call_id,
                                              unsigned options,
                                              const pjsua_msg_data *msg_data)
{
    pjsua_call *dest_call;
    pjsip_dialog *dest_dlg;
    char str_dest_buf[PJSIP_MAX_URL_SIZE*2];
    pj_str_t str_dest;
    int len;
    char call_id_dest_buf[PJSIP_MAX_URL_SIZE * 2];
    int call_id_len;
    char rtag_buf[PJSIP_MAX_URL_SIZE];
    int rtag_len;
    char ltag_buf[PJSIP_MAX_URL_SIZE];
    int ltag_len;
    pjsip_uri *uri;
    pj_status_t status;
    const pjsip_parser_const_t *pconst;


    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(dest_call_id>=0 &&
                      dest_call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Transferring call %d replacing with call %d",
                         call_id, dest_call_id));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_xfer_replaces()", dest_call_id,
                          &dest_call, &dest_dlg);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return status;
    }

    /*
     * Create REFER destination URI with Replaces field.
     */

    /* Make sure we have sufficient buffer's length. The Call-ID and the
     * tags, which may come from the remote party, can be longer once
     * escaped: that is checked below.
     */
    if (dest_dlg->remote.info_str.slen +
        dest_dlg->call_id->id.slen +
        dest_dlg->remote.info->tag.slen +
        dest_dlg->local.info->tag.slen + 32
        >= (long)sizeof(str_dest_buf))
    {
        status = PJSIP_EURITOOLONG;
        goto on_error;
    }

    /* Print URI */
    str_dest_buf[0] = '<';
    str_dest.slen = 1;

    uri = (pjsip_uri*) pjsip_uri_get_uri(dest_dlg->remote.info->uri);
    len = pjsip_uri_print(PJSIP_URI_IN_REQ_URI, uri,
                          str_dest_buf+1, sizeof(str_dest_buf)-1);
    if (len < 0) {
        status = PJSIP_EURITOOLONG;
        goto on_error;
    }

    str_dest.slen += len;
        
    /* This uses the the same scanner definition used for SIP parsing 
     * to escape the call-id in the refer.
     *
     * A common pattern for call-ids is: name@domain. The '@' character, 
     * when used in a URL parameter, throws off many SIP parsers. 
     * URL escape it based off of the allowed characters for header values.
    */
    pconst = pjsip_parser_const();      
    call_id_len = (int)pj_strncpy2_escape(call_id_dest_buf, &dest_dlg->call_id->id,
                                          PJ_ARRAY_SIZE(call_id_dest_buf),
                                          &pconst->pjsip_HDR_CHAR_SPEC_ESC);
    /* The tags too, e.g. a remote tag given as a quoted string */
    rtag_len = (int)pj_strncpy2_escape(rtag_buf, &dest_dlg->remote.info->tag,
                                       PJ_ARRAY_SIZE(rtag_buf),
                                       &pconst->pjsip_HDR_CHAR_SPEC_ESC);
    ltag_len = (int)pj_strncpy2_escape(ltag_buf, &dest_dlg->local.info->tag,
                                       PJ_ARRAY_SIZE(ltag_buf),
                                       &pconst->pjsip_HDR_CHAR_SPEC_ESC);
    if (call_id_len < 0 || rtag_len < 0 || ltag_len < 0) {
        status = PJSIP_EURITOOLONG;
        goto on_error;
    }

    /* Build the URI */
    len = pj_ansi_snprintf(str_dest_buf + str_dest.slen,
                           sizeof(str_dest_buf) - str_dest.slen,
                           "?%s"
                           "Replaces=%.*s"
                           "%%3Bto-tag%%3D%.*s"
                           "%%3Bfrom-tag%%3D%.*s>",
                           ((options&PJSUA_XFER_NO_REQUIRE_REPLACES) ?
                            "" : "Require=replaces&"),
                           call_id_len,
                           call_id_dest_buf,
                           rtag_len, rtag_buf,
                           ltag_len, ltag_buf);

    /* The output is truncated if len is the space left or more */
    if (len <= 0 || len >= (int)sizeof(str_dest_buf) - str_dest.slen) {
        status = PJSIP_EURITOOLONG;
        goto on_error;
    }

    str_dest.ptr = str_dest_buf;
    str_dest.slen += len;

    pjsip_dlg_dec_lock(dest_dlg);

    status = pjsua_call_xfer(call_id, &str_dest, msg_data);

    pj_log_pop_indent();
    return status;

on_error:
    pjsip_dlg_dec_lock(dest_dlg);
    pj_log_pop_indent();
    return status;
}

/*
 * Send DTMF digits to remote.
 */
PJ_DEF(pj_status_t) pjsua_call_send_dtmf(pjsua_call_id call_id,
                                       const pjsua_call_send_dtmf_param *param)
{
    pj_status_t status = PJ_EINVAL;    

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls &&
                     param, PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Call %d sending DTMF %.*s using %s method",
                       call_id, (int)param->digits.slen, param->digits.ptr,
                       get_dtmf_method_name(param->method)));

    if (param->method == PJSUA_DTMF_METHOD_RFC2833) {
        status = pjsua_call_dial_dtmf2(call_id, &param->digits, param->duration);
    } else if (param->method == PJSUA_DTMF_METHOD_SIP_INFO) {
        const pj_str_t SIP_INFO = pj_str("INFO");
        int i;

        for (i = 0; i < param->digits.slen; ++i) {
            char body[80];
            pjsua_msg_data msg_data_;

            pjsua_msg_data_init(&msg_data_);
            msg_data_.content_type = pj_str("application/dtmf-relay");

            pj_ansi_snprintf(body, sizeof(body),
                             "Signal=%c\r\n"
                             "Duration=%d",
                             param->digits.ptr[i], param->duration);
            msg_data_.msg_body = pj_str(body);

            status = pjsua_call_send_request(call_id, &SIP_INFO, &msg_data_);
        }
    }

    return status;
}

/**
 * Send instant messaging inside INVITE session.
 */
PJ_DEF(pj_status_t) pjsua_call_send_im( pjsua_call_id call_id,
                                        const pj_str_t *mime_type,
                                        const pj_str_t *content,
                                        const pjsua_msg_data *msg_data,
                                        void *user_data)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    const pj_str_t mime_text_plain = pj_str("text/plain");
    pjsip_media_type ctype;
    pjsua_im_data *im_data;
    pjsip_tx_data *tdata;
    pj_bool_t content_in_msg_data;
    pj_status_t status;

    content_in_msg_data = msg_data && (msg_data->msg_body.slen ||
                                       msg_data->multipart_ctype.type.slen);

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    
    /* Message body must be specified. */
    PJ_ASSERT_RETURN(content || content_in_msg_data, PJ_EINVAL);

    if (content) {
        PJ_LOG(4,(THIS_FILE, "Call %d sending %d bytes MESSAGE..",
                              call_id, (int)content->slen));
    } else {
        PJ_LOG(4,(THIS_FILE, "Call %d sending MESSAGE..",
                              call_id));
    }

    pj_log_push_indent();

    status = acquire_call("pjsua_call_send_im()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Create request message. */
    status = pjsip_dlg_create_request( call->inv->dlg, &pjsip_message_method,
                                       -1, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create MESSAGE request", status);
        goto on_return;
    }

    /* Add accept header. */
    pjsip_msg_add_hdr( tdata->msg,
                       (pjsip_hdr*)pjsua_im_create_accept(tdata->pool));

    /* Add message body, if content is set */
    if (content) {
        /* Set default media type if none is specified */
        if (mime_type == NULL) {
            mime_type = &mime_text_plain;
        }

        /* Parse MIME type */
        pjsua_parse_media_type(tdata->pool, mime_type, &ctype);

        /* Create "text/plain" message body. */
        tdata->msg->body = pjsip_msg_body_create( tdata->pool, &ctype.type,
                                                  &ctype.subtype, content);
        if (tdata->msg->body == NULL) {
            pjsua_perror(THIS_FILE, "Unable to create msg body", PJ_ENOMEM);
            pjsip_tx_data_dec_ref(tdata);
            goto on_return;
        }
    }

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Create IM data and attach to the request. */
    im_data = PJ_POOL_ZALLOC_T(tdata->pool, pjsua_im_data);
    im_data->acc_id = call->acc_id;
    im_data->call_id = call_id;
    im_data->to = call->inv->dlg->remote.info_str;
    if (content)
        pj_strdup_with_null(tdata->pool, &im_data->body, content);
    im_data->user_data = user_data;


    /* Send the request. */
    status = pjsip_dlg_send_request( call->inv->dlg, tdata,
                                     pjsua_var.mod.id, im_data);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send MESSAGE request", status);
        goto on_return;
    }

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Send IM typing indication inside INVITE session.
 */
PJ_DEF(pj_status_t) pjsua_call_send_typing_ind( pjsua_call_id call_id,
                                                pj_bool_t is_typing,
                                                const pjsua_msg_data*msg_data)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pjsip_tx_data *tdata;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Call %d sending typing indication..",
                          call_id));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_send_typing_ind", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Create request message. */
    status = pjsip_dlg_create_request( call->inv->dlg, &pjsip_message_method,
                                       -1, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create MESSAGE request", status);
        goto on_return;
    }

    /* Create "application/im-iscomposing+xml" msg body. */
    tdata->msg->body = pjsip_iscomposing_create_body(tdata->pool, is_typing,
                                                     NULL, NULL, -1);

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the request. */
    status = pjsip_dlg_send_request( call->inv->dlg, tdata, -1, NULL);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send MESSAGE request", status);
        goto on_return;
    }

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Send arbitrary request.
 */
PJ_DEF(pj_status_t) pjsua_call_send_request(pjsua_call_id call_id,
                                            const pj_str_t *method_str,
                                            const pjsua_msg_data *msg_data)
{
    pjsua_call *call;
    pjsip_dialog *dlg = NULL;
    pjsip_method method;
    pjsip_tx_data *tdata;
    pj_status_t status;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);

    PJ_LOG(4,(THIS_FILE, "Call %d sending %.*s request..",
                          call_id, (int)method_str->slen, method_str->ptr));
    pj_log_push_indent();

    status = acquire_call("pjsua_call_send_request", call_id, &call, &dlg);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Init method */
    pjsip_method_init_np(&method, (pj_str_t*)method_str);

    /* Create request message. */
    status = pjsip_dlg_create_request( call->inv->dlg, &method, -1, &tdata);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create request", status);
        goto on_return;
    }

    /* Add additional headers etc */
    pjsua_process_msg_data( tdata, msg_data);

    /* Send the request. */
    status = pjsip_dlg_send_request( call->inv->dlg, tdata, -1, NULL);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to send request", status);
        goto on_return;
    }

on_return:
    if (dlg) pjsip_dlg_dec_lock(dlg);
    pj_log_pop_indent();
    return status;
}


/*
 * Terminate all calls.
 */
PJ_DEF(void) pjsua_call_hangup_all(void)
{
    unsigned i;

    PJ_LOG(4,(THIS_FILE, "Hangup all calls.."));
    pj_log_push_indent();

    // This may deadlock, see https://github.com/pjsip/pjproject/issues/1305
    //PJSUA_LOCK();

    if (pjsua_var.calls) {
        for (i=0; i<pjsua_var.ua_cfg.max_calls; ++i) {
            if (pjsua_var.calls[i].inv)
                pjsua_call_hangup(i, 0, NULL, NULL);
        }
    }

    //PJSUA_UNLOCK();
    pj_log_pop_indent();
}


/* Timer callback to send re-INVITE/UPDATE to lock codec or ICE update */
static void reinv_timer_cb(pj_timer_heap_t *th, pj_timer_entry *entry)
{
    pjsua_call_id call_id = (pjsua_call_id)(pj_size_t)entry->user_data;
    pjsip_dialog *dlg;
    pjsua_call *call;
    pj_status_t status;

    PJ_UNUSED_ARG(th);

    pjsua_var.calls[call_id].reinv_timer.id = PJ_FALSE;

    pj_log_push_indent();

    status = acquire_call("reinv_timer_cb()", call_id, &call, &dlg);
    if (status != PJ_SUCCESS) {
        pj_log_pop_indent();
        return;
    }

    process_pending_reinvite(call);

    pjsip_dlg_dec_lock(dlg);

    pj_log_pop_indent();
}


/* Check if the specified format can be skipped in counting codecs */
static pj_bool_t is_non_av_fmt(const pjmedia_sdp_media *m,
                               const pj_str_t *fmt)
{
    const pj_str_t STR_TEL = {"telephone-event", 15};
    const pj_str_t STR_RED = {"red", 3};
    unsigned pt;

    pt = (unsigned)pj_strtoul(fmt);

    /* Check for comfort noise */
    if (pt == PJMEDIA_RTP_PT_CN)
        return PJ_TRUE;

    /* Dynamic PT, check the format name */
    if (pt >= 96) {
        pjmedia_sdp_attr *a;
        pjmedia_sdp_rtpmap rtpmap;

        /* Get the format name */
        a = pjmedia_sdp_attr_find2(m->attr_count, m->attr, "rtpmap", fmt);
        if (a && pjmedia_sdp_attr_get_rtpmap(a, &rtpmap)==PJ_SUCCESS) {
            /* Check for telephone-event and redundancy*/
            if (pj_stricmp(&rtpmap.enc_name, &STR_TEL)==0 ||
                pj_stricmp(&rtpmap.enc_name, &STR_RED)==0)
            {
                return PJ_TRUE;
            }
        } else {
            /* Invalid SDP, should not reach here */
            pj_assert(!"SDP should have been validated!");
            return PJ_TRUE;
        }
    }

    return PJ_FALSE;
}


/* Schedule check for the need of re-INVITE/UPDATE after media update, cases:
 * - lock codec if remote answerer has given us more than one codecs
 * - update ICE default transport address if it has changed after ICE
 *   connectivity check.
 */
void pjsua_call_schedule_reinvite_check(pjsua_call *call, unsigned delay_ms)
{
    pj_time_val delay;

    /* Stop reinvite timer, if it is active */
    if (call->reinv_timer.id)
        pjsua_cancel_timer(&call->reinv_timer);

    delay.sec = 0;
    delay.msec = delay_ms;
    pj_time_val_normalize(&delay);
    call->reinv_timer.id = PJ_TRUE;
    pjsua_schedule_timer(&call->reinv_timer, &delay);
}


/* Check if lock codec is needed */
static pj_bool_t check_lock_codec(pjsua_call *call)
{
    const pjmedia_sdp_session *local_sdp, *remote_sdp;
    pj_bool_t has_mult_fmt = PJ_FALSE;
    unsigned i;
    pj_status_t status;

    /* Check if lock codec is disabled */
    if (!pjsua_var.acc[call->acc_id].cfg.lock_codec)
        return PJ_FALSE;

    /* Check lock codec retry count */
    if (call->lock_codec.retry_cnt >= LOCK_CODEC_MAX_RETRY)
        return PJ_FALSE;

    /* Check if we are the answerer, we shouldn't need to lock codec */
    if (!call->inv->neg || !pjmedia_sdp_neg_was_answer_remote(call->inv->neg))
        return PJ_FALSE;

    /* Check if remote answerer has given us more than one codecs. */
    status = pjmedia_sdp_neg_get_active_local(call->inv->neg, &local_sdp);
    if (status != PJ_SUCCESS)
        return PJ_FALSE;
    status = pjmedia_sdp_neg_get_active_remote(call->inv->neg, &remote_sdp);
    if (status != PJ_SUCCESS)
        return PJ_FALSE;

    for (i = 0; i < call->med_cnt && !has_mult_fmt; ++i) {
        pjsua_call_media *call_med = &call->media[i];
        const pjmedia_sdp_media *rem_m, *loc_m;
        unsigned codec_cnt = 0;
        unsigned j;

        /* Skip this if the media is inactive or error */
        if (call_med->state == PJSUA_CALL_MEDIA_NONE ||
            call_med->state == PJSUA_CALL_MEDIA_ERROR ||
            call_med->dir == PJMEDIA_DIR_NONE)
        {
            continue;
        }

        /* App-managed local and remote SDP counts may differ. */
        if (i >= remote_sdp->media_count || i >= local_sdp->media_count)
            continue;

        rem_m = remote_sdp->media[i];
        loc_m = local_sdp->media[i];

        /* Verify that media must be active. */
        pj_assert(loc_m->desc.port && rem_m->desc.port);
        PJ_UNUSED_ARG(loc_m);

        /* Count the formats in the answer. */
        for (j=0; j<rem_m->desc.fmt_count && codec_cnt <= 1; ++j) {
            if (!is_non_av_fmt(rem_m, &rem_m->desc.fmt[j]) && ++codec_cnt > 1)
                has_mult_fmt = PJ_TRUE;
        }
    }

    /* Reset retry count when remote answer has one codec */
    if (!has_mult_fmt)
        call->lock_codec.retry_cnt = 0;

    return has_mult_fmt;
}

/* Check if ICE setup is complete and if it needs to send reinvite */
static pj_bool_t check_ice_complete(pjsua_call *call, pj_bool_t *need_reinv)
{
    pj_bool_t ice_need_reinv = PJ_FALSE;
    pj_bool_t ice_complete = PJ_TRUE;
    unsigned i;

    /* Check if ICE setup is complete and if it needs reinvite */
    for (i = 0; i < call->med_cnt; ++i) {
        pjsua_call_media *call_med = &call->media[i];
        pjmedia_transport_info tpinfo;
        pjmedia_ice_transport_info *ice_info;

        if (call_med->tp_st == PJSUA_MED_TP_NULL ||
            call_med->tp_st == PJSUA_MED_TP_DISABLED ||
            call_med->state == PJSUA_CALL_MEDIA_ERROR)
        {
            continue;
        }

        pjmedia_transport_info_init(&tpinfo);
        pjmedia_transport_get_info(call_med->tp, &tpinfo);
        ice_info = (pjmedia_ice_transport_info*)
                   pjmedia_transport_info_get_spc_info(
                                        &tpinfo, PJMEDIA_TRANSPORT_TYPE_ICE);

        /* Check if ICE is active */
        if (!ice_info || !ice_info->active)
            continue;

        /* Check if ICE setup not completed yet */
        if (ice_info->sess_state < PJ_ICE_STRANS_STATE_RUNNING) {
            ice_complete = PJ_FALSE;
            break;
        }

        /* Check if ICE needs to send reinvite */
        if (!ice_need_reinv &&
            ice_info->sess_state == PJ_ICE_STRANS_STATE_RUNNING &&
            ice_info->role == PJ_ICE_SESS_ROLE_CONTROLLING)
        {
            pjsua_ice_config *cfg=&pjsua_var.acc[call->acc_id].cfg.ice_cfg;
            if ((cfg->ice_always_update && !call->reinv_ice_sent) ||
                pj_sockaddr_cmp(&tpinfo.sock_info.rtp_addr_name,
                                &call_med->rtp_addr))
            {
                ice_need_reinv = PJ_TRUE;
            }
        }
    }

    if (ice_complete && need_reinv)
        *need_reinv = ice_need_reinv;

    return ice_complete;
}

/* Check and send reinvite for lock codec and ICE update */
static pj_status_t process_pending_reinvite(pjsua_call *call)
{
    const pj_str_t ST_UPDATE = {"UPDATE", 6};
    pj_pool_t *pool = call->inv->pool_prov;
    pjsip_inv_session *inv = call->inv;
    pj_bool_t ice_need_reinv;
    pj_bool_t ice_completed;
    pj_bool_t need_lock_codec;
    pj_bool_t rem_can_update;
    pjmedia_sdp_session *new_offer;
    pjsip_tx_data *tdata;
    unsigned i;
    pj_status_t status;

    /* Verify if another SDP negotiation is in progress, e.g: session timer
     * or another re-INVITE.
     */
    if (inv==NULL || inv->neg==NULL ||
        pjmedia_sdp_neg_get_state(inv->neg)!=PJMEDIA_SDP_NEG_STATE_DONE)
    {
        return PJMEDIA_SDPNEG_EINSTATE;
    }

    /* Nor while a media init waits for ICE with the dialog released: the
     * offer would be built from the media being initialized.
     */
    if (pjsua_call_media_is_changing(call)) {
        pjsua_call_schedule_reinvite_check(call, LOCK_CODEC_RETRY_INTERVAL);
        return PJ_EPENDING;
    }

    /* Don't do this if call is disconnecting! */
    if (inv->state > PJSIP_INV_STATE_CONFIRMED || inv->cause >= 200)
    {
        return PJ_EINVALIDOP;
    }

    /* Nothing can be sent before the dialog is established, e.g. after a
     * provisional response without To tag, so wait for CONFIRMED.
     */
    if (inv->dlg->state != PJSIP_DIALOG_STATE_ESTABLISHED) {
        call->reinv_pending = PJ_TRUE;
        return PJ_EPENDING;
    }

    /* Wait for CONFIRMED too when the ACK has not been sent or received,
     * a re-INVITE is not allowed yet.
     */
    if (inv->state == PJSIP_INV_STATE_CONNECTING) {
        call->reinv_pending = PJ_TRUE;
        return PJ_EPENDING;
    }

    if (inv->state == PJSIP_INV_STATE_EARLY) {
        if (pjsip_dlg_remote_has_cap(inv->dlg, PJSIP_H_ALLOW, NULL,
                &ST_UPDATE) == PJSIP_DIALOG_CAP_SUPPORTED &&
            inv->sdp_done_early_rel &&
            !PJSUA_LOCK_CODEC_DONT_USE_UPDATE)
        {
            /* Yes, remote supports UPDATE and SDP negotiation was done
             * using reliable provisional responses. We can proceed.
             */
        } else {
            call->reinv_pending = PJ_TRUE;
            return PJ_EPENDING;
        }
    }

    /* Check if ICE setup is complete and if it needs reinvite */
    ice_completed = check_ice_complete(call, &ice_need_reinv);
    if (!ice_completed)
        return PJ_EPENDING;

    /* Check if we need to lock codec */
    need_lock_codec = check_lock_codec(call);

    /* Check if reinvite is really needed */
    if (!need_lock_codec && !ice_need_reinv)
        return PJ_SUCCESS;


    /* Okay! So we need to send re-INVITE/UPDATE */

    /* Check if remote support UPDATE */
    rem_can_update = !PJSUA_LOCK_CODEC_DONT_USE_UPDATE &&
                     pjsip_dlg_remote_has_cap(inv->dlg, PJSIP_H_ALLOW, NULL,
                                              &ST_UPDATE) ==
                                                PJSIP_DIALOG_CAP_SUPPORTED;

    /* Logging stuff */
    {
        const char *ST_ICE_UPDATE = "ICE transport address after "
                                    "ICE negotiation";
        const char *ST_LOCK_CODEC = "media session to use only one codec";
        PJ_LOG(4,(THIS_FILE, "Call %d sending %s for updating %s%s%s",
                  call->index,
                  (rem_can_update? "UPDATE" : "re-INVITE"),
                  (ice_need_reinv? ST_ICE_UPDATE : ST_LOCK_CODEC),
                  (ice_need_reinv && need_lock_codec? " and " : ""),
                  (ice_need_reinv && need_lock_codec? ST_LOCK_CODEC : "")
                  ));
    }

    /* Clear reinit media flag. Should we also cleanup other flags here? */
    call->opt.flag &= ~PJSUA_CALL_REINIT_MEDIA;

    /* Generate SDP re-offer */
    status = pjsua_media_channel_create_sdp(call->index, pool, NULL,
                                            &new_offer, NULL);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create local SDP", status);
        return status;
    }

    /* Update the new offer so it contains only a codec. Note that
     * SDP nego has removed unmatched codecs from the offer and the codec
     * order in the offer has been matched to the answer, so we'll override
     * the codecs in the just generated SDP with the ones from the active
     * local SDP and leave just one codec for the next SDP re-offer.
     */
    if (need_lock_codec) {
        const pjmedia_sdp_session *ref_sdp;

        /* Get local active SDP as reference */
        status = pjmedia_sdp_neg_get_active_local(call->inv->neg, &ref_sdp);
        if (status != PJ_SUCCESS)
            return status;

        /* Verify media count. Note that remote may add/remove media line
         * in the answer. When answer has less media, it must have been
         * handled by pjsua_media_channel_update() as disabled media.
         * When answer has more media, it must have been ignored (treated
         * as non-exist) anywhere. Local media count should not be updated
         * at this point, as modifying media count operation (i.e: reinvite,
         * update, vid_set_strm) is currently blocking, protected with
         * dialog mutex, and eventually reset SDP nego state to LOCAL OFFER.
         */
        if (call->med_cnt != ref_sdp->media_count ||
            ref_sdp->media_count != new_offer->media_count)
        {
            /* Anyway, just in case, let's just return error */
            return PJMEDIA_SDPNEG_EINSTATE;
        }

        for (i = 0; i < call->med_cnt; ++i) {
            unsigned j, codec_cnt = 0;
            const pjmedia_sdp_media *ref_m = ref_sdp->media[i];
            pjmedia_sdp_media *m = new_offer->media[i];
            pjsua_call_media *call_med = &call->media[i];

            /* Verify if media is deactivated */
            if (call_med->state == PJSUA_CALL_MEDIA_NONE ||
                call_med->state == PJSUA_CALL_MEDIA_ERROR ||
                call_med->dir == PJMEDIA_DIR_NONE)
            {
                continue;
            }

            /* Reset formats */
            m->desc.fmt_count = 0;
            pjmedia_sdp_attr_remove_all(&m->attr_count, m->attr, "rtpmap");
            pjmedia_sdp_attr_remove_all(&m->attr_count, m->attr, "fmtp");

            /* Copy only the first format + any non-AV formats from
             * the active local SDP.
             */
            for (j = 0; j < ref_m->desc.fmt_count; ++j) {
                const pj_str_t *fmt = &ref_m->desc.fmt[j];

                if (is_non_av_fmt(ref_m, fmt) || (++codec_cnt == 1)) {
                    pjmedia_sdp_attr *a;

                    m->desc.fmt[m->desc.fmt_count++] = *fmt;
                    a = pjmedia_sdp_attr_find2(ref_m->attr_count, ref_m->attr,
                                               "rtpmap", fmt);
                    if (a) {
                        pjmedia_sdp_attr_add(&m->attr_count, m->attr,
                                             pjmedia_sdp_attr_clone(pool, a));
                    }
                    a = pjmedia_sdp_attr_find2(ref_m->attr_count, ref_m->attr,
                                               "fmtp", fmt);
                    if (a) {
                        pjmedia_sdp_attr_add(&m->attr_count, m->attr,
                                             pjmedia_sdp_attr_clone(pool, a));
                    }
                }
            }
        }
    }

    /* Put back original direction and "c=0.0.0.0" line */
    {
        const pjmedia_sdp_session *cur_sdp;

        /* Get local active SDP */
        status = pjmedia_sdp_neg_get_active_local(call->inv->neg, &cur_sdp);
        if (status != PJ_SUCCESS)
            return status;

        /* Make sure media count has not been changed */
        if (call->med_cnt != cur_sdp->media_count)
            return PJMEDIA_SDPNEG_EINSTATE;

        for (i = 0; i < call->med_cnt; ++i) {
            const pjmedia_sdp_media *m = cur_sdp->media[i];
            pjmedia_sdp_media *new_m = new_offer->media[i];
            pjsua_call_media *call_med = &call->media[i];
            pjmedia_sdp_attr *a = NULL;

            /* Update direction to the current dir */
            pjmedia_sdp_media_remove_all_attr(new_m, "sendrecv");
            pjmedia_sdp_media_remove_all_attr(new_m, "sendonly");
            pjmedia_sdp_media_remove_all_attr(new_m, "recvonly");
            pjmedia_sdp_media_remove_all_attr(new_m, "inactive");

            if (call_med->dir == PJMEDIA_DIR_ENCODING_DECODING) {
                a = pjmedia_sdp_attr_create(pool, "sendrecv", NULL);
            } else if (call_med->dir == PJMEDIA_DIR_ENCODING) {
                a = pjmedia_sdp_attr_create(pool, "sendonly", NULL);
            } else if (call_med->dir == PJMEDIA_DIR_DECODING) {
                a = pjmedia_sdp_attr_create(pool, "recvonly", NULL);
            } else {
                const pjmedia_sdp_conn *conn;
                a = pjmedia_sdp_attr_create(pool, "inactive", NULL);

                /* Also check if the original c= line address is zero */
                conn = m->conn;
                if (!conn)
                    conn = cur_sdp->conn;
                if (conn && (pj_strcmp2(&conn->addr, "0.0.0.0")==0 ||
                             pj_strcmp2(&conn->addr, "0")==0))
                {
                    if (!new_m->conn) {
                        new_m->conn = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_conn);
                    }

                    if (pj_strcmp2(&new_m->conn->addr, "0.0.0.0")) {
                        new_m->conn->net_type = pj_str("IN");
                        new_m->conn->addr_type = pj_str("IP4");
                        new_m->conn->addr = pj_str("0.0.0.0");
                    }
                }
            }

            pj_assert(a);
            pjmedia_sdp_media_add_attr(new_m, a);
        }
    }


    if (rem_can_update) {
        status = pjsip_inv_update(inv, NULL, new_offer, &tdata);
    } else {
        status = pjsip_inv_reinvite(inv, NULL, new_offer, &tdata);
    }

    if (status==PJ_EINVALIDOP &&
        ++call->lock_codec.retry_cnt < LOCK_CODEC_MAX_RETRY)
    {
        /* Ups, let's reschedule again */
        pjsua_call_schedule_reinvite_check(call, LOCK_CODEC_RETRY_INTERVAL);
        return PJ_SUCCESS;
    } else if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error creating UPDATE/re-INVITE",
                     status);
        return status;
    }

    /* Send the UPDATE/re-INVITE request */
    status = pjsua_call_send_offer(call, tdata, PJMEDIA_SDP_NEG_STATE_DONE);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Error sending UPDATE/re-INVITE",
                     status);
        return status;
    }

    /* Update flags */
    if (ice_need_reinv)
        call->reinv_ice_sent = PJ_TRUE;
    if (need_lock_codec)
        ++call->lock_codec.retry_cnt;

    return PJ_SUCCESS;
}


static void trickle_ice_retrans_18x(pj_timer_heap_t *th,
                                    struct pj_timer_entry *te)
{
    pjsua_call_id call_id = (pjsua_call_id)(pj_size_t)te->user_data;
    pjsua_call *call;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata = NULL;
    pj_time_val delay;

    PJ_UNUSED_ARG(th);

    if (acquire_call("trickle_ice_retrans_18x()", call_id, &call,
                     &dlg) != PJ_SUCCESS)
    {
        return;
    }

    /* While waiting for the lock, the call may have ended (and its slot
     * may have been reused) or the timer may have been rescheduled.
     */
    if (!call->trickle_ice.enabled || pj_timer_entry_running(te))
        goto on_return;

    /* If trickling has been started or dialog has been established on
     * both sides, stop 18x retransmission.
     */
    if (call->trickle_ice.trickling >= PJSUA_OP_STATE_RUNNING ||
        call->trickle_ice.remote_dlg_est)
    {
        goto on_return;
    }

    /* Make sure last tdata is 18x response */
    if (call->inv->invite_tsx)
        tdata = call->inv->invite_tsx->last_tx;
    if (!tdata || tdata->msg->type != PJSIP_RESPONSE_MSG ||
        tdata->msg->line.status.code/10 != 18)
    {
        goto on_return;
    }

    /* Retransmit 18x */
    ++call->trickle_ice.retrans18x_count;
    PJ_LOG(4,(THIS_FILE,
              "Call %d: ICE trickle retransmitting 18x (retrans #%d)",
              call->index, call->trickle_ice.retrans18x_count));

    pjsip_tx_data_add_ref(tdata);
    pjsip_tsx_retransmit_no_state(call->inv->invite_tsx, tdata);

    /* Schedule next retransmission */
    if (call->trickle_ice.retrans18x_count < 6) {
        pj_uint32_t tmp;
        tmp = (1 << call->trickle_ice.retrans18x_count) * pjsip_cfg()->tsx.t1;
        delay.sec = 0;
        delay.msec = tmp;
        pj_time_val_normalize(&delay);
    } else {
        delay.sec = 1;
        delay.msec = 500;
    }
    pjsua_schedule_timer(te, &delay);

on_return:
    pjsip_dlg_dec_lock(dlg);
}


static void trickle_ice_recv_sip_info(pjsua_call *call, pjsip_rx_data *rdata)
{
    pjsip_media_type med_type;
    pjsip_rdata_sdp_info *sdp_info;
    pj_status_t status;
    unsigned i, j, med_cnt;
    pj_bool_t use_med_prov;

    pjsip_media_type_init2(&med_type, "application", "trickle-ice-sdpfrag");

    /* Parse the SDP */
    sdp_info = pjsip_rdata_get_sdp_info2(rdata, &med_type);
    if (!sdp_info->sdp) {
        pj_status_t err = sdp_info->body.ptr? sdp_info->sdp_err:PJ_ENOTFOUND;
        pjsua_perror(THIS_FILE, "Failed to parse trickle ICE SDP in "
                                "incoming INFO", err);
        return;
    }

    PJSUA_LOCK();

    /* Retrieve the candidates from the SDP */
    use_med_prov = call->med_prov_cnt > call->med_cnt;
    med_cnt = use_med_prov? call->med_prov_cnt : call->med_cnt;
    for (i = 0; i < sdp_info->sdp->media_count; ++i) {
        pjmedia_transport *tp = NULL;
        pj_str_t mid, ufrag, pwd;
        unsigned cand_cnt = PJ_ICE_ST_MAX_CAND;
        pj_ice_sess_cand cand[PJ_ICE_ST_MAX_CAND];
        pj_bool_t end_of_cand;

        status = pjmedia_ice_trickle_decode_sdp(sdp_info->sdp, i, &mid,
                                                &ufrag, &pwd,
                                                &cand_cnt, cand,
                                                &end_of_cand);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Failed to retrive ICE candidates from "
                                    "SDP in incoming INFO", status);
            continue;
        }

        for (j = 0; j < med_cnt; ++j) {
            pjsua_call_media *cm = use_med_prov? &call->media_prov[j] :
                                                 &call->media[j];
            tp = cm->tp_orig;

            if (tp && tp->type == PJMEDIA_TRANSPORT_TYPE_ICE &&
                pj_strcmp(&cm->rem_mid, &mid) == 0)
            {
                break;
            }
        }

        if (j == med_cnt) {
            pjsua_perror(THIS_FILE, "Cannot add remote candidates from SDP in "
                         "incoming INFO because media ID (SDP a=mid) is not "
                         "recognized",
                         PJ_EIGNORED);
            continue;
        }

        /* Update ICE checklist */
        status = pjmedia_ice_trickle_update(tp, &ufrag, &pwd, cand_cnt, cand,
                                            end_of_cand);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Failed to update ICE checklist from "
                                    "incoming INFO", status);
        }
    }

    PJSUA_UNLOCK();
}


/* Retry the callback below, after it failed to lock the call. Without the
 * lock the timer entry of the call can't be scheduled, as it may be reset.
 */
static void trickle_ice_retry_sip_info(void *user_data)
{
    pjsua_call_id call_id = (pjsua_call_id)(pj_ssize_t)user_data;

    trickle_ice_send_sip_info(NULL,
                              &pjsua_var.calls[call_id].trickle_ice.timer);
}


static void trickle_ice_send_sip_info(pj_timer_heap_t *th,
                                      struct pj_timer_entry *te)
{
    pjsua_call_id call_id = (pjsua_call_id)(pj_size_t)te->user_data;
    pjsua_call *call;
    pjsip_dialog *dlg;
    pj_pool_t *tmp_pool = NULL;
    pj_bool_t all_end_of_cand, use_med_prov;
    pjmedia_sdp_session *sdp;
    unsigned i, med_cnt;
    pjsua_msg_data msg_data;
    pjsip_generic_string_hdr hdr1, hdr2;
    pj_status_t status = PJ_SUCCESS;
    pj_bool_t forced, need_send = PJ_FALSE;
    pj_sockaddr orig_addr;

    pj_str_t SIP_INFO           = {"INFO", 4};
    pj_str_t CONTENT_DISP_STR   = {"Content-Disposition", 19};
    pj_str_t INFO_PKG_STR       = {"Info-Package", 12};
    pj_str_t TRICKLE_ICE_STR    = {"trickle-ice", 11};

    PJ_UNUSED_ARG(th);

    /* The dialog lock keeps the ICE transports from being destroyed */
    status = acquire_call("trickle_ice_send_sip_info()", call_id, &call,
                          &dlg);
    if (status != PJ_SUCCESS) {
        if (status == PJ_ETIMEDOUT) {
            pjsua_schedule_timer2(&trickle_ice_retry_sip_info,
                                  (void*)(pj_ssize_t)call_id,
                                  PJSUA_TRICKLE_ICE_NEW_CAND_CHECK_INTERVAL);
        }
        return;
    }

    /* As in trickle_ice_retrans_18x(), things may have changed meanwhile */
    if (!call->trickle_ice.enabled ||
        call->trickle_ice.trickling != PJSUA_OP_STATE_RUNNING ||
        pj_timer_entry_running(te))
    {
        pjsip_dlg_dec_lock(dlg);
        return;
    }

    /* Check provisional media or active media to use */
    use_med_prov = call->med_prov_cnt > call->med_cnt;
    med_cnt = use_med_prov? call->med_prov_cnt : call->med_cnt;

    /* Check if any pending INFO already */
    if (call->trickle_ice.pending_info)
        goto on_return;

    /* Check if any new candidate, if not forced */
    forced = (te->id == 2);
    if (!forced) {
        for (i = 0; i < med_cnt; ++i) {
            pjsua_call_media *cm = use_med_prov? &call->media_prov[i] :
                                                 &call->media[i];
            pjmedia_transport *tp = cm->tp_orig;

            if (!tp || tp->type != PJMEDIA_TRANSPORT_TYPE_ICE)
                continue;

            if (pjmedia_ice_trickle_has_new_cand(tp))
                break;
        }

        /* No new local candidate */
        if (i == med_cnt)
            goto on_return;
    }

    PJ_LOG(4,(THIS_FILE, "Call %d: ICE trickle sending SIP INFO%s",
              call->index, (forced? " (forced)":"")));

    /* Create temporary pool */
    tmp_pool = pjsua_pool_create("tmp_ice", 128, 128);

    /* Create empty SDP */
    pj_sockaddr_init(pj_AF_INET(), &orig_addr, NULL, 0);
    status = pjmedia_endpt_create_base_sdp(pjsua_var.med_endpt, tmp_pool,
                                           NULL, &orig_addr, &sdp);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Generate SDP for SIP INFO */
    all_end_of_cand = PJ_TRUE;
    for (i = 0; i < med_cnt; ++i) {
        pjsua_call_media *cm = use_med_prov? &call->media_prov[i] :
                                             &call->media[i];
        pjmedia_transport *tp = cm->tp_orig;
        pj_bool_t end_of_cand = PJ_FALSE;

        if (!tp || tp->type != PJMEDIA_TRANSPORT_TYPE_ICE)
            continue;

        status = pjmedia_ice_trickle_send_local_cand(tp, tmp_pool, sdp,
                                                     &end_of_cand);
        if (status != PJ_SUCCESS || !end_of_cand)
            all_end_of_cand = PJ_FALSE;

        need_send |= (status==PJ_SUCCESS);
    }

    if (!need_send)
        goto on_return;

    /* Generate and send SIP INFO */
    pjsua_msg_data_init(&msg_data);

    pjsip_generic_string_hdr_init2(&hdr1, &INFO_PKG_STR, &TRICKLE_ICE_STR);
    pj_list_push_back(&msg_data.hdr_list, &hdr1);
    pjsip_generic_string_hdr_init2(&hdr2, &CONTENT_DISP_STR, &INFO_PKG_STR);
    pj_list_push_back(&msg_data.hdr_list, &hdr2);

    msg_data.content_type = pj_str("application/trickle-ice-sdpfrag");
    msg_data.msg_body.ptr = pj_pool_alloc(tmp_pool, PJSIP_MAX_PKT_LEN);
    msg_data.msg_body.slen = pjmedia_sdp_print(sdp, msg_data.msg_body.ptr,
                                               PJSIP_MAX_PKT_LEN);
    if (msg_data.msg_body.slen == -1) {
        PJ_LOG(3,(THIS_FILE,
                  "Warning! Call %d: ICE trickle failed to print SDP for "
                  "SIP INFO due to insufficient buffer", call->index));
        goto on_return;
    }

    status = pjsua_call_send_request(call->index, &SIP_INFO, &msg_data);
    if (status != PJ_SUCCESS)
        goto on_return;

    /* Set flag for pending SIP INFO */
    call->trickle_ice.pending_info = PJ_TRUE;

    /* Stop trickling if local candidate gathering for all media is done */
    if (all_end_of_cand) {
        PJ_LOG(4,(THIS_FILE, "Call %d: ICE trickle stopped trickling "
                             "as local candidate gathering completed",
                             call->index));
        call->trickle_ice.trickling = PJSUA_OP_STATE_DONE;
    }

    /* Update ICE checklist after conveying local candidates. */
    for (i = 0; i < med_cnt; ++i) {
        pjsua_call_media *cm = use_med_prov? &call->media_prov[i] :
                                             &call->media[i];
        pjmedia_transport *tp = cm->tp_orig;
        if (!tp || tp->type != PJMEDIA_TRANSPORT_TYPE_ICE)
            continue;

        pjmedia_ice_trickle_update(tp, NULL, NULL, 0, NULL, PJ_FALSE);
    }

on_return:
    if (tmp_pool)
        pj_pool_release(tmp_pool);

    /* Reschedule if we are trickling */
    if (call->trickle_ice.trickling == PJSUA_OP_STATE_RUNNING) {
        pj_time_val delay = {0, PJSUA_TRICKLE_ICE_NEW_CAND_CHECK_INTERVAL};

        /* Reset forced mode after successfully sending forced SIP INFO */
        te->id = (status==PJ_SUCCESS? 0 : 2);

        pj_time_val_normalize(&delay);
        pjsua_schedule_timer(te, &delay);
    }

    pjsip_dlg_dec_lock(dlg);
}


/* Before sending INFO can be started, UA needs to confirm these:
 * 1. dialog is established (perhaps early) at both sides,
 * 2. trickle ICE is supported by peer.
 *
 * This function needs to be called when:
 * - UAS sending 18x, to start 18x retrans
 * - UAC receiving 18x, to forcefully send SIP INFO & start trickling
 * - UAS receiving INFO, to cease 18x retrans & start trickling
 * - UAS receiving PRACK, to start trickling
 * - UAC/UAS receiving remote SDP (and check for trickle ICE support),
 *   to start trickling.
 */
void pjsua_ice_check_start_trickling(pjsua_call *call,
                                     pj_bool_t forceful,
                                     pjsip_event *e)
{
    pjsip_inv_session *inv = call->inv;

    /* Make sure trickling/sending-INFO has not been started */
    if (!forceful && call->trickle_ice.trickling >= PJSUA_OP_STATE_RUNNING)
        return;

    /* Make sure trickle ICE is enabled */
    if (!call->trickle_ice.enabled)
        return;

    /* Make sure the dialog state is established */
    if (!inv || inv->dlg->state != PJSIP_DIALOG_STATE_ESTABLISHED)
        return;

    /* First, make sure remote dialog is also established. */
    if (inv->state == PJSIP_INV_STATE_CONFIRMED) {
        /* Set flag indicating remote dialog is established */
        call->trickle_ice.remote_dlg_est = PJ_TRUE;
    } else if (inv->state > PJSIP_INV_STATE_CONFIRMED) {
        /* Call is terminating/terminated (just trying to be safe) */
        call->trickle_ice.remote_dlg_est = PJ_FALSE;
    } else if (!call->trickle_ice.remote_dlg_est && e) {
        /* Call is being initialized */
        pjsip_msg *msg = NULL;
        pjsip_rx_data *rdata = NULL;
        pjsip_tx_data *tdata = NULL;
        pj_bool_t has_100rel = (inv->options & PJSIP_INV_REQUIRE_100REL);
        pj_timer_entry *te = &call->trickle_ice.timer;

        if (e->type == PJSIP_EVENT_TSX_STATE &&
            e->body.tsx_state.type == PJSIP_EVENT_RX_MSG)
        {
            rdata = e->body.tsx_state.src.rdata;
        } else if (e->type == PJSIP_EVENT_TSX_STATE &&
                   e->body.tsx_state.type == PJSIP_EVENT_TX_MSG)
        {
            tdata = e->body.tsx_state.src.tdata;
        } else {
            return;
        }

        /* UAC must have received 18x at this point, so dialog must have been
         * established at the remote side.
         */
        if (inv->role == PJSIP_ROLE_UAC) {
            /* UAC needs to send SIP INFO when receiving 18x and 100rel is not
             * active.
             * Note that 18x may not have SDP (so we don't know if remote
             * supports trickle ICE), but we should send INFO anyway, as the
             * draft allows start trickling without answer.
             */
            if (!has_100rel && rdata &&
                rdata->msg_info.msg->type == PJSIP_RESPONSE_MSG &&
                rdata->msg_info.msg->line.status.code/10 == 18)
            {
                pjsip_rdata_sdp_info *sdp_info;
                sdp_info = pjsip_rdata_get_sdp_info(rdata);
                if (sdp_info->sdp) {
                    unsigned i;
                    for (i = 0; i < sdp_info->sdp->media_count; ++i) {
                        if (pjmedia_ice_sdp_has_trickle(sdp_info->sdp, i)) {
                            call->trickle_ice.remote_sup = PJ_TRUE;
                            break;
                        }
                    }
                } else {
                    /* Start sending SIP INFO forcefully */
                    forceful = PJ_TRUE;
                }

                if (forceful || call->trickle_ice.remote_sup) {
                    PJ_LOG(4,(THIS_FILE,
                              "Call %d: ICE trickle started after UAC "
                              "receiving 18x (with%s SDP)",
                              call->index, sdp_info->sdp?"":"out"));
                }
            }
        }

        /* But if we are the UAS, we need to wait for SIP PRACK or INFO to
         * confirm dialog state at remote. And while waiting, 18x needs to be
         * retransmitted.
         */
        else {

            if (tdata && e->body.tsx_state.tsx == inv->invite_tsx &&
                call->trickle_ice.retrans18x_count == 0)
            {
                /* Ignite 18x retransmission, unless a previous 18x has */
                msg = tdata->msg;
                if (msg->type == PJSIP_RESPONSE_MSG &&
                    msg->line.status.code/10 == 18 &&
                    !pj_timer_entry_running(te))
                {
                    pj_time_val delay;
                    delay.sec = pjsip_cfg()->tsx.t1 / 1000;
                    delay.msec = pjsip_cfg()->tsx.t1 % 1000;
                    te->cb = &trickle_ice_retrans_18x;
                    pjsua_schedule_timer(te, &delay);

                    PJ_LOG(4,(THIS_FILE,
                              "Call %d: ICE trickle start retransmitting 18x",
                              call->index));
                }
                return;
            }

            /* Check for incoming PRACK or INFO to stop 18x retransmission */
            if (!rdata)
                return;

            msg = rdata->msg_info.msg;
            if (has_100rel) {
                /* With 100rel, has received PRACK? */
                if (msg->type != PJSIP_REQUEST_MSG ||
                    pjsip_method_cmp(&msg->line.req.method,
                                     pjsip_get_prack_method()))
                {
                    return;
                }
            } else {
                pj_str_t INFO_PKG_STR = {"Info-Package", 12};
                pjsip_generic_string_hdr *hdr;

                /* Without 100rel, has received INFO? */
                if (msg->type != PJSIP_REQUEST_MSG ||
                    pjsip_method_cmp(&msg->line.req.method,
                                     &pjsip_info_method))
                {
                    return;
                }

                /* With Info-Package header containing 'trickle-ice' */
                hdr = (pjsip_generic_string_hdr*)
                      pjsip_msg_find_hdr_by_name(msg, &INFO_PKG_STR, NULL);
                if (!hdr || pj_strcmp2(&hdr->hvalue, "trickle-ice"))
                    return;

                /* Set the flag indicating remote supports trickle ICE */
                call->trickle_ice.remote_sup = PJ_TRUE;
            }
            PJ_LOG(4,(THIS_FILE,
                      "Call %d: ICE trickle stop retransmitting 18x after "
                      "receiving %s",
                      call->index, (has_100rel?"PRACK":"INFO")));
        }

        /* Set flag indicating remote dialog is established.
         * Any 18x retransmission should be ceased automatically.
         */
        call->trickle_ice.remote_dlg_est = PJ_TRUE;
    }

    /* Check if ICE trickling can be started */
    if (!forceful &&
        (!call->trickle_ice.remote_dlg_est || !call->trickle_ice.remote_sup))
    {
        return;
    }

    /* Let's start trickling (or sending SIP INFO) */
    if (forceful || call->trickle_ice.trickling < PJSUA_OP_STATE_RUNNING)
    {
        pj_timer_entry *te = &call->trickle_ice.timer;
        pj_time_val delay = {0,0};

        if (call->trickle_ice.trickling < PJSUA_OP_STATE_RUNNING)
            call->trickle_ice.trickling = PJSUA_OP_STATE_RUNNING;

        pjsua_cancel_timer(te);
        te->id = forceful? 2 : 0;
        te->cb = &trickle_ice_send_sip_info;
        pjsua_schedule_timer(te, &delay);

        PJ_LOG(4,(THIS_FILE,
                  "Call %d: ICE trickle start trickling",
                  call->index));
    }
}


/*
 * This callback receives notification from invite session when the
 * session state has changed.
 */
static void pjsua_call_on_state_changed(pjsip_inv_session *inv,
                                        pjsip_event *e)
{
    pjsua_call *call;
    unsigned num_locks = 0;

    pj_log_push_indent();

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];

    if (!call) {
        pj_log_pop_indent();
        return;
    }

    /* Stale callback guard (see pjsua_call_on_media_update): a leftover inv
     * whose call slot has been recycled into a new dialog. Running the
     * teardown below (media deinit, on_call_state, reset_call) would wipe
     * the live call's slot and drop its own DISCONNECTED (issue #4992).
     */
    if (call->inv != inv) {
        PJ_LOG(4, (THIS_FILE,
                   "Ignoring stale state change on call %d "
                   "(inv %p != current %p, state=%d)",
                   call->index, inv, (void*)call->inv, inv->state));
        pj_log_pop_indent();
        return;
    }


    /* Get call times */
    switch (inv->state) {
        case PJSIP_INV_STATE_EARLY:
        case PJSIP_INV_STATE_CONNECTING:
            if (call->res_time.sec == 0)
                pj_gettimeofday(&call->res_time);
            call->last_code = (pjsip_status_code)
                              e->body.tsx_state.tsx->status_code;
            pj_strncpy(&call->last_text,
                       &e->body.tsx_state.tsx->status_text,
                       sizeof(call->last_text_buf_));
            break;
        case PJSIP_INV_STATE_CONFIRMED:
            if (call->hanging_up) {
                /* This can happen if there is a crossover between
                 * our CANCEL request and the remote's 200 response.
                 * So we send BYE here.
                 */
                call_inv_end_session(call, 200, NULL, NULL);
                return;
            }
            pj_gettimeofday(&call->conn_time);

            if (call->trickle_ice.enabled) {
                call->trickle_ice.remote_dlg_est = PJ_TRUE;
                pjsua_ice_check_start_trickling(call, PJ_FALSE, NULL);
            }

            /* See if auto reinvite was pended as media update was done in the
             * EARLY state and remote does not support UPDATE.
             */
            if (call->reinv_pending) {
                call->reinv_pending = PJ_FALSE;
                pjsua_call_schedule_reinvite_check(call, 0);
            }
            break;
        case PJSIP_INV_STATE_DISCONNECTED:
            pj_gettimeofday(&call->dis_time);
            if (call->res_time.sec == 0)
                pj_gettimeofday(&call->res_time);
            if (e->type == PJSIP_EVENT_TSX_STATE &&
                e->body.tsx_state.tsx->status_code > (int)call->last_code)
            {
                call->last_code = (pjsip_status_code)
                                  e->body.tsx_state.tsx->status_code;
                pj_strncpy(&call->last_text,
                           &e->body.tsx_state.tsx->status_text,
                           sizeof(call->last_text_buf_));
            } else {
                call->last_code = PJSIP_SC_REQUEST_TERMINATED;
                pj_strncpy(&call->last_text,
                           pjsip_get_status_text(call->last_code),
                           sizeof(call->last_text_buf_));
            }

            /* Stop reinvite timer, if it is active */
            if (call->reinv_timer.id) {
                pjsua_cancel_timer(&call->reinv_timer);
                call->reinv_timer.id = PJ_FALSE;
            }
            break;
        default:
            call->last_code = (pjsip_status_code)
                              e->body.tsx_state.tsx->status_code;
            pj_strncpy(&call->last_text,
                       &e->body.tsx_state.tsx->status_text,
                       sizeof(call->last_text_buf_));
            break;
    }

    /* If this is an outgoing INVITE that was created because of
     * REFER/transfer, send NOTIFY to transferer.
     */
    if (call->xfer_sub && e->type==PJSIP_EVENT_TSX_STATE)  {
        int st_code = -1;
        pjsip_evsub_state ev_state = PJSIP_EVSUB_STATE_ACTIVE;


        switch (call->inv->state) {
        case PJSIP_INV_STATE_NULL:
        case PJSIP_INV_STATE_CALLING:
            /* Do nothing */
            break;

        case PJSIP_INV_STATE_EARLY:
        case PJSIP_INV_STATE_CONNECTING:
            st_code = e->body.tsx_state.tsx->status_code;
            if (call->inv->state == PJSIP_INV_STATE_CONNECTING)
                ev_state = PJSIP_EVSUB_STATE_TERMINATED;
            else
                ev_state = PJSIP_EVSUB_STATE_ACTIVE;
            break;

        case PJSIP_INV_STATE_CONFIRMED:
#if 0
/* We don't need this, as we've terminated the subscription in
 * CONNECTING state.
 */
            /* When state is confirmed, send the final 200/OK and terminate
             * subscription.
             */
            st_code = e->body.tsx_state.tsx->status_code;
            ev_state = PJSIP_EVSUB_STATE_TERMINATED;
#endif
            break;

        case PJSIP_INV_STATE_DISCONNECTED:
            st_code = e->body.tsx_state.tsx->status_code;
            ev_state = PJSIP_EVSUB_STATE_TERMINATED;
            break;

        case PJSIP_INV_STATE_INCOMING:
            /* Nothing to do. Just to keep gcc from complaining about
             * unused enums.
             */
            break;
        }

        if (st_code != -1) {
            pjsip_tx_data *tdata;
            pj_status_t status;

            status = pjsip_xfer_notify( call->xfer_sub,
                                        ev_state, st_code,
                                        NULL, &tdata);
            if (status != PJ_SUCCESS) {
                pjsua_perror(THIS_FILE, "Unable to create NOTIFY", status);
            } else {
                status = pjsip_xfer_send_request(call->xfer_sub, tdata);
                if (status != PJ_SUCCESS) {
                    pjsua_perror(THIS_FILE, "Unable to send NOTIFY", status);
                }
            }
        }
    }

    /* Destroy media session when invite session is disconnected. */
    if (inv->state == PJSIP_INV_STATE_DISCONNECTED) {
        PJSUA_LOCK();

        if (!call->hanging_up)
            pjsua_media_channel_deinit(call->index);
        
        PJSUA_UNLOCK();
    }

    /* Release locks before calling callbacks, to avoid deadlock. */
    num_locks = PJSUA_RELEASE_LOCK();

    /* Ticket #1627: Invoke on_call_tsx_state() when call is disconnected.
     *
     * Update: No longer necessary. Since #2600 (immediate hangup), call is
     * disconnected before BYE is sent.
     */
    /*
    if (inv->state == PJSIP_INV_STATE_DISCONNECTED &&
        e->type == PJSIP_EVENT_TSX_STATE &&
        call->inv &&
        pjsua_var.ua_cfg.cb.on_call_tsx_state)
    {
        (*pjsua_var.ua_cfg.cb.on_call_tsx_state)(call->index,
                                                 e->body.tsx_state.tsx, e);
    }
    */

    if (!call->hanging_up && pjsua_var.ua_cfg.cb.on_call_state)
        call_report_state(call->index, e);

    /* Re-acquire the locks. */
    PJSUA_RELOCK(num_locks);

    /* call->inv may be NULL now */

    /* Finally, free call when invite session is disconnected. */
    if (inv->state == PJSIP_INV_STATE_DISCONNECTED) {

        PJSUA_LOCK();

        /* Free call */
        call->inv = NULL;

        pj_assert(pjsua_var.call_cnt > 0);
        --pjsua_var.call_cnt;

        /* Reset call */
        reset_call(call->index);

        pjsua_check_snd_dev_idle();

        PJSUA_UNLOCK();
    }
    pj_log_pop_indent();
}

/*
 * This callback is called by invite session framework when UAC session
 * has forked.
 */
static void pjsua_call_on_forked( pjsip_inv_session *inv,
                                  pjsip_event *e)
{
    PJ_UNUSED_ARG(inv);
    PJ_UNUSED_ARG(e);

    PJ_TODO(HANDLE_FORKED_DIALOG);
}


/*
 * Callback from UA layer when forked dialog response is received.
 */
pjsip_dialog* on_dlg_forked(pjsip_dialog *dlg, pjsip_rx_data *res)
{
    if (dlg->uac_has_2xx &&
        res->msg_info.cseq->method.id == PJSIP_INVITE_METHOD &&
        pjsip_rdata_get_tsx(res) == NULL &&
        res->msg_info.msg->line.status.code/100 == 2)
    {
        pjsip_dialog *forked_dlg;
        pjsip_tx_data *bye, *ack;
        pj_status_t status;

        /* Create forked dialog */
        status = pjsip_dlg_fork(dlg, res, &forked_dlg);
        if (status != PJ_SUCCESS)
            return NULL;

        pjsip_dlg_inc_lock(forked_dlg);

        /* Respond with ACK first */
        status = pjsip_dlg_create_request(forked_dlg, &pjsip_ack_method,
                                          res->msg_info.cseq->cseq, &ack);
        if (status == PJ_SUCCESS)
            pjsip_dlg_send_request(forked_dlg, ack, -1, NULL);

        /* Disconnect the call */
        status = pjsip_dlg_create_request(forked_dlg, pjsip_get_bye_method(),
                                          -1, &bye);
        if (status == PJ_SUCCESS) {
            status = pjsip_dlg_send_request(forked_dlg, bye, -1, NULL);
        }

        pjsip_dlg_dec_lock(forked_dlg);

        if (status != PJ_SUCCESS) {
            return NULL;
        }

        return forked_dlg;

    } else {
        return dlg;
    }
}

/*
 * Disconnect call upon error.
 */
static void call_disconnect( pjsip_inv_session *inv,
                             int code,
                             const pj_str_t *reason)
{
    pjsip_tx_data *tdata;
    pj_status_t status;

    status = pjsip_inv_end_session(inv, code, reason, &tdata);
    if (status != PJ_SUCCESS || !tdata)
        return;

#if DISABLED_FOR_TICKET_1185
    pjsua_call *call;

    /* Add SDP in 488 status */
    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];

    if (call && call->tp && tdata->msg->type==PJSIP_RESPONSE_MSG &&
        code==PJSIP_SC_NOT_ACCEPTABLE_HERE)
    {
        pjmedia_sdp_session *local_sdp;
        pjmedia_transport_info ti;

        pjmedia_transport_info_init(&ti);
        pjmedia_transport_get_info(call->med_tp, &ti);
        status = pjmedia_endpt_create_sdp(pjsua_var.med_endpt, tdata->pool,
                                          1, &ti.sock_info, &local_sdp);
        if (status == PJ_SUCCESS) {
            pjsip_create_sdp_body(tdata->pool, local_sdp,
                                  &tdata->msg->body);
        }
    }
#endif

    pjsip_inv_send_msg(inv, tdata);
}

/*
 * Callback to be called when SDP offer/answer negotiation has just completed
 * in the session. This function will start/update media if negotiation
 * has succeeded.
 */
static void pjsua_call_on_media_update(pjsip_inv_session *inv,
                                       pj_status_t status)
{
    pjsua_call *call;
    const pjmedia_sdp_session *local_sdp;
    const pjmedia_sdp_session *remote_sdp;
    //const pj_str_t st_update = {"UPDATE", 6};

    pj_log_push_indent();

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];

    /* Stale callback guard. The inv that fired this callback may be a
     * leftover from a dialog that the application has already hung up.
     * If pjsua's call slot has since been reallocated to a different
     * dialog (e.g. an outgoing make_call right after a hangup whose
     * earlier re-INVITE is still pending a response), `call->inv` now
     * points at the new dialog. Touching its media — in particular
     * pjsua_media_prov_revert() below — would corrupt the new dialog's
     * provisional state and trip the assertion in
     * pjsua_media_channel_update() (`med_prov_cnt >= media_count`).
     * Just drop the late event in that case.
     */
    if (!call || call->inv != inv) {
        PJ_LOG(4, (THIS_FILE,
                   "Ignoring stale media update on call %d "
                   "(inv %p != current %p)",
                   call ? (int)call->index : -1, inv,
                   call ? (void*)call->inv : NULL));
        goto on_return;
    }

    if (call->hanging_up)
        goto on_return;

    if (status != PJ_SUCCESS) {

        pjsua_perror(THIS_FILE, "SDP negotiation has failed", status);

        /* Revert back provisional media. */
        pjsua_media_prov_revert(call->index);

        /* Do not deinitialize media since this may be a re-INVITE or
         * UPDATE (which in this case the media should not get affected
         * by the failed re-INVITE/UPDATE). The media will be shutdown
         * when call is disconnected anyway.
         */
        /* Stop/destroy media, if any */
        /*pjsua_media_channel_deinit(call->index);*/

        /* Disconnect call if we're not in the middle of initializing an
         * UAS dialog and if this is not a re-INVITE
         */
        if ((inv->state != PJSIP_INV_STATE_NULL &&
            inv->state != PJSIP_INV_STATE_EARLY &&
            inv->state != PJSIP_INV_STATE_CONFIRMED) ||
            (inv->state == PJSIP_INV_STATE_EARLY && call->med_cnt == 0))
        {
            pj_str_t reason = pj_str("SDP negotiation failed");
            call_disconnect(inv, PJSIP_SC_UNSUPPORTED_MEDIA_TYPE, &reason);
        }

        goto on_return;
    }

    /* Our offer, if any, has been answered */
    call->offer_sent = PJ_FALSE;

    /* Get local and remote SDP */
    status = pjmedia_sdp_neg_get_active_local(call->inv->neg, &local_sdp);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE,
                     "Unable to retrieve currently active local SDP",
                     status);
        //call_disconnect(inv, PJSIP_SC_UNSUPPORTED_MEDIA_TYPE);
        goto on_return;
    }

    status = pjmedia_sdp_neg_get_active_remote(call->inv->neg, &remote_sdp);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE,
                     "Unable to retrieve currently active remote SDP",
                     status);
        //call_disconnect(inv, PJSIP_SC_UNSUPPORTED_MEDIA_TYPE);
        goto on_return;
    }

    /* Trickle ICE tasks:
     * - Check remote SDP for trickle ICE support & start sending SIP INFO.
     */
    {
        unsigned i;
        for (i = 0; i < remote_sdp->media_count; ++i) {
            if (pjmedia_ice_sdp_has_trickle(remote_sdp, i))
                break;
        }
        call->trickle_ice.remote_sup = (i < remote_sdp->media_count);
        if (call->trickle_ice.remote_sup)
            pjsua_ice_check_start_trickling(call, PJ_FALSE, NULL);
    }

    /* Update remote's NAT type */
    if (pjsua_var.ua_cfg.nat_type_in_sdp) {
        update_remote_nat_type(call, remote_sdp);
    }

    /* Update media channel with the new SDP */
    status = pjsua_media_channel_update(call->index, local_sdp, remote_sdp);

    /* If this is not the initial INVITE, don't disconnect call due to
     * no media after SDP negotiation.
     */
    if (status == PJMEDIA_SDPNEG_ENOMEDIA &&
        call->inv->state == PJSIP_INV_STATE_CONFIRMED)
    {
        status = PJ_SUCCESS;
    }

    /* Disconnect call after failure in media channel update */
    if (status != PJ_SUCCESS) {
        pj_str_t reason = pj_str("Unable to create media session");

        pjsua_perror(THIS_FILE, "Unable to create media session",
                     status);
        call_disconnect(inv, PJSIP_SC_NOT_ACCEPTABLE_HERE, &reason);
        /* No need to deinitialize; media will be shutdown when call
         * state is disconnected anyway.
         */
        /*pjsua_media_channel_deinit(call->index);*/
        goto on_return;
    }

    /* Ticket #476: make sure only one codec is specified in the answer. */
    pjsua_call_schedule_reinvite_check(call, 0);

    /* Call application callback, if any */
    if (!call->hanging_up && pjsua_var.ua_cfg.cb.on_call_media_state)
        pjsua_var.ua_cfg.cb.on_call_media_state(call->index);

on_return:
    pj_log_pop_indent();
}


/* Modify SDP for call hold. */
static pj_status_t modify_sdp_of_call_hold(pjsua_call *call,
                                           pj_pool_t *pool,
                                           pjmedia_sdp_session *sdp,
                                           pj_bool_t as_answerer)
{
    unsigned mi;

    /* Call-hold is done by set the media direction to 'sendonly'
     * (PJMEDIA_DIR_ENCODING), except when current media direction is
     * 'inactive' (PJMEDIA_DIR_NONE).
     * (See RFC 3264 Section 8.4 and RFC 4317 Section 3.1)
     */
    /* https://github.com/pjsip/pjproject/issues/880
       if (call->dir != PJMEDIA_DIR_ENCODING) {
     */
    /* https://github.com/pjsip/pjproject/issues/1142:
     *  configuration to use c=0.0.0.0 for call hold.
     */

    for (mi=0; mi<sdp->media_count; ++mi) {
        pjmedia_sdp_media *m = sdp->media[mi];

        if (call->call_hold_type == PJSUA_CALL_HOLD_TYPE_RFC2543) {
            pjmedia_sdp_conn *conn;
            pjmedia_sdp_attr *attr;

            /* Get SDP media connection line */
            conn = m->conn;
            if (!conn)
                conn = sdp->conn;

            /* The SDP may have no connection line at all (neither media nor
             * session level), so create a media level one to hold the
             * call-hold address.
             */
            if (!conn) {
                conn = PJ_POOL_ZALLOC_T(pool, pjmedia_sdp_conn);
                conn->net_type = pj_str("IN");
                conn->addr_type = pj_str("IP4");
                m->conn = conn;
            }

            /* Modify address */
            conn->addr = pj_str("0.0.0.0");

            /* Remove existing directions attributes */
            pjmedia_sdp_media_remove_all_attr(m, "sendrecv");
            pjmedia_sdp_media_remove_all_attr(m, "sendonly");
            pjmedia_sdp_media_remove_all_attr(m, "recvonly");
            pjmedia_sdp_media_remove_all_attr(m, "inactive");

            /* Add inactive attribute */
            attr = pjmedia_sdp_attr_create(pool, "inactive", NULL);
            pjmedia_sdp_media_add_attr(m, attr);


        } else {
            pjmedia_sdp_attr *attr;

            /* Remove existing directions attributes */
            pjmedia_sdp_media_remove_all_attr(m, "sendrecv");
            pjmedia_sdp_media_remove_all_attr(m, "sendonly");
            pjmedia_sdp_media_remove_all_attr(m, "recvonly");
            pjmedia_sdp_media_remove_all_attr(m, "inactive");

            /* When as answerer, just simply set dir to "sendonly", note that
             * if the offer uses "sendonly" or "inactive", the SDP negotiator
             * will change our answer dir to "inactive".
             */
            if (as_answerer || (call->media[mi].dir & PJMEDIA_DIR_ENCODING)) {
                /* Add sendonly attribute */
                attr = pjmedia_sdp_attr_create(pool, "sendonly", NULL);
                pjmedia_sdp_media_add_attr(m, attr);
            } else {
                /* Add inactive attribute */
                attr = pjmedia_sdp_attr_create(pool, "inactive", NULL);
                pjmedia_sdp_media_add_attr(m, attr);
            }
        }
    }

    return PJ_SUCCESS;
}

/* Create SDP for call hold. */
static pj_status_t create_sdp_of_call_hold(pjsua_call *call,
                                           pjmedia_sdp_session **p_sdp)
{
    pj_status_t status;
    pj_pool_t *pool;
    pjmedia_sdp_session *sdp;

    /* Use call's provisional pool */
    pool = call->inv->pool_prov;

    /* Create new offer */
    status = pjsua_media_channel_create_sdp(call->index, pool, NULL, &sdp,
                                            NULL);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create local SDP", status);
        return status;
    }

    status = modify_sdp_of_call_hold(call, pool, sdp, PJ_FALSE);
    if (status != PJ_SUCCESS)
        return status;

    *p_sdp = sdp;

    return PJ_SUCCESS;
}

/* Decline each media line of the answer whose stream cannot use the remote
 * address in the offer, e.g. an IPv4 address with address type IP6, instead
 * of accepting a line whose stream the media update would fail to create.
 */
static void decline_unusable_media(pjsua_call *call,
                                   const pjmedia_sdp_session *offer,
                                   pjmedia_sdp_session *answer)
{
    unsigned mi;

    for (mi = 0; mi < answer->media_count && mi < offer->media_count; ++mi) {
        const pjmedia_sdp_media *om = offer->media[mi];
        pjmedia_sdp_media *am = answer->media[mi];
        pjmedia_stream_info_common si;
        pj_bool_t active;
        pj_status_t status;

        if (om->desc.port == 0 || am->desc.port == 0 ||
            pj_stricmp(&om->desc.media, &am->desc.media) != 0)
        {
            continue;
        }

        status = pjmedia_stream_info_common_from_sdp(&si,
                                                     call->inv->pool_prov,
                                                     pjsua_var.med_endpt,
                                                     answer, offer, mi,
                                                     &active);
        /* A transport mismatch only gets the line declined by the
         * negotiator.
         */
        if (status != PJ_SUCCESS && status != PJMEDIA_SDPNEG_EINVANSTP) {
            PJ_PERROR(3,(THIS_FILE, status,
                         "Call %d: declining unusable media %d",
                         call->index, mi));
            pjmedia_sdp_media_deactivate(call->inv->pool_prov, am);
        }
    }
}

/*
 * Called when session received new offer.
 */
static void pjsua_call_on_rx_offer(pjsip_inv_session *inv,
                                struct pjsip_inv_on_rx_offer_cb_param *param)
{
    pjsua_call *call;
    pjmedia_sdp_session *answer;
    unsigned i;
    pj_status_t status;
    const pjmedia_sdp_session *offer = param->offer;
    pjsua_call_setting opt;
    pj_bool_t async = PJ_FALSE;
    pj_bool_t app_answer = PJ_FALSE;

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    if (call->hanging_up)
        return;

    /* Supply candidate answer */
    PJ_LOG(4,(THIS_FILE, "Call %d: received updated media offer",
              call->index));

    pj_log_push_indent();

    if (pjsua_call_media_is_changing(call)) {
        PJ_LOG(1,(THIS_FILE, "Unable to process offer" ERR_MEDIA_CHANGING));
        goto on_return;
    }

    pjsua_call_cleanup_flag(&call->opt);
    opt = call->opt;

    if (pjsua_var.ua_cfg.cb.on_call_rx_reinvite &&
        param->rdata->msg_info.msg->type == PJSIP_REQUEST_MSG &&
        param->rdata->msg_info.msg->line.req.method.id == PJSIP_INVITE_METHOD)
    {
        pjsip_status_code code = PJSIP_SC_OK;

        /* If on_call_rx_reinvite() callback is implemented,
         * call it first.
         */
        (*pjsua_var.ua_cfg.cb.on_call_rx_reinvite)(
                                                call->index, offer,
                                                (pjsip_rx_data *)param->rdata,
                                                NULL, &async, &code, &opt);
        if (async) {
            pjsip_tx_data *response;

            status = pjsip_inv_initial_answer(inv,
                                              (pjsip_rx_data *)param->rdata,
                                              100, NULL, NULL, &response);
            if (status != PJ_SUCCESS) {
                if (response) {
                    pjsip_tx_data_dec_ref(response);
                }
                PJ_PERROR(3, (THIS_FILE, status,
                              "Failed to create initial answer"));
                goto on_return;
            }

            status = pjsip_inv_send_msg(inv, response);
            if (status != PJ_SUCCESS) {
                PJ_PERROR(3, (THIS_FILE, status,
                              "Failed to send initial answer")); 
                goto on_return;
            }

            PJ_LOG(4,(THIS_FILE, "App will manually answer the re-INVITE "
                                 "on call %d", call->index));
        }
        if (code != PJSIP_SC_OK) {
            PJ_LOG(4,(THIS_FILE, "Rejecting re-INVITE updated media offer "
                                 "on call %d", call->index));
            goto on_return;
        }

    }

    if (pjsua_var.ua_cfg.cb.on_call_rx_offer && !async) {
        pjsip_status_code code = PJSIP_SC_OK;

        (*pjsua_var.ua_cfg.cb.on_call_rx_offer)(call->index, offer, NULL,
                                                &code, &opt);

        if (code != PJSIP_SC_OK) {
            cancel_pending_local_answer(call->inv);
            PJ_LOG(4,(THIS_FILE, "Rejecting updated media offer on call %d",
                      call->index));
            goto on_return;
        }

    }

    app_answer = has_pending_local_answer(call->inv);

    /* Re-init media for the new remote offer before creating SDP. When the
     * app answers the re-INVITE itself (async), it may accept media that
     * pjsua does not manage (e.g. T.38), so such offer must not be rejected
     * here as "no media".
     */
    call->offer_app_managed = async;
    status = apply_call_setting(call, &opt, offer);
    if (status == PJ_ECANCELLED && call_media_init_cancelled(call)) {
        /* The call ended during the media init; the slot may be reset */
        if (call->inv == inv)
            call->offer_app_managed = PJ_FALSE;
        if (app_answer)
            cancel_pending_local_answer(inv);
        goto on_return;
    }
    call->offer_app_managed = PJ_FALSE;
    if (status != PJ_SUCCESS) {
        if (app_answer)
            cancel_pending_local_answer(call->inv);
        goto on_return;
    }

    if (async && (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED)) {
        call->rx_reinv_async = async;
        goto on_return;
    }

    if (app_answer)
        goto on_return;

    if (call->opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED) {
        PJ_LOG(3,(THIS_FILE, "Application SDP answer is required"));
        goto on_return;
    }
    status = pjsua_media_channel_create_sdp(call->index,
                                            call->inv->pool_prov,
                                            offer, &answer, NULL);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create local SDP", status);
        goto on_return;
    }

    if (async) {
        call->rx_reinv_async = async;
        goto on_return;
    }

    /* Validate media count in the generated answer */
    if (answer->media_count != offer->media_count) {
        PJ_LOG(3,(THIS_FILE, "Call %d: unable to answer an offer with %u "
                  "media, the call has %u", call->index, offer->media_count,
                  answer->media_count));
        goto on_return;
    }

    /* Check if offer's conn address is zero */
    for (i = 0; i < answer->media_count; ++i) {
        pjmedia_sdp_conn *conn;

        conn = offer->media[i]->conn;
        if (!conn)
            conn = offer->conn;

        /* Disabled media may have no connection info */
        if (conn && (pj_strcmp2(&conn->addr, "0.0.0.0")==0 ||
                     pj_strcmp2(&conn->addr, "0")==0))
        {
            pjmedia_sdp_conn *a_conn = answer->media[i]->conn;

            /* Modify answer address */
            if (a_conn) {
                a_conn->addr = pj_str("0.0.0.0");
            } else if (answer->conn == NULL ||
                       pj_strcmp2(&answer->conn->addr, "0.0.0.0") != 0)
            {
                a_conn = PJ_POOL_ZALLOC_T(call->inv->pool_prov,
                                          pjmedia_sdp_conn);
                a_conn->net_type = pj_str("IN");
                a_conn->addr_type = pj_str("IP4");
                a_conn->addr = pj_str("0.0.0.0");
                answer->media[i]->conn = a_conn;
            }
        }
    }

    /* Check if call is on-hold */
    if (call->local_hold) {
        modify_sdp_of_call_hold(call, call->inv->pool_prov, answer, PJ_TRUE);
    }

    if (param->rdata->msg_info.msg->type == PJSIP_REQUEST_MSG)
        decline_unusable_media(call, offer, answer);

    status = pjsip_inv_set_sdp_answer(call->inv, answer);
    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to set answer", status);
        goto on_return;
    }

on_return:
    pj_log_pop_indent();
}


/*
 * Called when receiving re-INVITE.
 */
static pj_status_t pjsua_call_on_rx_reinvite(pjsip_inv_session *inv,
                                             const pjmedia_sdp_session *offer,
                                             pjsip_rx_data *rdata)
{
    pjsua_call *call;
    pj_bool_t async;

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];

    if (!offer && (pjsua_call_media_is_app_managed(call) ||
                   (pjsua_var.ua_cfg.notify_offerless_reinvite &&
                    pjsua_var.ua_cfg.cb.on_call_rx_reinvite)))
    {
        pjsua_call_setting opt;
        pjsua_call_setting callback_opt;
        pjsip_status_code code = PJSIP_SC_OK;
        pjsip_tx_data *response = NULL;
        pj_status_t status;

        /* Clean up transient flags on a local copy, not on call->opt
         * directly: call->opt must stay untouched until the application
         * (via the callback below) and this function have both decided
         * to actually accept the re-INVITE.
         */
        opt = call->opt;
        pjsua_call_cleanup_flag(&opt);
        callback_opt = opt;
        async = PJ_FALSE;

        if (pjsua_var.ua_cfg.cb.on_call_rx_reinvite) {
            (*pjsua_var.ua_cfg.cb.on_call_rx_reinvite)(
                                                call->index, NULL, rdata,
                                                NULL, &async, &code, &opt);
        }

        if (code/100 == 2) {
            code = PJSIP_SC_OK;
        } else if (code < 300 || code > 699) {
            PJ_LOG(2,(THIS_FILE, "Invalid synchronous offerless re-INVITE "
                                 "response %d on call %d", code, call->index));
            code = PJSIP_SC_INTERNAL_SERVER_ERROR;
        }
        if (code != PJSIP_SC_OK)
            async = PJ_FALSE;

        /* Apply callback settings only when accepting the re-INVITE and the
         * settings have changed or are app-managed.
         */
        if (code == PJSIP_SC_OK &&
            (pjsua_call_media_is_app_managed(call) ||
             pj_memcmp(&opt, &callback_opt, sizeof(opt)) != 0))
        {
            /* As for an offer, see pjsua_call_on_rx_offer() */
            if (pjsua_call_media_is_changing(call)) {
                PJ_LOG(1,(THIS_FILE, "Unable to process offerless re-INVITE"
                          ERR_MEDIA_CHANGING));
                status = PJ_EINVALIDOP;
            } else {
                status = apply_call_setting(call, &opt, NULL);
            }
            if (status != PJ_SUCCESS) {
                PJ_PERROR(3,(THIS_FILE, status,
                             "Unable to apply call setting for offerless "
                             "re-INVITE on call %d", call->index));
                code = PJSIP_ERRNO_TO_SIP_STATUS(status);
                if (code == 599)
                    code = (status == PJ_ETOOMANY || status == PJ_EINVAL ||
                            status == PJ_EINVALIDOP) ?
                           PJSIP_SC_NOT_ACCEPTABLE_HERE :
                           PJSIP_SC_INTERNAL_SERVER_ERROR;
                async = PJ_FALSE;
            }
        }

        if (!async && code == PJSIP_SC_OK) {
            return !PJ_SUCCESS;
        }

        status = pjsip_inv_initial_answer(inv, rdata,
                                          async ? PJSIP_SC_TRYING : code,
                                          NULL, NULL, &response);
        if (status == PJ_SUCCESS)
            status = pjsip_inv_send_msg(inv, response);
        else if (response)
            pjsip_tx_data_dec_ref(response);

        if (status != PJ_SUCCESS) {
            PJ_PERROR(3,(THIS_FILE, status,
                         "Unable to respond to offerless re-INVITE"));
        }

        return status;
    }

    async = call->rx_reinv_async;
    call->rx_reinv_async = PJ_FALSE;

    return (async? PJ_SUCCESS: !PJ_SUCCESS);
}


#if PJSUA_HAS_SIPREC
/*
 * Called to verify SIPREC metadata in mid-dialog requests (re-INVITE/UPDATE).
 * This callback extracts metadata and re-applies the account verification
 * policy (e.g. siprec_require_label) via pjsip_siprec_verify_update(), like
 * pjsip_siprec_verify_request() does for the initial INVITE.
 */
static pj_status_t pjsua_call_on_verify_siprec_update(
                                    pjsip_inv_session *inv,
                                    struct pjsip_inv_on_verify_siprec_cb_param *param)
{
    pjsua_call *call;
    pjsip_siprec_verify_setting setting;
    pj_status_t status;
    pjsip_rx_data *rdata = param->rdata;
    pj_str_t *metadata = param->metadata;
    pjsip_tx_data **p_tdata = param->p_tdata;

    PJ_ASSERT_RETURN(inv && rdata, PJ_EINVAL);

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    if (!call) {
        PJ_LOG(3,(THIS_FILE,
                  "SIPREC verify callback called but call not found"));
        return PJ_SUCCESS;
    }

    /* Initialize output */
    metadata->ptr = NULL;
    metadata->slen = 0;
    if (p_tdata)
        *p_tdata = NULL;

    /* Only process if SIPREC is required for this call */
    if (!(inv->options & PJSIP_INV_REQUIRE_SIPREC))
        return PJ_SUCCESS;

    /* Re-apply the account verification policy to the update. */
    pjsip_siprec_verify_setting_default(&setting);
    setting.require_label =
        pjsua_var.acc[call->acc_id].cfg.siprec_require_label;
    setting.require_metadata =
        pjsua_var.acc[call->acc_id].cfg.siprec_require_metadata;

    status = pjsip_siprec_verify_update(rdata, metadata, inv->dlg,
                                        pjsua_var.endpt, p_tdata,
                                        &setting);
    if (status == PJ_ENOTFOUND) {
        PJ_LOG(5,(THIS_FILE,
                  "SIPREC metadata not found in mid-dialog request"));
    }

    return status;
}

/*
 * Called when SIPREC metadata is updated via mid-dialog re-INVITE/UPDATE.
 * This keeps the call's cached metadata (call->siprec_metadata) current
 * and forwards the notification to the application.
 */
static void pjsua_call_on_siprec_metadata_update(
                                    pjsip_inv_session *inv,
                                    struct pjsip_inv_on_siprec_metadata_cb_param *param)
{
    pjsua_call *call;
    pj_str_t prev_metadata;
    const pj_str_t *old_metadata = param->old_metadata;
    const pj_str_t *new_metadata = param->new_metadata;
    pjsip_rx_data *rdata = param->rdata;

    PJ_UNUSED_ARG(old_metadata);

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    if (!call) {
        PJ_LOG(3,(THIS_FILE,
                  "SIPREC metadata update callback called but call not found"));
        return;
    }

    /* Update the call's cached metadata so it reflects the ongoing
     * recording session. The copy lives in the call's long term pool and
     * is only reallocated when a larger document arrives, so frequent
     * updates do not accumulate memory.
     */
    prev_metadata = call->siprec_metadata;

    if (new_metadata && new_metadata->slen > 0 && call->inv) {
        /* Snapshot the old document, as the cache buffer may be
         * overwritten in place below, which would otherwise make the
         * application see the new document as old_metadata. The snapshot
         * lives in the provisional pool, recycled after the notification.
         */
        if (prev_metadata.slen > 0) {
            pj_str_t snapshot;

            snapshot.ptr = (char*)
                pj_pool_alloc(inv->pool_prov, prev_metadata.slen);
            if (snapshot.ptr) {
                pj_memcpy(snapshot.ptr, prev_metadata.ptr,
                          prev_metadata.slen);
                snapshot.slen = prev_metadata.slen;
                prev_metadata = snapshot;
            } else {
                /* Pass NULL old_metadata rather than aliased bytes. */
                prev_metadata.slen = 0;
            }
        }

        if ((pj_size_t)new_metadata->slen > call->siprec_metadata_cap) {
            call->siprec_metadata.ptr = (char*)
                pj_pool_alloc(call->inv->pool, new_metadata->slen);
            call->siprec_metadata_cap = new_metadata->slen;
        }
        pj_memcpy(call->siprec_metadata.ptr, new_metadata->ptr,
                  new_metadata->slen);
        call->siprec_metadata.slen = new_metadata->slen;
    }

    if (pjsua_var.ua_cfg.cb.on_call_siprec_metadata_update) {
        (*pjsua_var.ua_cfg.cb.on_call_siprec_metadata_update)(
            call->index,
            prev_metadata.slen > 0 ? &prev_metadata : NULL,
            new_metadata, rdata);
    }
}
#endif


/*
 * Called to generate new offer.
 */
static void pjsua_call_on_create_offer(pjsip_inv_session *inv,
                                       pjmedia_sdp_session **offer)
{
    pjsua_call *call;
    pjsua_call_setting opt;
    pj_status_t status;
    unsigned mi;

    pj_log_push_indent();

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    if (call->hanging_up || pjsua_call_media_is_changing(call)) {
        *offer = NULL;
        PJ_LOG(1,(THIS_FILE, "Unable to create offer%s",
                  call->hanging_up? ", call hanging up":
                  ERR_MEDIA_CHANGING));
        goto on_return;
    }

    if (pjsua_call_media_is_app_managed(call)) {
        *offer = NULL;
        goto on_return;
    }
    
#if RESTART_ICE_ON_REINVITE

    /* Ticket #1783, RFC 5245 section 12.5:
     * If an agent receives a mid-dialog re-INVITE that contains no offer,
     * it MUST restart ICE for each media stream and go through the process
     * of gathering new candidates.
     */
    for (mi=0; mi<call->med_cnt; ++mi) {
        pjsua_call_media *call_med = &call->media[mi];
        pjmedia_transport_info tpinfo;
        pjmedia_ice_transport_info *ice_info;

        /* Check if the media is using ICE */
        pjmedia_transport_info_init(&tpinfo);
        pjmedia_transport_get_info(call_med->tp, &tpinfo);
        ice_info = (pjmedia_ice_transport_info*)
                    pjmedia_transport_info_get_spc_info(
                        &tpinfo, PJMEDIA_TRANSPORT_TYPE_ICE);
        if (!ice_info)
            continue;

        /* Stop and re-init ICE stream transport.
         * According to RFC 5245 section 9.1.1.1, during ICE restart,
         * media can continue to be sent to the previously validated pair.
         */
        pjmedia_transport_media_stop(call_med->tp);
        pjmedia_transport_media_create(call_med->tp, call->inv->pool_prov,
                                       (call_med->enable_rtcp_mux?
                                        PJMEDIA_TPMED_RTCP_MUX: 0),
                                       NULL, mi);

        PJ_LOG(4, (THIS_FILE, "Restarting ICE for media %d", mi));
    }
#endif

    pjsua_call_cleanup_flag(&call->opt);
    opt = call->opt;

    if (pjsua_var.ua_cfg.cb.on_call_tx_offer) {
        (*pjsua_var.ua_cfg.cb.on_call_tx_offer)(call->index, NULL, &opt);
    }

    /* We may need to re-initialize media before creating SDP */
    if (call->med_prov_cnt == 0 || pjsua_var.ua_cfg.cb.on_call_tx_offer) {
        status = apply_call_setting(call, &opt, NULL);
        if (status != PJ_SUCCESS)
            goto on_return;
    }

    /* See if we've put call on hold. */
    if (call->local_hold) {
        PJ_LOG(4,(THIS_FILE,
                  "Call %d: call is on-hold locally, creating call-hold SDP ",
                  call->index));
        status = create_sdp_of_call_hold( call, offer );
    } else {
        PJ_LOG(4,(THIS_FILE, "Call %d: asked to send a new offer",
                  call->index));

        status = pjsua_media_channel_create_sdp(call->index,
                                                call->inv->pool_prov,
                                                NULL, offer, NULL);
    }

    if (status != PJ_SUCCESS) {
        pjsua_perror(THIS_FILE, "Unable to create local SDP", status);
        goto on_return;
    }

on_return:
    pj_log_pop_indent();
}


/*
 * Callback called by event framework when the xfer subscription state
 * has changed.
 */
static void xfer_client_on_evsub_state( pjsip_evsub *sub, pjsip_event *event)
{

    PJ_UNUSED_ARG(event);

    pj_log_push_indent();

    /*
     * When subscription is accepted (got 200/OK to REFER), check if
     * subscription suppressed.
     */
    if (pjsip_evsub_get_state(sub) == PJSIP_EVSUB_STATE_ACCEPTED) {

        pjsip_rx_data *rdata;
        pjsip_generic_string_hdr *refer_sub;
        const pj_str_t REFER_SUB = { "Refer-Sub", 9 };
        pjsua_call *call;

        call = (pjsua_call*) pjsip_evsub_get_mod_data(sub, pjsua_var.mod.id);

        /* Must be receipt of response message */
        pj_assert(event->type == PJSIP_EVENT_TSX_STATE &&
                  event->body.tsx_state.type == PJSIP_EVENT_RX_MSG);
        rdata = event->body.tsx_state.src.rdata;

        /* Find Refer-Sub header */
        refer_sub = (pjsip_generic_string_hdr*)
                    pjsip_msg_find_hdr_by_name(rdata->msg_info.msg,
                                               &REFER_SUB, NULL);

        /* Check if subscription is suppressed */
        if (refer_sub && pj_stricmp2(&refer_sub->hvalue, "false")==0) {
            /* Since no subscription is desired, assume that call has been
             * transferred successfully.
             */
            if (call && !call->hanging_up &&
                pjsua_var.ua_cfg.cb.on_call_transfer_status)
            {
                const pj_str_t ACCEPTED = { "Accepted", 8 };
                pj_bool_t cont = PJ_FALSE;
                (*pjsua_var.ua_cfg.cb.on_call_transfer_status)(call->index,
                                                               200,
                                                               &ACCEPTED,
                                                               PJ_TRUE,
                                                               &cont);
            }

            /* Yes, subscription is suppressed.
             * Terminate our subscription now.
             */
            PJ_LOG(4,(THIS_FILE, "Xfer subscription suppressed, terminating "
                                 "event subcription..."));
            pjsip_evsub_terminate(sub, PJ_TRUE);

        } else {
            /* Notify application about call transfer progress.
             * Initially notify with 100/Accepted status.
             */
            if (call && !call->hanging_up &&
                pjsua_var.ua_cfg.cb.on_call_transfer_status)
            {
                const pj_str_t ACCEPTED = { "Accepted", 8 };
                pj_bool_t cont = PJ_FALSE;
                (*pjsua_var.ua_cfg.cb.on_call_transfer_status)(call->index,
                                                               100,
                                                               &ACCEPTED,
                                                               PJ_FALSE,
                                                               &cont);
            }
        }
    }
    /*
     * On incoming NOTIFY or an error response, notify application about call 
     * transfer progress.
     */
    else if (pjsip_evsub_get_state(sub) == PJSIP_EVSUB_STATE_ACTIVE ||
             pjsip_evsub_get_state(sub) == PJSIP_EVSUB_STATE_TERMINATED)
    {
        pjsua_call *call;
        pjsip_msg *msg;
        pjsip_msg_body *body;
        pjsip_status_line status_line;
        pj_bool_t is_last;
        pj_bool_t cont;
        pj_status_t status;

        call = (pjsua_call*) pjsip_evsub_get_mod_data(sub, pjsua_var.mod.id);

        /* When subscription is terminated, clear the xfer_sub member of
         * the inv_data.
         */
        if (pjsip_evsub_get_state(sub) == PJSIP_EVSUB_STATE_TERMINATED) {
            pjsip_evsub_set_mod_data(sub, pjsua_var.mod.id, NULL);
            PJ_LOG(4,(THIS_FILE, "Xfer client subscription terminated"));

        }

        if (!call || call->hanging_up || !event ||
            !pjsua_var.ua_cfg.cb.on_call_transfer_status)
        {
            /* Application is not interested with call progress status */
            goto on_return;
        }
        
        if (event->type == PJSIP_EVENT_TSX_STATE &&
            event->body.tsx_state.type == PJSIP_EVENT_RX_MSG)
        {
            pjsip_rx_data *rdata;

            rdata = event->body.tsx_state.src.rdata;
            msg = rdata->msg_info.msg;

            /* This better be a NOTIFY request */
            if (pjsip_method_cmp(&msg->line.req.method, 
                                 pjsip_get_notify_method()) == 0) 
            {
                /* Check if there's body */
                body = msg->body;
                if (!body) {
                    PJ_LOG(2, (THIS_FILE,
                               "Warning: received NOTIFY without message "
                               "body"));
                    goto on_return;
                }

                /* Check for appropriate content */
                if (pj_stricmp2(&body->content_type.type, "message") != 0 ||
                    pj_stricmp2(&body->content_type.subtype, "sipfrag") != 0)
                {
                    PJ_LOG(2, (THIS_FILE,
                               "Warning: received NOTIFY with non "
                               "message/sipfrag content"));
                    goto on_return;
                }

                /* Try to parse the content */
                status = pjsip_parse_status_line((char*)body->data, body->len,
                                                 &status_line);
                if (status != PJ_SUCCESS) {
                    PJ_LOG(2, (THIS_FILE,
                               "Warning: received NOTIFY with invalid "
                               "message/sipfrag content"));
                    goto on_return;
                }
            } else {
                status_line.code = msg->line.status.code;
                status_line.reason = msg->line.status.reason;
            }
        } else {
            status_line.code = 500;
            status_line.reason = *pjsip_get_status_text(500);
        }

        /* Notify application */
        is_last = (pjsip_evsub_get_state(sub)==PJSIP_EVSUB_STATE_TERMINATED);
        cont = !is_last;
        (*pjsua_var.ua_cfg.cb.on_call_transfer_status)(call->index,
                                                       status_line.code,
                                                       &status_line.reason,
                                                       is_last, &cont);

        if (!cont) {
            pjsip_evsub_set_mod_data(sub, pjsua_var.mod.id, NULL);
        }

        /* If the call transfer has completed but the subscription is
         * not terminated, terminate it now.
         */
        if (status_line.code/100 == 2 && !is_last) {
            pjsip_tx_data *tdata;

            status = pjsip_evsub_initiate(sub, pjsip_get_subscribe_method(),
                                          0, &tdata);
            if (status == PJ_SUCCESS)
                status = pjsip_evsub_send_request(sub, tdata);
        }
    }

on_return:
    pj_log_pop_indent();
}


/*
 * Callback called by event framework when the xfer subscription state
 * has changed.
 */
static void xfer_server_on_evsub_state( pjsip_evsub *sub, pjsip_event *event)
{
    PJ_UNUSED_ARG(event);

    pj_log_push_indent();

    /*
     * When subscription is terminated, clear the xfer_sub member of
     * the inv_data.
     */
    if (pjsip_evsub_get_state(sub) == PJSIP_EVSUB_STATE_TERMINATED) {
        pjsua_call *call;

        call = (pjsua_call*) pjsip_evsub_get_mod_data(sub, pjsua_var.mod.id);
        if (!call)
            goto on_return;

        pjsip_evsub_set_mod_data(sub, pjsua_var.mod.id, NULL);
        call->xfer_sub = NULL;

        PJ_LOG(4,(THIS_FILE, "Xfer server subscription terminated"));
    }

on_return:
    pj_log_pop_indent();
}


/*
 * Follow transfer (REFER) request.
 */
static void on_call_transferred( pjsip_inv_session *inv,
                                pjsip_rx_data *rdata )
{
    pj_status_t status;
    pjsip_tx_data *tdata;
    pjsua_call *existing_call;
    int new_call;
    const pj_str_t str_refer_to = { "Refer-To", 8};
    const pj_str_t str_refer_to_s = { "r", 1 };
    const pj_str_t str_no_refer_to = { "Missing Refer-To", 16 };
    const pj_str_t str_multi_refer_to = { "Multiple Refer-To", 17 };
    const pj_str_t str_refer_sub = { "Refer-Sub", 9 };
    const pj_str_t str_ref_by = { "Referred-By", 11 };
    pjsip_generic_string_hdr *refer_to;
    pjsip_generic_string_hdr *refer_sub;
    pjsip_hdr *ref_by_hdr;
    pj_bool_t no_refer_sub = PJ_FALSE;
    char *uri;
    pjsua_msg_data msg_data;
    pj_str_t tmp;
    pjsip_status_code code;
    pjsip_evsub *sub;
    pjsua_call_setting call_opt;
    pjsua_call_op_param param;

    pj_log_push_indent();

    existing_call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    if (existing_call->hanging_up) {
        pjsip_dlg_respond( inv->dlg, rdata, 487, NULL, NULL, NULL);
        goto on_return;
    }

    /* Find the Refer-To header */
    refer_to = (pjsip_generic_string_hdr*)
        pjsip_msg_find_hdr_by_names(rdata->msg_info.msg, &str_refer_to,
                                    &str_refer_to_s, NULL);

    if (refer_to == NULL || refer_to->hvalue.slen == 0) {
        /* Invalid Request.
         * No Refer-To header!
         */
        PJ_LOG(4,(THIS_FILE, "Received REFER without Refer-To URI!"));
        pjsip_dlg_respond( inv->dlg, rdata, 400, &str_no_refer_to, NULL,
                           NULL);
        goto on_return;
    }

    /* RFC 3515 section 2.4.2: exactly one Refer-To is allowed */
    if (pjsip_msg_find_hdr_by_names(rdata->msg_info.msg, &str_refer_to,
                                    &str_refer_to_s, refer_to->next))
    {
        PJ_LOG(4,(THIS_FILE, "Received REFER with multiple Refer-To "
                             "headers"));
        pjsip_dlg_respond( inv->dlg, rdata, 400, &str_multi_refer_to, NULL,
                           NULL);
        goto on_return;
    }

    /* Automatic transfers cannot supply application-managed SDP. */
    if (pjsua_call_media_is_app_managed(existing_call) ||
        acc_media_app_managed_default(existing_call->acc_id))
    {
        PJ_LOG(3,(THIS_FILE, "Rejecting REFER for app-managed call %d",
                             existing_call->index));
        pjsip_dlg_respond(inv->dlg, rdata, PJSIP_SC_NOT_ACCEPTABLE_HERE,
                          NULL, NULL, NULL);
        goto on_return;
    }

    /* Find optional Refer-Sub header */
    refer_sub = (pjsip_generic_string_hdr*)
        pjsip_msg_find_hdr_by_name(rdata->msg_info.msg, &str_refer_sub, NULL);

    if (refer_sub) {
        if (pj_strnicmp2(&refer_sub->hvalue, "true", 4)!=0)
            no_refer_sub = PJ_TRUE;
    }

    /* Find optional Referred-By header (to be copied onto outgoing INVITE
     * request.
     */
    ref_by_hdr = (pjsip_hdr*)
                 pjsip_msg_find_hdr_by_name(rdata->msg_info.msg, &str_ref_by,
                                            NULL);

    /* Notify callback */
    code = PJSIP_SC_ACCEPTED;
    if (pjsua_var.ua_cfg.cb.on_call_transfer_request) {
        (*pjsua_var.ua_cfg.cb.on_call_transfer_request)(existing_call->index,
                                                        &refer_to->hvalue,
                                                        &code);
    }

    pjsua_call_cleanup_flag(&existing_call->opt);
    call_opt = existing_call->opt;
    if (pjsua_var.ua_cfg.cb.on_call_transfer_request2) {
        (*pjsua_var.ua_cfg.cb.on_call_transfer_request2)(existing_call->index,
                                                         &refer_to->hvalue,
                                                         &code,
                                                         &call_opt);
    }

    if (code < 200)
        code = PJSIP_SC_ACCEPTED;
    if (code < 300 && (call_opt.flag & PJSUA_CALL_MEDIA_APP_MANAGED))
        code = PJSIP_SC_NOT_ACCEPTABLE_HERE;
    if (code >= 300) {
        /* Application rejects call transfer request */
        pjsip_dlg_respond( inv->dlg, rdata, code, NULL, NULL, NULL);
        goto on_return;
    }

    /* The application may free it before make_call() copies it, e.g. in a
     * callback for the response or NOTIFY sent below.
     */
    tmp = call_opt.custom_call_id;
    pj_strdup(rdata->tp_info.pool, &call_opt.custom_call_id, &tmp);

    PJ_LOG(3,(THIS_FILE, "Call to %.*s is being transferred to %.*s",
              (int)inv->dlg->remote.info_str.slen,
              inv->dlg->remote.info_str.ptr,
              (int)refer_to->hvalue.slen,
              refer_to->hvalue.ptr));

    if (no_refer_sub) {
        /*
         * Always answer with 2xx.
         */
        pjsip_tx_data *tdata2;
        const pj_str_t str_false = { "false", 5};
        pjsip_hdr *hdr;

        status = pjsip_dlg_create_response(inv->dlg, rdata, code, NULL,
                                           &tdata2);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to create 2xx response to REFER",
                         status);
            goto on_return;
        }

        /* Add Refer-Sub header */
        hdr = (pjsip_hdr*)
               pjsip_generic_string_hdr_create(tdata2->pool, &str_refer_sub,
                                              &str_false);
        pjsip_msg_add_hdr(tdata2->msg, hdr);


        /* Send answer */
        status = pjsip_dlg_send_response(inv->dlg, pjsip_rdata_get_tsx(rdata),
                                         tdata2);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to create 2xx response to REFER",
                         status);
            goto on_return;
        }

        /* Don't have subscription */
        sub = NULL;

    } else {
        struct pjsip_evsub_user xfer_cb;
        pjsip_hdr hdr_list;

        /* Init callback */
        pj_bzero(&xfer_cb, sizeof(xfer_cb));
        xfer_cb.on_evsub_state = &xfer_server_on_evsub_state;

        /* Init additional header list to be sent with REFER response */
        pj_list_init(&hdr_list);

        /* Create transferee event subscription */
        status = pjsip_xfer_create_uas( inv->dlg, &xfer_cb, rdata, &sub);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to create xfer uas", status);
            pjsip_dlg_respond( inv->dlg, rdata, 500, NULL, NULL, NULL);
            goto on_return;
        }

        /* If there's Refer-Sub header and the value is "true", send back
         * Refer-Sub in the response with value "true" too.
         */
        if (refer_sub) {
            const pj_str_t str_true = { "true", 4 };
            pjsip_hdr *hdr;

            hdr = (pjsip_hdr*)
                   pjsip_generic_string_hdr_create(inv->dlg->pool,
                                                   &str_refer_sub,
                                                   &str_true);
            pj_list_push_back(&hdr_list, hdr);

        }

        /* Accept the REFER request, send 2xx. */
        pjsip_xfer_accept(sub, rdata, code, &hdr_list);

        /* Create initial NOTIFY request */
        status = pjsip_xfer_notify( sub, PJSIP_EVSUB_STATE_ACTIVE,
                                    100, NULL, &tdata);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to create NOTIFY to REFER",
                         status);
            goto on_return;
        }

        /* Send initial NOTIFY request */
        status = pjsip_xfer_send_request( sub, tdata);
        if (status != PJ_SUCCESS) {
            pjsua_perror(THIS_FILE, "Unable to send NOTIFY to REFER", status);
            goto on_return;
        }
    }

    /* We're cheating here.
     * We need to get a null terminated string from a pj_str_t.
     * So grab the pointer from the hvalue and NULL terminate it, knowing
     * that the NULL position will be occupied by a newline.
     */
    uri = refer_to->hvalue.ptr;
    uri[refer_to->hvalue.slen] = '\0';

    /* Init msg_data */
    pjsua_msg_data_init(&msg_data);

    /* If Referred-By header is present in the REFER request, copy this
     * to the outgoing INVITE request.
     */
    if (ref_by_hdr != NULL) {
        pjsip_hdr *dup = (pjsip_hdr*)
                         pjsip_hdr_clone(rdata->tp_info.pool, ref_by_hdr);
        pj_list_push_back(&msg_data.hdr_list, dup);
    }

    /* Now make the outgoing call.
     * Note that the user_data of the new call is initialized to the
     * original call, it is needed by PJSUA2 to update its states.
     * While PJSUA app can always override it anytime.
     */
    tmp = pj_str(uri);
    pjsua_call_op_param_default(&param);
    param.opt = &call_opt;
    param.msg_data = &msg_data;
    status = make_call(existing_call->acc_id, &tmp, &param, existing_call,
                       &new_call);
    if (status != PJ_SUCCESS) {

        /* Notify xferer about the error (if we have subscription) */
        if (sub) {
            status = pjsip_xfer_notify(sub, PJSIP_EVSUB_STATE_TERMINATED,
                                       500, NULL, &tdata);
            if (status != PJ_SUCCESS) {
                pjsua_perror(THIS_FILE, "Unable to create NOTIFY to REFER",
                              status);
                goto on_return;
            }
            status = pjsip_xfer_send_request(sub, tdata);
            if (status != PJ_SUCCESS) {
                pjsua_perror(THIS_FILE, "Unable to send NOTIFY to REFER",
                              status);
                goto on_return;
            }
        }
        goto on_return;
    }

    if (sub) {
        /* Put the server subscription in inv_data.
         * Subsequent state changed in pjsua_inv_on_state_changed() will be
         * reported back to the server subscription.
         */
        pjsua_var.calls[new_call].xfer_sub = sub;

        /* Put the invite_data in the subscription. */
        pjsip_evsub_set_mod_data(sub, pjsua_var.mod.id,
                                 &pjsua_var.calls[new_call]);
    }

on_return:
    pj_log_pop_indent();
}



/*
 * This callback is called when transaction state has changed in INVITE
 * session. We use this to trap:
 *  - incoming REFER request.
 *  - incoming MESSAGE request.
 */
static void pjsua_call_on_tsx_state_changed(pjsip_inv_session *inv,
                                            pjsip_transaction *tsx,
                                            pjsip_event *e)
{
    /* Incoming INFO request for media control, DTMF, trickle ICE, etc. */
    const pj_str_t STR_APPLICATION       = { "application", 11};
    const pj_str_t STR_MEDIA_CONTROL_XML = { "media_control+xml", 17 };
    const pj_str_t STR_DTMF_RELAY        = { "dtmf-relay", 10 };
    const pj_str_t STR_TRICKLE_ICE_SDP   = { "trickle-ice-sdpfrag", 19 };

    pjsua_call *call;

    pj_log_push_indent();

    call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];

    if (call == NULL)
        goto on_return;

    if (call->inv == NULL || call->hanging_up) {
        /* Call has been disconnected. */
        goto on_return;
    }

    /* Stale callback guard (see comment in pjsua_call_on_media_update).
     * The inv firing this tsx-state callback may belong to a dialog
     * whose call slot has already been recycled into a new dialog.
     * Acting on the slot's current state would corrupt the new dialog
     * (e.g. pjsua_media_prov_revert further below would zero
     * med_prov_cnt of the new dialog and trip the assertion in
     * pjsua_media_channel_update). Drop the stale event.
     */
    if (call->inv != inv) {
        PJ_LOG(4, (THIS_FILE,
                   "Ignoring stale tsx-state event on call %d "
                   "(inv %p != current %p, cseq=%d)",
                   call->index, inv, (void*)call->inv,
                   tsx ? (int)tsx->cseq : -1));
        goto on_return;
    }

    /* Our offer may have ended with this request, also when it was
     * challenged: check it before the app is told.
     */
    if (tsx->role == PJSIP_ROLE_UAC &&
        tsx->state >= PJSIP_TSX_STATE_COMPLETED &&
        (tsx->method.id == PJSIP_INVITE_METHOD ||
         pjsip_method_cmp(&tsx->method, &pjsip_update_method) == 0))
    {
        call_check_offer(call, tsx->status_code);
    }

    /* https://github.com/pjsip/pjproject/issues/1452:
     *    If a request is retried due to 401/407 challenge, don't process the
     *    transaction first but wait until we've retried it.
     */
    if (tsx->role == PJSIP_ROLE_UAC &&
        (tsx->status_code==401 || tsx->status_code==407) &&
        tsx->last_tx && tsx->last_tx->auth_retry)
    {
        goto on_return;
    }

    /* Notify application callback first */
    if (!call->hanging_up && pjsua_var.ua_cfg.cb.on_call_tsx_state) {
        (*pjsua_var.ua_cfg.cb.on_call_tsx_state)(call->index, tsx, e);
    }

    if (tsx->role==PJSIP_ROLE_UAS &&
        tsx->state==PJSIP_TSX_STATE_TRYING &&
        pjsip_method_cmp(&tsx->method, pjsip_get_refer_method())==0)
    {
        /*
         * Incoming REFER request.
         */
        on_call_transferred(call->inv, e->body.tsx_state.src.rdata);

    }
    else if (tsx->role==PJSIP_ROLE_UAS &&
             tsx->state==PJSIP_TSX_STATE_TRYING &&
             pjsip_method_cmp(&tsx->method, &pjsip_message_method)==0)
    {
        /*
         * Incoming MESSAGE request!
         */
        pjsip_rx_data *rdata;
        pjsip_accept_hdr *accept_hdr;

        rdata = e->body.tsx_state.src.rdata;

        /* Request MUST have message body, with Content-Type equal to
         * "text/plain".
         */
        if (pjsua_im_accept_pager(rdata, &accept_hdr) == PJ_FALSE) {

            pjsip_hdr hdr_list;

            pj_list_init(&hdr_list);
            pj_list_push_back(&hdr_list, accept_hdr);

            pjsip_dlg_respond( inv->dlg, rdata, PJSIP_SC_NOT_ACCEPTABLE_HERE,
                               NULL, &hdr_list, NULL );
            goto on_return;
        }

        /* Respond with 200 first, so that remote doesn't retransmit in case
         * the UI takes too long to process the message.
         */
        pjsip_dlg_respond( inv->dlg, rdata, 200, NULL, NULL, NULL);

        /* Process MESSAGE request */
        pjsua_im_process_pager(call->index, &inv->dlg->remote.info_str,
                               &inv->dlg->local.info_str, rdata);

    }
    else if (e->type == PJSIP_EVENT_TSX_STATE &&
            tsx->role == PJSIP_ROLE_UAC &&
            pjsip_method_cmp(&tsx->method, &pjsip_message_method)==0 &&
            (tsx->state == PJSIP_TSX_STATE_COMPLETED ||
            (tsx->state == PJSIP_TSX_STATE_TERMINATED &&
            e->body.tsx_state.prev_state != PJSIP_TSX_STATE_COMPLETED)))
    {
        /* Handle outgoing pager status */
        if (tsx->status_code >= 200) {
            pjsua_im_data *im_data;

            im_data = (pjsua_im_data*) tsx->mod_data[pjsua_var.mod.id];
            /* im_data can be NULL if this is typing indication */

            if (im_data) {
                pj_str_t im_body = im_data->body;
                if (im_body.slen==0 && tsx->last_tx) {
                    pjsip_msg_body *body = tsx->last_tx->msg->body;
                    pj_strset(&im_body, body->data, body->len);
                }

                if (pjsua_var.ua_cfg.cb.on_pager_status) {
                        pjsua_var.ua_cfg.cb.on_pager_status(im_data->call_id,
                                                            &im_data->to,
                                                            &im_body,
                                                            im_data->user_data,
                                                            (pjsip_status_code)
                                                            tsx->status_code,
                                                            &tsx->status_text);
                }

                if (pjsua_var.ua_cfg.cb.on_pager_status2) {
                    pjsip_rx_data* rdata;

                    if (e->body.tsx_state.type == PJSIP_EVENT_RX_MSG)
                    rdata = e->body.tsx_state.src.rdata;
                    else
                    rdata = NULL;

                    pjsua_var.ua_cfg.cb.on_pager_status2(im_data->call_id,
                                                        &im_data->to,
                                                        &im_body,
                                                        im_data->user_data,
                                                        (pjsip_status_code)
                                                            tsx->status_code,
                                                        &tsx->status_text,
                                                        tsx->last_tx,
                                                        rdata, im_data->acc_id);
                }
            }
        }
    } else if (tsx->role == PJSIP_ROLE_UAC &&
               pjsip_method_cmp(&tsx->method, pjsip_get_invite_method())==0 &&
               tsx->state >= PJSIP_TSX_STATE_COMPLETED &&
               e->body.tsx_state.prev_state < PJSIP_TSX_STATE_COMPLETED &&
               tsx->status_code/100 == 2)
    {
        /* If we have sent CANCEL and the original INVITE returns a 2xx,
         * we then send BYE.
         */
        if (call->hanging_up) {
            pj_str_t reason = pj_str("Cancelling call");
            PJ_LOG(3,(THIS_FILE, "Unsuccessful in cancelling the original "
                      "INVITE for call %d due to %d response, sending BYE "
                      "instead", call->index, tsx->status_code));
            call_disconnect(call->inv, PJSIP_SC_OK, &reason);
        }
    } else if (tsx->role==PJSIP_ROLE_UAS &&
               tsx->state==PJSIP_TSX_STATE_TRYING &&
               pjsip_method_cmp(&tsx->method, &pjsip_info_method)==0)
    {
        const pj_str_t STR_INFO_PKG = { "Info-Package", 12 };
        const pj_str_t STR_TRICKLE_ICE = { "trickle-ice", 11 };
        pjsip_rx_data *rdata = e->body.tsx_state.src.rdata;
        pjsip_msg_body *body = rdata->msg_info.msg->body;
        pjsip_generic_string_hdr *pkg_hdr;
        pj_str_t pkg = {"", 0};

        pkg_hdr = (pjsip_generic_string_hdr*)
                  pjsip_msg_find_hdr_by_name(rdata->msg_info.msg,
                                             &STR_INFO_PKG, NULL);
        if (pkg_hdr && pkg_hdr->hvalue.slen) {
            char *semi;

            pkg = pkg_hdr->hvalue;
            semi = (char*)pj_memchr(pkg.ptr, ';', pkg.slen);
            if (semi)
                pkg.slen = semi - pkg.ptr;
            pj_strtrim(&pkg);
        }

        /* RFC 6086 section 4.2.2: reject an unsupported Info Package with
         * 469, listing the supported ones in Recv-Info.
         */
        if (pkg_hdr && (!call->trickle_ice.enabled ||
                        pj_stricmp(&pkg, &STR_TRICKLE_ICE) != 0))
        {
            const pj_str_t STR_RECV_INFO = { "Recv-Info", 9 };
            pj_str_t recv_info = {NULL, 0};
            pjsip_tx_data *tdata;
            pj_status_t status;

            PJ_LOG(4,(THIS_FILE, "Call %d: rejecting INFO with unsupported "
                      "Info-Package '%.*s'", call->index,
                      (int)pkg.slen, pkg.ptr));

            if (call->trickle_ice.enabled)
                recv_info = STR_TRICKLE_ICE;

            status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                                 PJSIP_SC_BAD_INFO_PACKAGE,
                                                 NULL, &tdata);
            if (status == PJ_SUCCESS) {
                pjsip_generic_string_hdr *h;

                h = pjsip_generic_string_hdr_create(tdata->pool,
                                                    &STR_RECV_INFO,
                                                    &recv_info);
                pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)h);
                status = pjsip_tsx_send_msg(tsx, tdata);
                if (status != PJ_SUCCESS)
                    pjsip_tx_data_dec_ref(tdata);
            }
        }

        /* Check Media Control content in the INFO message */
        else if (body && body->len &&
            pj_stricmp(&body->content_type.type, &STR_APPLICATION)==0 &&
            pj_stricmp(&body->content_type.subtype, &STR_MEDIA_CONTROL_XML)==0)
        {
            pjsip_tx_data *tdata;
            pj_str_t control_st;
            pj_status_t status;

            /* Apply and answer the INFO request */
            pj_strset(&control_st, (char*)body->data, body->len);
            status = pjsua_media_apply_xml_control(call->index, &control_st);
            if (status == PJ_SUCCESS) {
                status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                                     200, NULL, &tdata);
            } else {
                status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                                     400, NULL, &tdata);
            }
            if (status == PJ_SUCCESS) {
                status = pjsip_tsx_send_msg(tsx, tdata);
                if (status != PJ_SUCCESS)
                    pjsip_tx_data_dec_ref(tdata);
            }
        }

        /* Check DTMF content in the INFO message */
        else if (body && body->len &&
                 pj_stricmp(&body->content_type.type, &STR_APPLICATION)==0 &&
                 pj_stricmp(&body->content_type.subtype, &STR_DTMF_RELAY)==0)
        {
            pjsip_tx_data *tdata;
            pj_status_t status;
            pj_bool_t is_handled = PJ_FALSE;

            if (pjsua_var.ua_cfg.cb.on_dtmf_digit2 ||
                pjsua_var.ua_cfg.cb.on_dtmf_event)
            {
                pjsua_dtmf_info info = {0};
                pj_str_t delim, token, input;
                pj_ssize_t found_idx;

                delim = pj_str("\r\n");
                pj_strset(&input, (char*)body->data, body->len);
                found_idx = pj_strtok(&input, &delim, &token, 0);
                if (found_idx != input.slen) {
                    /* Get signal/digit */
                    const pj_str_t STR_SIGNAL = { "Signal", 6 };
                    const pj_str_t STR_DURATION = { "Duration", 8 };
                    char *val;
                    pj_ssize_t count_equal_sign;

                    val = pj_strstr(&input, &STR_SIGNAL);
                    if (val) {
                        char* p = val + STR_SIGNAL.slen;
                        count_equal_sign = 0;
                        while ((p - input.ptr < input.slen) && (*p == ' ' || *p == '=')) {
                            if(*p == '=')
                                count_equal_sign++;
                            ++p;
                        }

                        if (count_equal_sign == 1 && (p - input.ptr < input.slen)) {
                            info.digit = *p;
                            is_handled = PJ_TRUE;
                        } else {
                            PJ_LOG(2, (THIS_FILE, "Invalid dtmf-relay format"));
                        }

                        /* Get duration, from the rest after the first line */
                        input.slen -= (token.ptr + token.slen - input.ptr);
                        input.ptr = token.ptr + token.slen;

                        val = pj_strstr(&input, &STR_DURATION);
                        if (val && is_handled) {
                            pj_str_t val_str;
                            char* ptr = val + STR_DURATION.slen;
                            count_equal_sign = 0;
                            while ((ptr - input.ptr < input.slen) &&
                                   (*ptr == ' ' || *ptr == '='))
                            {
                                if (*ptr == '=')
                                    count_equal_sign++;
                                ++ptr;
                            }

                            if ((count_equal_sign == 1) &&
                                (ptr - input.ptr < input.slen))
                            {
                                val_str.ptr = ptr;
                                val_str.slen = input.slen - (ptr - input.ptr);
                                info.duration = (unsigned)pj_strtoul(&val_str);
                            } else {
                                info.duration = PJSUA_UNKNOWN_DTMF_DURATION;
                                is_handled = PJ_FALSE;
                                PJ_LOG(2, (THIS_FILE,
                                           "Invalid dtmf-relay format"));
                            }
                        }

                        if (is_handled) {
                            info.method = PJSUA_DTMF_METHOD_SIP_INFO;
                            info.med_idx = -1;
                            if (pjsua_var.ua_cfg.cb.on_dtmf_event) {
                                pjsua_dtmf_event evt;
                                pj_timestamp begin_of_time, timestamp;
                                /* Use the current instant as the events start
                                 * time.
                                 */
                                begin_of_time.u64 = 0;
                                pj_get_timestamp(&timestamp);
                                evt.method = info.method;
                                evt.timestamp = pj_elapsed_msec(&begin_of_time,
                                                                &timestamp);
                                evt.digit = info.digit;
                                evt.duration = info.duration;
                                /* There is only one message indicating the full
                                 * duration of the digit.
                                 */
                                evt.flags = PJMEDIA_STREAM_DTMF_IS_END;
                                evt.med_idx = -1;
                                (*pjsua_var.ua_cfg.cb.on_dtmf_event)(call->index,
                                                                     &evt);
                            } else {
                                (*pjsua_var.ua_cfg.cb.on_dtmf_digit2)(call->index,
                                                                      &info);
                            }

                            status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                200, NULL, &tdata);
                            if (status == PJ_SUCCESS) {
                                status = pjsip_tsx_send_msg(tsx, tdata);
                                if (status != PJ_SUCCESS)
                                    pjsip_tx_data_dec_ref(tdata);
                            }
                        }
                    }
                }
            } 
            
            if (!is_handled) {
                status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                                     400, NULL, &tdata);
                if (status == PJ_SUCCESS) {
                    status = pjsip_tsx_send_msg(tsx, tdata);
                    if (status != PJ_SUCCESS)
                        pjsip_tx_data_dec_ref(tdata);
                }
            }
        }

        /* Check Trickle ICE content in the INFO message */
        else if (body && body->len &&
                 pj_stricmp(&body->content_type.type, &STR_APPLICATION)==0 &&
                 pj_stricmp(&body->content_type.subtype,
                            &STR_TRICKLE_ICE_SDP)==0)
        {
            pjsip_tx_data *tdata;
            pj_status_t status;

            /* Trickle ICE tasks:
             * - UAS receiving INFO, cease 18x retrans & start trickling
             */
            if (call->trickle_ice.enabled) {
                pjsua_ice_check_start_trickling(call, PJ_FALSE, e);

                /* Process the SIP INFO content */
                trickle_ice_recv_sip_info(call, rdata);

                /* Send 200 response, regardless */
                status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                                     200, NULL, &tdata);
            } else {
                /* Trickle ICE not enabled, send 400 response */
                status = pjsip_endpt_create_response(tsx->endpt, rdata,
                                                     400, NULL, &tdata);
            }
            if (status == PJ_SUCCESS) {
                status = pjsip_tsx_send_msg(tsx, tdata);
                if (status != PJ_SUCCESS)
                    pjsip_tx_data_dec_ref(tdata);
            }
        }

    } else if (tsx->role == PJSIP_ROLE_UAC && 
               pjsip_method_cmp(&tsx->method, &pjsip_info_method)==0 &&
               (tsx->state == PJSIP_TSX_STATE_COMPLETED ||
               (tsx->state == PJSIP_TSX_STATE_TERMINATED &&
                e->body.tsx_state.prev_state != PJSIP_TSX_STATE_COMPLETED)))
    {
        pjsip_msg_body *body = NULL;
        
        if (e->body.tsx_state.type == PJSIP_EVENT_TX_MSG)
            body = e->body.tsx_state.src.tdata->msg->body;
        else
            body = e->body.tsx_state.tsx->last_tx->msg->body;

        /* Check DTMF content in the INFO message */
        if (body && body->len &&
            pj_stricmp(&body->content_type.type, &STR_APPLICATION)==0 &&
            pj_stricmp(&body->content_type.subtype, &STR_DTMF_RELAY)==0)
        {
            /* Status of outgoing INFO request */
            if (tsx->status_code >= 200 && tsx->status_code < 300) {
                PJ_LOG(4,(THIS_FILE, 
                          "Call %d: DTMF sent successfully with INFO",
                          call->index));
            } else if (tsx->status_code >= 300) {
                PJ_LOG(4,(THIS_FILE, 
                          "Call %d: Failed to send DTMF with INFO: %d/%.*s",
                          call->index,
                          tsx->status_code,
                          (int)tsx->status_text.slen,
                          tsx->status_text.ptr));
            }
        }

        /* Check Trickle ICE content in the INFO message */
        else if (body && body->len &&
                 pj_stricmp(&body->content_type.type, &STR_APPLICATION)==0 &&
                 pj_stricmp(&body->content_type.subtype,
                            &STR_TRICKLE_ICE_SDP)==0)
        {
            /* Reset pending SIP INFO for Trickle ICE */
            call->trickle_ice.pending_info = PJ_FALSE;
        }
    } else if (inv->state < PJSIP_INV_STATE_CONFIRMED &&
               pjsip_method_cmp(&tsx->method, pjsip_get_invite_method())==0 &&
               tsx->state == PJSIP_TSX_STATE_PROCEEDING &&
               tsx->status_code/10 == 18)
    {
        /* Trickle ICE tasks:
         * - UAS sending 18x, start 18x retrans
         * - UAC receiving 18x, forcefully send SIP INFO & start trickling
         */
        pj_bool_t force = call->trickle_ice.trickling<PJSUA_OP_STATE_RUNNING;
        pjsua_ice_check_start_trickling(call, force, e);
    } else if (tsx->role == PJSIP_ROLE_UAS &&
               pjsip_method_cmp(&tsx->method, pjsip_get_prack_method())==0 &&
               tsx->state==PJSIP_TSX_STATE_TRYING)
    {
        /* Trickle ICE tasks:
         * - UAS receiving PRACK, start trickling
         */
        pjsua_ice_check_start_trickling(call, PJ_FALSE, e);
    }

on_return:
    pj_log_pop_indent();
}


/* Redirection handler */
static pjsip_redirect_op pjsua_call_on_redirected(pjsip_inv_session *inv,
                                                  const pjsip_uri *target,
                                                  const pjsip_event *e)
{
    pjsua_call *call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    pjsip_redirect_op op;

    pj_log_push_indent();

    if (!call->hanging_up && pjsua_var.ua_cfg.cb.on_call_redirected) {
        op = (*pjsua_var.ua_cfg.cb.on_call_redirected)(call->index,
                                                         target, e);
    } else {
        if (!call->hanging_up) {
            PJ_LOG(4,(THIS_FILE, "Unhandled redirection for call %d "
                      "(callback not implemented by application). "
                      "Disconnecting call.",
                      call->index));
        }
        op = PJSIP_REDIRECT_STOP;
    }

    pj_log_pop_indent();

    return op;
}

/*
 * UAC tsx termination override: ask the app whether to keep the call alive
 * when the invite session is about to be terminated due to 408/481 on an
 * in-dialog UAC request.
 */
static pj_bool_t pjsua_call_on_uac_tsx_terminate_session(
                                            pjsip_inv_session *inv,
                                            pjsip_transaction *tsx,
                                            pjsip_event *e)
{
    pjsua_call *call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];

    if (!call || call->hanging_up ||
        !pjsua_var.ua_cfg.cb.on_call_tsx_terminate_session)
    {
        return PJ_FALSE;
    }

    return (*pjsua_var.ua_cfg.cb.on_call_tsx_terminate_session)(call->index,
                                                                tsx, e);
}

/*
 * This callback is called by the invite session framework when it needs to
 * send an ACK request for the 2xx response of INVITE, and the application
 * has asked to handle the ACK transmission manually (by implementing
 * on_call_send_ack()).
 */
static void pjsua_call_on_send_ack(pjsip_inv_session *inv,
                                   pjsip_rx_data *rdata)
{
    pj_bool_t skip_sending_ack = PJ_FALSE;
    pjsua_call *call = (pjsua_call*) inv->dlg->mod_data[pjsua_var.mod.id];
    pjsip_inv_session *prev_inv = NULL;
    pj_status_t status;

    if (!call) {
        status = call_inv_send_ack(inv, rdata->msg_info.cseq->cseq, NULL);
        if (status != PJ_SUCCESS) {
            PJ_LOG(3,(THIS_FILE, "Failed to send ACK for SIP Call-ID %.*s "
                      "(CSeq %d), status=%d",
                      (int)inv->dlg->call_id->id.slen,
                      inv->dlg->call_id->id.ptr,
                      rdata->msg_info.cseq->cseq, status));
        }
        return;
    }

    pj_log_push_indent();

    if (pjsua_var.ua_cfg.cb.on_call_send_ack) {
        prev_inv = (pjsip_inv_session*)
                   pj_thread_local_get(ack_callback_inv_tls);
        status = pj_thread_local_set(ack_callback_inv_tls, inv);
        if (status == PJ_SUCCESS) {
            skip_sending_ack = (*pjsua_var.ua_cfg.cb.on_call_send_ack)(
                                                            call->index,
                                                            rdata);
            pj_thread_local_set(ack_callback_inv_tls, prev_inv);
        } else {
            pjsua_perror(THIS_FILE, "Unable to set ACK callback context",
                         status);
        }
    }
    if (!skip_sending_ack) {
        status = call_inv_send_ack(inv, rdata->msg_info.cseq->cseq, NULL);
        if (status != PJ_SUCCESS) {
            PJ_LOG(3,(THIS_FILE, "Failed to send ACK for call %d "
                      "(SIP Call-ID %.*s, CSeq %d), status=%d",
                      call->index,
                      (int)inv->dlg->call_id->id.slen,
                      inv->dlg->call_id->id.ptr,
                      rdata->msg_info.cseq->cseq, status));
        }
    }

    pj_log_pop_indent();
}

#if defined(PJSUA_MEDIA_HAS_PJMEDIA) && PJSUA_MEDIA_HAS_PJMEDIA != 0

/*
 * Get media stream info for the specified media index.
 */
PJ_DEF(pj_status_t) pjsua_call_get_stream_info( pjsua_call_id call_id,
                                                unsigned med_idx,
                                                pjsua_stream_info *psi)
{
    pjsua_call *call;
    pjsua_call_media *call_med;
    pj_status_t status = PJ_EINVAL;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(psi, PJ_EINVAL);

    PJSUA_LOCK();

    call = &pjsua_var.calls[call_id];

    if (med_idx >= call->med_cnt)
        goto on_return;

    call_med = &call->media[med_idx];

    if ((call_med->type == PJMEDIA_TYPE_AUDIO && !call_med->strm.a.stream) ||
        (call_med->type == PJMEDIA_TYPE_VIDEO && !call_med->strm.v.stream) ||
        (call_med->type == PJMEDIA_TYPE_TEXT && !call_med->strm.t.stream))
    {
        goto on_return;
    }

    psi->type = call_med->type;
    switch (call_med->type) {
    case PJMEDIA_TYPE_AUDIO:
        status = pjmedia_stream_get_info(call_med->strm.a.stream,
                                         &psi->info.aud);
        break;
#if defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)
    case PJMEDIA_TYPE_VIDEO:
        status = pjmedia_vid_stream_get_info(call_med->strm.v.stream,
                                             &psi->info.vid);
        break;
#endif
    case PJMEDIA_TYPE_TEXT:
        status = pjmedia_txt_stream_get_info(call_med->strm.t.stream,
                                             &psi->info.txt);
        break;
    default:
        status = PJMEDIA_EINVALIMEDIATYPE;
        break;
    }

on_return:
    PJSUA_UNLOCK();
    return status;
}


/*
 *  Get media stream statistic for the specified media index.
 */
PJ_DEF(pj_status_t) pjsua_call_get_stream_stat( pjsua_call_id call_id,
                                                unsigned med_idx,
                                                pjsua_stream_stat *stat)
{
    pjsua_call *call;
    pjsua_call_media *call_med;
    pjmedia_stream_common *c_strm = NULL;
    pj_status_t status = PJ_EINVAL;

    PJ_ASSERT_RETURN(call_id>=0 && call_id<(int)pjsua_var.ua_cfg.max_calls,
                     PJ_EINVAL);
    PJ_ASSERT_RETURN(stat, PJ_EINVAL);

    PJSUA_LOCK();

    call = &pjsua_var.calls[call_id];

    if (med_idx >= call->med_cnt)
        goto on_return;

    call_med = &call->media[med_idx];

    if ((call_med->type == PJMEDIA_TYPE_AUDIO && !call_med->strm.a.stream) ||
        (call_med->type == PJMEDIA_TYPE_VIDEO && !call_med->strm.v.stream) ||
        (call_med->type == PJMEDIA_TYPE_TEXT && !call_med->strm.t.stream))
    {
        goto on_return;
    }

    switch (call_med->type) {
    case PJMEDIA_TYPE_AUDIO:
        c_strm = (pjmedia_stream_common *)call_med->strm.a.stream;
        break;
#if defined(PJMEDIA_HAS_VIDEO) && (PJMEDIA_HAS_VIDEO != 0)
    case PJMEDIA_TYPE_VIDEO:
        c_strm = (pjmedia_stream_common *)call_med->strm.v.stream;
        break;
#endif
    case PJMEDIA_TYPE_TEXT:
        c_strm = (pjmedia_stream_common *)call_med->strm.t.stream;
        break;
    default:
        status = PJMEDIA_EINVALIMEDIATYPE;
        break;
    }

    if (c_strm) {
        status = pjmedia_stream_common_get_stat(c_strm, &stat->rtcp);
        if (status == PJ_SUCCESS)
            status = pjmedia_stream_common_get_stat_jbuf(c_strm, &stat->jbuf);
    }

on_return:
    PJSUA_UNLOCK();
    return status;
}

#endif
