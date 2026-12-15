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
#include <pj/errno.h>
#include <pj/log.h>
#include <pj/ctype.h>
#include <pj/compat/socket.h>
#include <pj/string.h>

#if INCLUDE_ERRNO_TEST

#define THIS_FILE   "errno"

#if (defined(PJ_WIN32) && PJ_WIN32 != 0) || \
    (defined(PJ_WIN64) && PJ_WIN64 != 0)
#   include <windows.h>
#endif

#if defined(PJ_HAS_ERRNO_H) && PJ_HAS_ERRNO_H != 0
#   include <errno.h>
#endif

static void trim_newlines(char *s)
{
    while (*s) {
        if (*s == '\r' || *s == '\n')
            *s = ' ';
        ++s;
    }
}

int my_strncasecmp(const char *s1, const char *s2, int max_len)
{
    while (*s1 && *s2 && max_len > 0) {
        if (pj_tolower(*s1) != pj_tolower(*s2))
            return -1;
        ++s1;
        ++s2;
        --max_len;
    }
    return 0;
}

const char *my_stristr(const char *whole, const char *part)
{
    int part_len = (int)strlen(part);
    while (*whole) {
        if (my_strncasecmp(whole, part, part_len) == 0)
            return whole;
        ++whole;
    }
    return NULL;
}

#if (defined(PJ_WIN32) && PJ_WIN32 != 0) || \
    (defined(PJ_WIN64) && PJ_WIN64 != 0)
/*
 * Win32 system messages can be longer than the caller's buffer. Check that
 * pj_strerror() stays inside the buffer and returns a consistent string.
 * The guard is filled with newlines because a wrong trailing newline
 * strip would write over them. The overrun only occurs in builds that
 * define UNICODE.
 */
static int win32_long_msg_test(void)
{
    struct {
        char buf[PJ_ERR_MSG_SIZE];
        char guard[64];
    } s;
    unsigned code;

    for (code = 1; code < 1000; ++code) {
        pj_str_t msg;
        unsigned i;

        pj_memset(&s, '\n', sizeof(s));
        msg = pj_strerror(PJ_STATUS_FROM_OS(code), s.buf, sizeof(s.buf));

        for (i = 0; i < sizeof(s.guard); ++i) {
            if (s.guard[i] != '\n') {
                PJ_LOG(3,(THIS_FILE, "...error: buffer overrun, os error %u",
                          code));
                return -50;
            }
        }
        if (msg.slen < 1 || msg.slen >= (pj_ssize_t)sizeof(s.buf) ||
            msg.slen != (pj_ssize_t)strlen(s.buf) ||
            s.buf[msg.slen-1] == '\n' || s.buf[msg.slen-1] == '\r')
        {
            PJ_LOG(3,(THIS_FILE, "...error: bad message, os error %u",
                      code));
            return -60;
        }
    }
    return 0;
}
#endif

/* Unused error space for a test handler */
#define TEST_ERRNO_START    (PJ_ERRNO_START_USER + PJ_ERRNO_SPACE_SIZE*20)

#define TEST_STATIC_MSG     "Static error message"

/* A handler that does not terminate buf: an empty result with buf left
 * untouched, a length beyond the buffer, or a string outside buf.
 */
static pj_str_t unterminated_strerror(pj_status_t status, char *buf,
                                      pj_size_t bufsize)
{
    pj_str_t errstr;

    if (status == TEST_ERRNO_START + 2)
        return pj_str(TEST_STATIC_MSG);

    errstr.ptr = buf;
    errstr.slen = (status == TEST_ERRNO_START) ? 0 :
                  (pj_ssize_t)bufsize + 10;
    return errstr;
}

/* pj_strerror() must return a handler's result in buf, terminated. */
static int handler_result_test(void)
{
    char buf[16];
    pj_str_t msg;
    pj_status_t status;

    status = pj_register_strerror(TEST_ERRNO_START, 3,
                                  &unterminated_strerror);
    if (status != PJ_SUCCESS) {
        PJ_LOG(3,(THIS_FILE, "...error: pj_register_strerror() failed"));
        return -70;
    }

    pj_memset(buf, 'x', sizeof(buf));
    msg = pj_strerror(TEST_ERRNO_START, buf, sizeof(buf));
    if (msg.ptr != buf || msg.slen != 0 || buf[0] != '\0') {
        PJ_LOG(3,(THIS_FILE, "...error: empty handler result not "
                  "terminated"));
        return -71;
    }

    pj_memset(buf, 'x', sizeof(buf));
    msg = pj_strerror(TEST_ERRNO_START + 1, buf, sizeof(buf));
    if (msg.ptr != buf || msg.slen != (pj_ssize_t)sizeof(buf) - 1 ||
        buf[sizeof(buf) - 1] != '\0')
    {
        PJ_LOG(3,(THIS_FILE, "...error: long handler result not "
                  "truncated"));
        return -72;
    }

    pj_memset(buf, 'x', sizeof(buf));
    msg = pj_strerror(TEST_ERRNO_START + 2, buf, sizeof(buf));
    if (msg.ptr != buf || msg.slen != (pj_ssize_t)sizeof(buf) - 1 ||
        buf[sizeof(buf) - 1] != '\0' ||
        pj_ansi_strncmp(buf, TEST_STATIC_MSG, sizeof(buf) - 1) != 0)
    {
        PJ_LOG(3,(THIS_FILE, "...error: handler result outside buf not "
                  "copied"));
        return -73;
    }

    return 0;
}

int errno_test(void)
{
    enum { CUT = 6 };
    pj_status_t rc = 0;
    char errbuf[256];

    PJ_LOG(3,(THIS_FILE, "...errno test: check the msg carefully"));

    PJ_UNUSED_ARG(rc);
    
    /* 
     * Windows platform error. 
     */
#   ifdef ERROR_INVALID_DATA
    rc = PJ_STATUS_FROM_OS(ERROR_INVALID_DATA);
    pj_set_os_error(rc);

    /* Whole */
#if defined(PJ_STRERROR_USE_WIN_GET_THREAD_LOCALE) && (PJ_STRERROR_USE_WIN_GET_THREAD_LOCALE==1) && (WINVER >= 0x0500)
    LCID lcid = GetThreadLocale();
    /* set en_US thread locale to obtain "invalid" in errbuff */
    BOOL res = SetThreadLocale(MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT));
    PJ_UNUSED_ARG(res);
#endif
    pj_strerror(rc, errbuf, sizeof(errbuf));
#if defined(PJ_STRERROR_USE_WIN_GET_THREAD_LOCALE) && (PJ_STRERROR_USE_WIN_GET_THREAD_LOCALE==1) && (WINVER >= 0x0500)
    /* restore thread locale now */
    SetThreadLocale(lcid);
#endif
    trim_newlines(errbuf);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=ERROR_INVALID_DATA: '%s'", errbuf));
    if (my_stristr(errbuf, "invalid") == NULL) {
        PJ_LOG(3, (THIS_FILE, 
                   "...error: expecting \"invalid\" string in the msg"));
#ifndef PJ_WIN32_WINCE
        return -20;
#endif
    }

    /* Cut version. */
    pj_strerror(rc, errbuf, CUT);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=ERROR_INVALID_DATA (cut): '%s'", errbuf));
#   endif

    /*
     * Unix errors
     */
#   if defined(EINVAL) && !defined(PJ_SYMBIAN) && !defined(PJ_WIN32) \
       && !defined(PJ_WIN64)

    rc = PJ_STATUS_FROM_OS(EINVAL);
    pj_set_os_error(rc);

    /* Whole */
    pj_strerror(rc, errbuf, sizeof(errbuf));
    trim_newlines(errbuf);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=EINVAL: '%s'", errbuf));
    if (my_stristr(errbuf, "invalid") == NULL) {
        PJ_LOG(3, (THIS_FILE, 
                   "...error: expecting \"invalid\" string in the msg"));
        return -30;
    }

    /* Cut */
    pj_strerror(rc, errbuf, CUT);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=EINVAL (cut): '%s'", errbuf));
#   endif

    /* 
     * Windows WSA errors
     */
#   ifdef WSAEINVAL
    rc = PJ_STATUS_FROM_OS(WSAEINVAL);
    pj_set_os_error(rc);

    /* Whole */
    pj_strerror(rc, errbuf, sizeof(errbuf));
    trim_newlines(errbuf);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=WSAEINVAL: '%s'", errbuf));
    if (my_stristr(errbuf, "invalid") == NULL) {
        PJ_LOG(3, (THIS_FILE, 
                   "...error: expecting \"invalid\" string in the msg"));
        return -40;
    }

    /* Cut */
    pj_strerror(rc, errbuf, CUT);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=WSAEINVAL (cut): '%s'", errbuf));
#   endif

#if (defined(PJ_WIN32) && PJ_WIN32 != 0) || \
    (defined(PJ_WIN64) && PJ_WIN64 != 0)
    rc = win32_long_msg_test();
    if (rc != 0)
        return (int)rc;
#endif

    pj_strerror(PJ_EBUG, errbuf, sizeof(errbuf));
    PJ_LOG(3,(THIS_FILE, "...msg for rc=PJ_EBUG: '%s'", errbuf));
    if (my_stristr(errbuf, "BUG") == NULL) {
        PJ_LOG(3, (THIS_FILE, 
                   "...error: expecting \"BUG\" string in the msg"));
        return -20;
    }

    pj_strerror(PJ_EBUG, errbuf, CUT);
    PJ_LOG(3,(THIS_FILE, "...msg for rc=PJ_EBUG, cut at %d chars: '%s'",
              CUT, errbuf));

    rc = handler_result_test();
    if (rc != 0)
        return (int)rc;

    /* Perror */
    pj_perror(3, THIS_FILE, PJ_SUCCESS, "...testing %s", "pj_perror");
    PJ_PERROR(3,(THIS_FILE, PJ_SUCCESS, "...testing %s", "PJ_PERROR"));

    return 0;
}


#endif  /* INCLUDE_ERRNO_TEST */


