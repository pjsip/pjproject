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
#include "server.h"
#include "test.h"

#define THIS_FILE       "server.c"
#define MAX_STUN_PKT    1500
#define TURN_NONCE      "thenonce"
#define CERT_DIR                    "../../pjlib/build/"
#define CERT_CA_FILE                CERT_DIR "cacert.pem"
#define CERT_FILE                   CERT_DIR "cacert.pem"
#define CERT_PRIVKEY_FILE           CERT_DIR "privkey.pem"
#define CERT_PRIVKEY_PASS           "privkeypass"

#define RETURN_ERROR(rc)            {app_perror("", rc);return rc;}

static pj_bool_t stun_on_data_recvfrom(pj_activesock_t *asock,
                                       void *data,
                                       pj_size_t size,
                                       const pj_sockaddr_t *src_addr,
                                       int addr_len,
                                       pj_status_t status);
#if PJ_HAS_TCP
static pj_bool_t turn_tcp_on_data_read(pj_activesock_t *asock,
                                       void *data,
                                       pj_size_t size,
                                       pj_status_t status,
                                       pj_size_t *remainder);
#endif
#if USE_TLS
static pj_bool_t turn_tls_on_data_read(pj_ssl_sock_t *ssock,
                                       void *data,
                                       pj_size_t size,
                                       pj_status_t status,
                                       pj_size_t *remainder);
#endif
static pj_bool_t turn_udp_on_data_recvfrom(pj_activesock_t *asock,
                                           void *data,
                                           pj_size_t size,
                                           const pj_sockaddr_t *src_addr,
                                           int addr_len,
                                           pj_status_t status);
static pj_bool_t turn_on_data_read(test_server *asock,
                                   void *data,
                                   pj_size_t size,
                                   const pj_sockaddr_t *src_addr,
                                   int addr_len,
                                   pj_status_t status);
#if PJ_HAS_TCP
static pj_bool_t turn_tcp_on_accept_complete(pj_activesock_t *asock,
                                             pj_sock_t newsock,
                                             const pj_sockaddr_t *src_addr,
                                             int src_addr_len,
                                             pj_status_t status);
#endif
#if USE_TLS
static pj_bool_t turn_tls_on_accept_complete2(pj_ssl_sock_t *ssock,
                                              pj_ssl_sock_t *newsock,
                                              const pj_sockaddr_t *src_addr,
                                              int src_addr_len,
                                              pj_status_t status);
#endif
static pj_bool_t alloc_on_data_recvfrom(pj_activesock_t *asock,
                                       void *data,
                                       pj_size_t size,
                                       const pj_sockaddr_t *src_addr,
                                       int addr_len,
                                       pj_status_t status);

pj_status_t create_test_server(pj_stun_config *stun_cfg,
                               pj_uint32_t flags,
                               const char *domain,
                               test_server **p_test_srv)
{
    pj_pool_t *pool;
    test_server *test_srv;
    pj_sockaddr hostip, bound_addr;
    char strbuf[100];
    pj_status_t status = PJ_EINVAL;
    pj_bool_t use_ipv6 = flags & SERVER_IPV6;

    PJ_ASSERT_RETURN(stun_cfg && domain && p_test_srv, PJ_EINVAL);

    if (use_ipv6) {
        /* pj_gethostip() may return IPv6 link-local and will cause EINVAL
         * error, so let's just hardcode it.
         */
        pj_sockaddr_init(pj_AF_INET6(), &hostip, NULL, 0);
        hostip.ipv6.sin6_addr.s6_addr[15] = 1;
    } else {
        status = pj_gethostip(GET_AF(use_ipv6), &hostip);
        if (status != PJ_SUCCESS)
            RETURN_ERROR(status);
    }

    pool = pj_pool_create(stun_cfg->pf, THIS_FILE, 512, 512, NULL);
    test_srv = (test_server*) PJ_POOL_ZALLOC_T(pool, test_server);
    test_srv->pool = pool;
    test_srv->flags = flags;
    test_srv->stun_cfg = stun_cfg;

    pj_strdup2(pool, &test_srv->domain, domain);
    test_srv->username = pj_str(TURN_USERNAME);
    test_srv->passwd = pj_str(TURN_PASSWD);

    pj_ioqueue_op_key_init(&test_srv->send_key, sizeof(test_srv->send_key));
    pj_ioqueue_op_key_init(&test_srv->send_key2, sizeof(test_srv->send_key2));

    if (flags & CREATE_DNS_SERVER) {
        status = pj_dns_server_create(stun_cfg->pf, test_srv->stun_cfg->ioqueue,
                                      GET_AF(use_ipv6), 0,
                                      0, &test_srv->dns_server);
        if (status != PJ_SUCCESS) {
            destroy_test_server(test_srv);
            RETURN_ERROR(status);
        }

        pj_dns_server_get_addr(test_srv->dns_server, &bound_addr);
        test_srv->dns_server_port = pj_sockaddr_get_port(&bound_addr);

        /* Add DNS A record for the domain, for fallback */
        if (flags & CREATE_A_RECORD_FOR_DOMAIN) {
            pj_dns_parsed_rr rr;
            pj_str_t res_name;

            pj_strdup2(pool, &res_name, domain);

            if (use_ipv6) {
                pj_dns_init_aaaa_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 
                                    &hostip.ipv6.sin6_addr);
            } else {            
                pj_dns_init_a_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 
                                 &hostip.ipv4.sin_addr);
            }
            
            pj_dns_server_add_rec(test_srv->dns_server, 1, &rr);
        }

    }

    if (flags & CREATE_STUN_SERVER) {
        pj_activesock_cb stun_sock_cb;
        pj_sockaddr stun_bound_addr;

        pj_bzero(&stun_sock_cb, sizeof(stun_sock_cb));
        stun_sock_cb.on_data_recvfrom = &stun_on_data_recvfrom;

        pj_sockaddr_init(GET_AF(use_ipv6), &stun_bound_addr, 
                         NULL, 0);

        status = pj_activesock_create_udp(pool, &stun_bound_addr, NULL, 
                                          test_srv->stun_cfg->ioqueue,
                                          &stun_sock_cb, test_srv, 
                                          &test_srv->stun_sock, &stun_bound_addr);
        if (status != PJ_SUCCESS) {
            destroy_test_server(test_srv);
            RETURN_ERROR(status);
        }

        test_srv->stun_server_port = pj_sockaddr_get_port(&stun_bound_addr);
        status = pj_activesock_start_recvfrom(test_srv->stun_sock, pool,
                                              MAX_STUN_PKT, 0);
        if (status != PJ_SUCCESS) {
            destroy_test_server(test_srv);
            RETURN_ERROR(status);
        }

        if (test_srv->dns_server && (flags & CREATE_STUN_SERVER_DNS_SRV)) {
            pj_str_t res_name, target;
            pj_dns_parsed_rr rr;

            /* Add DNS entries:
             *  _stun._udp.domain 60 IN SRV 0 0 PORT stun.domain.
             *  stun.domain IN A 127.0.0.1
             */
            pj_ansi_snprintf(strbuf, sizeof(strbuf),
                             "_stun._udp.%s", domain);
            pj_strdup2(pool, &res_name, strbuf);
            pj_ansi_snprintf(strbuf, sizeof(strbuf),
                             "stun.%s", domain);
            pj_strdup2(pool, &target, strbuf);
            pj_dns_init_srv_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 0, 0, 
                               test_srv->stun_server_port, &target);
            pj_dns_server_add_rec(test_srv->dns_server, 1, &rr);

            res_name = target;
            if (use_ipv6) {             
                pj_dns_init_aaaa_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 
                                    &hostip.ipv6.sin6_addr);
            } else {            
                pj_dns_init_a_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 
                                 &hostip.ipv4.sin_addr);
            }
            pj_dns_server_add_rec(test_srv->dns_server, 1, &rr);
        }

    }

    if (flags & CREATE_TURN_SERVER) {
        
        pj_sockaddr turn_bound_addr;
        pj_turn_tp_type tp_type = get_turn_tp_type(flags);
        
        pj_sockaddr_init(GET_AF(use_ipv6), &turn_bound_addr, NULL, 0);

        if (tp_type == PJ_TURN_TP_UDP) {
            pj_activesock_cb turn_sock_cb;

            pj_bzero(&turn_sock_cb, sizeof(turn_sock_cb));
            turn_sock_cb.on_data_recvfrom = &turn_udp_on_data_recvfrom;

            status = pj_activesock_create_udp(pool, &turn_bound_addr, NULL,
                                              test_srv->stun_cfg->ioqueue,
                                              &turn_sock_cb, test_srv,
                                              &test_srv->turn_sock,
                                              &turn_bound_addr);

            if (status != PJ_SUCCESS) {
                destroy_test_server(test_srv);
                RETURN_ERROR(status);
            }

            test_srv->turn_server_port = pj_sockaddr_get_port(&turn_bound_addr);
            status = pj_activesock_start_recvfrom(test_srv->turn_sock, pool,
                                                  MAX_STUN_PKT, 0);
        }
#if PJ_HAS_TCP
        else if (tp_type == PJ_TURN_TP_TCP) {
            pj_sock_t sock_fd;
            pj_activesock_cb turn_sock_cb;
            int name_len = sizeof(turn_bound_addr);

            pj_bzero(&turn_sock_cb, sizeof(turn_sock_cb));
            turn_sock_cb.on_accept_complete2 = &turn_tcp_on_accept_complete;
            status = pj_sock_socket(GET_AF(use_ipv6), pj_SOCK_STREAM(), 0,
                                    &sock_fd);
            if (status != PJ_SUCCESS) {
                RETURN_ERROR(status);
            }

            {
                int val = 1;
                pj_sock_setsockopt(sock_fd, pj_SOL_SOCKET(), pj_SO_REUSEADDR(),
                                   &val, sizeof(val));
            }

            status = pj_sock_bind(sock_fd, &turn_bound_addr, 
                                  pj_sockaddr_get_len(&turn_bound_addr));
            if (status != PJ_SUCCESS) {
                pj_sock_close(sock_fd);
                RETURN_ERROR(status);
            }

            status = pj_sock_listen(sock_fd, 4);
            if (status != PJ_SUCCESS) {
                pj_sock_close(sock_fd);
                RETURN_ERROR(status);
            }

            status = pj_activesock_create(pool, sock_fd, pj_SOCK_STREAM(), 
                                          NULL,
                                          test_srv->stun_cfg->ioqueue, 
                                          &turn_sock_cb, test_srv, 
                                          &test_srv->turn_sock);
            if (status != PJ_SUCCESS) {
                pj_sock_close(sock_fd);
                RETURN_ERROR(status);
            }

            status = pj_activesock_start_accept(test_srv->turn_sock,
                                                pool);

            if (pj_sock_getsockname(sock_fd, &turn_bound_addr, &name_len)==PJ_SUCCESS) {
                test_srv->turn_server_port = pj_sockaddr_get_port(&turn_bound_addr);
            }

        } 
#endif  /* PJ_HAS_TCP */
#if USE_TLS
        else if (tp_type == PJ_TURN_TP_TLS) {
            pj_ssl_sock_t *ssock_serv = NULL;
            pj_ssl_sock_param ssl_param;
            pj_ssl_cert_t *cert = NULL;
            pj_str_t ca_file = pj_str(CERT_CA_FILE);
            pj_str_t cert_file = pj_str(CERT_FILE);
            pj_str_t privkey_file = pj_str(CERT_PRIVKEY_FILE);
            pj_str_t privkey_pass = pj_str(CERT_PRIVKEY_PASS);
            pj_ssl_sock_info ssock_info;

            pj_ssl_sock_param_default(&ssl_param);
            ssl_param.cb.on_accept_complete2 = &turn_tls_on_accept_complete2;
            ssl_param.cb.on_data_read = &turn_tls_on_data_read;
            ssl_param.ioqueue = test_srv->stun_cfg->ioqueue;
            ssl_param.timer_heap = test_srv->stun_cfg->timer_heap;
            ssl_param.user_data = test_srv;
            ssl_param.sock_af = GET_AF(use_ipv6);

            status = pj_ssl_sock_create(pool, &ssl_param, &ssock_serv);
            if (status != PJ_SUCCESS) {
                if (ssock_serv)
                    pj_ssl_sock_close(ssock_serv);
            }

#if (PJ_SSL_SOCK_IMP != PJ_SSL_SOCK_IMP_SCHANNEL)
            status = pj_ssl_cert_load_from_files(pool, &ca_file, &cert_file, 
                                                 &privkey_file, &privkey_pass,
                                                 &cert);
            if (status != PJ_SUCCESS) {
                if (ssock_serv)
                    pj_ssl_sock_close(ssock_serv);
            }
            status = pj_ssl_sock_set_certificate(ssock_serv, pool, cert);
            if (status != PJ_SUCCESS) {
                if (ssock_serv)
                    pj_ssl_sock_close(ssock_serv);
            }
#else
            /* Schannel backend currently can only load certificates from
             * OS cert store, here we don't load any cert so the SSL socket
             * will create & use a self-signed cert.
             */
            PJ_UNUSED_ARG(ca_file);
            PJ_UNUSED_ARG(cert_file);
            PJ_UNUSED_ARG(privkey_file);
            PJ_UNUSED_ARG(privkey_pass);
            PJ_UNUSED_ARG(cert);
#endif
            test_srv->ssl_srv_sock = ssock_serv;

            status = pj_ssl_sock_start_accept(ssock_serv, pool, &turn_bound_addr, 
                                             pj_sockaddr_get_len(&turn_bound_addr));

            /* Can only get local address after start_accept() */
            if (pj_ssl_sock_get_info(ssock_serv, &ssock_info)==PJ_SUCCESS) {
                test_srv->turn_server_port = 
                            pj_sockaddr_get_port(&ssock_info.local_addr);
            }

        }
#endif
        if (status != PJ_SUCCESS) {
            destroy_test_server(test_srv);
            RETURN_ERROR(status);
        }

        if (test_srv->dns_server && (flags & CREATE_TURN_SERVER_DNS_SRV)) {
            pj_str_t res_name, target;
            pj_dns_parsed_rr rr;

            /* Add DNS entries:
             *  _turn._udp.domain 60 IN SRV 0 0 PORT turn.domain.
             *  turn.domain IN A 127.0.0.1
             */
            switch (tp_type) {
            case PJ_TURN_TP_TCP:
                pj_ansi_snprintf(strbuf, sizeof(strbuf),
                                 "_turn._tcp.%s", domain);
                break;
            case PJ_TURN_TP_TLS:
                pj_ansi_snprintf(strbuf, sizeof(strbuf),
                                 "_turns._tcp.%s", domain);
                break;
            default:
                pj_ansi_snprintf(strbuf, sizeof(strbuf),
                                 "_turn._udp.%s", domain);
                
            }
            pj_strdup2(pool, &res_name, strbuf);
            pj_ansi_snprintf(strbuf, sizeof(strbuf),
                             "turn.%s", domain);
            pj_strdup2(pool, &target, strbuf);
            pj_dns_init_srv_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 0, 0, 
                               test_srv->turn_server_port, &target);
            pj_dns_server_add_rec(test_srv->dns_server, 1, &rr);

            res_name = target;
            
            if (use_ipv6) {             
                pj_dns_init_aaaa_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 
                                    &hostip.ipv6.sin6_addr);
            } else {            
                pj_dns_init_a_rr(&rr, &res_name, PJ_DNS_CLASS_IN, 60, 
                                 &hostip.ipv4.sin_addr);
            }
            pj_dns_server_add_rec(test_srv->dns_server, 1, &rr);
        }
    }

    *p_test_srv = test_srv;
    return PJ_SUCCESS;
}

void destroy_test_server(test_server *test_srv)
{
    unsigned i;

    PJ_ASSERT_ON_FAIL(test_srv, return);

    for (i=0; i<test_srv->turn_alloc_cnt; ++i) {
        pj_activesock_close(test_srv->turn_alloc[i].sock);
        pj_pool_release(test_srv->turn_alloc[i].pool);
    }
    test_srv->turn_alloc_cnt = 0;

    if (test_srv->turn_sock) {
        pj_activesock_close(test_srv->turn_sock);
        test_srv->turn_sock = NULL;
    }

    if (test_srv->cl_turn_sock) {
        pj_activesock_close(test_srv->cl_turn_sock);
        test_srv->cl_turn_sock = NULL;
    }

    if (test_srv->data_conn_sock) {
        pj_activesock_close(test_srv->data_conn_sock);
        test_srv->data_conn_sock = NULL;
    }

#if USE_TLS
    if (test_srv->ssl_srv_sock) {
        pj_ssl_sock_close(test_srv->ssl_srv_sock);
        test_srv->ssl_srv_sock = NULL;
    }
    if (test_srv->ssl_cl_sock) {
        pj_ssl_sock_close(test_srv->ssl_cl_sock);
        test_srv->ssl_cl_sock = NULL;
    }
#endif

    if (test_srv->stun_sock) {
        pj_activesock_close(test_srv->stun_sock);
        test_srv->stun_sock = NULL;
    }

    if (test_srv->dns_server) {
        pj_dns_server_destroy(test_srv->dns_server);
        test_srv->dns_server = NULL;
    }

    pj_pool_safe_release(&test_srv->pool);
}

static pj_bool_t stun_on_data_recvfrom(pj_activesock_t *asock,
                                       void *data,
                                       pj_size_t size,
                                       const pj_sockaddr_t *src_addr,
                                       int addr_len,
                                       pj_status_t status)
{
    test_server *test_srv;
    pj_stun_msg *req, *resp = NULL;
    pj_pool_t *pool;
    pj_ssize_t len;

    if (status != PJ_SUCCESS)
        return PJ_TRUE;

    test_srv = (test_server*) pj_activesock_get_user_data(asock);
    if (test_srv->stun_no_respond)
        return PJ_TRUE;

    pool = pj_pool_create(test_srv->stun_cfg->pf, NULL, 512, 512, NULL);

    status = pj_stun_msg_decode(pool, (pj_uint8_t*)data, size, 
                                PJ_STUN_IS_DATAGRAM | PJ_STUN_CHECK_PACKET, 
                                &req, NULL, NULL);
    if (status != PJ_SUCCESS)
        goto on_return;

    if (req->hdr.type != PJ_STUN_BINDING_REQUEST) {
        pj_stun_msg_create_response(pool, req, PJ_STUN_SC_BAD_REQUEST, 
                                    NULL, &resp);
        goto send_pkt;
    }

    status = pj_stun_msg_create_response(pool, req, 0, NULL, &resp);
    if (status != PJ_SUCCESS)
        goto on_return;

    pj_stun_msg_add_sockaddr_attr(pool, resp, PJ_STUN_ATTR_XOR_MAPPED_ADDR,
                                  PJ_TRUE, src_addr, addr_len);

send_pkt:
    status = pj_stun_msg_encode(resp, (pj_uint8_t*)data, MAX_STUN_PKT, 
                                0, NULL, &size);
    if (status != PJ_SUCCESS)
        goto on_return;

    len = size;
    status = pj_activesock_sendto(asock, &test_srv->send_key, data, &len,
                                  0, src_addr, addr_len);

on_return:
    pj_pool_release(pool);
    return PJ_TRUE;
}


static pj_stun_msg* create_success_response(test_server *test_srv,
                                            turn_allocation *alloc,
                                            pj_stun_msg *req,
                                            pj_pool_t *pool,
                                            unsigned lifetime,
                                            pj_str_t *auth_key)
{
    pj_stun_msg *resp;
    pj_str_t tmp;
    pj_status_t status;

    /* Create response */
    status = pj_stun_msg_create_response(pool, req, 0, NULL, &resp);
    if (status != PJ_SUCCESS) {
        return NULL;
    }
    /* Add TURN_NONCE */
    pj_stun_msg_add_string_attr(pool, resp, PJ_STUN_ATTR_NONCE, pj_cstr(&tmp, TURN_NONCE));
    /* Add LIFETIME */
    pj_stun_msg_add_uint_attr(pool, resp, PJ_STUN_ATTR_LIFETIME, lifetime);
    if (lifetime != 0) {
        /* Add XOR-RELAYED-ADDRESS */
        pj_stun_msg_add_sockaddr_attr(pool, resp, PJ_STUN_ATTR_XOR_RELAYED_ADDR, PJ_TRUE, &alloc->alloc_addr,
                                      pj_sockaddr_get_len(&alloc->alloc_addr));
        /* Add XOR-MAPPED-ADDRESS */
        pj_stun_msg_add_sockaddr_attr(pool, resp, PJ_STUN_ATTR_XOR_MAPPED_ADDR, PJ_TRUE, &alloc->client_addr,
                                      pj_sockaddr_get_len(&alloc->client_addr));
    }

    /* Add blank MESSAGE-INTEGRITY */
    pj_stun_msg_add_msgint_attr(pool, resp);

    /* Set auth key */
    pj_stun_create_key(pool, auth_key, &test_srv->domain, &test_srv->username,
                       PJ_STUN_PASSWD_PLAIN, &test_srv->passwd);

    return resp;
}

#if PJ_HAS_TCP
static pj_bool_t turn_tcp_on_data_read(pj_activesock_t *asock,
                                       void *data,
                                       pj_size_t size,
                                       pj_status_t status,
                                       pj_size_t *remainder)
{
    test_server *test_srv = (test_server *)pj_activesock_get_user_data(asock);

    PJ_UNUSED_ARG(remainder);

    /* The connection is closed or broken: drop it, or a stuck EOF keeps
     * the ioqueue busy
     */
    if (status != PJ_SUCCESS) {
        if (asock == test_srv->cl_turn_sock)
            test_srv->cl_turn_sock = NULL;
        pj_activesock_close(asock);
        return PJ_FALSE;
    }

    return turn_on_data_read(test_srv, data, size, &test_srv->remote_addr, 
                            sizeof(test_srv->remote_addr), status);
}

/* Answer ConnectionBind on the data connection: accept it when
 * turn_accept_conn_bind is set, reject it with 400 otherwise. With
 * turn_stale_conn_bind, answer the first one with 438 and a new nonce,
 * and leave the retry unanswered.
 */
static pj_bool_t turn_dataconn_on_data_read(pj_activesock_t *asock,
                                            void *data,
                                            pj_size_t size,
                                            pj_status_t status,
                                            pj_size_t *remainder)
{
    test_server *test_srv = (test_server *)pj_activesock_get_user_data(asock);
    pj_pool_t *pool;
    pj_stun_msg *req, *resp = NULL;
    pj_str_t auth_key, *key = NULL;
    pj_ssize_t len;

    PJ_UNUSED_ARG(remainder);

    if (status != PJ_SUCCESS) {
        pj_activesock_close(asock);
        test_srv->data_conn_sock = NULL;
        return PJ_FALSE;
    }

    pool = pj_pool_create(test_srv->stun_cfg->pf, NULL, 512, 512, NULL);

    status = pj_stun_msg_decode(pool, (pj_uint8_t*)data, size,
                                PJ_STUN_CHECK_PACKET |
                                    PJ_STUN_NO_FINGERPRINT_CHECK,
                                &req, NULL, NULL);
    if (status == PJ_SUCCESS && PJ_STUN_IS_REQUEST(req->hdr.type)) {
        test_srv->turn_stat.rx_conn_bind_cnt++;

        if (test_srv->turn_stale_conn_bind) {
            pj_str_t tmp;

            if (test_srv->turn_stat.rx_conn_bind_cnt == 1) {
                pj_stun_msg_create_response(pool, req,
                                            PJ_STUN_SC_STALE_NONCE, NULL,
                                            &resp);
                pj_stun_msg_add_string_attr(pool, resp, PJ_STUN_ATTR_NONCE,
                                            pj_cstr(&tmp, "newnonce"));
            }
        } else if (test_srv->turn_accept_conn_bind) {
            pj_str_t tmp;

            pj_stun_msg_create_response(pool, req, 0, NULL, &resp);
            pj_stun_msg_add_string_attr(pool, resp, PJ_STUN_ATTR_NONCE,
                                        pj_cstr(&tmp, TURN_NONCE));
            pj_stun_msg_add_msgint_attr(pool, resp);
            pj_stun_create_key(pool, &auth_key, &test_srv->domain,
                               &test_srv->username, PJ_STUN_PASSWD_PLAIN,
                               &test_srv->passwd);
            key = &auth_key;
        } else {
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_BAD_REQUEST,
                                        NULL, &resp);
        }
    }

    if (resp &&
        pj_stun_msg_encode(resp, (pj_uint8_t*)data, MAX_STUN_PKT, 0,
                           key, &size) == PJ_SUCCESS)
    {
        len = size;
        pj_activesock_send(asock, &test_srv->data_conn_send_key, data,
                           &len, 0);
    }

    pj_pool_release(pool);
    return PJ_TRUE;
}
#endif

#if USE_TLS
static pj_bool_t turn_tls_on_data_read(pj_ssl_sock_t *ssl_sock,
                                       void *data,
                                       pj_size_t size,
                                       pj_status_t status,
                                       pj_size_t *remainder)
{
    test_server *test_srv = (test_server *)pj_ssl_sock_get_user_data(ssl_sock);

    PJ_UNUSED_ARG(remainder);

    if (status != PJ_SUCCESS) {
        if (ssl_sock == test_srv->ssl_cl_sock)
            test_srv->ssl_cl_sock = NULL;
        pj_ssl_sock_close(ssl_sock);
        return PJ_FALSE;
    }

    return turn_on_data_read(test_srv, data, size, 
                             &test_srv->remote_addr, 
                             sizeof(test_srv->remote_addr), 
                             status);
}
#endif

static pj_bool_t turn_udp_on_data_recvfrom(pj_activesock_t *asock,
                                           void *data,
                                           pj_size_t size,
                                           const pj_sockaddr_t *src_addr,
                                           int addr_len,
                                           pj_status_t status)
{
    test_server *test_srv;
    test_srv = (test_server*) pj_activesock_get_user_data(asock);
    return turn_on_data_read(test_srv, data, size, src_addr, addr_len, status);
}

static pj_bool_t turn_on_data_read(test_server *test_srv,
                                   void *data,
                                   pj_size_t size,
                                   const pj_sockaddr_t *src_addr,
                                   int addr_len,
                                   pj_status_t status)
{
    
    pj_pool_t *pool;
    turn_allocation *alloc;
    pj_stun_msg *req, *resp = NULL;
    pj_str_t auth_key = { NULL, 0 };
    char client_info[PJ_INET6_ADDRSTRLEN+10];
    unsigned i;
    pj_ssize_t len;
    pj_bool_t use_ipv6 = PJ_FALSE;

    if (status != PJ_SUCCESS)
        return PJ_TRUE;

    pj_sockaddr_print(src_addr, client_info, sizeof(client_info), 3);
    
    use_ipv6 = test_srv->flags & SERVER_IPV6;
    pool = pj_pool_create(test_srv->stun_cfg->pf, NULL, 512, 512, NULL);

    /* Find the client */
    for (i=0; i<test_srv->turn_alloc_cnt; i++) {
        if (pj_sockaddr_cmp(&test_srv->turn_alloc[i].client_addr, src_addr)==0)
            break;
    }

    if (pj_stun_msg_check((pj_uint8_t*)data, size, 
                          PJ_STUN_NO_FINGERPRINT_CHECK)!=PJ_SUCCESS)  
{
        /* Not STUN message, this probably is a ChannelData */
        pj_turn_channel_data cd;
        const pj_turn_channel_data *pcd = (const pj_turn_channel_data*)data;
        char peer_info[PJ_INET6_ADDRSTRLEN];
        pj_ssize_t sent;
        unsigned j;

        if (i==test_srv->turn_alloc_cnt) {
            /* Invalid data */
            PJ_LOG(1,(THIS_FILE, 
                      "TURN Server received strayed data"));
            goto on_return;
        }

        alloc = &test_srv->turn_alloc[i];

        cd.ch_number = pj_ntohs(pcd->ch_number);
        cd.length = pj_ntohs(pcd->length);

        /* For UDP check the packet length */
        if (size < cd.length+sizeof(cd)) {
            PJ_LOG(1,(THIS_FILE, 
                      "TURN Server: ChannelData discarded: UDP size error"));
            goto on_return;
        }

        /* Lookup peer */
        for (j=0; j<alloc->perm_cnt; ++j) {
            if (alloc->chnum[j] == cd.ch_number)
                break;
        }

        if (j==alloc->perm_cnt) {
            PJ_LOG(1,(THIS_FILE, 
                      "TURN Server: ChannelData discarded: invalid channel number"));
            goto on_return;
        }

        /* Relay the data to peer */
        pj_sockaddr_print(&alloc->perm[j], peer_info, sizeof(peer_info), 3);
        PJ_LOG(5,(THIS_FILE, "Relaying %d bytes data from client %s to peer %s",
                              cd.length, client_info, peer_info));
        sent = cd.length;
        pj_activesock_sendto(alloc->sock, &alloc->send_key,
                             pcd+1, &sent, 0,
                             &alloc->perm[j],
                             pj_sockaddr_get_len(&alloc->perm[j]));

        /* Feed one piece of the split ChannelData per relayed packet, so
         * that each piece arrives in a read of its own.
         */
        if (test_srv->turn_split_pad_on_data) {
            pj_turn_tp_type tp_type = get_turn_tp_type(test_srv->flags);
            pj_uint8_t *buf = test_srv->pad_buf;
            pj_ssize_t buf_len;

            if (++test_srv->turn_split_pad_step == 1) {
                /* Channel 0x4000 with five bytes of payload, so the padded
                 * message is twelve bytes: send all but its padding.
                 */
                buf[0] = 0x40; buf[1] = 0x00;
                buf[2] = 0x00; buf[3] = 0x05;
                buf[4] = 'h';  buf[5] = 'e';  buf[6] = 'l';
                buf[7] = 'l';  buf[8] = 'o';
                buf_len = 9;
            } else {
                /* The padding, with a complete ChannelData behind it. */
                pj_bzero(buf, 3);
                buf[3] = 0x40; buf[4] = 0x00;
                buf[5] = 0x00; buf[6] = 0x04;
                buf[7] = 't';  buf[8] = 'e';  buf[9] = 's';  buf[10] = 't';
                buf_len = 11;
                test_srv->turn_split_pad_on_data = PJ_FALSE;
            }

            if (tp_type == PJ_TURN_TP_TCP) {
                pj_activesock_send(test_srv->cl_turn_sock,
                                   &test_srv->send_key2, buf, &buf_len, 0);
            }
#if USE_TLS
            else if (tp_type == PJ_TURN_TP_TLS) {
                pj_ssl_sock_send(test_srv->ssl_cl_sock,
                                 &test_srv->send_key2, buf, &buf_len, 0);
            }
#endif
        }

        /* Announce a ChannelData larger than the client's read buffer. */
        if (test_srv->turn_oversized_on_data) {
            pj_turn_tp_type tp_type = get_turn_tp_type(test_srv->flags);
            pj_uint8_t *buf = test_srv->oversized_buf;
            pj_ssize_t buf_len = 4;

            test_srv->turn_oversized_on_data = PJ_FALSE;

            buf[0] = 0x40; buf[1] = 0x00;
            buf[2] = (pj_uint8_t)(PJ_TURN_MAX_PKT_LEN >> 8);
            buf[3] = (pj_uint8_t)(PJ_TURN_MAX_PKT_LEN & 0xFF);

            if (tp_type == PJ_TURN_TP_TCP) {
                pj_activesock_send(test_srv->cl_turn_sock,
                                   &test_srv->send_key2, buf, &buf_len, 0);
            }
#if USE_TLS
            else if (tp_type == PJ_TURN_TP_TLS) {
                pj_ssl_sock_send(test_srv->ssl_cl_sock,
                                 &test_srv->send_key2, buf, &buf_len, 0);
            }
#endif
        }

        /* Done */
        goto on_return;
    }

    status = pj_stun_msg_decode(pool, (pj_uint8_t*)data, size, 
                                PJ_STUN_IS_DATAGRAM | PJ_STUN_CHECK_PACKET |
                                    PJ_STUN_NO_FINGERPRINT_CHECK, 
                                &req, NULL, NULL);
    if (status != PJ_SUCCESS) {
        char errmsg[PJ_ERR_MSG_SIZE];
        pj_strerror(status, errmsg, sizeof(errmsg));
        PJ_LOG(1,("", "STUN message decode error from client %s: %s", client_info, errmsg));
        goto on_return;
    }

    if (i==test_srv->turn_alloc_cnt) {
        /* New client */
        //pj_str_t ip_addr;
        pj_stun_username_attr *uname;
        pj_activesock_cb alloc_sock_cb;
        ///turn_allocation *alloc;

        /* Must be Allocate request */
        if (req->hdr.type != PJ_STUN_ALLOCATE_REQUEST) {
            PJ_LOG(1,(THIS_FILE, "Invalid %s %s from client %s",
                      pj_stun_get_method_name(req->hdr.type),
                      pj_stun_get_class_name(req->hdr.type),
                      client_info));

            if (PJ_STUN_IS_REQUEST(req->hdr.type))
                pj_stun_msg_create_response(pool, req, PJ_STUN_SC_BAD_REQUEST, NULL, &resp);
            goto send_pkt;
        }

        test_srv->turn_stat.rx_allocate_cnt++;

        /* Skip if we're not responding to Allocate request */
        if (!test_srv->turn_respond_allocate)
            return PJ_TRUE;

        /* Check if we have too many clients */
        if (test_srv->turn_alloc_cnt == MAX_TURN_ALLOC) {
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_INSUFFICIENT_CAPACITY, NULL, &resp);
            goto send_pkt;
        }

        /* Get USERNAME attribute */
        uname = (pj_stun_username_attr*)
                pj_stun_msg_find_attr(req, PJ_STUN_ATTR_USERNAME, 0);

        /* Reject if it doesn't have MESSAGE-INTEGRITY or USERNAME attributes or
         * the user is incorrect
         */
        if (pj_stun_msg_find_attr(req, PJ_STUN_ATTR_MESSAGE_INTEGRITY, 0) == NULL ||
            uname==NULL || pj_stricmp2(&uname->value, TURN_USERNAME) != 0) 
        {
            pj_str_t tmp;

            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_UNAUTHORIZED, NULL, &resp);
            pj_stun_msg_add_string_attr(pool, resp, PJ_STUN_ATTR_REALM, &test_srv->domain);
            pj_stun_msg_add_string_attr(pool, resp, PJ_STUN_ATTR_NONCE, pj_cstr(&tmp, TURN_NONCE));
            goto send_pkt;
        }

        pj_bzero(&alloc_sock_cb, sizeof(alloc_sock_cb));
        alloc_sock_cb.on_data_recvfrom = &alloc_on_data_recvfrom;

        /* Create allocation */
        alloc = &test_srv->turn_alloc[test_srv->turn_alloc_cnt];
        alloc->perm_cnt = 0;
        alloc->test_srv = test_srv;
        pj_memcpy(&alloc->client_addr, src_addr, addr_len);
        pj_ioqueue_op_key_init(&alloc->send_key, sizeof(alloc->send_key));

        alloc->pool = pj_pool_create(test_srv->stun_cfg->pf, "alloc", 512, 512, NULL);

        /* Create relay socket */       
        pj_sockaddr_init(GET_AF(use_ipv6), &alloc->alloc_addr, NULL, 0);
        if (use_ipv6) {
            /* pj_gethostip() may return IPv6 link-local and will cause EINVAL
             * error, so let's just hardcode it.
             */
            pj_sockaddr_init(pj_AF_INET6(), &alloc->alloc_addr, NULL, 0);
            alloc->alloc_addr.ipv6.sin6_addr.s6_addr[15] = 1;
        } else {
            status = pj_gethostip(GET_AF(use_ipv6), &alloc->alloc_addr);
            if (status != PJ_SUCCESS) {
                pj_pool_release(alloc->pool);
                pj_stun_msg_create_response(pool, req, PJ_STUN_SC_SERVER_ERROR,
                                            NULL, &resp);
                goto send_pkt;
            }
        }

        status = pj_activesock_create_udp(alloc->pool, &alloc->alloc_addr, NULL, 
                                          test_srv->stun_cfg->ioqueue,
                                          &alloc_sock_cb, alloc, 
                                          &alloc->sock, &alloc->alloc_addr);
        if (status != PJ_SUCCESS) {
            pj_pool_release(alloc->pool);
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_SERVER_ERROR, NULL, &resp);
            goto send_pkt;
        }
        //pj_sockaddr_set_str_addr(pj_AF_INET(), &alloc->alloc_addr, &ip_addr);

        pj_activesock_set_user_data(alloc->sock, alloc);

        status = pj_activesock_start_recvfrom(alloc->sock, alloc->pool, 1500, 0);
        if (status != PJ_SUCCESS) {
            pj_activesock_close(alloc->sock);
            pj_pool_release(alloc->pool);
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_SERVER_ERROR, NULL, &resp);
            goto send_pkt;
        }

        /* Create Data indication */
        status = pj_stun_msg_create(alloc->pool, PJ_STUN_DATA_INDICATION,
                                    PJ_STUN_MAGIC, NULL, &alloc->data_ind);
        if (status != PJ_SUCCESS) {
            pj_activesock_close(alloc->sock);
            pj_pool_release(alloc->pool);
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_SERVER_ERROR, NULL, &resp);
            goto send_pkt;
        }
        pj_stun_msg_add_sockaddr_attr(alloc->pool, alloc->data_ind, 
                                      PJ_STUN_ATTR_XOR_PEER_ADDR, PJ_TRUE,
                                      &alloc->alloc_addr,
                                      pj_sockaddr_get_len(&alloc->alloc_addr));
        pj_stun_msg_add_binary_attr(alloc->pool, alloc->data_ind,
                                    PJ_STUN_ATTR_DATA, (pj_uint8_t*)"", 1);

        /* Create response */
        resp = create_success_response(test_srv, alloc, req, pool, 600, &auth_key);
        if (resp == NULL) {
            pj_activesock_close(alloc->sock);
            pj_pool_release(alloc->pool);
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_SERVER_ERROR, NULL, &resp);
            goto send_pkt;
        }

        ++test_srv->turn_alloc_cnt;

    } else {
        alloc = &test_srv->turn_alloc[i];

        if (req->hdr.type == PJ_STUN_ALLOCATE_REQUEST) {

            test_srv->turn_stat.rx_allocate_cnt++;

            /* Skip if we're not responding to Allocate request */
            if (!test_srv->turn_respond_allocate)
                return PJ_TRUE;

            resp = create_success_response(test_srv, alloc, req, pool, 0, &auth_key);

        } else if (req->hdr.type == PJ_STUN_REFRESH_REQUEST) {
            pj_stun_lifetime_attr *lf_attr;

            test_srv->turn_stat.rx_refresh_cnt++;

            /* Skip if we're not responding to Refresh request */
            if (!test_srv->turn_respond_refresh)
                return PJ_TRUE;

            lf_attr = (pj_stun_lifetime_attr*)
                      pj_stun_msg_find_attr(req, PJ_STUN_ATTR_LIFETIME, 0);
            if (lf_attr && lf_attr->value != 0) {
                resp = create_success_response(test_srv, alloc, req, pool, 600, &auth_key);
                pj_array_erase(test_srv->turn_alloc, sizeof(test_srv->turn_alloc[0]),
                               test_srv->turn_alloc_cnt, i);
                --test_srv->turn_alloc_cnt;
            } else
                resp = create_success_response(test_srv, alloc, req, pool, 0, &auth_key);
        } else if (req->hdr.type == PJ_STUN_CREATE_PERM_REQUEST) {
            for (i=0; i<req->attr_count; ++i) {
                if (req->attr[i]->type == PJ_STUN_ATTR_XOR_PEER_ADDR) {
                    pj_stun_xor_peer_addr_attr *pa = (pj_stun_xor_peer_addr_attr*)req->attr[i];
                    unsigned j;

                    for (j=0; j<alloc->perm_cnt; ++j) {
                        if (pj_sockaddr_cmp(&alloc->perm[j], &pa->sockaddr)==0)
                            break;
                    }

                    if (j==alloc->perm_cnt && alloc->perm_cnt < MAX_TURN_PERM) {
                        char peer_info[PJ_INET6_ADDRSTRLEN];
                        pj_sockaddr_print(&pa->sockaddr, peer_info, sizeof(peer_info), 3);

                        pj_sockaddr_cp(&alloc->perm[alloc->perm_cnt], &pa->sockaddr);
                        ++alloc->perm_cnt;

                        PJ_LOG(5,("", "Permission %s added to client %s, perm_cnt=%d", 
                                      peer_info, client_info, alloc->perm_cnt));
                    }

                }
            }
            resp = create_success_response(test_srv, alloc, req, pool, 0, &auth_key);
        } else if (req->hdr.type == PJ_STUN_SEND_INDICATION) {
            pj_stun_xor_peer_addr_attr *pa;
            pj_stun_data_attr *da;

            test_srv->turn_stat.rx_send_ind_cnt++;

            pa = (pj_stun_xor_peer_addr_attr*)
                 pj_stun_msg_find_attr(req, PJ_STUN_ATTR_XOR_PEER_ADDR, 0);
            da = (pj_stun_data_attr*)
                 pj_stun_msg_find_attr(req, PJ_STUN_ATTR_DATA, 0);
            if (pa && da) {
                unsigned j;
                char peer_info[PJ_INET6_ADDRSTRLEN];
                pj_ssize_t sent;

                pj_sockaddr_print(&pa->sockaddr, peer_info, sizeof(peer_info), 3);

                for (j=0; j<alloc->perm_cnt; ++j) {
                    if (pj_sockaddr_cmp(&alloc->perm[j], &pa->sockaddr)==0)
                        break;
                }

                if (j==alloc->perm_cnt) {
                    PJ_LOG(5,("", "SendIndication to %s is rejected (no permission)", 
                                  peer_info));
                } else {
                    PJ_LOG(5,(THIS_FILE, "Relaying %d bytes data from client %s to peer %s, "
                                         "perm_cnt=%d", 
                              da->length, client_info, peer_info, alloc->perm_cnt));

                    sent = da->length;
                    pj_activesock_sendto(alloc->sock, &alloc->send_key,
                                         da->data, &sent, 0,
                                         &pa->sockaddr,
                                         pj_sockaddr_get_len(&pa->sockaddr));
                }
            } else {
                PJ_LOG(1,(THIS_FILE, "Invalid Send Indication from %s", client_info));
            }
        } else if (req->hdr.type == PJ_STUN_CHANNEL_BIND_REQUEST) {
            pj_stun_xor_peer_addr_attr *pa;
            pj_stun_channel_number_attr *cna;
            unsigned j, cn;

            pa = (pj_stun_xor_peer_addr_attr*)
                 pj_stun_msg_find_attr(req, PJ_STUN_ATTR_XOR_PEER_ADDR, 0);
            cna = (pj_stun_channel_number_attr*)
                 pj_stun_msg_find_attr(req, PJ_STUN_ATTR_CHANNEL_NUMBER, 0);
            cn = PJ_STUN_GET_CH_NB(cna->value);

            resp = create_success_response(test_srv, alloc, req, pool, 0, &auth_key);

            for (j=0; j<alloc->perm_cnt; ++j) {
                if (pj_sockaddr_cmp(&alloc->perm[j], &pa->sockaddr)==0)
                    break;
            }

            if (j==alloc->perm_cnt) {
                if (alloc->perm_cnt==MAX_TURN_PERM) {
                    pj_stun_msg_create_response(pool, req, PJ_STUN_SC_INSUFFICIENT_CAPACITY, NULL, &resp);
                    goto send_pkt;
                }
                pj_sockaddr_cp(&alloc->perm[j], &pa->sockaddr);
                ++alloc->perm_cnt;
            }
            alloc->chnum[j] = cn;

            resp = create_success_response(test_srv, alloc, req, pool, 0, &auth_key);

        } else if (req->hdr.type == PJ_STUN_CONNECT_REQUEST &&
                   test_srv->turn_respond_connect)
        {
            pj_str_t tmp;

            pj_stun_msg_create_response(pool, req, 0, NULL, &resp);
            pj_stun_msg_add_string_attr(pool, resp, PJ_STUN_ATTR_NONCE,
                                        pj_cstr(&tmp, TURN_NONCE));
            pj_stun_msg_add_uint_attr(pool, resp, PJ_STUN_ATTR_CONNECTION_ID,
                                      1);
            pj_stun_msg_add_msgint_attr(pool, resp);
            pj_stun_create_key(pool, &auth_key, &test_srv->domain,
                               &test_srv->username, PJ_STUN_PASSWD_PLAIN,
                               &test_srv->passwd);

        } else if (PJ_STUN_IS_REQUEST(req->hdr.type)) {
            pj_stun_msg_create_response(pool, req, PJ_STUN_SC_BAD_REQUEST, NULL, &resp);
        }
    }


send_pkt:
    if (resp) {
        pj_turn_tp_type tp_type = get_turn_tp_type(test_srv->flags);
        pj_stun_lifetime_attr *lf_attr;
        pj_bool_t send_extra = PJ_FALSE;

        status = pj_stun_msg_encode(resp, (pj_uint8_t*)data, MAX_STUN_PKT, 
                                    0, &auth_key, &size);
        if (status != PJ_SUCCESS)
            goto on_return;

        lf_attr = (pj_stun_lifetime_attr*)
                  pj_stun_msg_find_attr(resp, PJ_STUN_ATTR_LIFETIME, 0);

        /* Append a ChannelData packet to the deallocation response, so that
         * the client processes both in a single read.
         */
        if (test_srv->turn_append_data_on_dealloc && lf_attr &&
            lf_attr->value == 0 && size + 8 <= MAX_STUN_PKT &&
            PJ_STUN_IS_SUCCESS_RESPONSE(resp->hdr.type) &&
            PJ_STUN_GET_METHOD(resp->hdr.type) == PJ_STUN_REFRESH_METHOD)
        {
            pj_uint8_t *p = (pj_uint8_t*)data + size;

            /* ChannelData, channel number 0x4000, 4 bytes of payload */
            p[0] = 0x40; p[1] = 0x00;
            p[2] = 0x00; p[3] = 0x04;
            p[4] = 't';  p[5] = 'e';  p[6] = 's';  p[7] = 't';
            size += 8;
        }

        /* Append two ChannelData packets to the ChannelBind response, so
         * that the client processes the binding and both packets in a single
         * read. In split mode only the first one is appended, and the second
         * is sent on its own below.
         */
        if (test_srv->turn_append_data_on_chbind && size + 16 <= MAX_STUN_PKT &&
            PJ_STUN_IS_SUCCESS_RESPONSE(resp->hdr.type) &&
            PJ_STUN_GET_METHOD(resp->hdr.type) == PJ_STUN_CHANNEL_BIND_METHOD)
        {
            unsigned cnt = test_srv->turn_split_data_on_chbind? 1 : 2;
            pj_uint8_t *p = (pj_uint8_t*)data + size;
            unsigned j;

            for (j=0; j<cnt; ++j) {
                p[0] = 0x40; p[1] = 0x00;
                p[2] = 0x00; p[3] = 0x04;
                p[4] = 't';  p[5] = 'e';  p[6] = 's';  p[7] = 't';
                p += 8;
            }
            size += cnt * 8;
            send_extra = test_srv->turn_split_data_on_chbind;
        }

        len = size;
        switch (tp_type) {
        case PJ_TURN_TP_TCP:
            status = pj_activesock_send(test_srv->cl_turn_sock, 
                                        &test_srv->send_key, data, &len, 0);
            break;
#if USE_TLS
        case PJ_TURN_TP_TLS:
            status = pj_ssl_sock_send(test_srv->ssl_cl_sock, 
                                      &test_srv->send_key, data, &len, 0);
            break;
#endif
        default:
            status = pj_activesock_sendto(test_srv->turn_sock, 
                                          &test_srv->send_key, data, 
                                          &len, 0, src_addr, addr_len);     
        }

        /* Send the second ChannelData on its own. It needs its own buffer and
         * operation key, as the send above may still be pending, which is why
         * PJ_EPENDING counts as sent here too.
         */
        if ((status == PJ_SUCCESS || status == PJ_EPENDING) && send_extra) {
            pj_uint8_t *cd = test_srv->extra_data;
            pj_ssize_t cd_len = sizeof(test_srv->extra_data);

            cd[0] = 0x40; cd[1] = 0x00;
            cd[2] = 0x00; cd[3] = 0x04;
            cd[4] = 't';  cd[5] = 'e';  cd[6] = 's';  cd[7] = 't';

            if (tp_type == PJ_TURN_TP_TCP) {
                pj_activesock_send(test_srv->cl_turn_sock,
                                   &test_srv->send_key2, cd, &cd_len, 0);
            }
#if USE_TLS
            else if (tp_type == PJ_TURN_TP_TLS) {
                pj_ssl_sock_send(test_srv->ssl_cl_sock,
                                 &test_srv->send_key2, cd, &cd_len, 0);
            }
#endif
        }
    }

on_return:
    pj_pool_release(pool);
    return PJ_TRUE;
}

#if PJ_HAS_TCP
static pj_bool_t turn_tcp_on_accept_complete(pj_activesock_t *asock,
                                             pj_sock_t newsock,
                                             const pj_sockaddr_t *src_addr,
                                             int src_addr_len,
                                             pj_status_t status)
{
    pj_status_t sstatus;
    pj_activesock_cb asock_cb;
    test_server *test_srv = (test_server *) pj_activesock_get_user_data(asock);
    
    PJ_UNUSED_ARG(src_addr_len);

    if (status != PJ_SUCCESS && status != PJ_EPENDING) {
        return PJ_FALSE;
    }

    /* A second connection is the client's data connection (RFC 6062) */
    if (test_srv->cl_turn_sock && test_srv->turn_respond_connect &&
        !test_srv->data_conn_sock)
    {
        pj_bzero(&asock_cb, sizeof(asock_cb));
        asock_cb.on_data_read = &turn_dataconn_on_data_read;

        sstatus = pj_activesock_create(test_srv->pool, newsock,
                                       pj_SOCK_STREAM(), NULL,
                                       test_srv->stun_cfg->ioqueue,
                                       &asock_cb, test_srv,
                                       &test_srv->data_conn_sock);
        if (sstatus != PJ_SUCCESS) {
            pj_sock_close(newsock);
            return PJ_TRUE;
        }

        pj_ioqueue_op_key_init(&test_srv->data_conn_send_key,
                               sizeof(test_srv->data_conn_send_key));
        pj_activesock_start_read(test_srv->data_conn_sock, test_srv->pool,
                                 MAX_STUN_PKT, 0);
        return PJ_TRUE;
    }

    pj_sockaddr_cp(&test_srv->remote_addr, src_addr);
    pj_bzero(&asock_cb, sizeof(asock_cb));
    asock_cb.on_data_read = &turn_tcp_on_data_read;

    sstatus = pj_activesock_create(test_srv->pool, newsock, pj_SOCK_STREAM(),
                                   NULL, test_srv->stun_cfg->ioqueue,
                                   &asock_cb, test_srv, 
                                   &test_srv->cl_turn_sock);
    if (sstatus != PJ_SUCCESS) {        
        goto on_exit;
    }

    sstatus = pj_activesock_start_read(test_srv->cl_turn_sock, 
                                       test_srv->pool, MAX_STUN_PKT, 0);
    if (sstatus != PJ_SUCCESS) {
        goto on_exit;
    }

    pj_ioqueue_op_key_init(&test_srv->send_key, sizeof(test_srv->send_key));

    return PJ_TRUE;

on_exit:
    if (test_srv->cl_turn_sock) {
        pj_activesock_close(test_srv->cl_turn_sock);
        test_srv->cl_turn_sock = NULL;
    } else {
        pj_sock_close(newsock);
    }

    return PJ_FALSE;

}
#endif  /* PJ_HAS_TCP */

#if USE_TLS
static pj_bool_t turn_tls_on_accept_complete2(pj_ssl_sock_t *ssock,
                                              pj_ssl_sock_t *newsock,
                                              const pj_sockaddr_t *src_addr,
                                              int src_addr_len,
                                              pj_status_t status)
{
    pj_status_t sstatus;
    test_server *test_srv = (test_server *) pj_ssl_sock_get_user_data(ssock);

    PJ_UNUSED_ARG(src_addr_len);

    if (status != PJ_SUCCESS && status != PJ_EPENDING) {
        return PJ_FALSE;
    }

    pj_ssl_sock_set_user_data(newsock, test_srv);
    pj_sockaddr_cp(&test_srv->remote_addr, src_addr);
    test_srv->ssl_cl_sock = newsock;

    sstatus = pj_ssl_sock_start_read(newsock, test_srv->pool, MAX_STUN_PKT, 0);
    if (sstatus != PJ_SUCCESS) {
        pj_ssl_sock_close(newsock);
        test_srv->ssl_cl_sock = NULL;

    }
    return PJ_TRUE;
}
#endif

/* On received data from peer */
static pj_bool_t alloc_on_data_recvfrom(pj_activesock_t *asock,
                                       void *data,
                                       pj_size_t size,
                                       const pj_sockaddr_t *src_addr,
                                       int addr_len,
                                       pj_status_t status)
{
    turn_allocation *alloc;
    pj_stun_xor_peer_addr_attr *pa;
    pj_stun_data_attr *da;
    char peer_info[PJ_INET6_ADDRSTRLEN+10];
    char client_info[PJ_INET6_ADDRSTRLEN+10];
    pj_uint8_t buffer[1500];
    pj_ssize_t sent;
    unsigned i;

    PJ_UNUSED_ARG(addr_len);

    if (status != PJ_SUCCESS)
        return PJ_TRUE;

    alloc = (turn_allocation*) pj_activesock_get_user_data(asock);

    pj_sockaddr_print(&alloc->client_addr, client_info, sizeof(client_info), 3);
    pj_sockaddr_print(src_addr, peer_info, sizeof(peer_info), 3);

    /* Check that this peer has a permission */
    for (i=0; i<alloc->perm_cnt; ++i) {
        if (pj_sockaddr_cmp(&alloc->perm[i], src_addr) == 0)
        {
            break;
        }
    }
    if (i==alloc->perm_cnt) {
        PJ_LOG(5,("", "Client %s received %lu bytes unauthorized data from peer %s", 
                      client_info, (unsigned long)size, peer_info));
        if (alloc->perm_cnt == 0)
            PJ_LOG(5,("", "Client %s has no permission", client_info));
        return PJ_TRUE;
    }

    /* Format a Data indication */
    pa = (pj_stun_xor_peer_addr_attr*)
         pj_stun_msg_find_attr(alloc->data_ind, PJ_STUN_ATTR_XOR_PEER_ADDR, 0);
    da = (pj_stun_data_attr*)
         pj_stun_msg_find_attr(alloc->data_ind, PJ_STUN_ATTR_DATA, 0);
    pj_assert(pa && da);

    pj_sockaddr_cp(&pa->sockaddr, src_addr);
    da->data = (pj_uint8_t*)data;
    da->length = (unsigned)size;

    /* Encode Data indication */
    status = pj_stun_msg_encode(alloc->data_ind, buffer, sizeof(buffer), 0,
                                NULL, &size);
    if (status != PJ_SUCCESS)
        return PJ_TRUE;

    /* Send */
    sent = size;
    PJ_LOG(5,("", "Forwarding %lu bytes data from peer %s to client %s", 
                   (unsigned long)sent, peer_info, client_info));

    pj_activesock_sendto(alloc->test_srv->turn_sock, &alloc->send_key, buffer,
                         &sent, 0, &alloc->client_addr,
                         pj_sockaddr_get_len(&alloc->client_addr));

    return PJ_TRUE;
}

