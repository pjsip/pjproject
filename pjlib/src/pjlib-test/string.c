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
#include <pj/string.h>
#include <pj/assert.h>
#include <pj/errno.h>
#include <pj/guid.h>
#include <pj/pool.h>
#include <pj/log.h>
#include <pj/os.h>
#include "test.h"

#if defined(PJ_WIN32) && PJ_WIN32 != 0
#   include <pj/unicode.h>
#   include <limits.h>
#endif

#define THIS_FILE       "string.c"

/**
 * \page page_pjlib_string_test Test: String
 *
 * This file provides implementation of \b string_test(). It tests the
 * functionality of the string API.
 *
 * \section string_test_sec Scope of the Test
 *
 * API tested:
 *  - pj_str()
 *  - pj_strcmp()
 *  - pj_strcmp2()
 *  - pj_stricmp()
 *  - pj_strlen()
 *  - pj_strncmp()
 *  - pj_strnicmp()
 *  - pj_strchr()
 *  - pj_strdup()
 *  - pj_strdup2()
 *  - pj_strcpy()
 *  - pj_strcat()
 *  - pj_strtrim()
 *  - pj_utoa()
 *  - pj_strtoul()
 *  - pj_strtoul2()
 *  - pj_create_random_string()
 *  - ... and mode..
 *
 * This file is <b>pjlib-test/string.c</b>
 *
 * \include pjlib-test/string.c
 */

#if INCLUDE_STRING_TEST

#ifdef _MSC_VER
#   pragma warning(disable: 4204)
#endif

#define HELLO_WORLD     "Hello World"
#define HELLO_WORLD_LEN 11
#define JUST_HELLO      "Hello"
#define JUST_HELLO_LEN  5
#define UL_VALUE        3456789012UL

#if 1
/* See if both integers have the same sign */
PJ_INLINE(int) cmp(const char *expr, int i, int j)
{
    int r = !((i>0 && j>0) || (i<0 && j<0) || (i==0 && j==0));
    if (r) {
        PJ_LOG(3,(THIS_FILE,"   error: %s: expecting %d, got %d", expr, j, i));
    }
    return r;
}
#else
/* For strict comparison, must be equal */
PJ_INLINE(int) cmp(const char *expr, int i, int j)
{
    PJ_UNUSED_ARG(expr);
    return i!=j;
}
#endif

#define C(expr, res)    cmp(#expr, expr, res)

static int stricmp_test(void)
{
/* This specificly tests and benchmark pj_stricmp(), pj_stricmp_alnum().
 * In addition, it also tests pj_stricmp2(), pj_strnicmp(), and 
 * pj_strnicmp2().
 */
#define STRTEST(res,res2,S1,S2,code)    \
            do { \
                s1.ptr=S1; s1.slen=(S1)?len:0; \
                s2.ptr=S2; s2.slen=(S2)?len:0; \
                pj_get_timestamp(&t1); \
                if (C(pj_stricmp(&s1,&s2),res)) return code; \
                pj_get_timestamp(&t2); \
                pj_sub_timestamp(&t2, &t1); \
                pj_add_timestamp(&e1, &t2); \
                pj_get_timestamp(&t1); \
                if (C(pj_stricmp_alnum(&s1,&s2),res)) return code-1; \
                pj_get_timestamp(&t2); \
                pj_sub_timestamp(&t2, &t1); \
                pj_add_timestamp(&e2, &t2); \
                if (C(pj_stricmp2(&s1,S2),res2)) return code*10; \
                if (C(pj_strnicmp(&s1,&s2,len),res)) return code*100; \
                if (C(pj_strnicmp2(&s1,S2,len),res)) return code*1000; \
            } while (0)

    char *buf;
    pj_str_t s1, s2;
    pj_timestamp t1, t2, e1, e2, zero;
    pj_uint32_t c1, c2;
    int len;

    e1.u32.hi = e1.u32.lo = e2.u32.hi = e2.u32.lo = 0;

    pj_thread_sleep(0);

#define SNULL 0

    /* Compare empty strings. */
    len=0;
    STRTEST( 0, 0, "","",-500);
    STRTEST( 0, 0, SNULL,"",-502);
    STRTEST( 0, 0, "",SNULL,-504);
    STRTEST( 0, 0, SNULL,SNULL,-506);
    STRTEST( 0, -1, "hello","world",-508);

    /* equal, length=1 
     * use buffer to simulate non-aligned string.
     */
    buf = "a""A";
    len=1;
    STRTEST( 0,  -1, "a",buf+0,-510);
    STRTEST( 0,  0, "a",buf+1,-512);
    STRTEST(-1, -1, "O", "P", -514);
    STRTEST(-1, -1, SNULL, "a", -516);
    STRTEST( 1,  1, "a", SNULL, -518);

    /* equal, length=2 
     * use buffer to simulate non-aligned string.
     */
    buf = "aa""Aa""aA""AA";
    len=2;
    STRTEST( 0, -1, "aa",buf+0,-520);
    STRTEST( 0, -1, "aa",buf+2,-522);
    STRTEST( 0, -1, "aa",buf+4,-524);
    STRTEST( 0, 0, "aa",buf+6,-524);

    /* equal, length=3 
     * use buffer to simulate non-aligned string.
     */
    buf = "aaa""Aaa""aAa""aaA""AAa""aAA""AaA""AAA";
    len=3;
    STRTEST( 0, -1, "aaa",buf+0,-530);
    STRTEST( 0, -1, "aaa",buf+3,-532);
    STRTEST( 0, -1, "aaa",buf+6,-534);
    STRTEST( 0, -1, "aaa",buf+9,-536);
    STRTEST( 0, -1, "aaa",buf+12,-538);
    STRTEST( 0, -1, "aaa",buf+15,-540);
    STRTEST( 0, -1, "aaa",buf+18,-542);
    STRTEST( 0, 0, "aaa",buf+21,-534);

    /* equal, length=4 */
    len=4;
    STRTEST( 0, 0, "aaaa","aaaa",-540);
    STRTEST( 0, 0, "aaaa","Aaaa",-542);
    STRTEST( 0, 0, "aaaa","aAaa",-544);
    STRTEST( 0, 0, "aaaa","aaAa",-546);
    STRTEST( 0, 0, "aaaa","aaaA",-548);
    STRTEST( 0, 0, "aaaa","AAaa",-550);
    STRTEST( 0, 0, "aaaa","aAAa",-552);
    STRTEST( 0, 0, "aaaa","aaAA",-554);
    STRTEST( 0, 0, "aaaa","AaAa",-556);
    STRTEST( 0, 0, "aaaa","aAaA",-558);
    STRTEST( 0, 0, "aaaa","AaaA",-560);
    STRTEST( 0, 0, "aaaa","AAAa",-562);
    STRTEST( 0, 0, "aaaa","aAAA",-564);
    STRTEST( 0, 0, "aaaa","AAaA",-566);
    STRTEST( 0, 0, "aaaa","AaAA",-568);
    STRTEST( 0, 0, "aaaa","AAAA",-570);

    /* equal, length=5 */
    buf = "aaaAa""AaaaA""AaAaA""AAAAA";
    len=5;
    STRTEST( 0, -1, "aaaaa",buf+0,-580);
    STRTEST( 0, -1, "aaaaa",buf+5,-582);
    STRTEST( 0, -1, "aaaaa",buf+10,-584);
    STRTEST( 0, 0, "aaaaa",buf+15,-586);

    /* not equal, length=1 */
    len=1;
    STRTEST( -1, -1, "a", "b", -600);

    /* not equal, length=2 */
    buf = "ab""ba";
    len=2;
    STRTEST( -1, -1, "aa", buf+0, -610);
    STRTEST( -1, -1, "aa", buf+2, -612);

    /* not equal, length=3 */
    buf = "aab""aba""baa";
    len=3;
    STRTEST( -1, -1, "aaa", buf+0, -620);
    STRTEST( -1, -1, "aaa", buf+3, -622);
    STRTEST( -1, -1, "aaa", buf+6, -624);

    /* not equal, length=4 */
    buf = "aaab""aaba""abaa""baaa";
    len=4;
    STRTEST( -1, -1, "aaaa", buf+0, -630);
    STRTEST( -1, -1, "aaaa", buf+4, -632);
    STRTEST( -1, -1, "aaaa", buf+8, -634);
    STRTEST( -1, -1, "aaaa", buf+12, -636);

    /* not equal, length=5 */
    buf="aaaab""aaaba""aabaa""abaaa""baaaa";
    len=5;
    STRTEST( -1, -1, "aaaaa", buf+0, -640);
    STRTEST( -1, -1, "aaaaa", buf+5, -642);
    STRTEST( -1, -1, "aaaaa", buf+10, -644);
    STRTEST( -1, -1, "aaaaa", buf+15, -646);
    STRTEST( -1, -1, "aaaaa", buf+20, -648);

    zero.u32.hi = zero.u32.lo = 0;
    c1 = pj_elapsed_cycle(&zero, &e1);
    c2 = pj_elapsed_cycle(&zero, &e2);

    if (c1 < c2) {
        PJ_LOG(3,("", "  info: pj_stricmp_alnum is slower than pj_stricmp!"));
        //return -700;
    }

    /* Avoid division by zero */
    if (c2 == 0) c2=1;
    
    PJ_LOG(3, ("", "  time: stricmp=%u, stricmp_alnum=%u (speedup=%d.%02dx)", 
                   c1, c2,
                   (c1 * 100 / c2) / 100,
                   (c1 * 100 / c2) % 100));
    return 0;
#undef STRTEST
}

/* This tests pj_strcmp(), pj_strcmp2(), pj_strncmp(), pj_strncmp2() */
static int strcmp_test(void)
{
#define STR_TEST(res,S1,S2,code)    \
            do { \
                s1.ptr=S1; s1.slen=S1?len:0; \
                s2.ptr=S2; s2.slen=S2?len:0; \
                if (C(pj_strcmp(&s1,&s2),res)) return code; \
                if (C(pj_strcmp2(&s1,S2),res)) return code-1; \
                if (C(pj_strncmp(&s1,&s2,len),res)) return code-2; \
                if (C(pj_strncmp2(&s1,S2,len),res)) return code-3; \
            } while (0)

    pj_str_t s1, s2;
    int len;
    
    /* Test with length == 0 */
    len=0;
    STR_TEST(0, "", "", -400);
    STR_TEST(0, SNULL, "", -405);
    STR_TEST(0, "", SNULL, -410);
    STR_TEST(0, SNULL, SNULL, -415);
    STR_TEST(0, "hello", "", -420);
    STR_TEST(0, "hello", SNULL, -425);

    /* Test with length != 0 */
    len = 2;
    STR_TEST(0, "12", "12", -430);
    STR_TEST(1, "12", "1", -435);
    STR_TEST(-1, "1", "12", -440);
    STR_TEST(-1, SNULL, "12", -445);
    STR_TEST(1, "12", SNULL, -450);

    return 0;

#undef STR_TEST
}

static int verify_strxcpy(const char *src, int dst_size, int exp_ret, 
                          const char *exp_dst)
{
    char dst[6];
    const char GUARDS[2] = {'@', '\0'};
    int i, ig, ret;

    PJ_ASSERT_RETURN(src && dst_size <= 5, -700);

    for (ig=0; ig<(int)sizeof(GUARDS); ++ig) {
        char GUARD = GUARDS[ig];

        memset(dst, GUARD, sizeof(dst));

        ret = pj_ansi_strxcpy(dst, src, dst_size);

        /* verify return value */
        if (ret != exp_ret) {
            PJ_LOG(3,("", "  strxcpy \"%s\", dst_size=%d: ret %d != %d",
                    src, dst_size, ret, exp_ret));
            return -704;
        }

        /* expected dst content */
        if (exp_dst) {
            if (strcmp(dst, exp_dst)) {
                PJ_LOG(3,("", "  strxcpy \"%s\", dst_size=%d: "
                              "dst content mismatch: \"%s\"!=\"%s\"",  
                              src, dst_size, dst, exp_dst));
                return -708;
            }
        }

        /* verify not writing pass buffer */
        for (i=exp_dst?(int)strlen(exp_dst)+1:0; i<(int)sizeof(dst); ++i) {
            if (dst[i] != GUARD) {
                PJ_LOG(3,("", "  strxcpy \"%s\", dst_size=%d: overflow at %d",
                              src, dst_size, i));
                return -710;
            }
        }
    }

    return 0;
}

static int strxcpy_test(void)
{
    int rc;
#define CHECK_(src, dst_size, exp_ret, exp_dst)   \
               rc = verify_strxcpy(src, dst_size, exp_ret, exp_dst); \
               if (rc) return rc

    CHECK_( "",     0, -PJ_ETOOBIG, NULL);
    CHECK_( "a",    0, -PJ_ETOOBIG, NULL);

    {
        /* special test 1 (dst contains null) */
        char dst[4];
        pj_bzero(dst, sizeof(dst));
        rc = pj_ansi_strxcpy(dst, "a", 1);
        if (rc != -PJ_ETOOBIG) {
            PJ_LOG(3,("", "  pj_ansi_strxcpy special test 1: ret %d!=%d",
                    rc, -PJ_ETOOBIG));
            return -700;
        }
    }

    CHECK_( "",     1, 0, "");
    CHECK_( "a",    1, -PJ_ETOOBIG, "");
    CHECK_( "ab",   1, -PJ_ETOOBIG, "");
    CHECK_( "abcd", 1, -PJ_ETOOBIG, "");

    CHECK_( "abc",  2, -PJ_ETOOBIG, "a");
    CHECK_( "ab",   2, -PJ_ETOOBIG, "a");
    CHECK_( "a",    2, 1, "a");
    CHECK_( "",     2, 0, "");

    CHECK_( "abcd", 3, -PJ_ETOOBIG, "ab");
    CHECK_( "abc",  3, -PJ_ETOOBIG, "ab");
    CHECK_( "ab",   3, 2, "ab");
    CHECK_( "a",    3, 1, "a");
    CHECK_( "",     3, 0, "");

    CHECK_( "abcde", 4, -PJ_ETOOBIG, "abc");
    CHECK_( "abcd",  4, -PJ_ETOOBIG, "abc");
    CHECK_( "abc",   4, 3, "abc");
    CHECK_( "ab",    4, 2, "ab");
    CHECK_( "a",     4, 1, "a");
    CHECK_( "",      4, 0, "");

    CHECK_( "abcdef", 5, -PJ_ETOOBIG, "abcd");
    CHECK_( "abcde",  5, -PJ_ETOOBIG, "abcd");
    CHECK_( "abcd",   5, 4, "abcd");
    CHECK_( "abc",    5, 3, "abc");
    CHECK_( "ab",     5, 2, "ab");
    CHECK_( "a",      5, 1, "a");
    CHECK_( "",       5, 0, "");

#undef CHECK_

    return 0;
}

static int verify_strxcpy2(const pj_str_t *src, int dst_size, int exp_ret,
                           const char *exp_dst)
{
    char dst[6];
    const char GUARDS[2] = {'@', '\0'};
    int i, ret, ig;

    PJ_ASSERT_RETURN(src && dst_size <= 5, -720);

    for (ig=0; ig<(int)sizeof(GUARDS); ++ig) {
        char GUARD = GUARDS[ig];

        memset(dst, GUARD, sizeof(dst));

        ret = pj_ansi_strxcpy2(dst, src, dst_size);

        /* verify return value */
        if (ret != exp_ret) {
            PJ_LOG(3,("", "  strxcpy2 \"%.*s\" slen=%ld, dst_size=%d: "
                          "ret %d!=%d",
                          (int)src->slen, src->ptr, (long)src->slen, dst_size,
                          ret, exp_ret));
            return -724;
        }

        /* expected dst content */
        if (exp_dst) {
            if (strcmp(dst, exp_dst)) {
                PJ_LOG(3,("", "  strxcpy2 \"%.*s\" slen=%ld, dst_size=%d: "
                            "dst content mismatch: \"%s\"!=\"%s\"",  
                            (int)src->slen, src->ptr, (long)src->slen, dst_size, dst,
                            exp_dst));
                return -726;
            }
        }

        /* verify not writing pass buffer */
        for (i=dst_size; i<(int)sizeof(dst); ++i) {
            if (dst[i] != GUARD) {
                PJ_LOG(3,("", "  strxcpy2 \"%.*s\" slen=%ld, dst_size=%d: "
                            "overflow at %d (chr %d)",
                            (int)src->slen, src->ptr, (long)src->slen, dst_size, i,
                            (char)(dst[i] & 0xFF)));
                return -728;
            }
        }
    }

    return 0;
}


static int strxcpy2_test(void)
{
    pj_str_t src;
    char nulls[6];
    int rc;

    pj_bzero(nulls, sizeof(nulls));

#define CHECK2_(s, src_len, dst_size, exp_ret, exp_dst)   \
                src.ptr = s; src.slen = src_len; \
                rc = verify_strxcpy2(&src, dst_size, exp_ret, exp_dst); \
                if (rc) return rc

    CHECK2_( NULL,   0, 0, -PJ_ETOOBIG, NULL);
    CHECK2_( "a!",   1, 0, -PJ_ETOOBIG, NULL);

    CHECK2_( "abc!", 3, 1, -PJ_ETOOBIG, "");
    CHECK2_( "ab!",  2, 1, -PJ_ETOOBIG, "");

    /* note for test below: although src contains null and the strlen
       of result (i.e. dst) is zero, strxcpy2 would still return 
       -PJ_ETOOBIG because the required buffer size is assumed to
       be 2 (one for the src->ptr content (although the content is a
       null character), one for the null terminator)
    */
    CHECK2_( nulls,  1, 1, 0, "");
    CHECK2_( "a!",   1, 1, -PJ_ETOOBIG, "");
    CHECK2_( "a",    1, 1, -PJ_ETOOBIG, "");
    CHECK2_( "",     0, 1, 0, "");
    CHECK2_( NULL,   0, 1, 0, "");

    CHECK2_( "abc",  3, 2, -PJ_ETOOBIG, "a");
    CHECK2_( "ab",   2, 2, -PJ_ETOOBIG, "a");
    CHECK2_( "a!",   1, 2, 1, "a");
    CHECK2_( nulls,  1, 2, 0, "");
    CHECK2_( "!",    0, 2, 0, "");
    CHECK2_( NULL,   0, 2, 0, "");

    CHECK2_( "abc",  3, 3, -PJ_ETOOBIG, "ab");
    CHECK2_( "ab",   3, 3, 2, "ab");
    CHECK2_( nulls,  3, 3, 0, "");
    CHECK2_( "abc",  2, 3, 2, "ab");
    CHECK2_( "ab",   2, 3, 2, "ab");
    CHECK2_( "a",    2, 3, 1, "a");
    CHECK2_( nulls,  2, 3, 0, "");
    CHECK2_( "a",    1, 3, 1, "a");
    CHECK2_( "",     1, 3, 0, "");
    CHECK2_( "",     0, 3, 0, "");
    CHECK2_( NULL,   0, 3, 0, "");

    CHECK2_( "abcde",5, 4, -PJ_ETOOBIG, "abc");
    CHECK2_( "abcd", 4, 4, -PJ_ETOOBIG, "abc");
    CHECK2_( "abc",  4, 4, 3, "abc");
    CHECK2_( "ab",   4, 4, 2, "ab");
    CHECK2_( "a",    4, 4, 1, "a");
    CHECK2_( nulls,  4, 4, 0, "");
    CHECK2_( "abc",  3, 4, 3, "abc");
    CHECK2_( "ab",   3, 4, 2, "ab");
    CHECK2_( "ab",   2, 4, 2, "ab");
    CHECK2_( "a",    2, 4, 1, "a");
    CHECK2_( "",     2, 4, 0, "");
    CHECK2_( nulls,  2, 4, 0, "");
    CHECK2_( "a",    1, 4, 1, "a");
    CHECK2_( nulls,  1, 4, 0, "");
    CHECK2_( "a",    0, 4, 0, "");
    CHECK2_( "",     0, 4, 0, "");
    CHECK2_( NULL,   0, 4, 0, "");

#undef CHECK2_

    return 0;
}


static int verify_strxcat(const char *cdst, const char *src, int dst_size,
                          int exp_ret, const char *exp_dst)
{
    char dst[6];
    const char GUARDS[2] = {'@', '\0'};
    int i, ret, ig;

    PJ_ASSERT_RETURN(src && strlen(cdst) <= 4, -730);
    PJ_ASSERT_RETURN((int)strlen(cdst) < dst_size ||
                     (strlen(cdst)==0 && dst_size==0), -731);

    for (ig=0; ig<(int)sizeof(GUARDS); ++ig) {
        char GUARD = GUARDS[ig];
        
        memset(dst, GUARD, sizeof(dst));
        if (dst_size) {
            ret = pj_ansi_strxcpy(dst, cdst, dst_size);
            PJ_ASSERT_RETURN(ret==(int)strlen(cdst), -732);
        }

        ret = pj_ansi_strxcat(dst, src, dst_size);

        /* verify return value */
        if (ret != exp_ret) {
            PJ_LOG(3,("", "  strxcat \"%s\", \"%s\", dst_size=%d: ret %d!=%d",
                    cdst, src, dst_size, ret, exp_ret));
            return -734;
        }

        /* expected dst content */
        if (exp_dst) {
            if (strcmp(dst, exp_dst)) {
                PJ_LOG(3,("", "  strxcat \"%s\", \"%s\", dst_size=%d: "
                            "dst content mismatch: \"%s\"!=\"%s\"",  
                            cdst, src, dst_size, dst, exp_dst));
                return -736;
            }
        }

        /* verify not writing past buffer */
        for (i=exp_dst?(int)strlen(exp_dst)+1:0; i<(int)sizeof(dst); ++i) {
            if (dst[i] != GUARD) {
                PJ_LOG(3,("", "  strxcat \"%s\", \"%s\", dst_size=%d: "
                            "overflow at %d",
                            cdst, src, dst_size, i));
                return -738;
            }
        }
    }

    return 0;
}


static int strxcat_test(void)
{
    int rc;
#define CHECK3_(dst, src, dst_size, exp_ret, exp_dst)   \
               rc = verify_strxcat(dst, src, dst_size, exp_ret, exp_dst); \
               if (rc) return rc

    CHECK3_( "", "",     0, -PJ_ETOOBIG, NULL);
    CHECK3_( "", "a",    0, -PJ_ETOOBIG, NULL);

    CHECK3_( "", "",     1, 0, "");
    CHECK3_( "", "a",    1, -PJ_ETOOBIG, "");

    CHECK3_( "", "a",    2, 1, "a");
    CHECK3_( "", "ab",   2, -PJ_ETOOBIG, "a");
    CHECK3_( "0", "",    2, 1, "0");
    CHECK3_( "0", "a",   2, -PJ_ETOOBIG, "0");

    CHECK3_( "", "a",    3, 1, "a");
    CHECK3_( "", "ab",   3, 2, "ab");
    CHECK3_( "", "abc",  3, -PJ_ETOOBIG, "ab");
    CHECK3_( "0", "",    3, 1, "0");
    CHECK3_( "0", "a",   3, 2, "0a");
    CHECK3_( "0", "ab",  3, -PJ_ETOOBIG, "0a");
    CHECK3_( "01", "",   3, 2, "01");
    CHECK3_( "01", "a",  3, -PJ_ETOOBIG, "01");
    CHECK3_( "01", "ab", 3, -PJ_ETOOBIG, "01");

    CHECK3_( "", "a",     4, 1, "a");
    CHECK3_( "", "ab",    4, 2, "ab");
    CHECK3_( "", "abc",   4, 3, "abc");
    CHECK3_( "", "abcd",  4, -PJ_ETOOBIG, "abc");
    CHECK3_( "0", "",     4, 1, "0");
    CHECK3_( "0", "a",    4, 2, "0a");
    CHECK3_( "0", "ab",   4, 3, "0ab");
    CHECK3_( "0", "abc",  4, -PJ_ETOOBIG, "0ab");
    CHECK3_( "01", "",    4, 2, "01");
    CHECK3_( "01", "a",   4, 3, "01a");
    CHECK3_( "01", "ab",  4, -PJ_ETOOBIG, "01a");
    CHECK3_( "01", "abc", 4, -PJ_ETOOBIG, "01a");
    CHECK3_( "012", "",   4, 3, "012");
    CHECK3_( "012", "a",  4, -PJ_ETOOBIG, "012");
    CHECK3_( "012", "ab", 4, -PJ_ETOOBIG, "012");
    CHECK3_( "012", "abc",4, -PJ_ETOOBIG, "012");

#undef CHECK3_
    return 0;
}

#if defined(PJ_WIN32) && PJ_WIN32 != 0
/* Expected values come from the full conversion, so the test holds for
 * any ANSI code page.
 */
#define FILL_OUT() (pj_memset(out, 'x', sizeof(out) - 1), \
                    out[sizeof(out) - 1] = '\0')

/* A negative pol passes a NULL prm */
static pj_status_t to_ansi2(const wchar_t *ws, pj_ssize_t len, char *buf,
                            pj_size_t size, int pol, pj_size_t *out_len)
{
    pj_unicode_conv_param prm;

    pj_unicode_conv_param_default(&prm);
    if (pol >= 0)
        prm.on_overflow = (pj_unicode_conv_overflow)pol;
    return pj_unicode_to_ansi2(ws, len, buf, size, pol < 0 ? NULL : &prm,
                               out_len);
}

static int unicode_to_ansi2_test(void)
{
    enum { SIZE = 16, TRUNC = PJ_UNICODE_CONV_TRUNCATE,
           FAIL = PJ_UNICODE_CONV_FAIL, NULL_PRM = -1 };
    static const int policies[] = { TRUNC, FAIL, NULL_PRM };
    static const wchar_t mixed[] = L"Ab\x00e9\x00fc \x3042\x30a2\x6f22"
                                   L"\x5b57 \xd83c\xdfa7 z\x00df";
    static const wchar_t embedded[] = L"abc\0def";
    static const wchar_t split_pair[] = L"a\xd800\0\xdc00";
    static const wchar_t cut_pair[] = L"a\xd83c\xdfa7";
    static const int ascii_len[] = { SIZE - 1, SIZE, SIZE + 1, 200 };
    wchar_t ws[256];
    char ascii[256], full[256], cp[16], out[256];
    pj_size_t out_len;
    pj_status_t status;
    int i, j, k, n, exp_n, size, full_len, mixed_len, units, cp_len;

    for (i = 0; i < (int)PJ_ARRAY_SIZE(ascii_len); ++i) {
        for (n = 0; n < ascii_len[i]; ++n) {
            ascii[n] = (char)('a' + n % 26);
            ws[n] = (wchar_t)ascii[n];
        }
        ws[n] = 0;
        for (j = 0; j < (int)PJ_ARRAY_SIZE(policies); ++j) {
            for (k = 0; k < 2; ++k) {
                if (n <= SIZE - 1)
                    exp_n = n;
                else
                    exp_n = (policies[j] == TRUNC) ? SIZE - 1 : 0;
                FILL_OUT();
                status = to_ansi2(ws, k ? -1 : n, out, SIZE, policies[j],
                                  &out_len);
                if (status != (n <= SIZE - 1 ? PJ_SUCCESS : PJ_ETOOSMALL))
                    return -400 - i;
                if (out_len != (pj_size_t)exp_n ||
                    (int)strlen(out) != exp_n ||
                    pj_memcmp(out, ascii, exp_n) != 0)
                {
                    return -404 - i;
                }
            }
        }
    }

    mixed_len = (int)wcslen(mixed);
    pj_unicode_to_ansi(mixed, mixed_len, full, sizeof(full));
    full_len = (int)strlen(full);
    for (size = 1; size <= 40; ++size) {
        for (j = 0; j < (int)PJ_ARRAY_SIZE(policies); ++j) {
            for (k = 0; k < 2; ++k) {
                FILL_OUT();
                status = to_ansi2(mixed, k ? -1 : mixed_len, out, size,
                                  policies[j], &out_len);
                n = (int)strlen(out);
                if (status != (full_len <= size - 1 ? PJ_SUCCESS :
                                                      PJ_ETOOSMALL))
                {
                    return -410;
                }
                if (n > size - 1 || out[size] != 'x' ||
                    out_len != (pj_size_t)n || pj_memcmp(out, full, n) != 0)
                {
                    return -411;
                }
                if (status == PJ_SUCCESS && n != full_len)
                    return -412;
                if (status != PJ_SUCCESS && policies[j] != TRUNC && n != 0)
                    return -413;
                /* No code point needs more than 4 bytes in any ANSI code
                 * page
                 */
                if (status != PJ_SUCCESS && policies[j] == TRUNC &&
                    size - 1 - n >= 4)
                {
                    return -414;
                }
            }
        }
    }

    /* Each code point of mixed[] after SIZE - 2 bytes: a one-byte code
     * point fills the last slot, a multi-byte one misses it.
     */
    for (i = 0; i < mixed_len; i += units) {
        units = (mixed[i] >= 0xD800 && mixed[i] <= 0xDBFF) ? 2 : 1;
        pj_unicode_to_ansi(mixed + i, units, cp, sizeof(cp));
        cp_len = (int)strlen(cp);
        for (n = 0; n < SIZE - 2; ++n)
            ws[n] = L'a';
        pj_memcpy(ws + n, mixed + i, units * sizeof(wchar_t));
        ws[n + units] = 0;
        for (j = 0; j < (int)PJ_ARRAY_SIZE(policies); ++j) {
            for (k = 0; k < 2; ++k) {
                if (cp_len == 1)
                    exp_n = SIZE - 1;
                else
                    exp_n = (policies[j] == TRUNC) ? SIZE - 2 : 0;
                FILL_OUT();
                status = to_ansi2(ws, k ? -1 : SIZE - 2 + units, out, SIZE,
                                  policies[j], &out_len);
                if (status != (cp_len == 1 ? PJ_SUCCESS : PJ_ETOOSMALL))
                    return -420;
                if (out_len != (pj_size_t)exp_n ||
                    (int)strlen(out) != exp_n ||
                    (exp_n && (int)strspn(out, "a") < SIZE - 2) ||
                    (cp_len == 1 && out[SIZE - 2] != cp[0]))
                {
                    return -421;
                }
            }
        }
    }

    /* Size 6 keeps a conversion that misses the NUL inside the array */
    FILL_OUT();
    status = to_ansi2(embedded, -1, out, 6, TRUNC, &out_len);
    if (status != PJ_SUCCESS || out_len != 3 || strcmp(out, "abc") != 0)
        return -430;
    FILL_OUT();
    status = to_ansi2(embedded, 7, out, SIZE, FAIL, &out_len);
    if (status != PJ_SUCCESS || out_len != 7 ||
        pj_memcmp(out, "abc\0def", 8) != 0)
    {
        return -431;
    }

    pj_unicode_to_ansi(split_pair, 2, full, sizeof(full));
    n = (int)strlen(full);
    FILL_OUT();
    status = to_ansi2(split_pair, -1, out, n + 2, TRUNC, &out_len);
    if (status != PJ_SUCCESS || out_len != (pj_size_t)n ||
        strcmp(out, full) != 0)
    {
        return -432;
    }

    /* An explicit len that ends inside a surrogate pair */
    pj_unicode_to_ansi(cut_pair, 2, full, sizeof(full));
    n = (int)strlen(full);
    FILL_OUT();
    status = to_ansi2(cut_pair, 2, out, SIZE, TRUNC, &out_len);
    if (status != PJ_SUCCESS || out_len != (pj_size_t)n ||
        strcmp(out, full) != 0)
    {
        return -433;
    }

    for (j = 0; j < (int)PJ_ARRAY_SIZE(policies); ++j) {
        for (k = 0; k < 2; ++k) {
            FILL_OUT();
            status = to_ansi2(L"abc", k ? -1 : 3, out, 1, policies[j],
                              &out_len);
            if (status != PJ_ETOOSMALL || out[0] != '\0' || out[1] != 'x' ||
                out_len != 0)
            {
                return -440;
            }
        }
    }
    FILL_OUT();
    status = to_ansi2(L"", -1, out, 1, FAIL, &out_len);
    if (status != PJ_SUCCESS || out[0] != '\0' || out_len != 0)
        return -441;

    FILL_OUT();
    status = to_ansi2(L"abc", -1, out, 2, TRUNC, NULL);
    if (status != PJ_ETOOSMALL || strcmp(out, "a") != 0)
        return -442;

    /* The space passed per call must not wrap when cast to int; only
     * four bytes are written.
     */
    FILL_OUT();
    status = to_ansi2(L"abc", -1, out, (pj_size_t)INT_MAX + 2, TRUNC,
                      &out_len);
    if (status != PJ_SUCCESS || out_len != 3 || strcmp(out, "abc") != 0)
        return -443;

#ifdef NDEBUG
    out_len = 1;
    status = to_ansi2(NULL, -1, out, SIZE, TRUNC, &out_len);
    if (status != PJ_EINVAL || out_len != 0)
        return -450;
    out_len = 1;
    status = to_ansi2(L"abc", -1, NULL, SIZE, TRUNC, &out_len);
    if (status != PJ_EINVAL || out_len != 0)
        return -451;
    out_len = 1;
    status = to_ansi2(L"abc", -1, out, 0, TRUNC, &out_len);
    if (status != PJ_EINVAL || out_len != 0)
        return -452;
#endif

    return 0;
}
#undef FILL_OUT
#endif

/* Verify that the constant time comparisons report exactly the same
 * equality as their variable time counterparts, including on the byte
 * values that the branchless case folding in pj_strieq_ct() has to get
 * right ('@' vs '`', '[' vs '{', and the digits).
 */
static int ct_compare_test(void)
{
    static const char ref[] = "5d41402abc4b2a76b9719d911017c592";
    static const char *same[] = {
        "5d41402abc4b2a76b9719d911017c592",   /* identical                */
        "5D41402ABC4B2A76B9719D911017C592",   /* all upper case           */
        "5d41402ABC4b2a76B9719d911017c592"    /* mixed case               */
    };
    static const char *diff[] = {
        "6d41402abc4b2a76b9719d911017c592",   /* first character differs  */
        "5d41402abc4b2a76b9719d911017c593",   /* last character differs   */
        "5d41402abc4b2a86b9719d911017c592"    /* middle character differs */
    };
    enum { REF_LEN = sizeof(ref) - 1 };
    pj_str_t s1, s2;
    unsigned i;
    char c1, c2;

    /* pj_memeq_ct() */
    if (!pj_memeq_ct(ref, ref, REF_LEN))
        return -800;
    if (!pj_memeq_ct(ref, "x", 0))
        return -801;
    for (i=0; i<PJ_ARRAY_SIZE(diff); ++i) {
        if (pj_memeq_ct(ref, diff[i], REF_LEN))
            return -802 - (int)i;
    }

    /* pj_strieq_ct() agrees with pj_stricmp() on equality */
    s1 = pj_str((char*)ref);
    for (i=0; i<PJ_ARRAY_SIZE(same); ++i) {
        s2 = pj_str((char*)same[i]);
        if (!pj_strieq_ct(&s1, &s2) || pj_stricmp(&s1, &s2) != 0)
            return -810 - (int)i;
    }
    for (i=0; i<PJ_ARRAY_SIZE(diff); ++i) {
        s2 = pj_str((char*)diff[i]);
        if (pj_strieq_ct(&s1, &s2) || pj_stricmp(&s1, &s2) == 0)
            return -820 - (int)i;
    }

    /* A length mismatch is never equal, whatever the shared prefix is */
    s2 = pj_str((char*)ref);
    s2.slen--;
    if (pj_strieq_ct(&s1, &s2))
        return -830;

    /* Empty strings are equal */
    s1.slen = s2.slen = 0;
    if (!pj_strieq_ct(&s1, &s2))
        return -831;

    /* Case folding must match pj_stricmp() for every printable byte, so
     * that no non-letter pair such as '@'/'`' is treated as equal.
     */
    s1.ptr = &c1;
    s1.slen = 1;
    s2.ptr = &c2;
    s2.slen = 1;
    for (i=0x20; i<0x7f; ++i) {
        c1 = (char)i;
        c2 = (char)(i ^ 0x20);
        if (pj_strieq_ct(&s1, &s2) != (pj_stricmp(&s1, &s2)==0))
            return -840 - (int)i;
    }

    return 0;
}


/* Random strings: exactly the requested length, and only the characters that
 * the generator is meant to use.
 */
static int random_string_test(void)
{
    char buf[PJ_GUID_MAX_LENGTH + 2];
    pj_str_t guid;
    unsigned len, i;

    for (len=0; len<=PJ_GUID_MAX_LENGTH; ++len) {
        pj_memset(buf, '#', sizeof(buf));
        PJ_TEST_TRUE(pj_create_random_string(buf+1, len)==buf+1, NULL,
                     return -900);
        PJ_TEST_TRUE(buf[0]=='#' && buf[len+1]=='#',
                     "write outside the string", return -901);
        for (i=1; i<=len; ++i)
            PJ_TEST_TRUE(pj_isxdigit(buf[i]), "not a hex digit", return -902);
    }

    pj_memset(buf, '#', sizeof(buf));
    guid.ptr = buf+1;
    PJ_TEST_TRUE(pj_generate_unique_string(&guid)==&guid, NULL, return -910);
    PJ_TEST_TRUE(guid.slen==(pj_ssize_t)PJ_GUID_STRING_LENGTH, NULL,
                 return -911);
    PJ_TEST_TRUE(buf[0]=='#' && buf[guid.slen+1]=='#',
                 "write outside the GUID", return -912);
    for (i=1; i<=(unsigned)guid.slen; ++i)
        PJ_TEST_TRUE(pj_isalnum(buf[i]) || buf[i]=='-' || buf[i]=='.',
                     "not a GUID character", return -913);

    return 0;
}

int string_test(void)
{
    const pj_str_t hello_world = { HELLO_WORLD, HELLO_WORLD_LEN };
    const pj_str_t just_hello = { JUST_HELLO, JUST_HELLO_LEN };
    pj_str_t s1, s2, s3, s4, s5;
    enum { RCOUNT = 10, RLEN = 16 };
    pj_str_t random[RCOUNT];
    pj_pool_t *pool;
    int i;

    pool = pj_pool_create(mem, SNULL, 4096, 0, SNULL);
    if (!pool) return -5;
    
    /* 
     * pj_str(), pj_strcmp(), pj_stricmp(), pj_strlen(), 
     * pj_strncmp(), pj_strchr() 
     */
    s1 = pj_str(HELLO_WORLD);
    if (pj_strcmp(&s1, &hello_world) != 0)
        return -10;
    if (pj_stricmp(&s1, &hello_world) != 0)
        return -20;
    if (pj_strcmp(&s1, &just_hello) <= 0)
        return -30;
    if (pj_stricmp(&s1, &just_hello) <= 0)
        return -40;
    if (pj_strlen(&s1) != strlen(HELLO_WORLD))
        return -50;
    if (pj_strncmp(&s1, &hello_world, 5) != 0)
        return -60;
    if (pj_strnicmp(&s1, &hello_world, 5) != 0)
        return -70;
    if (pj_strchr(&s1, HELLO_WORLD[1]) != s1.ptr+1)
        return -80;

    /* 
     * pj_strdup() 
     */
    if (!pj_strdup(pool, &s2, &s1))
        return -100;
    if (pj_strcmp(&s1, &s2) != 0)
        return -110;
    
    /* 
     * pj_strcpy(), pj_strcat() 
     */
    s3.ptr = (char*) pj_pool_alloc(pool, 256);
    if (!s3.ptr) 
        return -200;
    pj_strcpy(&s3, &s2);
    pj_strcat(&s3, &just_hello);

    if (pj_strcmp2(&s3, HELLO_WORLD JUST_HELLO) != 0)
        return -210;

    /* 
     * pj_strdup2(), pj_strtrim(). 
     */
    pj_strdup2(pool, &s4, " " HELLO_WORLD "\t ");
    pj_strtrim(&s4);
    if (pj_strcmp2(&s4, HELLO_WORLD) != 0)
        return -250;

    /* 
     * pj_utoa() 
     */
    s5.ptr = (char*) pj_pool_alloc(pool, 16);
    if (!s5.ptr)
        return -270;
    s5.slen = pj_utoa(UL_VALUE, s5.ptr);

    /* 
     * pj_strtoul() 
     */
    if (pj_strtoul(&s5) != UL_VALUE)
        return -280;

    /*
     * pj_strtoul2()
     */
    s5 = pj_str("123456");

    pj_strtoul2(&s5, SNULL, 10);        /* Crash test */

    if (pj_strtoul2(&s5, &s4, 10) != 123456UL)
        return -290;
    if (s4.slen != 0)
        return -291;
    if (pj_strtoul2(&s5, &s4, 16) != 0x123456UL)
        return -292;

    s5 = pj_str("0123ABCD");
    if (pj_strtoul2(&s5, &s4, 10) != 123)
        return -293;
    if (s4.slen != 4)
        return -294;
    if (s4.ptr == SNULL || *s4.ptr != 'A')
        return -295;
    if (pj_strtoul2(&s5, &s4, 16) != 0x123ABCDUL)
        return -296;
    if (s4.slen != 0)
        return -297;

    /* 
     * pj_create_random_string() 
     * Check that no duplicate strings are returned.
     */
    for (i=0; i<RCOUNT; ++i) {
        int j;
        
        random[i].ptr = (char*) pj_pool_alloc(pool, RLEN);
        if (!random[i].ptr)
            return -320;

        random[i].slen = RLEN;
        pj_create_random_string(random[i].ptr, RLEN);

        for (j=0; j<i; ++j) {
            if (pj_strcmp(&random[i], &random[j])==0)
                return -330;
        }
    }

    /* Done. */
    pj_pool_release(pool);

    /* Random string test. */
    i = random_string_test();
    if (i != 0)
        return i;

    /* Case sensitive comparison test. */
    i = strcmp_test();
    if (i != 0)
        return i;

    /* Caseless comparison test. */
    i = stricmp_test();
    if (i != 0)
        return i;

    /* strxcpy test */
    i = strxcpy_test();
    if (i != 0)
        return i;

    /* strxcpy2 test */
    i = strxcpy2_test();
    if (i != 0)
        return i;

    /* strxcat test */
    i = strxcat_test();
    if (i != 0)
        return i;

#if defined(PJ_WIN32) && PJ_WIN32 != 0
    i = unicode_to_ansi2_test();
    if (i != 0)
        return i;
#endif

    /* constant time comparison test */
    i = ct_compare_test();
    if (i != 0)
        return i;

    return 0;
}

#else
/* To prevent warning about "translation unit is empty"
 * when this test is disabled. 
 */
int dummy_string_test;
#endif  /* INCLUDE_STRING_TEST */

