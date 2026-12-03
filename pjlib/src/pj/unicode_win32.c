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
#include <pj/string.h>
#include <windows.h>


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


PJ_DEF(char*) pj_unicode_to_ansi_trunc(const wchar_t *wstr, pj_ssize_t len,
                                       char *buf, int buf_size)
{
    pj_ssize_t i = 0;
    int used = 0;

    PJ_ASSERT_RETURN(wstr && buf && buf_size > 0, NULL);
    if (len < 0)
        len = (pj_ssize_t)wcslen(wstr);

    /* One code point per call: ANSI code pages are stateless, so this
     * gives a prefix of the full conversion without converting it whole.
     */
    while (i < len && used < buf_size - 1) {
        int units = 1;
        int n;

        if (wstr[i] >= 0xD800 && wstr[i] <= 0xDBFF && i + 1 < len &&
            wstr[i + 1] >= 0xDC00 && wstr[i + 1] <= 0xDFFF)
        {
            units = 2;
        }
        n = WideCharToMultiByte(CP_ACP, 0, wstr + i, units, buf + used,
                                buf_size - 1 - used, NULL, NULL);
        if (n <= 0)
            break;
        used += n;
        i += units;
    }
    buf[used] = '\0';

    return buf;
}

