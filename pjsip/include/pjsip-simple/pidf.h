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
#ifndef __PJSIP_SIMPLE_PIDF_H__
#define __PJSIP_SIMPLE_PIDF_H__

/**
 * @file pidf.h
 * @brief PIDF/Presence Information Data Format (RFC 3863)
 */
#include <pjsip-simple/types.h>
#include <pjlib-util/xml.h>

PJ_BEGIN_DECL


/**
 * @defgroup PJSIP_SIMPLE_PIDF PIDF/Presence Information Data Format (RFC 3863)
 * @ingroup PJSIP_SIMPLE
 * @brief Support for PIDF/Presence Information Data Format (RFC 3863)
 * @{
 *
 * This file provides tools for manipulating Presence Information Data 
 * Format (PIDF) as described in RFC 3863.
 */
/** A PIDF presence document: its root presence element, as an XML node. */
typedef struct pj_xml_node pjpidf_pres;

/** A tuple element of a presence document. */
typedef struct pj_xml_node pjpidf_tuple;

/** The status element of a tuple. */
typedef struct pj_xml_node pjpidf_status;

/** A note element of a presence document or a tuple. */
typedef struct pj_xml_node pjpidf_note;

/* Function tables of this API, not needed to use it. */
/** @cond */
typedef struct pjpidf_status_op
{
    void            (*construct)(pj_pool_t*, pjpidf_status*);
    pj_bool_t       (*is_basic_open)(const pjpidf_status*);
    void            (*set_basic_open)(pjpidf_status*, pj_bool_t);
} pjpidf_status_op;

typedef struct pjpidf_tuple_op
{
    void            (*construct)(pj_pool_t*, pjpidf_tuple*, const pj_str_t*);

    const pj_str_t* (*get_id)(const pjpidf_tuple* );
    void            (*set_id)(pj_pool_t*, pjpidf_tuple *, const pj_str_t*);

    pjpidf_status*  (*get_status)(pjpidf_tuple* );

    const pj_str_t* (*get_contact)(const pjpidf_tuple*);
    void            (*set_contact)(pj_pool_t*, pjpidf_tuple*, const pj_str_t*);
    void            (*set_contact_prio)(pj_pool_t*, pjpidf_tuple*, const pj_str_t*);
    const pj_str_t* (*get_contact_prio)(const pjpidf_tuple*);

    pjpidf_note*    (*add_note)(pj_pool_t*, pjpidf_tuple*, const pj_str_t*);
    pjpidf_note*    (*get_first_note)(pjpidf_tuple*);
    pjpidf_note*    (*get_next_note)(pjpidf_tuple*, pjpidf_note*);

    const pj_str_t* (*get_timestamp)(const pjpidf_tuple*);
    void            (*set_timestamp)(pj_pool_t*, pjpidf_tuple*, const pj_str_t*);
    void            (*set_timestamp_np)(pj_pool_t*,pjpidf_tuple*, pj_str_t*);

} pjpidf_tuple_op;

typedef struct pjpidf_pres_op
{
    void            (*construct)(pj_pool_t*, pjpidf_pres*, const pj_str_t*);

    pjpidf_tuple*   (*add_tuple)(pj_pool_t*, pjpidf_pres*, const pj_str_t*);
    pjpidf_tuple*   (*get_first_tuple)(pjpidf_pres*);
    pjpidf_tuple*   (*get_next_tuple)(pjpidf_pres*, pjpidf_tuple*);
    pjpidf_tuple*   (*find_tuple)(pjpidf_pres*, const pj_str_t*);
    void            (*remove_tuple)(pjpidf_pres*, pjpidf_tuple*);

    pjpidf_note*    (*add_note)(pj_pool_t*, pjpidf_pres*, const pj_str_t*);
    pjpidf_note*    (*get_first_note)(pjpidf_pres*);
    pjpidf_note*    (*get_next_note)(pjpidf_pres*, pjpidf_note*);

} pjpidf_pres_op;


extern struct pjpidf_op_desc
{
    pjpidf_pres_op      pres;
    pjpidf_tuple_op     tuple;
    pjpidf_status_op    status;
} pjpidf_op;

/** @endcond */


/******************************************************************************
 * Top level API for managing presence document. 
 *****************************************************************************/
/**
 * Create a PIDF presence document.
 *
 * @param pool         Pool to allocate memory.
 * @param entity       The entity attribute: the URI of the presentity.
 * @return             The presence document.
 */
PJ_DECL(pjpidf_pres*)    pjpidf_create(pj_pool_t *pool, const pj_str_t *entity);

/**
 * Parse a PIDF presence document.
 *
 * @param pool         Pool to allocate memory.
 * @param text         The XML text.
 * @param len          Length of the text.
 * @return             The presence document, or NULL if the text is not a
 *                     valid PIDF document.
 */
PJ_DECL(pjpidf_pres*)    pjpidf_parse(pj_pool_t *pool, char *text, int len);

/**
 * Print a PIDF presence document as XML.
 *
 * @param pres         The presence document.
 * @param buf          Buffer to print to.
 * @param len          Size of the buffer.
 * @return             The number of characters printed, or -1 if the buffer
 *                     is too small.
 */
PJ_DECL(int)             pjpidf_print(const pjpidf_pres* pres, char *buf, int len);


/******************************************************************************
 * API for managing Presence node.
 *****************************************************************************/
/**
 * Initialize a presence element, with the entity attribute and the PIDF
 * namespace.
 */
PJ_DECL(void)            pjpidf_pres_construct(pj_pool_t *pool, pjpidf_pres *pres,
                                               const pj_str_t *entity);

/**
 * Add a tuple element, with the specified id and a closed status, to a
 * presence element.
 *
 * @return             The new tuple element.
 */
PJ_DECL(pjpidf_tuple*)   pjpidf_pres_add_tuple(pj_pool_t *pool, pjpidf_pres *pres, 
                                               const pj_str_t *id);

/**
 * Get the first tuple element of a presence element, or NULL if it has none.
 */
PJ_DECL(pjpidf_tuple*)   pjpidf_pres_get_first_tuple(pjpidf_pres *pres);

/**
 * Get the tuple element after the specified one, or NULL if it is the last.
 */
PJ_DECL(pjpidf_tuple*)   pjpidf_pres_get_next_tuple(pjpidf_pres *pres, 
                                                    pjpidf_tuple *t);

/** Find the tuple element with the specified id, or NULL if none is found. */
PJ_DECL(pjpidf_tuple*)   pjpidf_pres_find_tuple(pjpidf_pres *pres, 
                                                const pj_str_t *id);

/** Remove a tuple element from a presence element. */
PJ_DECL(void)            pjpidf_pres_remove_tuple(pjpidf_pres *pres, 
                                                  pjpidf_tuple*);

/**
 * Add a note element, with the specified text, to a presence element.
 *
 * @return             The new note element.
 */
PJ_DECL(pjpidf_note*)    pjpidf_pres_add_note(pj_pool_t *pool, pjpidf_pres *pres, 
                                              const pj_str_t *text);

/**
 * Get the first note element of a presence element, or NULL if it has none.
 */
PJ_DECL(pjpidf_note*)    pjpidf_pres_get_first_note(pjpidf_pres *pres);

/**
 * Get the note element after the specified one, or NULL if it is the last.
 */
PJ_DECL(pjpidf_note*)    pjpidf_pres_get_next_note(pjpidf_pres*, pjpidf_note*);


/******************************************************************************
 * API for managing Tuple node.
 *****************************************************************************/
/** Initialize a tuple element, with the specified id and a closed status. */
PJ_DECL(void)            pjpidf_tuple_construct(pj_pool_t *pool, pjpidf_tuple *t,
                                                const pj_str_t *id);

/**
 * Get the id attribute of a tuple element, or an empty string if it has none.
 */
PJ_DECL(const pj_str_t*) pjpidf_tuple_get_id(const pjpidf_tuple *t );

/** Set the id attribute of a tuple element. */
PJ_DECL(void)            pjpidf_tuple_set_id(pj_pool_t *pool, pjpidf_tuple *t, 
                                             const pj_str_t *id);

/** Get the status element of a tuple element, or NULL if it has none. */
PJ_DECL(pjpidf_status*)  pjpidf_tuple_get_status(pjpidf_tuple *t);

/**
 * Get the contact URI of a tuple element, or an empty string if it has none.
 */
PJ_DECL(const pj_str_t*) pjpidf_tuple_get_contact(const pjpidf_tuple *t);

/** Set the contact URI of a tuple element. */
PJ_DECL(void)            pjpidf_tuple_set_contact(pj_pool_t *pool, pjpidf_tuple *t, 
                                                  const pj_str_t *contact);

/**
 * Set the priority attribute of the contact of a tuple element, a decimal
 * number from 0 to 1.
 */
PJ_DECL(void)            pjpidf_tuple_set_contact_prio(pj_pool_t *pool, pjpidf_tuple *t, 
                                                       const pj_str_t *prio);

/**
 * Get the priority attribute of the contact of a tuple element, or an empty
 * string if it has none.
 */
PJ_DECL(const pj_str_t*) pjpidf_tuple_get_contact_prio(const pjpidf_tuple *t);

/**
 * Add a note element, with the specified text, to a tuple element.
 *
 * @return             The new note element.
 */
PJ_DECL(pjpidf_note*)    pjpidf_tuple_add_note(pj_pool_t *pool, pjpidf_tuple *t,
                                               const pj_str_t *text);

/** Get the first note element of a tuple element, or NULL if it has none. */
PJ_DECL(pjpidf_note*)    pjpidf_tuple_get_first_note(pjpidf_tuple *t);

/**
 * Get the note element of a tuple element after the specified one, or NULL if
 * it is the last.
 */
PJ_DECL(pjpidf_note*)    pjpidf_tuple_get_next_note(pjpidf_tuple *t, pjpidf_note *n);

/**
 * Get the timestamp of a tuple element, or an empty string if it has none.
 */
PJ_DECL(const pj_str_t*) pjpidf_tuple_get_timestamp(const pjpidf_tuple *t);

/** Set the timestamp of a tuple element. */
PJ_DECL(void)            pjpidf_tuple_set_timestamp(pj_pool_t *pool, pjpidf_tuple *t,
                                                    const pj_str_t *ts);

/**
 * Set the timestamp of a tuple element without copying the string: the string
 * must stay valid as long as the document.
 */
PJ_DECL(void)            pjpidf_tuple_set_timestamp_np( pj_pool_t*, pjpidf_tuple *t,
                                                        pj_str_t *ts);


/******************************************************************************
 * API for managing Status node.
 *****************************************************************************/
/** Initialize a status element, with the basic status closed. */
PJ_DECL(void)            pjpidf_status_construct(pj_pool_t*, pjpidf_status*);

/** Check whether the basic status of a status element is open. */
PJ_DECL(pj_bool_t)       pjpidf_status_is_basic_open(const pjpidf_status*);

/** Set the basic status of a status element to open or closed. */
PJ_DECL(void)            pjpidf_status_set_basic_open(pjpidf_status*, pj_bool_t);


/**
 * @}
 */


PJ_END_DECL


#endif  /* __PJSIP_SIMPLE_PIDF_H__ */
