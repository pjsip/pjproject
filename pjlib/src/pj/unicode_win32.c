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
#include <pj/unicode.h>
#include <pj/assert.h>
#include <pj/errno.h>
#include <pj/math.h>
#include <pj/string.h>
#include <windows.h>
#include <limits.h>


PJ_DEF(wchar_t*) pj_ansi_to_unicode(const char *s, int len,
                                    wchar_t *buf, int buf_count)
{
    PJ_ASSERT_RETURN(s && buf, NULL);

    len = MultiByteToWideChar(CP_ACP, 0, s, len, 
                              buf, buf_count);
    if (buf_count) {
        if (len < buf_count)
            buf[len] = 0;
        else
            buf[len-1] = 0;
    }

    return buf;
}


PJ_DEF(char*) pj_unicode_to_ansi( const wchar_t *wstr, pj_ssize_t len,
                                  char *buf, int buf_size)
{
    PJ_ASSERT_RETURN(wstr && buf, NULL);

    len = WideCharToMultiByte(CP_ACP, 0, wstr, (int)len, buf, buf_size, 
                              NULL, NULL);
    if (buf_size) {
        if (len < buf_size)
            buf[len] = '\0';
        else
            buf[len-1] = '\0';
    }

    return buf;
}


PJ_DEF(pj_status_t) pj_unicode_to_ansi2(const wchar_t *wstr, pj_ssize_t len,
                                        char *buf, pj_size_t buf_size,
                                        const pj_unicode_conv_param *prm,
                                        pj_size_t *out_len)
{
    pj_unicode_conv_param default_prm;
    pj_ssize_t i = 0;
    pj_size_t used = 0;
    pj_status_t status = PJ_SUCCESS;

    if (out_len)
        *out_len = 0;
    PJ_ASSERT_RETURN(wstr && buf && buf_size > 0, PJ_EINVAL);

    if (!prm) {
        pj_unicode_conv_param_default(&default_prm);
        prm = &default_prm;
    }

    /* One code point per call: ANSI code pages are stateless, so this
     * gives a prefix of the full conversion without converting it whole.
     * Stop at the end of the input (the NUL when len < 0, so the input is
     * never scanned ahead) or when only the NUL slot is left: a space of 0
     * would put WideCharToMultiByte() into size-query mode.
     */
    while ((len < 0 ? wstr[i] != 0 : i < len) && used < buf_size - 1) {
        int units = 1;
        int n;

        /* A surrogate pair goes in one call: a lone half converts to a
         * replacement character. wstr[i + 1] is in bounds: i + 1 < len, or
         * at most the NUL when len < 0.
         */
        if (wstr[i] >= 0xD800 && wstr[i] <= 0xDBFF &&
            (len < 0 || i + 1 < len) &&
            wstr[i + 1] >= 0xDC00 && wstr[i + 1] <= 0xDFFF)
        {
            units = 2;
        }
        n = WideCharToMultiByte(CP_ACP, 0, wstr + i, units, buf + used,
                                (int)PJ_MIN(buf_size - 1 - used, INT_MAX),
                                NULL, NULL);
        if (n <= 0) {
            DWORD err = GetLastError();

            if (err == ERROR_INSUFFICIENT_BUFFER)
                status = PJ_ETOOSMALL;
            else
                status = PJ_RETURN_OS_ERROR(err);
            break;
        }
        used += n;
        i += units;
    }
    if (status == PJ_SUCCESS && (len < 0 ? wstr[i] != 0 : i < len))
        status = PJ_ETOOSMALL;

    if (status != PJ_SUCCESS && prm->on_overflow != PJ_UNICODE_CONV_TRUNCATE)
        used = 0;
    buf[used] = '\0';
    if (out_len)
        *out_len = used;

    return status;
}

