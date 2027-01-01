/*
 * Copyright (C) 2013-2026 Teluu Inc. (http://www.teluu.com)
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

#define THIS_FILE       "json_test.c"

#if INCLUDE_JSON_TEST

#include <pjlib-util/json.h>
#include <pjlib-util/config.h>
#include <pj/log.h>
#include <pj/string.h>

static char json_doc1[] =
"{\
    \"Object\": {\
       \"Integer\":  800,\
       \"Negative\":  -12,\
       \"Float\": -7.2,\
       \"String\":  \"A\\tString with tab\",\
       \"Object2\": {\
           \"True\": true,\
           \"False\": false,\
           \"Null\": null\
       },\
       \"Array1\": [116, false, \"string\", {}],\
       \"Array2\": [\
            {\
                   \"Float\": 123.,\
            },\
            {\
                   \"Float\": 123.,\
            }\
       ]\
     },\
   \"Integer\":  800,\
   \"Array1\": [116, false, \"string\"]\
}\
";

static int json_verify_1()
{
    pj_pool_t *pool;
    pj_json_elem *elem;
    char *out_buf;
    unsigned size;
    pj_json_err_info err;

    pool = pj_pool_create(mem, "json", 1000, 1000, NULL);

    size = (unsigned)strlen(json_doc1);
    elem = pj_json_parse(pool, json_doc1, &size, &err);
    if (!elem) {
        PJ_LOG(1, (THIS_FILE, "  Error: json_verify_1() parse error"));
        goto on_error;
    }

    size = (unsigned)strlen(json_doc1) * 2;
    out_buf = pj_pool_alloc(pool, size);

    if (pj_json_write(elem, out_buf, &size)) {
        PJ_LOG(1, (THIS_FILE, "  Error: json_verify_1() write error"));
        goto on_error;
    }

    PJ_LOG(3,(THIS_FILE, "Json document:\n%s", out_buf));
    pj_pool_release(pool);
    return 0;

on_error:
    pj_pool_release(pool);
    return 10;
}


/* A document nested deeper than PJ_JSON_MAX_NESTING must be rejected rather
 * than overflowing the parser stack; one nested exactly at the limit must
 * still parse.
 */
static int json_verify_nesting()
{
    pj_pool_t *pool;
    pj_json_elem *elem;
    unsigned size, i;
    const unsigned too_deep = PJ_JSON_MAX_NESTING + 1;
    char buf[2 * (PJ_JSON_MAX_NESTING + 4) + 1];

    pool = pj_pool_create(mem, "json", 1000, 1000, NULL);

    /* Over the limit: "[[[...]]]" nested too_deep levels, expect rejection. */
    for (i = 0; i < too_deep; ++i)
        buf[i] = '[';
    for (i = 0; i < too_deep; ++i)
        buf[too_deep + i] = ']';
    buf[2 * too_deep] = '\0';
    size = 2 * too_deep;

    elem = pj_json_parse(pool, buf, &size, NULL);
    if (elem) {
        PJ_LOG(1, (THIS_FILE, "  Error: over-deep JSON was not rejected"));
        pj_pool_release(pool);
        return 20;
    }

    /* At the limit: must still parse successfully. */
    for (i = 0; i < PJ_JSON_MAX_NESTING; ++i)
        buf[i] = '[';
    for (i = 0; i < PJ_JSON_MAX_NESTING; ++i)
        buf[PJ_JSON_MAX_NESTING + i] = ']';
    buf[2 * PJ_JSON_MAX_NESTING] = '\0';
    size = 2 * PJ_JSON_MAX_NESTING;

    elem = pj_json_parse(pool, buf, &size, NULL);
    if (!elem) {
        PJ_LOG(1, (THIS_FILE, "  Error: max-depth JSON was rejected"));
        pj_pool_release(pool);
        return 21;
    }

    pj_pool_release(pool);
    return 0;
}


/* Writing a deeply nested object must not drive the writer's indent past its
 * buffer (a regression here is caught by ASan/valgrind CI builds).
 */
static int json_verify_write_indent()
{
    pj_pool_t *pool;
    pj_json_elem *root, *cur;
    pj_str_t name = pj_str("a");
    pj_str_t val = pj_str("x");
    char *out_buf;
    unsigned i, size;

    pool = pj_pool_create(mem, "json", 4000, 4000, NULL);

    root = PJ_POOL_ZALLOC_T(pool, pj_json_elem);
    pj_json_elem_obj(root, NULL);
    cur = root;
    /* 50 named-object levels -> indent hits its cap (old code overran it). */
    for (i = 0; i < 50; ++i) {
        pj_json_elem *child = PJ_POOL_ZALLOC_T(pool, pj_json_elem);
        pj_json_elem_obj(child, &name);
        pj_json_elem_add(cur, child);
        cur = child;
    }
    {
        pj_json_elem *leaf = PJ_POOL_ZALLOC_T(pool, pj_json_elem);
        pj_json_elem_string(leaf, &name, &val);
        pj_json_elem_add(cur, leaf);
    }

    size = 32768;
    out_buf = pj_pool_alloc(pool, size);
    if (pj_json_write(root, out_buf, &size)) {
        PJ_LOG(1, (THIS_FILE, "  Error: deep-object write failed"));
        pj_pool_release(pool);
        return 22;
    }

    pj_pool_release(pool);
    return 0;
}


/* Numbers that don't fit in an int, or that JSON can't represent */
static int json_verify_write_number()
{
    volatile float big = 3e38f;
    float inf = big * big;
    struct {
        float       val;
        const char *str;
    } t[8];
    unsigned i;

    t[0].val = 1.5f;            t[0].str = "1.500000";
    t[1].val = 2147483520.0f;   t[1].str = "2147483520";
    t[2].val = 2147483648.0f;   t[2].str = "2147483648.000000";
    t[3].val = -2147483648.0f;  t[3].str = "-2147483648";
    t[4].val = -2147483904.0f;  t[4].str = "-2147483904.000000";
    t[5].val = inf;             t[5].str = "null";
    t[6].val = -inf;            t[6].str = "null";
    t[7].val = inf - inf;       t[7].str = "null";

    for (i = 0; i < PJ_ARRAY_SIZE(t); ++i) {
        pj_json_elem elem;
        char buf[80];
        unsigned size = sizeof(buf);

        pj_json_elem_number(&elem, NULL, t[i].val);
        if (pj_json_write(&elem, buf, &size) ||
            size != strlen(t[i].str) || pj_memcmp(buf, t[i].str, size))
        {
            PJ_LOG(1, (THIS_FILE, "  Error: number %s written wrongly",
                       t[i].str));
            return 30 + i;
        }
    }

    return 0;
}


int json_test(void)
{
    int rc;

    rc = json_verify_1();
    if (rc)
        return rc;

    rc = json_verify_nesting();
    if (rc)
        return rc;

    rc = json_verify_write_indent();
    if (rc)
        return rc;

    rc = json_verify_write_number();
    if (rc)
        return rc;

    return 0;
}



#else
int json_dummy;
#endif
