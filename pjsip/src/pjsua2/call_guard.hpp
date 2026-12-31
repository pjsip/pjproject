/*
 * Copyright (C) 2012-2026 Teluu Inc. (http://www.teluu.com)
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
#ifndef __PJSUA2_CALL_GUARD_HPP__
#define __PJSUA2_CALL_GUARD_HPP__

#include <pjsua2/call.hpp>
#include <pjsua-lib/pjsua_internal.h>

namespace pj
{

/* Look up the Call to dispatch a callback to, and keep the callback counted
 * for Call::detachCallbacks() until this guard is destroyed. The Call may be
 * deleted by its own callback, so the destructor doesn't touch it.
 */
class CallCallbackGuard
{
public:
    CallCallbackGuard();
    ~CallCallbackGuard();

    /* Returns NULL if there is no Call or its callbacks are detached. May be
     * repeated after returning NULL. If op is set, log a missing Call.
     */
    Call *lookup(int call_id, const char *op = NULL);

    /* Whether lookup() returned NULL because the Call is detached */
    bool isDetached() const { return detached; }

    /* Whether the Call returned by lookup() may have been deleted by its
     * callback, i.e. it is no longer the owner of the call, nor was it when
     * the call was hung up.
     */
    bool isCallGone(int call_id) const;

    /* Whether the Call returned by lookup() can still give an owner to a new
     * call: not if it has been deleted or the call has been hung up since,
     * nor if it has been detached, unless it gives a new Call.
     */
    bool canGiveOwner(int call_id, bool has_new_call) const;

private:
    CallCallbackGuard(const CallCallbackGuard &);
    CallCallbackGuard &operator=(const CallCallbackGuard &);
    pjsua_call_cb cb;
    bool detached;
};

} // namespace pj

#endif  /* __PJSUA2_CALL_GUARD_HPP__ */
