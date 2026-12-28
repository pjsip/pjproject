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
#ifndef __PJNATH_TEST_SERVER_H__
#define __PJNATH_TEST_SERVER_H__

#include <pjnath.h>
#include <pjlib-util.h>
#include <pjlib.h>

#define TURN_USERNAME   "auser"
#define TURN_PASSWD     "apass"

#define MAX_TURN_ALLOC      16
#define MAX_TURN_PERM       16

enum test_server_flags
{
    CREATE_DNS_SERVER           = (1 << 0),
    CREATE_A_RECORD_FOR_DOMAIN  = (1 << 1),

    CREATE_STUN_SERVER          = (1 << 4),
    CREATE_STUN_SERVER_DNS_SRV  = (1 << 5),

    CREATE_TURN_SERVER          = (1 << 8),
    CREATE_TURN_SERVER_DNS_SRV  = (1 << 9),

    SERVER_IPV4                 = (1 << 12),
    SERVER_IPV6                 = (1 << 13),

    TURN_UDP                    = (1 << 16),
    TURN_TCP                    = (1 << 17),
    TURN_TLS                    = (1 << 18)
};

typedef struct test_server test_server;

/* TURN allocation */
typedef struct turn_allocation
{
    test_server         *test_srv;
    pj_pool_t           *pool;
    pj_activesock_t     *sock;
    pj_ioqueue_op_key_t  send_key;
    pj_sockaddr          client_addr;
    pj_sockaddr          alloc_addr;
    unsigned             perm_cnt;
    pj_sockaddr          perm[MAX_TURN_PERM];
    unsigned             chnum[MAX_TURN_PERM];
    pj_stun_msg         *data_ind;
} turn_allocation;

/*
 * Server installation for testing.
 * This comprises of DNS server, STUN server, and TURN server.
 */
struct test_server
{
    pj_pool_t           *pool;
    pj_uint32_t          flags;
    pj_stun_config      *stun_cfg;
    pj_ioqueue_op_key_t  send_key;

    pj_dns_server       *dns_server;
    pj_uint16_t          dns_server_port;

    pj_activesock_t     *stun_sock;
    pj_uint16_t          stun_server_port;
    pj_bool_t            stun_no_respond;   /* Drop STUN requests   */

    pj_activesock_t     *turn_sock;
    pj_uint16_t          turn_server_port;

    pj_ssl_sock_t       *ssl_srv_sock;

    pj_ssl_sock_t       *ssl_cl_sock;

    pj_activesock_t     *cl_turn_sock;

    pj_sockaddr          remote_addr;
    unsigned             turn_alloc_cnt;
    turn_allocation      turn_alloc[MAX_TURN_ALLOC];
    pj_bool_t            turn_respond_allocate;
    pj_bool_t            turn_respond_refresh;

    /* Append a ChannelData packet to the deallocation (Refresh with
     * LIFETIME=0) response, so that a stream-oriented client receives both
     * in a single read. See turn_sock_test.c dealloc_multi_pkt_test().
     */
    pj_bool_t            turn_append_data_on_dealloc;

    /* Append two ChannelData packets to the ChannelBind response, so that a
     * stream-oriented client processes both in the same read as the response
     * that binds the channel. See turn_sock_test.c destroy_in_rx_data_test().
     */
    pj_bool_t            turn_append_data_on_chbind;

    /* Append only the first of the two ChannelData packets above, and send
     * the second one separately, so that it is likely to arrive in a later
     * read than the one that bound the channel.
     */
    pj_bool_t            turn_split_data_on_chbind;
    pj_ioqueue_op_key_t  send_key2;
    pj_uint8_t           extra_data[8];

    /* Deliver a ChannelData split inside its four byte padding: on the first
     * ChannelData relayed from the client send the first nine of its twelve
     * bytes, and on the second send that padding followed by another complete
     * ChannelData. Each piece therefore lands in a read of its own, and a
     * stream client only sees either message if it carries the incomplete one
     * over to the next read. See turn_sock_test.c chdata_split_pad_test().
     */
    pj_bool_t            turn_split_pad_on_data;
    unsigned             turn_split_pad_step;
    pj_uint8_t           pad_buf[11];

    /* Send a ChannelData header that declares more bytes than a client can
     * buffer, in reply to a ChannelData relayed from the client. No read can
     * ever hold the whole message, so the client has to give up on it rather
     * than wait for the rest. See turn_sock_test.c chdata_oversized_test().
     */
    pj_bool_t            turn_oversized_on_data;
    pj_uint8_t           oversized_buf[4];

    /* RFC 6062 Connect/ConnectionBind, see conn_bind_test() */
    pj_bool_t            turn_respond_connect;
    pj_bool_t            turn_accept_conn_bind;
    pj_bool_t            turn_stale_conn_bind;
    pj_activesock_t     *data_conn_sock;
    pj_ioqueue_op_key_t  data_conn_send_key;

    struct turn_stat {
        unsigned         rx_allocate_cnt;
        unsigned         rx_refresh_cnt;
        unsigned         rx_send_ind_cnt;
        unsigned         rx_conn_bind_cnt;
    } turn_stat;

    pj_str_t             domain;
    pj_str_t             username;
    pj_str_t             passwd;

};


pj_status_t create_test_server(pj_stun_config *stun_cfg,
                               pj_uint32_t flags,
                               const char *domain,
                               test_server **p_test_srv);
void        destroy_test_server(test_server *test_srv);
void        test_server_poll_events(test_server *test_srv);


#endif  /* __PJNATH_TEST_SERVER_H__ */

