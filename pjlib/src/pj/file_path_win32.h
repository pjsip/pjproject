/*
 * Copyright (C) 2026 Teluu Inc. (http://www.teluu.com)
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
#ifndef __PJ_FILE_PATH_WIN32_H__
#define __PJ_FILE_PATH_WIN32_H__

/* Private to the Win32 file implementations. */

#include <pj/string.h>
#include <limits.h>
#include <windows.h>

/*
 * With a Unicode native string type the path is converted into a fixed-size
 * temporary buffer, and pj_ansi_to_unicode() silently drops the last
 * character of a path that fills the buffer completely. Reject any path that
 * does not leave room for the terminator.
 * One ANSI byte yields at most one UTF-16 unit, so a path shorter than the
 * buffer in bytes always fits; only a longer one needs its converted length.
 */
#if defined(PJ_NATIVE_STRING_IS_UNICODE) && PJ_NATIVE_STRING_IS_UNICODE!=0
static pj_bool_t path_too_long(const char *path, unsigned wbuf_count)
{
    size_t len = pj_ansi_strlen(path);
    int wlen;

    if (len < wbuf_count)
        return PJ_FALSE;
    if (len > INT_MAX)
        return PJ_TRUE;

    wlen = MultiByteToWideChar(CP_ACP, 0, path, (int)len, NULL, 0);
    return wlen <= 0 || (unsigned)wlen >= wbuf_count;
}
#   define PATH_TOO_LONG(path, wbuf)    \
                path_too_long(path, PJ_ARRAY_SIZE(wbuf))
#else
#   define PATH_TOO_LONG(path, wbuf)    PJ_FALSE
#endif

#endif  /* __PJ_FILE_PATH_WIN32_H__ */
