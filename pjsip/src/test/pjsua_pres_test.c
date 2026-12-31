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
 * pjsua-level tests for the presence subscription status.
 *
 * Scenarios covered:
 *   1. A buddy subscribed to the local account's presence receives a
 *      NOTIFY with a PIDF body, then a NOTIFY without body. The empty
 *      NOTIFY must leave the buddy's presence status unchanged and still
 *      readable.
 *   2. A subscription refresh with a new Contact, on an account that sends
 *      initial Authorization headers. The NOTIFY that follows the 200 is
 *      created before the 200 is sent: its Request-URI and the URI in its
 *      Authorization header must both be the new Contact.
 *   3. As 1, but the second NOTIFY has an X-PIDF body, which carries no
 *      RPID note: the note of the PIDF NOTIFY must not be kept.
 *   4. A NOTIFY whose body cannot be used must not leave what its parsing
 *      allocated in the subscriber's temporary pool.
 *   5. Going offline reads the status of the server subscription.
 *      The buddy must then see the account offline.
 *   6. A very large expiration granted to a PUBLISH and a SUBSCRIBE must not
 *      make the client refresh at once, where long is 32 bits.
 *   7. The status of a terminated presence or dialog event subscription,
 *      queried by the holder of a reference, must be an error.
 *   8. As 7, for a server presence subscription that had a status: setting
 *      the status and creating a NOTIFY must also be an error.
 *   9. Creating a NOTIFY for a terminated MWI server subscription must be an
 *      error.
 *  10. A server subscription ends in another thread while it is accepted,
 *      notified, updated, or deleted with its account: the threads must not
 *      wait for each other.
 *  11. An unknown Subscription-State token in a NOTIFY must not make the
 *      state name returned by pjsua_buddy_get_info() refer to the pool of
 *      the subscription, which is freed when it terminates.
 *
 * In 1 and 3, the strings returned by pjsua_buddy_get_info() must also stay
 * readable after the second NOTIFY, and a note that does not fit the buffer
 * of the buddy info must be truncated.
 */

#include "test.h"
#include <pjsua-lib/pjsua.h>
#include <pjsua-lib/pjsua_internal.h>
#include <pjsip.h>
#include <pjsip-simple/errno.h>
#include <pjlib.h>

#define THIS_FILE   "pjsua_pres_test.c"


/*****************************************************************************
 * Sub-tests 1 and 3: second_notify_test
 *****************************************************************************/

/* The status text must be the first part of the note */
static pj_bool_t is_note_prefix(const pjsua_buddy_info *info,
                                const pj_str_t *note)
{
    return info->status_text.slen > 0 &&
           info->status_text.slen <= note->slen &&
           pj_memcmp(info->status_text.ptr, note->ptr,
                     info->status_text.slen) == 0;
}

static int second_notify_test(pjsua_transport_id tp_id, int port,
                              pj_bool_t xpidf)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    pjrpid_element     elem;
    pjsua_srv_pres    *uapres;
    pjsip_tx_data     *tdata = NULL;
    char               bud_uri[64];
    char               note_buf[1024];
    pj_str_t           note;
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: %s",
               xpidf? "X-PIDF NOTIFY after PIDF" : "NOTIFY without body"));

    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -3310;

    /* A note large enough to need its own allocation in the status pool */
    pj_memset(note_buf, 'n', sizeof(note_buf));
    note.ptr = note_buf;
    note.slen = sizeof(note_buf);

    pj_bzero(&elem, sizeof(elem));
    elem.type = PJRPID_ELEMENT_TYPE_PERSON;
    elem.activity = PJRPID_ACTIVITY_BUSY;
    elem.note = note;
    pjsua_acc_set_online_status2(acc_id, PJ_TRUE, &elem);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsua_acc_del(acc_id);
        return -3320;
    }

    /* Wait for the first NOTIFY carrying the PIDF body */
    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE) {
        rc = -3330;
        goto on_return;
    }

    /* Send a NOTIFY without body, or with an X-PIDF body, from the server
     * subscription
     */
    PJSUA_LOCK();
    uapres = pjsua_var.acc[acc_id].pres_srv_list.next;
    if (uapres != &pjsua_var.acc[acc_id].pres_srv_list &&
        pjsip_pres_current_notify(uapres->sub, &tdata) == PJ_SUCCESS)
    {
        status = PJ_SUCCESS;
        if (xpidf) {
            pjsip_pres_status pres_st;

            pj_bzero(&pres_st, sizeof(pres_st));
            pres_st.info_cnt = 1;
            pres_st.info[0].basic_open = PJ_TRUE;
            status = pjsip_pres_create_xpidf(tdata->pool, &pres_st,
                                             &acc_cfg.id, &tdata->msg->body);
        } else {
            tdata->msg->body = NULL;
        }
        if (status == PJ_SUCCESS)
            status = pjsip_pres_send_request(uapres->sub, tdata);
        else
            pjsip_tx_data_dec_ref(tdata);
    } else {
        status = PJ_ENOTFOUND;
    }
    PJSUA_UNLOCK();
    if (status != PJ_SUCCESS) {
        rc = -3340;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 1000; elapsed += 50)
        pjsua_handle_events(50);

    /* The info retrieved before the second NOTIFY must still be readable */
    if (!is_note_prefix(&info, &note)) {
        PJ_LOG(3, (THIS_FILE, "    error: the earlier buddy info changed"));
        rc = -3345;
        goto on_return;
    }

    status = pjsua_buddy_get_info(buddy_id, &info);
    if (xpidf) {
        /* Online and no note left: check only the length, a stale note
         * would point to freed memory
         */
        if (status != PJ_SUCCESS ||
            info.status != PJSUA_BUDDY_STATUS_ONLINE ||
            info.rpid.note.slen != 0)
        {
            PJ_LOG(3, (THIS_FILE, "    error: stale presence status"));
            rc = -3360;
        }
    } else if (status != PJ_SUCCESS ||
               info.status != PJSUA_BUDDY_STATUS_ONLINE ||
               !is_note_prefix(&info, &note))
    {
        PJ_LOG(3, (THIS_FILE, "    error: presence status changed"));
        rc = -3350;
    }

on_return:
    pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    return rc;
}


/*****************************************************************************
 * Sub-test: unknown_state_copy_test
 *
 * A NOTIFY with an unknown Subscription-State token makes the evsub store
 * the token in the subscription's pool. The state name returned by
 * pjsua_buddy_get_info() must not point to that pool, since it is released
 * when the subscription terminates.
 *****************************************************************************/
static int unknown_state_copy_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_srv_pres    *uapres;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    char               bud_uri[64];
    pj_str_t           token = pj_str("spurious-token");
    pj_str_t           reason = pj_str("noresource");
    const char        *name;
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: unknown subscription state"));

    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -4710;
    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsua_acc_del(acc_id);
        return -4720;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE &&
            info.sub_state == PJSIP_EVSUB_STATE_ACTIVE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE ||
        info.sub_state != PJSIP_EVSUB_STATE_ACTIVE)
    {
        rc = -4730;
        goto on_return;
    }

    PJSUA_LOCK();
    uapres = pjsua_var.acc[acc_id].pres_srv_list.next;
    if (uapres == &pjsua_var.acc[acc_id].pres_srv_list)
        uapres = NULL;
    PJSUA_UNLOCK();
    if (!uapres) {
        rc = -4740;
        goto on_return;
    }

    status = pjsua_pres_notify(acc_id, uapres, PJSIP_EVSUB_STATE_UNKNOWN,
                               &token, NULL, PJ_FALSE, NULL);
    if (status != PJ_SUCCESS) {
        rc = -4750;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 3000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.sub_state == PJSIP_EVSUB_STATE_UNKNOWN)
        {
            break;
        }
    }
    if (info.sub_state != PJSIP_EVSUB_STATE_UNKNOWN || !info.sub_state_name ||
        pj_ansi_strcmp(info.sub_state_name, token.ptr) != 0 ||
        info.sub_state_name < info.buf_ ||
        info.sub_state_name >= info.buf_ + sizeof(info.buf_))
    {
        rc = -4760;
        goto on_return;
    }
    name = info.sub_state_name;

    /* Terminating the subscription releases its pool. The state name in the
     * buddy info must still be readable.
     */
    status = pjsua_pres_notify(acc_id, uapres, PJSIP_EVSUB_STATE_TERMINATED,
                               NULL, &reason, PJ_FALSE, NULL);
    if (status != PJ_SUCCESS) {
        rc = -4770;
        goto on_return;
    }
    for (elapsed = 0; elapsed < 1000; elapsed += 50)
        pjsua_handle_events(50);

    if (pj_ansi_strcmp(name, token.ptr) != 0)
        rc = -4780;

on_return:
    pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    return rc;
}


/*****************************************************************************
 * Sub-test 2: refresh_new_contact_test
 *****************************************************************************/
static struct notify_cap_t
{
    unsigned    cnt;
    unsigned    open_cnt;               /* With an "open" status    */
    char        req_uri[128];
    char        auth_uri[128];
} notify_cap;

/* Remember the Request-URI and the Authorization URI of the last NOTIFY, and
 * count the NOTIFYs.
 */
static pj_status_t cap_on_tx_request(pjsip_tx_data *tdata)
{
    const pj_str_t STR_OPEN = { "<basic>open", 11 };
    const pjsip_authorization_hdr *auth;
    pj_ssize_t len;
    pj_str_t pkt;

    if (pjsip_method_cmp(&tdata->msg->line.req.method,
                         pjsip_get_notify_method()) != 0)
    {
        return PJ_SUCCESS;
    }

    len = pjsip_uri_print(PJSIP_URI_IN_REQ_URI, tdata->msg->line.req.uri,
                          notify_cap.req_uri, sizeof(notify_cap.req_uri)-1);
    notify_cap.req_uri[len > 0 ? len : 0] = '\0';

    notify_cap.auth_uri[0] = '\0';
    auth = (const pjsip_authorization_hdr*)
           pjsip_msg_find_hdr(tdata->msg, PJSIP_H_AUTHORIZATION, NULL);
    if (auth &&
        auth->credential.digest.uri.slen < (int)sizeof(notify_cap.auth_uri))
    {
        pj_memcpy(notify_cap.auth_uri, auth->credential.digest.uri.ptr,
                  auth->credential.digest.uri.slen);
        notify_cap.auth_uri[auth->credential.digest.uri.slen] = '\0';
    }

    /* We are called after the message has been printed */
    pj_strset3(&pkt, tdata->buf.start, tdata->buf.cur);
    if (pj_strstr(&pkt, &STR_OPEN))
        notify_cap.open_cnt++;

    notify_cap.cnt++;
    return PJ_SUCCESS;
}

static pjsip_module mod_notify_cap =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-pres-notify-cap", 19 },      /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TRANSPORT_LAYER-1,/* Priority            */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &cap_on_tx_request,                 /* on_tx_request.       */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static int refresh_new_contact_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    pjsua_buddy       *buddy;
    pjsip_sip_uri     *contact_uri;
    pjsip_tx_data     *tdata = NULL;
    char               bud_uri[64];
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: refresh with a new Contact"));

    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;
    /* Requests get an Authorization header, which has the request URI */
    acc_cfg.auth_pref.initial_auth = PJ_TRUE;
    acc_cfg.cred_count = 1;
    acc_cfg.cred_info[0].realm = pj_str("*");
    acc_cfg.cred_info[0].scheme = pj_str("digest");
    acc_cfg.cred_info[0].username = pj_str("user");
    acc_cfg.cred_info[0].data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
    acc_cfg.cred_info[0].data = pj_str("secret");

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -3410;

    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                         &mod_notify_cap);
    if (status != PJ_SUCCESS) {
        pjsua_acc_del(acc_id);
        return -3415;
    }

    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(),
                                      &mod_notify_cap);
        pjsua_acc_del(acc_id);
        return -3420;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE) {
        rc = -3430;
        goto on_return;
    }

    /* Refresh the subscription from a new Contact */
    pj_bzero(&notify_cap, sizeof(notify_cap));

    PJSUA_LOCK();
    buddy = &pjsua_var.buddy[buddy_id];
    if (buddy->sub && buddy->dlg) {
        contact_uri = (pjsip_sip_uri*)
                      pjsip_uri_get_uri(buddy->dlg->local.contact->uri);
        contact_uri->user = pj_str("moved");
        status = pjsip_pres_initiate(buddy->sub, -1, &tdata);
        if (status == PJ_SUCCESS)
            status = pjsip_pres_send_request(buddy->sub, tdata);
    } else {
        status = PJ_ENOTFOUND;
    }
    PJSUA_UNLOCK();
    if (status != PJ_SUCCESS) {
        rc = -3440;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000 && notify_cap.cnt == 0; elapsed += 50)
        pjsua_handle_events(50);

    if (notify_cap.cnt == 0) {
        PJ_LOG(3, (THIS_FILE, "    error: no NOTIFY after the refresh"));
        rc = -3450;
        goto on_return;
    }
    if (pj_ansi_strstr(notify_cap.req_uri, "sip:moved@") == NULL) {
        PJ_LOG(3, (THIS_FILE, "    error: NOTIFY sent to %s",
                   notify_cap.req_uri));
        rc = -3460;
        goto on_return;
    }
    if (pj_ansi_strcmp(notify_cap.auth_uri, notify_cap.req_uri) != 0) {
        PJ_LOG(3, (THIS_FILE, "    error: Authorization URI is %s, request "
                   "URI is %s", notify_cap.auth_uri, notify_cap.req_uri));
        rc = -3470;
    }

on_return:
    pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_notify_cap);
    pjsua_acc_del(acc_id);
    return rc;
}


/*****************************************************************************
 * failed_unsubscribe_test: the unsubscription can't be sent, because the peer
 * has set a remote target that is not a SIP URI. The buddy must not keep the
 * dialog, which is then destroyed.
 *****************************************************************************/

/* Use a tel URI as the Contact of the 2xx to SUBSCRIBE and of NOTIFY */
static pj_status_t tel_contact_on_tx_msg(pjsip_tx_data *tdata)
{
    pjsip_contact_hdr *contact;
    const pjsip_method *method = &PJSIP_MSG_CSEQ_HDR(tdata->msg)->method;
    pj_bool_t is_req = tdata->msg->type == PJSIP_REQUEST_MSG;
    pj_str_t uri;

    if (pjsip_method_cmp(method, is_req? pjsip_get_notify_method() :
                                         pjsip_get_subscribe_method()) != 0)
    {
        return PJ_SUCCESS;
    }

    contact = (pjsip_contact_hdr*)
              pjsip_msg_find_hdr(tdata->msg, PJSIP_H_CONTACT, NULL);
    if (contact && contact->uri) {
        pj_strdup2_with_null(tdata->pool, &uri,
                             "<tel:+123;phone-context=pjsip.org>");
        contact->uri = pjsip_parse_uri(tdata->pool, uri.ptr, uri.slen,
                                       PJSIP_PARSE_URI_AS_NAMEADDR);
        pjsip_tx_data_invalidate_msg(tdata);
    }
    return PJ_SUCCESS;
}

static pjsip_module mod_tel_contact =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-pres-tel-contact", 20 },     /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER-1,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &tel_contact_on_tx_msg,             /* on_tx_request.       */
    &tel_contact_on_tx_msg,             /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static int failed_unsubscribe_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    char               bud_uri[64];
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: failed unsubscription"));

    pj_bzero(&info, sizeof(info));

    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                         &mod_tel_contact);
    if (status != PJ_SUCCESS)
        return -4110;

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS) {
        pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(),
                                      &mod_tel_contact);
        return -4120;
    }
    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        rc = -4130;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE) {
        rc = -4140;
    } else {
        pjsua_buddy_subscribe_pres(buddy_id, PJ_FALSE);

        if (pjsua_var.buddy[buddy_id].sub || pjsua_var.buddy[buddy_id].dlg) {
            PJ_LOG(3, (THIS_FILE, "    error: the buddy still has a dialog"));
            rc = -4150;
        } else if (pjsua_buddy_get_info(buddy_id, &info) != PJ_SUCCESS ||
                   info.status != PJSUA_BUDDY_STATUS_UNKNOWN ||
                   info.pres_status.info_cnt != 0)
        {
            rc = -4160;
        }
    }

    pjsua_buddy_del(buddy_id);

on_return:
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_tel_contact);
    return rc;
}


/*****************************************************************************
 * Sub-test 4: bad_notify_test
 *****************************************************************************/

/* Used size of the status and temporary pools of the presence subscription
 * in the dialog whose pool is given, as named by presence.c. They swap
 * roles on each accepted NOTIFY, so take both. Returns 0 if not found.
 */
static pj_size_t pres_pools_used_size(const pj_pool_t *dlg_pool)
{
#if PJ_HAS_POOL_ALT_API
    PJ_UNUSED_ARG(dlg_pool);
    return 0;
#else
    pj_caching_pool *cp = &pjsua_var.cp;
    char name1[PJ_MAX_OBJ_NAME], name2[PJ_MAX_OBJ_NAME];
    pj_pool_t *pool;
    pj_size_t used = 0;

    pj_ansi_snprintf(name1, sizeof(name1), "pres%p", dlg_pool);
    pj_ansi_snprintf(name2, sizeof(name2), "tmpres%p", dlg_pool);

    pj_lock_acquire(cp->lock);
    for (pool = (pj_pool_t*)cp->used_list.next;
         pool != (pj_pool_t*)&cp->used_list;
         pool = pool->next)
    {
        if (pj_ansi_strcmp(pj_pool_getobjname(pool), name1) == 0 ||
            pj_ansi_strcmp(pj_pool_getobjname(pool), name2) == 0)
        {
            used += pj_pool_get_used_size(pool);
        }
    }
    pj_lock_release(cp->lock);

    return used;
#endif
}

static int bad_notify_test(pjsua_transport_id tp_id, int port)
{
    enum { ELEM_CNT = 400 };
    const pj_str_t STR_APPLICATION = { "application", 11 };
    const pj_str_t STR_PIDF_XML = { "pidf+xml", 8 };
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    pjsua_srv_pres    *uapres;
    pjsip_tx_data     *tdata = NULL;
    char               bud_uri[64];
    const pj_pool_t   *dlg_pool = NULL;
    char               body_buf[16 + ELEM_CNT * 4];
    pj_size_t          used_before, used_after;
    pj_status_t        status;
    unsigned           elapsed, i;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: NOTIFY with a bad body"));

    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -3510;

    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsua_acc_del(acc_id);
        return -3520;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE) {
        rc = -3530;
        goto on_return;
    }

    PJSUA_LOCK();
    if (pjsua_var.buddy[buddy_id].dlg)
        dlg_pool = pjsua_var.buddy[buddy_id].dlg->pool;
    PJSUA_UNLOCK();

    used_before = dlg_pool? pres_pools_used_size(dlg_pool) : 0;
    if (used_before == 0) {
        PJ_LOG(3, (THIS_FILE, "    presence pools not found, skipped"));
        goto on_return;
    }

    /* Well-formed XML with many elements, but not PIDF */
    pj_ansi_strxcpy(body_buf, "<x>", sizeof(body_buf));
    for (i = 0; i < ELEM_CNT; ++i)
        pj_ansi_strxcat(body_buf, "<a/>", sizeof(body_buf));
    pj_ansi_strxcat(body_buf, "</x>", sizeof(body_buf));

    PJSUA_LOCK();
    uapres = pjsua_var.acc[acc_id].pres_srv_list.next;
    if (uapres != &pjsua_var.acc[acc_id].pres_srv_list &&
        pjsip_pres_current_notify(uapres->sub, &tdata) == PJ_SUCCESS)
    {
        pj_str_t text;

        pj_strdup2(tdata->pool, &text, body_buf);
        tdata->msg->body = pjsip_msg_body_create(tdata->pool,
                                                 &STR_APPLICATION,
                                                 &STR_PIDF_XML, &text);
        status = pjsip_pres_send_request(uapres->sub, tdata);
    } else {
        status = PJ_ENOTFOUND;
    }
    PJSUA_UNLOCK();
    if (status != PJ_SUCCESS) {
        rc = -3540;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 1000; elapsed += 50)
        pjsua_handle_events(50);

    used_after = pres_pools_used_size(dlg_pool);
    if (used_after > used_before) {
        PJ_LOG(3, (THIS_FILE, "    error: presence pools grew from %lu to "
                   "%lu bytes", (unsigned long)used_before,
                   (unsigned long)used_after));
        rc = -3550;
    }

on_return:
    pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    return rc;
}


/*****************************************************************************
 * rejected_subscribe_test, silent_terminate_test: a subscription terminated
 * without the state notification must release its pools.
 *****************************************************************************/
static struct rej_sub_t
{
    unsigned         cnt;
    const pj_pool_t *dlg_pool;
    pj_size_t        used;
} rej_sub;

static void rej_on_incoming_subscribe(pjsua_acc_id acc_id,
                                      pjsua_srv_pres *srv_pres,
                                      pjsua_buddy_id buddy_id,
                                      const pj_str_t *from,
                                      pjsip_rx_data *rdata,
                                      pjsip_status_code *code,
                                      pj_str_t *reason,
                                      pjsua_msg_data *msg_data)
{
    PJ_UNUSED_ARG(acc_id);
    PJ_UNUSED_ARG(buddy_id);
    PJ_UNUSED_ARG(from);
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(reason);
    PJ_UNUSED_ARG(msg_data);

    rej_sub.dlg_pool = srv_pres->dlg->pool;
    rej_sub.used = pres_pools_used_size(rej_sub.dlg_pool);
    rej_sub.cnt++;
    *code = PJSIP_SC_FORBIDDEN;
}

static int rejected_subscribe_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    char               bud_uri[64];
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: rejected subscription"));

    pj_bzero(&rej_sub, sizeof(rej_sub));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -4210;

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    pjsua_var.ua_cfg.cb.on_incoming_subscribe = &rej_on_incoming_subscribe;
    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        rc = -4220;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000 && rej_sub.cnt == 0; elapsed += 50)
        pjsua_handle_events(50);
    if (rej_sub.cnt == 0) {
        rc = -4230;
    } else if (rej_sub.used == 0) {
        PJ_LOG(3, (THIS_FILE, "    presence pools not found, skipped"));
    } else if (pres_pools_used_size(rej_sub.dlg_pool) != 0) {
        PJ_LOG(3, (THIS_FILE, "    error: presence pools not released"));
        rc = -4240;
    }

    pjsua_buddy_del(buddy_id);

on_return:
    pjsua_var.ua_cfg.cb.on_incoming_subscribe = NULL;
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    return rc;
}

static int silent_terminate_test(pj_bool_t dlg_event)
{
    pj_str_t uri = { "sip:pjsua-pres-test@127.0.0.1", 29 };
    pjsip_dialog *dlg;
    pjsip_evsub *sub;
    pj_size_t cnt = 0;
    pj_status_t status;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: silent termination of a %s "
               "subscription", dlg_event? "dialog event" : "presence"));

#if !PJ_HAS_POOL_ALT_API
    cnt = pjsua_var.cp.used_count;
#endif

    status = pjsip_dlg_create_uac(pjsip_ua_instance(), &uri, NULL, &uri, NULL,
                                  &dlg);
    if (status != PJ_SUCCESS)
        return -4310;

    pjsip_dlg_inc_lock(dlg);
    if (dlg_event)
        status = pjsip_dlg_event_create_uac(dlg, NULL, 0, &sub);
    else
        status = pjsip_pres_create_uac(dlg, NULL, 0, &sub);
    pjsip_dlg_dec_lock(dlg);
    if (status != PJ_SUCCESS)
        return -4320;

    /* This also destroys the dialog */
    if (dlg_event)
        pjsip_dlg_event_terminate(sub, PJ_FALSE);
    else
        pjsip_pres_terminate(sub, PJ_FALSE);

#if !PJ_HAS_POOL_ALT_API
    if (pjsua_var.cp.used_count != cnt) {
        PJ_LOG(3, (THIS_FILE, "    error: %lu pools before, %lu after",
                   (unsigned long)cnt,
                   (unsigned long)pjsua_var.cp.used_count));
        return -4330;
    }
#else
    PJ_UNUSED_ARG(cnt);
#endif
    return 0;
}


/*****************************************************************************
 * terminate_in_notify_test: a subscription terminated by the application in
 * on_rx_notify() must stay terminated after the NOTIFY has been processed.
 *****************************************************************************/
static struct term_notify_t
{
    pj_bool_t   notify;
    unsigned    notify_cnt;
    unsigned    term_cnt;
} term_notify;

static void term_on_evsub_state(pjsip_evsub *sub, pjsip_event *event)
{
    PJ_UNUSED_ARG(event);
    if (pjsip_evsub_get_state(sub) == PJSIP_EVSUB_STATE_TERMINATED)
        term_notify.term_cnt++;
}

static void term_on_rx_notify(pjsip_evsub *sub, pjsip_rx_data *rdata,
                              int *p_st_code, pj_str_t **p_st_text,
                              pjsip_hdr *res_hdr, pjsip_msg_body **p_body)
{
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(p_st_code);
    PJ_UNUSED_ARG(p_st_text);
    PJ_UNUSED_ARG(res_hdr);
    PJ_UNUSED_ARG(p_body);

    term_notify.notify_cnt++;
    pjsip_pres_terminate(sub, term_notify.notify);
}

static int terminate_in_notify_test(int port, pj_bool_t notify)
{
    pjsua_acc_config acc_cfg;
    pjsua_acc_id acc_id;
    pjsip_evsub_user user_cb;
    pjsip_dialog *dlg;
    pjsip_evsub *sub = NULL;
    pjsip_tx_data *tdata;
    char uri_buf[64];
    pj_str_t uri;
    pj_status_t status;
    unsigned elapsed;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: termination in on_rx_notify(), "
               "notify=%d", notify));

    pj_bzero(&term_notify, sizeof(term_notify));
    term_notify.notify = notify;

    pj_ansi_snprintf(uri_buf, sizeof(uri_buf),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    uri = pj_str(uri_buf);

    /* The account is the notifier */
    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id = uri;
    acc_cfg.register_on_acc_add = PJ_FALSE;
    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -4410;
    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    status = pjsip_dlg_create_uac(pjsip_ua_instance(), &uri, &uri, &uri, NULL,
                                  &dlg);
    if (status != PJ_SUCCESS) {
        rc = -4420;
        goto on_return;
    }

    pj_bzero(&user_cb, sizeof(user_cb));
    user_cb.on_evsub_state = &term_on_evsub_state;
    user_cb.on_rx_notify = &term_on_rx_notify;

    pjsip_dlg_inc_lock(dlg);
    status = pjsip_pres_create_uac(dlg, &user_cb, PJSIP_EVSUB_NO_EVENT_ID,
                                   &sub);
    if (status == PJ_SUCCESS) {
        pjsip_evsub_add_ref(sub);
        status = pjsip_pres_initiate(sub, 600, &tdata);
    }
    if (status == PJ_SUCCESS)
        status = pjsip_pres_send_request(sub, tdata);
    pjsip_dlg_dec_lock(dlg);
    if (status != PJ_SUCCESS) {
        rc = -4430;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000 && !term_notify.notify_cnt; elapsed += 50)
        pjsua_handle_events(50);

    /* Send another NOTIFY */
    pjsua_acc_set_online_status(acc_id, PJ_FALSE);
    for (elapsed = 0; elapsed < 1000; elapsed += 50)
        pjsua_handle_events(50);

    if (term_notify.notify_cnt != 1 ||
        term_notify.term_cnt != (notify? 1U : 0U) ||
        pjsip_evsub_get_state(sub) != PJSIP_EVSUB_STATE_TERMINATED)
    {
        PJ_LOG(3, (THIS_FILE, "    error: %u NOTIFY and %u termination "
                   "callbacks, state is %s", term_notify.notify_cnt,
                   term_notify.term_cnt, pjsip_evsub_get_state_name(sub)));
        rc = -4440;
    }

on_return:
    if (sub)
        pjsip_evsub_dec_ref(sub);
    pjsua_acc_del(acc_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    return rc;
}


/*****************************************************************************
 * Sub-test 5: offline_test
 *****************************************************************************/
/* Going offline reads the status of the server subscription. */
static int offline_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    char               bud_uri[64];
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: going offline"));

    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -3610;

    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsua_acc_del(acc_id);
        return -3620;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE) {
        rc = -3630;
        goto on_return;
    }

    status = pjsua_acc_set_online_status(acc_id, PJ_FALSE);
    if (status != PJ_SUCCESS) {
        rc = -3640;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_OFFLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_OFFLINE) {
        PJ_LOG(3, (THIS_FILE, "    error: the buddy is still online"));
        rc = -3650;
    }

on_return:
    pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    return rc;
}


/*****************************************************************************
 * Sub-test 6: large_expires_test
 *****************************************************************************/
#define LARGE_EXPIRES   0x7FFFFFFF

static struct large_exp_t
{
    unsigned    pub_cnt;
    unsigned    sub_cnt;
    unsigned    notify_cnt;
} large_exp;

/* Count the requests, and grant the PUBLISH */
static pj_bool_t large_exp_on_rx_request(pjsip_rx_data *rdata)
{
    const pjsip_method *method = &rdata->msg_info.msg->line.req.method;
    const pj_str_t STR_PUBLISH = { "PUBLISH", 7 };
    const pj_str_t STR_ETAG = { "SIP-ETag", 8 };
    pj_str_t etag = pj_str("1");
    pjsip_hdr hdr_list;

    if (pjsip_method_cmp(method, pjsip_get_subscribe_method()) == 0) {
        large_exp.sub_cnt++;
        return PJ_FALSE;
    }

    if (pj_stricmp(&method->name, &STR_PUBLISH) != 0)
        return PJ_FALSE;

    large_exp.pub_cnt++;

    pj_list_init(&hdr_list);
    pj_list_push_back(&hdr_list,
                      pjsip_expires_hdr_create(rdata->tp_info.pool,
                                               LARGE_EXPIRES));
    pj_list_push_back(&hdr_list,
                      pjsip_generic_string_hdr_create(rdata->tp_info.pool,
                                                      &STR_ETAG, &etag));
    pjsip_endpt_respond_stateless(pjsua_get_pjsip_endpt(), rdata, 200, NULL,
                                  &hdr_list, NULL);
    return PJ_TRUE;
}

/* Grant the large expiration in the response to the SUBSCRIBE */
static pj_status_t large_exp_on_tx_response(pjsip_tx_data *tdata)
{
    const pjsip_cseq_hdr *cseq;
    pjsip_expires_hdr *expires;

    cseq = PJSIP_MSG_CSEQ_HDR(tdata->msg);
    expires = (pjsip_expires_hdr*)
              pjsip_msg_find_hdr(tdata->msg, PJSIP_H_EXPIRES, NULL);
    if (cseq && expires && expires->ivalue != 0 &&
        pjsip_method_cmp(&cseq->method, pjsip_get_subscribe_method()) == 0)
    {
        expires->ivalue = LARGE_EXPIRES;
    }
    return PJ_SUCCESS;
}

/* And in the NOTIFY */
static pj_status_t large_exp_on_tx_request(pjsip_tx_data *tdata)
{
    const pj_str_t STR_SUB_STATE = { "Subscription-State", 18 };
    pjsip_sub_state_hdr *sub_state;

    if (pjsip_method_cmp(&tdata->msg->line.req.method,
                         pjsip_get_notify_method()) != 0)
    {
        return PJ_SUCCESS;
    }

    sub_state = (pjsip_sub_state_hdr*)
                pjsip_msg_find_hdr_by_name(tdata->msg, &STR_SUB_STATE, NULL);
    if (sub_state && sub_state->expires_param != PJSIP_EXPIRES_NOT_SPECIFIED) {
        sub_state->expires_param = LARGE_EXPIRES;
        large_exp.notify_cnt++;
    }
    return PJ_SUCCESS;
}

static pjsip_module mod_large_exp =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-pres-large-exp", 18 },       /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TSX_LAYER-1,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &large_exp_on_rx_request,           /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &large_exp_on_tx_request,           /* on_tx_request.       */
    &large_exp_on_tx_response,          /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static int large_expires_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_acc_id       acc_id = PJSUA_INVALID_ID;
    pjsua_buddy_id     buddy_id = PJSUA_INVALID_ID;
    char               uri[64];
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: large expiration granted"));

    pj_bzero(&large_exp, sizeof(large_exp));

    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                         &mod_large_exp);
    if (status != PJ_SUCCESS)
        return -3700;

    pj_ansi_snprintf(uri, sizeof(uri), "sip:pjsua-pres-test@127.0.0.1:%d",
                     port);

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str(uri);
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;
    acc_cfg.publish_enabled = PJ_TRUE;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS) {
        rc = -3710;
        goto on_return;
    }
    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        rc = -3720;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000 &&
                      (large_exp.pub_cnt == 0 || large_exp.notify_cnt == 0);
         elapsed += 50)
    {
        pjsua_handle_events(50);
    }
    if (large_exp.pub_cnt == 0 || large_exp.notify_cnt == 0) {
        rc = -3730;
        goto on_return;
    }

    /* No refresh is due. Allow for retransmissions and a changed status. */
    for (elapsed = 0; elapsed < 2000; elapsed += 50)
        pjsua_handle_events(50);

    PJ_LOG(3, (THIS_FILE, "    %u PUBLISH and %u SUBSCRIBE requests",
               large_exp.pub_cnt, large_exp.sub_cnt));
    if (large_exp.pub_cnt > 5 || large_exp.sub_cnt > 5)
        rc = -3740;

on_return:
    if (buddy_id != PJSUA_INVALID_ID)
        pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    if (acc_id != PJSUA_INVALID_ID)
        pjsua_acc_del(acc_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_large_exp);
    return rc;
}


/*****************************************************************************
 * Sub-test 7: terminated_status_test
 *****************************************************************************/
static int terminated_status_test(pj_bool_t dlg_event)
{
    pj_str_t uri = { "sip:pjsua-pres-test@127.0.0.1", 29 };
    pjsip_dlg_event_status dlgev_st;
    pjsip_pres_status pres_st;
    pjsip_dialog *dlg;
    pjsip_evsub *sub = NULL;
    pj_status_t status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: status of a terminated %s "
               "subscription", dlg_event? "dialog event" : "presence"));

    status = pjsip_dlg_create_uac(pjsip_ua_instance(), &uri, NULL, &uri, NULL,
                                  &dlg);
    if (status != PJ_SUCCESS)
        return -3810;

    pjsip_dlg_inc_lock(dlg);
    if (dlg_event)
        status = pjsip_dlg_event_create_uac(dlg, NULL, 0, &sub);
    else
        status = pjsip_pres_create_uac(dlg, NULL, 0, &sub);
    if (status == PJ_SUCCESS)
        pjsip_evsub_add_ref(sub);
    pjsip_dlg_dec_lock(dlg);
    if (status != PJ_SUCCESS)
        return -3820;

    status = dlg_event? pjsip_dlg_event_get_status(sub, &dlgev_st) :
                        pjsip_pres_get_status(sub, &pres_st);
    if (status != PJ_SUCCESS)
        rc = -3830;

    pjsip_evsub_terminate(sub, PJ_TRUE);

    status = dlg_event? pjsip_dlg_event_get_status(sub, &dlgev_st) :
                        pjsip_pres_get_status(sub, &pres_st);
    if (rc == 0 && status != PJSIP_SIMPLE_ENOPRESENCE)
        rc = -3840;

    pjsip_evsub_dec_ref(sub);
    return rc;
}


/*****************************************************************************
 * Sub-test 8: terminated_server_test
 *****************************************************************************/
static int terminated_server_test(pjsua_transport_id tp_id, int port)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    pjrpid_element     elem;
    pjsua_srv_pres    *uapres;
    pjsip_evsub       *sub = NULL;
    pjsip_pres_status  pres_st;
    pjsip_tx_data     *tdata = NULL;
    char               bud_uri[64];
    char               note_buf[1024];
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: terminated server subscription"));

    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS)
        return -3910;

    /* A note large enough to need its own allocation in the status pool */
    pj_memset(note_buf, 'n', sizeof(note_buf));
    pj_bzero(&elem, sizeof(elem));
    elem.type = PJRPID_ELEMENT_TYPE_PERSON;
    elem.activity = PJRPID_ACTIVITY_BUSY;
    elem.note.ptr = note_buf;
    elem.note.slen = sizeof(note_buf);
    pjsua_acc_set_online_status2(acc_id, PJ_TRUE, &elem);

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsua_acc_del(acc_id);
        return -3920;
    }

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }

    PJSUA_LOCK();
    uapres = pjsua_var.acc[acc_id].pres_srv_list.next;
    if (info.status == PJSUA_BUDDY_STATUS_ONLINE &&
        uapres != &pjsua_var.acc[acc_id].pres_srv_list)
    {
        sub = uapres->sub;
        pjsip_evsub_add_ref(sub);
    }
    PJSUA_UNLOCK();

    /* This unsubscribes, which terminates the server subscription */
    pjsua_buddy_del(buddy_id);
    if (!sub) {
        rc = -3930;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000 &&
         pjsip_evsub_get_state(sub) != PJSIP_EVSUB_STATE_TERMINATED;
         elapsed += 50)
    {
        pjsua_handle_events(50);
    }
    if (pjsip_evsub_get_state(sub) != PJSIP_EVSUB_STATE_TERMINATED) {
        rc = -3940;
        goto on_return;
    }

    pj_bzero(&pres_st, sizeof(pres_st));
    pres_st.info_cnt = 1;
    if (pjsip_pres_current_notify(sub, &tdata) != PJSIP_SIMPLE_ENOPRESENCE)
        rc = -3950;
    else if (pjsip_pres_notify(sub, PJSIP_EVSUB_STATE_TERMINATED, NULL, NULL,
                               &tdata) != PJSIP_SIMPLE_ENOPRESENCE)
        rc = -3960;
    else if (pjsip_pres_set_status(sub, &pres_st) != PJSIP_SIMPLE_ENOPRESENCE)
        rc = -3970;

on_return:
    if (sub)
        pjsip_evsub_dec_ref(sub);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    return rc;
}


/*****************************************************************************
 * Sub-test 9: terminated_mwi_test
 *****************************************************************************/
static pjsip_evsub *mwi_srv_sub;

/* Accept the MWI subscription and send a NOTIFY with a large body */
static pj_bool_t mwi_srv_on_rx_request(pjsip_rx_data *rdata)
{
    const pj_str_t STR_EVENT = { "Event", 5 };
    pjsip_media_type mime;
    pjsip_event_hdr *event;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;
    char buf[1024];
    pj_str_t body;

    if (pjsip_method_cmp(&rdata->msg_info.msg->line.req.method,
                         pjsip_get_subscribe_method()) != 0 ||
        rdata->msg_info.to->tag.slen != 0)
    {
        return PJ_FALSE;
    }
    event = (pjsip_event_hdr*)
            pjsip_msg_find_hdr_by_name(rdata->msg_info.msg, &STR_EVENT, NULL);
    if (!event || pj_stricmp2(&event->event_type, "message-summary") != 0)
        return PJ_FALSE;

    if (pjsip_dlg_create_uas_and_inc_lock(pjsip_ua_instance(), rdata, NULL,
                                          &dlg) != PJ_SUCCESS)
    {
        return PJ_FALSE;
    }

    if (pjsip_mwi_create_uas(dlg, NULL, rdata, &mwi_srv_sub) == PJ_SUCCESS) {
        pjsip_evsub_add_ref(mwi_srv_sub);
        pjsip_mwi_accept(mwi_srv_sub, rdata, 200, NULL);

        pj_memset(buf, 'm', sizeof(buf));
        pj_strset(&body, buf, sizeof(buf));
        pjsip_media_type_init2(&mime, "application",
                               "simple-message-summary");
        if (pjsip_mwi_notify(mwi_srv_sub, PJSIP_EVSUB_STATE_ACTIVE, NULL,
                             NULL, &mime, &body, &tdata) == PJ_SUCCESS)
        {
            pjsip_mwi_send_request(mwi_srv_sub, tdata);
        }
    }

    pjsip_dlg_dec_lock(dlg);
    return PJ_TRUE;
}

static pjsip_module mod_mwi_srv =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-mwi-srv-test", 16 },         /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_APPLICATION-1,   /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    &mwi_srv_on_rx_request,             /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    NULL,                               /* on_tx_request.       */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static int terminated_mwi_test(int port)
{
    pjsip_media_type mime;
    pjsip_dialog *dlg;
    pjsip_evsub *sub = NULL;
    pjsip_tx_data *tdata = NULL;
    char uri_buf[64];
    pj_str_t uri, body = { "Messages-Waiting: no", 20 };
    pj_status_t status;
    unsigned elapsed;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: terminated MWI server subscription"));

    mwi_srv_sub = NULL;
    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                         &mod_mwi_srv);
    if (status != PJ_SUCCESS)
        return -4010;

    pj_ansi_snprintf(uri_buf, sizeof(uri_buf),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    uri = pj_str(uri_buf);
    status = pjsip_dlg_create_uac(pjsip_ua_instance(), &uri, &uri, &uri, NULL,
                                  &dlg);
    if (status != PJ_SUCCESS) {
        rc = -4020;
        goto on_return;
    }

    pjsip_dlg_inc_lock(dlg);
    status = pjsip_mwi_create_uac(dlg, NULL, PJSIP_EVSUB_NO_EVENT_ID, &sub);
    if (status == PJ_SUCCESS)
        status = pjsip_mwi_initiate(sub, 600, &tdata);
    if (status == PJ_SUCCESS)
        status = pjsip_mwi_send_request(sub, tdata);
    pjsip_dlg_dec_lock(dlg);
    if (status != PJ_SUCCESS) {
        rc = -4030;
        goto on_return;
    }

    for (elapsed = 0; elapsed < 5000 && !mwi_srv_sub; elapsed += 50)
        pjsua_handle_events(50);
    if (!mwi_srv_sub) {
        rc = -4040;
        goto on_return;
    }

    /* This works while the subscription is active */
    status = pjsip_mwi_current_notify(mwi_srv_sub, &tdata);
    if (status != PJ_SUCCESS) {
        rc = -4050;
    } else {
        pjsip_mwi_send_request(mwi_srv_sub, tdata);
    }

    pjsip_mwi_terminate(mwi_srv_sub, PJ_TRUE);

    pjsip_media_type_init2(&mime, "application", "simple-message-summary");
    if (rc == 0 &&
        pjsip_mwi_current_notify(mwi_srv_sub, &tdata) != PJ_EINVALIDOP)
    {
        rc = -4060;
    }
    if (rc == 0 &&
        pjsip_mwi_notify(mwi_srv_sub, PJSIP_EVSUB_STATE_TERMINATED, NULL,
                         NULL, &mime, &body, &tdata) != PJ_EINVALIDOP)
    {
        rc = -4070;
    }
    pjsip_evsub_dec_ref(mwi_srv_sub);

    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsip_evsub_terminate(sub, PJ_FALSE);

on_return:
    pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_mwi_srv);
    return rc;
}


/*****************************************************************************
 * resubscribe_in_cb_test: a subscription created by the application in the
 * callback that reports the end of the previous one must be kept. The
 * previous one is ended by the notifier, or because the initial SUBSCRIBE or
 * the unsubscription can't be sent.
 *****************************************************************************/
enum resub_mode
{
    RESUB_NOTIFY,
    RESUB_SUBSCRIBE_FAILED,
    RESUB_UNSUBSCRIBE_FAILED
};

static struct resub_t
{
    pj_bool_t       fail_send;
    pjsip_evsub    *new_sub;
    pjsip_dialog   *new_dlg;
} resub;

/* Make one SUBSCRIBE fail to send */
static pj_status_t resub_on_tx_request(pjsip_tx_data *tdata)
{
    if (resub.fail_send &&
        pjsip_method_cmp(&tdata->msg->line.req.method,
                         pjsip_get_subscribe_method()) == 0)
    {
        resub.fail_send = PJ_FALSE;
        return PJ_ECANCELLED;
    }
    return PJ_SUCCESS;
}

static pjsip_module mod_resub =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-pres-resub", 14 },           /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TRANSPORT_LAYER-1,/* Priority            */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &resub_on_tx_request,               /* on_tx_request.       */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

static void resub_on_buddy_state(pjsua_buddy_id buddy_id)
{
    pjsua_buddy *buddy = &pjsua_var.buddy[buddy_id];

    if (resub.new_sub || buddy->sub == NULL ||
        pjsip_evsub_get_state(buddy->sub) != PJSIP_EVSUB_STATE_TERMINATED)
    {
        return;
    }

    pjsua_buddy_subscribe_pres(buddy_id, PJ_FALSE);
    pjsua_buddy_subscribe_pres(buddy_id, PJ_TRUE);
    resub.new_sub = buddy->sub;
    resub.new_dlg = buddy->dlg;
}

static int resubscribe_in_cb_test(pjsua_transport_id tp_id, int port,
                                  enum resub_mode mode)
{
    pjsua_acc_config   acc_cfg;
    pjsua_buddy_config bud_cfg;
    pjsua_buddy_info   info;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id;
    pjsua_buddy       *buddy;
    char               bud_uri[64];
    pj_str_t           reason = { "deactivated", 11 };
    void             (*old_cb)(pjsua_buddy_id);
    pj_status_t        status;
    unsigned           elapsed;
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: subscribing again in the callback, "
               "mode=%d", mode));

    pj_bzero(&resub, sizeof(resub));
    pj_bzero(&info, sizeof(info));

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(), &mod_resub);
    if (status != PJ_SUCCESS)
        return -4505;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS) {
        pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_resub);
        return -4510;
    }
    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    old_cb = pjsua_var.ua_cfg.cb.on_buddy_state;
    pjsua_var.ua_cfg.cb.on_buddy_state = &resub_on_buddy_state;

    pj_ansi_snprintf(bud_uri, sizeof(bud_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    pjsua_buddy_config_default(&bud_cfg);
    bud_cfg.uri = pj_str(bud_uri);
    bud_cfg.subscribe = PJ_TRUE;

    resub.fail_send = (mode == RESUB_SUBSCRIBE_FAILED);
    status = pjsua_buddy_add(&bud_cfg, &buddy_id);
    if (status != PJ_SUCCESS) {
        pjsua_var.ua_cfg.cb.on_buddy_state = old_cb;
        pjsua_acc_del(acc_id);
        pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_resub);
        return -4520;
    }
    buddy = &pjsua_var.buddy[buddy_id];

    if (mode != RESUB_SUBSCRIBE_FAILED) {
        for (elapsed = 0; elapsed < 5000; elapsed += 50) {
            pjsua_handle_events(50);
            if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
                info.status == PJSUA_BUDDY_STATUS_ONLINE)
            {
                break;
            }
        }
        if (info.status != PJSUA_BUDDY_STATUS_ONLINE ||
            pj_list_empty(&pjsua_var.acc[acc_id].pres_srv_list))
        {
            rc = -4530;
            goto on_return;
        }

        if (mode == RESUB_UNSUBSCRIBE_FAILED) {
            resub.fail_send = PJ_TRUE;
            pjsua_buddy_subscribe_pres(buddy_id, PJ_FALSE);
        } else {
            /* End the subscription from the notifier */
            status = pjsua_pres_notify(acc_id,
                                pjsua_var.acc[acc_id].pres_srv_list.next,
                                PJSIP_EVSUB_STATE_TERMINATED, NULL, &reason,
                                PJ_TRUE, NULL);
            if (status != PJ_SUCCESS) {
                rc = -4540;
                goto on_return;
            }
        }
    }

    for (elapsed = 0; elapsed < 5000 && !resub.new_sub; elapsed += 50)
        pjsua_handle_events(50);

    if (!resub.new_sub) {
        rc = -4550;
        goto on_return;
    }
    if (resub.fail_send || buddy->sub != resub.new_sub ||
        buddy->dlg != resub.new_dlg)
    {
        PJ_LOG(3, (THIS_FILE, "    error: the buddy lost its new "
                   "subscription"));
        rc = -4560;
        goto on_return;
    }

    pj_bzero(&info, sizeof(info));
    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) == PJ_SUCCESS &&
            info.status == PJSUA_BUDDY_STATUS_ONLINE)
        {
            break;
        }
    }
    if (info.status != PJSUA_BUDDY_STATUS_ONLINE ||
        buddy->sub != resub.new_sub)
    {
        rc = -4570;
    }

on_return:
    pjsua_var.ua_cfg.cb.on_buddy_state = old_cb;
    pjsua_buddy_del(buddy_id);
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    pjsua_acc_del(acc_id);
    pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(), &mod_resub);
    return rc;
}


#if PJ_HAS_THREADS
/*****************************************************************************
 * Sub-test 10: srv_lock_order_test
 *****************************************************************************/
enum srv_lock_mode
{
    SRV_LOCK_SUBSCRIBE,
    SRV_LOCK_NOTIFY,
    SRV_LOCK_UPDATE,
    SRV_LOCK_DELETE,
    /* Without force, and a call is made meanwhile */
    SRV_LOCK_DELETE_CALL,
    /* With the PJSUA lock held by the caller */
    SRV_LOCK_DELETE_LOCKED
};

static struct srv_lock_t
{
    enum srv_lock_mode  mode;
    pjsua_acc_id    acc_id;
    pj_str_t        call_uri;
    pj_status_t     status;
    pjsip_dialog   *dlg;
    pjsip_evsub    *sub;
    pj_sem_t       *ready;
    pj_thread_t    *thread;
    pj_pool_t      *pool;
    pj_bool_t       has_dlg;
    pj_bool_t       has_pjsua;
} srv_lock;

/* End the subscription, taking the locks in the order of its callback */
static int srv_lock_thread(void *arg)
{
    unsigned i, max_retry = 100;

    PJ_UNUSED_ARG(arg);

    srv_lock.has_dlg = pjsip_dlg_try_inc_lock(srv_lock.dlg) == PJ_SUCCESS;
    pj_sem_post(srv_lock.ready);
    if (!srv_lock.has_dlg)
        return 0;

    /* Let the main thread run into the locked dialog */
    pj_thread_sleep(200);

    /* Give up at some point, to report a failure instead of a deadlock */
    if (srv_lock.mode == SRV_LOCK_DELETE_LOCKED)
        max_retry += PJSUA_ACQUIRE_CALL_TIMEOUT / 10;
    for (i = 0; i < max_retry && !srv_lock.has_pjsua; ++i) {
        if (PJSUA_TRY_LOCK() == PJ_SUCCESS)
            srv_lock.has_pjsua = PJ_TRUE;
        else
            pj_thread_sleep(10);
    }
    if (srv_lock.has_pjsua) {
        /* The account can't be deleted before the dialog is unlocked */
        if (srv_lock.mode == SRV_LOCK_DELETE) {
            srv_lock.status = pjsua_acc_del(srv_lock.acc_id);
        } else if (srv_lock.mode == SRV_LOCK_DELETE_CALL) {
            srv_lock.status = pjsua_call_make_call(srv_lock.acc_id,
                                                   &srv_lock.call_uri, NULL,
                                                   NULL, NULL, NULL);
        }
        if (srv_lock.mode != SRV_LOCK_DELETE_LOCKED)
            pjsip_pres_terminate(srv_lock.sub, PJ_TRUE);
        PJSUA_UNLOCK();
    }
    pjsip_dlg_dec_lock(srv_lock.dlg);
    return 0;
}

static pj_status_t srv_lock_start(pjsua_srv_pres *uapres)
{
    pj_status_t status;

    srv_lock.dlg = uapres->dlg;
    srv_lock.sub = uapres->sub;
    status = pj_thread_create(srv_lock.pool, "srv_lock", &srv_lock_thread,
                              NULL, 0, 0, &srv_lock.thread);
    if (status == PJ_SUCCESS)
        pj_sem_wait(srv_lock.ready);
    return status;
}

static void srv_lock_on_incoming_subscribe(pjsua_acc_id acc_id,
                                           pjsua_srv_pres *srv_pres,
                                           pjsua_buddy_id buddy_id,
                                           const pj_str_t *from,
                                           pjsip_rx_data *rdata,
                                           pjsip_status_code *code,
                                           pj_str_t *reason,
                                           pjsua_msg_data *msg_data)
{
    PJ_UNUSED_ARG(acc_id);
    PJ_UNUSED_ARG(buddy_id);
    PJ_UNUSED_ARG(from);
    PJ_UNUSED_ARG(rdata);
    PJ_UNUSED_ARG(code);
    PJ_UNUSED_ARG(reason);
    PJ_UNUSED_ARG(msg_data);

    if (!srv_lock.thread)
        srv_lock_start(srv_pres);
}

static pj_bool_t srv_lock_wait_buddy(pjsua_buddy_id buddy_id,
                                     pjsua_buddy_status buddy_status,
                                     const char *term_reason)
{
    unsigned elapsed;

    for (elapsed = 0; elapsed < 5000; elapsed += 50) {
        pjsua_buddy_info info;

        pjsua_handle_events(50);
        if (pjsua_buddy_get_info(buddy_id, &info) != PJ_SUCCESS)
            continue;
        if (term_reason ? !pj_strcmp2(&info.sub_term_reason, term_reason) :
                          info.status == buddy_status)
        {
            return PJ_TRUE;
        }
    }
    return PJ_FALSE;
}

static int srv_lock_order_test(pjsua_transport_id tp_id, int port,
                               enum srv_lock_mode mode)
{
    pjsua_acc_config   acc_cfg;
    pjsua_acc_id       acc_id;
    pjsua_buddy_id     buddy_id[2] = { PJSUA_INVALID_ID, PJSUA_INVALID_ID };
    pjsua_srv_pres    *uapres;
    pj_status_t        status;
    unsigned           i, elapsed;
    char               call_uri[64];
    int                rc = 0;

    PJ_LOG(3, (THIS_FILE, "  pjsua pres: server subscription ends in "
               "another thread, mode=%d", mode));

    pj_bzero(&srv_lock, sizeof(srv_lock));
    srv_lock.pool = pjsua_pool_create("srv_lock", 1000, 1000);
    status = pj_sem_create(srv_lock.pool, "srv_lock", 0, 1, &srv_lock.ready);
    if (status != PJ_SUCCESS) {
        pj_pool_release(srv_lock.pool);
        return -4605;
    }

    pjsua_acc_config_default(&acc_cfg);
    acc_cfg.id       = pj_str("sip:pjsua-pres-test@pjsip.org");
    acc_cfg.register_on_acc_add = PJ_FALSE;
    acc_cfg.allow_contact_rewrite = PJ_FALSE;
    acc_cfg.transport_id = tp_id;

    status = pjsua_acc_add(&acc_cfg, PJ_TRUE, &acc_id);
    if (status != PJ_SUCCESS) {
        pj_sem_destroy(srv_lock.ready);
        pj_pool_release(srv_lock.pool);
        return -4610;
    }
    pjsua_acc_set_online_status(acc_id, PJ_TRUE);

    pj_ansi_snprintf(call_uri, sizeof(call_uri),
                     "sip:pjsua-pres-test@127.0.0.1:%d", port);
    srv_lock.mode = mode;
    srv_lock.acc_id = acc_id;
    srv_lock.call_uri = pj_str(call_uri);

    /* There may be no sound device for the call */
    if (mode == SRV_LOCK_DELETE_CALL)
        pjsua_set_no_snd_dev();

    if (mode == SRV_LOCK_SUBSCRIBE) {
        pjsua_var.ua_cfg.cb.on_incoming_subscribe =
                                            &srv_lock_on_incoming_subscribe;
    }

    /* The first subscription is the one that ends */
    for (i = 0; i < PJ_ARRAY_SIZE(buddy_id); ++i) {
        pjsua_buddy_config bud_cfg;
        char uri[64];

        pj_ansi_snprintf(uri, sizeof(uri),
                         "sip:pjsua-pres-test%d@127.0.0.1:%d", i, port);
        pjsua_buddy_config_default(&bud_cfg);
        bud_cfg.uri = pj_str(uri);
        bud_cfg.subscribe = PJ_TRUE;
        status = pjsua_buddy_add(&bud_cfg, &buddy_id[i]);
        if (status != PJ_SUCCESS) {
            rc = -4620;
            goto on_return;
        }
        if (!srv_lock_wait_buddy(buddy_id[i], PJSUA_BUDDY_STATUS_ONLINE,
                                 NULL))
        {
            rc = -4630;
            goto on_return;
        }
    }

    if (mode != SRV_LOCK_SUBSCRIBE) {
        uapres = pjsua_var.acc[acc_id].pres_srv_list.next;
        if (srv_lock_start(uapres) != PJ_SUCCESS || !srv_lock.has_dlg) {
            rc = -4640;
            goto on_return;
        }

        if (mode == SRV_LOCK_NOTIFY) {
            status = pjsua_pres_notify(acc_id, uapres,
                                       PJSIP_EVSUB_STATE_ACTIVE, NULL, NULL,
                                       PJ_TRUE, NULL);
            if (status != PJ_EINVALIDOP)
                rc = -4650;
        } else if (mode == SRV_LOCK_UPDATE) {
            pjsua_acc_set_online_status(acc_id, PJ_FALSE);
            if (!srv_lock_wait_buddy(buddy_id[1],
                                     PJSUA_BUDDY_STATUS_OFFLINE, NULL))
            {
                rc = -4660;
            }
        } else if (mode == SRV_LOCK_DELETE_CALL) {
            pjsua_acc_del_param prm;

            pjsua_acc_del_param_default(&prm);
            prm.force = PJ_FALSE;
            status = pjsua_acc_del2(acc_id, &prm);
            if (status != PJ_EBUSY) {
                rc = -4662;
                if (status == PJ_SUCCESS)
                    acc_id = PJSUA_INVALID_ID;
            }
        } else {
            pj_bzero(&notify_cap, sizeof(notify_cap));
            status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                                 &mod_notify_cap);
            if (status != PJ_SUCCESS) {
                rc = -4663;
                goto on_return;
            }

            if (mode == SRV_LOCK_DELETE_LOCKED)
                PJSUA_LOCK();
            status = pjsua_acc_del(acc_id);
            if (mode == SRV_LOCK_DELETE_LOCKED)
                PJSUA_UNLOCK();
            acc_id = PJSUA_INVALID_ID;
            if (status != PJ_SUCCESS) {
                rc = -4665;
            } else if (!srv_lock_wait_buddy(buddy_id[1],
                                            PJSUA_BUDDY_STATUS_UNKNOWN,
                                            "noresource") ||
                       /* This one was busy, it is ended later */
                       (mode == SRV_LOCK_DELETE_LOCKED &&
                        !srv_lock_wait_buddy(buddy_id[0],
                                             PJSUA_BUDDY_STATUS_UNKNOWN,
                                             "noresource")))
            {
                rc = -4670;
            } else if (notify_cap.cnt == 0 || notify_cap.open_cnt != 0) {
                PJ_LOG(3, (THIS_FILE, "    error: the deleted account is "
                           "still shown as online"));
                rc = -4675;
            }
            pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(),
                                          &mod_notify_cap);
        }
    }

on_return:
    if (srv_lock.thread) {
        pj_thread_join(srv_lock.thread);
        pj_thread_destroy(srv_lock.thread);
    }
    if (rc == 0 && srv_lock.has_dlg && !srv_lock.has_pjsua) {
        PJ_LOG(3, (THIS_FILE, "    error: waited for the dialog with the "
                   "PJSUA lock held"));
        rc = -4680;
    } else if (rc == 0 && !srv_lock.thread) {
        rc = -4690;
    } else if (rc == 0 && srv_lock.status !=
               (mode == SRV_LOCK_DELETE ? PJ_EINVALIDOP : PJ_SUCCESS))
    {
        rc = -4695;
    }
    if (mode == SRV_LOCK_DELETE_CALL)
        pjsua_call_hangup_all();

    pjsua_var.ua_cfg.cb.on_incoming_subscribe = NULL;
    for (i = 0; i < PJ_ARRAY_SIZE(buddy_id); ++i) {
        if (buddy_id[i] != PJSUA_INVALID_ID)
            pjsua_buddy_del(buddy_id[i]);
    }
    for (elapsed = 0; elapsed < 500; elapsed += 50)
        pjsua_handle_events(50);
    if (acc_id != PJSUA_INVALID_ID)
        pjsua_acc_del(acc_id);
    pj_sem_destroy(srv_lock.ready);
    pj_pool_release(srv_lock.pool);
    return rc;
}
#endif  /* PJ_HAS_THREADS */


/*****************************************************************************
 * Main entry point
 *****************************************************************************/
int pjsua_pres_test(void)
{
    pjsua_config           ua_cfg;
    pjsua_logging_config   log_cfg;
    pjsua_transport_config tp_cfg;
    pjsua_transport_id     tp_id;
    pj_uint16_t            port;
    pj_bool_t              old_tcp_switch;
    pj_status_t            status;
    int rc = 0;

    PJ_LOG(3, (THIS_FILE, "pjsua presence test"));

    /* The pjsip test framework's global endpoint owns the tsx layer
     * singleton, which pjsua would try to register on its own endpoint.
     * Destroy it here and recreate it via restore_test_endpt() afterwards.
     */
    pjsip_endpt_destroy(endpt);
    endpt = NULL;

    status = pjsua_create();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_create failed (%d)", status));
        restore_test_endpt();
        return -3301;
    }

    pjsua_config_default(&ua_cfg);
    /* No worker threads: everything runs from pjsua_handle_events() */
    ua_cfg.thread_cnt = 0;

    pjsua_logging_config_default(&log_cfg);
    log_cfg.level         = 3;
    log_cfg.console_level = 3;

    status = pjsua_init(&ua_cfg, &log_cfg, NULL);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_init failed (%d)", status));
        pjsua_destroy();
        restore_test_endpt();
        return -3302;
    }

    pjsua_transport_config_default(&tp_cfg);
    tp_cfg.port = 0;  /* ephemeral */

    status = pjsua_transport_create(PJSIP_TRANSPORT_UDP, &tp_cfg, &tp_id);
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_transport_create failed (%d)", status));
        pjsua_destroy();
        restore_test_endpt();
        return -3303;
    }

    status = pjsua_start();
    if (status != PJ_SUCCESS) {
        PJ_LOG(1, (THIS_FILE, "  pjsua_start failed (%d)", status));
        pjsua_destroy();
        restore_test_endpt();
        return -3304;
    }

    {
        pjsua_transport_info ti;
        pjsua_transport_get_info(tp_id, &ti);
        port = pj_sockaddr_get_port(&ti.local_addr);
    }

    /* The PIDF NOTIFY is larger than the UDP threshold: keep it on UDP */
    old_tcp_switch = pjsip_cfg()->endpt.disable_tcp_switch;
    pjsip_cfg()->endpt.disable_tcp_switch = PJ_TRUE;

    /* ---- Run sub-tests ---- */
    rc = second_notify_test(tp_id, (int)port, PJ_FALSE);
    if (rc == 0)
        rc = unknown_state_copy_test(tp_id, (int)port);
    if (rc == 0)
        rc = failed_unsubscribe_test(tp_id, (int)port);
    if (rc == 0)
        rc = refresh_new_contact_test(tp_id, (int)port);
    if (rc == 0)
        rc = rejected_subscribe_test(tp_id, (int)port);
    if (rc == 0)
        rc = silent_terminate_test(PJ_FALSE);
    if (rc == 0)
        rc = silent_terminate_test(PJ_TRUE);
    if (rc == 0)
        rc = terminate_in_notify_test((int)port, PJ_TRUE);
    if (rc == 0)
        rc = terminate_in_notify_test((int)port, PJ_FALSE);
    if (rc == 0)
        rc = second_notify_test(tp_id, (int)port, PJ_TRUE);
    if (rc == 0)
        rc = bad_notify_test(tp_id, (int)port);
    if (rc == 0)
        rc = offline_test(tp_id, (int)port);
    if (rc == 0)
        rc = large_expires_test(tp_id, (int)port);
    if (rc == 0)
        rc = terminated_status_test(PJ_FALSE);
    if (rc == 0)
        rc = terminated_status_test(PJ_TRUE);
    if (rc == 0)
        rc = terminated_server_test(tp_id, (int)port);
    if (rc == 0)
        rc = terminated_mwi_test((int)port);
    if (rc == 0)
        rc = resubscribe_in_cb_test(tp_id, (int)port, RESUB_NOTIFY);
    if (rc == 0)
        rc = resubscribe_in_cb_test(tp_id, (int)port,
                                    RESUB_SUBSCRIBE_FAILED);
    if (rc == 0)
        rc = resubscribe_in_cb_test(tp_id, (int)port,
                                    RESUB_UNSUBSCRIBE_FAILED);
#if PJ_HAS_THREADS
    if (rc == 0)
        rc = srv_lock_order_test(tp_id, (int)port, SRV_LOCK_SUBSCRIBE);
    if (rc == 0)
        rc = srv_lock_order_test(tp_id, (int)port, SRV_LOCK_NOTIFY);
    if (rc == 0)
        rc = srv_lock_order_test(tp_id, (int)port, SRV_LOCK_UPDATE);
    if (rc == 0)
        rc = srv_lock_order_test(tp_id, (int)port, SRV_LOCK_DELETE);
    if (rc == 0)
        rc = srv_lock_order_test(tp_id, (int)port, SRV_LOCK_DELETE_CALL);
    if (rc == 0)
        rc = srv_lock_order_test(tp_id, (int)port, SRV_LOCK_DELETE_LOCKED);
#endif

    pjsip_cfg()->endpt.disable_tcp_switch = old_tcp_switch;

    pjsua_handle_events(500);
    pjsua_destroy2(PJSUA_DESTROY_NO_RX_MSG);

    restore_test_endpt();

    return rc;
}
