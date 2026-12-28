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
#include <pjsip_ua.h>
#include <pjlib.h>

#define THIS_FILE   "dlg_core_test.c"

/*
 * Regression test for issue #5100: pj_hash_calc_tolower() can legitimately
 * return zero for certain inputs. The dialog set hash table in sip_ua_layer.c
 * keys dialog sets by the (lowercased) local tag, and pjsip_ua_register_dlg()
 * used to reject a zero tag hash as if it were an "uncomputed" marker. A zero
 * hash is however a valid value: the dialog table must be able to register a
 * dialog set under such a tag and then find it again on incoming traffic.
 *
 * This test exercises the exact hash table usage pattern of sip_ua_layer.c
 * (register with the tag hash, then look up both with NULL and with the cached
 * hash) using a tag that is known to hash to zero, and verifies the dialog set
 * round-trips. It fails if any scheme stores the entry under a different hash
 * than the lookups recompute (e.g. remapping the zero hash on insert only).
 */
static int tag_hval_zero_test(void)
{
    /* This particular UUID djb2-hashes (lowercased, 32-bit) to exactly zero;
     * it is the local tag from the original bug report. */
    const pj_str_t zero_tag = { "d48600d9-514b-4655-a606-43a65dc1f54b", 36 };
    int marker = 12345;         /* stand-in for a dlg_set pointer value */
    pj_pool_t *pool;
    pj_hash_table_t *ht;
    pj_uint32_t hval;
    void *found;
    int rc = 0;

    /* Confirm the trigger condition still holds: the raw hash is zero. If the
     * hash algorithm ever changes, this vector may need to be regenerated. */
    hval = pj_hash_calc_tolower(0, NULL, &zero_tag);
    PJ_TEST_EQ(hval, 0, "test vector no longer hashes to zero", return -10);

    pool = pjsip_endpt_create_pool(endpt, "dlgtest", 4000, 4000);
    PJ_TEST_NOT_NULL(pool, NULL, return -20);
    ht = pj_hash_create(pool, 32);
    PJ_TEST_NOT_NULL(ht, NULL, {rc = -30; goto on_return;});

    /* Register the entry, mirroring pjsip_ua_register_dlg(): pass the cached
     * (zero) tag hash. */
    pj_hash_set_lower(pool, ht, zero_tag.ptr, (unsigned)zero_tag.slen,
                      hval, &marker);

    /* Lookup as the incoming-message paths do (sip_ua_layer.c:503/623/822):
     * NULL hval, so the table recomputes the hash. */
    found = pj_hash_get_lower(ht, zero_tag.ptr, (unsigned)zero_tag.slen, NULL);
    PJ_TEST_EQ(found, &marker, "zero-hash entry not found via recompute",
               {rc = -40; goto on_return;});

    /* Lookup as pjsip_ua_register_dlg()/unregister do: pass the cached hash. */
    found = pj_hash_get_lower(ht, zero_tag.ptr, (unsigned)zero_tag.slen, &hval);
    PJ_TEST_EQ(found, &marker, "zero-hash entry not found via cached hval",
               {rc = -50; goto on_return;});

    /* A different tag must not collide onto the zero-hash entry. */
    {
        const pj_str_t other = { "abc123", 6 };
        found = pj_hash_get_lower(ht, other.ptr, (unsigned)other.slen, NULL);
        PJ_TEST_EQ(found, NULL, "unexpected match for a different tag",
                   {rc = -60; goto on_return;});
    }

on_return:
    pjsip_endpt_release_pool(endpt, pool);
    return rc;
}

/* Header parameter handler for a redirection target, in sip_inv.c */
void pjsip_inv_process_hparam(pjsip_inv_session *sess,
                              const pj_str_t *hname,
                              const pj_str_t *hvalue,
                              pjsip_tx_data *tdata);

static unsigned count_hdrs(const pjsip_hdr *list)
{
    const pjsip_hdr *hdr;
    unsigned cnt = 0;

    for (hdr = list->next; hdr != list; hdr = hdr->next)
        ++cnt;
    return cnt;
}

/*
 * Header fields of a target URI that RFC 3261 section 19.1.5 says not to
 * honor, by full or compact name, and names that aren't a token, must not
 * reach the first INVITE of a dialog (e.g. from the Refer-To of a call
 * transfer) nor the request to a redirection target. Other header fields
 * are kept.
 */
static const struct {
    const char *uri_hdr;        /* As in the target URI */
    const char *name;           /* Unescaped */
    const char *value;
} ignored_hdrs[] = {
    { "Route=%3Csip:192.0.2.9%3Blr%3E", "Route", "<sip:192.0.2.9;lr>" },
    { "Record-Route=%3Csip:192.0.2.9%3Blr%3E", "Record-Route",
      "<sip:192.0.2.9;lr>" },
    { "v=SIP/2.0/UDP%20192.0.2.9", "v", "SIP/2.0/UDP 192.0.2.9" },
    { "f=%3Csip:eve%40192.0.2.9%3E", "f", "<sip:eve@192.0.2.9>" },
    { "t=%3Csip:eve%40192.0.2.9%3E", "t", "<sip:eve@192.0.2.9>" },
    { "i=injected", "i", "injected" },
    { "CSeq=1%20INVITE", "CSeq", "1 INVITE" },
    { "m=%3Csip:192.0.2.9%3E", "m", "<sip:192.0.2.9>" },
    { "k=injected", "k", "injected" },
    { "c=text/plain", "c", "text/plain" },
    { "User-Agent=injected", "User-Agent", "injected" },
    { "Route%20=%3Csip:192.0.2.9%3Blr%3E", "Route ", "<sip:192.0.2.9;lr>" },
    { "X%3A%20y%0D%0ARoute=%3Csip:192.0.2.9%3Blr%3E", "X: y\r\nRoute",
      "<sip:192.0.2.9;lr>" },
};

static int target_hdr_test(void)
{
    const pj_str_t local = pj_str("sip:dlg_core_test@127.0.0.1");
    const pj_str_t subject = pj_str("Subject");
    const pj_str_t subject_val = pj_str("hello");
    const pj_str_t crlf_val = pj_str("hi\r\nRoute: <sip:192.0.2.9;lr>");
    char buf[640];
    pj_str_t target;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;
    pjsip_hdr *hdr;
    char call_id_buf[PJ_GUID_MAX_LENGTH];
    char tag_buf[PJ_GUID_MAX_LENGTH];
    pj_str_t call_id, local_tag, remote_tag = { NULL, 0 };
    unsigned i, cnt;
    int rc = 0;

    PJ_TEST_SUCCESS(init_ua_layer(NULL), NULL, return -100);

    pj_ansi_strxcpy(buf, "sip:bob@127.0.0.1", sizeof(buf));
    for (i = 0; i < PJ_ARRAY_SIZE(ignored_hdrs); ++i) {
        PJ_TEST_TRUE(pj_ansi_strxcat(buf, i ? "&" : "?", sizeof(buf)) > 0 &&
                     pj_ansi_strxcat(buf, ignored_hdrs[i].uri_hdr,
                                     sizeof(buf)) > 0,
                     NULL, return -101);
    }
    PJ_TEST_TRUE(pj_ansi_strxcat(buf, "&Subject=hello", sizeof(buf)) > 0,
                 NULL, return -102);
    target = pj_str(buf);

    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local, &local,
                                         &target, &target, &dlg),
                    NULL, return -110);
    /* Without a session, the unlock below destroys the dialog */
    pjsip_dlg_inc_lock(dlg);
    for (hdr = dlg->inv_hdr.next; hdr != &dlg->inv_hdr; hdr = hdr->next) {
        if (pj_stricmp(&hdr->name, &subject) != 0) {
            PJ_LOG(3,(THIS_FILE, "  \"%.*s\" header taken from the target "
                      "URI", (int)hdr->name.slen, hdr->name.ptr));
            rc = -120;
        }
    }
    if (rc == 0) {
        PJ_TEST_EQ(count_hdrs(&dlg->inv_hdr), 1,
                   "Subject header not taken from the target URI",
                   rc = -130);
    }

    /* Look for this dialog afterwards, other tests may use the UA layer */
    PJ_ASSERT_RETURN(dlg->call_id->id.slen <= (int)sizeof(call_id_buf) &&
                     dlg->local.info->tag.slen <= (int)sizeof(tag_buf), -135);
    call_id.ptr = call_id_buf;
    pj_strcpy(&call_id, &dlg->call_id->id);
    local_tag.ptr = tag_buf;
    pj_strcpy(&local_tag, &dlg->local.info->tag);
    pjsip_dlg_dec_lock(dlg);
    PJ_TEST_TRUE(pjsip_ua_find_dialog(&call_id, &local_tag, &remote_tag,
                                      PJ_FALSE) == NULL,
                 "the dialog was not destroyed", rc = -140);
    if (rc != 0)
        return rc;

    target = pj_str("sip:bob@127.0.0.1");
    PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt, &pjsip_invite_method,
                                               &target, &local, &target,
                                               NULL, NULL, -1, NULL, &tdata),
                    NULL, return -150);
    cnt = count_hdrs(&tdata->msg->hdr);
    for (i = 0; i < PJ_ARRAY_SIZE(ignored_hdrs); ++i) {
        pj_str_t name = pj_str((char*)ignored_hdrs[i].name);
        pj_str_t value = pj_str((char*)ignored_hdrs[i].value);

        pjsip_inv_process_hparam(NULL, &name, &value, tdata);
        if (count_hdrs(&tdata->msg->hdr) != cnt) {
            PJ_LOG(3,(THIS_FILE, "  \"%s\" header taken from the "
                      "redirection target", ignored_hdrs[i].name));
            rc = -160;
            break;
        }
    }
    if (rc == 0) {
        pjsip_inv_process_hparam(NULL, &subject, &crlf_val, tdata);
        PJ_TEST_EQ(count_hdrs(&tdata->msg->hdr), cnt,
                   "header with a CRLF in its value taken from the "
                   "redirection target", rc = -165);
    }
    if (rc == 0) {
        pjsip_inv_process_hparam(NULL, &subject, &subject_val, tdata);
        PJ_TEST_NOT_NULL(pjsip_msg_find_hdr_by_name(tdata->msg, &subject,
                                                    NULL),
                         "Subject header not taken from the redirection "
                         "target", rc = -170);
    }
    pjsip_tx_data_dec_ref(tdata);

    return rc;
}

/*
 * The header fields of the target URI of a request, except one with a name
 * that isn't a token or a line break in its value, are added to it.
 */
static int request_hdr_test(void)
{
    const pj_str_t local = pj_str("sip:dlg_core_test@127.0.0.1");
    const pj_str_t target = pj_str("sip:bob@127.0.0.1"
                                   "?Route%20=%3Csip:192.0.2.9%3Blr%3E"
                                   "&X%3A%20y%0D%0ARoute=%3Csip:192.0.2.9"
                                   "%3Blr%3E"
                                   "&Subject=hi%0D%0ARoute:%20%3Csip:"
                                   "192.0.2.9%3Blr%3E"
                                   "&Priority=urgent");
    pjsip_tx_data *tdata;
    char buf[1500];
    pj_ssize_t len;
    int rc = 0;

    buf[0] = '\0';
    PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt,
                                               &pjsip_options_method,
                                               &target, &local, &local,
                                               NULL, NULL, -1, NULL, &tdata),
                    NULL, return -200);
    len = pjsip_msg_print(tdata->msg, buf, sizeof(buf) - 1);
    PJ_TEST_GT(len, 0, NULL, { rc = -210; goto on_return; });
    buf[len] = '\0';

    PJ_TEST_EQ(pj_ansi_strstr(buf, "Route"), NULL,
               "Route header taken from the target URI",
               { rc = -220; goto on_return; });
    PJ_TEST_NOT_NULL(pj_ansi_strstr(buf, "\r\nPriority: urgent\r\n"),
                     "Priority header not taken from the target URI",
                     rc = -230);

on_return:
    if (rc != 0)
        PJ_LOG(3,(THIS_FILE, "  Request:\n%s", buf));
    pjsip_tx_data_dec_ref(tdata);
    return rc;
}

/*
 * A header field of the target URI with a line break decoded in its value,
 * e.g. a Replaces in the Refer-To of a call transfer, must not add header
 * lines to the first INVITE of a dialog. The Replaces parser must not read
 * the Call-ID past the end of the line either.
 */
static int target_hdr_crlf_test(void)
{
    const pj_str_t local = pj_str("sip:dlg_core_test@127.0.0.1");
    const pj_str_t target = pj_str("sip:bob@127.0.0.1"
                                   "?Replaces=a%0D%0AX-Foo%3A%201"
                                   "%3Bto-tag%3Db%3Bfrom-tag%3Dc"
                                   "&Subject=hi%0D%0AX-Foo%3A%201"
                                   "&Priority=urgent");
    const pj_str_t replaces = pj_str("Replaces");
    const pj_str_t priority = pj_str("Priority");
    char value[] = "a\r\nX-Foo: 1;to-tag=b;from-tag=c";
    char buf[256];
    pj_pool_t *pool;
    pjsip_dialog *dlg;
    pjsip_hdr *hdr;
    int len;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  Line break in a header field of the target URI"));

    PJ_TEST_SUCCESS(init_ua_layer(NULL), NULL, return -300);
    PJ_TEST_SUCCESS(pjsip_replaces_init_module(endpt), NULL, return -301);

    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local, &local,
                                         &target, &target, &dlg),
                    NULL, return -310);
    /* Without a session, the unlock below destroys the dialog */
    pjsip_dlg_inc_lock(dlg);
    for (hdr = dlg->inv_hdr.next; hdr != &dlg->inv_hdr; hdr = hdr->next) {
        if (pj_stricmp(&hdr->name, &priority) != 0) {
            PJ_LOG(3,(THIS_FILE, "  \"%.*s\" header taken from the target "
                      "URI", (int)hdr->name.slen, hdr->name.ptr));
            rc = -320;
        }
    }
    if (rc == 0) {
        PJ_TEST_EQ(count_hdrs(&dlg->inv_hdr), 1,
                   "Priority header not taken from the target URI",
                   rc = -330);
    }
    pjsip_dlg_dec_lock(dlg);
    if (rc != 0)
        return rc;

    pool = pjsip_endpt_create_pool(endpt, "dlgcrlf", 512, 512);
    PJ_TEST_NOT_NULL(pool, NULL, return -340);
    hdr = (pjsip_hdr*) pjsip_parse_hdr(pool, &replaces, value,
                                       pj_ansi_strlen(value), NULL);
    if (hdr) {
        len = pjsip_hdr_print_on(hdr, buf, sizeof(buf));
        PJ_TEST_GT(len, 0, NULL, rc = -350);
        if (rc == 0 && (pj_memchr(buf, '\r', len) ||
                        pj_memchr(buf, '\n', len)))
        {
            PJ_LOG(3,(THIS_FILE, "  Replaces parsed past the end of the "
                      "line: %.*s", len, buf));
            rc = -360;
        }
    }
    pjsip_endpt_release_pool(endpt, pool);

    return rc;
}

int dlg_core_test(void)
{
    int rc;

    rc = tag_hval_zero_test();
    if (rc != 0)
        return rc;

    rc = target_hdr_test();
    if (rc != 0)
        return rc;

    rc = request_hdr_test();
    if (rc != 0)
        return rc;

    return target_hdr_crlf_test();
}

/* What the test sees of the request and its dialog */
static struct {
    pjsip_dialog            *dlg;
    pjsip_method_e           method;
    pj_bool_t                destroyed;
    pj_bool_t                sent;
    pj_bool_t                dlg_alive_at_tx;
    pj_bool_t                terminate_on_tx;
    unsigned                 addr_idx;
} tx_state;

static void on_watched_destroy(void *arg)
{
    PJ_UNUSED_ARG(arg);
    tx_state.destroyed = PJ_TRUE;
}

static pj_status_t watch_on_tx_request(pjsip_tx_data *tdata)
{
    if (tdata->msg->line.req.method.id == tx_state.method &&
        pjsip_tdata_get_dlg(tdata) == tx_state.dlg)
    {
        tx_state.sent = PJ_TRUE;
        tx_state.dlg_alive_at_tx = !tx_state.destroyed;
        tx_state.addr_idx = tdata->dest_info.cur_addr;

        /* Past the check of the stateless send, so it is still sent */
        if (tx_state.terminate_on_tx) {
            pjsip_transaction *tsx = (pjsip_transaction*)
                tdata->mod_data[pjsip_tsx_layer_instance()->id];

            tx_state.terminate_on_tx = PJ_FALSE;
            if (tsx)
                pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
        }
    }
    return PJ_SUCCESS;
}

static pjsip_module mod_tx_watch =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-tx-watch", 12 },             /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_TRANSPORT_LAYER-1,/* Priority            */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    &watch_on_tx_request,               /* on_tx_request()      */
    NULL,                               /* on_tx_response()     */
    NULL,                               /* on_tsx_state()       */
};

/* Create a locked dialog whose requests have to be resolved, and watch its
 * requests of this method and its destruction. Error codes are -230 to -260
 * minus off.
 */
static int create_routed_dlg(pj_pool_t *pool, pjsip_method_e method,
                             int off, pjsip_dialog **p_dlg)
{
    pj_str_t local = pj_str("sip:alice@127.0.0.1");
    pj_str_t remote = pj_str("sip:bob@127.0.0.1");
    pj_str_t route_name = pj_str("Route");
    char route_buf[] = "<sip:proxy.invalid;lr>";
    pjsip_route_hdr route_set, *route;
    pjsip_dialog *dlg;
    int rc = 0;

    pj_bzero(&held_query, sizeof(held_query));
    pj_bzero(&tx_state, sizeof(tx_state));
    tx_state.method = method;

    PJ_TEST_SUCCESS(pjsip_dlg_create_uac(pjsip_ua_instance(), &local, &local,
                                         &remote, &remote, &dlg),
                    NULL, return -230 - off);
    /* Without a session, any unlock would destroy the dialog: hold it */
    pjsip_dlg_inc_lock(dlg);
    tx_state.dlg = dlg;
    PJ_TEST_SUCCESS(pj_grp_lock_add_handler(dlg->grp_lock_, pool, NULL,
                                            &on_watched_destroy),
                    NULL, {pjsip_dlg_dec_lock(dlg); return -235 - off;});
    /* Past the caching pool's largest size class (64 KB), so that the
     * dialog's pool is really freed with the dialog; less on a small board
     */
    PJ_TEST_NOT_NULL(pj_pool_alloc(dlg->pool, PJTEST_TARGET_RAM_KB < 1024 ?
                                               72 * 1024 : 128 * 1024),
                     NULL, {rc = -240 - off; goto on_error;});

    /* A loose route to a host name, to be resolved */
    route = (pjsip_route_hdr*)
            pjsip_parse_hdr(pool, &route_name, route_buf,
                            sizeof(route_buf) - 1, NULL);
    PJ_TEST_NOT_NULL(route, NULL, {rc = -250 - off; goto on_error;});
    pj_list_init(&route_set);
    pj_list_push_back(&route_set, route);
    PJ_TEST_SUCCESS(pjsip_dlg_set_route_set(dlg, &route_set), NULL,
                    {rc = -260 - off; goto on_error;});

    *p_dlg = dlg;
    return 0;

on_error:
    pj_grp_lock_del_handler(dlg->grp_lock_, NULL, &on_watched_destroy);
    pjsip_dlg_dec_lock(dlg);
    return rc;
}

/* Answer the held query, then wait for the dialog to be destroyed */
static void answer_and_wait(pj_status_t status,
                            const pjsip_server_addresses *addr)
{
    unsigned i;

    (*held_query.cb)(status, held_query.token,
                     status == PJ_SUCCESS ? addr : NULL);
    for (i = 0; i < 250 && !tx_state.destroyed; ++i)
        flush_events(20);
}

/* How the held query is answered */
enum ack_answer
{
    ACK_RESOLVED,           /* the ACK is sent */
    ACK_UNRESOLVED,         /* the ACK fails */
    ACK_SECOND_ADDR,        /* the first address fails, the second is used */
    ACK_ANSWER_CNT
};

/* Send an ACK, end its dialog, then answer the query. Error codes are
 * offset by 200 for each kind of answer.
 */
static int ack_resolve_case(pj_pool_t *pool, enum ack_answer answer)
{
    pjsip_host_port via_addr;
    pjsip_server_addresses addr;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;
    pj_uint32_t dlg_set_cnt;
    int off = 200 * (int)answer;
    int rc = 0;

    dlg_set_cnt = pjsip_ua_get_dlg_set_count();
    rc = create_routed_dlg(pool, PJSIP_ACK_METHOD, off, &dlg);
    if (rc != 0)
        return rc;

    /* A Via sent-by, as pjsua sets for its calls */
    via_addr.host = pj_str("192.0.2.1");
    via_addr.port = 5060;
    PJ_TEST_SUCCESS(pjsip_dlg_set_via_sent_by(dlg, &via_addr, NULL), NULL,
                    {rc = -265 - off; goto on_error;});

    PJ_TEST_SUCCESS(pjsip_dlg_create_request(dlg, &pjsip_ack_method, 1,
                                             &tdata),
                    NULL, {rc = -270 - off; goto on_error;});
    PJ_TEST_SUCCESS(pjsip_dlg_send_request(dlg, tdata, -1, NULL), NULL,
                    {rc = -280 - off; goto on_error;});
    PJ_TEST_TRUE(held_query.started, "the ACK was not resolved asynchronously",
                 {rc = -290 - off; goto on_error;});

    /* From here on the held query is always answered, to free the ACK */
    PJ_TEST_EQ(dlg->tsx_count, 0, "the ACK holds a transaction",
               rc = -300 - off);

    /* Releasing the lock ends the dialog as before... */
    pjsip_dlg_dec_lock(dlg);
    PJ_TEST_EQ(pjsip_ua_get_dlg_set_count(), dlg_set_cnt,
               "the dialog was not unregistered", rc = -310 - off);
    /* ...but the ACK keeps its memory */
    PJ_TEST_TRUE(!tx_state.destroyed,
                 "the dialog was destroyed before its ACK was done",
                 rc = -315 - off);

    /* The answer arrives after the dialog has ended. No UDP6 transport, so
     * a first UDP6 address fails.
     */
    pj_bzero(&addr, sizeof(addr));
    if (answer == ACK_SECOND_ADDR)
        held_query_add_addr(&addr, PJSIP_TRANSPORT_UDP6);
    held_query_add_addr(&addr, PJSIP_TRANSPORT_UDP);
    answer_and_wait(answer == ACK_UNRESOLVED ? PJ_ERESOLVE : PJ_SUCCESS,
                    &addr);

    if (answer == ACK_UNRESOLVED) {
        PJ_TEST_TRUE(!tx_state.sent, "an unresolved ACK was sent",
                     rc = -320 - off);
    } else {
        PJ_TEST_TRUE(tx_state.sent, "the ACK was not sent",
                     rc = -320 - off);
        PJ_TEST_TRUE(tx_state.dlg_alive_at_tx,
                     "the ACK was sent with its dialog destroyed",
                     rc = -325 - off);
    }
    PJ_TEST_TRUE(tx_state.destroyed,
                 "the ACK did not release its dialog", rc = -330 - off);

    /* A dialog that is still alive keeps the handler from the pool */
    if (!tx_state.destroyed)
        pj_grp_lock_del_handler(dlg->grp_lock_, NULL, &on_watched_destroy);
    return rc;

on_error:
    pj_grp_lock_del_handler(dlg->grp_lock_, NULL, &on_watched_destroy);
    pjsip_dlg_dec_lock(dlg);
    return rc;
}

/* How the held query of a request with a transaction is answered */
enum tsx_answer
{
    TSX_RESOLVED_UDP,       /* printed before the transport is chosen */
    TSX_UNRESOLVED,
    TSX_RESOLVED_TCP,       /* not printed before the transport is chosen */
    TSX_SECOND_ADDR,        /* the first address fails */
    TSX_REARMED,            /* terminated while sent to the second address */
    TSX_ANSWER_CNT
};

/* Send a request of the dialog, terminate its transaction and end the
 * dialog, then answer the query. Error codes are offset by 200 for each
 * kind of answer, and by 600 more in create_routed_dlg(). A failure keeps
 * its first code.
 */
static int tsx_resolve_case(pj_pool_t *pool, enum tsx_answer answer)
{
    pjsip_server_addresses addr;
    pjsip_dialog *dlg;
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    pj_str_t key;
    unsigned i;
    pj_bool_t rearmed = (answer == TSX_REARMED);
    int off = 200 * (int)answer;
    int rc = 0;

    rc = create_routed_dlg(pool, PJSIP_OPTIONS_METHOD, off + 600, &dlg);
    if (rc != 0)
        return rc;

    PJ_TEST_SUCCESS(pjsip_dlg_create_request(dlg, &pjsip_options_method, -1,
                                             &tdata),
                    NULL, {rc = -870 - off; goto on_error;});
    PJ_TEST_SUCCESS(pjsip_dlg_send_request(dlg, tdata, -1, NULL), NULL,
                    {rc = -880 - off; goto on_error;});
    PJ_TEST_TRUE(held_query.started,
                 "the request was not resolved asynchronously",
                 {rc = -890 - off; goto on_error;});

    /* From here on the held query is always answered, to free the request */
    tsx = (pjsip_transaction*)
          tdata->mod_data[pjsip_tsx_layer_instance()->id];
    PJ_TEST_NOT_NULL(tsx, "the request has no transaction", rc = -900 - off);
    if (tsx) {
        pj_strdup(pool, &key, &tsx->transaction_key);
        if (rearmed)
            tx_state.terminate_on_tx = PJ_TRUE;
        else
            pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    }
    pjsip_dlg_dec_lock(dlg);

    /* Wait for the transaction to be unregistered */
    for (i = 0; tsx && !rearmed && i < 250 &&
         pjsip_tsx_layer_find_tsx2(&key, PJ_FALSE); ++i)
    {
        flush_events(20);
    }
    PJ_TEST_TRUE(!tsx || rearmed || !pjsip_tsx_layer_find_tsx2(&key, PJ_FALSE),
                 "the transaction was not unregistered",
                 if (!rc) rc = -905 - off);
    PJ_TEST_TRUE(!tx_state.destroyed,
                 "the dialog was destroyed before its request was done",
                 if (!rc) rc = -910 - off);

    pj_bzero(&addr, sizeof(addr));
    if (answer == TSX_SECOND_ADDR || rearmed)
        held_query_add_addr(&addr, PJSIP_TRANSPORT_UDP6);
    held_query_add_addr(&addr, answer == TSX_RESOLVED_TCP ?
                               PJSIP_TRANSPORT_TCP : PJSIP_TRANSPORT_UDP);
    answer_and_wait(answer == TSX_UNRESOLVED ? PJ_ERESOLVE : PJ_SUCCESS,
                    &addr);

    if (rearmed) {
        PJ_TEST_TRUE(tx_state.sent, "the request was not sent",
                     if (!rc) rc = -915 - off);
        PJ_TEST_TRUE(tx_state.dlg_alive_at_tx,
                     "the request was sent with its dialog destroyed",
                     if (!rc) rc = -916 - off);
        PJ_TEST_EQ(tx_state.addr_idx, 1, "the first address did not fail",
                   if (!rc) rc = -917 - off);
    } else {
        PJ_TEST_TRUE(!tx_state.sent,
                     "the request of a terminated transaction was sent",
                     if (!rc) rc = -920 - off);
    }
    PJ_TEST_TRUE(tx_state.destroyed,
                 "the request did not release its dialog",
                 if (!rc) rc = -930 - off);

    if (!tx_state.destroyed)
        pj_grp_lock_del_handler(dlg->grp_lock_, NULL, &on_watched_destroy);
    return rc;

on_error:
    pj_grp_lock_del_handler(dlg->grp_lock_, NULL, &on_watched_destroy);
    pjsip_dlg_dec_lock(dlg);
    return rc;
}

/* Answers the held query while the transaction user is told that the
 * transaction has ended.
 */
static void term_answer_on_tsx_state(pjsip_transaction *tsx, pjsip_event *e)
{
    PJ_UNUSED_ARG(e);
    if (tsx->state == PJSIP_TSX_STATE_TERMINATED)
        held_query_answer(PJ_TRUE);
}

static pjsip_module mod_term_answer =
{
    NULL, NULL,                         /* prev, next.          */
    { "mod-term-answer", 15 },          /* Name.                */
    -1,                                 /* Id                   */
    PJSIP_MOD_PRIORITY_APPLICATION,     /* Priority             */
    NULL,                               /* load()               */
    NULL,                               /* start()              */
    NULL,                               /* stop()               */
    NULL,                               /* unload()             */
    NULL,                               /* on_rx_request()      */
    NULL,                               /* on_rx_response()     */
    NULL,                               /* on_tx_request()      */
    NULL,                               /* on_tx_response()     */
    &term_answer_on_tsx_state,          /* on_tsx_state()       */
};

/* The request of a transaction is resolved while its user is told that the
 * transaction has ended: it must not be sent.
 */
static int tsx_notify_case(void)
{
    pj_str_t target = pj_str("sip:bob@notify.example");
    pj_str_t from = pj_str("sip:alice@127.0.0.1");
    pjsip_tx_data *tdata;
    pjsip_transaction *tsx;
    unsigned i;
    int rc = 0;

    pj_bzero(&held_query, sizeof(held_query));
    pj_bzero(&tx_state, sizeof(tx_state));
    tx_state.method = PJSIP_OPTIONS_METHOD;

    PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt, &pjsip_options_method,
                                               &target, &from, &target, NULL,
                                               NULL, -1, NULL, &tdata),
                    NULL, return -1740);
    PJ_TEST_SUCCESS(pjsip_tsx_create_uac(&mod_term_answer, tdata, &tsx),
                    NULL, {pjsip_tx_data_dec_ref(tdata); return -1745;});
    PJ_TEST_SUCCESS(pj_grp_lock_add_handler(tsx->grp_lock, NULL, NULL,
                                            &on_watched_destroy),
                    NULL, {pjsip_tx_data_dec_ref(tdata); rc = -1750;
                           goto on_error;});
    PJ_TEST_SUCCESS(pjsip_tsx_send_msg(tsx, NULL), NULL,
                    {pjsip_tx_data_dec_ref(tdata); rc = -1755;
                     goto on_error;});
    PJ_TEST_TRUE(held_query.started,
                 "the request was not resolved asynchronously",
                 {rc = -1760; goto on_error;});

    pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    for (i = 0; i < 250 && !tx_state.destroyed; ++i)
        flush_events(20);

    PJ_TEST_TRUE(!held_query.cb, "the query was not answered",
                 if (!rc) rc = -1765);
    PJ_TEST_TRUE(!tx_state.sent,
                 "the request was sent after its transaction ended",
                 if (!rc) rc = -1770);
    PJ_TEST_TRUE(tx_state.destroyed, "the transaction was not destroyed",
                 if (!rc) rc = -1775);
    return rc;

on_error:
    pjsip_tsx_terminate(tsx, PJSIP_SC_REQUEST_TERMINATED);
    return rc;
}

/*
 * A request may still wait for its destination to be resolved when its
 * dialog is released. The dialog, whose memory the request uses (e.g. its
 * route set), must live until the request is sent or fails:
 * - an ACK for a 2xx has no transaction, and is still sent;
 * - a request whose transaction is terminated meanwhile is not sent,
 *   unless it is already past the check of the stateless send, nor when it is
 *   resolved while the transaction user is told.
 * ASan also reports the access. As in inv_dec_ref_unlocked_test(), the
 * dialog pool is grown so that its release is a real free.
 */
int dlg_ack_resolve_test(void)
{
    pj_str_t lo = pj_str("127.0.0.1");
    pj_dns_resolver *prev_res;
    pj_sockaddr_in tp_addr;
    pjsip_transport *tp = NULL;
#if PJ_HAS_TCP
    pjsip_tpfactory *tcp = NULL;
#endif
    pj_pool_t *pool;
    pj_bool_t mod_registered = PJ_FALSE;
    int answer;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  Request outliving its dialog during resolution"));

    PJ_TEST_SUCCESS(init_ua_layer(NULL), NULL, return -200);

    pool = pjsip_endpt_create_pool(endpt, "acktest", 1000, 1000);
    PJ_TEST_NOT_NULL(pool, NULL, return -210);

    /* Detach the endpoint's resolver, so the external one doesn't destroy
     * it, and put it back at the end.
     */
    prev_res = pjsip_endpt_get_resolver(endpt);
    if (prev_res)
        pjsip_endpt_set_resolver(endpt, NULL);

    PJ_TEST_SUCCESS(pjsip_endpt_set_ext_resolver(endpt, &held_resolver), NULL,
                    {rc = -220; goto on_return;});

    /* The requests are sent over UDP and TCP: don't depend on other tests
     * for them
     */
    pj_sockaddr_in_init(&tp_addr, &lo, 0);
    PJ_TEST_SUCCESS(pjsip_udp_transport_start(endpt, &tp_addr, NULL, 1, &tp),
                    NULL, {rc = -222; goto on_return;});
#if PJ_HAS_TCP
    PJ_TEST_SUCCESS(pjsip_tcp_transport_start(endpt, &tp_addr, 1, &tcp),
                    NULL, {rc = -226; goto on_return;});
#endif
    PJ_TEST_SUCCESS(pjsip_endpt_register_module(endpt, &mod_tx_watch), NULL,
                    {rc = -224; goto on_return;});
    mod_registered = PJ_TRUE;
    PJ_TEST_SUCCESS(pjsip_endpt_register_module(endpt, &mod_term_answer),
                    NULL, {rc = -228; goto on_return;});

    for (answer = 0; answer < ACK_ANSWER_CNT && rc == 0; ++answer)
        rc = ack_resolve_case(pool, (enum ack_answer)answer);

    for (answer = 0; answer < TSX_ANSWER_CNT && rc == 0; ++answer) {
#if !PJ_HAS_TCP
        if (answer == TSX_RESOLVED_TCP)
            continue;
#endif
        rc = tsx_resolve_case(pool, (enum tsx_answer)answer);
    }
    if (rc == 0)
        rc = tsx_notify_case();

on_return:
    if (mod_registered)
        pjsip_endpt_unregister_module(endpt, &mod_tx_watch);
    if (mod_term_answer.id != -1)
        pjsip_endpt_unregister_module(endpt, &mod_term_answer);
    if (tp)
        pjsip_transport_shutdown(tp);
#if PJ_HAS_TCP
    if (tcp)
        (*tcp->destroy)(tcp);
#endif
    pjsip_endpt_set_ext_resolver(endpt, NULL);
    if (prev_res)
        pjsip_endpt_set_resolver(endpt, prev_res);
    pjsip_endpt_release_pool(endpt, pool);
    return rc;
}
