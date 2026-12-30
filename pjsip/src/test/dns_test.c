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
#include <pjlib-util.h>

/* For logging purpose. */
#define THIS_FILE   "dns_test.c"

struct result
{
    pj_status_t             status;
    pjsip_server_addresses  servers;
};


static void cb(pj_status_t status,
               void *token,
               const struct pjsip_server_addresses *addr)
{
    struct result *result = (struct result*) token;

    result->status = status;
    if (status == PJ_SUCCESS)
        pj_memcpy(&result->servers, addr, sizeof(*addr));
}


static void add_dns_entries(pj_dns_resolver *resv)
{
    /* Inject DNS SRV entry */
    pj_dns_parsed_packet pkt;
    pj_dns_parsed_query q;
    pj_dns_parsed_rr ans[4];
    pj_dns_parsed_rr ar[10];
    pj_str_t tmp;
    unsigned i;

    /*
     * This is answer to SRV query to "example.com" domain, and
     * the answer contains full reference to the A records of
     * the server. The full DNS records is :

     _sip._udp.example.com 3600 IN SRV 0 0  5060 sip01.example.com.
     _sip._udp.example.com 3600 IN SRV 0 20 5060 sip02.example.com.
     _sip._udp.example.com 3600 IN SRV 0 10 5060 sip03.example.com.
     _sip._udp.example.com 3600 IN SRV 1 0  5060 sip04.example.com.
     
     sip01.example.com. 3600 IN A       1.1.1.1
     sip02.example.com. 3600 IN A       2.2.2.2
     sip03.example.com. 3600 IN A       3.3.3.3
     sip04.example.com. 3600 IN A       4.4.4.4
     
     ; Additionally, add A record for "example.com"
     example.com.       3600 IN A       5.5.5.5

     ; Additionally, add corresponding empty AAAA records for all A records
     */
    pj_bzero(&pkt, sizeof(pkt));
    pj_bzero(ans, sizeof(ans));
    pj_bzero(ar, sizeof(ar));

    pkt.hdr.flags = PJ_DNS_SET_QR(1);
    pkt.hdr.anscount = PJ_ARRAY_SIZE(ans);
    pkt.hdr.arcount = 0;
    pkt.ans = ans;
    pkt.arr = ar;

    ans[0].name = pj_str("_sip._udp.example.com");
    ans[0].type = PJ_DNS_TYPE_SRV;
    ans[0].dnsclass = PJ_DNS_CLASS_IN;
    ans[0].ttl = 3600;
    ans[0].rdata.srv.prio = 0;
    ans[0].rdata.srv.weight = 0;
    ans[0].rdata.srv.port = 5060;
    ans[0].rdata.srv.target = pj_str("sip01.example.com");

    ans[1].name = pj_str("_sip._udp.example.com");
    ans[1].type = PJ_DNS_TYPE_SRV;
    ans[1].dnsclass = PJ_DNS_CLASS_IN;
    ans[1].ttl = 3600;
    ans[1].rdata.srv.prio = 0;
    ans[1].rdata.srv.weight = 20;
    ans[1].rdata.srv.port = 5060;
    ans[1].rdata.srv.target = pj_str("sip02.example.com");

    ans[2].name = pj_str("_sip._udp.example.com");
    ans[2].type = PJ_DNS_TYPE_SRV;
    ans[2].dnsclass = PJ_DNS_CLASS_IN;
    ans[2].ttl = 3600;
    ans[2].rdata.srv.prio = 0;
    ans[2].rdata.srv.weight = 10;
    ans[2].rdata.srv.port = 5060;
    ans[2].rdata.srv.target = pj_str("sip03.example.com");

    ans[3].name = pj_str("_sip._udp.example.com");
    ans[3].type = PJ_DNS_TYPE_SRV;
    ans[3].dnsclass = PJ_DNS_CLASS_IN;
    ans[3].ttl = 3600;
    ans[3].rdata.srv.prio = 1;
    ans[3].rdata.srv.weight = 0;
    ans[3].rdata.srv.port = 5060;
    ans[3].rdata.srv.target = pj_str("sip04.example.com");

    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);

    ar[0].name = pj_str("sip01.example.com");
    ar[0].type = PJ_DNS_TYPE_A;
    ar[0].dnsclass = PJ_DNS_CLASS_IN;
    ar[0].ttl = 3600;
    ar[0].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "1.1.1.1"));

    ar[1].name = pj_str("sip02.example.com");
    ar[1].type = PJ_DNS_TYPE_A;
    ar[1].dnsclass = PJ_DNS_CLASS_IN;
    ar[1].ttl = 3600;
    ar[1].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "2.2.2.2"));

    ar[2].name = pj_str("sip03.example.com");
    ar[2].type = PJ_DNS_TYPE_A;
    ar[2].dnsclass = PJ_DNS_CLASS_IN;
    ar[2].ttl = 3600;
    ar[2].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "3.3.3.3"));

    ar[3].name = pj_str("sip04.example.com");
    ar[3].type = PJ_DNS_TYPE_A;
    ar[3].dnsclass = PJ_DNS_CLASS_IN;
    ar[3].ttl = 3600;
    ar[3].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "4.4.4.4"));

    ar[4].name = pj_str("example.com");
    ar[4].type = PJ_DNS_TYPE_A;
    ar[4].dnsclass = PJ_DNS_CLASS_IN;
    ar[4].ttl = 3600;
    ar[4].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "5.5.5.5"));

    /* Add corresponding AAAA records for A records above */
    for (i = 0; i < 5; ++i) {
        ar[5+i].name = ar[i].name;
        ar[5+i].type = PJ_DNS_TYPE_AAAA;
        ar[5+i].dnsclass = PJ_DNS_CLASS_IN;
        ar[5+i].ttl = 3600;
    }

    /* 
     * Create individual A records for all hosts in "example.com" domain.
     */
    for (i=0; i<PJ_ARRAY_SIZE(ar); ++i) {
        pj_bzero(&pkt, sizeof(pkt));
        pkt.hdr.flags = PJ_DNS_SET_QR(1);
        pkt.hdr.qdcount = 1;
        pkt.q = &q;
        q.name = ar[i].name;
        q.type = ar[i].type;
        q.dnsclass = PJ_DNS_CLASS_IN;
        /* For now, AAAA always contains empty record */
        if (ar[i].type != PJ_DNS_TYPE_AAAA) {
            pkt.hdr.anscount = 1;
            pkt.ans = &ar[i];
        }

        pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);
    }

    /* 
     * Simulate DNS error response by creating these answers.
     * Sample of invalid SRV records: _sip._udp.sip01.example.com.
     */
    for (i=0; i<PJ_ARRAY_SIZE(ans); ++i) {
        pj_dns_parsed_query q2;
        char buf[128];
        char *services[] = { "_sip._udp.", "_sip._tcp.", "_sips._tcp."};
        unsigned j;

        for (j=0; j<PJ_ARRAY_SIZE(services); ++j) {
            q2.dnsclass = PJ_DNS_CLASS_IN;
            q2.type = PJ_DNS_TYPE_SRV;

            q2.name.ptr = buf;
            pj_bzero(buf, sizeof(buf));
            pj_strcpy2(&q2.name, services[j]);
            pj_strcat(&q2.name, &ans[i].rdata.srv.target);

            pj_bzero(&pkt, sizeof(pkt));
            pkt.hdr.qdcount = 1;
            pkt.hdr.flags = PJ_DNS_SET_QR(1) |
                            PJ_DNS_SET_RCODE(PJ_DNS_RCODE_NXDOMAIN);
            pkt.q = &q2;
            
            pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);
        }
    }


    /*
     * ANOTHER DOMAIN.
     *
     * This time we let SRV and A get answered in different DNS
     * query.
     */

    /* The "domain.com" DNS records (note the different the port):

        _sip._tcp.domain.com 3600 IN SRV 1 0 50060 sip06.domain.com.
        _sip._tcp.domain.com 3600 IN SRV 2 0 50060 sip07.domain.com.

        sip06.domain.com. 3600 IN A       6.6.6.6
        sip07.domain.com. 3600 IN A       7.7.7.7

        ; Additionally, add corresponding empty AAAA records for all A records
     */

    pj_bzero(&pkt, sizeof(pkt));
    pj_bzero(&ans, sizeof(ans));
    pkt.hdr.flags = PJ_DNS_SET_QR(1);
    pkt.hdr.anscount = 2;
    pkt.ans = ans;

    /* Add the SRV records, with reverse priority (to test that sorting
     * works.
     */
    ans[0].name = pj_str("_sip._tcp.domain.com");
    ans[0].type = PJ_DNS_TYPE_SRV;
    ans[0].dnsclass = PJ_DNS_CLASS_IN;
    ans[0].ttl = 3600;
    ans[0].rdata.srv.prio = 2;
    ans[0].rdata.srv.weight = 0;
    ans[0].rdata.srv.port = 50060;
    ans[0].rdata.srv.target = pj_str("SIP07.DOMAIN.COM");

    ans[1].name = pj_str("_sip._tcp.domain.com");
    ans[1].type = PJ_DNS_TYPE_SRV;
    ans[1].dnsclass = PJ_DNS_CLASS_IN;
    ans[1].ttl = 3600;
    ans[1].rdata.srv.prio = 1;
    ans[1].rdata.srv.weight = 0;
    ans[1].rdata.srv.port = 50060;
    ans[1].rdata.srv.target = pj_str("SIP06.DOMAIN.COM");

    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);

    /* From herein there is only one answer */
    pkt.hdr.anscount = 1;

    /* Add a single SRV for UDP */
    ans[0].name = pj_str("_sip._udp.domain.com");
    ans[0].type = PJ_DNS_TYPE_SRV;
    ans[0].dnsclass = PJ_DNS_CLASS_IN;
    ans[0].ttl = 3600;
    ans[0].rdata.srv.prio = 0;
    ans[0].rdata.srv.weight = 0;
    ans[0].rdata.srv.port = 50060;
    ans[0].rdata.srv.target = pj_str("SIP06.DOMAIN.COM");

    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);


    /* Add the A record for sip06.domain.com */
    ans[0].name = pj_str("sip06.domain.com");
    ans[0].type = PJ_DNS_TYPE_A;
    ans[0].dnsclass = PJ_DNS_CLASS_IN;
    ans[0].ttl = 3600;
    ans[0].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "6.6.6.6"));

    pkt.hdr.qdcount = 1;
    pkt.hdr.anscount = 1;
    pkt.q = &q;
    q.name = ans[0].name;
    q.type = ans[0].type;
    q.dnsclass = ans[0].dnsclass;

    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);

    /* Add corresponding AAAA record */
    q.type = PJ_DNS_TYPE_AAAA;
    pkt.hdr.anscount = 0;
    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);


    /* Add the A record for sip07.domain.com */
    ans[0].name = pj_str("sip07.domain.com");
    ans[0].type = PJ_DNS_TYPE_A;
    ans[0].dnsclass = PJ_DNS_CLASS_IN;
    ans[0].ttl = 3600;
    ans[0].rdata.a.ip_addr = pj_inet_addr(pj_cstr(&tmp, "7.7.7.7"));

    pkt.hdr.qdcount = 1;
    pkt.hdr.anscount = 1;
    pkt.q = &q;
    q.name = ans[0].name;
    q.type = ans[0].type;
    q.dnsclass = ans[0].dnsclass;

    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);

    /* Add corresponding AAAA record */
    q.type = PJ_DNS_TYPE_AAAA;
    pkt.hdr.anscount = 0;
    pj_dns_resolver_add_entry( resv, &pkt, PJ_FALSE);


    pkt.hdr.qdcount = 0;
}


/*
 * Perform server resolution where the results are expected to
 * come in strict order.
 */
static int test_resolve(const char *title,
                        pj_pool_t *pool,
                        pjsip_transport_type_e type,
                        char *name,
                        int port,
                        pjsip_server_addresses *ref)
{
    enum {
        TIMEOUT_SECS = 60
    };
    pjsip_host_info dest;
    pj_time_val timeout;
    struct result result;

    PJ_LOG(3,(THIS_FILE, " test_resolve(): %s", title));

    dest.type = type;
    dest.flag = pjsip_transport_get_flag_from_type(type);
    dest.addr.host = pj_str(name);
    dest.addr.port = port;

    result.status = 0x12345678;

    pj_gettimeofday(&timeout);
    timeout.sec += TIMEOUT_SECS;

    pjsip_endpt_resolve(endpt, pool, &dest, &result, &cb);

    while (result.status == 0x12345678) {
        int i = 0;
        pj_time_val wait_timeout = { 1, 0 };
        pj_time_val now;

        pjsip_endpt_handle_events(endpt, &wait_timeout);
        if (i == 1)
            pj_dns_resolver_dump(pjsip_endpt_get_resolver(endpt), PJ_TRUE);

        pj_gettimeofday(&now);
        PJ_TEST_TRUE(PJ_TIME_VAL_LT(now, timeout), NULL, return 12345678);
    }

    pjsip_endpt_stop_handle_events(endpt);

    if (result.status != PJ_SUCCESS) {
        app_perror("  pjsip_endpt_resolve() error", result.status);
        return result.status;
    }

    if (ref) {
        unsigned i;

        if (ref->count != result.servers.count) {
            PJ_LOG(3,(THIS_FILE, "  test_resolve() error 10: result count mismatch"));
            return 10;
        }
        
        for (i=0; i<ref->count; ++i) {
            pj_sockaddr_in *ra = (pj_sockaddr_in *)&ref->entry[i].addr;
            pj_sockaddr_in *rb = (pj_sockaddr_in *)&result.servers.entry[i].addr;

            if (ra->sin_addr.s_addr != rb->sin_addr.s_addr) {
                PJ_LOG(3,(THIS_FILE, "  test_resolve() error 20: IP address mismatch"));
                return 20;
            }
            if (ra->sin_port != rb->sin_port) {
                PJ_LOG(3,(THIS_FILE, "  test_resolve() error 30: port mismatch"));
                return 30;
            }
            if (ref->entry[i].addr_len != result.servers.entry[i].addr_len) {
                PJ_LOG(3,(THIS_FILE, "  test_resolve() error 40: addr_len mismatch"));
                return 40;
            }
            if (ref->entry[i].type != result.servers.entry[i].type) {
                PJ_LOG(3,(THIS_FILE, "  test_resolve() error 50: transport type mismatch"));
                return 50;
            }
            /* Only check the name if the reference specifies one. Note that
             * the name is filled in by the DNS A callback while the result
             * may only be reported by the DNS AAAA callback, so this also
             * verifies that the name is still valid by then.
             */
            if (ref->entry[i].name.slen &&
                pj_strcmp(&ref->entry[i].name, &result.servers.entry[i].name))
            {
                PJ_LOG(3,(THIS_FILE, "  test_resolve() error 60: name mismatch: "
                          "expecting '%.*s' but got '%.*s'",
                          (int)ref->entry[i].name.slen,
                          ref->entry[i].name.ptr,
                          (int)result.servers.entry[i].name.slen,
                          result.servers.entry[i].name.ptr));
                return 60;
            }
        }
    }

    return PJ_SUCCESS;
}

/*
 * Perform round-robin/load balance test.
 */
static int round_robin_test(pj_pool_t *pool)
{
    enum { COUNT = 800, PCT_ALLOWANCE = 15 };
    unsigned i;
    struct server_hit
    {
        char *ip_addr;
        unsigned percent;
        unsigned hits;
    } server_hit[] =
    {
        { "1.1.1.1", 3,  0 },
        { "2.2.2.2", 65, 0 },
        { "3.3.3.3", 32, 0 },
        { "4.4.4.4", 0,  0 }
    };

    PJ_LOG(3,(THIS_FILE, " Performing round-robin/load-balance test.."));

    /* Do multiple resolve request to "example.com".
     * The resolver should select the server based on the weight proportion
     * the the servers in the SRV entry.
     */
    for (i=0; i<COUNT; ++i) {
        pjsip_host_info dest;
        struct result result;
        pj_pool_t *qpool;
        unsigned j;

        dest.type = PJSIP_TRANSPORT_UDP;
        dest.flag = pjsip_transport_get_flag_from_type(PJSIP_TRANSPORT_UDP);
        dest.addr.host = pj_str("example.com");
        dest.addr.port = 0;

        result.status = 0x12345678;

        /* A pool per query: the resolver keeps its query in it until the
         * answer, and COUNT of them would not fit a small board
         */
        qpool = pj_pool_create(pool->factory, "rr", 8192, 4096, NULL);
        if (!qpool)
            return -5;
        pjsip_endpt_resolve(endpt, qpool, &dest, &result, &cb);

        while (result.status == 0x12345678) {
            int ii = 0;
            pj_time_val timeout = { 1, 0 };
            pjsip_endpt_handle_events(endpt, &timeout);
            if (ii == 1)
                pj_dns_resolver_dump(pjsip_endpt_get_resolver(endpt), PJ_TRUE);
        }

        pjsip_endpt_stop_handle_events(endpt);
        pj_pool_release(qpool);

        /* Find which server was "hit" */
        for (j=0; j<PJ_ARRAY_SIZE(server_hit); ++j) {
            pj_str_t tmp;
            pj_in_addr a1;
            pj_sockaddr_in *a2;

            tmp = pj_str(server_hit[j].ip_addr);
            a1 = pj_inet_addr(&tmp);
            a2 = (pj_sockaddr_in*) &result.servers.entry[0].addr;

            if (a1.s_addr == a2->sin_addr.s_addr) {
                server_hit[j].hits++;
                break;
            }
        }

        if (j == PJ_ARRAY_SIZE(server_hit)) {
            PJ_LOG(1,(THIS_FILE, "..round_robin_test() error 10: returned address mismatch"));
            return 10;
        }
    }

    /* Print the actual hit rate */
    for (i=0; i<PJ_ARRAY_SIZE(server_hit); ++i) {
        PJ_LOG(3,(THIS_FILE, " ..Server %s: weight=%d%%, hit %d%% times",
                  server_hit[i].ip_addr, server_hit[i].percent,
                  (server_hit[i].hits * 100) / COUNT));
    }

    /* Compare the actual hit with the weight proportion */
    for (i=0; i<PJ_ARRAY_SIZE(server_hit); ++i) {
        int actual_pct = (server_hit[i].hits * 100) / COUNT;

        if (actual_pct + PCT_ALLOWANCE < (int)server_hit[i].percent ||
            actual_pct - PCT_ALLOWANCE > (int)server_hit[i].percent)
        {
            PJ_LOG(1,(THIS_FILE, 
                      "..round_robin_test() error 20: "
                      "hit rate difference for server %s (%d%%) is more than "
                      "tolerable allowance (%d%%)",
                      server_hit[i].ip_addr, 
                      actual_pct - server_hit[i].percent, 
                      PCT_ALLOWANCE));
            return 20;
        }
    }

    PJ_LOG(3,(THIS_FILE, 
              " Load balance test success, hit-rate is "
              "within %d%% allowance", PCT_ALLOWANCE));
    return PJ_SUCCESS;
}


/* Transport types that have no transport, but may still be requested by
 * a URI from the remote: nothing may assert or crash on them, and sending to
 * them must simply fail.
 */
static void unsup_send_cb(pjsip_send_state *send_state, pj_ssize_t sent,
                          pj_bool_t *cont)
{
    *(pj_ssize_t*)send_state->token = sent;
    *cont = PJ_FALSE;
}

static int unsup_transport_test(pj_pool_t *pool)
{
    static const struct {
        const char              *uri;
        pjsip_transport_type_e   type;
    } param[] = {
        { "sip:[::1];transport=sctp", PJSIP_TRANSPORT_SCTP },
        { "sip:[::1];transport=loop", PJSIP_TRANSPORT_LOOP },
        { "sip:[::1];transport=loop-dgram", PJSIP_TRANSPORT_LOOP_DGRAM }
    };
    pjsip_host_info dest;
    struct result result;
    pjsip_transport_type_e type;
    pj_str_t ip6 = pj_str("::1");
    pj_in6_addr dummy6;
    pj_bool_t has_ipv6;
    unsigned i;

    PJ_LOG(3,(THIS_FILE, " unsup_transport_test()"));

    /* Some platforms cannot parse an IPv6 address */
    has_ipv6 = pj_inet_pton(pj_AF_INET6(), &ip6, &dummy6) == PJ_SUCCESS;

    for (i = 0; i < PJ_ARRAY_SIZE(param); ++i) {
        pjsip_tx_data *tdata;
        pjsip_uri *uri;
        pj_str_t tmp;
        pj_ssize_t sent = 0;

        PJ_LOG(3,(THIS_FILE, "  %s", param[i].uri));

        /* The type has the properties of its IPv4 type */
        type = (pjsip_transport_type_e)
               ((int)param[i].type | PJSIP_TRANSPORT_IPV6);
        PJ_TEST_EQ(pjsip_transport_get_flag_from_type(type),
                   pjsip_transport_get_flag_from_type(param[i].type),
                   NULL, return -200);
        PJ_TEST_EQ(pjsip_transport_get_default_port_for_type(type),
                   pjsip_transport_get_default_port_for_type(param[i].type),
                   NULL, return -201);
        PJ_TEST_EQ(pj_ansi_strcmp(
                        pjsip_transport_get_type_name(type),
                        pjsip_transport_get_type_name(param[i].type)), 0,
                   NULL, return -202);
        PJ_TEST_NOT_NULL(pjsip_transport_get_type_desc(type), NULL,
                         return -203);

        if (!has_ipv6)
            continue;

        /* Resolve */
        pj_strdup2_with_null(pool, &tmp, param[i].uri);
        uri = pjsip_parse_uri(pool, tmp.ptr, tmp.slen, 0);
        PJ_TEST_NOT_NULL(uri, NULL, return -210);
        PJ_TEST_SUCCESS(pjsip_get_dest_info(uri, NULL, pool, &dest), NULL,
                        return -211);
        PJ_TEST_EQ(dest.type, type, NULL, return -212);

        result.status = 0x12345678;
        pjsip_endpt_resolve(endpt, pool, &dest, &result, &cb);
        PJ_TEST_SUCCESS(result.status, NULL, return -213);
        PJ_TEST_EQ(result.servers.count, 1, NULL, return -214);
        PJ_TEST_EQ(result.servers.entry[0].type, type, NULL, return -215);

        /* Send */
        pj_strdup2_with_null(pool, &tmp, param[i].uri);
        PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt,
                                                   &pjsip_options_method,
                                                   &tmp, &tmp, &tmp, NULL,
                                                   NULL, -1, NULL, &tdata),
                        NULL, return -220);
        PJ_TEST_SUCCESS(pjsip_endpt_send_request_stateless(endpt, tdata,
                                                           &sent,
                                                           &unsup_send_cb),
                        NULL, return -221);
        PJ_TEST_EQ(sent, -PJSIP_EUNSUPTRANSPORT, NULL, return -222);
    }

    /* Not a transport type at all */
    type = (pjsip_transport_type_e)(PJSIP_TRANSPORT_IPV6 - 1);
    PJ_TEST_EQ(pjsip_transport_get_flag_from_type(type), 0, NULL,
               return -230);
    PJ_TEST_NOT_NULL(pjsip_transport_get_type_name(type), NULL, return -231);

    if (!has_ipv6)
        return 0;

    /* Unspecified type with the IPv6 flag, as set for an IPv6 only transport
     * selector, is a normal unspecified type.
     */
    pj_bzero(&dest, sizeof(dest));
    dest.type = PJSIP_TRANSPORT_IPV6;
    dest.addr.host = ip6;
    result.status = 0x12345678;
    pjsip_endpt_resolve(endpt, pool, &dest, &result, &cb);
    PJ_TEST_SUCCESS(result.status, NULL, return -240);
    PJ_TEST_EQ(result.servers.count, 1, NULL, return -241);
    PJ_TEST_EQ(result.servers.entry[0].type, PJSIP_TRANSPORT_UDP6, NULL,
               return -242);
    PJ_TEST_EQ(pj_sockaddr_get_port(&result.servers.entry[0].addr), 5060,
               NULL, return -243);

    return 0;
}


/* Destination of a request with an IPv6 only transport selector, when the
 * initial destination is already known, as in a dialog: the initial
 * destination is only used when the target is not an IPv6 address.
 */
static void ip6_only_send_cb(pjsip_send_state *send_state, pj_ssize_t sent,
                             pj_bool_t *cont)
{
    pj_memcpy(send_state->token, &send_state->tdata->dest_info.addr,
              sizeof(pjsip_server_addresses));
    PJ_UNUSED_ARG(sent);
    *cont = PJ_FALSE;
}

static int ip6_only_dest_test(pj_pool_t *pool)
{
    static const struct {
        const char  *uri;
        const char  *dest;
    } param[] = {
        { "sip:[2001:db8::2]:5070;transport=udp", "2001:db8::2" },
        { "sip:[2001:db8::2]:5070", "2001:db8::2" },
        { "sip:192.0.2.2:5070;transport=udp", "2001:db8::1" },
        { "sip:192.0.2.2:5070", "2001:db8::1" }
    };
    unsigned i;

    PJ_LOG(3,(THIS_FILE, " ip6_only_dest_test()"));

    for (i = 0; i < PJ_ARRAY_SIZE(param); ++i) {
        pjsip_server_addresses servers;
        pjsip_tx_data *tdata;
        pjsip_tpselector sel;
        pj_in6_addr addr;
        pj_str_t tmp;

        PJ_LOG(3,(THIS_FILE, "  %s", param[i].uri));

        /* Some platforms cannot parse an IPv6 address */
        pj_strdup2(pool, &tmp, param[i].dest);
        if (pj_inet_pton(pj_AF_INET6(), &tmp, &addr) != PJ_SUCCESS)
            return 0;

        pj_strdup2_with_null(pool, &tmp, param[i].uri);
        PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt,
                                                   &pjsip_options_method,
                                                   &tmp, &tmp, &tmp, NULL,
                                                   NULL, -1, NULL, &tdata),
                        NULL, return -250);

        pj_bzero(&sel, sizeof(sel));
        sel.type = PJSIP_TPSELECTOR_IP_VER;
        sel.u.ip_ver = PJSIP_TPSELECTOR_USE_IPV6_ONLY;
        PJ_TEST_SUCCESS(pjsip_tx_data_set_transport(tdata, &sel), NULL,
                        return -251);
        tdata->dest_info.name = pj_str("2001:db8::1");

        /* There is no IPv6 transport, so nothing is actually sent */
        pj_bzero(&servers, sizeof(servers));
        PJ_TEST_SUCCESS(pjsip_endpt_send_request_stateless(
                            endpt, tdata, &servers, &ip6_only_send_cb),
                        NULL, return -252);
        PJ_TEST_EQ(servers.count, 1, NULL, return -253);
        PJ_TEST_EQ(servers.entry[0].type, PJSIP_TRANSPORT_UDP6, NULL,
                   return -254);
        PJ_TEST_EQ(pj_memcmp(&servers.entry[0].addr.ipv6.sin6_addr, &addr,
                             sizeof(addr)), 0, NULL, return -255);
        PJ_TEST_EQ(pj_sockaddr_get_port(&servers.entry[0].addr), 5070, NULL,
                   return -256);
    }

    return 0;
}


/* An external resolver with a few names, which counts the lookups */
static unsigned name_lookup_cnt;

static void name_resolve(pjsip_resolver_t *resolver, pj_pool_t *pool,
                         const pjsip_host_info *target, void *token,
                         pjsip_resolver_callback *cb)
{
    static const struct {
        const char  *name;
        const char  *ip4;
        const char  *ip6;
        pj_status_t  status;
    } rec[] = {
        { "ip6.test", NULL, "2001:db8::3", PJ_SUCCESS },
        { "dual.test", "192.0.2.4", "2001:db8::4", PJ_SUCCESS },
        /* As from the built-in resolver without PJ_HAS_IPV6 */
        { "ip4.test", "192.0.2.5", NULL, PJ_SUCCESS },
        /* As from getaddrinfo() on macOS/iOS for an IPv4 only name */
        { "mapped.test", NULL, "::ffff:192.0.2.6", PJ_SUCCESS },
        { "none.test", NULL, NULL, PJ_ERESOLVE },
        { "cancel.test", NULL, NULL, PJ_ECANCELLED },
        { "2001:db8::1", NULL, "2001:db8::1", PJ_SUCCESS }
    };
    pjsip_server_addresses addr;
    unsigned i, j;

    PJ_UNUSED_ARG(resolver);
    PJ_UNUSED_ARG(pool);

    ++name_lookup_cnt;
    pj_bzero(&addr, sizeof(addr));
    for (i = 0; i < PJ_ARRAY_SIZE(rec); ++i) {
        if (pj_stricmp2(&target->addr.host, rec[i].name) == 0)
            break;
    }
    /* The caller must ask for IPv6 */
    if (i == PJ_ARRAY_SIZE(rec) || !(target->type & PJSIP_TRANSPORT_IPV6)) {
        (*cb)(PJ_ENOTFOUND, token, NULL);
        return;
    }
    if (rec[i].status != PJ_SUCCESS) {
        (*cb)(rec[i].status, token, NULL);
        return;
    }
    for (j = 0; j < 2; ++j) {
        pjsip_server_address_record *e = &addr.entry[addr.count];
        const char *ip = j ? rec[i].ip6 : rec[i].ip4;
        pj_str_t tmp;

        if (!ip)
            continue;
        e->name = target->addr.host;
        e->type = j ? PJSIP_TRANSPORT_UDP6 : PJSIP_TRANSPORT_UDP;
        pj_sockaddr_init(j ? pj_AF_INET6() : pj_AF_INET(), &e->addr,
                         pj_cstr(&tmp, ip), (pj_uint16_t)target->addr.port);
        e->addr_len = pj_sockaddr_get_len(&e->addr);
        ++addr.count;
    }
    (*cb)(PJ_SUCCESS, token, &addr);
}

struct name_result
{
    unsigned                    cb_cnt;
    pj_ssize_t                  sent;
    pjsip_server_address_record server;     /* The address tried */
};

static void name_send_cb(pjsip_send_state *send_state, pj_ssize_t sent,
                         pj_bool_t *cont)
{
    struct name_result *res = (struct name_result*)send_state->token;
    const pjsip_tx_data *tdata = send_state->tdata;

    ++res->cb_cnt;
    res->sent = sent;
    if (tdata->dest_info.addr.count)
        res->server = tdata->dest_info.addr.entry[tdata->dest_info.cur_addr];
    *cont = PJ_FALSE;
}

static int ip6_only_name_cases(pj_pool_t *pool)
{
    static const struct {
        const char  *uri;
        const char  *initial_dest;
        const char  *dest;          /* The IPv6 destination, if any */
        unsigned     lookup_cnt;
        pj_status_t  status;        /* Without destination */
    } param[] = {
        /* The name has an IPv6 address: use only that */
        { "sip:ip6.test:5070;transport=udp", "2001:db8::1", "2001:db8::3", 1,
          0 },
        { "sip:ip6.test:5070", "2001:db8::1", "2001:db8::3", 1, 0 },
        { "sip:dual.test:5070", "2001:db8::1", "2001:db8::4", 1, 0 },
        /* It has none: use the initial destination */
        { "sip:ip4.test:5070;transport=udp", "2001:db8::1", "2001:db8::1", 2,
          0 },
        { "sip:ip4.test:5070", "2001:db8::1", "2001:db8::1", 2, 0 },
        { "sip:mapped.test:5070", "2001:db8::1", "2001:db8::1", 2, 0 },
        { "sip:none.test:5070", "2001:db8::1", "2001:db8::1", 2, 0 },
        /* Not a name: use the initial destination without a lookup */
        { "sip:192.0.2.5:5070", "2001:db8::1", "2001:db8::1", 1, 0 },
        /* That fails too */
        { "sip:ip4.test:5070", "none.test", NULL, 2, PJ_ERESOLVE },
        /* It is the initial destination */
        { "sip:none.test:5070", "None.test", NULL, 1, PJ_ERESOLVE },
        /* The resolver is being destroyed */
        { "sip:cancel.test:5070", "2001:db8::1", NULL, 1, PJ_ECANCELLED }
    };
    unsigned i;

    for (i = 0; i < PJ_ARRAY_SIZE(param); ++i) {
        struct name_result res;
        pjsip_tx_data *tdata;
        pjsip_tpselector sel;
        pj_in6_addr addr;
        pj_str_t tmp;

        PJ_LOG(3,(THIS_FILE, "  %s, initial dest %s", param[i].uri,
                  param[i].initial_dest));

        pj_strdup2_with_null(pool, &tmp, param[i].uri);
        PJ_TEST_SUCCESS(pjsip_endpt_create_request(endpt,
                                                   &pjsip_options_method,
                                                   &tmp, &tmp, &tmp, NULL,
                                                   NULL, -1, NULL, &tdata),
                        NULL, return -400);

        pj_bzero(&sel, sizeof(sel));
        sel.type = PJSIP_TPSELECTOR_IP_VER;
        sel.u.ip_ver = PJSIP_TPSELECTOR_USE_IPV6_ONLY;
        PJ_TEST_SUCCESS(pjsip_tx_data_set_transport(tdata, &sel), NULL,
                        return -401);
        pj_strdup2(tdata->pool, &tdata->dest_info.name,
                   param[i].initial_dest);

        /* There is no IPv6 transport, so nothing is actually sent */
        pj_bzero(&res, sizeof(res));
        name_lookup_cnt = 0;
        PJ_TEST_SUCCESS(pjsip_endpt_send_request_stateless(
                            endpt, tdata, &res, &name_send_cb),
                        NULL, return -402);
        PJ_TEST_EQ(res.cb_cnt, 1, NULL, return -403);
        PJ_TEST_EQ(name_lookup_cnt, param[i].lookup_cnt, NULL, return -404);
        if (!param[i].dest) {
            PJ_TEST_EQ(res.sent, -param[i].status, NULL, return -405);
            continue;
        }

        pj_strdup2(pool, &tmp, param[i].dest);
        PJ_TEST_SUCCESS(pj_inet_pton(pj_AF_INET6(), &tmp, &addr), NULL,
                        return -406);
        PJ_TEST_EQ(res.server.type, PJSIP_TRANSPORT_UDP6, NULL, return -407);
        PJ_TEST_EQ(pj_memcmp(&res.server.addr.ipv6.sin6_addr, &addr,
                             sizeof(addr)), 0, NULL, return -408);
    }

    return 0;
}

/* A host name with an IPv6 only transport selector. It sets the external
 * resolver of the endpoint, so it must not run along with other tests.
 */
int ip6_only_name_test(void)
{
    static pjsip_ext_resolver ext = { &name_resolve };
    pj_str_t ip6 = pj_str("2001:db8::1");
    pj_dns_resolver *prev_res;
    pj_in6_addr addr;
    pj_pool_t *pool;
    int rc;

    /* Some platforms cannot parse an IPv6 address */
    if (pj_inet_pton(pj_AF_INET6(), &ip6, &addr) != PJ_SUCCESS)
        return 0;

    pool = pjsip_endpt_create_pool(endpt, NULL, 4000, 4000);
    PJ_TEST_NOT_NULL(pool, NULL, return -410);

    /* Detach the endpoint's resolver, so the external one doesn't destroy
     * it, and put it back at the end.
     */
    prev_res = pjsip_endpt_get_resolver(endpt);
    if (prev_res)
        pjsip_endpt_set_resolver(endpt, NULL);

    PJ_TEST_SUCCESS(pjsip_endpt_set_ext_resolver(endpt, &ext), NULL,
                    { rc = -411; goto on_return; });

    rc = ip6_only_name_cases(pool);

on_return:
    pjsip_endpt_set_ext_resolver(endpt, NULL);
    if (prev_res)
        pjsip_endpt_set_resolver(endpt, prev_res);
    pjsip_endpt_release_pool(endpt, pool);
    return rc;
}


#define C(expr)     status = expr; \
                    if (status != PJ_SUCCESS) app_perror(THIS_FILE, "Error", status);

static void add_ref(pjsip_server_addresses *r,
                    pjsip_transport_type_e type,
                    char *addr,
                    int port)
{
    pj_sockaddr_in *a;
    pj_str_t tmp;

    pj_bzero(&r->entry[r->count], sizeof(r->entry[r->count]));
    r->entry[r->count].type = type;
    r->entry[r->count].priority = 0;
    r->entry[r->count].weight = 0;
    r->entry[r->count].addr_len = sizeof(pj_sockaddr_in);

    a = (pj_sockaddr_in *)&r->entry[r->count].addr;
    a->sin_family = pj_AF_INET();
    tmp = pj_str(addr);
    a->sin_addr = pj_inet_addr(&tmp);
    a->sin_port = pj_htons((pj_uint16_t)port);

    r->count++;
}

static void create_ref(pjsip_server_addresses *r,
                       pjsip_transport_type_e type,
                       char *addr,
                       int port)
{
    r->count = 0;
    add_ref(r, type, addr, port);
}


/*
 * Main test entry.
 */
int resolve_test(void)
{
    pj_pool_t *pool;
    pj_dns_resolver *resv;
    pj_str_t nameserver;
    pj_uint16_t port = 5353;
    pj_status_t status;

    pool = pjsip_endpt_create_pool(endpt, NULL, 4000, 4000);
    if (!pool)
        return -5;

    status = pjsip_endpt_create_resolver(endpt, &resv);
    if (status != PJ_SUCCESS) {
        pjsip_endpt_release_pool(endpt, pool);
        return -7;
    }

    nameserver = pj_str("192.168.0.106");
    status = pj_dns_resolver_set_ns(resv, 1, &nameserver, &port);
    if (status != PJ_SUCCESS) {
        pjsip_endpt_release_pool(endpt, pool);
        return -8;
    }

    status = pjsip_endpt_set_resolver(endpt, resv);
    if (status != PJ_SUCCESS) {
        pjsip_endpt_release_pool(endpt, pool);
        return -9;
    }

    add_dns_entries(resv);

    /* These all should be resolved as IP addresses (DNS A query) */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_UDP, "1.1.1.1", 5060);
        status = test_resolve("IP address without transport and port", pool, PJSIP_TRANSPORT_UNSPECIFIED, "1.1.1.1", 0, &ref);
        if (status != PJ_SUCCESS)
            return -100;
    }
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_UDP, "1.1.1.1", 5060);
        ref.entry[0].name = pj_str("1.1.1.1");
        status = test_resolve("IP address with explicit port", pool, PJSIP_TRANSPORT_UNSPECIFIED, "1.1.1.1", 5060, &ref);
        if (status != PJ_SUCCESS)
            return -110;
    }
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_TCP, "1.1.1.1", 5060);
        status = test_resolve("IP address without port (TCP)", pool, PJSIP_TRANSPORT_TCP,"1.1.1.1", 0, &ref);
        if (status != PJ_SUCCESS)
            return -120;
    }
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_TLS, "1.1.1.1", 5061);
        status = test_resolve("IP address without port (TLS)", pool, PJSIP_TRANSPORT_TLS, "1.1.1.1", 0, &ref);
        if (status != PJ_SUCCESS)
            return -130;
    }

    /* This should be resolved as DNS A record (because port is present) */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_UDP, "5.5.5.5", 5060);
        ref.entry[0].name = pj_str("example.com");
        status = test_resolve("domain name with port should resolve to A record", pool, PJSIP_TRANSPORT_UNSPECIFIED, "example.com", 5060, &ref);
        if (status != PJ_SUCCESS)
            return -140;
    }

    /* This will fail to be resolved as SRV, resolver should fallback to 
     * resolving to A record.
     */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_UDP, "2.2.2.2", 5060);
        ref.entry[0].name = pj_str("sip02.example.com");
        status = test_resolve("failure with SRV fallback to A record", pool, PJSIP_TRANSPORT_UNSPECIFIED, "sip02.example.com", 0, &ref);
        if (status != PJ_SUCCESS)
            return -150;
    }

    /* Same as above, but explicitly for TLS. */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_TLS, "2.2.2.2", 5061);
        ref.entry[0].name = pj_str("sip02.example.com");
        status = test_resolve("failure with SRV fallback to A record (for TLS)", pool, PJSIP_TRANSPORT_TLS, "sip02.example.com", 0, &ref);
        if (status != PJ_SUCCESS)
            return -150;
    }

    /* Standard DNS SRV followed by A recolution */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_UDP, "6.6.6.6", 50060);
        status = test_resolve("standard SRV resolution", pool, PJSIP_TRANSPORT_UNSPECIFIED, "domain.com", 0, &ref);
        if (status != PJ_SUCCESS)
            return -155;
    }

    /* Standard DNS SRV followed by A recolution (explicit transport) */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_TCP, "6.6.6.6", 50060);
        add_ref(&ref, PJSIP_TRANSPORT_TCP, "7.7.7.7", 50060);
        status = test_resolve("standard SRV resolution with explicit transport (TCP)", pool, PJSIP_TRANSPORT_TCP, "domain.com", 0, &ref);
        if (status != PJ_SUCCESS)
            return -160;
    }

    /* The same with a transport type that has no transport */
    {
        pjsip_server_addresses ref;
        create_ref(&ref, PJSIP_TRANSPORT_SCTP, "6.6.6.6", 50060);
        status = test_resolve("SRV resolution with unsupported transport", pool, PJSIP_TRANSPORT_SCTP, "domain.com", 0, &ref);
        if (status != PJ_SUCCESS)
            return -165;
    }

    status = unsup_transport_test(pool);
    if (status != 0)
        return status;

    status = ip6_only_dest_test(pool);
    if (status != 0)
        return status;


    /* Round robin/load balance test */
    if (round_robin_test(pool) != 0)
        return -170;

    /* Timeout test */
    {
        status = test_resolve("timeout test", pool, PJSIP_TRANSPORT_UNSPECIFIED, "an.invalid.address", 0, NULL);
        if (status == PJ_SUCCESS)
            return -150;
    }

    return 0;
}

