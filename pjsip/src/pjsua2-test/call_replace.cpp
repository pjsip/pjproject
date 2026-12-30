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

/*
 * Tests for values that the application returns to pjsua from call
 * callbacks: they must stay valid after the callback has returned.
 */

#include <pjsua2.hpp>
#include <pjsua-lib/pjsua_internal.h>
#include <iostream>
#include <memory>

using namespace pj;

#define THIS_FILE "call_replace.cpp"

/* Always-active assertion (not compiled out by NDEBUG). */
#define TEST_ASSERT(expr) \
    do { \
        if (!(expr)) { \
            PJ_LOG(1,(THIS_FILE, "TEST ASSERT FAILED: %s (%s:%d)", \
                      #expr, THIS_FILE, __LINE__)); \
            throw Error(PJ_EINVAL, "test assertion", \
                        #expr, THIS_FILE, __LINE__); \
        } \
    } while (0)

static const std::string REJECT_REASON =
    "Replaces Rejected By Application Policy Check";

static const std::string XFER_CALL_ID =
    "transfer-call-id-set-by-application@example.org";

static struct {
    bool calleeConfirmed;
    bool replaceRequested;
    bool callerBDisconnected;
    int callerBStatus;
    std::string callerBReason;
    bool targetIncoming;
    std::string targetCallId;
} st;

class CalleeCall : public Call
{
public:
    Account &myAcc;
    std::unique_ptr<Call> xferCall;

    CalleeCall(Account &acc, int call_id = PJSUA_INVALID_ID)
    : Call(acc, call_id), myAcc(acc) {}

    virtual void onCallTransferRequest(OnCallTransferRequestParam &prm)
    override
    {
        prm.opt.customCallId = XFER_CALL_ID;
        xferCall.reset(new CalleeCall(myAcc));
        prm.newCall = xferCall.get();
    }

    virtual void onCallState(OnCallStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        if (getInfo().state == PJSIP_INV_STATE_CONFIRMED)
            st.calleeConfirmed = true;
    }

    virtual void onCallReplaceRequest(OnCallReplaceRequestParam &prm) override
    {
        st.replaceRequested = true;
        prm.statusCode = PJSIP_SC_BUSY_HERE;
        prm.reason = REJECT_REASON;
    }
};

class CallerCall : public Call
{
public:
    bool isB;
    CallerCall(Account &acc, bool b) : Call(acc), isB(b) {}

    virtual void onCallState(OnCallStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        CallInfo ci = getInfo();
        if (isB && ci.state == PJSIP_INV_STATE_DISCONNECTED) {
            st.callerBStatus = ci.lastStatusCode;
            st.callerBReason = ci.lastReason;
            st.callerBDisconnected = true;
        }
    }
};

class CalleeAccount : public Account
{
public:
    std::unique_ptr<CalleeCall> call;

    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        call.reset(new CalleeCall(*this, iprm.callId));
        CallOpParam prm;
        prm.statusCode = PJSIP_SC_OK;
        call->answer(prm);
    }
};

class TargetAccount : public Account
{
public:
    std::unique_ptr<Call> call;

    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        call.reset(new Call(*this, iprm.callId));
        st.targetCallId = call->getInfo().callIdString;
        st.targetIncoming = true;
        CallOpParam prm;
        prm.statusCode = PJSIP_SC_BUSY_HERE;
        call->answer(prm);
    }
};

static bool waitFor(Endpoint &ep, bool &flag)
{
    for (int i = 0; i < 100 && !flag; ++i)
        ep.libHandleEvents(50);
    return flag;
}

static void pollEvents(Endpoint &ep, unsigned msec)
{
    for (unsigned i = 0; i < msec / 50; ++i)
        ep.libHandleEvents(50);
}

/* Returns the local URI prefix "sip:<user>@127.0.0.1:<port>" */
static std::string startEndpoint(Endpoint &ep)
{
    EpConfig epCfg;
    epCfg.logConfig.level = 4;
    epCfg.logConfig.consoleLevel = 3;
    epCfg.uaConfig.threadCnt = 0;  /* Single-threaded: drive events manually */
    ep.libCreate();
    ep.libInit(epCfg);
    ep.audDevManager().setNullDev();

    TransportConfig tcfg;
    tcfg.port = 0; /* ephemeral */
    TransportId tpId = ep.transportCreate(PJSIP_TRANSPORT_UDP, tcfg);
    ep.libStart();

    pjsua_transport_info ti;
    pjsua_transport_get_info(tpId, &ti);
    return "@127.0.0.1:" +
           std::to_string(pj_sockaddr_get_port(&ti.local_addr));
}

/* Replace request rejected with a reason set by the application. */
void callReplaceRejectReasonTest()
{
    Endpoint ep;
    st = {};

    std::string host = startEndpoint(ep);

    {
        AccountConfig calleeCfg;
        calleeCfg.idUri = "sip:callee" + host;
        CalleeAccount callee;
        callee.create(calleeCfg);

        AccountConfig callerCfg;
        callerCfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(callerCfg);

        CallerCall callA(caller, false);
        CallOpParam opA(true);
        callA.makeCall("sip:callee" + host, opA);
        TEST_ASSERT(waitFor(ep, st.calleeConfirmed));

        /* Build a Replaces header for call A, as seen by the callee */
        std::string replaces;
        {
            pjsip_dialog *dlg = pjsua_var.calls[callA.getId()].inv->dlg;
            replaces = std::string(dlg->call_id->id.ptr,
                                   dlg->call_id->id.slen) +
                       ";to-tag=" +
                       std::string(dlg->remote.info->tag.ptr,
                                   dlg->remote.info->tag.slen) +
                       ";from-tag=" +
                       std::string(dlg->local.info->tag.ptr,
                                   dlg->local.info->tag.slen);
        }

        CallerCall callB(caller, true);
        CallOpParam opB(true);
        SipHeader hdr;
        hdr.hName = "Replaces";
        hdr.hValue = PJSUA2_MOVE(replaces);
        opB.txOption.headers.push_back(PJSUA2_MOVE(hdr));
        callB.makeCall("sip:callee" + host, opB);

        TEST_ASSERT(waitFor(ep, st.callerBDisconnected));
        TEST_ASSERT(st.replaceRequested);
        TEST_ASSERT(st.callerBStatus == PJSIP_SC_BUSY_HERE);
        TEST_ASSERT(st.callerBReason == REJECT_REASON);

        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
    std::cout << "Replace rejected with application reason: "
              << st.callerBReason << std::endl;
}

/* Transferred call made with a Call-ID set by the application. */
void callTransferCustomCallIdTest()
{
    Endpoint ep;
    st = {};

    std::string host = startEndpoint(ep);

    {
        AccountConfig targetCfg;
        targetCfg.idUri = "sip:target" + host;
        TargetAccount target;
        target.create(targetCfg);

        AccountConfig calleeCfg;
        calleeCfg.idUri = "sip:callee" + host;
        CalleeAccount callee;
        callee.create(calleeCfg);

        AccountConfig callerCfg;
        callerCfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(callerCfg);

        CallerCall callA(caller, false);
        CallOpParam opA(true);
        callA.makeCall("sip:callee" + host, opA);
        TEST_ASSERT(waitFor(ep, st.calleeConfirmed));

        CallOpParam opX(true);
        callA.xfer("sip:target" + host, opX);

        TEST_ASSERT(waitFor(ep, st.targetIncoming));
        TEST_ASSERT(st.targetCallId == XFER_CALL_ID);

        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
    std::cout << "Transferred call used application Call-ID: "
              << st.targetCallId << std::endl;
}

/* Transferee that gives a new Call for one of the transfers only, and for a
 * replacement only when it rejects it.
 */
static struct {
    int  newCallXfer;       /* The transfer to give a new Call for */
    bool rejectReplace;
    bool holdTarget;        /* The target doesn't answer */
    bool confirmed;
    bool ended;
    int  xferCnt;
    bool xferEnded;
    bool replaceRequested;
    bool replaced;
    bool targetIncoming;
} sc;

class TransferredCall : public Call
{
public:
    TransferredCall(Account &acc) : Call(acc) {}

    virtual void onCallState(OnCallStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        if (getInfo().state == PJSIP_INV_STATE_DISCONNECTED)
            sc.xferEnded = true;
    }
};

class ReusedCall : public Call
{
public:
    Account &myAcc;
    std::unique_ptr<Call> xferCall;

    ReusedCall(Account &acc, int call_id)
    : Call(acc, call_id), myAcc(acc) {}

    virtual void onCallState(OnCallStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        CallInfo ci = getInfo();
        if (ci.state == PJSIP_INV_STATE_CONFIRMED)
            sc.confirmed = true;
        else if (ci.state == PJSIP_INV_STATE_DISCONNECTED)
            sc.ended = true;
    }

    virtual void onCallTransferRequest(OnCallTransferRequestParam &prm)
    override
    {
        if (++sc.xferCnt == sc.newCallXfer) {
            xferCall.reset(new TransferredCall(myAcc));
            prm.newCall = xferCall.get();
        }
    }

    virtual void onCallReplaceRequest(OnCallReplaceRequestParam &prm) override
    {
        sc.replaceRequested = true;
        if (sc.rejectReplace) {
            xferCall.reset(new TransferredCall(myAcc));
            prm.newCall = xferCall.get();
            prm.statusCode = PJSIP_SC_BUSY_HERE;
        }
    }

    virtual void onCallReplaced(OnCallReplacedParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        sc.replaced = true;
    }
};

class ReusedCallAccount : public Account
{
public:
    std::unique_ptr<ReusedCall> call;

    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        call.reset(new ReusedCall(*this, iprm.callId));
        CallOpParam prm;
        prm.statusCode = PJSIP_SC_OK;
        call->answer(prm);
    }
};

class BusyAccount : public Account
{
public:
    std::unique_ptr<Call> call;

    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        call.reset(new Call(*this, iprm.callId));
        sc.targetIncoming = true;
        if (sc.holdTarget)
            return;
        CallOpParam prm;
        prm.statusCode = PJSIP_SC_BUSY_HERE;
        call->answer(prm);
    }
};

/* The Replaces header value for a call, as seen by the callee */
static std::string getReplaces(const Call &call)
{
    pjsip_dialog *dlg = pjsua_var.calls[call.getId()].inv->dlg;

    return std::string(dlg->call_id->id.ptr, dlg->call_id->id.slen) +
           ";to-tag=" +
           std::string(dlg->remote.info->tag.ptr,
                       dlg->remote.info->tag.slen) +
           ";from-tag=" +
           std::string(dlg->local.info->tag.ptr,
                       dlg->local.info->tag.slen);
}

/* Call the callee with a Replaces header for a call to it */
static void makeReplacingCall(Call &call, const Call &replaced,
                              const std::string &uri)
{
    SipHeader hdr;
    hdr.hName = "Replaces";
    hdr.hValue = getReplaces(replaced);
    CallOpParam op(true);
    op.opt.videoCount = 0;
    op.txOption.headers.push_back(PJSUA2_MOVE(hdr));
    call.makeCall(uri, op);
}

/* As makeReplacingCall(), but without using a call slot */
static void sendReplacingInvite(const Call &replaced, const std::string &uri,
                                const std::string &from)
{
    const std::string replaces = getReplaces(replaced);
    pjsip_endpoint *endpt = pjsua_get_pjsip_endpt();
    pj_str_t to_str = pj_str((char*)uri.c_str());
    pj_str_t from_str = pj_str((char*)from.c_str());
    pj_str_t name = pj_str((char*)"Replaces");
    pj_str_t value = pj_str((char*)replaces.c_str());
    pjsip_tx_data *tdata;

    TEST_ASSERT(pjsip_endpt_create_request(endpt, &pjsip_invite_method,
                                           &to_str, &from_str, &to_str,
                                           &from_str, NULL, -1, NULL,
                                           &tdata) == PJ_SUCCESS);
    pjsip_msg_add_hdr(tdata->msg, (pjsip_hdr*)
                      pjsip_generic_string_hdr_create(tdata->pool, &name,
                                                      &value));
    TEST_ASSERT(pjsip_endpt_send_request_stateless(endpt, tdata, NULL, NULL)
                == PJ_SUCCESS);
}

/* The Call given for a transfer is deleted, after its call has ended or
 * failed to start, then the original call is replaced or transferred again
 * without a new Call.
 */
static void deletedNewCallTest(bool replace, bool xferFails)
{
    Endpoint ep;
    sc = {};
    sc.newCallXfer = 1;

    std::string host = startEndpoint(ep);

    {
        AccountConfig cfg;
        cfg.idUri = "sip:target" + host;
        BusyAccount target;
        target.create(cfg);

        cfg.idUri = "sip:callee" + host;
        ReusedCallAccount callee;
        callee.create(cfg);

        cfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(cfg);

        CallerCall callA(caller, false);
        CallOpParam opA(true);
        callA.makeCall("sip:callee" + host, opA);
        TEST_ASSERT(waitFor(ep, sc.confirmed));

        CallOpParam opX(true);
        /* An invalid URI fails the new call before it is reported */
        callA.xfer(xferFails ? "http://invalid" : "sip:target" + host, opX);
        if (xferFails) {
            pollEvents(ep, 1000);
            TEST_ASSERT(sc.xferCnt == 1 && !sc.xferEnded);
        } else {
            TEST_ASSERT(waitFor(ep, sc.xferEnded));
        }
        pollEvents(ep, 500);

        callee.call->xferCall.reset();
        TEST_ASSERT(callA.isActive());

        CallerCall callB(caller, true);
        if (replace) {
            makeReplacingCall(callB, callA, "sip:callee" + host);
            TEST_ASSERT(waitFor(ep, sc.replaced));
            TEST_ASSERT(sc.replaceRequested);
        } else {
            sc.targetIncoming = false;
            callA.xfer("sip:target" + host, opX);
            TEST_ASSERT(waitFor(ep, sc.targetIncoming));
            TEST_ASSERT(sc.xferCnt == 2);
        }
        pollEvents(ep, 500);

        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
    std::cout << "Call " << (replace ? "replaced" : "transferred again")
              << " after the Call of its "
              << (xferFails ? "failed" : "ended")
              << " transfer is deleted: PASSED" << std::endl;
}

/* The original Call also serves the call of an earlier transfer. The Call
 * given for another transfer, which fails, must not take that call on its
 * next event, deleted or not.
 */
static void unusedNewCallTwoCallsTest(bool deleted)
{
    Endpoint ep;
    sc = {};
    sc.newCallXfer = 2;
    sc.holdTarget = true;

    std::string host = startEndpoint(ep);

    {
        AccountConfig cfg;
        cfg.idUri = "sip:target" + host;
        BusyAccount target;
        target.create(cfg);

        cfg.idUri = "sip:callee" + host;
        ReusedCallAccount callee;
        callee.create(cfg);

        cfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(cfg);

        CallerCall callA(caller, false);
        CallOpParam op(true);
        callA.makeCall("sip:callee" + host, op);
        TEST_ASSERT(waitFor(ep, sc.confirmed));
        const int origId = callee.call->getId();

        callA.xfer("sip:target" + host, op);
        TEST_ASSERT(waitFor(ep, sc.targetIncoming));
        pollEvents(ep, 200);

        int xferId = PJSUA_INVALID_ID;
        for (int i = 0; i < (int)pjsua_call_get_max_count(); ++i) {
            if (i != origId &&
                pjsua_call_get_user_data(i) == callee.call.get())
            {
                xferId = i;
            }
        }
        TEST_ASSERT(xferId != PJSUA_INVALID_ID);

        callA.xfer("http://invalid", op);
        pollEvents(ep, 1000);
        TEST_ASSERT(sc.xferCnt == 2);

        if (deleted)
            callee.call->xferCall.reset();
        pjsua_call_hangup(xferId, 0, NULL, NULL);
        TEST_ASSERT(waitFor(ep, sc.ended));
        TEST_ASSERT(deleted ||
                    callee.call->xferCall->getId() == PJSUA_INVALID_ID);

        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
    std::cout << "Call serving two calls with the Call of its failed transfer"
              << (deleted ? " deleted" : " unused") << ": PASSED"
              << std::endl;
}

/* The original Call makes a new call, after the Call given for its failed
 * transfer or rejected replacement was not used. That Call, deleted or not,
 * must not take the new call.
 */
static void unusedNewCallMakeCallTest(bool replace, bool deleted)
{
    Endpoint ep;
    sc = {};
    sc.newCallXfer = 1;
    sc.rejectReplace = replace;

    std::string host = startEndpoint(ep);

    {
        AccountConfig cfg;
        cfg.idUri = "sip:target" + host;
        BusyAccount target;
        target.create(cfg);

        cfg.idUri = "sip:callee" + host;
        ReusedCallAccount callee;
        callee.create(cfg);

        cfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(cfg);

        CallerCall callA(caller, false);
        CallerCall callB(caller, true);
        CallOpParam op(true);
        callA.makeCall("sip:callee" + host, op);
        TEST_ASSERT(waitFor(ep, sc.confirmed));

        if (replace) {
            st = {};
            makeReplacingCall(callB, callA, "sip:callee" + host);
            TEST_ASSERT(waitFor(ep, st.callerBDisconnected));
            TEST_ASSERT(st.callerBStatus == PJSIP_SC_BUSY_HERE);
        } else {
            callA.xfer("http://invalid", op);
            pollEvents(ep, 1000);
        }
        TEST_ASSERT(callee.call->xferCall.get());

        callA.hangup(op);
        TEST_ASSERT(waitFor(ep, sc.ended));
        pollEvents(ep, 500);

        if (deleted)
            callee.call->xferCall.reset();

        sc.ended = false;
        callee.call->makeCall("sip:target" + host, op);
        TEST_ASSERT(waitFor(ep, sc.ended));
        TEST_ASSERT(!sc.xferEnded);
        TEST_ASSERT(deleted ||
                    callee.call->xferCall->getId() == PJSUA_INVALID_ID);

        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
    std::cout << "Call makes a call with the Call of its "
              << (replace ? "rejected replacement" : "failed transfer")
              << (deleted ? " deleted" : " unused") << ": PASSED"
              << std::endl;
}

/* A Call deleted by another thread while its callback is running, or whose
 * transfer and replacement overlap.
 */
static struct {
    Endpoint *ep;
    std::unique_ptr<Call> call;
    std::unique_ptr<Call> newCall;
    pj_sem_t *inCallback;   /* Set if the Call is deleted in the callback */
    pj_sem_t *deleting;
    bool confirmed;
    bool requested;
    bool overlap;
    bool overlapped;
    bool replaceRequested;
} ov;

/* Only uses ov in the callbacks, as this may be under destruction then */
class OverlapCall : public Call
{
public:
    OverlapCall(Account &acc, int call_id) : Call(acc, call_id) {}

    virtual void onCallState(OnCallStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        if (getInfo().state == PJSIP_INV_STATE_CONFIRMED)
            ov.confirmed = true;
    }

    virtual void onCallTransferRequest(OnCallTransferRequestParam &prm)
    override
    {
        prm.newCall = ov.newCall.get();
        waitDeletion();
    }

    virtual void onCallReplaceRequest(OnCallReplaceRequestParam &prm) override
    {
        ov.replaceRequested = true;
        if (ov.inCallback) {
            prm.newCall = ov.newCall.get();
            waitDeletion();
        }
    }

    /* The REFER is answered before the new call is made: handle the INVITE
     * with Replaces there.
     */
    virtual void onCallTsxState(OnCallTsxStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        if (ov.overlap && ov.requested) {
            ov.overlap = false;
            for (int i = 0; i < 100 && !ov.replaceRequested; ++i)
                ov.ep->libHandleEvents(50);
            ov.overlapped = ov.replaceRequested;
        }
    }

private:
    static void waitDeletion()
    {
        ov.requested = true;
        if (!ov.inCallback)
            return;
        pj_sem_post(ov.inCallback);
        pj_sem_wait(ov.deleting);
        /* Let the destructor start waiting for this callback */
        pj_thread_sleep(300);
    }
};

class OverlapAccount : public Account
{
public:
    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        ov.call.reset(new OverlapCall(*this, iprm.callId));
        CallOpParam prm;
        prm.statusCode = PJSIP_SC_OK;
        ov.call->answer(prm);
    }
};

static int deleteCallThread(void *arg)
{
    PJ_UNUSED_ARG(arg);
    pj_sem_wait(ov.inCallback);
    pj_sem_post(ov.deleting);
    ov.call.reset();
    return 0;
}

/* Creates the callee's call in ov.call, and the new Call in ov.newCall */
static void startOverlapTest(Endpoint &ep, Account &callee, Call &call,
                             const std::string &uri, bool overlap)
{
    ov.ep = &ep;
    ov.confirmed = ov.requested = ov.overlapped = ov.replaceRequested = false;
    ov.overlap = overlap;
    ov.inCallback = ov.deleting = NULL;

    CallOpParam op(true);
    /* Video windows need the main thread, which waits for the deletion */
    op.opt.videoCount = 0;
    call.makeCall(uri, op);
    TEST_ASSERT(waitFor(ep, ov.confirmed));
    ov.newCall.reset(new Call(callee));
}

static void deletedInCallbackTest(bool replace)
{
    Endpoint ep;
    std::string host = startEndpoint(ep);

    {
        AccountConfig cfg;
        cfg.idUri = "sip:callee" + host;
        OverlapAccount callee;
        callee.create(cfg);

        cfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(cfg);

        CallerCall callA(caller, false);
        CallerCall callB(caller, true);
        startOverlapTest(ep, callee, callA, "sip:callee" + host, false);

        pj_thread_t *thread;
        pj_pool_t *pool = pjsua_pool_create("overlap", 1000, 1000);
        TEST_ASSERT(pj_sem_create(pool, "ov", 0, 1, &ov.inCallback) ==
                    PJ_SUCCESS);
        TEST_ASSERT(pj_sem_create(pool, "ov", 0, 1, &ov.deleting) ==
                    PJ_SUCCESS);
        TEST_ASSERT(pj_thread_create(pool, "ov", &deleteCallThread, NULL,
                                     0, 0, &thread) == PJ_SUCCESS);

        if (replace) {
            makeReplacingCall(callB, callA, "sip:callee" + host);
        } else {
            CallOpParam op(true);
            op.opt.videoCount = 0;
            callA.xfer("sip:target@127.0.0.1:9", op);
        }
        bool requested = waitFor(ep, ov.requested);
        if (!requested)
            pj_sem_post(ov.inCallback);
        pj_thread_join(thread);
        pj_thread_destroy(thread);
        pj_sem_destroy(ov.inCallback);
        pj_sem_destroy(ov.deleting);
        ov.inCallback = ov.deleting = NULL;
        pj_pool_release(pool);
        TEST_ASSERT(requested);
        pollEvents(ep, 500);

        /* The new call is left without owner */
        for (int i = 0; i < (int)pjsua_call_get_max_count(); ++i) {
            void *owner = pjsua_call_get_user_data(i);
            TEST_ASSERT(!owner || owner == &callA || owner == &callB);
        }
        TEST_ASSERT(ov.newCall->getId() == PJSUA_INVALID_ID);

        ov.newCall.reset();
        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
    std::cout << "Call deleted during its "
              << (replace ? "replace" : "transfer") << " callback: PASSED"
              << std::endl;
}

/* A replacement without a new Call is handled between the transfer callback
 * and the new call: the new Call still gets the transferred call.
 */
static void transferAndReplaceTest()
{
    Endpoint ep;
    std::string host = startEndpoint(ep);

    /* The INVITE with Replaces needs a socket of its own, to be received
     * while the REFER is being handled.
     */
    TransportConfig tcfg;
    pjsua_transport_info ti;
    TEST_ASSERT(pjsua_transport_get_info(
                    ep.transportCreate(PJSIP_TRANSPORT_UDP, tcfg), &ti) ==
                PJ_SUCCESS);
    std::string host2 = "@127.0.0.1:" +
                    std::to_string(pj_sockaddr_get_port(&ti.local_addr));

    /* The transfer target doesn't answer */
    pj_sock_t sock;
    pj_sockaddr_in addr;
    int addr_len = sizeof(addr);
    pj_str_t ip = pj_str((char*)"127.0.0.1");
    TEST_ASSERT(pj_sock_socket(pj_AF_INET(), pj_SOCK_DGRAM(), 0, &sock) ==
                PJ_SUCCESS);
    pj_sockaddr_in_init(&addr, &ip, 0);
    TEST_ASSERT(pj_sock_bind(sock, &addr, sizeof(addr)) == PJ_SUCCESS);
    TEST_ASSERT(pj_sock_getsockname(sock, &addr, &addr_len) == PJ_SUCCESS);

    {
        AccountConfig cfg;
        cfg.idUri = "sip:callee" + host;
        OverlapAccount callee;
        callee.create(cfg);

        cfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(cfg);

        CallerCall callA(caller, false);
        startOverlapTest(ep, callee, callA, "sip:callee" + host, true);

        CallOpParam op(true);
        callA.xfer("sip:target@127.0.0.1:" +
                   std::to_string(pj_ntohs(addr.sin_port)), op);
        sendReplacingInvite(callA, "sip:callee" + host2, "sip:caller" + host);
        TEST_ASSERT(waitFor(ep, ov.requested));
        TEST_ASSERT(ov.overlapped);
        pollEvents(ep, 500);

        const int id = ov.newCall->getId();
        TEST_ASSERT(id != PJSUA_INVALID_ID);
        TEST_ASSERT(ov.newCall->getInfo().role == PJSIP_ROLE_UAC);

        ov.newCall.reset();
        ov.call.reset();
        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    pj_sock_close(sock);
    ep.libDestroy();
    std::cout << "Call transferred and replaced at once: PASSED" << std::endl;
}

void callDeletedNewCallTest()
{
    deletedNewCallTest(true, false);
    deletedNewCallTest(false, false);
    deletedNewCallTest(true, true);
    deletedNewCallTest(false, true);
    unusedNewCallTwoCallsTest(true);
    unusedNewCallTwoCallsTest(false);
    unusedNewCallMakeCallTest(false, true);
    unusedNewCallMakeCallTest(false, false);
    unusedNewCallMakeCallTest(true, true);
    unusedNewCallMakeCallTest(true, false);
    deletedInCallbackTest(false);
    deletedInCallbackTest(true);
    transferAndReplaceTest();
}

/* Sets a custom Call-ID in the callbacks, which only an outgoing call uses */
static struct {
    bool confirmed;
    bool replaced;
    bool txOffer;
    bool deleteOnRefer;     /* Delete the Call once it responds to REFER */
    bool deleted;
} cid;

class CustomIdAccount;

class CustomIdCall : public Call
{
public:
    CustomIdAccount &myAcc;

    CustomIdCall(CustomIdAccount &acc, int call_id = PJSUA_INVALID_ID);

    virtual void onCallState(OnCallStateParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        if (getInfo().state == PJSIP_INV_STATE_CONFIRMED)
            cid.confirmed = true;
    }

    virtual void onCallTxOffer(OnCallTxOfferParam &prm) override
    {
        prm.opt.customCallId = XFER_CALL_ID;
        /* Rejected, so the call returns to its previous setting */
        prm.opt.audioCount = PJSUA_MAX_CALL_MEDIA + 1;
        cid.txOffer = true;
    }

    virtual void onCallReplaced(OnCallReplacedParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        cid.replaced = true;
    }

    virtual void onCallTransferRequest(OnCallTransferRequestParam &prm)
    override;
    virtual void onCallReplaceRequest(OnCallReplaceRequestParam &prm) override;
    virtual void onCallTsxState(OnCallTsxStateParam &prm) override;
};

class CustomIdAccount : public Account
{
public:
    std::unique_ptr<Call> call;
    std::unique_ptr<Call> newCall;

    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        call.reset(new CustomIdCall(*this, iprm.callId));
        CallOpParam prm;
        prm.statusCode = PJSIP_SC_OK;
        call->answer(prm);
    }
};

CustomIdCall::CustomIdCall(CustomIdAccount &acc, int call_id)
: Call(acc, call_id), myAcc(acc)
{
}

void CustomIdCall::onCallTransferRequest(OnCallTransferRequestParam &prm)
{
    prm.opt.customCallId = XFER_CALL_ID;
    myAcc.newCall.reset(new CustomIdCall(myAcc));
    prm.newCall = myAcc.newCall.get();
}

void CustomIdCall::onCallReplaceRequest(OnCallReplaceRequestParam &prm)
{
    prm.opt.customCallId = XFER_CALL_ID;
    myAcc.newCall.reset(new CustomIdCall(myAcc));
    prm.newCall = myAcc.newCall.get();
}

void CustomIdCall::onCallTsxState(OnCallTsxStateParam &prm)
{
    const SipTransaction &tsx = prm.e.body.tsxState.tsx;

    if (cid.deleteOnRefer && tsx.method == "REFER" &&
        tsx.role == PJSIP_ROLE_UAS && tsx.statusCode/100 == 2)
    {
        cid.deleteOnRefer = false;
        cid.deleted = true;
        myAcc.call.reset();     /* Deletes this */
    }
}

/* The Call that the custom Call-ID came from is deleted while, or after, the
 * new call is made. The call's setting must not refer to it either way.
 */
void callCustomCallIdLifetimeTest()
{
    Endpoint ep;
    st = {};
    cid = {};

    std::string host = startEndpoint(ep);

    {
        AccountConfig cfg;
        cfg.idUri = "sip:target" + host;
        TargetAccount target;
        target.create(cfg);

        cfg.idUri = "sip:callee" + host;
        CustomIdAccount callee;
        callee.create(cfg);

        cfg.idUri = "sip:caller" + host;
        Account caller;
        caller.create(cfg);

        CallerCall callA(caller, false);
        CallOpParam op(true);
        op.opt.videoCount = 0;
        callA.makeCall("sip:callee" + host, op);
        TEST_ASSERT(waitFor(ep, cid.confirmed));

        CallerCall callB(caller, true);
        makeReplacingCall(callB, callA, "sip:callee" + host);
        TEST_ASSERT(waitFor(ep, cid.replaced));
        pollEvents(ep, 500);
        callee.call.reset();
        TEST_ASSERT(callee.newCall->isActive());
        TEST_ASSERT(callee.newCall->getInfo().setting.customCallId.empty());
        std::cout << "Custom Call-ID set for a replacing call: PASSED"
                  << std::endl;

        /* A re-INVITE without SDP makes the callee send an offer */
        CallOpParam opR(true);
        opR.opt.videoCount = 0;
        opR.opt.flag = PJSUA_CALL_NO_SDP_OFFER;
        callB.reinvite(opR);
        TEST_ASSERT(waitFor(ep, cid.txOffer));
        TEST_ASSERT(callee.newCall->getInfo().setting.customCallId.empty());
        TEST_ASSERT(callee.newCall->getInfo().setting.audioCount == 1);
        std::cout << "Custom Call-ID set for a failed offer: PASSED"
                  << std::endl;

        ep.hangupAllCalls();
        pollEvents(ep, 500);

        cid.confirmed = false;
        CallerCall callC(caller, false);
        callC.makeCall("sip:callee" + host, op);
        TEST_ASSERT(waitFor(ep, cid.confirmed));
        cid.deleteOnRefer = true;
        CallOpParam opX(true);
        callC.xfer("sip:target" + host, opX);
        TEST_ASSERT(waitFor(ep, st.targetIncoming));
        TEST_ASSERT(cid.deleted);
        TEST_ASSERT(st.targetCallId == XFER_CALL_ID);
        std::cout << "Custom Call-ID of a transfer whose Call is deleted: "
                     "PASSED" << std::endl;

        ep.hangupAllCalls();
        pollEvents(ep, 500);
    }

    ep.libDestroy();
}
