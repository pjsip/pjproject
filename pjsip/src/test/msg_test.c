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
#include <pjsip_simple.h>
#include <pjsip_ua.h>
#include <pjlib.h>

#define POOL_SIZE       8000
#if PJTEST_SLOW_CPU
#   define LOOP         2000
#elif defined(PJ_DEBUG) && PJ_DEBUG!=0
#   define LOOP         10000
#else
#   define LOOP         100000
#endif
#define AVERAGE_MSG_LEN 800
#define THIS_FILE       "msg_test.c"

static pjsip_msg *create_msg0(pj_pool_t *pool);
static pjsip_msg *create_msg1(pj_pool_t *pool);

#define STATUS_PARTIAL          1
#define STATUS_SYNTAX_ERROR     2

#define FLAG_DETECT_ONLY        1
#define FLAG_PARSE_ONLY         4
#define FLAG_PRINT_ONLY         8

struct test_msg
{
    char         msg[1024];
    pjsip_msg *(*creator)(pj_pool_t *pool);
    pj_size_t    len;
    int          expected_status;
} test_array[] = 
{
{
    /* 'Normal' message with all headers. */
    "INVITE sip:user@foo SIP/2.0\n"
    "from: Hi I'm Joe <sip:joe.user@bar.otherdomain.com>;tag=123457890123456\r\n"
    "To: Fellow User <sip:user@foo.bar.domain.com>\r\n"
    "Call-ID: 12345678901234567890@bar\r\n"
    "Content-Length: 0\r\n"
    "CSeq: 123456 INVITE\n"
    "Contact: <sip:joe@bar> ; q=0.5;expires=3600,sip:user@host;q=0.500\r"
    "  ,sip:user2@host2\n"
    "Content-Type: text/html ; charset=ISO-8859-4\r\n"
    "Route: <sip:bigbox3.site3.atlanta.com;lr>,\r\n"
    "  <sip:server10.biloxi.com;lr>\r\n"
    "Record-Route: <sip:server10.biloxi.com>,\r\n" /* multiple routes+folding*/
    "  <sip:bigbox3.site3.atlanta.com;lr>\n"
    "v: SIP/2.0/SCTP bigbox3.site3.atlanta.com;branch=z9hG4bK77ef4c230\n"
    "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bKnashds8\n" /* folding. */
    " ;received=192.0.2.1\r\n"
    "Via: SIP/2.0/UDP 10.2.1.1, SIP/2.0/TCP 192.168.1.1\n"
    "Organization: \r\n"
    "Max-Forwards: 70\n"
    "X-Header: \r\n"        /* empty header */
    "P-Associated-URI:\r\n" /* empty header without space */
    "\r\n",
    &create_msg0,
    0,
    PJ_SUCCESS
},
{
    /* Typical response message. */
    "SIP/2.0 200 OK\r\n"
    "Via: SIP/2.0/SCTP server10.biloxi.com;branch=z9hG4bKnashds8;rport;received=192.0.2.1\r\n"
    "Via: SIP/2.0/UDP bigbox3.site3.atlanta.com;branch=z9hG4bK77ef4c2312983.1;received=192.0.2.2\r\n"
    "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bK776asdhds ;received=192.0.2.3\r\n"
    "Route: <sip:proxy.sipprovider.com>\r\n"
    "Route: <sip:proxy.supersip.com:5060>\r\n"
    "Max-Forwards: 70\r\n"
    "To: Bob <sip:bob@biloxi.com>;tag=a6c85cf\r\n"
    "From: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
    "Call-ID: a84b4c76e66710@pc33.atlanta.com\r\n"
    "CSeq: 314159 INVITE\r\n"
    "Contact: <sips:bob@192.0.2.4>\r\n"
    "Content-Type: application/sdp\r\n"
    "Content-Length: 150\r\n"
    "\r\n"
    "v=0\r\n"
    "o=alice 53655765 2353687637 IN IP4 pc33.atlanta.com\r\n"
    "s=-\r\n"
    "t=0 0\r\n"
    "c=IN IP4 pc33.atlanta.com\r\n"
    "m=audio 3456 RTP/AVP 0 1 3 99\r\n"
    "a=rtpmap:0 PCMU/8000\r\n",
    &create_msg1,
    0,
    PJ_SUCCESS
},
{
    /* Torture message from RFC 4475
     * 3.1.1.1 A short tortuous INVITE
     */
    "INVITE sip:vivekg@chair-dnrc.example.com;unknownparam SIP/2.0\n"
    "TO :\n"
    " sip:vivekg@chair-dnrc.example.com ;   tag    = 1918181833n\n"
    "from   : \"J Rosenberg \\\\\\\"\"       <sip:jdrosen@example.com>\n"
    "  ;\n"
    "  tag = 98asjd8\n"
    "MaX-fOrWaRdS: 0068\n"
    "Call-ID: wsinv.ndaksdj@192.0.2.1\n"
    "Content-Length   : 150\n"
    "cseq: 0009\n"
    "  INVITE\n"
    "Via  : SIP  /   2.0\n"
    " /UDP\n"
    "    192.0.2.2;rport;branch=390skdjuw\n"
    "s :\n"
    "NewFangledHeader:   newfangled value\n"
    " continued newfangled value\n"
    "UnknownHeaderWithUnusualValue: ;;,,;;,;\n"
    "Content-Type: application/sdp\n"
    "Route:\n"
    " <sip:services.example.com;lr;unknownwith=value;unknown-no-value>\n"
    "v:  SIP  / 2.0  / TCP     spindle.example.com   ;\n"
    "  branch  =   z9hG4bK9ikj8  ,\n"
    " SIP  /    2.0   / UDP  192.168.255.111   ; branch=\n"
    " z9hG4bK30239\n"
    "m:\"Quoted string \\\"\\\"\" <sip:jdrosen@example.com> ; newparam =\n"
    "      newvalue ;\n"
    "  secondparam ; q = 0.33\r\n"
    "\r\n"
    "v=0\r\n"
    "o=mhandley 29739 7272939 IN IP4 192.0.2.3\r\n"
    "s=-\r\n"
    "c=IN IP4 192.0.2.4\r\n"
    "t=0 0\r\n"
    "m=audio 49217 RTP/AVP 0 12\r\n"
    "m=video 3227 RTP/AVP 31\r\n"
    "a=rtpmap:31 LPC\r\n",
    NULL,
    0,
    PJ_SUCCESS
},
{
    /* Torture message from RFC 4475
     * 3.1.1.2 Wide Range of Valid Characters
     */
    "!interesting-Method0123456789_*+`.%indeed'~ sip:1_unusual.URI~(to-be!sure)&isn't+it$/crazy?,/;;*:&it+has=1,weird!*pas$wo~d_too.(doesn't-it)@example.com SIP/2.0\n"
    "Via: SIP/2.0/UDP host1.example.com;rport;branch=z9hG4bK-.!%66*_+`'~\n"
    "To: \"BEL:\\\x07 NUL:\\\x00 DEL:\\\x7F\" <sip:1_unusual.URI~(to-be!sure)&isn't+it$/crazy?,/;;*@example.com>\n"
    "From: token1~` token2'+_ token3*%!.- <sip:mundane@example.com> ;fromParam''~+*_!.-%=\"\xD1\x80\xD0\xB0\xD0\xB1\xD0\xBE\xD1\x82\xD0\xB0\xD1\x8E\xD1\x89\xD0\xB8\xD0\xB9\";tag=_token~1'+`*%!-.\n"
    "Call-ID: intmeth.word%ZK-!.*_+'@word`~)(><:\\/\"][?}{\n"
    "CSeq: 139122385 !interesting-Method0123456789_*+`.%indeed'~\n"
    "Max-Forwards: 255\n"
    "extensionHeader-!.%*+_`'~: \xEF\xBB\xBF\xE5\xA4\xA7\xE5\x81\x9C\xE9\x9B\xBB\n"
    "Content-Length: 0\r\n\r\n",
    NULL,
    641,
    PJ_SUCCESS
},
{
    /* Torture message from RFC 4475
     * 3.1.1.3 Valid Use of the % Escaping Mechanism
     */
    "INVITE sip:sips%3Auser%40example.com@example.net SIP/2.0\n"
    "To: sip:%75se%72@example.com\n"
    "From: <sip:I%20have%20spaces@example.net>;tag=1234\n"
    "Max-Forwards: 87\n"
    "i: esc01.239409asdfakjkn23onasd0-3234\n"
    "CSeq: 234234 INVITE\n"
    "Via: SIP/2.0/UDP host5.example.net;rport;branch=z9hG4bKkdjuw\n"
    "C: application/sdp\n"
    "Contact:\n"
    "  <sip:cal%6Cer@192.168.0.2:5060;%6C%72;n%61me=v%61lue%25%34%31>\n"
    "Content-Length: 150\r\n"
    "\r\n"
    "v=0\r\n"
    "o=mhandley 29739 7272939 IN IP4 192.0.2.1\r\n"
    "s=-\r\n"
    "c=IN IP4 192.0.2.1\r\n"
    "t=0 0\r\n"
    "m=audio 49217 RTP/AVP 0 12\r\n"
    "m=video 3227 RTP/AVP 31\r\n"
    "a=rtpmap:31 LPC\r\n",
    NULL,
    0,
    PJ_SUCCESS
},
{
    /* Torture message from RFC 4475
     * 3.1.1.4 Escaped Nulls in URIs
     */
    "REGISTER sip:example.com SIP/2.0\r\n"
    "To: sip:null-%00-null@example.com\r\n"
    "From: sip:null-%00-null@example.com;tag=839923423\r\n"
    "Max-Forwards: 70\r\n"
    "Call-ID: escnull.39203ndfvkjdasfkq3w4otrq0adsfdfnavd\r\n"
    "CSeq: 14398234 REGISTER\r\n"
    "Via: SIP/2.0/UDP host5.example.com;rport;branch=z9hG4bKkdjuw\r\n"
    "Contact: <sip:%00@host5.example.com>\r\n"
    "Contact: <sip:%00%00@host5.example.com>\r\n"
    "L:0\r\n"
    "\r\n",
    NULL,
    0,
    PJ_SUCCESS
},
{
    /* Torture message from RFC 4475
     * 3.1.1.5 Use of % When It Is Not an Escape
     */
    "RE%47IST%45R sip:registrar.example.com SIP/2.0\r\n"
    "To: \"%Z%45\" <sip:resource@example.com>\r\n"
    "From: \"%Z%45\" <sip:resource@example.com>;tag=f232jadfj23\r\n"
    "Call-ID: esc02.asdfnqwo34rq23i34jrjasdcnl23nrlknsdf\r\n"
    "Via: SIP/2.0/TCP host.example.com;rport;branch=z9hG4bK209%fzsnel234\r\n"
    "CSeq: 29344 RE%47IST%45R\r\n"
    "Max-Forwards: 70\r\n"
    "Contact: <sip:alias1@host1.example.com>\r\n"
    "C%6Fntact: <sip:alias2@host2.example.com>\r\n"
    "Contact: <sip:alias3@host3.example.com>\r\n"
    "l: 0\r\n"
    "\r\n",
    NULL,
    0,
    PJ_SUCCESS
}
};

static struct
{
    int flag;
    pj_highprec_t detect_len, parse_len, print_len;
    pj_timestamp  detect_time, parse_time, print_time;
} var;

static pj_status_t test_entry( pj_pool_t *pool, struct test_msg *entry )
{
    pjsip_msg *parsed_msg, *ref_msg = NULL;
    static pjsip_msg *print_msg;
    pj_status_t status = PJ_SUCCESS;
    pj_ssize_t len;
    pj_str_t str1, str2;
    pjsip_hdr *hdr1, *hdr2;
    pj_timestamp t1, t2;
    pjsip_parser_err_report err_list;
    pj_size_t msg_size;
    char msgbuf1[PJSIP_MAX_PKT_LEN];
    char msgbuf2[PJSIP_MAX_PKT_LEN];
    enum { BUFLEN = 512 };

    if (entry->len==0)
        entry->len = pj_ansi_strlen(entry->msg);

    if (var.flag & FLAG_PARSE_ONLY)
        goto parse_msg;

    if (var.flag & FLAG_PRINT_ONLY) {
        if (print_msg == NULL)
            print_msg = entry->creator(pool);
        goto print_msg;
    }

    /* Detect message. */
    var.detect_len = var.detect_len + entry->len;
    pj_get_timestamp(&t1);
    status = pjsip_find_msg(entry->msg, entry->len, PJ_FALSE, &msg_size);
    if (status != PJ_SUCCESS) {
        if (status!=PJSIP_EPARTIALMSG || 
            entry->expected_status!=STATUS_PARTIAL)
        {
            app_perror("   error: unable to detect message", status);
            return -5;
        }
    }
    if (msg_size != entry->len) {
        PJ_LOG(3,(THIS_FILE, "   error: size mismatch"));
        return -6;
    }
    pj_get_timestamp(&t2);
    pj_sub_timestamp(&t2, &t1);
    pj_add_timestamp(&var.detect_time, &t2);

    if (var.flag & FLAG_DETECT_ONLY)
        return PJ_SUCCESS;
    
    /* Parse message. */
parse_msg:
    var.parse_len = var.parse_len + entry->len;
    pj_get_timestamp(&t1);
    pj_list_init(&err_list);
    parsed_msg = pjsip_parse_msg(pool, entry->msg, entry->len, &err_list);
    if (parsed_msg == NULL) {
        if (entry->expected_status != STATUS_SYNTAX_ERROR) {
            status = -10;
            if (err_list.next != &err_list) {
                PJ_LOG(3,(THIS_FILE, "   Syntax error in line %d col %d",
                              err_list.next->line, err_list.next->col));
            }
            goto on_return;
        }
        status = -11;
        goto on_return;
    }
    pj_get_timestamp(&t2);
    pj_sub_timestamp(&t2, &t1);
    pj_add_timestamp(&var.parse_time, &t2);

    if ((var.flag & FLAG_PARSE_ONLY) || entry->creator==NULL)
        return PJ_SUCCESS;

    /* Create reference message. */
    ref_msg = entry->creator(pool);
    if (ref_msg == NULL) {
        status = -12;
        goto on_return;
    }

    /* Create buffer for comparison. */
    str1.ptr = (char*)pj_pool_alloc(pool, BUFLEN);
    str2.ptr = (char*)pj_pool_alloc(pool, BUFLEN);

    /* Compare message type. */
    if (parsed_msg->type != ref_msg->type) {
        status = -20;
        goto on_return;
    }

    /* Compare request or status line. */
    if (parsed_msg->type == PJSIP_REQUEST_MSG) {
        pjsip_method *m1 = &parsed_msg->line.req.method;
        pjsip_method *m2 = &ref_msg->line.req.method;

        if (pjsip_method_cmp(m1, m2) != 0) {
            status = -30;
            goto on_return;
        }
        status = pjsip_uri_cmp(PJSIP_URI_IN_REQ_URI,
                               parsed_msg->line.req.uri, 
                               ref_msg->line.req.uri);
        if (status != PJ_SUCCESS) {
            app_perror("   error: request URI mismatch", status);
            status = -31;
            goto on_return;
        }
    } else {
        if (parsed_msg->line.status.code != ref_msg->line.status.code) {
            PJ_LOG(3,(THIS_FILE, "   error: status code mismatch"));
            status = -32;
            goto on_return;
        }
        if (pj_strcmp(&parsed_msg->line.status.reason, 
                      &ref_msg->line.status.reason) != 0) 
        {
            PJ_LOG(3,(THIS_FILE, "   error: status text mismatch"));
            status = -33;
            goto on_return;
        }
    }

    /* Compare headers. */
    hdr1 = parsed_msg->hdr.next;
    hdr2 = ref_msg->hdr.next;

    while (hdr1 != &parsed_msg->hdr && hdr2 != &ref_msg->hdr) {
        len = pjsip_hdr_print_on(hdr1, str1.ptr, BUFLEN);
        if (len < 0) {
            status = -40;
            goto on_return;
        }
        str1.ptr[len] = '\0';
        str1.slen = len;

        len = pjsip_hdr_print_on(hdr2, str2.ptr, BUFLEN);
        if (len < 0) {
            status = -50;
            goto on_return;
        }
        str2.ptr[len] = '\0';
        str2.slen = len;

        if (pj_strcmp(&str1, &str2) != 0) {
            status = -60;
            PJ_LOG(3,(THIS_FILE, "   error: header string mismatch:\n"
                          "   h1='%s'\n"
                          "   h2='%s'\n",
                          str1.ptr, str2.ptr));
            goto on_return;
        }

        hdr1 = hdr1->next;
        hdr2 = hdr2->next;
    }

    if (hdr1 != &parsed_msg->hdr || hdr2 != &ref_msg->hdr) {
        status = -70;
        goto on_return;
    }

    /* Compare body? */
    if (parsed_msg->body==NULL || ref_msg->body==NULL)
        goto print_msg;

    /* Compare msg body length. */
    if (parsed_msg->body->len != ref_msg->body->len) {
        status = -80;
        goto on_return;
    }

    /* Compare msg body content type. */
    if (pj_strcmp(&parsed_msg->body->content_type.type,
                  &ref_msg->body->content_type.type) != 0) {
        status = -90;
        goto on_return;
    }
    if (pj_strcmp(&parsed_msg->body->content_type.subtype,
                  &ref_msg->body->content_type.subtype) != 0) {
        status = -100;
        goto on_return;
    }

    /* Compare body content. */
    str1.slen = parsed_msg->body->print_body(parsed_msg->body,
                                             msgbuf1, sizeof(msgbuf1));
    if (str1.slen < 1) {
        status = -110;
        goto on_return;
    }
    str1.ptr = msgbuf1;

    str2.slen = ref_msg->body->print_body(ref_msg->body,
                                          msgbuf2, sizeof(msgbuf2));
    if (str2.slen < 1) {
        status = -120;
        goto on_return;
    }
    str2.ptr = msgbuf2;

    if (pj_strcmp(&str1, &str2) != 0) {
        status = -140;
        goto on_return;
    }
    
    /* Print message. */
print_msg:
    var.print_len = var.print_len + entry->len;
    pj_get_timestamp(&t1);
    if (var.flag & FLAG_PRINT_ONLY)
        ref_msg = print_msg;
    len = pjsip_msg_print(ref_msg, msgbuf1, PJSIP_MAX_PKT_LEN);
    if (len < 1) {
        status = -150;
        goto on_return;
    }
    pj_get_timestamp(&t2);
    pj_sub_timestamp(&t2, &t1);
    pj_add_timestamp(&var.print_time, &t2);


    status = PJ_SUCCESS;

on_return:
    return status;
}


static pjsip_msg *create_msg0(pj_pool_t *pool)
{

    pjsip_msg *msg;
    pjsip_name_addr *name_addr;
    pjsip_sip_uri *url;
    pjsip_fromto_hdr *fromto;
    pjsip_cid_hdr *cid;
    pjsip_clen_hdr *clen;
    pjsip_cseq_hdr *cseq;
    pjsip_contact_hdr *contact;
    pjsip_ctype_hdr *ctype;
    pjsip_routing_hdr *routing;
    pjsip_via_hdr *via;
    pjsip_generic_string_hdr *generic;
    pjsip_param *prm;
    pj_str_t str;

    msg = pjsip_msg_create(pool, PJSIP_REQUEST_MSG);

    /* "INVITE sip:user@foo SIP/2.0\n" */
    pjsip_method_set(&msg->line.req.method, PJSIP_INVITE_METHOD);
    url = pjsip_sip_uri_create(pool, 0);
    msg->line.req.uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->user, "user");
    pj_strdup2(pool, &url->host, "foo");

    /* "From: Hi I'm Joe <sip:joe.user@bar.otherdomain.com>;tag=123457890123456\r" */
    fromto = pjsip_from_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)fromto);
    pj_strdup2(pool, &fromto->tag, "123457890123456");
    name_addr = pjsip_name_addr_create(pool);
    fromto->uri = (pjsip_uri*)name_addr;
    pj_strdup2(pool, &name_addr->display, "Hi I'm Joe");
    url = pjsip_sip_uri_create(pool, 0);
    name_addr->uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->user, "joe.user");
    pj_strdup2(pool, &url->host, "bar.otherdomain.com");

    /* "To: Fellow User <sip:user@foo.bar.domain.com>\r\n" */
    fromto = pjsip_to_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)fromto);
    name_addr = pjsip_name_addr_create(pool);
    fromto->uri = (pjsip_uri*)name_addr;
    pj_strdup2(pool, &name_addr->display, "Fellow User");
    url = pjsip_sip_uri_create(pool, 0);
    name_addr->uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->user, "user");
    pj_strdup2(pool, &url->host, "foo.bar.domain.com");

    /* "Call-ID: 12345678901234567890@bar\r\n" */
    cid = pjsip_cid_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)cid);
    pj_strdup2(pool, &cid->id, "12345678901234567890@bar");

    /* "Content-Length: 0\r\n" */
    clen = pjsip_clen_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)clen);
    clen->len = 0;

    /* "CSeq: 123456 INVITE\n" */
    cseq = pjsip_cseq_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)cseq);
    cseq->cseq = 123456;
    pjsip_method_set(&cseq->method, PJSIP_INVITE_METHOD);

    /* "Contact: <sip:joe@bar>;q=0.5;expires=3600*/
    contact = pjsip_contact_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)contact);
    contact->q1000 = 500;
    contact->expires = 3600;
    name_addr = pjsip_name_addr_create(pool);
    contact->uri = (pjsip_uri*)name_addr;
    url = pjsip_sip_uri_create(pool, 0);
    name_addr->uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->user, "joe");
    pj_strdup2(pool, &url->host, "bar");

    /*, sip:user@host;q=0.500\r" */
    contact = pjsip_contact_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)contact);
    contact->q1000 = 500;
    name_addr = pjsip_name_addr_create(pool);
    contact->uri = (pjsip_uri*)name_addr;
    url = pjsip_sip_uri_create(pool, 0);
    name_addr->uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->user, "user");
    pj_strdup2(pool, &url->host, "host");

    /* "  ,sip:user2@host2\n" */
    contact = pjsip_contact_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)contact);
    name_addr = pjsip_name_addr_create(pool);
    contact->uri = (pjsip_uri*)name_addr;
    url = pjsip_sip_uri_create(pool, 0);
    name_addr->uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->user, "user2");
    pj_strdup2(pool, &url->host, "host2");

    /* "Content-Type: text/html; charset=ISO-8859-4\r" */
    ctype = pjsip_ctype_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)ctype);
    pj_strdup2(pool, &ctype->media.type, "text");
    pj_strdup2(pool, &ctype->media.subtype, "html");
    prm = PJ_POOL_ALLOC_T(pool, pjsip_param);
    prm->name = pj_str("charset");
    prm->value = pj_str("ISO-8859-4");
    pj_list_push_back(&ctype->media.param, prm);

    /* "Route: <sip:bigbox3.site3.atlanta.com;lr>,\r\n" */
    routing = pjsip_route_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)routing);
    url = pjsip_sip_uri_create(pool, 0);
    routing->name_addr.uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->host, "bigbox3.site3.atlanta.com");
    url->lr_param = 1;

    /* "  <sip:server10.biloxi.com;lr>\r" */
    routing = pjsip_route_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)routing);
    url = pjsip_sip_uri_create(pool, 0);
    routing->name_addr.uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->host, "server10.biloxi.com");
    url->lr_param = 1;

    /* "Record-Route: <sip:server10.biloxi.com>,\r\n" */
    routing = pjsip_rr_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)routing);
    url = pjsip_sip_uri_create(pool, 0);
    routing->name_addr.uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->host, "server10.biloxi.com");
    url->lr_param = 0;

    /* "  <sip:bigbox3.site3.atlanta.com;lr>\n" */
    routing = pjsip_rr_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)routing);
    url = pjsip_sip_uri_create(pool, 0);
    routing->name_addr.uri = (pjsip_uri*)url;
    pj_strdup2(pool, &url->host, "bigbox3.site3.atlanta.com");
    url->lr_param = 1;

    /* "Via: SIP/2.0/SCTP bigbox3.site3.atlanta.com;branch=z9hG4bK77ef4c230\n" */
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    pj_strdup2(pool, &via->transport, "SCTP");
    pj_strdup2(pool, &via->sent_by.host, "bigbox3.site3.atlanta.com");
    pj_strdup2(pool, &via->branch_param, "z9hG4bK77ef4c230");

    /* "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bKnashds8\n"
        " ;received=192.0.2.1\r\n" */
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    pj_strdup2(pool, &via->transport, "UDP");
    pj_strdup2(pool, &via->sent_by.host, "pc33.atlanta.com");
    pj_strdup2(pool, &via->branch_param, "z9hG4bKnashds8");
    pj_strdup2(pool, &via->recvd_param, "192.0.2.1");


    /* "Via: SIP/2.0/UDP 10.2.1.1, */ 
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    pj_strdup2(pool, &via->transport, "UDP");
    pj_strdup2(pool, &via->sent_by.host, "10.2.1.1");
    
    
    /*SIP/2.0/TCP 192.168.1.1\n" */
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    pj_strdup2(pool, &via->transport, "TCP");
    pj_strdup2(pool, &via->sent_by.host, "192.168.1.1");

    /* "Organization: \r" */
    str.ptr = "Organization";
    str.slen = 12;
    generic = pjsip_generic_string_hdr_create(pool, &str, NULL);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)generic);
    generic->hvalue.ptr = NULL;
    generic->hvalue.slen = 0;

    /* "Max-Forwards: 70\n" */
    str.ptr = "Max-Forwards";
    str.slen = 12;
    generic = pjsip_generic_string_hdr_create(pool, &str, NULL);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)generic);
    str.ptr = "70";
    str.slen = 2;
    generic->hvalue = str;

    /* "X-Header: \r\n" */
    str.ptr = "X-Header";
    str.slen = 8;
    generic = pjsip_generic_string_hdr_create(pool, &str, NULL);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)generic);
    str.ptr = NULL;
    str.slen = 0;
    generic->hvalue = str;

    /* P-Associated-URI:\r\n */
    str.ptr = "P-Associated-URI";
    str.slen = 16;
    generic = pjsip_generic_string_hdr_create(pool, &str, NULL);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)generic);
    str.ptr = NULL;
    str.slen = 0;
    generic->hvalue = str;

    return msg;
}

static pjsip_msg *create_msg1(pj_pool_t *pool)
{
    pjsip_via_hdr *via;
    pjsip_route_hdr *route;
    pjsip_name_addr *name_addr;
    pjsip_sip_uri *url;
    pjsip_max_fwd_hdr *max_fwd;
    pjsip_to_hdr *to;
    pjsip_from_hdr *from;
    pjsip_contact_hdr *contact;
    pjsip_ctype_hdr *ctype;
    pjsip_cid_hdr *cid;
    pjsip_clen_hdr *clen;
    pjsip_cseq_hdr *cseq;
    pjsip_msg *msg = pjsip_msg_create(pool, PJSIP_RESPONSE_MSG);
    pjsip_msg_body *body;

    //"SIP/2.0 200 OK\r\n"
    msg->line.status.code = 200;
    msg->line.status.reason = pj_str("OK");

    //"Via: SIP/2.0/SCTP server10.biloxi.com;branch=z9hG4bKnashds8;rport;received=192.0.2.1\r\n"
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    via->transport = pj_str("SCTP");
    via->sent_by.host = pj_str("server10.biloxi.com");
    via->branch_param = pj_str("z9hG4bKnashds8");
    via->rport_param = 0;
    via->recvd_param = pj_str("192.0.2.1");

    //"Via: SIP/2.0/UDP bigbox3.site3.atlanta.com;branch=z9hG4bK77ef4c2312983.1;received=192.0.2.2\r\n"
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    via->transport = pj_str("UDP");
    via->sent_by.host = pj_str("bigbox3.site3.atlanta.com");
    via->branch_param = pj_str("z9hG4bK77ef4c2312983.1");
    via->recvd_param = pj_str("192.0.2.2");

    //"Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bK776asdhds ;received=192.0.2.3\r\n"
    via = pjsip_via_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)via);
    via->transport = pj_str("UDP");
    via->sent_by.host = pj_str("pc33.atlanta.com");
    via->branch_param = pj_str("z9hG4bK776asdhds");
    via->recvd_param = pj_str("192.0.2.3");

    //"Route: <sip:proxy.sipprovider.com>\r\n"
    route = pjsip_route_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)route);
    url = pjsip_sip_uri_create(pool, PJ_FALSE);
    route->name_addr.uri = (pjsip_uri*)url;
    url->host = pj_str("proxy.sipprovider.com");
    
    //"Route: <sip:proxy.supersip.com:5060>\r\n"
    route = pjsip_route_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)route);
    url = pjsip_sip_uri_create(pool, PJ_FALSE);
    route->name_addr.uri = (pjsip_uri*)url;
    url->host = pj_str("proxy.supersip.com");
    url->port = 5060;

    //"Max-Forwards: 70\r\n"
    max_fwd = pjsip_max_fwd_hdr_create(pool, 70);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)max_fwd);

    //"To: Bob <sip:bob@biloxi.com>;tag=a6c85cf\r\n"
    to = pjsip_to_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)to);
    name_addr = pjsip_name_addr_create(pool);
    name_addr->display = pj_str("Bob");
    to->uri = (pjsip_uri*)name_addr;
    url = pjsip_sip_uri_create(pool, PJ_FALSE);
    name_addr->uri = (pjsip_uri*)url;
    url->user = pj_str("bob");
    url->host = pj_str("biloxi.com");
    to->tag = pj_str("a6c85cf");

    //"From: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
    from = pjsip_from_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)from);
    name_addr = pjsip_name_addr_create(pool);
    name_addr->display = pj_str("Alice");
    from->uri = (pjsip_uri*)name_addr;
    url = pjsip_sip_uri_create(pool, PJ_FALSE);
    name_addr->uri = (pjsip_uri*)url;
    url->user = pj_str("alice");
    url->host = pj_str("atlanta.com");
    from->tag = pj_str("1928301774");

    //"Call-ID: a84b4c76e66710@pc33.atlanta.com\r\n"
    cid = pjsip_cid_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)cid);
    cid->id = pj_str("a84b4c76e66710@pc33.atlanta.com");

    //"CSeq: 314159 INVITE\r\n"
    cseq = pjsip_cseq_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)cseq);
    cseq->cseq = 314159;
    pjsip_method_set(&cseq->method, PJSIP_INVITE_METHOD);

    //"Contact: <sips:bob@192.0.2.4>\r\n"
    contact = pjsip_contact_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)contact);
    name_addr = pjsip_name_addr_create(pool);
    contact->uri = (pjsip_uri*)name_addr;
    url = pjsip_sip_uri_create(pool, PJ_TRUE);
    name_addr->uri = (pjsip_uri*)url;
    url->user = pj_str("bob");
    url->host = pj_str("192.0.2.4");

    //"Content-Type: application/sdp\r\n"
    ctype = pjsip_ctype_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)ctype);
    ctype->media.type = pj_str("application");
    ctype->media.subtype = pj_str("sdp");

    //"Content-Length: 150\r\n"
    clen = pjsip_clen_hdr_create(pool);
    pjsip_msg_add_hdr(msg, (pjsip_hdr*)clen);
    clen->len = 150;

    // Body
    body = PJ_POOL_ZALLOC_T(pool, pjsip_msg_body);
    msg->body = body;
    body->content_type.type = pj_str("application");
    body->content_type.subtype = pj_str("sdp");
    body->data = (void*)
        "v=0\r\n"
        "o=alice 53655765 2353687637 IN IP4 pc33.atlanta.com\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "c=IN IP4 pc33.atlanta.com\r\n"
        "m=audio 3456 RTP/AVP 0 1 3 99\r\n"
        "a=rtpmap:0 PCMU/8000\r\n";
    body->len = (unsigned)pj_ansi_strlen((const char*) body->data);
    body->print_body = &pjsip_print_text_body;

    return msg;
}

/*****************************************************************************/

static pj_status_t simple_test(void)
{
    char stbuf[] = "SIP/2.0 180 Ringing like it never rings before";
    unsigned i;
    pjsip_status_line st_line;
    pj_status_t status;

    PJ_LOG(3,(THIS_FILE, "  simple test.."));
    
    status = pjsip_parse_status_line(stbuf, pj_ansi_strlen(stbuf), &st_line);
    if (status != PJ_SUCCESS)
        return status;

    for (i=0; i<PJ_ARRAY_SIZE(test_array); ++i) {
        pj_pool_t *pool;
        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        status = test_entry( pool, &test_array[i] );
        pjsip_endpt_release_pool(endpt, pool);

        if (status != PJ_SUCCESS)
            return status;
    }

    return PJ_SUCCESS;
}


#if INCLUDE_BENCHMARKS
static int msg_benchmark(unsigned *p_detect, unsigned *p_parse, 
                         unsigned *p_print)
{
    pj_pool_t *pool;
    int i, loop;
    pj_timestamp zero;
    pj_time_val elapsed;
    pj_highprec_t avg_detect, avg_parse, avg_print, kbytes;
    pj_status_t status = PJ_SUCCESS;

    pj_bzero(&var, sizeof(var));
    zero.u64 = 0;

    for (loop=0; loop<LOOP; ++loop) {
        for (i=0; i<(int)PJ_ARRAY_SIZE(test_array); ++i) {
            pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
            status = test_entry( pool, &test_array[i] );
            pjsip_endpt_release_pool(endpt, pool);

            if (status != PJ_SUCCESS)
                return status;
        }
    }

    kbytes = var.detect_len;
    pj_highprec_mod(kbytes, 1000000);
    pj_highprec_div(kbytes, 100000);
    elapsed = pj_elapsed_time(&zero, &var.detect_time);
    avg_detect = pj_elapsed_usec(&zero, &var.detect_time);
    pj_highprec_mul(avg_detect, AVERAGE_MSG_LEN * 1000);
    pj_highprec_div(avg_detect, var.detect_len);
    if (avg_detect == 0)
        avg_detect = 1;
    avg_detect = 1000000000 / avg_detect;

    PJ_LOG(3,(THIS_FILE, 
              "    %u.%u MB detected in %ld.%03lds (avg=%d msg detection/sec)", 
              (unsigned)(var.detect_len/1000000), (unsigned)kbytes,
              elapsed.sec, elapsed.msec,
              (unsigned)avg_detect));
    *p_detect = (unsigned)avg_detect;

    kbytes = var.parse_len;
    pj_highprec_mod(kbytes, 1000000);
    pj_highprec_div(kbytes, 100000);
    elapsed = pj_elapsed_time(&zero, &var.parse_time);
    avg_parse = pj_elapsed_usec(&zero, &var.parse_time);
    pj_highprec_mul(avg_parse, AVERAGE_MSG_LEN * 1000);
    pj_highprec_div(avg_parse, var.parse_len);
    if (avg_parse == 0)
        avg_parse = 1;
    avg_parse = 1000000000 / avg_parse;

    PJ_LOG(3,(THIS_FILE, 
              "    %u.%u MB parsed in %ld.%03lds (avg=%d msg parsing/sec)", 
              (unsigned)(var.parse_len/1000000), (unsigned)kbytes,
              elapsed.sec, elapsed.msec,
              (unsigned)avg_parse));
    *p_parse = (unsigned)avg_parse;

    kbytes = var.print_len;
    pj_highprec_mod(kbytes, 1000000);
    pj_highprec_div(kbytes, 100000);
    elapsed = pj_elapsed_time(&zero, &var.print_time);
    avg_print = pj_elapsed_usec(&zero, &var.print_time);
    pj_highprec_mul(avg_print, AVERAGE_MSG_LEN * 1000);
    pj_highprec_div(avg_print, var.print_len);
    if (avg_print == 0)
        avg_print = 1;
    avg_print = 1000000000 / avg_print;

    PJ_LOG(3,(THIS_FILE, 
              "    %u.%u MB printed in %ld.%03lds (avg=%d msg print/sec)", 
              (unsigned)(var.print_len/1000000), (unsigned)kbytes,
              elapsed.sec, elapsed.msec,
              (unsigned)avg_print));

    *p_print = (unsigned)avg_print;
    return status;
}
#endif  /* INCLUDE_BENCHMARKS */

/*****************************************************************************/
/* Test various header parsing and production */
static int hdr_test_accept0(pjsip_hdr *h);
#if PJSIP_MAX_ACCEPT_COUNT < 160
static int hdr_test_accept_overflow(pjsip_hdr *h);
#endif
static int hdr_test_accept1(pjsip_hdr *h);
static int hdr_test_accept2(pjsip_hdr *h);
static int hdr_test_allow0(pjsip_hdr *h);
static int hdr_test_authorization(pjsip_hdr *h);
static int hdr_test_cid(pjsip_hdr *h);
static int hdr_test_contact0(pjsip_hdr *h);
static int hdr_test_contact1(pjsip_hdr *h);
static int hdr_test_contact_q0(pjsip_hdr *h);
static int hdr_test_contact_q1(pjsip_hdr *h);
static int hdr_test_contact_q2(pjsip_hdr *h);
static int hdr_test_contact_q3(pjsip_hdr *h);
static int hdr_test_contact_q4(pjsip_hdr *h);
static int hdr_test_content_length(pjsip_hdr *h);
static int hdr_test_content_type(pjsip_hdr *h);
static int hdr_test_from(pjsip_hdr *h);
static int hdr_test_proxy_authenticate(pjsip_hdr *h);
static int hdr_test_record_route(pjsip_hdr *h);
static int hdr_test_supported(pjsip_hdr *h);
static int hdr_test_supported_with_leading_comma(pjsip_hdr *h);
static int hdr_test_supported_with_trailing_comma(pjsip_hdr *h);
static int hdr_test_supported_with_multiple_commas(pjsip_hdr *h);
static int hdr_test_supported_with_middle_commas(pjsip_hdr *h);
static int hdr_test_to(pjsip_hdr *h);
static int hdr_test_via(pjsip_hdr *h);
static int hdr_test_via_ipv6_1(pjsip_hdr *h);
static int hdr_test_via_ipv6_2(pjsip_hdr *h);
static int hdr_test_via_ipv6_3(pjsip_hdr *h);
static int hdr_test_retry_after1(pjsip_hdr *h);
static int hdr_test_subject_utf(pjsip_hdr *h);


#define GENERIC_PARAM        "p0=a;p1=\"ab:;cd\";p2=ab%3acd;p3"
#define GENERIC_PARAM_PARSED "p0=a;p1=\"ab:;cd\";p2=ab%3acd;p3"
#define PARAM_CHAR           "][/:&+$"
#define SIMPLE_ADDR_SPEC     "sip:host"
#define ADDR_SPEC            SIMPLE_ADDR_SPEC ";"PARAM_CHAR"="PARAM_CHAR ";p1=\";\""
#define NAME_ADDR            "<" ADDR_SPEC ">"

#define HDR_FLAG_PARSE_FAIL 1
#define HDR_FLAG_DONT_PRINT 2

struct hdr_test_t
{
    char *hname;
    char *hshort_name;
    char *hcontent;
    int  (*test)(pjsip_hdr*);
    unsigned flags;
} hdr_test_data[] =
{
    {
        /* Empty Accept */
        "Accept", NULL,
        "",
        &hdr_test_accept0
    },

#if PJSIP_MAX_ACCEPT_COUNT < 160
    {
        /* Overflowing generic string header */
        "Accept", NULL,
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a",
        &hdr_test_accept_overflow,
        HDR_FLAG_DONT_PRINT
    },
#endif

    {
        /* Normal Accept */
        "Accept", NULL,
        "application/*, text/plain",
        &hdr_test_accept1
    },

#if PJSIP_GENERIC_ARRAY_MAX_COUNT < 40
    {
        /* Overflowing Require: fails, unlike the other array headers */
        "Require", NULL,
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, " \
        "a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a, a",
        NULL,
        HDR_FLAG_PARSE_FAIL
    },
#endif

    {
        /* Accept with params */
        "Accept", NULL,
        "application/*;p1=v1, text/plain",
        &hdr_test_accept2
    },

    {
        /* Empty Allow */
        "Allow", NULL,
        "",
        &hdr_test_allow0,
    },

    {
        /* Authorization, testing which params should be quoted */
        "Authorization", NULL,
        "Digest username=\"username\", realm=\"realm\", nonce=\"nonce\", "  \
                "uri=\"sip:domain\", response=\"RESPONSE\", algorithm=MD5, "    \
                "cnonce=\"CNONCE\", opaque=\"OPAQUE\", qop=auth, nc=00000001",
        &hdr_test_authorization
    },

    {
        /* Call ID */
        "Call-ID", "i",
        "-.!%*_+`'~()<>:\\\"/[]?{}",
        &hdr_test_cid,
    },

    {
        /* Parameter belong to hparam */
        "Contact", "m",
        SIMPLE_ADDR_SPEC ";p1=v1",
        &hdr_test_contact0,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* generic-param in Contact header */
        "Contact", "m",
        NAME_ADDR ";" GENERIC_PARAM,
        &hdr_test_contact1
    },

    {
        /* q=0 parameter in Contact header */
        "Contact", "m",
        NAME_ADDR ";q=0",
        &hdr_test_contact_q0,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* q=0.5 parameter in Contact header */
        "Contact", "m",
        NAME_ADDR ";q=0.5",
        &hdr_test_contact_q1
    },

    {
        /* q=1 parameter in Contact header */
        "Contact", "m",
        NAME_ADDR ";q=1",
        &hdr_test_contact_q2
    },

    {
        /* q=1.0 parameter in Contact header */
        "Contact", "m",
        NAME_ADDR ";q=1.0",
        &hdr_test_contact_q3,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* q=1.1 parameter in Contact header */
        "Contact", "m",
        NAME_ADDR ";q=1.15",
        &hdr_test_contact_q4
    },
    {
        /* Non-digit in the fraction of Contact q */
        "Contact", "m",
        NAME_ADDR ";q=0.5x",
        NULL,
        HDR_FLAG_PARSE_FAIL
    },
    {
        /* Signed fraction of Contact q */
        "Contact", "m",
        NAME_ADDR ";q=0.-5",
        NULL,
        HDR_FLAG_PARSE_FAIL
    },

    {
        /* Content-Length */
        "Content-Length", "l",
        "10",
        &hdr_test_content_length
    },

    {
        /* Content-Type, with generic-param */
        "Content-Type", "c",
        "application/sdp" ";" GENERIC_PARAM,
        &hdr_test_content_type,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* From, testing parameters and generic-param */
        "From", "f",
        NAME_ADDR ";" GENERIC_PARAM,
        &hdr_test_from
    },

    {
        /* Proxy-Authenticate, testing which params should be quoted */
        "Proxy-Authenticate", NULL,
        "Digest realm=\"realm\",domain=\"sip:domain\",nonce=\"nonce\","  \
                "opaque=\"opaque\",stale=true,algorithm=MD5,qop=\"auth\"",
        &hdr_test_proxy_authenticate
    },

    {
        /* Record-Route, param belong to header */
        "Record-Route", NULL,
        NAME_ADDR ";" GENERIC_PARAM,
        &hdr_test_record_route
    },

    {
        /* Empty Supported */
        "Supported", "k",
        "",
        &hdr_test_supported
    },

    {
        /* Supported with leading comma (buggy MizuDroid format) */
        "Supported", "k",
        ",outbound",
        &hdr_test_supported_with_leading_comma,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* Supported with trailing comma */
        "Supported", "k",
        "outbound,",
        &hdr_test_supported_with_trailing_comma,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* Supported with multiple consecutive commas at beginning */
        "Supported", "k",
        ",,,outbound,path",
        &hdr_test_supported_with_multiple_commas,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* Supported with multiple consecutive commas in middle */
        "Supported", "k",
        "outbound,,,path",
        &hdr_test_supported_with_middle_commas,
        HDR_FLAG_DONT_PRINT
    },

    {
        /* To */
        "To", "t",
        NAME_ADDR ";" GENERIC_PARAM,
        &hdr_test_to
    },

    {
        /* Via */
        "Via", "v",
        "SIP/2.0/XYZ host" ";" GENERIC_PARAM,
        &hdr_test_via
    },

    {
        /* Via with IPv6 */
        "Via", "v",
        "SIP/2.0/UDP [::1]",
        &hdr_test_via_ipv6_1
    },

    {
        /* Via with IPv6 */
        "Via", "v",
        "SIP/2.0/UDP [::1]:5061",
        &hdr_test_via_ipv6_2
    },

    {
        /* Via with IPv6 */
        "Via", "v",
        "SIP/2.0/UDP [::1];rport=5061;received=::2",
        &hdr_test_via_ipv6_3
    },

    {
        /* Retry-After header with comment */
        "Retry-After", NULL,
        "10(Already Pending Register)",
        &hdr_test_retry_after1
    },

    {
        /* Non-ASCII UTF-8 characters in Subject */
        "Subject", NULL,
        "\xC0\x81",
        &hdr_test_subject_utf
    }
};

#if PJSIP_MAX_ACCEPT_COUNT < 160
/* More elements than the array holds: the first ones are kept, the
 * rest dropped, and the header still parses.
 */
static int hdr_test_accept_overflow(pjsip_hdr *h)
{
    pjsip_accept_hdr *hdr = (pjsip_accept_hdr*)h;
    unsigned i;

    if (h->type != PJSIP_H_ACCEPT)
        return -1000;

    if (hdr->count != PJSIP_MAX_ACCEPT_COUNT)
        return -1001;

    for (i=0; i<hdr->count; ++i) {
        if (pj_strcmp2(&hdr->values[i], "a") != 0)
            return -1002;
    }

    return 0;
}
#endif

/* "" */
static int hdr_test_accept0(pjsip_hdr *h)
{
    pjsip_accept_hdr *hdr = (pjsip_accept_hdr*)h;

    if (h->type != PJSIP_H_ACCEPT)
        return -1010;

    if (hdr->count != 0)
        return -1020;

    return 0;
}

/* "application/ *, text/plain\r\n" */
static int hdr_test_accept1(pjsip_hdr *h)
{
    pjsip_accept_hdr *hdr = (pjsip_accept_hdr*)h;

    if (h->type != PJSIP_H_ACCEPT)
        return -1110;

    if (hdr->count != 2)
        return -1120;

    if (pj_strcmp2(&hdr->values[0], "application/*"))
        return -1130;

    if (pj_strcmp2(&hdr->values[1], "text/plain"))
        return -1140;

    return 0;
}

/* "application/ *;p1=v1, text/plain\r\n" */
static int hdr_test_accept2(pjsip_hdr *h)
{
    pjsip_accept_hdr *hdr = (pjsip_accept_hdr*)h;

    if (h->type != PJSIP_H_ACCEPT)
        return -1210;

    if (hdr->count != 2)
        return -1220;

    if (pj_strcmp2(&hdr->values[0], "application/*;p1=v1"))
        return -1230;

    if (pj_strcmp2(&hdr->values[1], "text/plain"))
        return -1240;

    return 0;
}

/* "" */
static int hdr_test_allow0(pjsip_hdr *h)
{
    pjsip_allow_hdr *hdr = (pjsip_allow_hdr*)h;

    if (h->type != PJSIP_H_ALLOW)
        return -1310;

    if (hdr->count != 0)
        return -1320;

    return 0;

}


/*
        "Digest username=\"username\", realm=\"realm\", nonce=\"nonce\", "  \
                "uri=\"sip:domain\", response=\"RESPONSE\", algorithm=MD5, "    \
                "cnonce=\"CNONCE\", opaque=\"OPAQUE\", qop=auth, nc=00000001",
 */
static int hdr_test_authorization(pjsip_hdr *h)
{
    pjsip_authorization_hdr *hdr = (pjsip_authorization_hdr*)h;

    if (h->type != PJSIP_H_AUTHORIZATION)
        return -1410;

    if (pj_strcmp2(&hdr->scheme, "Digest"))
        return -1420;

    if (pj_strcmp2(&hdr->credential.digest.username, "username"))
        return -1421;

    if (pj_strcmp2(&hdr->credential.digest.realm, "realm"))
        return -1422;

    if (pj_strcmp2(&hdr->credential.digest.nonce, "nonce"))
        return -1423;

    if (pj_strcmp2(&hdr->credential.digest.uri, "sip:domain"))
        return -1424;

    if (pj_strcmp2(&hdr->credential.digest.response, "RESPONSE"))
        return -1425;

    if (pj_strcmp2(&hdr->credential.digest.algorithm, "MD5"))
        return -1426;

    if (pj_strcmp2(&hdr->credential.digest.cnonce, "CNONCE"))
        return -1427;

    if (pj_strcmp2(&hdr->credential.digest.opaque, "OPAQUE"))
        return -1428;

    if (pj_strcmp2(&hdr->credential.digest.qop, "auth"))
        return -1429;

    if (pj_strcmp2(&hdr->credential.digest.nc, "00000001"))
        return -1430;

    return 0;
}


/*
    "-.!%*_+`'~()<>:\\\"/[]?{}\r\n"
 */
static int hdr_test_cid(pjsip_hdr *h)
{
    pjsip_cid_hdr *hdr = (pjsip_cid_hdr*)h;

    if (h->type != PJSIP_H_CALL_ID)
        return -1510;

    if (pj_strcmp2(&hdr->id, "-.!%*_+`'~()<>:\\\"/[]?{}"))
        return -1520;

    return 0;
}

/*
 #define SIMPLE_ADDR_SPEC    "sip:host"
 */
static int test_simple_addr_spec(pjsip_uri *uri)
{
    pjsip_sip_uri *sip_uri = (pjsip_sip_uri *)pjsip_uri_get_uri(uri);

    if (!PJSIP_URI_SCHEME_IS_SIP(uri))
        return -900;

    if (pj_strcmp2(&sip_uri->host, "host"))
        return -910;

    if (sip_uri->port != 0)
        return -920;

    return 0;
}

/* 
#define PARAM_CHAR          "][/:&+$"
#define SIMPLE_ADDR_SPEC    "sip:host"
#define ADDR_SPEC            SIMPLE_ADDR_SPEC ";"PARAM_CHAR"="PARAM_CHAR ";p1=\";\""
#define NAME_ADDR           "<" ADDR_SPEC ">"
 */
static int nameaddr_test(void *uri)
{
    pjsip_sip_uri *sip_uri=(pjsip_sip_uri *)pjsip_uri_get_uri((pjsip_uri*)uri);
    pjsip_param *param;
    int rc;

    if (!PJSIP_URI_SCHEME_IS_SIP(uri))
        return -930;

    rc = test_simple_addr_spec((pjsip_uri*)sip_uri);
    if (rc != 0)
        return rc;

    if (pj_list_size(&sip_uri->other_param) != 2)
        return -940;

    param = sip_uri->other_param.next;

    if (pj_strcmp2(&param->name, PARAM_CHAR))
        return -942;

    if (pj_strcmp2(&param->value, PARAM_CHAR))
        return -943;

    param = param->next;
    if (pj_strcmp2(&param->name, "p1"))
        return -942;
    if (pj_strcmp2(&param->value, "\";\""))
        return -943;

    return 0;
}

/*
#define GENERIC_PARAM  "p0=a;p1=\"ab:;cd\";p2=ab%3acd;p3"
 */
static int generic_param_test(pjsip_param *param_head)
{
    pjsip_param *param;

    if (pj_list_size(param_head) != 4)
        return -950;

    param = param_head->next;

    if (pj_strcmp2(&param->name, "p0"))
        return -952;
    if (pj_strcmp2(&param->value, "a"))
        return -953;

    param = param->next;
    if (pj_strcmp2(&param->name, "p1"))
        return -954;
    if (pj_strcmp2(&param->value, "\"ab:;cd\""))
        return -955;

    param = param->next;
    if (pj_strcmp2(&param->name, "p2"))
        return -956;
    if (pj_strcmp2(&param->value, "ab%3acd"))
        return -957;

    param = param->next;
    if (pj_strcmp2(&param->name, "p3"))
        return -958;
    if (pj_strcmp2(&param->value, ""))
        return -959;

    return 0;
}



/*
    SIMPLE_ADDR_SPEC ";p1=v1\r\n"
 */
static int hdr_test_contact0(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    pjsip_param *param;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1610;

    rc = test_simple_addr_spec(hdr->uri);
    if (rc != 0)
        return rc;

    if (pj_list_size(&hdr->other_param) != 1)
        return -1620;

    param = hdr->other_param.next;

    if (pj_strcmp2(&param->name, "p1"))
        return -1630;

    if (pj_strcmp2(&param->value, "v1"))
        return -1640;

    return 0;
}

/*
    NAME_ADDR GENERIC_PARAM "\r\n",    
 */
static int hdr_test_contact1(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1710;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    rc = generic_param_test(&hdr->other_param);
    if (rc != 0)
        return rc;

    return 0;
}

/*
    NAME_ADDR ";q=0"
 */
static int hdr_test_contact_q0(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1710;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    if (hdr->q1000 != 0)
        return -1711;

    return 0;
}

/*
    NAME_ADDR ";q=0.5"
 */
static int hdr_test_contact_q1(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1710;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    if (hdr->q1000 != 500)
        return -1712;

    return 0;
}

/*
    NAME_ADDR ";q=1"
 */
static int hdr_test_contact_q2(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1710;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    if (hdr->q1000 != 1000)
        return -1713;

    return 0;
}

/*
    NAME_ADDR ";q=1.0"
 */
static int hdr_test_contact_q3(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1710;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    if (hdr->q1000 != 1000)
        return -1714;

    return 0;
}

/*
    NAME_ADDR ";q=1.15"
 */
static int hdr_test_contact_q4(pjsip_hdr *h)
{
    pjsip_contact_hdr *hdr = (pjsip_contact_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_CONTACT)
        return -1710;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    if (hdr->q1000 != 1150)
        return -1715;

    return 0;
}

/*
    "10"
 */
static int hdr_test_content_length(pjsip_hdr *h)
{
    pjsip_clen_hdr *hdr = (pjsip_clen_hdr*)h;

    if (h->type != PJSIP_H_CONTENT_LENGTH)
        return -1810;

    if (hdr->len != 10)
        return -1820;

    return 0;
}

/*
    "application/sdp" GENERIC_PARAM,
 */
static int hdr_test_content_type(pjsip_hdr *h)
{
    pjsip_ctype_hdr *hdr = (pjsip_ctype_hdr*)h;
    const pjsip_param *prm;

    if (h->type != PJSIP_H_CONTENT_TYPE)
        return -1910;

    if (pj_strcmp2(&hdr->media.type, "application"))
        return -1920;

    if (pj_strcmp2(&hdr->media.subtype, "sdp"))
        return -1930;

    /* Currently, if the media parameter contains escaped characters,
     * pjsip will print the parameter unescaped.
     */
    prm = hdr->media.param.next;
    if (prm == &hdr->media.param) return -1940;
    if (pj_strcmp2(&prm->name, "p0")) return -1941;
    if (pj_strcmp2(&prm->value, "a")) return -1942;

    prm = prm->next;
    if (prm == &hdr->media.param) return -1950;
    if (pj_strcmp2(&prm->name, "p1")) { PJ_LOG(3,("", "%.*s", (int)prm->name.slen, prm->name.ptr)); return -1951; }
    if (pj_strcmp2(&prm->value, "\"ab:;cd\"")) { PJ_LOG(3,("", "%.*s", (int)prm->value.slen, prm->value.ptr)); return -1952; }

    prm = prm->next;
    if (prm == &hdr->media.param) return -1960;
    if (pj_strcmp2(&prm->name, "p2")) return -1961;
    if (pj_strcmp2(&prm->value, "ab%3acd")) return -1962;

    prm = prm->next;
    if (prm == &hdr->media.param) return -1970;
    if (pj_strcmp2(&prm->name, "p3")) return -1971;
    if (pj_strcmp2(&prm->value, "")) return -1972;

    return 0;
}

/*
    NAME_ADDR GENERIC_PARAM,
 */
static int hdr_test_from(pjsip_hdr *h)
{
    pjsip_from_hdr *hdr = (pjsip_from_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_FROM)
        return -2010;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    rc = generic_param_test(&hdr->other_param);
    if (rc != 0)
        return rc;

    return 0;
}

/*
        "Digest realm=\"realm\", domain=\"sip:domain\", nonce=\"nonce\", "  \
                "opaque=\"opaque\", stale=true, algorithm=MD5, qop=\"auth\"",
 */
static int hdr_test_proxy_authenticate(pjsip_hdr *h)
{
    pjsip_proxy_authenticate_hdr *hdr = (pjsip_proxy_authenticate_hdr*)h;

    if (h->type != PJSIP_H_PROXY_AUTHENTICATE)
        return -2110;

    if (pj_strcmp2(&hdr->scheme, "Digest"))
        return -2120;

    if (pj_strcmp2(&hdr->challenge.digest.realm, "realm"))
        return -2130;

    if (pj_strcmp2(&hdr->challenge.digest.domain, "sip:domain"))
        return -2140;

    if (pj_strcmp2(&hdr->challenge.digest.nonce, "nonce"))
        return -2150;

    if (pj_strcmp2(&hdr->challenge.digest.opaque, "opaque"))
        return -2160;

    if (hdr->challenge.digest.stale != 1)
        return -2170;

    if (pj_strcmp2(&hdr->challenge.digest.algorithm, "MD5"))
        return -2180;

    if (pj_strcmp2(&hdr->challenge.digest.qop, "auth"))
        return -2190;

    return 0;
}

/*
    NAME_ADDR GENERIC_PARAM,
 */
static int hdr_test_record_route(pjsip_hdr *h)
{
    pjsip_rr_hdr *hdr = (pjsip_rr_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_RECORD_ROUTE)
        return -2210;

    rc = nameaddr_test(&hdr->name_addr);
    if (rc != 0)
        return rc;

    rc = generic_param_test(&hdr->other_param);
    if (rc != 0)
        return rc;

    return 0;

}

/*
    " \r\n"
 */
static int hdr_test_supported(pjsip_hdr *h)
{
    pjsip_supported_hdr *hdr = (pjsip_supported_hdr*)h;

    if (h->type != PJSIP_H_SUPPORTED)
        return -2310;

    if (hdr->count != 0)
        return -2320;

    return 0;
}

/*
    ",outbound"
    Test for handling leading comma (buggy MizuDroid format)
 */
static int hdr_test_supported_with_leading_comma(pjsip_hdr *h)
{
    pjsip_supported_hdr *hdr = (pjsip_supported_hdr*)h;

    if (h->type != PJSIP_H_SUPPORTED)
        return -2330;

    if (hdr->count != 1)
        return -2331;

    if (pj_strcmp2(&hdr->values[0], "outbound") != 0)
        return -2332;

    return 0;
}

/*
    "outbound,"
    Test for handling trailing comma
 */
static int hdr_test_supported_with_trailing_comma(pjsip_hdr *h)
{
    pjsip_supported_hdr *hdr = (pjsip_supported_hdr*)h;

    if (h->type != PJSIP_H_SUPPORTED)
        return -2340;

    if (hdr->count != 1)
        return -2341;

    if (pj_strcmp2(&hdr->values[0], "outbound") != 0)
        return -2342;

    return 0;
}

/*
    ",,,outbound,path"
    Test for handling multiple consecutive commas at beginning
 */
static int hdr_test_supported_with_multiple_commas(pjsip_hdr *h)
{
    pjsip_supported_hdr *hdr = (pjsip_supported_hdr*)h;

    if (h->type != PJSIP_H_SUPPORTED)
        return -2350;

    if (hdr->count != 2)
        return -2351;

    if (pj_strcmp2(&hdr->values[0], "outbound") != 0)
        return -2352;

    if (pj_strcmp2(&hdr->values[1], "path") != 0)
        return -2353;

    return 0;
}

/*
    "outbound,,,path"
    Test for handling multiple consecutive commas in middle
 */
static int hdr_test_supported_with_middle_commas(pjsip_hdr *h)
{
    pjsip_supported_hdr *hdr = (pjsip_supported_hdr*)h;

    if (h->type != PJSIP_H_SUPPORTED)
        return -2360;

    if (hdr->count != 2)
        return -2361;

    if (pj_strcmp2(&hdr->values[0], "outbound") != 0)
        return -2362;

    if (pj_strcmp2(&hdr->values[1], "path") != 0)
        return -2363;

    return 0;
}

/*
    NAME_ADDR GENERIC_PARAM,
 */
static int hdr_test_to(pjsip_hdr *h)
{
    pjsip_to_hdr *hdr = (pjsip_to_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_TO)
        return -2410;

    rc = nameaddr_test(hdr->uri);
    if (rc != 0)
        return rc;

    rc = generic_param_test(&hdr->other_param);
    if (rc != 0)
        return rc;

    return 0;
}

/*
    "SIP/2.0 host" GENERIC_PARAM
 */
static int hdr_test_via(pjsip_hdr *h)
{
    pjsip_via_hdr *hdr = (pjsip_via_hdr*)h;
    int rc;

    if (h->type != PJSIP_H_VIA)
        return -2510;

    if (pj_strcmp2(&hdr->transport, "XYZ"))
        return -2515;

    if (pj_strcmp2(&hdr->sent_by.host, "host"))
        return -2520;

    if (hdr->sent_by.port != 0)
        return -2530;

    rc = generic_param_test(&hdr->other_param);
    if (rc != 0)
        return rc;

    return 0;
}


/*
    "SIP/2.0/UDP [::1]"
 */
static int hdr_test_via_ipv6_1(pjsip_hdr *h)
{
    pjsip_via_hdr *hdr = (pjsip_via_hdr*)h;

    if (h->type != PJSIP_H_VIA)
        return -2610;

    if (pj_strcmp2(&hdr->transport, "UDP"))
        return -2615;

    if (pj_strcmp2(&hdr->sent_by.host, "::1"))
        return -2620;

    if (hdr->sent_by.port != 0)
        return -2630;

    return 0;
}

/* "SIP/2.0/UDP [::1]:5061" */
static int hdr_test_via_ipv6_2(pjsip_hdr *h)
{
    pjsip_via_hdr *hdr = (pjsip_via_hdr*)h;

    if (h->type != PJSIP_H_VIA)
        return -2710;

    if (pj_strcmp2(&hdr->transport, "UDP"))
        return -2715;

    if (pj_strcmp2(&hdr->sent_by.host, "::1"))
        return -2720;

    if (hdr->sent_by.port != 5061)
        return -2730;

    return 0;
}

/* "SIP/2.0/UDP [::1];rport=5061;received=::2" */
static int hdr_test_via_ipv6_3(pjsip_hdr *h)
{
    pjsip_via_hdr *hdr = (pjsip_via_hdr*)h;

    if (h->type != PJSIP_H_VIA)
        return -2810;

    if (pj_strcmp2(&hdr->transport, "UDP"))
        return -2815;

    if (pj_strcmp2(&hdr->sent_by.host, "::1"))
        return -2820;

    if (hdr->sent_by.port != 0)
        return -2830;

    if (pj_strcmp2(&hdr->recvd_param, "::2"))
        return -2840;

    if (hdr->rport_param != 5061)
        return -2850;

    return 0;
}

/* "10(Already Pending Register)" */
static int hdr_test_retry_after1(pjsip_hdr *h)
{
    pjsip_retry_after_hdr *hdr = (pjsip_retry_after_hdr*)h;

    if (h->type != PJSIP_H_RETRY_AFTER)
        return -2910;

    if (hdr->ivalue != 10)
        return -2920;
    
    if (pj_strcmp2(&hdr->comment, "Already Pending Register"))
        return -2930;

    return 0;
}

/* Subject: \xC0\x81 */
static int hdr_test_subject_utf(pjsip_hdr *h)
{
    pjsip_subject_hdr *hdr = (pjsip_subject_hdr*)h;

    if (pj_strcmp2(&h->name, "Subject"))
        return -2950;

    if (pj_strcmp2(&hdr->hvalue, "\xC0\x81"))
        return -2960;

    return 0;
}

static int hdr_test(void)
{
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing header parsing.."));

    for (i=0; i<PJ_ARRAY_SIZE(hdr_test_data); ++i) {
        struct hdr_test_t  *test = &hdr_test_data[i];
        pj_str_t hname;
        pj_ssize_t len;
        int parsed_len;
        pj_pool_t *pool;
        pjsip_hdr *parsed_hdr1=NULL, *parsed_hdr2=NULL;
        char *input, *output;
#if defined(PJSIP_UNESCAPE_IN_PLACE) && PJSIP_UNESCAPE_IN_PLACE!=0
        static char hcontent[1024];
#else
        char *hcontent;
#endif
        int rc;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);

        /* Parse the header */
        hname = pj_str(test->hname);
        len = strlen(test->hcontent);
#if defined(PJSIP_UNESCAPE_IN_PLACE) && PJSIP_UNESCAPE_IN_PLACE!=0
        PJ_ASSERT_RETURN(len < sizeof(hcontent), PJSIP_EMSGTOOLONG);
        pj_ansi_strxcpy(hcontent, test->hcontent, sizeof(hcontent));
#else
        hcontent = test->hcontent;
#endif
        
        parsed_hdr1 = (pjsip_hdr*) pjsip_parse_hdr(pool, &hname, 
                                                   hcontent, len, 
                                                   &parsed_len);
        if (parsed_hdr1 == NULL) {
            if (test->flags & HDR_FLAG_PARSE_FAIL) {
                pj_pool_release(pool);
                continue;
            }
            PJ_LOG(3,(THIS_FILE, "    error parsing header %s: %s", test->hname, test->hcontent));
            return -500;
        }
        if (test->flags & HDR_FLAG_PARSE_FAIL) {
            PJ_LOG(3,(THIS_FILE, "    header %s should not parse: %s",
                      test->hname, test->hcontent));
            pj_pool_release(pool);
            return -501;
        }

        /* Test the parsing result */
        if (test->test && (rc=test->test(parsed_hdr1)) != 0) {
            PJ_LOG(3,(THIS_FILE, "    validation failed for header %s: %s", test->hname, test->hcontent));
            PJ_LOG(3,(THIS_FILE, "    error code is %d", rc));
            return -502;
        }

#if 1
        /* Parse with hshortname, if present */
        if (test->hshort_name) {
            hname = pj_str(test->hshort_name);
            len = strlen(test->hcontent);
#if defined(PJSIP_UNESCAPE_IN_PLACE) && PJSIP_UNESCAPE_IN_PLACE!=0
            PJ_ASSERT_RETURN(len < sizeof(hcontent), PJSIP_EMSGTOOLONG);
            pj_ansi_strxcpy(hcontent, test->hcontent, sizeof(hcontent));
#else
            hcontent = test->hcontent;
#endif

            parsed_hdr2 = (pjsip_hdr*) pjsip_parse_hdr(pool, &hname, hcontent, len, &parsed_len);
            if (parsed_hdr2 == NULL) {
                PJ_LOG(3,(THIS_FILE, "    error parsing header %s: %s", test->hshort_name, test->hcontent));
                return -510;
            }
        }
#endif

        if (test->flags & HDR_FLAG_DONT_PRINT) {
            pj_pool_release(pool);
            continue;
        }

        /* Print the original header */
        input = (char*) pj_pool_alloc(pool, 1024);
        len = pj_ansi_snprintf(input, 1024, "%s: %s", test->hname, test->hcontent);
        if (len < 1 || len >= 1024)
            return -520;

        /* Print the parsed header*/
        output = (char*) pj_pool_alloc(pool, 1024);
        len = pjsip_hdr_print_on(parsed_hdr1, output, 1024);
        if (len < 0 || len >= 1024) {
            PJ_LOG(3,(THIS_FILE, "    header too long: %s: %s", test->hname, test->hcontent));
            return -530;
        }
        output[len] = 0;

        if (strcmp(input, output) != 0) {
            PJ_LOG(3,(THIS_FILE, "    header character by character comparison failed."));
            PJ_LOG(3,(THIS_FILE, "    original header=|%s|", input));
            PJ_LOG(3,(THIS_FILE, "    parsed header  =|%s|", output));
            return -540;
        }

        pj_pool_release(pool);
    }

    return 0;
}


/*****************************************************************************/
/* Test that parsing a complete SIP message with a malformed registered header
 * value does not crash and always produces a valid (non-NULL) hname pointer
 * in every error-report entry.
 *
 * This directly exercises the longjmp/volatile clobbering fix in
 * int_parse_msg() (sip_parser.c): before that fix, longjmp() could restore
 * the CPU registers holding hname.ptr/hname.slen to their setjmp-time
 * values, yielding a garbage pointer that later caused SIGSEGV when the
 * error was logged via pj_ansi_snprintf(..., "%.*s", ..., err->hname.ptr).
 */
static pj_status_t malformed_hdr_test(void)
{
    /* Each test case is a complete SIP message that contains at least one
     * header whose value is malformed enough to cause the registered handler
     * to throw a PJ_THROW exception.
     */
    static const struct {
        const char *desc;
        const char *msg;
        const char *expected_hname; /* expected hname in first error entry */
    } cases[] = {
        {
            /* Max-Forwards handler calls parse_generic_int_hdr() which calls
             * pj_scan_get(DIGIT_SPEC,...).  "notanumber" has no digits, so
             * pj_scan_get() throws immediately.
             */
            "Max-Forwards: notanumber",
            "INVITE sip:bob@biloxi.com SIP/2.0\r\n"
            "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bKnashds8\r\n"
            "Max-Forwards: notanumber\r\n"
            "To: Bob <sip:bob@biloxi.com>\r\n"
            "From: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
            "Call-ID: malformed-mf@atlanta.com\r\n"
            "CSeq: 1 INVITE\r\n"
            "Content-Length: 0\r\n"
            "\r\n",
            "Max-Forwards"
        },
        {
            /* Content-Length handler also calls pj_scan_get(DIGIT_SPEC,...).
             * Same throw path as above but with a different header.
             */
            "Content-Length: notanumber",
            "SIP/2.0 200 OK\r\n"
            "Via: SIP/2.0/UDP pc33.atlanta.com;branch=z9hG4bKnashds8\r\n"
            "To: Bob <sip:bob@biloxi.com>;tag=abc\r\n"
            "From: Alice <sip:alice@atlanta.com>;tag=1928301774\r\n"
            "Call-ID: malformed-cl@atlanta.com\r\n"
            "CSeq: 1 INVITE\r\n"
            "Content-Length: notanumber\r\n"
            "\r\n",
            "Content-Length"
        },
    };

    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing malformed header error reporting.."));

    for (i = 0; i < PJ_ARRAY_SIZE(cases); ++i) {
        pj_pool_t *pool;
        pjsip_parser_err_report err_list;
        pjsip_parser_err_report *err;
        pj_size_t len;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        pj_list_init(&err_list);
        len = pj_ansi_strlen(cases[i].msg);

        /* Must not crash (SIGSEGV was the pre-fix symptom). */
        /* Cast away const: pjsip_parse_msg() requires a mutable buffer
         * (it modifies it during scanning), and the test data is read-only.
         */
        pjsip_parse_msg(pool, (char *)cases[i].msg, len, &err_list);

        /* The malformed header value must have produced at least one
         * error report entry.
         */
        if (pj_list_empty(&err_list)) {
            PJ_LOG(3,(THIS_FILE,
                      "    error: no parse error reported for: %s",
                      cases[i].desc));
            pjsip_endpt_release_pool(endpt, pool);
            return -600;
        }

        /* Every error entry must carry a non-NULL hname.ptr.
         * Passing NULL to %.*s (as done in sip_transport.c) is
         * undefined behavior even when the length field is 0.
         */
        for (err = err_list.next; err != &err_list; err = err->next) {
            if (err->hname.ptr == NULL) {
                PJ_LOG(3,(THIS_FILE,
                          "    error: err_info->hname.ptr is NULL for: %s",
                          cases[i].desc));
                pjsip_endpt_release_pool(endpt, pool);
                return -610;
            }
        }

        /* The first error entry must identify the offending header. */
        err = err_list.next;
        if (pj_strcmp2(&err->hname, cases[i].expected_hname) != 0) {
            PJ_LOG(3,(THIS_FILE,
                      "    error: wrong hname '%.*s', expected '%s' for: %s",
                      (int)err->hname.slen, err->hname.ptr,
                      cases[i].expected_hname, cases[i].desc));
            pjsip_endpt_release_pool(endpt, pool);
            return -620;
        }

        pjsip_endpt_release_pool(endpt, pool);
    }

    return PJ_SUCCESS;
}


/*
 * Regression test for PJSIP #4991: a Route header with the proprietary
 * 'hide' param but without 'lr' -- which by design should never happen,
 * but can be triggered by external/malformed input (e.g. a received
 * "Route: <sip:host;hide>") -- used to crash the process via pj_assert()
 * in pjsip_routing_hdr_print().
 *
 * This verifies both that printing no longer crashes, and that
 * pjsip_process_route_set() treats 'hide' as implying 'lr' (i.e. as a
 * loose route: Request-URI left alone, Route header kept), instead of
 * mistakenly treating the hidden route as a strict route.
 */
static int route_hide_lr_test(void)
{
    static const struct {
        const char *desc;
        const char *route_uri;
    } cases[] = {
        { "'hide' without 'lr' (malformed/external input)",
          "<sip:proxy.example.com;hide>" },
        { "'hide' with 'lr' (well-formed)",
          "<sip:proxy.example.com;hide;lr>" },
    };
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing Route with 'hide' param.."));

    for (i = 0; i < PJ_ARRAY_SIZE(cases); ++i) {
        pjsip_tx_data *tdata;
        pjsip_hdr *hdr;
        char hdr_line[64];
        pj_str_t hname = { "Route", 5 };
        pj_str_t target, from, to, contact, result;
        pjsip_host_info dest_info;
        char printed[512];
        char uri_buf[128];
        int parsed_len = 0, len;
        pj_status_t status;

        PJ_LOG(3,(THIS_FILE, "    case: %s", cases[i].desc));

        pj_ansi_snprintf(hdr_line, sizeof(hdr_line), "%s\r\n",
                         cases[i].route_uri);

        target = pj_str("sip:user@example.com");
        from = pj_str("sip:alice@example.com");
        to = pj_str("sip:bob@example.com");
        contact = pj_str("sip:alice@1.2.3.4");

        status = pjsip_endpt_create_request(endpt, &pjsip_invite_method,
                                            &target, &from, &to, &contact,
                                            NULL, -1, NULL, &tdata);
        if (status != PJ_SUCCESS) {
            PJ_LOG(3,(THIS_FILE, "      error: failed to create request"));
            return -800;
        }

        hdr = (pjsip_hdr*) pjsip_parse_hdr(tdata->pool, &hname, hdr_line,
                                           pj_ansi_strlen(hdr_line),
                                           &parsed_len);
        if (!hdr) {
            PJ_LOG(3,(THIS_FILE, "      error: failed to parse Route "
                                  "header"));
            pjsip_tx_data_dec_ref(tdata);
            return -810;
        }
        pjsip_msg_add_hdr(tdata->msg, hdr);

        /* Process the route set first, exactly as happens in real usage
         * (routing decisions are made before the message is ever printed
         * for transmission). This must not silently rely on any
         * print-time side effect.
         */
        status = pjsip_process_route_set(tdata, &dest_info);
        if (status != PJ_SUCCESS) {
            PJ_LOG(3,(THIS_FILE,
                      "      error: pjsip_process_route_set() failed"));
            pjsip_tx_data_dec_ref(tdata);
            return -820;
        }

        /* Route header must be kept -- 'hide' implies 'lr', so this is
         * never treated as a strict route.
         */
        if (pjsip_msg_find_hdr(tdata->msg, PJSIP_H_ROUTE, NULL) == NULL) {
            PJ_LOG(3,(THIS_FILE, "      error: Route header was erased "
                                  "even though 'hide' implies 'lr'"));
            pjsip_tx_data_dec_ref(tdata);
            return -830;
        }

        /* Request-URI must be left untouched -- a strict route would
         * have rewritten it to the (deliberately hidden) route URI.
         * Compare with the exact printed length, not just a prefix, so
         * a truncated/garbled URI can't slip through.
         */
        len = pjsip_uri_print(PJSIP_URI_IN_REQ_URI,
                              tdata->msg->line.req.uri,
                              uri_buf, sizeof(uri_buf));
        result.ptr = uri_buf;
        result.slen = (len < 0? 0: len);
        if (len < 0 || pj_strcmp2(&result, "sip:user@example.com") != 0) {
            PJ_LOG(3,(THIS_FILE, "      error: Request-URI was rewritten "
                                  "to the hidden route URI"));
            pjsip_tx_data_dec_ref(tdata);
            return -840;
        }

        /* Printing (as would happen at transmission time) must not
         * crash -- this was the original bug report -- and a 'hide'
         * route must always be fully suppressed, i.e. print 0 bytes.
         */
        len = pjsip_hdr_print_on(hdr, printed, sizeof(printed)-1);
        if (len != 0) {
            PJ_LOG(3,(THIS_FILE, "      error: 'hide' route was not "
                                  "fully suppressed from print (len=%d)",
                                  len));
            pjsip_tx_data_dec_ref(tdata);
            return -850;
        }

        pjsip_tx_data_dec_ref(tdata);
    }

    return PJ_SUCCESS;
}


/*
 * Printing a header into a buffer that is too small must fail without
 * writing past the end of the buffer.
 */
static int hdr_print_bound_test(void)
{
    enum { BUF_LEN = 256, GUARD = 32 };
    pj_pool_t *pool;
    pjsip_event_hdr *event;
    pjsip_sub_state_hdr *sub_state;
    pjsip_replaces_hdr *replaces;
    pjsip_contact_hdr *contact, *neg_contact;
    pjsip_sip_uri *uri;
    pjsip_hdr *hdrs[5];
    char buf[BUF_LEN + GUARD];
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing header print bounds.."));

    pool = pjsip_endpt_create_pool(endpt, NULL, 512, 512);

    event = pjsip_event_hdr_create(pool);
    event->event_type = pj_str("presence");
    event->id_param = pj_str("1234");

    sub_state = pjsip_sub_state_hdr_create(pool);
    sub_state->sub_state = pj_str("active");
    sub_state->expires_param = 3600;
    sub_state->retry_after = 120;

    replaces = pjsip_replaces_hdr_create(pool);
    replaces->call_id = pj_str("1234@example.com");
    replaces->to_tag = pj_str("totag");
    replaces->from_tag = pj_str("fromtag");

    uri = pjsip_sip_uri_create(pool, PJ_FALSE);
    uri->host = pj_str("example.com");

    contact = pjsip_contact_hdr_create(pool);
    contact->uri = (pjsip_uri*)uri;
    contact->q1000 = PJ_MAXINT32;

    /* An invalid q value must not be printed */
    neg_contact = pjsip_contact_hdr_create(pool);
    neg_contact->uri = (pjsip_uri*)uri;
    neg_contact->q1000 = -1001;

    hdrs[0] = (pjsip_hdr*)event;
    hdrs[1] = (pjsip_hdr*)sub_state;
    hdrs[2] = (pjsip_hdr*)replaces;
    hdrs[3] = (pjsip_hdr*)contact;
    hdrs[4] = (pjsip_hdr*)neg_contact;

    for (i = 0; i < PJ_ARRAY_SIZE(hdrs); ++i) {
        int full_len, size, len, j;

        full_len = pjsip_hdr_print_on(hdrs[i], buf, BUF_LEN);
        if (full_len <= 0) {
            pj_pool_release(pool);
            return -900;
        }

        for (size = 0; size < full_len; ++size) {
            pj_memset(buf, 0x5A, sizeof(buf));
            len = pjsip_hdr_print_on(hdrs[i], buf, size);
            for (j = size; j < (int)sizeof(buf); ++j) {
                if (buf[j] != 0x5A) {
                    PJ_LOG(3,(THIS_FILE, "    error: %.*s header printed "
                              "past %d byte buffer",
                              (int)hdrs[i]->name.slen, hdrs[i]->name.ptr,
                              size));
                    pj_pool_release(pool);
                    return -910;
                }
            }
            if (len >= 0) {
                pj_pool_release(pool);
                return -920;
            }
        }
    }

    pj_pool_release(pool);
    return PJ_SUCCESS;
}


/*
 * Printing a message into a buffer that is too small must fail without
 * writing past the end of the buffer, including the NUL terminator.
 */
static int msg_print_bound_test(void)
{
    enum { LONG_LEN = 300, TEXT_LEN = 1024, GUARD = LONG_LEN + 64 };
    pj_pool_t *pool;
    pj_str_t str_text = { "text", 4 }, str_plain = { "plain", 5 };
    pj_str_t str_hello = { "hello", 5 }, boundary = { "abcd", 4 };
    pjsip_msg *msgs[6];
    pjsip_msg_body *body;
    pjsip_multipart_part *part;
    pjsip_param *param;
    char *pad, *text, *mp_text, *buf;
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing message print bounds.."));

    pool = pjsip_endpt_create_pool(endpt, NULL, 4000, 4000);
    pad = (char*)pj_pool_alloc(pool, LONG_LEN + 1);
    pj_memset(pad, 'x', LONG_LEN);
    pad[LONG_LEN] = '\0';
    buf = (char*)pj_pool_alloc(pool, TEXT_LEN + GUARD);

    /* Long method */
    text = (char*)pj_pool_alloc(pool, TEXT_LEN);
    pj_ansi_snprintf(text, TEXT_LEN,
                     "%s sip:b@example.com SIP/2.0\r\n"
                     "Via: SIP/2.0/UDP 192.168.0.1;branch=z9hG4bK1\r\n"
                     "Call-ID: 1234@example.com\r\n"
                     "CSeq: 1 FOO\r\n"
                     "Content-Length: 0\r\n\r\n", pad);
    msgs[0] = pjsip_parse_msg(pool, text, pj_ansi_strlen(text), NULL);

    /* Long reason phrase */
    text = (char*)pj_pool_alloc(pool, TEXT_LEN);
    pj_ansi_snprintf(text, TEXT_LEN,
                     "SIP/2.0 486 %s\r\n"
                     "Via: SIP/2.0/UDP 192.168.0.1;branch=z9hG4bK1\r\n"
                     "Call-ID: 1234@example.com\r\n"
                     "CSeq: 1 INVITE\r\n"
                     "Content-Length: 0\r\n\r\n", pad);
    msgs[1] = pjsip_parse_msg(pool, text, pj_ansi_strlen(text), NULL);

    /* Body with long Content-Type parameters */
    text = (char*)pj_pool_alloc(pool, TEXT_LEN);
    pj_ansi_snprintf(text, TEXT_LEN,
                     "MESSAGE sip:b@example.com SIP/2.0\r\n"
                     "Via: SIP/2.0/UDP 192.168.0.1;branch=z9hG4bK1\r\n"
                     "Call-ID: 1234@example.com\r\n"
                     "CSeq: 1 MESSAGE\r\n"
                     "Content-Type: text/plain;x=%s\r\n"
                     "Content-Length: 5\r\n\r\n"
                     "hello", pad);
    msgs[2] = pjsip_parse_msg(pool, text, pj_ansi_strlen(text), NULL);

    /* Long reason phrase, no header, body without Content-Type */
    msgs[3] = pjsip_msg_create(pool, PJSIP_RESPONSE_MSG);
    msgs[3]->line.status.code = 486;
    msgs[3]->line.status.reason = pj_str(pad);
    body = PJ_POOL_ZALLOC_T(pool, pjsip_msg_body);
    body->data = (void*)"x";
    body->len = 1;
    body->print_body = &pjsip_print_text_body;
    msgs[3]->body = body;

    /* Multipart body, the parser keeps the part's headers */
    mp_text = (char*)pj_pool_alloc(pool, TEXT_LEN);
    pj_ansi_snprintf(mp_text, TEXT_LEN,
                     "--abcd\r\n"
                     "X-Foo: bar\r\n"
                     "Content-Type: text/plain;x=%.100s\r\n"
                     "\r\n"
                     "hello\r\n"
                     "--abcd--\r\n", pad);
    text = (char*)pj_pool_alloc(pool, TEXT_LEN);
    pj_ansi_snprintf(text, TEXT_LEN,
                     "MESSAGE sip:b@example.com SIP/2.0\r\n"
                     "Via: SIP/2.0/UDP 192.168.0.1;branch=z9hG4bK1\r\n"
                     "Call-ID: 1234@example.com\r\n"
                     "CSeq: 1 MESSAGE\r\n"
                     "Content-Type: multipart/mixed;boundary=abcd\r\n"
                     "Content-Length: %d\r\n\r\n"
                     "%s", (int)pj_ansi_strlen(mp_text), mp_text);
    msgs[4] = pjsip_parse_msg(pool, text, pj_ansi_strlen(text), NULL);

    /* Multipart part without headers, its Content-Type is generated */
    msgs[5] = pjsip_msg_create(pool, PJSIP_RESPONSE_MSG);
    msgs[5]->line.status.code = 200;
    msgs[5]->line.status.reason = pj_str("OK");
    msgs[5]->body = pjsip_multipart_create(pool, NULL, &boundary);
    part = pjsip_multipart_create_part(pool);
    part->body = pjsip_msg_body_create(pool, &str_text, &str_plain,
                                       &str_hello);
    param = PJ_POOL_ALLOC_T(pool, pjsip_param);
    param->name = pj_str("x");
    param->value = pj_str(pad);
    pj_list_push_back(&part->body->content_type.param, param);
    if (pjsip_multipart_add_part(pool, msgs[5]->body, part) != PJ_SUCCESS)
        msgs[5] = NULL;

    for (i = 0; i < PJ_ARRAY_SIZE(msgs); ++i) {
        pj_ssize_t full_len, len = -1;
        pj_size_t size, j;

        if (!msgs[i]) {
            pj_pool_release(pool);
            return -930;
        }

        full_len = pjsip_msg_print(msgs[i], buf, TEXT_LEN);
        if (full_len <= 0) {
            pj_pool_release(pool);
            return -940;
        }

        /* The text and the NUL need exactly full_len + 1 bytes */
        for (size = 256; size <= (pj_size_t)full_len + 1; ++size) {
            pj_memset(buf, 0x5A, size + GUARD);
            len = pjsip_msg_print(msgs[i], buf, size);
            for (j = size; j < size + GUARD; ++j) {
                if (buf[j] != 0x5A) {
                    PJ_LOG(3,(THIS_FILE, "    error: message %u printed "
                              "past %d byte buffer", i, (int)size));
                    pj_pool_release(pool);
                    return -950;
                }
            }
            if (size <= (pj_size_t)full_len && len >= 0) {
                PJ_LOG(3,(THIS_FILE, "    error: message %u printed into "
                          "%d byte buffer", i, (int)size));
                pj_pool_release(pool);
                return -960;
            }
        }

        if (len != full_len) {
            PJ_LOG(3,(THIS_FILE, "    error: message %u does not fit in "
                      "%d bytes", i, (int)full_len + 1));
            pj_pool_release(pool);
            return -970;
        }
    }

    pj_pool_release(pool);
    return PJ_SUCCESS;
}


/*****************************************************************************/

/* A generic array header continued on a later line is merged into the one
 * already parsed. Past PJSIP_GENERIC_ARRAY_MAX_COUNT values the extras are
 * dropped, except for Require, which fails the message.
 */
static int split_hdr_overflow_test(void)
{
    static const struct {
        const char *hname;
        pjsip_hdr_e type;
        pj_bool_t fails;
    } cases[] = {
        { "Supported", PJSIP_H_SUPPORTED, PJ_FALSE },
        { "Require",   PJSIP_H_REQUIRE,   PJ_TRUE },
    };
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing array header split over two lines.."));

    for (i = 0; i < PJ_ARRAY_SIZE(cases); ++i) {
        enum { BUF_SIZE = 256 + 8 * PJSIP_GENERIC_ARRAY_MAX_COUNT };
        pj_pool_t *pool;
        pjsip_rx_data *rdata;
        pjsip_msg *msg;
        pjsip_generic_array_hdr *hdr;
        char *buf;
        int len;
        unsigned j;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        buf = (char*) pj_pool_alloc(pool, BUF_SIZE);
        len = pj_ansi_snprintf(buf, BUF_SIZE,
                               "OPTIONS sip:bob@example.com SIP/2.0\r\n"
                               "Via: SIP/2.0/UDP 10.0.0.1;branch=z9hG4bK1\r\n"
                               "From: <sip:alice@example.com>;tag=1\r\n"
                               "To: <sip:bob@example.com>\r\n"
                               "Call-ID: split@10.0.0.1\r\n"
                               "CSeq: 1 OPTIONS\r\n"
                               "%s: v0", cases[i].hname);
        for (j = 1; j < PJSIP_GENERIC_ARRAY_MAX_COUNT && len < BUF_SIZE; ++j)
            len += pj_ansi_snprintf(buf + len, BUF_SIZE - len, ", v%u", j);
        if (len < BUF_SIZE) {
            len += pj_ansi_snprintf(buf + len, BUF_SIZE - len,
                                    "\r\n%s: extra\r\n"
                                    "Content-Length: 0\r\n\r\n",
                                    cases[i].hname);
        }
        if (len >= BUF_SIZE) {
            pjsip_endpt_release_pool(endpt, pool);
            return -2970;
        }

        rdata = PJ_POOL_ZALLOC_T(pool, pjsip_rx_data);
        rdata->tp_info.pool = pool;
        pj_list_init(&rdata->msg_info.parse_err);
        msg = pjsip_parse_rdata(buf, len, rdata);

        if (cases[i].fails) {
            if (pj_list_empty(&rdata->msg_info.parse_err)) {
                PJ_LOG(3,(THIS_FILE, "    error: %s with %d values over "
                          "two lines was accepted", cases[i].hname,
                          PJSIP_GENERIC_ARRAY_MAX_COUNT + 1));
                pjsip_endpt_release_pool(endpt, pool);
                return -2980;
            }
        } else {
            hdr = msg ? (pjsip_generic_array_hdr*)
                        pjsip_msg_find_hdr(msg, cases[i].type, NULL) : NULL;
            if (!pj_list_empty(&rdata->msg_info.parse_err) || hdr == NULL ||
                hdr->count != PJSIP_GENERIC_ARRAY_MAX_COUNT)
            {
                PJ_LOG(3,(THIS_FILE, "    error: %s with %d values over "
                          "two lines: %s, count %u", cases[i].hname,
                          PJSIP_GENERIC_ARRAY_MAX_COUNT + 1,
                          pj_list_empty(&rdata->msg_info.parse_err) ?
                              "parsed" : "parse error",
                          hdr ? hdr->count : 0));
                pjsip_endpt_release_pool(endpt, pool);
                return -2990;
            }
        }
        pjsip_endpt_release_pool(endpt, pool);
    }

    return 0;
}


/*
 * pjsip_find_msg() must only accept a Content-Length that all elements would
 * understand in the same way.
 */
static int find_msg_test(void)
{
    struct test
    {
        const char     *hdrs;
        pj_status_t     status;
        unsigned        body_len;
    } tests[] =
    {
        { "Content-Length: 4\r\n",                       PJ_SUCCESS, 4 },
        { "l : 4\r\n",                                   PJ_SUCCESS, 4 },
        { "Content-Length: 4\r\nSubject: x\r\n",         PJ_SUCCESS, 4 },
        { "Content-Length: 4\r\nl: 04\r\n",              PJ_SUCCESS, 4 },
        { "Content-Length-X: y\r\nl: 4\r\n",             PJ_SUCCESS, 4 },
        { "Content-Length: 9\r\n",                       PJSIP_EPARTIALMSG, 9 },
        { "Subject: x\r\n",                              PJSIP_EMISSINGHDR, 0 },
        { "Content-Length-X: 4\r\n",                     PJSIP_EMISSINGHDR, 0 },
        { "Content-Length:\r\n",                         PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: five\r\n",                    PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: -4\r\n",                      PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: 4 4\r\n",                     PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: 99999999999\r\n",             PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: 4\r\nContent-Length: 0\r\n",  PJSIP_EINVALIDHDR, 0 },
        { "l: 0\r\nSubject: x\r\nContent-Length: 4\r\n", PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: five\r\nl: 4\r\n",            PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: 4\r\nl: five\r\n",            PJSIP_EINVALIDHDR, 0 },
        { "Content\rLength: 9\r\nl: 4\r\n",              PJ_SUCCESS, 4 },
        /* Line folding */
        { "l\r\n : 4\r\n",                               PJ_SUCCESS, 4 },
        { "Content-Length: 0\r\nl\r\n : 4\r\n",          PJSIP_EINVALIDHDR, 0 },
        { "Content-Length: 0\r\nl\n : 4\r\n",            PJSIP_EINVALIDHDR, 0 },
        /* Empty line without CR */
        { "Content-Length: 4\n",                         PJ_SUCCESS, 4 },
        { "Content-Length: 4\r\n\nbody\r\n",             PJSIP_EINVALIDHDR, 0 },
        { "Subject: x\r\n\nContent-Length: 4\r\n",       PJSIP_EINVALIDHDR, 0 }
    };
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing Content-Length in pjsip_find_msg().."));

    for (i = 0; i < PJ_ARRAY_SIZE(tests); ++i) {
        char buf[256];
        pj_size_t msg_size = 0;
        int hdr_len, len;
        pj_status_t status;

        hdr_len = pj_ansi_snprintf(buf, sizeof(buf),
                                   "OPTIONS sip:a@b SIP/2.0\r\n%s\r\n",
                                   tests[i].hdrs);
        len = hdr_len + pj_ansi_snprintf(buf + hdr_len, sizeof(buf) - hdr_len,
                                         "body");
        status = pjsip_find_msg(buf, len, PJ_FALSE, &msg_size);
        if (status != tests[i].status ||
            (tests[i].body_len && msg_size != hdr_len + tests[i].body_len))
        {
            PJ_LOG(3,(THIS_FILE, "   error: test %d: got status %d, size %d",
                      i, status, (int)msg_size));
            return -1300 - (int)i;
        }
    }

    return 0;
}


/*
 * Quoted strings and display names with line folding, which is the same as a
 * space, and quoted strings with a bare CR, which is replaced with a space.
 * No line break may be printed back.
 */
static int folded_string_test(void)
{
    static const struct {
        const char *hdr;            /* Header to parse              */
        const char *printed;        /* NULL if it must be rejected  */
    } tests[] =
    {
        /* Line folding */
        { "Contact: \"a\r\n b\" <sip:u@example.com>",
          "Contact: \"a b\" <sip:u@example.com>" },
        { "Contact: \"a\n\t  b\r\n c\" <sip:u@example.com>",
          "Contact: \"a b c\" <sip:u@example.com>" },
        { "Contact: \"a\\\"\r\n b\\\\\" <sip:u@example.com>",
          "Contact: \"a\\\" b\\\\\" <sip:u@example.com>" },
        { "Contact: \"\r\n \" <sip:u@example.com>",
          "Contact: \" \" <sip:u@example.com>" },
        { "Contact: <sip:u@example.com>;x=\"a\r\n b\"",
          "Contact: <sip:u@example.com>;x=\"a b\"" },
        { "WWW-Authenticate: Digest realm=\"a\r\n b\",nonce=\"n\"",
          "WWW-Authenticate: Digest realm=\"a b\",nonce=\"n\"" },
        { "Retry-After: 5 (a\r\n b)",
          "Retry-After: 5(a b)" },
        { "Contact: Foo\r\n <sip:u@example.com>",
          "Contact: \"Foo\" <sip:u@example.com>" },
        { "Contact: Foo\r\n Bar\n\t Baz <sip:u@example.com>",
          "Contact: \"Foo Bar Baz\" <sip:u@example.com>" },
        { "X-Custom: a\r\n b",
          "X-Custom: a b" },
        { "X-Custom: a\r\n b\r\n c",
          "X-Custom: a b c" },
        { "X-Custom: a\r\n b\n\t c\r\n d\r\n e",
          "X-Custom: a b c d e" },
        /* Bare CR */
        { "Contact: \"a\rX-Foo: 1\" <sip:u@example.com>",
          "Contact: \"a X-Foo: 1\" <sip:u@example.com>" },
        { "Contact: \"a\\\rX-Foo: 1\" <sip:u@example.com>",
          "Contact: \"a\\ X-Foo: 1\" <sip:u@example.com>" },
        { "Via: SIP/2.0/UDP example.com;maddr=\"1\rX-Foo: 1\";branch=z",
          "Via: SIP/2.0/UDP example.com;maddr=[\"1 X-Foo: 1\"];branch=z" },
        { "WWW-Authenticate: Digest realm=\"a\",nonce=\"n\rX-Foo: 1\"",
          "WWW-Authenticate: Digest realm=\"a\",nonce=\"n X-Foo: 1\"" },
        { "Retry-After: 5 (a\rX-Foo: 1)",
          "Retry-After: 5(a X-Foo: 1)" },
        /* A new header line, or not terminated */
        { "Contact: \"a\nX-Foo: 1\" <sip:u@example.com>", NULL },
        { "Contact: \"a\r\nX-Foo: 1\" <sip:u@example.com>", NULL },
        { "Contact: \"a\r\n b <sip:u@example.com>", NULL },
        { "Contact: \"a\\\" <sip:u@example.com>", NULL },
        { "Contact: Foo\r\nBar <sip:u@example.com>", NULL },
        { "Contact: Foo\rBar <sip:u@example.com>", NULL },
        { "Contact: Foo\r Bar <sip:u@example.com>", NULL },
        { "Contact: Foo\r\n sip:u@example.com", NULL },
    };
    unsigned i;

    PJ_LOG(3,(THIS_FILE, "  testing line breaks in strings.."));

    for (i=0; i<PJ_ARRAY_SIZE(tests); ++i) {
        const pj_str_t STR_SUBJECT = { "Subject", 7 };
        pj_pool_t *pool;
        pjsip_parser_err_report err_list;
        pjsip_msg *msg;
        pjsip_generic_string_hdr *subject;
        char *buf, *printed;
        int len, rc = 0;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        if (!pool)
            return -3000;

        buf = (char*) pj_pool_alloc(pool, 1024);
        printed = (char*) pj_pool_alloc(pool, 1024);
        len = pj_ansi_snprintf(buf, 1024,
                               "SIP/2.0 200 OK\r\n%s\r\nSubject: last\r\n\r\n",
                               tests[i].hdr);

        pj_list_init(&err_list);
        msg = pjsip_parse_msg(pool, buf, len, &err_list);
        if (!msg) {
            rc = -3010;
        } else if (!tests[i].printed) {
            if (pj_list_empty(&err_list))
                rc = -3020;
        } else if (!pj_list_empty(&err_list)) {
            rc = -3030;
        } else {
            len = pjsip_hdr_print_on(msg->hdr.next, printed, 1023);
            printed[len > 0 ? len : 0] = '\0';
            if (pj_ansi_strcmp(printed, tests[i].printed) != 0) {
                PJ_LOG(3,(THIS_FILE, "    printed: %s", printed));
                rc = -3040;
            }
        }

        /* The next header must not be affected */
        if (rc == 0) {
            subject = (pjsip_generic_string_hdr*)
                      pjsip_msg_find_hdr_by_name(msg, &STR_SUBJECT, NULL);
            if (!subject || pj_strcmp2(&subject->hvalue, "last") != 0)
                rc = -3050;
        }

        pjsip_endpt_release_pool(endpt, pool);
        if (rc != 0) {
            PJ_LOG(3,(THIS_FILE, "    error %d in folded string test %u",
                      rc, i));
            return rc;
        }
    }

    return 0;
}


/*
 * A header field ends at a line break only, not at an ampersand or a bare CR,
 * and so do the start line and the header part of the message.
 */
static int hdr_end_test(void)
{
#define HIDDEN  "From: <sip:hidden@example.com>;tag=1"
    static const struct {
        const char *hdrs;
        pj_bool_t   valid;
    } tests[] =
    {
        /* Valid */
        { "X-Foo: 1\r\nX-Bar: 2\r\n", PJ_TRUE },
        { "X-Foo: 1\nX-Bar: 2\n", PJ_TRUE },
        { "Subject: R&D: plan\r\n", PJ_TRUE },
        { "Subject: a&" HIDDEN "\r\n", PJ_TRUE },
        { "Contact: \"a & b\" <sip:a@b;x=1&2?A=b&C=d>;q=1\r\n", PJ_TRUE },
        { "Via: SIP/2.0/UDP 192.0.2.1 (a\r\n b)\r\n", PJ_TRUE },
        { "Via: SIP/2.0/UDP 192.0.2.1 ()\r\n", PJ_TRUE },
        /* Ampersand */
        { "Min-Expires: 1&" HIDDEN "\r\n", PJ_FALSE },
        { "Min-Expires: 1 & " HIDDEN "\r\n", PJ_FALSE },
        { "Min-Expires: 1&\r\n " HIDDEN "\r\n", PJ_FALSE },
        { "Min-Expires: 1\r\n &" HIDDEN "\r\n", PJ_FALSE },
        { "Expires: 1&" HIDDEN "\r\n", PJ_FALSE },
        { "Max-Forwards: 70&" HIDDEN "\r\n", PJ_FALSE },
        { "Contact: <sip:a@b>&" HIDDEN "\r\n", PJ_FALSE },
        { "Route: <sip:a@b;lr>&" HIDDEN "\r\n", PJ_FALSE },
        { "Record-Route: <sip:a@b;lr>&" HIDDEN "\r\n", PJ_FALSE },
        { "Via: SIP/2.0/UDP 192.0.2.1&" HIDDEN "\r\n", PJ_FALSE },
        { "Content-Type: a/b&" HIDDEN "\r\n", PJ_FALSE },
        { "Supported: a\r\n &" HIDDEN "\r\n", PJ_FALSE },
        /* Bare CR */
        { "Min-Expires: 1\r" HIDDEN "\r\n", PJ_FALSE },
        { "Contact: <sip:a@b>\r" HIDDEN "\r\n", PJ_FALSE },
        { "Supported: a\r" HIDDEN "\r\n", PJ_FALSE },
        { "Call-ID: a\r" HIDDEN "\r\n", PJ_FALSE },
        { "Subject: a\r" HIDDEN "\r\n", PJ_FALSE },
        { "X-Foo: a\r" HIDDEN "\r\n", PJ_FALSE },
        { "X-Foo: a\r\r\n", PJ_FALSE },
        { "X-Foo: a\r\n\rX-Bar: 1\r\n", PJ_FALSE },
        /* Line break inside a header field */
        { "Via: SIP/2.0/UDP 192.0.2.1 (a\r\nX-Foo: )\r\n", PJ_FALSE },
        { "Via: SIP/2.0/UDP 192.0.2.1 (a\nX-Foo: )\r\n", PJ_FALSE },
        { "Content-Type: a\r\n", PJ_FALSE },
    };
    static const char *start_lines[] = {
        "OPTIONS sip:a@b SIP/2.0\r" HIDDEN "\r\nTo: <sip:a@b>\r\n\r\n",
        "SIP/2.0 200 OK\r" HIDDEN "\r\nTo: <sip:a@b>\r\n\r\n",
        /* Empty line after a media type without subtype */
        "OPTIONS sip:a@b SIP/2.0\r\nContent-Type: a\n\r\n b\r\n" HIDDEN
        "\r\n\r\n",
        "OPTIONS sip:a@b SIP/2.0\r\nContent-Type: a\n\n b\r\n" HIDDEN
        "\r\n\r\n"
    };
    static const char *part_hdrs[] = {
        "Min-Expires: 1&X-Hidden: 1\r\nX-Last: 1\r\n",
        "X-Foo: 1\rX-Hidden: 1\r\nX-Last: 1\r\n"
    };
    const pj_str_t STR_HIDDEN = { "X-Hidden", 8 };
    const pj_str_t STR_LAST = { "X-Last", 6 };
    unsigned i;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE, "  testing the end of header fields.."));

    for (i = 0; i < PJ_ARRAY_SIZE(tests) && rc == 0; ++i) {
        pj_pool_t *pool;
        pjsip_parser_err_report err_list;
        pjsip_msg *msg;
        pjsip_hdr *hdr;
        char *buf;
        int len;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        if (!pool)
            return -3100;

        buf = (char*) pj_pool_alloc(pool, 1024);
        len = pj_ansi_snprintf(buf, 1024,
                               "OPTIONS sip:a@b SIP/2.0\r\n%s"
                               "To: <sip:a@b>\r\n\r\n", tests[i].hdrs);

        pj_list_init(&err_list);
        msg = pjsip_parse_msg(pool, buf, len, &err_list);
        if (!msg)
            rc = -3110;
        else if (pj_list_empty(&err_list) != tests[i].valid)
            rc = -3120;
        else if (pjsip_msg_find_hdr(msg, PJSIP_H_FROM, NULL))
            rc = -3130;
        else {
            hdr = (pjsip_hdr*) pjsip_msg_find_hdr(msg, PJSIP_H_TO, NULL);
            if (!hdr)
                rc = -3140;
        }
        pjsip_endpt_release_pool(endpt, pool);
        if (rc != 0)
            PJ_LOG(3,(THIS_FILE, "    error %d in test %u", rc, i));
    }

    for (i = 0; i < PJ_ARRAY_SIZE(start_lines) && rc == 0; ++i) {
        pj_pool_t *pool;
        pjsip_parser_err_report err_list;
        pj_str_t buf;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        if (!pool)
            return -3150;

        pj_strdup2_with_null(pool, &buf, start_lines[i]);
        pj_list_init(&err_list);
        pjsip_parse_msg(pool, buf.ptr, buf.slen, &err_list);
        if (pj_list_empty(&err_list)) {
            rc = -3160;
            PJ_LOG(3,(THIS_FILE, "    error %d in start line %u", rc, i));
        }
        pjsip_endpt_release_pool(endpt, pool);
    }

    for (i = 0; i < PJ_ARRAY_SIZE(part_hdrs) && rc == 0; ++i) {
        pj_pool_t *pool;
        pjsip_msg *msg;
        pj_str_t buf;

        pool = pjsip_endpt_create_pool(endpt, NULL, POOL_SIZE, POOL_SIZE);
        if (!pool)
            return -3170;

        msg = pjsip_msg_create(pool, PJSIP_REQUEST_MSG);
        pj_strdup2_with_null(pool, &buf, part_hdrs[i]);
        pjsip_parse_headers(pool, buf.ptr, buf.slen, &msg->hdr, 0);
        if (pjsip_msg_find_hdr_by_name(msg, &STR_HIDDEN, NULL) ||
            !pjsip_msg_find_hdr_by_name(msg, &STR_LAST, NULL))
        {
            rc = -3180;
            PJ_LOG(3,(THIS_FILE, "    error %d in part headers %u", rc, i));
        }
        pjsip_endpt_release_pool(endpt, pool);
    }

#undef HIDDEN
    return rc;
}


int msg_test(void)
{
#if INCLUDE_BENCHMARKS
    enum { COUNT = 1, DETECT=0, PARSE=1, PRINT=2 };
    struct {
        unsigned detect;
        unsigned parse;
        unsigned print;
    } run[COUNT];
    unsigned i, max, avg_len;
    char desc[250];
#endif
    pj_status_t status;

    status = hdr_test();
    if (status != 0)
        return status;

    status = simple_test();
    if (status != PJ_SUCCESS)
        return status;

    status = malformed_hdr_test();
    if (status != PJ_SUCCESS)
        return status;

    status = folded_string_test();
    if (status != PJ_SUCCESS)
        return status;

    status = hdr_end_test();
    if (status != PJ_SUCCESS)
        return status;

    status = find_msg_test();
    if (status != PJ_SUCCESS)
        return status;

    status = split_hdr_overflow_test();
    if (status != PJ_SUCCESS)
        return status;

    status = route_hide_lr_test();
    if (status != PJ_SUCCESS)
        return status;

    status = hdr_print_bound_test();
    if (status != PJ_SUCCESS)
        return status;

    status = msg_print_bound_test();
    if (status != PJ_SUCCESS)
        return status;

#if INCLUDE_BENCHMARKS
    for (i=0; i<COUNT; ++i) {
        PJ_LOG(3,(THIS_FILE, "  benchmarking (%d of %d)..", i+1, COUNT));
        status = msg_benchmark(&run[i].detect, &run[i].parse, &run[i].print);
        if (status != PJ_SUCCESS)
            return status;
    }

    /* Calculate average message length */
    for (i=0, avg_len=0; i<PJ_ARRAY_SIZE(test_array); ++i) {
        avg_len += (unsigned)test_array[i].len;
    }
    avg_len /= PJ_ARRAY_SIZE(test_array);


    /* Print maximum detect/sec */
    for (i=0, max=0; i<COUNT; ++i)
        if (run[i].detect > max) max = run[i].detect;

    PJ_LOG(3,("", "  Maximum message detection/sec=%u", max));

    pj_ansi_snprintf(desc, sizeof(desc),
                          "Number of SIP messages "
                          "can be pre-parse by <tt>pjsip_find_msg()</tt> "
                          "per second (tested with %d message sets with "
                          "average message length of "
                          "%d bytes)", (int)PJ_ARRAY_SIZE(test_array), avg_len);
    report_ival("msg-detect-per-sec", max, "msg/sec", desc);

    /* Print maximum parse/sec */
    for (i=0, max=0; i<COUNT; ++i)
        if (run[i].parse > max) max = run[i].parse;

    PJ_LOG(3,("", "  Maximum message parsing/sec=%u", max));

    pj_ansi_snprintf(desc, sizeof(desc),
                          "Number of SIP messages "
                          "can be <b>parsed</b> by <tt>pjsip_parse_msg()</tt> "
                          "per second (tested with %d message sets with "
                          "average message length of "
                          "%d bytes)", (int)PJ_ARRAY_SIZE(test_array), avg_len);
    report_ival("msg-parse-per-sec", max, "msg/sec", desc);

    /* Msg parsing bandwidth */
    report_ival("msg-parse-bandwidth-mb", avg_len*max/1000000, "MB/sec",
                "Message parsing bandwidth in megabytes (number of megabytes"
                " worth of SIP messages that can be parsed per second). "
                "The value is derived from msg-parse-per-sec above.");


    /* Print maximum print/sec */
    for (i=0, max=0; i<COUNT; ++i)
        if (run[i].print > max) max = run[i].print;

    PJ_LOG(3,("", "  Maximum message print/sec=%u", max));

    pj_ansi_snprintf(desc, sizeof(desc),
                          "Number of SIP messages "
                          "can be <b>printed</b> by <tt>pjsip_msg_print()</tt>"
                          " per second (tested with %d message sets with "
                          "average message length of "
                          "%d bytes)", (int)PJ_ARRAY_SIZE(test_array), avg_len);

    report_ival("msg-print-per-sec", max, "msg/sec", desc);

    /* Msg print bandwidth */
    report_ival("msg-printed-bandwidth-mb", avg_len*max/1000000, "MB/sec",
                "Message print bandwidth in megabytes (total size of "
                "SIP messages printed per second). "
                "The value is derived from msg-print-per-sec above.");

#endif  /* INCLUDE_BENCHMARKS */

    return PJ_SUCCESS;
}




