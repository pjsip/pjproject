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

#include <pjsua2/endpoint.hpp>
#include <iostream>
#include "instant_messaging.hpp"
#include "auth_challenge.hpp"
#include "object_lifetime.hpp"

using namespace pj;

void audioMediaPortTest();
void callReplaceRejectReasonTest();
void callTransferCustomCallIdTest();

int main()
{
#if !PJ_HAS_THREADS
    /* Most of the tests need the library's worker or media threads */
    std::cout << "pjsua2-test skipped: no threads" << std::endl;
    return 0;
#endif

    try {
        audioMediaPortTest();
        callReplaceRejectReasonTest();
        callTransferCustomCallIdTest();

        {
            InstantMessagingTests instantMessagingTests;

            instantMessagingTests.immediateResponse();
            instantMessagingTests.deferredResponse();
            instantMessagingTests.longContentType();
            instantMessagingTests.deferredResponseAfterTsxEnded();
        }

        {
            AuthChallengeTests authChallengeTests;

            authChallengeTests.immediateResponse();
            authChallengeTests.deferredResponse();
            authChallengeTests.deferredRespondWithCreds();
            authChallengeTests.deferredAbandon();
            authChallengeTests.accountDeleteWithPending();
            authChallengeTests.deferredRespondAfterUnregister();
            authChallengeTests.deferredRespondAfterDelete(false);
            authChallengeTests.deferredRespondAfterDelete(true);
            authChallengeTests.digestToPj();
            authChallengeTests.credAuthOtherParam();
            authChallengeTests.md5AndAkaChallenges();
        }

        {
            ObjectLifetimeTests objectLifetimeTests;

            objectLifetimeTests.rejectAnswerWithDifferentOwner();
            objectLifetimeTests.deleteActiveCall();
            objectLifetimeTests.deleteCallCreatingMedia();
            objectLifetimeTests.rejectHangupWithDifferentOwner();
            objectLifetimeTests.repeatHangupWhileDisconnecting();
            objectLifetimeTests.hangupInRemoteDisconnectCallback();
            objectLifetimeTests.rejectDeferredHangupWithDifferentOwner();
            objectLifetimeTests.finishDeferredHangupAfterDeletingCall();
            objectLifetimeTests.deleteCallWithLibraryBusy();
            objectLifetimeTests.deleteCallWithDialogBusy();
            objectLifetimeTests.deleteCallWithLibraryBriefBusy();
            objectLifetimeTests.hangupRetryAfterSlotReuse();
            objectLifetimeTests.hangupRetryWhileBusy();
            objectLifetimeTests.deleteCallInOwnCallback();
            objectLifetimeTests.deleteCallWhileClosing();
            objectLifetimeTests.hangupRetryWhileClosing();
            objectLifetimeTests.deleteCallAfterSlotReuse();
            objectLifetimeTests.deleteAccountAfterSlotReuse();
            objectLifetimeTests.deleteAccountDeletedUnderneath();
        }
    } catch (...) {
        return 1;
    }

    return 0;
}

