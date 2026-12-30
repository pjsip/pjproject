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
#include <pjsua2/json.hpp>
#include <iostream>
#include "instant_messaging.hpp"
#include "auth_challenge.hpp"
#include "object_lifetime.hpp"

using namespace pj;

#define THIS_FILE "main.cpp"

void audioMediaPortTest();
void callReplaceRejectReasonTest();
void callTransferCustomCallIdTest();
void callDeletedNewCallTest();
void callCustomCallIdLifetimeTest();

/* The default conference thread priority must survive a save and reload */
static void configPersistenceTest()
{
    const string saved[] = {
        "",
        /* Written by older versions, on first and later saves */
        "2147483648.000000",
        "-2147483648"
    };
    Endpoint ep;

    ep.libCreate();

    for (unsigned i = 0; i < PJ_ARRAY_SIZE(saved); ++i) {
        EpConfig out, in;
        JsonDocument wdoc, rdoc;
        string str;

        out.medConfig.confThreadPrio = PJMEDIA_CONF_THREAD_PRIO_MAX;
        wdoc.writeObject(out);
        str = wdoc.saveString();

        if (!saved[i].empty()) {
            const string key = "\"confThreadPrio\":";
            size_t pos = str.find(key), end;

            if (pos == string::npos)
                PJSUA2_RAISE_ERROR(PJ_ENOTFOUND);
            pos += key.size();
            end = str.find_first_of(",}\r\n", pos);
            str.replace(pos, end - pos, " " + saved[i]);
        }

        in.medConfig.confThreadPrio = 0;
        rdoc.loadString(str);
        rdoc.readObject(in);
        if (in.medConfig.confThreadPrio != PJMEDIA_CONF_THREAD_PRIO_MAX) {
            std::cout << "confThreadPrio reloaded as "
                      << in.medConfig.confThreadPrio << std::endl;
            PJSUA2_RAISE_ERROR(PJ_EBUG);
        }
    }

    /* Unsigned values above PJ_MAXINT32. The largest one is rounded up when
     * saved. With a 32 bit long, pj_strtof() can't parse above 0x80000000.
     */
    {
        EpConfig out, in;
        JsonDocument wdoc, rdoc;
        const bool long64 = sizeof(long) > 4;
        const unsigned big = long64 ? 3000000000U : 0x80000000U;
        const unsigned max = long64 ? 0xFFFFFFFFU : 0x80000000U;

        out.medConfig.ecOptions = big;
        out.medConfig.ecTailLen = max;
        wdoc.writeObject(out);
        rdoc.loadString(wdoc.saveString());
        rdoc.readObject(in);
        if (in.medConfig.ecOptions != big || in.medConfig.ecTailLen != max) {
            std::cout << "Unsigned values reloaded as "
                      << in.medConfig.ecOptions << " and "
                      << in.medConfig.ecTailLen << std::endl;
            PJSUA2_RAISE_ERROR(PJ_EBUG);
        }
    }

    ep.libDestroy();
}

int main()
{
#if !PJ_HAS_THREADS
    /* Most of the tests need the library's worker or media threads */
    std::cout << "No threads: running only the tests that don't need them"
              << std::endl;
    try {
        ObjectLifetimeTests objectLifetimeTests;

        /* Detaching must not wait, there is no other thread */
        objectLifetimeTests.detachInOwnCallback();
        objectLifetimeTests.detachInNestedCallback();
        objectLifetimeTests.detachParentBeforeChildStarts();
    } catch (...) {
        return 1;
    }

    return 0;
#endif

    try {
        configPersistenceTest();
        audioMediaPortTest();
        callReplaceRejectReasonTest();
        callTransferCustomCallIdTest();
        callDeletedNewCallTest();
        callCustomCallIdLifetimeTest();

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
            objectLifetimeTests.detachWaitsForCallback();
            objectLifetimeTests.detachWithLibraryLocked();
            objectLifetimeTests.detachFromUnregisteredThread();
            objectLifetimeTests.detachInOwnCallback();
            objectLifetimeTests.detachInNestedCallback();
            objectLifetimeTests.detachParentBeforeChildStarts();
            objectLifetimeTests.dtmfDigitAfterSlotReuse();
        }

        {
            ObjectLifetimeTests transferTests(4);

            transferTests.detachParentOfTransferredCall();
            transferTests.detachReusedInTransfer();
            transferTests.deleteBeforeTransferStarts();
            transferTests.hangupInTransferRequest();
            transferTests.transferAfterDetach();
            transferTests.detachInStreamDestroyed();
        }

        {
            ObjectLifetimeTests replaceTests(4);

            replaceTests.replaceWithoutOwner();
        }

        {
            ObjectLifetimeTests destroyTests;

            destroyTests.deleteParentAfterLibDestroy();
        }
    } catch (...) {
        return 1;
    }

    return 0;
}

