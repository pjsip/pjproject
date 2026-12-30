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


#define THIS_FILE   "txdata_test.c"


#define HFIND(msg,h,H) ((pjsip_##h##_hdr*) pjsip_msg_find_hdr(msg, PJSIP_H_##H, NULL))

#if PJTEST_SLOW_CPU
#   define LOOP     1000
#elif defined(PJ_DEBUG) && PJ_DEBUG!=0
#   define LOOP     10000
#else
#   define LOOP     100000
#endif


/*
 * This tests various core message creation functions. 
 */
static int core_txdata_test(void)
{
    pj_status_t status;
    pj_str_t target, from, to, contact, body;
    pjsip_rx_data dummy_rdata;
    pjsip_tx_data *invite, *invite2, *cancel, *response, *ack;

    PJ_LOG(3,(THIS_FILE, "   core transmit data test"));

    /* Create INVITE request. */
    target = pj_str("tel:+1");
    from = pj_str("tel:+0");
    to = pj_str("tel:+1");
    contact = pj_str("Bob <sip:+0@example.com;user=phone>");
    body = pj_str("Hello world!");

    status = pjsip_endpt_create_request( endpt, &pjsip_invite_method, &target,
                                         &from, &to, &contact, NULL, 10, &body,
                                         &invite);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create request", status);
        return -10;
    }

    /* Buffer must be invalid. */
    if (pjsip_tx_data_is_valid(invite) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: buffer must be invalid"));
        return -14;
    }
    /* Reference counter must be set to 1. */
    if (pj_atomic_get(invite->ref_cnt) != 1) {
        PJ_LOG(3,(THIS_FILE, "   error: invalid reference counter"));
        return -15;
    }
    /* Check message type. */
    if (invite->msg->type != PJSIP_REQUEST_MSG)
        return -16;
    /* Check method. */
    if (invite->msg->line.req.method.id != PJSIP_INVITE_METHOD)
        return -17;

    /* Check that mandatory headers are present. */
    if (HFIND(invite->msg, from, FROM) == 0)
        return -20;
    if (HFIND(invite->msg, to, TO) == 0)
        return -21;
    if (HFIND(invite->msg, contact, CONTACT) == 0)
        return -22;
    if (HFIND(invite->msg, cid, CALL_ID) == 0)
        return -23;
    if (HFIND(invite->msg, cseq, CSEQ) == 0)
        return -24;
    do {
        pjsip_via_hdr *via = HFIND(invite->msg, via, VIA);
        if (via == NULL)
            return -25;
        /* Branch param must be empty. */
        if (via->branch_param.slen != 0)
            return -26;
    } while (0);
    if (invite->msg->body == NULL)
        return -28;

    /* Create another INVITE request from first request. */
    status = pjsip_endpt_create_request_from_hdr( endpt, &pjsip_invite_method,
                                                  invite->msg->line.req.uri,
                                                  HFIND(invite->msg,from,FROM),
                                                  HFIND(invite->msg,to,TO),
                                                  HFIND(invite->msg,contact,CONTACT),
                                                  HFIND(invite->msg,cid,CALL_ID),
                                                  10, &body, &invite2);
    if (status != PJ_SUCCESS) {
        app_perror("   error: create second request failed", status);
        return -30;
    }
    
    /* Buffer must be invalid. */
    if (pjsip_tx_data_is_valid(invite2) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: buffer must be invalid"));
        return -34;
    }
    /* Reference counter must be set to 1. */
    if (pj_atomic_get(invite2->ref_cnt) != 1) {
        PJ_LOG(3,(THIS_FILE, "   error: invalid reference counter"));
        return -35;
    }
    /* Check message type. */
    if (invite2->msg->type != PJSIP_REQUEST_MSG)
        return -36;
    /* Check method. */
    if (invite2->msg->line.req.method.id != PJSIP_INVITE_METHOD)
        return -37;

    /* Check that mandatory headers are again present. */
    if (HFIND(invite2->msg, from, FROM) == 0)
        return -40;
    if (HFIND(invite2->msg, to, TO) == 0)
        return -41;
    if (HFIND(invite2->msg, contact, CONTACT) == 0)
        return -42;
    if (HFIND(invite2->msg, cid, CALL_ID) == 0)
        return -43;
    if (HFIND(invite2->msg, cseq, CSEQ) == 0)
        return -44;
    if (HFIND(invite2->msg, via, VIA) == 0)
        return -45;
    /*
    if (HFIND(invite2->msg, ctype, CONTENT_TYPE) == 0)
        return -46;
    if (HFIND(invite2->msg, clen, CONTENT_LENGTH) == 0)
        return -47;
    */
    if (invite2->msg->body == NULL)
        return -48;

    /* Done checking invite2. We can delete this. */
    if (pjsip_tx_data_dec_ref(invite2) != PJSIP_EBUFDESTROYED) {
        PJ_LOG(3,(THIS_FILE, "   error: request buffer not destroyed!"));
        return -49;
    }

    /* Initialize dummy rdata (to simulate receiving a request) 
     * We should never do this in real application, as there are many
     * many more fields need to be initialized!!
     */
    dummy_rdata.msg_info.cid = HFIND(invite->msg, cid, CALL_ID);
    dummy_rdata.msg_info.clen = NULL;
    dummy_rdata.msg_info.cseq = HFIND(invite->msg, cseq, CSEQ);
    dummy_rdata.msg_info.ctype = NULL;
    dummy_rdata.msg_info.from = HFIND(invite->msg, from, FROM);
    dummy_rdata.msg_info.max_fwd = NULL;
    dummy_rdata.msg_info.msg = invite->msg;
    dummy_rdata.msg_info.record_route = NULL;
    dummy_rdata.msg_info.require = NULL;
    dummy_rdata.msg_info.route = NULL;
    dummy_rdata.msg_info.to = HFIND(invite->msg, to, TO);
    dummy_rdata.msg_info.via = HFIND(invite->msg, via, VIA);

    /* Create a response message for the request. */
    status = pjsip_endpt_create_response( endpt, &dummy_rdata, 301, NULL, 
                                          &response);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create response", status);
        return -50;
    }
    
    /* Buffer must be invalid. */
    if (pjsip_tx_data_is_valid(response) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: buffer must be invalid"));
        return -54;
    }
    /* Check reference counter. */
    if (pj_atomic_get(response->ref_cnt) != 1) {
        PJ_LOG(3,(THIS_FILE, "   error: invalid ref count in response"));
        return -55;
    }
    /* Check message type. */
    if (response->msg->type != PJSIP_RESPONSE_MSG)
        return -56;
    /* Check correct status is set. */
    if (response->msg->line.status.code != 301)
        return -57;

    /* Check that mandatory headers are again present. */
    if (HFIND(response->msg, from, FROM) == 0)
        return -60;
    if (HFIND(response->msg, to, TO) == 0)
        return -61;
    /*
    if (HFIND(response->msg, contact, CONTACT) == 0)
        return -62;
     */
    if (HFIND(response->msg, cid, CALL_ID) == 0)
        return -63;
    if (HFIND(response->msg, cseq, CSEQ) == 0)
        return -64;
    if (HFIND(response->msg, via, VIA) == 0)
        return -65;

    /* This response message will be used later when creating ACK */

    /* Create CANCEL request for the original request. */
    status = pjsip_endpt_create_cancel( endpt, invite, &cancel);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create CANCEL request", status);
        return -80;
    }

    /* Buffer must be invalid. */
    if (pjsip_tx_data_is_valid(cancel) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: buffer must be invalid"));
        return -84;
    }
    /* Check reference counter. */
    if (pj_atomic_get(cancel->ref_cnt) != 1) {
        PJ_LOG(3,(THIS_FILE, "   error: invalid ref count in CANCEL request"));
        return -85;
    }
    /* Check message type. */
    if (cancel->msg->type != PJSIP_REQUEST_MSG)
        return -86;
    /* Check method. */
    if (cancel->msg->line.req.method.id != PJSIP_CANCEL_METHOD)
        return -87;

    /* Check that mandatory headers are again present. */
    if (HFIND(cancel->msg, from, FROM) == 0)
        return -90;
    if (HFIND(cancel->msg, to, TO) == 0)
        return -91;
    /*
    if (HFIND(cancel->msg, contact, CONTACT) == 0)
        return -92;
    */
    if (HFIND(cancel->msg, cid, CALL_ID) == 0)
        return -93;
    if (HFIND(cancel->msg, cseq, CSEQ) == 0)
        return -94;
    if (HFIND(cancel->msg, via, VIA) == 0)
        return -95;

    /* Done checking CANCEL request. */
    if (pjsip_tx_data_dec_ref(cancel) != PJSIP_EBUFDESTROYED) {
        PJ_LOG(3,(THIS_FILE, "   error: response buffer not destroyed!"));
        return -99;
    }

    /* Modify dummy_rdata to simulate receiving response. */
    pj_bzero(&dummy_rdata, sizeof(dummy_rdata));
    dummy_rdata.msg_info.msg = response->msg;
    dummy_rdata.msg_info.to = HFIND(response->msg, to, TO);

    /* Create ACK request */
    status = pjsip_endpt_create_ack( endpt, invite, &dummy_rdata, &ack );
    if (status != PJ_SUCCESS) {
        PJ_LOG(3,(THIS_FILE, "   error: unable to create ACK"));
        return -100;
    }
    /* Buffer must be invalid. */
    if (pjsip_tx_data_is_valid(ack) != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: buffer must be invalid"));
        return -104;
    }
    /* Check reference counter. */
    if (pj_atomic_get(ack->ref_cnt) != 1) {
        PJ_LOG(3,(THIS_FILE, "   error: invalid ref count in ACK request"));
        return -105;
    }
    /* Check message type. */
    if (ack->msg->type != PJSIP_REQUEST_MSG)
        return -106;
    /* Check method. */
    if (ack->msg->line.req.method.id != PJSIP_ACK_METHOD)
        return -107;
    /* Check Request-URI is present. */
    if (ack->msg->line.req.uri == NULL)
        return -108;

    /* Check that mandatory headers are again present. */
    if (HFIND(ack->msg, from, FROM) == 0)
        return -110;
    if (HFIND(ack->msg, to, TO) == 0)
        return -111;
    if (HFIND(ack->msg, cid, CALL_ID) == 0)
        return -112;
    if (HFIND(ack->msg, cseq, CSEQ) == 0)
        return -113;
    if (HFIND(ack->msg, via, VIA) == 0)
        return -114;
    if (ack->msg->body != NULL)
        return -115;

    /* Done checking invite message. */
    if (pjsip_tx_data_dec_ref(invite) != PJSIP_EBUFDESTROYED) {
        PJ_LOG(3,(THIS_FILE, "   error: response buffer not destroyed!"));
        return -120;
    }

    /* Done checking response message. */
    if (pjsip_tx_data_dec_ref(response) != PJSIP_EBUFDESTROYED) {
        PJ_LOG(3,(THIS_FILE, "   error: response buffer not destroyed!"));
        return -130;
    }

    /* Done checking ack message. */
    if (pjsip_tx_data_dec_ref(ack) != PJSIP_EBUFDESTROYED) {
        PJ_LOG(3,(THIS_FILE, "   error: response buffer not destroyed!"));
        return -140;
    }

    /* Done. */
    return 0;
}



/* 
 * This test demonstrate the bug as reported in:
 *  http://bugzilla.pjproject.net/show_bug.cgi?id=49
 */
#if INCLUDE_GCC_TEST
static int gcc_test()
{
    char msgbuf[512];
    pj_str_t target = pj_str("sip:alice@wonderland:5061;x-param=param%201"
                             "?X-Hdr-1=Header%201"
                             "&X-Empty-Hdr=");
    pjsip_tx_data *tdata;
    pjsip_parser_err_report err_list;
    pjsip_msg *msg;
    int len;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "   header param in URI to create request"));

    /* Create request with header param in target URI. */
    status = pjsip_endpt_create_request(endpt, &pjsip_invite_method, &target,
                                        &target, &target, &target, NULL, -1,
                                        NULL, &tdata);
    if (status != 0) {
        app_perror("   error: Unable to create request", status);
        return -200;
    }

    /* Print and parse the request.
     * We'll check that header params are not present in
     */
    len = pjsip_msg_print(tdata->msg, msgbuf, sizeof(msgbuf));
    if (len < 1) {
        PJ_LOG(3,(THIS_FILE, "   error: printing message"));
        pjsip_tx_data_dec_ref(tdata);
        return -250;
    }
    msgbuf[len] = '\0';

    PJ_LOG(5,(THIS_FILE, "%d bytes request created:--begin-msg--\n"
                         "%s\n"
                         "--end-msg--", len, msgbuf));

    /* Now parse the message. */
    pj_list_init(&err_list);
    msg = pjsip_parse_msg( tdata->pool, msgbuf, len, &err_list);
    if (msg == NULL) {
        pjsip_parser_err_report *e;

        PJ_LOG(3,(THIS_FILE, "   error: parsing message message"));

        e = err_list.next;
        while (e != &err_list) {
            PJ_LOG(3,(THIS_FILE, "     %s in line %d col %d hname=%.*s",
                                 pj_exception_id_name(e->except_code), 
                                 e->line, e->col+1,
                                 (int)e->hname.slen,
                                 e->hname.ptr));
            e = e->next;
        }

        pjsip_tx_data_dec_ref(tdata);
        return -255;
    }

    pjsip_tx_data_dec_ref(tdata);
    return 0;
}
#endif


/* This tests the request creating functions against the following
 * requirements:
 *  - header params in URI creates header in the request.
 *  - method and headers params are correctly shown or hidden in
 *    request URI, From, To, and Contact header.
 */
static int txdata_test_uri_params(void)
{
    char msgbuf[512];
    pj_str_t target = pj_str("sip:alice@wonderland:5061;x-param=param%201"
                             "?X-Hdr-1=Header%201"
                             "&X-Empty-Hdr=");
    pj_str_t contact;
    pj_str_t pname = pj_str("x-param");
    pj_str_t hname = pj_str("X-Hdr-1");
    pj_str_t hemptyname = pj_str("X-Empty-Hdr");
    pjsip_from_hdr *from_hdr;
    pjsip_to_hdr *to_hdr;
    pjsip_contact_hdr *contact_hdr;
    pjsip_generic_string_hdr *hdr;
    pjsip_tx_data *tdata;
    pjsip_sip_uri *uri;
    pjsip_param *param;
    pjsip_via_hdr *via;
    pjsip_parser_err_report err_list;
    pjsip_msg *msg;
    pj_ssize_t len;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "   header param in URI to create request"));

    /* Due to #930, contact argument is now parsed as Contact header, so
     * must enclose it with <> to make it be parsed as URI.
     */
    pj_ansi_snprintf(msgbuf, sizeof(msgbuf), "<%.*s>",
                     (int)target.slen, target.ptr);
    contact.ptr = msgbuf;
    contact.slen = strlen(msgbuf);

    /* Create request with header param in target URI. */
    status = pjsip_endpt_create_request(endpt, &pjsip_invite_method, &target,
                                        &target, &target, &contact, NULL, -1,
                                        NULL, &tdata);
    if (status != 0) {
        app_perror("   error: Unable to create request", status);
        return -200;
    }

    /* Fill up the Via header to prevent syntax error on parsing */
    via = (pjsip_via_hdr*) pjsip_msg_find_hdr(tdata->msg, PJSIP_H_VIA, NULL);
    via->transport = pj_str("TCP");
    via->sent_by.host = pj_str("127.0.0.1");

    /* Print and parse the request.
     * We'll check that header params are not present in
     */
    len = pjsip_msg_print(tdata->msg, msgbuf, sizeof(msgbuf));
    if (len < 1) {
        PJ_LOG(3,(THIS_FILE, "   error: printing message"));
        pjsip_tx_data_dec_ref(tdata);
        return -250;
    }
    msgbuf[len] = '\0';

    PJ_LOG(5,(THIS_FILE, "%ld bytes request created:--begin-msg--\n"
                         "%s\n"
                         "--end-msg--", (long)len, msgbuf));

    /* Now parse the message. */
    pj_list_init(&err_list);
    msg = pjsip_parse_msg( tdata->pool, msgbuf, len, &err_list);
    if (msg == NULL) {
        pjsip_parser_err_report *e;

        PJ_LOG(3,(THIS_FILE, "   error: parsing message message"));

        e = err_list.next;
        while (e != &err_list) {
            PJ_LOG(3,(THIS_FILE, "     %s in line %d col %d hname=%.*s",
                                 pj_exception_id_name(e->except_code), 
                                 e->line, e->col+1,
                                 (int)e->hname.slen,
                                 e->hname.ptr));
            e = e->next;
        }

        pjsip_tx_data_dec_ref(tdata);
        return -256;
    }

    /* Check the existence of port, other_param, and header param.
     * Port is now allowed in To and From header.
     */
    /* Port in request URI. */
    uri = (pjsip_sip_uri*) pjsip_uri_get_uri(msg->line.req.uri);
    if (uri->port != 5061) {
        PJ_LOG(3,(THIS_FILE, "   error: port not present in request URI"));
        pjsip_tx_data_dec_ref(tdata);
        return -260;
    }
    /* other_param in request_uri */
    param = pjsip_param_find(&uri->other_param, &pname);
    if (param == NULL || pj_strcmp2(&param->value, "param 1") != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: x-param not present in request URI"));
        pjsip_tx_data_dec_ref(tdata);
        return -261;
    }
    /* header param in request uri. */
    if (!pj_list_empty(&uri->header_param)) {
        PJ_LOG(3,(THIS_FILE, "   error: hparam in request URI"));
        pjsip_tx_data_dec_ref(tdata);
        return -262;
    }

    /* Port in From header. */
    from_hdr = (pjsip_from_hdr*) pjsip_msg_find_hdr(msg, PJSIP_H_FROM, NULL);
    uri = (pjsip_sip_uri*) pjsip_uri_get_uri(from_hdr->uri);
    if (uri->port != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: port most not exist in From header"));
        pjsip_tx_data_dec_ref(tdata);
        return -270;
    }
    /* other_param in From header */
    param = pjsip_param_find(&uri->other_param, &pname);
    if (param == NULL || pj_strcmp2(&param->value, "param 1") != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: x-param not present in From header"));
        pjsip_tx_data_dec_ref(tdata);
        return -271;
    }
    /* header param in From header. */
    if (!pj_list_empty(&uri->header_param)) {
        PJ_LOG(3,(THIS_FILE, "   error: hparam in From header"));
        pjsip_tx_data_dec_ref(tdata);
        return -272;
    }


    /* Port in To header. */
    to_hdr = (pjsip_to_hdr*) pjsip_msg_find_hdr(msg, PJSIP_H_TO, NULL);
    uri = (pjsip_sip_uri*) pjsip_uri_get_uri(to_hdr->uri);
    if (uri->port != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: port most not exist in To header"));
        pjsip_tx_data_dec_ref(tdata);
        return -280;
    }
    /* other_param in To header */
    param = pjsip_param_find(&uri->other_param, &pname);
    if (param == NULL || pj_strcmp2(&param->value, "param 1") != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: x-param not present in To header"));
        pjsip_tx_data_dec_ref(tdata);
        return -281;
    }
    /* header param in From header. */
    if (!pj_list_empty(&uri->header_param)) {
        PJ_LOG(3,(THIS_FILE, "   error: hparam in To header"));
        pjsip_tx_data_dec_ref(tdata);
        return -282;
    }



    /* Port in Contact header. */
    contact_hdr = (pjsip_contact_hdr*) pjsip_msg_find_hdr(msg, PJSIP_H_CONTACT, NULL);
    uri = (pjsip_sip_uri*) pjsip_uri_get_uri(contact_hdr->uri);
    if (uri->port != 5061) {
        PJ_LOG(3,(THIS_FILE, "   error: port not present in Contact header"));
        pjsip_tx_data_dec_ref(tdata);
        return -290;
    }
    /* other_param in Contact header */
    param = pjsip_param_find(&uri->other_param, &pname);
    if (param == NULL || pj_strcmp2(&param->value, "param 1") != 0) {
        PJ_LOG(3,(THIS_FILE, "   error: x-param not present in Contact header"));
        pjsip_tx_data_dec_ref(tdata);
        return -291;
    }
    /* header param in Contact header. */
    if (pj_list_empty(&uri->header_param)) {
        PJ_LOG(3,(THIS_FILE, "   error: hparam is missing in Contact header"));
        pjsip_tx_data_dec_ref(tdata);
        return -292;
    }
    /* Check for X-Hdr-1 */
    param = pjsip_param_find(&uri->header_param, &hname);
    if (param == NULL || pj_strcmp2(&param->value, "Header 1")!=0) {
        PJ_LOG(3,(THIS_FILE, "   error: hparam is missing in Contact header"));
        pjsip_tx_data_dec_ref(tdata);
        return -293;
    }
    /* Check for X-Empty-Hdr */
    param = pjsip_param_find(&uri->header_param, &hemptyname);
    if (param == NULL || pj_strcmp2(&param->value, "")!=0) {
        PJ_LOG(3,(THIS_FILE, "   error: hparam is missing in Contact header"));
        pjsip_tx_data_dec_ref(tdata);
        return -294;
    }


    /* Check that headers are present in the request. */
    hdr = (pjsip_generic_string_hdr*) 
        pjsip_msg_find_hdr_by_name(msg, &hname, NULL);
    if (hdr == NULL || pj_strcmp2(&hdr->hvalue, "Header 1")!=0) {
        PJ_LOG(3,(THIS_FILE, "   error: header X-Hdr-1 not created"));
        pjsip_tx_data_dec_ref(tdata);
        return -300;
    }

    hdr = (pjsip_generic_string_hdr*) 
        pjsip_msg_find_hdr_by_name(msg, &hemptyname, NULL);
    if (hdr == NULL || pj_strcmp2(&param->value, "")!=0) {
        PJ_LOG(3,(THIS_FILE, "   error: header X-Empty-Hdr not created"));
        pjsip_tx_data_dec_ref(tdata);
        return -330;
    }

    pjsip_tx_data_dec_ref(tdata);
    return 0;
}


/*
 * create request benchmark
 */
static int create_request_bench(pj_timestamp *p_elapsed)
{
    /* Messages alive at once, their pools on the heap: one per 64 KB of RAM */
    enum { COUNT = PJTEST_RAM_SCALE(64, 10, 100) };
    unsigned i, j;
    pjsip_tx_data *tdata[COUNT];
    pj_timestamp t1, t2, elapsed;
    pj_status_t status;

    pj_str_t str_target = pj_str("sip:someuser@someprovider.com");
    pj_str_t str_from = pj_str("\"Local User\" <sip:txdata_test@serviceprovider.com>");
    pj_str_t str_to = pj_str("\"Remote User\" <sip:remoteuser@serviceprovider.com>");
    pj_str_t str_contact = str_from;

    elapsed.u64 = 0;

    for (i=0; i<LOOP; i+=COUNT) {
        pj_bzero(tdata, sizeof(tdata));

        pj_get_timestamp(&t1);

        for (j=0; j<COUNT; ++j) {
            status = pjsip_endpt_create_request(endpt, &pjsip_invite_method,
                                                &str_target, &str_from, &str_to,
                                                &str_contact, NULL, -1, NULL,
                                                &tdata[j]);
            if (status != PJ_SUCCESS) {
                app_perror("    error: unable to create request", status);
                goto on_error;
            }
        }

        pj_get_timestamp(&t2);
        pj_sub_timestamp(&t2, &t1);
        pj_add_timestamp(&elapsed, &t2);
        
        for (j=0; j<COUNT; ++j)
            pjsip_tx_data_dec_ref(tdata[j]);
    }

    p_elapsed->u64 = elapsed.u64;
    return PJ_SUCCESS;

on_error:
    for (i=0; i<COUNT; ++i) {
        if (tdata[i])
            pjsip_tx_data_dec_ref(tdata[i]);
    }
    return -400;
}



/*
 * create response benchmark
 */
static int create_response_bench(pj_timestamp *p_elapsed)
{
    /* Messages alive at once, their pools on the heap: one per 64 KB of RAM */
    enum { COUNT = PJTEST_RAM_SCALE(64, 10, 100) };
    unsigned i, j;
    pjsip_via_hdr *via;
    pjsip_rx_data rdata;
    pjsip_tx_data *request;
    pjsip_tx_data *tdata[COUNT];
    pj_timestamp t1, t2, elapsed;
    pj_status_t status;

    /* Create the request first. */
    pj_str_t str_target = pj_str("sip:someuser@someprovider.com");
    pj_str_t str_from = pj_str("\"Local User\" <sip:txdata_test@serviceprovider.com>");
    pj_str_t str_to = pj_str("\"Remote User\" <sip:remoteuser@serviceprovider.com>");
    pj_str_t str_contact = str_from;

    status = pjsip_endpt_create_request(endpt, &pjsip_invite_method,
                                        &str_target, &str_from, &str_to,
                                        &str_contact, NULL, -1, NULL,
                                        &request);
    if (status != PJ_SUCCESS) {
        app_perror("    error: unable to create request", status);
        return status;
    }

    /* Create several Via headers */
    via = pjsip_via_hdr_create(request->pool);
    via->sent_by.host = pj_str("192.168.0.7");
    via->sent_by.port = 5061;
    via->transport = pj_str("udp");
    via->rport_param = 0;
    via->branch_param = pj_str("012345678901234567890123456789");
    via->recvd_param = pj_str("192.168.0.7");
    pjsip_msg_insert_first_hdr(request->msg, (pjsip_hdr*) pjsip_hdr_clone(request->pool, via));
    pjsip_msg_insert_first_hdr(request->msg, (pjsip_hdr*) pjsip_hdr_clone(request->pool, via));
    pjsip_msg_insert_first_hdr(request->msg, (pjsip_hdr*)via);
    

    /* Create "dummy" rdata from the tdata */
    pj_bzero(&rdata, sizeof(pjsip_rx_data));
    rdata.tp_info.pool = request->pool;
    rdata.msg_info.msg = request->msg;
    rdata.msg_info.from = (pjsip_from_hdr*) pjsip_msg_find_hdr(request->msg, PJSIP_H_FROM, NULL);
    rdata.msg_info.to = (pjsip_to_hdr*) pjsip_msg_find_hdr(request->msg, PJSIP_H_TO, NULL);
    rdata.msg_info.cseq = (pjsip_cseq_hdr*) pjsip_msg_find_hdr(request->msg, PJSIP_H_CSEQ, NULL);
    rdata.msg_info.cid = (pjsip_cid_hdr*) pjsip_msg_find_hdr(request->msg, PJSIP_H_FROM, NULL);
    rdata.msg_info.via = via;

    /*
     * Now benchmark create_response
     */
    elapsed.u64 = 0;

    for (i=0; i<LOOP; i+=COUNT) {
        pj_bzero(tdata, sizeof(tdata));

        pj_get_timestamp(&t1);

        for (j=0; j<COUNT; ++j) {
            status = pjsip_endpt_create_response(endpt, &rdata, 200, NULL, &tdata[j]);
            if (status != PJ_SUCCESS) {
                app_perror("    error: unable to create request", status);
                goto on_error;
            }
        }

        pj_get_timestamp(&t2);
        pj_sub_timestamp(&t2, &t1);
        pj_add_timestamp(&elapsed, &t2);
        
        for (j=0; j<COUNT; ++j)
            pjsip_tx_data_dec_ref(tdata[j]);
    }

    p_elapsed->u64 = elapsed.u64;
    pjsip_tx_data_dec_ref(request);
    return PJ_SUCCESS;

on_error:
    for (i=0; i<COUNT; ++i) {
        if (tdata[i])
            pjsip_tx_data_dec_ref(tdata[i]);
    }
    return -400;
}


/* Regression test for GHSA-j4c2-253v-jgxw: a non-SIP URI at the head of
 * the route set must never be read as a SIP URI when the destination of
 * a request is computed.
 */
static int route_uri_scheme_test(void)
{
    char tel_buf[] = "tel:+1;isub=AAAAAAAAAAAAAAAA";
    char sips_buf[] = "sips:bob@example.com";
    char sip_buf[] = "sip:proxy.example.com;lr";
    pj_pool_t *pool;
    pjsip_uri *tel_uri, *sips_uri, *sip_uri;
    pjsip_host_info dest;
    pjsip_tx_data *tdata;
    pjsip_route_hdr *route;
    pj_str_t target, from, to, contact;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "   route URI scheme test"));

    pool = pjsip_endpt_create_pool(endpt, "rturi", 1000, 1000);
    if (!pool)
        return -200;

    tel_uri = pjsip_parse_uri(pool, tel_buf, strlen(tel_buf), 0);
    sips_uri = pjsip_parse_uri(pool, sips_buf, strlen(sips_buf), 0);
    sip_uri = pjsip_parse_uri(pool, sip_buf, strlen(sip_buf), 0);
    if (!tel_uri || !sips_uri || !sip_uri) {
        PJ_LOG(3,(THIS_FILE, "   error: unable to parse test URIs"));
        pjsip_endpt_release_pool(endpt, pool);
        return -202;
    }

    /* A tel: target is never resolvable, whatever the Request-URI is. */
    status = pjsip_get_dest_info(tel_uri, sips_uri, pool, &dest);
    if (status != PJSIP_ENOROUTESET) {
        PJ_LOG(3,(THIS_FILE, "   error: tel: target with sips: Request-URI "
                             "returned %d", status));
        pjsip_endpt_release_pool(endpt, pool);
        return -204;
    }
    status = pjsip_get_dest_info(tel_uri, NULL, pool, &dest);
    if (status != PJSIP_ENOROUTESET) {
        PJ_LOG(3,(THIS_FILE, "   error: tel: target returned %d", status));
        pjsip_endpt_release_pool(endpt, pool);
        return -206;
    }

    /* The secure transport switch still works for a sip: target. */
    status = pjsip_get_dest_info(sip_uri, sips_uri, pool, &dest);
    if (status != PJ_SUCCESS ||
        (pjsip_cfg()->endpt.disable_tls_switch == 0 &&
         (dest.flag & PJSIP_TRANSPORT_SECURE) == 0))
    {
        PJ_LOG(3,(THIS_FILE, "   error: sip: target with sips: Request-URI "
                             "returned %d, flag %d", status, dest.flag));
        pjsip_endpt_release_pool(endpt, pool);
        return -208;
    }

    /* An in-dialog request whose first Route is a tel: URI. */
    target = pj_str("sips:bob@example.com");
    from = pj_str("sip:alice@example.com");
    to = pj_str("sip:bob@example.com");
    contact = pj_str("sip:alice@127.0.0.1");
    status = pjsip_endpt_create_request(endpt, &pjsip_bye_method, &target,
                                        &from, &to, &contact, NULL, 10, NULL,
                                        &tdata);
    if (status != PJ_SUCCESS) {
        app_perror("   error: unable to create request", status);
        pjsip_endpt_release_pool(endpt, pool);
        return -210;
    }
    route = pjsip_route_hdr_create(tdata->pool);
    route->name_addr.uri = (pjsip_uri*)pjsip_uri_clone(tdata->pool, tel_uri);
    pjsip_msg_insert_first_hdr(tdata->msg, (pjsip_hdr*)route);

    status = pjsip_get_request_dest(tdata, &dest);
    if (status != PJSIP_EINVALIDROUTEURI) {
        PJ_LOG(3,(THIS_FILE, "   error: pjsip_get_request_dest() with tel: "
                             "Route returned %d", status));
        pjsip_tx_data_dec_ref(tdata);
        pjsip_endpt_release_pool(endpt, pool);
        return -212;
    }
    status = pjsip_process_route_set(tdata, &dest);
    if (status != PJSIP_EINVALIDROUTEURI) {
        PJ_LOG(3,(THIS_FILE, "   error: pjsip_process_route_set() with tel: "
                             "Route returned %d", status));
        pjsip_tx_data_dec_ref(tdata);
        pjsip_endpt_release_pool(endpt, pool);
        return -214;
    }

    pjsip_tx_data_dec_ref(tdata);
    pjsip_endpt_release_pool(endpt, pool);
    return 0;
}


/* A sips Request-URI must be sent over secure transport, also when the
 * first route is a sip URI used as a strict route (RFC 5630 5.1.1).
 */
static int sips_route_transport_test(void)
{
    static const char *routes[] = {
        "<sip:proxy.example.com>",
        "<sip:proxy.example.com;lr>"
    };
    pj_str_t hname = { "Route", 5 };
    unsigned i, j;

    PJ_LOG(3,(THIS_FILE, "   sips Request-URI with sip route test"));

    for (i = 0; i < PJ_ARRAY_SIZE(routes); ++i) {
        pjsip_tx_data *tdata;
        pjsip_hdr *route;
        pjsip_host_info dest;
        pj_str_t target, from, to, contact;
        char hdr_line[64];
        int parsed_len = 0;
        pj_status_t status;

        target = pj_str("sips:bob@example.com");
        from = pj_str("sips:alice@example.com");
        to = pj_str("sips:bob@example.com");
        contact = pj_str("sips:alice@127.0.0.1");
        status = pjsip_endpt_create_request(endpt, &pjsip_bye_method,
                                            &target, &from, &to, &contact,
                                            NULL, 10, NULL, &tdata);
        if (status != PJ_SUCCESS) {
            app_perror("   error: unable to create request", status);
            return -220;
        }

        pj_ansi_snprintf(hdr_line, sizeof(hdr_line), "%s\r\n", routes[i]);
        route = (pjsip_hdr*) pjsip_parse_hdr(tdata->pool, &hname, hdr_line,
                                             pj_ansi_strlen(hdr_line),
                                             &parsed_len);
        if (!route) {
            PJ_LOG(3,(THIS_FILE, "   error: unable to parse %s", routes[i]));
            pjsip_tx_data_dec_ref(tdata);
            return -222;
        }
        pjsip_msg_add_hdr(tdata->msg, route);
        pj_bzero(&dest, sizeof(dest));

        /* The second pass restores a strict route first, as a resent
         * request does.
         */
        for (j = 0; j < 2; ++j) {
            status = pjsip_process_route_set(tdata, &dest);
            if (status != PJ_SUCCESS ||
                (pjsip_cfg()->endpt.disable_tls_switch == 0 &&
                 (dest.flag & PJSIP_TRANSPORT_SECURE) == 0))
            {
                PJ_LOG(3,(THIS_FILE, "   error: route %s, pass %u: status "
                                     "%d, flag %u", routes[i], j, status,
                                     dest.flag));
                pjsip_tx_data_dec_ref(tdata);
                return -224;
            }
        }

        pjsip_tx_data_dec_ref(tdata);
    }

    return 0;
}

/* The host that a request is resolved with */
static char resolved_buf[64];
static pj_str_t resolved_host;

static void fail_resolve(pjsip_resolver_t *resolver, pj_pool_t *pool,
                         const pjsip_host_info *target, void *token,
                         pjsip_resolver_callback *cb)
{
    PJ_UNUSED_ARG(resolver);
    PJ_UNUSED_ARG(pool);

    resolved_host.ptr = resolved_buf;
    pj_strncpy(&resolved_host, &target->addr.host, sizeof(resolved_buf));
    (*cb)(PJ_ERESOLVE, token, NULL);
}

/* Set an external resolver, or restore the previous one when it is NULL. The
 * DNS resolver is detached meanwhile, as an external one would destroy it.
 */
static pj_status_t swap_resolver(pjsip_ext_resolver *ext_res)
{
    static pj_dns_resolver *prev_res;

    if (ext_res) {
        prev_res = pjsip_endpt_get_resolver(endpt);
        if (prev_res)
            pjsip_endpt_set_resolver(endpt, NULL);
        return pjsip_endpt_set_ext_resolver(endpt, ext_res);
    }

    pjsip_endpt_set_ext_resolver(endpt, NULL);
    if (prev_res)
        pjsip_endpt_set_resolver(endpt, prev_res);
    return PJ_SUCCESS;
}

/* The maddr parameter tells where to send a request, but the server is
 * authenticated with the host of the URI.
 */
int txdata_dest_name_test(void)
{
    static pjsip_ext_resolver resolver = { &fail_resolve };
    static const struct {
        const char *target;
        const char *route;
        const char *initial_dest;   /* As set by the dialog */
        const char *host;           /* Expected host to resolve */
        const char *name;           /* Expected server name */
    } cases[] = {
        { "sips:bob@a.example", NULL, NULL, "a.example", "a.example" },
        { "sips:bob@a.example;maddr=m.example", NULL, NULL,
          "m.example", "a.example" },
        { "sip:bob@a.example;transport=tls;maddr=m.example", NULL, NULL,
          "m.example", "a.example" },
        { "sips:bob@a.example;maddr=n.example",
          "<sips:p.example;lr;maddr=m.example>", NULL,
          "m.example", "p.example" },
        /* Strict route */
        { "sips:bob@a.example;maddr=n.example",
          "<sips:p.example;maddr=m.example>", NULL,
          "m.example", "p.example" },
        /* With an IPv6 only selector, the initial destination replaces
         * another host that has no IPv6 address, but not the maddr of the
         * same destination.
         */
        { "sips:bob@a.example;maddr=m.example", NULL, "a.example",
          "m.example", "a.example" },
        { "sips:bob@b.example", NULL, "a.example",
          "a.example", "a.example" },
    };
    pj_str_t hname = { "Route", 5 };
    unsigned i;
    int rc = 0;

    PJ_TEST_SUCCESS(swap_resolver(&resolver), NULL,
                    {swap_resolver(NULL); return -300;});

    for (i = 0; i < PJ_ARRAY_SIZE(cases) && rc == 0; ++i) {
        pjsip_tx_data *tdata;
        pj_str_t target, from;
        char line[64];      /* The parsed route points to it */
        pj_status_t status;

        target = pj_str((char*)cases[i].target);
        from = pj_str("sips:alice@example.com");
        PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt,
                                                   &pjsip_options_method,
                                                   &target, &from, &target,
                                                   NULL, NULL, 10, NULL,
                                                   &tdata),
                        cases[i].target, {rc = -310; break;});
        /* To check it after the request fails */
        pjsip_tx_data_add_ref(tdata);

        if (cases[i].route) {
            pjsip_hdr *route;

            pj_ansi_snprintf(line, sizeof(line), "%s\r\n", cases[i].route);
            route = (pjsip_hdr*)pjsip_parse_hdr(tdata->pool, &hname, line,
                                                pj_ansi_strlen(line), NULL);
            PJ_TEST_NOT_NULL(route, cases[i].route, rc = -320);
            if (route)
                pjsip_msg_add_hdr(tdata->msg, route);
        }
        if (cases[i].initial_dest) {
            pjsip_tpselector sel;

            tdata->dest_info.name = pj_str((char*)cases[i].initial_dest);
            pj_bzero(&sel, sizeof(sel));
            sel.type = PJSIP_TPSELECTOR_IP_VER;
            sel.u.ip_ver = PJSIP_TPSELECTOR_USE_IPV6_ONLY;
            pjsip_tx_data_set_transport(tdata, &sel);
        }

        resolved_host.slen = 0;
        status = pjsip_endpt_send_request_stateless(endpt, tdata, NULL, NULL);
        PJ_TEST_SUCCESS(status, cases[i].target, rc = -330);
        if (status != PJ_SUCCESS)
            pjsip_tx_data_dec_ref(tdata);
        PJ_TEST_EQ(pj_strcmp2(&resolved_host, cases[i].host), 0,
                   cases[i].target, rc = -340);
        PJ_TEST_EQ(pj_strcmp2(&tdata->dest_info.name, cases[i].name), 0,
                   cases[i].target, rc = -350);
        pjsip_tx_data_dec_ref(tdata);
    }

    swap_resolver(NULL);
    return rc;
}

/* A TLS factory and transport that only record what they are used for */
static struct fake_tls
{
    pjsip_transport *tp[4];
    unsigned         created;
    unsigned         sent;
    unsigned         destroyed;
    pjsip_transport *last_tp;   /* The transport last sent with */
} fake_tls;

static pj_status_t fake_tls_send_msg(pjsip_transport *tp,
                                     pjsip_tx_data *tdata,
                                     const pj_sockaddr_t *rem_addr,
                                     int addr_len, void *token,
                                     pjsip_transport_callback callback)
{
    PJ_UNUSED_ARG(tdata);
    PJ_UNUSED_ARG(rem_addr);
    PJ_UNUSED_ARG(addr_len);
    PJ_UNUSED_ARG(token);
    PJ_UNUSED_ARG(callback);

    fake_tls.last_tp = tp;
    ++fake_tls.sent;
    return PJ_SUCCESS;
}

static pj_status_t fake_tls_destroy(pjsip_transport *tp)
{
    ++fake_tls.destroyed;
    pj_lock_destroy(tp->lock);
    pj_atomic_destroy(tp->ref_cnt);
    pjsip_endpt_release_pool(tp->endpt, tp->pool);
    return PJ_SUCCESS;
}

static pj_status_t fake_tls_create(pjsip_tpfactory *factory,
                                   pjsip_tpmgr *mgr, pjsip_endpoint *ept,
                                   const pj_sockaddr *rem_addr, int addr_len,
                                   pjsip_tx_data *tdata,
                                   pjsip_transport **p_tp)
{
    pj_pool_t *pool;
    pjsip_transport *tp;
    pj_status_t status;

    if (fake_tls.created == PJ_ARRAY_SIZE(fake_tls.tp))
        return PJ_ETOOMANY;

    pool = pjsip_endpt_create_pool(ept, "faketls", 1000, 1000);
    if (!pool)
        return PJ_ENOMEM;

    tp = PJ_POOL_ZALLOC_T(pool, pjsip_transport);
    pj_ansi_strxcpy(tp->obj_name, "faketls", sizeof(tp->obj_name));
    tp->pool = pool;
    tp->key.type = factory->type;
    pj_memcpy(&tp->key.rem_addr, rem_addr, addr_len);
    tp->addr_len = addr_len;
    tp->type_name = factory->type_name;
    tp->info = factory->info;
    tp->flag = factory->flag;
    tp->dir = PJSIP_TP_DIR_OUTGOING;
    if (tdata)
        pj_strdup(pool, &tp->remote_name.host, &tdata->dest_info.name);
    tp->endpt = ept;
    tp->tpmgr = mgr;
    tp->send_msg = &fake_tls_send_msg;
    tp->destroy = &fake_tls_destroy;

    status = pj_atomic_create(pool, 0, &tp->ref_cnt);
    if (status == PJ_SUCCESS)
        status = pj_lock_create_recursive_mutex(pool, "faketls", &tp->lock);
    if (status == PJ_SUCCESS)
        status = pjsip_transport_register(mgr, tp);
    if (status != PJ_SUCCESS) {
        if (tp->lock)
            pj_lock_destroy(tp->lock);
        if (tp->ref_cnt)
            pj_atomic_destroy(tp->ref_cnt);
        pjsip_endpt_release_pool(ept, pool);
        return status;
    }

    fake_tls.tp[fake_tls.created++] = tp;
    *p_tp = tp;
    return PJ_SUCCESS;
}

/* Resolve every host to the same TLS address */
static void same_addr_resolve(pjsip_resolver_t *resolver, pj_pool_t *pool,
                              const pjsip_host_info *target, void *token,
                              pjsip_resolver_callback *cb)
{
    pjsip_server_addresses addr;

    PJ_UNUSED_ARG(resolver);
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(target);

    pj_bzero(&addr, sizeof(addr));
    held_query_add_addr(&addr, PJSIP_TRANSPORT_TLS);
    (*cb)(PJ_SUCCESS, token, &addr);
}

static void on_raw_sent(void *token, pjsip_tx_data *tdata, pj_ssize_t sent)
{
    PJ_UNUSED_ARG(tdata);
    *(pj_ssize_t*)token = sent;
}

/* A raw send uses a TLS connection for the host of its URI only */
int txdata_raw_dest_name_test(void)
{
    static pjsip_ext_resolver resolver = { &same_addr_resolve };
    static const struct {
        const char *uri;
        const char *name;       /* Expected server name of the connection */
        unsigned    created;    /* Expected number of connections so far */
    } cases[] = {
        { "sips:a.example;maddr=m.example", "a.example", 1 },
        { "sips:a.example", "a.example", 1 },
        { "sips:b.example;maddr=m.example", "b.example", 2 },
        { "sips:m.example", "m.example", 3 },
    };
    pjsip_tpmgr *mgr = pjsip_endpt_get_tpmgr(endpt);
    pjsip_tpfactory factory;
    pjsip_tpselector sel;
    unsigned i;
    int rc = 0;

    pj_bzero(&fake_tls, sizeof(fake_tls));
    pj_bzero(&factory, sizeof(factory));
    pj_ansi_strxcpy(factory.obj_name, "faketls", sizeof(factory.obj_name));
    factory.type = PJSIP_TRANSPORT_TLS;
    factory.type_name = "TLS";
    factory.info = "fake TLS";
    factory.flag = pjsip_transport_get_flag_from_type(PJSIP_TRANSPORT_TLS);
    factory.create_transport2 = &fake_tls_create;

    /* Not to use any other TLS factory */
    pj_bzero(&sel, sizeof(sel));
    sel.type = PJSIP_TPSELECTOR_LISTENER;
    sel.u.listener = &factory;

    PJ_TEST_SUCCESS(swap_resolver(&resolver), NULL,
                    {swap_resolver(NULL); return -400;});
    PJ_TEST_SUCCESS(pjsip_tpmgr_register_tpfactory(mgr, &factory), NULL,
                    {swap_resolver(NULL); return -410;});

    for (i = 0; i < PJ_ARRAY_SIZE(cases) && rc == 0; ++i) {
        pj_str_t uri = pj_str((char*)cases[i].uri);
        pj_ssize_t sent = 0;

        PJ_TEST_SUCCESS(pjsip_endpt_send_raw_to_uri(endpt, &uri, &sel, "test",
                                                    4, &sent, &on_raw_sent),
                        cases[i].uri, {rc = -420; break;});
        PJ_TEST_EQ(sent, 4, cases[i].uri, {rc = -430; break;});
        PJ_TEST_EQ(fake_tls.sent, i + 1, cases[i].uri, {rc = -440; break;});
        PJ_TEST_EQ(fake_tls.created, cases[i].created, cases[i].uri,
                   rc = -450);
        PJ_TEST_EQ(pj_strcmp2(&fake_tls.last_tp->remote_name.host,
                              cases[i].name), 0,
                   cases[i].uri, rc = -460);
    }

    for (i = 0; i < fake_tls.created; ++i)
        pjsip_transport_shutdown(fake_tls.tp[i]);
    for (i = 0; i < 250 && fake_tls.destroyed < fake_tls.created; ++i)
        flush_events(20);
    PJ_TEST_EQ(fake_tls.destroyed, fake_tls.created, NULL, rc = -470);

    pjsip_tpmgr_unregister_tpfactory(mgr, &factory);
    swap_resolver(NULL);
    return rc;
}

int txdata_test(void)
{
    enum { REPEAT = 4 };
    unsigned i, msgs;
    pj_timestamp usec[REPEAT], min, freq;
    int status;

    status = pj_get_timestamp_freq(&freq);
    if (status != PJ_SUCCESS)
        return status;

    status = core_txdata_test();
    if (status  != 0)
        return status;

    status = route_uri_scheme_test();
    if (status != 0)
        return status;

    status = sips_route_transport_test();
    if (status != 0)
        return status;

#if INCLUDE_GCC_TEST
    status = gcc_test();
    if (status != 0)
        return status;
#endif

    status = txdata_test_uri_params();
    if (status != 0)
        return status;


    /*
     * Benchmark create_request()
     */
    PJ_LOG(3,(THIS_FILE, "   benchmarking request creation:"));
    for (i=0; i<REPEAT; ++i) {
        PJ_LOG(3,(THIS_FILE, "    test %d of %d..",
                  i+1, REPEAT));
        status = create_request_bench(&usec[i]);
        if (status != PJ_SUCCESS)
            return status;
    }

    min.u64 = PJ_UINT64(0xFFFFFFFFFFFFFFF);
    for (i=0; i<REPEAT; ++i) {
        if (usec[i].u64 < min.u64) min.u64 = usec[i].u64;
    }

    /* The clock may not advance while the CPU is busy (native_sim) */
    msgs = min.u64 ? (unsigned)(freq.u64 * LOOP / min.u64) : 0;

    PJ_LOG(3,(THIS_FILE, "    Requests created at %d requests/sec", msgs));

    report_ival("create-request-per-sec", 
                msgs, "msg/sec",
                "Number of typical request messages that can be created "
                "per second with <tt>pjsip_endpt_create_request()</tt>");


    /*
     * Benchmark create_response()
     */
    PJ_LOG(3,(THIS_FILE, "   benchmarking response creation:"));
    for (i=0; i<REPEAT; ++i) {
        PJ_LOG(3,(THIS_FILE, "    test %d of %d..",
                  i+1, REPEAT));
        status = create_response_bench(&usec[i]);
        if (status != PJ_SUCCESS)
            return status;
    }

    min.u64 = PJ_UINT64(0xFFFFFFFFFFFFFFF);
    for (i=0; i<REPEAT; ++i) {
        if (usec[i].u64 < min.u64) min.u64 = usec[i].u64;
    }

    /* The clock may not advance while the CPU is busy (native_sim) */
    msgs = min.u64 ? (unsigned)(freq.u64 * LOOP / min.u64) : 0;

    PJ_LOG(3,(THIS_FILE, "    Responses created at %d responses/sec", msgs));

    report_ival("create-response-per-sec", 
                msgs, "msg/sec",
                "Number of typical response messages that can be created "
                "per second with <tt>pjsip_endpt_create_response()</tt>");


    return 0;
}
 
