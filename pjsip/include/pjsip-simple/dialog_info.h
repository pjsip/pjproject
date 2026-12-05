/*
 * Copyright (C) 2024-2026 Teluu Inc. (http://www.teluu.com)
 * Copyright (C) 2013 Maxim Kondratenko <max.kondr@gmail.com>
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
#ifndef __PJSIP_SIMPLE_DIALOG_INFO_H__
#define __PJSIP_SIMPLE_DIALOG_INFO_H__

/**
 * @file dialog_info.h
 * @brief Dialog-Info Information Data Format (RFC 4235)
 */
#include <pjsip-simple/types.h>
#include <pjlib-util/xml.h>

PJ_BEGIN_DECL


/**
 * @defgroup PJSIP_SIMPLE_DIALOG_INFO Dialog-Info Data Format (RFC 4235)
 * @ingroup PJSIP_SIMPLE
 * @brief Support for Dialog-Info Information Data Format (RFC 4235)
 * @{
 *
 * This file provides tools for manipulating Dialog-Info Information Data
 * Format as described in RFC 4235.
 */
/** A dialog-info document: its root dialog-info element, as an XML node. */
typedef struct pj_xml_node pjsip_dlg_info_dialog_info;

/** A dialog element of a dialog-info document. */
typedef struct pj_xml_node pjsip_dlg_info_dialog;

/** The local participant element of a dialog element. */
typedef struct pj_xml_node pjsip_dlg_info_local;

/** The remote participant element of a dialog element. */
typedef struct pj_xml_node pjsip_dlg_info_remote;


/* Operation tables, not used by the implementation. */
/** @cond */
typedef struct pjsip_dlg_info_local_op
{
    void (*construct)(pj_pool_t *, pjsip_dlg_info_local *);

    const pj_str_t * (*get_identity)(const pjsip_dlg_info_local *);
    void (*set_identity)(pj_pool_t *pool, const pjsip_dlg_info_local *,
                         const pj_str_t *);

    const pj_str_t * (*get_identity_display)(const pjsip_dlg_info_local*);
    void (*set_identity_display)(pj_pool_t *pool, const pjsip_dlg_info_local *,
                                 const pj_str_t *);

    const pj_str_t * (*get_target_uri)(const pjsip_dlg_info_local*);
    void (*set_target_uri)(pj_pool_t *pool, const pjsip_dlg_info_local *,
                           const pj_str_t *);
} pjsip_dlg_info_local_op;

typedef struct pjsip_dlg_info_remote_op
{
    void (*construct)(pj_pool_t *, pjsip_dlg_info_remote *);

    const pj_str_t * (*get_identity)(const pjsip_dlg_info_remote *);
    void (*set_identity)(pj_pool_t *pool, const pjsip_dlg_info_remote *,
                         const pj_str_t *);

    const pj_str_t * (*get_identity_display)(const pjsip_dlg_info_remote*);
    void (*set_identity_display)(pj_pool_t *pool, const pjsip_dlg_info_remote*,
                                 const pj_str_t *);

    const pj_str_t * (*get_target_uri)(const pjsip_dlg_info_remote*);
    void (*set_target_uri)(pj_pool_t *pool, const pjsip_dlg_info_remote *,
                           const pj_str_t *);
} pjsip_dlg_info_remote_op;

typedef struct pjsip_dlg_info_dialog_op
{
    void (*construct)(pj_pool_t *, pjsip_dlg_info_dialog *, const pj_str_t *);

    const pj_str_t * (*get_id)(const pjsip_dlg_info_dialog *);
    void (*set_id)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                   const pj_str_t *);

    const pj_str_t * (*get_call_id)(const pjsip_dlg_info_dialog *);
    void (*set_call_id)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                        const pj_str_t *);

    const pj_str_t * (*get_remote_tag)(const pjsip_dlg_info_dialog *);
    void (*set_remote_tag)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                           const pj_str_t *);

    const pj_str_t * (*get_local_tag)(const pjsip_dlg_info_dialog *);
    void (*set_local_tag)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                          const pj_str_t *);

    const pj_str_t * (*get_direction)(const pjsip_dlg_info_dialog *);
    void (*set_direction)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                          const pj_str_t *);

    const pj_str_t * (*get_state)(const pjsip_dlg_info_dialog *);
    void (*set_state)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                      const pj_str_t *);

    const pj_str_t * (*get_duration)(const pjsip_dlg_info_dialog *);
    void (*set_duration)(pj_pool_t *pool, const pjsip_dlg_info_dialog *,
                         const pj_str_t *);

    pjsip_dlg_info_local* (*get_local)(const pjsip_dlg_info_dialog *);
    pjsip_dlg_info_local* (*set_local)(pj_pool_t *pool,
                                       const pjsip_dlg_info_dialog *,
                                       const pjsip_dlg_info_local *);

    pjsip_dlg_info_remote* (*get_remote)(const pjsip_dlg_info_dialog *);
    pjsip_dlg_info_remote* (*set_remote)(pj_pool_t *pool,
                                        const pjsip_dlg_info_dialog *,
                                        const pjsip_dlg_info_remote *);
} pjsip_dlg_info_dialog_op;

typedef struct pjsip_dlg_info_dialog_info_op
{
    void (*construct)(pj_pool_t *, pjsip_dlg_info_dialog_info *,
                     const pj_str_t *, const pj_str_t *, const pj_str_t *);

    const pj_str_t * (*get_state)(const pjsip_dlg_info_dialog_info *);
    void (*set_state)(pj_pool_t *pool, const pjsip_dlg_info_dialog_info *,
                      const pj_str_t *);

    const pj_str_t * (*get_version)(const pjsip_dlg_info_dialog_info *);
    void (*set_version)(pj_pool_t *pool, const pjsip_dlg_info_dialog_info *,
                        const pj_str_t *);

    const pj_str_t * (*get_entity)(const pjsip_dlg_info_dialog_info *);
    void (*set_entity)(pj_pool_t *pool, const pjsip_dlg_info_dialog_info *,
                       const pj_str_t *);

    pjsip_dlg_info_dialog* (*get_dialog)(const pjsip_dlg_info_dialog_info *);
    void (*set_dialog)(pj_pool_t *pool, const pjsip_dlg_info_dialog_info *,
                       const pjsip_dlg_info_dialog * );
} pjsip_dlg_info_dialog_info_op;

/** @endcond */


/******************************************************************************
 * Top level API for managing dialog-info document.
 *****************************************************************************/
/**
 * Create a dialog-info document.
 *
 * @param pool         Pool to allocate memory.
 * @param version      The version attribute.
 * @param state        The state attribute: "full" or "partial".
 * @param entity       The entity attribute: the URI of the monitored user.
 * @return             The dialog-info document.
 */
PJ_DECL(pjsip_dlg_info_dialog_info *)
pjsip_dlg_info_create(pj_pool_t *pool, const pj_str_t *version,
                      const pj_str_t *state, const pj_str_t *entity);

/**
 * Parse a dialog-info document.
 *
 * @param pool         Pool to allocate memory.
 * @param text         The XML text.
 * @param len          Length of the text.
 * @return             The dialog-info document, or NULL if the text is not a
 *                     valid dialog-info document.
 */
PJ_DECL(pjsip_dlg_info_dialog_info *) 
pjsip_dlg_info_parse(pj_pool_t *pool, char *text, int len);

/**
 * Print a dialog-info document as XML.
 *
 * @param dialog_info  The dialog-info document.
 * @param buf          Buffer to print to.
 * @param len          Size of the buffer.
 * @return             The number of characters printed, or -1 if the buffer
 *                     is too small.
 */
PJ_DECL(int)
pjsip_dlg_info_print(const pjsip_dlg_info_dialog_info *dialog_info,
                     char *buf, int len);

/******************************************************************************
 * API for managing Dialog-info node.
 *****************************************************************************/
/**
 * Initialize a dialog-info node, with its version, state and entity
 * attributes.
 */
PJ_DECL(void) 
pjsip_dlg_info_dialog_info_construct(pj_pool_t *pool,
                                     pjsip_dlg_info_dialog_info *dialog_info,
                                     const pj_str_t *version,
                                     const pj_str_t *state,
                                     const pj_str_t *entity);

/**
 * Get the state attribute of a dialog-info node, or an empty string if it has
 * none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_info_get_state(pjsip_dlg_info_dialog_info *dialog_info);

/** Set the state attribute of a dialog-info node. */
PJ_DECL(void)
pjsip_dlg_info_dialog_info_set_state(pj_pool_t *pool,
                                     pjsip_dlg_info_dialog_info *dialog_info,
                                     const pj_str_t *state);

/**
 * Get the version attribute of a dialog-info node, or an empty string if it
 * has none.
 */
PJ_DECL(const pj_str_t *) 
pjsip_dlg_info_dialog_info_get_version(pjsip_dlg_info_dialog_info *dlg_info);

/** Set the version attribute of a dialog-info node. */
PJ_DECL(void)
pjsip_dlg_info_dialog_info_set_version(pj_pool_t *pool,
                                       pjsip_dlg_info_dialog_info *dialog_info,
                                       const pj_str_t *version);

/**
 * Get the entity attribute of a dialog-info node, or an empty string if it
 * has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_info_get_entity(pjsip_dlg_info_dialog_info *dialog_info);

/** Set the entity attribute of a dialog-info node. */
PJ_DECL(void)
pjsip_dlg_info_dialog_info_set_entity(pj_pool_t *pool,
                                      pjsip_dlg_info_dialog_info *dialog_info,
                                      const pj_str_t *entity);

/**
 * Add a dialog element, with the specified id, to a dialog-info node.
 *
 * @return             The new dialog element.
 */
PJ_DECL(pjsip_dlg_info_dialog *)
pjsip_dlg_info_dialog_info_add_dialog(pj_pool_t *pool,
                                      pjsip_dlg_info_dialog_info *dialog_info,
                                      const pj_str_t *id);

/**
 * Get the first dialog element of a dialog-info node, or NULL if it has none.
 */
PJ_DECL(pjsip_dlg_info_dialog *)
pjsip_dlg_info_dialog_info_get_dialog(pjsip_dlg_info_dialog_info *dialog_info);

/******************************************************************************
 * API for managing Dialog node.
 *****************************************************************************/
/** Initialize a dialog element with the specified id. */
PJ_DECL(void) 
pjsip_dlg_info_dialog_construct(pj_pool_t *pool,
                                pjsip_dlg_info_dialog *dialog,
                                const pj_str_t *id);

/**
 * Get the id attribute of a dialog element, or an empty string if it has
 * none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_id(const pjsip_dlg_info_dialog *dialog);

/** Set the id attribute of a dialog element. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_id(pj_pool_t *pool,
                             pjsip_dlg_info_dialog *dialog,
                             const pj_str_t *id);

/**
 * Get the call-id attribute of a dialog element, or an empty string if it has
 * none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_call_id(const pjsip_dlg_info_dialog *dialog);

/** Set the call-id attribute of a dialog element. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_call_id(pj_pool_t *pool,
                                  pjsip_dlg_info_dialog *dialog,
                                  const pj_str_t *call_id);

/**
 * Get the remote-tag attribute of a dialog element, or an empty string if it
 * has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_remote_tag(const pjsip_dlg_info_dialog *dialog);

/** Set the remote-tag attribute of a dialog element. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_remote_tag(pj_pool_t *pool,
                                     pjsip_dlg_info_dialog *dialog,
                                     const pj_str_t *remote_tag);

/**
 * Get the local-tag attribute of a dialog element, or an empty string if it
 * has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_local_tag(const pjsip_dlg_info_dialog *dialog);

/** Set the local-tag attribute of a dialog element. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_local_tag(pj_pool_t *pool,
                                    pjsip_dlg_info_dialog *dialog,
                                    const pj_str_t *local_tag);

/**
 * Get the direction attribute of a dialog element ("initiator" or
 * "recipient"), or an empty string if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_direction(const pjsip_dlg_info_dialog *dialog);

/** Set the direction attribute of a dialog element. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_direction(pj_pool_t *pool,
                                    pjsip_dlg_info_dialog *dialog,
                                    const pj_str_t *direction);

/**
 * Get the state of a dialog element, such as "trying", "early", "confirmed"
 * or "terminated", or an empty string if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_state(pjsip_dlg_info_dialog *dialog);

/** Set the state of a dialog element. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_state(pj_pool_t *pool,
                                pjsip_dlg_info_dialog *dialog,
                                const pj_str_t *state);

/**
 * Get the duration of a dialog element, in seconds, or an empty string if it
 * has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_dialog_get_duration(pjsip_dlg_info_dialog *dialog);

/** Set the duration of a dialog element, in seconds. */
PJ_DECL(void)
pjsip_dlg_info_dialog_set_duration(pj_pool_t *pool,
                                   pjsip_dlg_info_dialog *dialog,
                                   const pj_str_t *duration);

/** Get the local element of a dialog element, or NULL if it has none. */
PJ_DECL(pjsip_dlg_info_local *)
pjsip_dlg_info_dialog_get_local(pjsip_dlg_info_dialog *dialog);

/**
 * Add an empty local element to a dialog element.
 *
 * @return             The new local element.
 */
PJ_DECL(pjsip_dlg_info_local *)
pjsip_dlg_info_dialog_add_local(pj_pool_t *pool,
                                pjsip_dlg_info_dialog *dialog);

/** Get the remote element of a dialog element, or NULL if it has none. */
PJ_DECL(pjsip_dlg_info_remote *)
pjsip_dlg_info_dialog_get_remote(pjsip_dlg_info_dialog *dialog);

/**
 * Add an empty remote element to a dialog element.
 *
 * @return             The new remote element.
 */
PJ_DECL(pjsip_dlg_info_remote *)
pjsip_dlg_info_dialog_add_remote(pj_pool_t *pool,
                                 pjsip_dlg_info_dialog *dialog);

/******************************************************************************
 * API for managing Local node.
 *****************************************************************************/
/** Initialize a local element. */
PJ_DECL(void)
 pjsip_dlg_info_local_construct(pj_pool_t *pool,
                                pjsip_dlg_info_local *local);

/**
 * Get the identity URI of a local element, or an empty string if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_local_get_identity(const pjsip_dlg_info_local *local);

/**
 * Set the identity URI of a local element, adding the identity element if it
 * has none.
 */
PJ_DECL(void)
pjsip_dlg_info_local_add_identity(pj_pool_t *pool,
                                  pjsip_dlg_info_local *local,
                                  const pj_str_t *identity);

/**
 * Get the display name of the identity of a local element, or an empty string
 * if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_local_get_identity_display(const pjsip_dlg_info_local *local);

/** Set the display name of the identity of a local element. */
PJ_DECL(void)
pjsip_dlg_info_local_set_identity_display(pj_pool_t *pool,
                                          pjsip_dlg_info_local *local,
                                          const pj_str_t *identity_display);

/**
 * Get the target URI of a local element, or an empty string if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_local_get_target_uri(const pjsip_dlg_info_local *local);

/** Set the target URI of a local element. */
PJ_DECL(void)
pjsip_dlg_info_local_set_target_uri(pj_pool_t *pool,
                                    pjsip_dlg_info_local *local,
                                    const pj_str_t *target_uri);

/******************************************************************************
 * API for managing Remote node.
 *****************************************************************************/
/** Initialize a remote element. */
PJ_DECL(void)
pjsip_dlg_info_remote_construct(pj_pool_t *pool,
                                pjsip_dlg_info_remote *remote);

/**
 * Get the identity URI of a remote element, or an empty string if it has
 * none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_remote_get_identity(const pjsip_dlg_info_remote *remote);

/**
 * Set the identity URI of a remote element, adding the identity element if it
 * has none.
 */
PJ_DECL(void)
pjsip_dlg_info_remote_add_identity(pj_pool_t *pool,
                                   pjsip_dlg_info_remote *remote,
                                   const pj_str_t *identity);

/**
 * Get the display name of the identity of a remote element, or an empty
 * string if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_remote_get_identity_display(const pjsip_dlg_info_remote *remote);

/** Set the display name of the identity of a remote element. */
PJ_DECL(void)
pjsip_dlg_info_remote_set_identity_display(pj_pool_t *pool,
                                           pjsip_dlg_info_remote *remote,
                                           const pj_str_t *identity_display);

/**
 * Get the target URI of a remote element, or an empty string if it has none.
 */
PJ_DECL(const pj_str_t *)
pjsip_dlg_info_remote_get_target_uri(const pjsip_dlg_info_remote *remote);

/** Set the target URI of a remote element. */
PJ_DECL(void)
pjsip_dlg_info_remote_set_target_uri(pj_pool_t *pool,
                                     pjsip_dlg_info_remote *remote,
                                     const pj_str_t *target_uri);

/**
 * @}
 */

PJ_END_DECL


#endif  /* __PJSIP_SIMPLE_DIALOG_INFO_H__ */
