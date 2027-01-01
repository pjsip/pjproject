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
#ifndef __PJSIP_TRANSPORT_TCP_H__
#define __PJSIP_TRANSPORT_TCP_H__

/**
 * @file sip_transport_tcp.h
 * @brief SIP TCP Transport.
 */

#include <pjsip/sip_transport.h>
#include <pj/sock_qos.h>


/* Only declare the API if PJ_HAS_TCP is true */
#if defined(PJ_HAS_TCP) && PJ_HAS_TCP!=0


PJ_BEGIN_DECL

/**
 * @defgroup PJSIP_TRANSPORT_TCP TCP Transport
 * @ingroup PJSIP_TRANSPORT
 * @brief API to create and register TCP transport.
 * @{
 * The functions below are used to create TCP transport and register 
 * the transport to the framework.
 */

/**
 * Settings to be specified when creating the TCP transport. Application 
 * should initialize this structure with its default values by calling 
 * pjsip_tcp_transport_cfg_default().
 */
typedef struct pjsip_tcp_transport_cfg
{
    /**
     * Address family to use. Valid values are pj_AF_INET() and
     * pj_AF_INET6(). Default is pj_AF_INET().
     */
    int                 af;

    /**
     * Optional address to bind the socket to. Default is to bind to 
     * PJ_INADDR_ANY and to any available port.
     */
    pj_sockaddr         bind_addr;

    /**
     * Should SO_REUSEADDR be used for the listener socket.
     * Default value is PJSIP_TCP_TRANSPORT_REUSEADDR.
     */
    pj_bool_t           reuse_addr;

    /**
     * Optional published address, which is the address to be
     * advertised as the address of this SIP transport. 
     * It can be set using IP address or hostname.
     * By default the bound address will be used as the published address.
     */
    pjsip_host_port     addr_name;

    /**
     * Number of simultaneous asynchronous accept() operations to be 
     * supported. It is recommended that the number here corresponds to 
     * the number of processors in the system (or the number of SIP
     * worker threads).
     *
     * Default: 1
     */
    unsigned           async_cnt;

    /**
     * QoS traffic type to be set on this transport. When application wants
     * to apply QoS tagging to the transport, it's preferable to set this
     * field rather than \a qos_param fields since this is more portable.
     *
     * Default is QoS not set.
     */
    pj_qos_type         qos_type;

    /**
     * Set the low level QoS parameters to the transport. This is a lower
     * level operation than setting the \a qos_type field and may not be
     * supported on all platforms.
     *
     * Default is QoS not set.
     */
    pj_qos_params       qos_params;

    /**
     * Specify options to be set on the transport. 
     *
     * By default there is no options.
     * 
     */
    pj_sockopt_params   sockopt_params;


    /**
     * Initial timeout interval to be applied to incoming transports 
     * (i.e. server side) when no valid data received after a successful
     * connection.
     *
     * Default: PJSIP_TCP_INITIAL_TIMEOUT
     */
    unsigned            initial_timeout;

    /**
     * Optional callback to create the transport's sockets, used instead of
     * pj_sock_socket() for the listener and for every outgoing connection.
     * It lets the application supply sockets that pjsip cannot create
     * itself, e.g. ones bound to a fixed local port for each connection,
     * or created in another network namespace.
     *
     * The socket returned must be a stream socket of the given address
     * family and already bound: pjsip does not bind it nor set
     * SO_REUSEADDR on it, and reads its local address back with
     * getsockname(). On failure *sock is ignored, and the listener is not
     * started, or the connection fails, with the status returned.
     *
     * On success pjsip owns the socket and closes it, also when a later
     * step such as getsockname() or listen() fails. QoS and sockopt_params
     * are applied after the callback returns, i.e. after bind(): options
     * that must be set before bind() (e.g. SO_REUSEADDR for a fixed local
     * port shared by several connections) have to be set by the callback.
     *
     * For outgoing connections the callback is called with the transport
     * manager's lock held: it must not block for long, and must not call
     * transport functions.
     *
     * @param user_data     The value of sock_create_user_data.
     * @param af            Address family, pj_AF_INET() or pj_AF_INET6().
     * @param local_addr    The address pjsip would bind the socket to: the
     *                      listener's bind address (also after
     *                      pjsip_tcp_transport_restart() with a new one),
     *                      or for an outgoing connection the listener's
     *                      address with port 0.
     * @param rem_addr      The remote address for an outgoing connection,
     *                      NULL for the listener.
     * @param sock          The socket created.
     *
     * @return              PJ_SUCCESS, or the error.
     *
     * Default: NULL (pjsip creates and binds the sockets itself).
     */
    pj_status_t       (*sock_create)(void *user_data, int af,
                                     const pj_sockaddr *local_addr,
                                     const pj_sockaddr *rem_addr,
                                     pj_sock_t *sock);

    /**
     * User data passed to sock_create.
     *
     * Default: NULL
     */
    void               *sock_create_user_data;

} pjsip_tcp_transport_cfg;


/**
 * Initialize pjsip_tcp_transport_cfg structure with default values for
 * the specified address family.
 *
 * @param cfg           The structure to initialize.
 * @param af            Address family to be used.
 */
PJ_DECL(void) pjsip_tcp_transport_cfg_default(pjsip_tcp_transport_cfg *cfg,
                                              int af);


/**
 * Register support for SIP TCP transport by creating TCP listener on
 * the specified address and port. This function will create an
 * instance of SIP TCP transport factory and register it to the
 * transport manager.
 *
 * @param endpt         The SIP endpoint.
 * @param local         Optional local address to bind, or specify the
 *                      address to bind the server socket to. Both IP 
 *                      interface address and port fields are optional.
 *                      If IP interface address is not specified, socket
 *                      will be bound to PJ_INADDR_ANY. If port is not
 *                      specified, socket will be bound to any port
 *                      selected by the operating system.
 * @param async_cnt     Number of simultaneous asynchronous accept()
 *                      operations to be supported. It is recommended that
 *                      the number here corresponds to the number of
 *                      processors in the system (or the number of SIP
 *                      worker threads).
 * @param p_factory     Optional pointer to receive the instance of the
 *                      SIP TCP transport factory just created.
 *
 * @return              PJ_SUCCESS when the transport has been successfully
 *                      started and registered to transport manager, or
 *                      the appropriate error code.
 */
PJ_DECL(pj_status_t) pjsip_tcp_transport_start(pjsip_endpoint *endpt,
                                               const pj_sockaddr_in *local,
                                               unsigned async_cnt,
                                               pjsip_tpfactory **p_factory);



/**
 * A newer variant of #pjsip_tcp_transport_start(), which allows specifying
 * the published/public address of the TCP transport.
 *
 * @param endpt         The SIP endpoint.
 * @param local         Optional local address to bind, or specify the
 *                      address to bind the server socket to. Both IP 
 *                      interface address and port fields are optional.
 *                      If IP interface address is not specified, socket
 *                      will be bound to PJ_INADDR_ANY. If port is not
 *                      specified, socket will be bound to any port
 *                      selected by the operating system.
 * @param a_name        Optional published address, which is the address to be
 *                      advertised as the address of this SIP transport. 
 *                      It can be set using IP address or hostname.
 *                      If this argument is NULL, then the bound address
 *                      will be used as the published address.
 * @param async_cnt     Number of simultaneous asynchronous accept()
 *                      operations to be supported. It is recommended that
 *                      the number here corresponds to the number of
 *                      processors in the system (or the number of SIP
 *                      worker threads).
 * @param p_factory     Optional pointer to receive the instance of the
 *                      SIP TCP transport factory just created.
 *
 * @return              PJ_SUCCESS when the transport has been successfully
 *                      started and registered to transport manager, or
 *                      the appropriate error code.
 */
PJ_DECL(pj_status_t) pjsip_tcp_transport_start2(pjsip_endpoint *endpt,
                                                const pj_sockaddr_in *local,
                                                const pjsip_host_port *a_name,
                                                unsigned async_cnt,
                                                pjsip_tpfactory **p_factory);

/**
 * Another variant of #pjsip_tcp_transport_start().
 *
 * @param endpt         The SIP endpoint.
 * @param cfg           TCP transport settings. Application should initialize
 *                      this setting with #pjsip_tcp_transport_cfg_default().
 * @param p_factory     Optional pointer to receive the instance of the
 *                      SIP TCP transport factory just created.
 *
 * @return              PJ_SUCCESS when the transport has been successfully
 *                      started and registered to transport manager, or
 *                      the appropriate error code.
 */
PJ_DECL(pj_status_t) pjsip_tcp_transport_start3(
                                        pjsip_endpoint *endpt,
                                        const pjsip_tcp_transport_cfg *cfg,
                                        pjsip_tpfactory **p_factory
                                        );

/**
 * Retrieve the internal socket handle used by the TCP transport. Note
 * that this socket normally is registered to ioqueue, so application
 * needs to take care not to perform operation that disrupts ioqueue
 * operation.
 *
 * @param transport     The TCP transport.
 *
 * @return              The socket handle, or PJ_INVALID_SOCKET if no socket
 *                      is currently being used.
 */
PJ_DECL(pj_sock_t) pjsip_tcp_transport_get_socket(pjsip_transport *transport);

/**
 * Start the TCP listener, if the listener is not started yet. This is useful
 * to start the listener manually, if listener was not started when 
 * PJSIP_TCP_TRANSPORT_DONT_CREATE_LISTENER is set to 0. 
 *
 * @param factory       The SIP TCP transport factory.
 *
 * @param local         The address where the listener should be bound to. 
 *                      Both IP interface address and port fields are optional.
 *                      If IP interface address is not specified, socket
 *                      will be bound to PJ_INADDR_ANY. If port is not
 *                      specified, socket will be bound to any port
 *                      selected by the operating system.
 *
 * @param a_name        The published address for the listener. 
 *                      It can be set using IP address or hostname.
 *                      If this argument is NULL, then the bound address will 
 *                      be used as the published address.
 *
 * @return              PJ_SUCCESS when the listener has been successfully
 *                      started.
 */
PJ_DECL(pj_status_t) pjsip_tcp_transport_lis_start(pjsip_tpfactory *factory,
                                                const pj_sockaddr *local,
                                                const pjsip_host_port *a_name);

/**
 * Restart the TCP listener. This will close the listener socket and recreate
 * the socket based on the config used when starting the transport.
 *
 * @param factory       The SIP TCP transport factory.
 * 
 * @param local         The address where the listener should be bound to.
 *                      Both IP interface address and port fields are optional.
 *                      If IP interface address is not specified, socket
 *                      will be bound to PJ_INADDR_ANY. If port is not
 *                      specified, socket will be bound to any port
 *                      selected by the operating system.
 *
 * @param a_name        The published address for the listener. 
 *                      It can be set using IP address or hostname.
 *                      If this argument is NULL, then the bound address will
 *                      be used as the published address.
 *
 * @return              PJ_SUCCESS when the listener has been successfully 
 *                      restarted.
 *
 */
PJ_DECL(pj_status_t) pjsip_tcp_transport_restart(pjsip_tpfactory *factory, 
                                                const pj_sockaddr *local,
                                                const pjsip_host_port *a_name);


PJ_END_DECL

/**
 * @}
 */

#endif  /* PJ_HAS_TCP */

#endif  /* __PJSIP_TRANSPORT_TCP_H__ */
