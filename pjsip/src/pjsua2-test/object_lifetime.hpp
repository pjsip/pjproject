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

#ifndef OBJECT_LIFETIME_TESTS_HPP
#define OBJECT_LIFETIME_TESTS_HPP

#include <pjsua2.hpp>
#include <memory>

using namespace pj;

class ObjectLifetimeTests
{
public:
    ObjectLifetimeTests(unsigned maxCalls = 2);
    ObjectLifetimeTests(const ObjectLifetimeTests&) = delete;
    ObjectLifetimeTests& operator=(const ObjectLifetimeTests&) = delete;
    ~ObjectLifetimeTests();

    void rejectAnswerWithDifferentOwner();
    void deleteActiveCall();
    void deleteCallCreatingMedia();
    void rejectHangupWithDifferentOwner();
    void repeatHangupWhileDisconnecting();
    void hangupInRemoteDisconnectCallback();
    void rejectDeferredHangupWithDifferentOwner();
    void finishDeferredHangupAfterDeletingCall();
    void deleteCallWithLibraryBusy();
    void deleteCallWithDialogBusy();
    void deleteCallWithLibraryBriefBusy();
    void hangupRetryAfterSlotReuse();
    void hangupRetryWhileBusy();
    void deleteCallInOwnCallback();
    void deleteCallWhileClosing();
    void hangupRetryWhileClosing();
    void deleteCallAfterSlotReuse();
    void deleteAccountAfterSlotReuse();
    void deleteAccountDeletedUnderneath();
    void detachWaitsForCallback();
    void detachWithLibraryLocked();
    void detachFromUnregisteredThread();
    void detachInOwnCallback();
    void detachInNestedCallback();
    void detachParentBeforeChildStarts();
    void detachInStreamDestroyed();
    void dtmfDigitAfterSlotReuse();
    /* Destroys the library, so the last test of its instance */
    void deleteParentAfterLibDestroy();
    /* These need maxCalls of 4 */
    void detachParentOfTransferredCall();
    void detachReusedInTransfer();
    void deleteBeforeTransferStarts();
    void hangupInTransferRequest();
    void transferAfterDetach();
    void replaceWithoutOwner();

private:
    Endpoint ep;
    pj_uint16_t port;
    std::unique_ptr<Account> callerAcc;
    std::unique_ptr<Account> calleeAcc;
};

#endif // OBJECT_LIFETIME_TESTS_HPP
