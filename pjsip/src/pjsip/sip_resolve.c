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
#include <pjsip/sip_resolve.h>
#include <pjsip/sip_transport.h>
#include <pjsip/sip_errno.h>
#include <pjlib-util/errno.h>
#include <pjlib-util/srv_resolver.h>
#include <pj/addr_resolv.h>
#include <pj/array.h>
#include <pj/assert.h>
#include <pj/ctype.h>
#include <pj/log.h>
#include <pj/pool.h>
#include <pj/os.h>
#include <pj/rand.h>
#include <pj/string.h>


#define THIS_FILE   "sip_resolve.c"

/* The longest time a server stays marked as failed, see
 * pjsip_resolver_set_server_failed().
 */
#define MAX_FAILED_DURATION (30 * 24 * 3600)

struct naptr_target
{
    pj_str_t                res_type;       /**< e.g. "_sip._udp"   */
    pj_str_t                name;           /**< Domain name.       */
    pjsip_transport_type_e  type;           /**< Transport type.    */
    unsigned                order;          /**< Order              */
    unsigned                pref;           /**< Preference.        */
};

struct query
{
    char                    *objname;
    pjsip_resolver_t        *resolver;

    pj_dns_type              query_type;
    void                    *token;
    pjsip_resolver_callback *cb;
    pj_dns_async_query      *object;
    pj_dns_async_query      *object6;
    pj_grp_lock_t           *grp_lock;
    pj_status_t              last_error;

    /* Number of DNS queries which have not completed yet, and whether the
     * queries are still being started, see report_result().
     */
    unsigned                 pending_cnt;
    pj_bool_t                starting;

    /* Original request: */
    struct {
        pjsip_host_info      target;
        unsigned             def_port;
    } req;

    /* NAPTR records: */
    unsigned                 naptr_cnt;
    struct naptr_target      naptr[8];

    /* Query result */
    pjsip_server_addresses   server;

    /* Buffers to keep the names in 'server' above. The names in the DNS
     * address records are only valid inside the DNS callbacks, while the
     * server addresses may only be reported to the application later, i.e.
     * when the other DNS query completes.
     */
    char                     name_buf[2][PJ_MAX_HOSTNAME];
};


struct failed_server
{
    pj_sockaddr              addr;
    pj_time_val              expiry;
};

struct pjsip_resolver_t
{
    pj_dns_resolver *res;
    pj_grp_lock_t   *grp_lock;
    unsigned         failed_gen;    /* Times the failed servers were cleared */
    pjsip_ext_resolver *ext_res;

    unsigned                 failed_cnt;
    struct failed_server     failed[PJSIP_MAX_FAILED_SERVERS];
};


static void srv_resolver_cb(void *user_data,
                            pj_status_t status,
                            const pj_dns_srv_record *rec);
static void dns_a_callback(void *user_data,
                           pj_status_t status,
                           pj_dns_parsed_packet *response);
static void dns_aaaa_callback(void *user_data,
                              pj_status_t status,
                              pj_dns_parsed_packet *response);


/*
 * Public API to create the resolver.
 */
PJ_DEF(pj_status_t) pjsip_resolver_create( pj_pool_t *pool,
                                           pjsip_resolver_t **p_res)
{
    pjsip_resolver_t *resolver;
    pj_status_t status;

    PJ_ASSERT_RETURN(pool && p_res, PJ_EINVAL);
    resolver = PJ_POOL_ZALLOC_T(pool, pjsip_resolver_t);

    /* Create group lock */
    status = pj_grp_lock_create(pool, NULL, &resolver->grp_lock);
    if (status != PJ_SUCCESS)
        return status;

    pj_grp_lock_add_ref(resolver->grp_lock);

    *p_res = resolver;

    return PJ_SUCCESS;
}


/*
 * Public API to set the DNS resolver instance for the SIP resolver.
 */
PJ_DEF(pj_status_t) pjsip_resolver_set_resolver(pjsip_resolver_t *res,
                                                pj_dns_resolver *dns_res)
{
#if PJSIP_HAS_RESOLVER
    res->res = dns_res;
    return PJ_SUCCESS;
#else
    PJ_UNUSED_ARG(res);
    PJ_UNUSED_ARG(dns_res);
    pj_assert(!"Resolver is disabled (PJSIP_HAS_RESOLVER==0)");
    return PJ_EINVALIDOP;
#endif
}

/*
 * Public API to set the DNS external resolver implementation for the SIP 
 * resolver.
 */
PJ_DEF(pj_status_t) pjsip_resolver_set_ext_resolver(pjsip_resolver_t *res,
                                                    pjsip_ext_resolver *ext_res)
{
    if (ext_res && !ext_res->resolve)
        return PJ_EINVAL;

    if (ext_res && res->res) {
#if PJSIP_HAS_RESOLVER
        pj_dns_resolver_destroy(res->res, PJ_FALSE);
#endif
        res->res = NULL;
    }
    res->ext_res = ext_res;
    return PJ_SUCCESS;
}


/*
 * Public API to get the internal DNS resolver.
 */
PJ_DEF(pj_dns_resolver*) pjsip_resolver_get_resolver(pjsip_resolver_t *res)
{
    return res->res;
}


/*
 * Public API to get the external resolver implementation.
 */
PJ_DEF(pjsip_ext_resolver*) pjsip_resolver_get_ext_resolver(
                                                pjsip_resolver_t *res)
{
    return res->ext_res;
}


/* Find a failed server entry. Must be called with the group lock held. */
static int find_failed(pjsip_resolver_t *resolver, const pj_sockaddr_t *addr)
{
    unsigned i;

    for (i = 0; i < resolver->failed_cnt; ++i) {
        if (pj_sockaddr_cmp(&resolver->failed[i].addr, addr) == 0)
            return (int)i;
    }
    return -1;
}

/* Remove the expired failed server entries. Must be called with the group
 * lock held.
 */
static void expire_failed(pjsip_resolver_t *resolver)
{
    pj_time_val now;
    unsigned i = 0;

    pj_gettickcount(&now);
    while (i < resolver->failed_cnt) {
        if (PJ_TIME_VAL_GTE(now, resolver->failed[i].expiry)) {
            resolver->failed[i] = resolver->failed[--resolver->failed_cnt];
        } else {
            ++i;
        }
    }
}

/* Set or clear a failed server address. With a generation, only if the
 * failed servers were not cleared since the request that failed was sent,
 * e.g: the network has not changed.
 */
static pj_status_t set_server_failed(pjsip_resolver_t *resolver,
                                     const pj_sockaddr_t *addr,
                                     unsigned duration, const unsigned *gen)
{
    int idx;

    PJ_ASSERT_RETURN(resolver && addr, PJ_EINVAL);

    /* The endpoint may be being destroyed */
    if (!resolver->grp_lock)
        return PJ_EINVALIDOP;

    pj_grp_lock_acquire(resolver->grp_lock);

    if (gen && *gen != resolver->failed_gen) {
        pj_grp_lock_release(resolver->grp_lock);
        return PJ_EIGNORED;
    }

    expire_failed(resolver);
    idx = find_failed(resolver, addr);

    if (duration == 0) {
        if (idx >= 0)
            resolver->failed[idx] = resolver->failed[--resolver->failed_cnt];
    } else {
        struct failed_server *fs;

        if (idx >= 0) {
            fs = &resolver->failed[idx];
        } else if (resolver->failed_cnt < PJSIP_MAX_FAILED_SERVERS) {
            fs = &resolver->failed[resolver->failed_cnt++];
        } else {
            unsigned i, oldest = 0;

            /* Replace the entry that would expire first */
            for (i = 1; i < resolver->failed_cnt; ++i) {
                if (PJ_TIME_VAL_LT(resolver->failed[i].expiry,
                                   resolver->failed[oldest].expiry))
                {
                    oldest = i;
                }
            }
            fs = &resolver->failed[oldest];
        }

        if (duration > MAX_FAILED_DURATION)
            duration = MAX_FAILED_DURATION;
        pj_sockaddr_cp(&fs->addr, addr);
        pj_gettickcount(&fs->expiry);
        fs->expiry.sec += duration;
    }

    pj_grp_lock_release(resolver->grp_lock);
    return PJ_SUCCESS;
}

/* Internal: how many times the failed servers were cleared */
unsigned pjsip_resolver_failed_servers_gen(pjsip_resolver_t *resolver)
{
    unsigned gen;

    if (!resolver->grp_lock)
        return 0;
    pj_grp_lock_acquire(resolver->grp_lock);
    gen = resolver->failed_gen;
    pj_grp_lock_release(resolver->grp_lock);
    return gen;
}

/* Internal, used by the stateful send */
pj_status_t pjsip_resolver_set_server_failed_gen(pjsip_resolver_t *resolver,
                                                 const pj_sockaddr_t *addr,
                                                 unsigned duration,
                                                 unsigned gen)
{
    return set_server_failed(resolver, addr, duration, &gen);
}

/*
 * Public API to set or clear a failed server address.
 */
PJ_DEF(pj_status_t) pjsip_resolver_set_server_failed(
                                            pjsip_resolver_t *resolver,
                                            const pj_sockaddr_t *addr,
                                            unsigned duration)
{
    return set_server_failed(resolver, addr, duration, NULL);
}

/*
 * Public API to check whether a server address has failed.
 */
PJ_DEF(pj_bool_t) pjsip_resolver_is_server_failed(pjsip_resolver_t *resolver,
                                                  const pj_sockaddr_t *addr)
{
    pj_bool_t failed;

    PJ_ASSERT_RETURN(resolver && addr, PJ_FALSE);

    if (!resolver->grp_lock)
        return PJ_FALSE;

    pj_grp_lock_acquire(resolver->grp_lock);
    expire_failed(resolver);
    failed = find_failed(resolver, addr) >= 0;
    pj_grp_lock_release(resolver->grp_lock);

    return failed;
}

/*
 * Public API to forget all failed server addresses.
 */
PJ_DEF(pj_status_t) pjsip_resolver_clear_failed_servers(
                                            pjsip_resolver_t *resolver)
{
    PJ_ASSERT_RETURN(resolver, PJ_EINVAL);

    if (!resolver->grp_lock)
        return PJ_EINVALIDOP;

    pj_grp_lock_acquire(resolver->grp_lock);
    resolver->failed_cnt = 0;
    ++resolver->failed_gen;
    pj_grp_lock_release(resolver->grp_lock);
    return PJ_SUCCESS;
}

/* List the failed servers after the others, keeping the order otherwise */
static void demote_failed_servers(pjsip_resolver_t *resolver,
                                  pjsip_server_addresses *server)
{
    pjsip_server_addresses sorted;
    unsigned i, pass;

    if (server->count < 2 || !resolver->grp_lock ||
        !pjsip_cfg()->endpt.server_failover)
    {
        return;
    }

    pj_grp_lock_acquire(resolver->grp_lock);

    expire_failed(resolver);
    if (resolver->failed_cnt == 0) {
        pj_grp_lock_release(resolver->grp_lock);
        return;
    }

    sorted.count = 0;
    for (pass = 0; pass < 2; ++pass) {
        for (i = 0; i < server->count; ++i) {
            pj_bool_t is_failed = find_failed(resolver,
                                              &server->entry[i].addr) >= 0;
            if (is_failed == (pass == 1))
                sorted.entry[sorted.count++] = server->entry[i];
        }
    }

    pj_grp_lock_release(resolver->grp_lock);

    pj_memcpy(server->entry, sorted.entry,
              server->count * sizeof(server->entry[0]));
}


/*
 * Public API to create destroy the resolver
 */
PJ_DEF(void) pjsip_resolver_destroy(pjsip_resolver_t *resolver)
{
    if (resolver->res) {
#if PJSIP_HAS_RESOLVER
        pj_dns_resolver_destroy(resolver->res, PJ_FALSE);
#endif
        resolver->res = NULL;
    }

    if (resolver->grp_lock) {
        pj_grp_lock_dec_ref(resolver->grp_lock);
        resolver->grp_lock = NULL;
    }
}

#if PJSIP_HAS_RESOLVER
/*
 * Internal:
 *  check whether the result of the resolution can be reported now, which is
 *  only the case once all the DNS queries have completed and none of them can
 *  still be started.
 *
 * The query state is allocated from the caller's pool, and the caller is free
 * to release that pool as soon as it has been notified, so the result must
 * never be reported while a DNS query is still outstanding, nor while
 * pjsip_resolve() is still starting the queries and using the query state.
 *
 * Must be called with the resolver group lock held, which serializes this
 * against pjsip_resolve() and against the DNS callbacks of the other
 * queries.
 */
static pj_bool_t can_report_result(struct query *query)
{
    return query->pending_cnt == 0 && !query->starting;
}


/*
 * Internal:
 *  get the status of the resolution, which is a failure if no address has
 *  been resolved. Note that the queries may all have succeeded without
 *  yielding any usable address, e.g. when a DNS A response only contains
 *  records of another type, in which case no error has been recorded.
 */
static pj_status_t get_result_status(struct query *query)
{
    if (query->server.count > 0)
        return PJ_SUCCESS;

    return query->last_error != PJ_SUCCESS? query->last_error:
                                            PJLIB_UTIL_EDNSNOANSWERREC;
}


/*
 * Internal:
 *  report the result of the resolution to the caller. The query state must
 *  not be accessed anymore after this, since the caller may release the pool
 *  containing it.
 */
static void report_result(struct query *query)
{
    pj_status_t status = get_result_status(query);

    if (status == PJ_SUCCESS)
        demote_failed_servers(query->resolver, &query->server);

    (*query->cb)(status, query->token,
                 status == PJ_SUCCESS? &query->server: NULL);
}
#endif  /* PJSIP_HAS_RESOLVER */


/*
 * Internal:
 *  determine if an address is a valid IP address, and if it is,
 *  return the IP version (4 or 6).
 */
static int get_ip_addr_ver(const pj_str_t *host)
{
    pj_in_addr dummy;
    pj_in6_addr dummy6;

    /* Check for empty address */
    if (host->slen == 0)
        return 0;

    /* First check if this is an IPv4 address */
    if (pj_inet_pton(pj_AF_INET(), host, &dummy) == PJ_SUCCESS)
        return 4;

    /* Then check if this is an IPv6 address */
    if (pj_inet_pton(pj_AF_INET6(), host, &dummy6) == PJ_SUCCESS)
        return 6;

    /* Not an IP address */
    return 0;
}


/*
 * Internal:
 * determine if an IPv6 address is an IPv4-mapped address
 * (::ffff:x.x.x.x). Also used by sip_util.c.
 */
pj_bool_t pjsip_is_ipv4_mapped(const pj_in6_addr *a)
{
    static const pj_uint8_t prefix[12] =
        {0,0,0,0,0,0,0,0,0,0,0xff,0xff};
    return pj_memcmp(a->s6_addr, prefix, sizeof(prefix)) == 0;
}


/* The addresses from the external resolver, with the failed servers last
 * as from the other resolvers.
 */
struct ext_query
{
    pjsip_resolver_t          *resolver;
    void                      *token;
    pjsip_resolver_callback   *cb;
};

static void ext_resolver_cb(pj_status_t status, void *token,
                            const struct pjsip_server_addresses *addr)
{
    struct ext_query *ext = (struct ext_query*)token;

    if (status == PJ_SUCCESS && addr && addr->count > 1) {
        pjsip_server_addresses sorted = *addr;
        demote_failed_servers(ext->resolver, &sorted);
        (*ext->cb)(status, ext->token, &sorted);
    } else {
        (*ext->cb)(status, ext->token, addr);
    }
}


/*
 * This is the main function for performing server resolution.
 */
PJ_DEF(void) pjsip_resolve( pjsip_resolver_t *resolver,
                            pj_pool_t *pool,
                            const pjsip_host_info *target,
                            void *token,
                            pjsip_resolver_callback *cb)
{
    pjsip_server_addresses svr_addr;
    pj_status_t status = PJ_SUCCESS;
    int ip_addr_ver;
    struct query *query;
    pj_bool_t report;
    pjsip_transport_type_e type = target->type;
    int af = pj_AF_UNSPEC();
    pj_dns_resolver *dns_res;

    /* If an external implementation has been provided use it instead */
    if (resolver->ext_res) {
        struct ext_query *ext = PJ_POOL_ALLOC_T(pool, struct ext_query);
        ext->resolver = resolver;
        ext->token = token;
        ext->cb = cb;
        (*resolver->ext_res->resolve)(resolver, pool, target, ext,
                                      &ext_resolver_cb);
        return;
    }

    /* Read once, the DNS resolver may be replaced by another thread */
    dns_res = resolver->res;

    /* Is it IP address or hostname? And if it's an IP, which version? */
    ip_addr_ver = get_ip_addr_ver(&target->addr.host);

    /* Initialize address family type. Unfortunately, target type doesn't
     * really tell the address family type, except when IPv6 flag is
     * explicitly set.
     */
#if defined(PJ_HAS_IPV6) && PJ_HAS_IPV6==1
    if ((ip_addr_ver == 6) || (type & PJSIP_TRANSPORT_IPV6))
        af = pj_AF_INET6();
    else if (ip_addr_ver == 4)
        af = pj_AF_INET();
#else
    /* IPv6 is disabled, will resolving IPv6 address be useful? */
    af = pj_AF_INET();
#endif

    /* Set the transport type if not explicitly specified. 
     * RFC 3263 section 4.1 specify rules to set up this.
     * Note that an unspecified type may have the IPv6 flag, which has been
     * taken into the address family above.
     */
    if ((type & ~PJSIP_TRANSPORT_IPV6) == PJSIP_TRANSPORT_UNSPECIFIED) {
        if (ip_addr_ver || (target->addr.port != 0)) {
#if PJ_HAS_TCP
            if (target->flag & PJSIP_TRANSPORT_SECURE) 
            {
                type = PJSIP_TRANSPORT_TLS;
            } else if (target->flag & PJSIP_TRANSPORT_RELIABLE) 
            {
                type = PJSIP_TRANSPORT_TCP;
            } else 
#endif
            {
                type = PJSIP_TRANSPORT_UDP;
            }
        } else {
            /* No type or explicit port is specified, and the address is
             * not IP address.
             * In this case, full NAPTR resolution must be performed.
             * But we don't support it (yet).
             */
#if PJ_HAS_TCP
            if (target->flag & PJSIP_TRANSPORT_SECURE) 
            {
                type = PJSIP_TRANSPORT_TLS;
            } else if (target->flag & PJSIP_TRANSPORT_RELIABLE) 
            {
                type = PJSIP_TRANSPORT_TCP;
            } else 
#endif
            {
                type = PJSIP_TRANSPORT_UDP;
            }
        }
    }


    /* If target is an IP address, or if resolver is not configured, 
     * we can just finish the resolution now using pj_gethostbyname()
     */
    if (ip_addr_ver || dns_res == NULL) {
        char addr_str[PJ_INET6_ADDRSTRLEN+10];
        pj_uint16_t srv_port;
        unsigned i;

        if (ip_addr_ver != 0) {
            /* Target is an IP address, no need to resolve */
            svr_addr.count = 1;
            if (ip_addr_ver == 4) {
                if (af == pj_AF_INET6()) {
                    /* Generate a synthesized IPv6 address, if possible. */
                    unsigned int count = 1;
                    pj_addrinfo ai[1];
                    pj_status_t status2;

                    status2 = pj_getaddrinfo(pj_AF_INET6(),
                                            &target->addr.host, &count, ai);
                    /* A v4-mapped result means no NAT64 synthesis
                     * occurred; use plain IPv4 instead.
                     */
                    if (status2 == PJ_SUCCESS && count > 0 &&
                        ai[0].ai_addr.addr.sa_family == pj_AF_INET6() &&
                        !pjsip_is_ipv4_mapped(&ai[0].ai_addr.ipv6.sin6_addr))
                    {
                        pj_sockaddr_init(pj_AF_INET6(),
                                         &svr_addr.entry[0].addr,
                                         NULL, 0);
                        svr_addr.entry[0].addr.ipv6.sin6_addr =
                            ai[0].ai_addr.ipv6.sin6_addr;
                    } else {
                        pj_sockaddr_init(pj_AF_INET(),
                                         &svr_addr.entry[0].addr, NULL, 0);
                        pj_inet_pton(pj_AF_INET(), &target->addr.host,
                                     &svr_addr.entry[0].addr.ipv4.sin_addr);
                    }
                } else {
                    pj_sockaddr_init(pj_AF_INET(), &svr_addr.entry[0].addr, 
                                     NULL, 0);
                    pj_inet_pton(pj_AF_INET(), &target->addr.host,
                                 &svr_addr.entry[0].addr.ipv4.sin_addr);
                }
            } else {
                pj_sockaddr_init(pj_AF_INET6(), &svr_addr.entry[0].addr, 
                                 NULL, 0);
                pj_inet_pton(pj_AF_INET6(), &target->addr.host,
                             &svr_addr.entry[0].addr.ipv6.sin6_addr);
            }
        } else {
            pj_addrinfo ai[PJSIP_MAX_RESOLVED_ADDRESSES];
            unsigned count;

            PJ_LOG(5,(THIS_FILE,
                      "DNS resolver not available, target '%.*s:%d' type=%s "
                      "will be resolved with getaddrinfo()",
                      (int)target->addr.host.slen,
                      target->addr.host.ptr,
                      target->addr.port,
                      pjsip_transport_get_type_name(target->type)));

            /* Resolve */
            count = PJSIP_MAX_RESOLVED_ADDRESSES;
            status = pj_getaddrinfo(af, &target->addr.host, &count, ai);
            if (status != PJ_SUCCESS) {
                /* "Normalize" error to PJ_ERESOLVE. This is a special error
                 * because it will be translated to SIP status 502 by
                 * sip_transaction.c
                 */
                status = PJ_ERESOLVE;
                goto on_error;
            }

            svr_addr.count = count;
            for (i = 0; i < count; i++) {
                pj_sockaddr_cp(&svr_addr.entry[i].addr, &ai[i].ai_addr);
            }
        }

        for (i = 0; i < svr_addr.count; i++) {
            /* After address resolution, update IPv6 bitflag in
             * transport type.
             */
            af = svr_addr.entry[i].addr.addr.sa_family;
            if (af == pj_AF_INET6()) {
                type |= PJSIP_TRANSPORT_IPV6;
            } else {
                type &= ~PJSIP_TRANSPORT_IPV6;
            }

            /* Set the port number */
            if (target->addr.port == 0) {
               srv_port = (pj_uint16_t)
                          pjsip_transport_get_default_port_for_type(type);
            } else {
               srv_port = (pj_uint16_t)target->addr.port;
            }
            pj_sockaddr_set_port(&svr_addr.entry[i].addr, srv_port);

            PJ_LOG(5,(THIS_FILE, 
                      "Target '%.*s:%d' type=%s resolved to "
                      "'%s' type=%s (%s)",
                      (int)target->addr.host.slen,
                      target->addr.host.ptr,
                      target->addr.port,
                      pjsip_transport_get_type_name(target->type),
                      pj_sockaddr_print(&svr_addr.entry[i].addr, addr_str,
                                        sizeof(addr_str), 3),
                      pjsip_transport_get_type_name(type),
                      pjsip_transport_get_type_desc(type)));

            svr_addr.entry[i].name = target->addr.host;
            svr_addr.entry[i].priority = 0;
            svr_addr.entry[i].weight = 0;
            svr_addr.entry[i].type = type;
            svr_addr.entry[i].addr_len = 
                                pj_sockaddr_get_len(&svr_addr.entry[i].addr);
        }

        if (status == PJ_SUCCESS)
            demote_failed_servers(resolver, &svr_addr);

        /* Call the callback. */
        (*cb)(status, token, &svr_addr);

        /* Done. */
        return;
    }

    /* Target is not an IP address so we need to resolve it. */
#if PJSIP_HAS_RESOLVER

    /* Build the query state */
    query = PJ_POOL_ZALLOC_T(pool, struct query);
    query->objname = THIS_FILE;
    query->token = token;
    query->cb = cb;
    query->resolver = resolver;
    query->grp_lock = resolver->grp_lock;
    query->req.target = *target;
    pj_strdup(pool, &query->req.target.addr.host, &target->addr.host);

    /* If port is not specified, start with SRV resolution
     * (should be with NAPTR, but we'll do that later)
     */
    PJ_TODO(SUPPORT_DNS_NAPTR);

    /* Build dummy NAPTR entry */
    query->naptr_cnt = 1;
    pj_bzero(&query->naptr[0], sizeof(query->naptr[0]));
    query->naptr[0].order = 0;
    query->naptr[0].pref = 0;
    query->naptr[0].type = type;
    pj_strdup(pool, &query->naptr[0].name, &target->addr.host);


    /* Start DNS SRV or A resolution, depending on whether port is specified */
    if (target->addr.port == 0) {
        query->query_type = PJ_DNS_TYPE_SRV;

        query->req.def_port = 5060;

        if (type == PJSIP_TRANSPORT_TLS || type == PJSIP_TRANSPORT_TLS6) {
            query->naptr[0].res_type = pj_str("_sips._tcp.");
            query->req.def_port = 5061;
        } else if (type == PJSIP_TRANSPORT_TCP || type == PJSIP_TRANSPORT_TCP6)
            query->naptr[0].res_type = pj_str("_sip._tcp.");
        else if (type == PJSIP_TRANSPORT_UDP || type == PJSIP_TRANSPORT_UDP6)
            query->naptr[0].res_type = pj_str("_sip._udp.");
        else {
            /* Loop or user defined transport, or a type without transport,
             * which may come from the remote (e.g. ";transport=sctp") and
             * will fail when acquiring the transport.
             */
            query->naptr[0].res_type = pj_str("_sip._udp.");
        }

    } else {
        /* Otherwise if port is specified, start with A (or AAAA) host 
         * resolution 
         */
        query->query_type = PJ_DNS_TYPE_A;
        query->naptr[0].res_type.slen = 0;
        query->req.def_port = target->addr.port;
    }

    /* Start the asynchronous query */
    PJ_LOG(5, (query->objname, 
               "Starting async DNS %s query: target=%.*s%.*s, transport=%s, "
               "port=%d",
               pj_dns_get_type_name(query->query_type),
               (int)query->naptr[0].res_type.slen,
               query->naptr[0].res_type.ptr,
               (int)query->naptr[0].name.slen, query->naptr[0].name.ptr,
               pjsip_transport_get_type_name(target->type),
               target->addr.port));

    /* Acquire the resolver group lock, which is also acquired by the DNS
     * callbacks, so that the result of the resolution cannot be reported
     * while we are still starting the queries below and using the query
     * state. Note that a DNS callback is invoked synchronously by
     * pj_dns_resolver_start_query() when the response is available in the
     * cache, and that the callback of a query which has just been started
     * may already be running in another thread, e.g. when the query has
     * been merged into an outstanding query which completes at that very
     * moment.
     *
     * Note that this is the lock of the SIP resolver, not the one of the DNS
     * resolver, so holding it while starting the queries below doesn't invert
     * any lock order: the DNS resolver always releases its own group lock
     * before invoking the callbacks. And since the lock is recursive, the
     * callbacks may also acquire it in this very thread.
     */
    pj_grp_lock_acquire(query->grp_lock);
    query->starting = PJ_TRUE;

    if (query->query_type == PJ_DNS_TYPE_SRV) {
        int opt = 0;

        if (af == pj_AF_UNSPEC())
            opt = PJ_DNS_SRV_FALLBACK_A | PJ_DNS_SRV_FALLBACK_AAAA |
                  PJ_DNS_SRV_RESOLVE_AAAA;
        else if (af == pj_AF_INET6())
            opt = PJ_DNS_SRV_FALLBACK_AAAA | PJ_DNS_SRV_RESOLVE_AAAA_ONLY;
        else /* af == pj_AF_INET() */
            opt = PJ_DNS_SRV_FALLBACK_A;

        ++query->pending_cnt;
        status = pj_dns_srv_resolve(&query->naptr[0].name,
                                    &query->naptr[0].res_type,
                                    query->req.def_port, pool, dns_res,
                                    opt, query, &srv_resolver_cb, NULL);
        if (status != PJ_SUCCESS)
            --query->pending_cnt;

    } else if (query->query_type == PJ_DNS_TYPE_A) {

        /* Resolve DNS A record if address family is not fixed to IPv6 */
        if (af != pj_AF_INET6()) {
            ++query->pending_cnt;
            status = pj_dns_resolver_start_query(dns_res,
                                                 &query->naptr[0].name,
                                                 PJ_DNS_TYPE_A, 0,
                                                 &dns_a_callback,
                                                 query, &query->object);
            if (status != PJ_SUCCESS)
                --query->pending_cnt;
        }

        /* Resolve DNS AAAA record if address family is not fixed to IPv4 */
        if (af != pj_AF_INET() && status == PJ_SUCCESS) {
            ++query->pending_cnt;
            status = pj_dns_resolver_start_query(dns_res,
                                                 &query->naptr[0].name,
                                                 PJ_DNS_TYPE_AAAA, 0,
                                                 &dns_aaaa_callback,
                                                 query, &query->object6);
            if (status != PJ_SUCCESS)
                --query->pending_cnt;
        }

    } else {
        pj_assert(!"Unexpected");
        status = PJ_EBUG;
    }

    if (status != PJ_SUCCESS)
        query->last_error = status;

    query->starting = PJ_FALSE;

    /* If a query is still outstanding, e.g. only the DNS AAAA query failed to
     * start, its callback will report the result of the resolution later. It
     * must not be reported here, since the caller may release the pool
     * containing the query state as soon as it is notified, while the
     * outstanding query still refers to it (see #5142).
     *
     * Note that cancelling the outstanding query instead would not be
     * reliable, as the DNS resolver invokes the callbacks after having
     * released its group lock, so its callback may already be about to run
     * in another thread.
     */
    report = can_report_result(query);

    if (!report && status != PJ_SUCCESS) {
        /* Note that this must be logged before releasing the group lock: the
         * outstanding query may complete as soon as it is released, and the
         * caller may then release the pool which contains both the query
         * state and the target host name.
         */
        PJ_PERROR(4,(THIS_FILE, status,
                     "Failed to start DNS query for '%.*s', waiting for the "
                     "outstanding query to complete",
                     (int)target->addr.host.slen,
                     target->addr.host.ptr));
    }

    pj_grp_lock_release(query->grp_lock);

    if (!report)
        return;

    /* All queries have completed, i.e. either the responses were available in
     * the cache, or no query could be started at all. Note that the failure
     * is only reported if nothing has been resolved, since the DNS A record
     * may have been available in the cache while only the DNS AAAA query
     * failed to start.
     */
    if (query->server.count == 0) {
        PJ_PERROR(4,(THIS_FILE, get_result_status(query),
                     "Failed to resolve '%.*s'",
                     (int)target->addr.host.slen,
                     target->addr.host.ptr));
    }

    report_result(query);
    return;

#else /* PJSIP_HAS_RESOLVER */
    PJ_UNUSED_ARG(pool);
    PJ_UNUSED_ARG(query);
    PJ_UNUSED_ARG(report);
#endif /* PJSIP_HAS_RESOLVER */

on_error:
    if (status != PJ_SUCCESS) {
        PJ_PERROR(4,(THIS_FILE, status,
                     "Failed to resolve '%.*s'",
                     (int)target->addr.host.slen,
                     target->addr.host.ptr));
        (*cb)(status, token, NULL);
        return;
    }
}

#if PJSIP_HAS_RESOLVER

/* 
 * This callback is called when target is resolved with DNS A query.
 */
static void dns_a_callback(void *user_data,
                           pj_status_t status,
                           pj_dns_parsed_packet *pkt)
{
    struct query *query = (struct query*) user_data;
    pjsip_server_addresses *srv = &query->server;
    pj_grp_lock_t *grp_lock = query->grp_lock;
    pj_bool_t report;

    pj_grp_lock_acquire(grp_lock);

    /* Reset outstanding job */
    query->object = NULL;
    --query->pending_cnt;

    if (status == PJ_SUCCESS) {
        pj_dns_addr_record rec;
        pj_str_t name;
        unsigned i;

        /* Parse the response */
        rec.addr_count = 0;
        status = pj_dns_parse_addr_response(pkt, &rec);

        /* Keep a copy of the name, since the DNS record is only valid
         * inside this callback.
         */
        name.ptr = query->name_buf[0];
        pj_strncpy(&name, &rec.name, sizeof(query->name_buf[0]));

        /* Build server addresses and call callback */
        for (i = 0; i < rec.addr_count &&
                    srv->count < PJSIP_MAX_RESOLVED_ADDRESSES; ++i)
        {
            /* Should not happen, just in case */
            if (rec.addr[i].af != pj_AF_INET())
                continue;

            srv->entry[srv->count].name = name;
            srv->entry[srv->count].type = query->naptr[0].type;
            srv->entry[srv->count].priority = 0;
            srv->entry[srv->count].weight = 0;
            srv->entry[srv->count].addr_len = sizeof(pj_sockaddr_in);
            pj_sockaddr_in_init(&srv->entry[srv->count].addr.ipv4,
                                0, (pj_uint16_t)query->req.def_port);
            srv->entry[srv->count].addr.ipv4.sin_addr = rec.addr[i].ip.v4;

            ++srv->count;
        }
    }
    
    if (status != PJ_SUCCESS) {
        PJ_PERROR(4,(query->objname, status,
                     "DNS A record resolution failed"));

        query->last_error = status;
    }

    /* Report the result if all DNS queries have been completed. Note that
     * this is done after having released the group lock, since the caller
     * may release the pool containing the query state, and the query state
     * cannot be accessed by any other thread anymore at this point.
     */
    report = can_report_result(query);
    pj_grp_lock_release(grp_lock);

    if (report)
        report_result(query);
}


/* 
 * This callback is called when target is resolved with DNS AAAA query.
 */
static void dns_aaaa_callback(void *user_data,
                              pj_status_t status,
                              pj_dns_parsed_packet *pkt)
{
    struct query *query = (struct query*) user_data;
    pjsip_server_addresses *srv = &query->server;
    pj_grp_lock_t *grp_lock = query->grp_lock;
    pj_bool_t report;

    pj_grp_lock_acquire(grp_lock);

    /* Reset outstanding job */
    query->object6 = NULL;
    --query->pending_cnt;

    if (status == PJ_SUCCESS) {
        pj_dns_addr_record rec;
        pj_str_t name;
        unsigned i;

        /* Parse the response */
        rec.addr_count = 0;
        status = pj_dns_parse_addr_response(pkt, &rec);

        /* Keep a copy of the name, since the DNS record is only valid
         * inside this callback.
         */
        name.ptr = query->name_buf[1];
        pj_strncpy(&name, &rec.name, sizeof(query->name_buf[1]));

        /* Build server addresses and call callback */
        for (i = 0; i < rec.addr_count &&
                    srv->count < PJSIP_MAX_RESOLVED_ADDRESSES; ++i)
        {
            /* Should not happen, just in case */
            if (rec.addr[i].af != pj_AF_INET6())
                continue;

            srv->entry[srv->count].name = name;
            srv->entry[srv->count].type = query->naptr[0].type |
                                          PJSIP_TRANSPORT_IPV6;
            srv->entry[srv->count].priority = 0;
            srv->entry[srv->count].weight = 0;
            srv->entry[srv->count].addr_len = sizeof(pj_sockaddr_in6);
            pj_sockaddr_init(pj_AF_INET6(), &srv->entry[srv->count].addr,
                             0, (pj_uint16_t)query->req.def_port);
            srv->entry[srv->count].addr.ipv6.sin6_addr = rec.addr[i].ip.v6;

            ++srv->count;
        }
    }
    
    if (status != PJ_SUCCESS) {
        PJ_PERROR(4,(query->objname, status,
                     "DNS AAAA record resolution failed"));

        query->last_error = status;
    }

    /* Report the result if all DNS queries have been completed, see the
     * note in dns_a_callback().
     */
    report = can_report_result(query);
    pj_grp_lock_release(grp_lock);

    if (report)
        report_result(query);
}


/* Callback to be called by DNS SRV resolution */
static void srv_resolver_cb(void *user_data,
                            pj_status_t status,
                            const pj_dns_srv_record *rec)
{
    struct query *query = (struct query*) user_data;
    pjsip_server_addresses *srv = &query->server;
    pj_grp_lock_t *grp_lock = query->grp_lock;
    pj_bool_t report;
    unsigned i;

    pj_grp_lock_acquire(grp_lock);

    /* Reset outstanding job */
    --query->pending_cnt;

    if (status != PJ_SUCCESS) {
        PJ_PERROR(4,(query->objname, status,
                     "DNS A/AAAA record resolution failed"));

        query->last_error = status;
        goto on_return;
    }

    /* Build server addresses */
    for (i=0; i<rec->count; ++i) {
        const pj_dns_addr_record *s = &rec->entry[i].server;
        unsigned j;

        for (j = 0; j < s->addr_count &&
                    srv->count < PJSIP_MAX_RESOLVED_ADDRESSES; ++j)
        {
            srv->entry[srv->count].name = rec->entry[i].server.name;
            srv->entry[srv->count].type = query->naptr[0].type;
            srv->entry[srv->count].priority = rec->entry[i].priority;
            srv->entry[srv->count].weight = rec->entry[i].weight;
            pj_sockaddr_init(s->addr[j].af,
                             &srv->entry[srv->count].addr,
                             0, (pj_uint16_t)rec->entry[i].port);
            if (s->addr[j].af == pj_AF_INET6())
                srv->entry[srv->count].addr.ipv6.sin6_addr = s->addr[j].ip.v6;
            else
                srv->entry[srv->count].addr.ipv4.sin_addr = s->addr[j].ip.v4;
            srv->entry[srv->count].addr_len =
                          pj_sockaddr_get_len(&srv->entry[srv->count].addr);

            /* Update transport type if this is IPv6 */
            if (s->addr[j].af == pj_AF_INET6())
                srv->entry[srv->count].type |= PJSIP_TRANSPORT_IPV6;

            ++srv->count;
        }
    }

on_return:
    /* Report the result, see the note in dns_a_callback(). */
    report = can_report_result(query);
    pj_grp_lock_release(grp_lock);

    if (report)
        report_result(query);
}

#endif  /* PJSIP_HAS_RESOLVER */

