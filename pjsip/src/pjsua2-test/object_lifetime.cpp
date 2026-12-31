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
 * pjsua2-level tests for the lifetime of Call and Account objects.
 *
 * The endpoint calls itself: "caller" account makes the call and
 * "callee" account receives it, so each call takes two call slots.
 *
 *   1. Deleting a Call object of an active call hangs up the call, also
 *      while the call is still creating its media or its dialog is busy.
 *      When the library is too busy for that, the call must not keep
 *      pointing to the deleted object.
 *   2. Deleting a Call object after its call has been disconnected and
 *      its slot reused by a new call must not touch the new call.
 *   3. Deleting an Account object after its account has been shut down
 *      and its slot reused by a new account must not touch the new
 *      account, while deleting the new one still deletes its account.
 *   4. The same when the account was deleted without the object.
 *   5. Call::detachCallbacks() waits for the callbacks in progress on
 *      other threads, stops new ones and leaves the call to its object.
 */

#include <atomic>
#include <functional>
#include <iostream>
#include <memory>
#include <thread>

#include "object_lifetime.hpp"
#include <pjsua-lib/pjsua_internal.h>

#define THIS_FILE "object_lifetime.cpp"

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

#define WAIT_MS     10000

using namespace pj;

/*****************************************************************************
 * TestCall and TestAccount
 *****************************************************************************/

namespace {

enum class DisconnectHangup
{
    Disabled,
    Call,
    AllThenCall
};


class TestCall : public Call
{
public:
    pjsip_inv_state state;
    pjsip_inv_state deleteOnState;
    DisconnectHangup hangupOnDisconnect;
    pj_status_t disconnectHangupStatus;
    std::atomic<int> callbacks;
    /* Called in onCallState(), returns true if it deleted the call */
    std::function<bool(TestCall*)> hook;
    std::function<void(OnCallTransferRequestParam&)> transferHook;
    std::function<void(OnCallReplaceRequestParam&)> replaceHook;
    std::function<void()> streamHook;       /* onStreamDestroyed() */
    std::function<void()> dtmfHook;         /* onDtmfEvent() */
    int digits;
    int transferStatus;
    int lastStatus;

    TestCall(Account &acc, int call_id = PJSUA_INVALID_ID)
    : Call(acc, call_id), state(PJSIP_INV_STATE_NULL),
      deleteOnState(PJSIP_INV_STATE_NULL),
      hangupOnDisconnect(DisconnectHangup::Disabled),
      disconnectHangupStatus(PJ_EUNKNOWN), callbacks(0), digits(0),
      transferStatus(0), lastStatus(0)
    {}

    /* No exceptions here: this runs from a pjsua callback */
    virtual void onCallState(OnCallStateParam &prm) override
    {
        pjsua_call_info ci;

        PJ_UNUSED_ARG(prm);
        if (pjsua_call_get_info(getId(), &ci) == PJ_SUCCESS) {
            state = ci.state;
            lastStatus = ci.last_status;
        }
        ++callbacks;
        if (hook) {
            std::function<bool(TestCall*)> fn = hook;

            if (fn(this))
                return;
        }
        if (hangupOnDisconnect != DisconnectHangup::Disabled &&
            state == PJSIP_INV_STATE_DISCONNECTED)
        {
            const DisconnectHangup action = hangupOnDisconnect;
            hangupOnDisconnect = DisconnectHangup::Disabled;
            try {
                if (action == DisconnectHangup::AllThenCall)
                    Endpoint::instance().hangupAllCalls();
                hangup(CallOpParam());
                disconnectHangupStatus = PJ_SUCCESS;
            } catch (const Error &err) {
                disconnectHangupStatus = err.status;
            }
        }
        if (deleteOnState != PJSIP_INV_STATE_NULL && state == deleteOnState)
            delete this;
    }

    virtual void onCallTransferRequest(OnCallTransferRequestParam &prm)
        override
    {
        /* A copy, as it may delete the call */
        std::function<void(OnCallTransferRequestParam&)> fn = transferHook;

        if (fn)
            fn(prm);
    }

    virtual void onCallReplaceRequest(OnCallReplaceRequestParam &prm) override
    {
        std::function<void(OnCallReplaceRequestParam&)> fn = replaceHook;

        if (fn)
            fn(prm);
    }

    virtual void onCallTransferStatus(OnCallTransferStatusParam &prm) override
    {
        transferStatus = prm.statusCode;
    }

    virtual void onStreamDestroyed(OnStreamDestroyedParam &prm) override
    {
        /* A copy, as it may delete the call */
        std::function<void()> fn = streamHook;

        PJ_UNUSED_ARG(prm);
        if (fn)
            fn();
    }

    virtual void onDtmfEvent(OnDtmfEventParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        if (dtmfHook)
            dtmfHook();
    }

    virtual void onDtmfDigit(OnDtmfDigitParam &prm) override
    {
        PJ_UNUSED_ARG(prm);
        ++digits;
    }
};

typedef std::unique_ptr<TestCall> TestCallPtr;

static TestCallPtr g_incoming;
static pj_status_t g_ringing_status;

class TestAccount : public Account
{
public:
    virtual void onIncomingCall(OnIncomingCallParam &iprm) override
    {
        pjsua_call_setting opt;

        pjsua_call_setting_default(&opt);
        opt.vid_cnt = 0;
        g_incoming.reset(new TestCall(*this, iprm.callId));
        g_ringing_status = pjsua_call_answer2(iprm.callId, &opt,
                                              PJSIP_SC_RINGING, NULL, NULL);
    }
};

}


/*****************************************************************************
 * Helpers
 *****************************************************************************/

static bool wait_state(TestCall *call, pjsip_inv_state state)
{
    unsigned elapsed = 0;

    while (elapsed < WAIT_MS && call->state != state) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    return call->state == state;
}

static bool wait_no_calls()
{
    unsigned elapsed = 0;

    while (elapsed < WAIT_MS && pjsua_call_get_count() != 0) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    return pjsua_call_get_count() == 0;
}

/* Make a call from the caller to the callee and wait until it rings. */
static void make_ringing_call(Account &caller, pj_uint16_t port,
                              TestCallPtr &out, TestCallPtr &in)
{
    CallOpParam prm(true);
    unsigned elapsed = 0;

    prm.opt.videoCount = 0;
    /* Not needed. It takes sockets, which the ioqueue frees with a delay, and
     * a thread.
     */
    prm.opt.textCount = 0;
    g_incoming.reset();
    out.reset(new TestCall(caller));
    out->makeCall("sip:callee@127.0.0.1:" + std::to_string(port), prm);

    while (elapsed < WAIT_MS && !g_incoming) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    in = PJSUA2_MOVE(g_incoming);
    TEST_ASSERT(in);
    TEST_ASSERT(g_ringing_status == PJ_SUCCESS);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_EARLY));
}


/* Make a call and answer it */
static void make_connected_call(Account &caller, pj_uint16_t port,
                                TestCallPtr &out, TestCallPtr &in)
{
    CallOpParam prm(true);

    make_ringing_call(caller, port, out, in);
    prm.opt.videoCount = 0;
    prm.statusCode = PJSIP_SC_OK;
    in->answer(prm);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_CONFIRMED));
}

#if PJ_HAS_THREADS
static bool wait_incoming()
{
    unsigned elapsed = 0;

    while (elapsed < WAIT_MS && !g_incoming) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    return g_incoming != NULL;
}
#endif

static bool wait_transfer_status(TestCall *call, int code)
{
    unsigned elapsed = 0;

    while (elapsed < WAIT_MS && call->transferStatus != code) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    return call->transferStatus == code;
}

/* The final response to a REFER, as received. The transfer status isn't
 * reported if the call is hung up before the response arrives.
 */
static int g_refer_status;

static pj_bool_t on_rx_refer_response(pjsip_rx_data *rdata)
{
    const pjsip_cseq_hdr *cseq = rdata->msg_info.cseq;

    if (cseq && pj_stricmp2(&cseq->method.name, "REFER") == 0 &&
        rdata->msg_info.msg->line.status.code >= 200)
    {
        g_refer_status = rdata->msg_info.msg->line.status.code;
    }
    return PJ_FALSE;
}

/* Registered before the library starts, see the test constructor */
static pjsip_module g_refer_watch =
{
    NULL, NULL,                             /* prev, next       */
    { (char*)"mod-refer-watch", 15 },       /* name             */
    -1,                                     /* id               */
    PJSIP_MOD_PRIORITY_TSX_LAYER - 1,       /* priority         */
    NULL, NULL, NULL, NULL,                 /* load .. unload   */
    NULL,                                   /* on_rx_request    */
    &on_rx_refer_response,                  /* on_rx_response   */
    NULL, NULL,                             /* on_tx_request, on_tx_response */
    NULL                                    /* on_tsx_state     */
};

static bool wait_refer_status(int code)
{
    unsigned elapsed = 0;

    while (elapsed < WAIT_MS && g_refer_status != code) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    return g_refer_status == code;
}


/*****************************************************************************
 * ObjectLifetimeTests implementation
 *****************************************************************************/

ObjectLifetimeTests::ObjectLifetimeTests(unsigned maxCalls)
    : port(0)
{
    ep.libCreate();

    EpConfig epCfg;
    epCfg.logConfig.level = 3;
    epCfg.logConfig.consoleLevel = 3;
    epCfg.uaConfig.userAgent = "pjsua2-lifetime-test";
    epCfg.uaConfig.threadCnt = 0;  /* Single-threaded: drive events manually */
    epCfg.uaConfig.maxCalls = maxCalls; /* One call takes two slots */
    epCfg.medConfig.threadCnt = 0;
#if !PJ_HAS_THREADS
    epCfg.medConfig.hasIoqueue = false; /* It needs a worker thread */
#endif
    ep.libInit(epCfg);
    /* Registering a module while the library runs makes every message take
     * the module lock.
     */
    TEST_ASSERT(pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                            &g_refer_watch) == PJ_SUCCESS);

    TransportConfig tcfg;
    tcfg.port = 0; /* ephemeral */
    TransportId tpId = ep.transportCreate(PJSIP_TRANSPORT_UDP, tcfg);

    ep.libStart();
#if PJ_HAS_THREADS
    ep.audDevManager().setNullDev();
#else
    ep.audDevManager().setNoDev();      /* The null device needs a thread */
#endif

    {
        pjsua_transport_info ti;
        TEST_ASSERT(pjsua_transport_get_info(tpId, &ti) == PJ_SUCCESS);
        port = pj_sockaddr_get_port(&ti.local_addr);
    }

    AccountConfig cfg;
    cfg.mediaConfig.transportConfig.port = 0;
    cfg.idUri = "sip:caller@127.0.0.1";
    callerAcc.reset(new TestAccount);
    callerAcc->create(cfg);

    cfg.idUri = "sip:callee@127.0.0.1";
    calleeAcc.reset(new TestAccount);
    calleeAcc->create(cfg);

    std::cout << "*** ObjectLifetimeTests started on port " << port
              << std::endl;
}

ObjectLifetimeTests::~ObjectLifetimeTests()
{
    g_incoming.reset();
    calleeAcc.reset();
    callerAcc.reset();

    try {
        ep.libDestroy();
    } catch (const Error &e) {
        std::cerr << "Error during libDestroy: " << e.reason << std::endl;
    }
}


void ObjectLifetimeTests::rejectAnswerWithDifferentOwner()
{
    TestCallPtr out, in, current;
    CallOpParam answer;
    pjsip_inv_session *inv;
    pjmedia_sdp_neg_state sdp_state;
    pjsua_call_owner_scope scope;
    pj_status_t scoped_status, plain_status;
    pjsua_call_id call_id;

    make_ringing_call(*callerAcc, port, out, in);
    call_id = in->getId();
    current.reset(new TestCall(*calleeAcc, call_id));

    answer.statusCode = PJSIP_SC_OK;
    inv = pjsua_var.calls[call_id].inv;
    TEST_ASSERT(inv && inv->neg);
    sdp_state = pjmedia_sdp_neg_get_state(inv->neg);
    for (bool supply_sdp : {false, true}) {
        pj_status_t answer_status = PJ_SUCCESS;

        if (supply_sdp) {
            answer.sdp.wholeSdp = "v=0\r\n"
                                  "o=- 1 1 IN IP4 127.0.0.1\r\n"
                                  "s=-\r\n"
                                  "c=IN IP4 127.0.0.1\r\n"
                                  "t=0 0\r\n"
                                  "m=audio 4000 RTP/AVP 0\r\n";
        }
        try {
            in->answer(answer);
        } catch (const Error &err) {
            answer_status = err.status;
        }
        TEST_ASSERT(answer_status == PJSIP_ESESSIONTERMINATED);
        TEST_ASSERT(pjsua_var.calls[call_id].inv == inv);
        TEST_ASSERT(pjmedia_sdp_neg_get_state(inv->neg) == sdp_state);
    }

    /* A C call made during the same scope must not inherit the owner
     * once the scoped entry has taken it, even when that entry fails.
     */
    TEST_ASSERT(pjsua_call_owner_scope_begin(&scope, call_id, in.get()) ==
                PJ_SUCCESS);
    scoped_status = pjsua_call_answer2(call_id, NULL, PJSIP_SC_RINGING, NULL,
                                       NULL);
    plain_status = pjsua_call_answer2(call_id, NULL, PJSIP_SC_RINGING, NULL,
                                      NULL);
    pjsua_call_owner_scope_end(&scope);
    TEST_ASSERT(scoped_status == PJSIP_ESESSIONTERMINATED);
    TEST_ASSERT(plain_status == PJ_SUCCESS);

    answer.sdp.wholeSdp.clear();
    current->answer(answer);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
    current->hangup(CallOpParam());
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  rejectAnswerWithDifferentOwner: PASSED\n";
}


/*****************************************************************************
 * Test 1: deleteActiveCall
 *
 * Deleting the caller's Call object while the call is ringing hangs up
 * the call, so the callee sees it disconnected.
 *****************************************************************************/
void ObjectLifetimeTests::deleteActiveCall()
{
    TestCallPtr out, in;

    std::cout << "\n=== CALL TEST: deleteActiveCall ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);

    out.reset();

    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  deleteActiveCall: PASSED\n";
}


/*****************************************************************************
 * Test 1b: deleteCallCreatingMedia
 *
 * With ICE the caller's media is created asynchronously, and without worker
 * threads it can't complete before events are polled. Deleting the Call
 * object meanwhile must end the call before its INVITE is sent.
 *****************************************************************************/
void ObjectLifetimeTests::deleteCallCreatingMedia()
{
    std::unique_ptr<Account> acc(new TestAccount);
    AccountConfig cfg;
    TestCallPtr out;
    CallOpParam prm(true);
    pjsua_call_info ci;
    unsigned elapsed = 0;
    int id;

    std::cout << "\n=== CALL TEST: deleteCallCreatingMedia ===" << std::endl;

    cfg.idUri = "sip:ice@127.0.0.1";
    cfg.natConfig.iceEnabled = true;
    acc->create(cfg);

    prm.opt.videoCount = 0;
    g_incoming.reset();
    out.reset(new TestCall(*acc));
    out->makeCall("sip:callee@127.0.0.1:" + std::to_string(port), prm);
    id = out->getId();
    TEST_ASSERT(pjsua_call_get_info(id, &ci) == PJ_SUCCESS);
    TEST_ASSERT(ci.state == PJSIP_INV_STATE_NULL);
    TEST_ASSERT(pjsua_var.calls[id].med_ch_cb != NULL);

    out.reset();

    /* The call doesn't count as a call before its INVITE is created */
    while (elapsed < WAIT_MS && pjsua_call_get_info(id, &ci) == PJ_SUCCESS)
    {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    TEST_ASSERT(pjsua_call_get_info(id, &ci) != PJ_SUCCESS);
    TEST_ASSERT(!g_incoming);

    std::cout << "  deleteCallCreatingMedia: PASSED\n";
}


/*****************************************************************************
 * Test 1c: deleteCallWithLibraryBusy
 *
 * Another thread holds the PJSUA lock for longer than a call API waits for
 * it. The call must not keep the deleted Call object as its owner, and it
 * must still be hung up later.
 *****************************************************************************/
#if PJ_HAS_THREADS
static pj_sem_t *g_locked, *g_done;
static unsigned g_hold_ms;
static int g_check_id = PJSUA_INVALID_ID;
static void *g_owner_while_deleting;

/* Hold the dialog lock if arg is a dialog, the PJSUA lock otherwise,
 * until told to release it, or for g_hold_ms if set. With g_check_id set,
 * look at that call's owner while the Call object is being deleted.
 */
static int hold_lock(void *arg)
{
    pjsip_dialog *dlg = (pjsip_dialog*)arg;

    if (dlg)
        pjsip_dlg_inc_lock(dlg);
    else
        PJSUA_LOCK();
    pj_sem_post(g_locked);
    if (g_check_id != PJSUA_INVALID_ID) {
        /* Well within the deletion's wait for this lock */
        pj_thread_sleep(PJSUA_ACQUIRE_CALL_TIMEOUT / 2);
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        g_owner_while_deleting = pjsua_var.calls[g_check_id].user_data;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
    }
    if (g_hold_ms)
        pj_thread_sleep(g_hold_ms);
    else
        pj_sem_wait(g_done);
    if (dlg)
        pjsip_dlg_dec_lock(dlg);
    else
        PJSUA_UNLOCK();
    return 0;
}

static pj_status_t g_release_status;

/* Delete the Call object while another thread holds the lock. With hold_ms
 * set, release its call directly first to get the result.
 */
static bool delete_while_locked(TestCallPtr &call, pjsip_dialog *dlg,
                                unsigned hold_ms = 0)
{
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    bool ok;

    pool = pjsua_pool_create("busy", 512, 512);
    if (!pool)
        return false;
    g_locked = g_done = NULL;
    g_hold_ms = hold_ms;
    ok = pj_sem_create(pool, "locked", 0, 1, &g_locked) == PJ_SUCCESS &&
         pj_sem_create(pool, "done", 0, 1, &g_done) == PJ_SUCCESS &&
         pj_thread_create(pool, "busy", &hold_lock, dlg, 0, 0,
                          &thread) == PJ_SUCCESS;

    if (ok) {
        pj_sem_wait(g_locked);
        if (hold_ms)
            g_release_status = pjsua_call_release_owner(call->getId(),
                                                        call.get());
        call.reset();
        pj_sem_post(g_done);
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (g_locked)
        pj_sem_destroy(g_locked);
    if (g_done)
        pj_sem_destroy(g_done);
    pj_pool_release(pool);
    return ok;
}
#endif

void ObjectLifetimeTests::rejectHangupWithDifferentOwner()
{
    TestCallPtr out, in, current;
    CallOpParam answer;
    pj_status_t hangup_status = PJ_SUCCESS;

    make_ringing_call(*callerAcc, port, out, in);
    current.reset(new TestCall(*callerAcc, out->getId()));
    try {
        out->hangup(CallOpParam());
    } catch (const Error &err) {
        hangup_status = err.status;
    }
    TEST_ASSERT(hangup_status == PJSIP_ESESSIONTERMINATED);

    answer.statusCode = PJSIP_SC_OK;
    in->answer(answer);
    TEST_ASSERT(wait_state(current.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_CONFIRMED));
    current->hangup(CallOpParam());

    /* A detached former owner is still stale during the new owner's BYE. */
    hangup_status = PJ_SUCCESS;
    try {
        out->hangup(CallOpParam());
    } catch (const Error &err) {
        hangup_status = err.status;
    }
    TEST_ASSERT(hangup_status == PJSIP_ESESSIONTERMINATED);
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());
    std::cout << "  rejectHangupWithDifferentOwner: PASSED\n";
}


void ObjectLifetimeTests::repeatHangupWhileDisconnecting()
{
    TestCallPtr out, in;
    CallOpParam answer;
    pjsua_call_id call_id;

    make_ringing_call(*callerAcc, port, out, in);
    answer.statusCode = PJSIP_SC_OK;
    in->answer(answer);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_CONFIRMED));

    call_id = out->getId();
    out->hangup(CallOpParam());
    TEST_ASSERT(out->state == PJSIP_INV_STATE_DISCONNECTED);
    TEST_ASSERT(pjsua_call_get_user_data(call_id) == NULL);
    TEST_ASSERT(pjsua_var.calls[call_id].inv &&
                pjsua_var.calls[call_id].hanging_up);

    /* The BYE response is still pending until the next event poll. */
    out->hangup(CallOpParam());
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());
    std::cout << "  repeatHangupWhileDisconnecting: PASSED\n";
}


void ObjectLifetimeTests::hangupInRemoteDisconnectCallback()
{
    for (DisconnectHangup action : { DisconnectHangup::Call,
                                     DisconnectHangup::AllThenCall })
    {
        TestCallPtr out, in;
        CallOpParam answer;

        make_ringing_call(*callerAcc, port, out, in);
        answer.statusCode = PJSIP_SC_OK;
        in->answer(answer);
        TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_CONFIRMED));

        in->hangupOnDisconnect = action;
        out->hangup(CallOpParam());

        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
        TEST_ASSERT(in->disconnectHangupStatus == PJ_SUCCESS);
        TEST_ASSERT(wait_no_calls());
    }
    std::cout << "  hangupInRemoteDisconnectCallback: PASSED\n";
}


#if PJ_HAS_THREADS
static void check_deferred_hangup(Account &caller, pj_uint16_t port,
                                  bool stale_owner)
{
    TestCallPtr out, in, current;
    CallOpParam answer;
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    pjsua_call *call;
    pj_status_t busy_status = PJ_SUCCESS;
    pj_status_t hangup_status = PJ_SUCCESS;
    bool started, pending = false, stop = false;

    make_ringing_call(caller, port, out, in);
    answer.statusCode = PJSIP_SC_OK;
    in->answer(answer);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_CONFIRMED));
    call = &pjsua_var.calls[out->getId()];
    if (stale_owner)
        current.reset(new TestCall(caller, out->getId()));

    pool = pjsua_pool_create("deferred", 512, 512);
    TEST_ASSERT(pool);
    g_locked = g_done = NULL;
    g_hold_ms = 0;
    started = pj_sem_create(pool, "locked", 0, 1, &g_locked) == PJ_SUCCESS &&
              pj_sem_create(pool, "done", 0, 1, &g_done) == PJ_SUCCESS &&
              pj_thread_create(pool, "busy", &hold_lock, call->inv->dlg,
                               0, 0, &thread) == PJ_SUCCESS;
    if (started) {
        pj_sem_wait(g_locked);
        if (stale_owner) {
            try {
                out->hangup(CallOpParam());
            } catch (const Error &err) {
                busy_status = err.status;
            }
        }
        /* Model a media wait while another thread holds the dialog. */
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        call->med_wait = PJ_TRUE;
        ++pjsua_var.med_wait_cnt;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);

        try {
            out->hangup(CallOpParam());
        } catch (const Error &err) {
            hangup_status = err.status;
        }
        pj_mutex_lock(pjsua_var.call_owner_mutex);
        pending = call->hangup_req.pending != PJ_FALSE;
        stop = call->hangup_req.stop != PJ_FALSE;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
        if (!stale_owner)
            out.reset();

        pj_mutex_lock(pjsua_var.call_owner_mutex);
        call->med_wait = PJ_FALSE;
        --pjsua_var.med_wait_cnt;
        pj_mutex_unlock(pjsua_var.call_owner_mutex);
        pj_sem_post(g_done);
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (g_locked)
        pj_sem_destroy(g_locked);
    if (g_done)
        pj_sem_destroy(g_done);
    pj_pool_release(pool);

    TEST_ASSERT(started);
    TEST_ASSERT(!stop);
    if (stale_owner) {
        TEST_ASSERT(busy_status == PJSIP_ESESSIONTERMINATED);
        TEST_ASSERT(hangup_status == PJSIP_ESESSIONTERMINATED);
        TEST_ASSERT(!pending);
        TEST_ASSERT(pjsua_call_is_active(current->getId()));
        TEST_ASSERT(in->state == PJSIP_INV_STATE_CONFIRMED);
        current->hangup(CallOpParam());
    } else {
        TEST_ASSERT(hangup_status == PJ_SUCCESS);
        TEST_ASSERT(pending);
    }
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());
}
#endif


void ObjectLifetimeTests::rejectDeferredHangupWithDifferentOwner()
{
#if PJ_HAS_THREADS
    check_deferred_hangup(*callerAcc, port, true);
    std::cout << "  rejectDeferredHangupWithDifferentOwner: PASSED\n";
#endif
}


void ObjectLifetimeTests::finishDeferredHangupAfterDeletingCall()
{
#if PJ_HAS_THREADS
    check_deferred_hangup(*callerAcc, port, false);
    std::cout << "  finishDeferredHangupAfterDeletingCall: PASSED\n";
#endif
}


void ObjectLifetimeTests::deleteCallWithLibraryBusy()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;
    bool ok, released;
    int id;

    std::cout << "\n=== CALL TEST: deleteCallWithLibraryBusy ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();

    ok = delete_while_locked(out, NULL);
    released = (pjsua_call_get_user_data(id) == NULL);

    /* Don't let the call's events reach the deleted object */
    if (!released && !out)
        pjsua_call_set_user_data(id, NULL);
    if (!ok)
        out.reset();
    TEST_ASSERT(ok);
    TEST_ASSERT(released);

    /* The hangup is retried after CALL_HANGUP_RETRY_INTERVAL (5 s) */
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  deleteCallWithLibraryBusy: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 1d: deleteCallWithDialogBusy
 *
 * Another thread holds the call's dialog lock for longer than a call API
 * waits for it. Deleting the Call object must detach it from the call at
 * once and still end the call, later. Its media objects must not leak
 * (checked by LeakSanitizer).
 *****************************************************************************/
void ObjectLifetimeTests::deleteCallWithDialogBusy()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;
    CallOpParam prm(true);
    bool ok;
    int id;

    std::cout << "\n=== CALL TEST: deleteCallWithDialogBusy ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();
    prm.statusCode = PJSIP_SC_OK;
    in->answer(prm);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(out->getMedia(0) != NULL);

    g_check_id = id;
    g_owner_while_deleting = out.get();
    ok = delete_while_locked(out, pjsua_var.calls[id].inv->dlg);
    g_check_id = PJSUA_INVALID_ID;
    if (!ok)
        out.reset();

    TEST_ASSERT(ok);
    /* Lookups must not find the object while it waits for the call */
    TEST_ASSERT(g_owner_while_deleting == NULL);
    TEST_ASSERT(pjsua_call_get_user_data(id) == NULL);
    /* The hangup is retried after CALL_HANGUP_RETRY_INTERVAL (5 s) */
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  deleteCallWithDialogBusy: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 1e: deleteCallWithLibraryBriefBusy
 *
 * Another thread holds the PJSUA lock for a while, shorter than a call API
 * waits for it. The hangup waits for the lock, it isn't put off.
 *****************************************************************************/
void ObjectLifetimeTests::deleteCallWithLibraryBriefBusy()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;
    bool ok;

    std::cout << "\n=== CALL TEST: deleteCallWithLibraryBriefBusy ==="
              << std::endl;

    make_ringing_call(*callerAcc, port, out, in);

    g_release_status = PJ_EUNKNOWN;
    ok = delete_while_locked(out, NULL, 300);
    if (!ok)
        out.reset();

    TEST_ASSERT(ok);
    TEST_ASSERT(g_release_status == PJ_SUCCESS);
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  deleteCallWithLibraryBriefBusy: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 1f: hangupRetryAfterSlotReuse
 *
 * The hangup of a deleted Call object is retried later, but its call ends
 * and a new call takes the slot first. The retry must not touch it.
 *****************************************************************************/
void ObjectLifetimeTests::hangupRetryAfterSlotReuse()
{
#if PJ_HAS_THREADS
    TestCallPtr out1, in1, out2, in2;
    CallOpParam prm(true);
    unsigned elapsed = 0;
    bool ok;
    int id;

    std::cout << "\n=== CALL TEST: hangupRetryAfterSlotReuse ===" << std::endl;

    make_ringing_call(*callerAcc, port, out1, in1);
    id = out1->getId();

    ok = delete_while_locked(out1, pjsua_var.calls[id].inv->dlg);
    if (!ok)
        out1.reset();
    TEST_ASSERT(ok);

    prm.statusCode = PJSIP_SC_BUSY_HERE;
    in1->hangup(prm);
    TEST_ASSERT(wait_no_calls());

    make_ringing_call(*callerAcc, port, out2, in2);
    TEST_ASSERT(out2->getId() == id || in2->getId() == id);

    /* Let the retry run, CALL_HANGUP_RETRY_INTERVAL (5 s) after the first
     * attempt
     */
    while (elapsed < WAIT_MS) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    TEST_ASSERT(out2->isActive());
    TEST_ASSERT(in2->isActive());

    prm.statusCode = PJSIP_SC_OK;
    out2->hangup(prm);
    TEST_ASSERT(wait_state(in2.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  hangupRetryAfterSlotReuse: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 1g: hangupRetryWhileBusy
 *
 * The call's dialog lock stays busy for a hangup retry of a deleted
 * Call object. The retry must not hold up event polling, and the next one
 * must follow, so the call is still hung up once the lock is free.
 *****************************************************************************/
void ObjectLifetimeTests::hangupRetryWhileBusy()
{
#if PJ_HAS_THREADS
    /* Released between the first and the second retry */
    const long hold_ms = 7500;
    TestCallPtr out, in;
    pj_pool_t *pool;
    pj_thread_t *thread = NULL;
    pj_time_val start, now, poll_start;
    long longest_poll = 0;
    bool ok;
    int id;

    std::cout << "\n=== CALL TEST: hangupRetryWhileBusy ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();

    pool = pjsua_pool_create("stuck", 512, 512);
    g_locked = g_done = NULL;
    g_hold_ms = 0;
    ok = pool &&
         pj_sem_create(pool, "locked", 0, 1, &g_locked) == PJ_SUCCESS &&
         pj_sem_create(pool, "done", 0, 1, &g_done) == PJ_SUCCESS &&
         pj_thread_create(pool, "stuck", &hold_lock,
                          pjsua_var.calls[id].inv->dlg, 0, 0,
                          &thread) == PJ_SUCCESS;
    if (ok) {
        pj_sem_wait(g_locked);
        out.reset();
        pj_gettimeofday(&start);
        do {
            pj_gettimeofday(&poll_start);
            pjsua_handle_events(50);
            pj_gettimeofday(&now);
            PJ_TIME_VAL_SUB(now, poll_start);
            if (PJ_TIME_VAL_MSEC(now) > longest_poll)
                longest_poll = PJ_TIME_VAL_MSEC(now);
            pj_gettimeofday(&now);
            PJ_TIME_VAL_SUB(now, start);
        } while (PJ_TIME_VAL_MSEC(now) < hold_ms);
        pj_sem_post(g_done);
        pj_thread_join(thread);
        pj_thread_destroy(thread);
    }
    if (g_locked)
        pj_sem_destroy(g_locked);
    if (g_done)
        pj_sem_destroy(g_done);
    if (pool)
        pj_pool_release(pool);
    if (!ok)
        out.reset();
    TEST_ASSERT(ok);

    /* A retry doesn't wait for the lock */
    TEST_ASSERT(longest_poll < PJSUA_ACQUIRE_CALL_TIMEOUT);
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  hangupRetryWhileBusy: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 1h: deleteCallInOwnCallback
 *
 * A Call object deletes itself from its own call state callback, as pjsua2
 * applications commonly do: when the call is disconnected, and while it is
 * still up, which then hangs it up. A call with media must not leak its
 * media objects (checked by LeakSanitizer).
 *****************************************************************************/
void ObjectLifetimeTests::deleteCallInOwnCallback()
{
    TestCallPtr out, in;
    TestCall *caller;
    CallOpParam prm(true);
    unsigned elapsed = 0;
    int id;

    std::cout << "\n=== CALL TEST: deleteCallInOwnCallback ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();
    out->deleteOnState = PJSIP_INV_STATE_DISCONNECTED;
    out.release();

    prm.statusCode = PJSIP_SC_BUSY_HERE;
    in->hangup(prm);
    TEST_ASSERT(wait_no_calls());
    TEST_ASSERT(pjsua_call_get_user_data(id) == NULL);
    /* Before the slot is reused, so the old object can't affect it */
    in.reset();

    /* The caller deletes itself when the callee's 180 arrives */
    prm.opt.videoCount = 0;
    g_incoming.reset();
    caller = new TestCall(*callerAcc);
    caller->deleteOnState = PJSIP_INV_STATE_EARLY;
    caller->makeCall("sip:callee@127.0.0.1:" + std::to_string(port), prm);

    while (elapsed < WAIT_MS && !g_incoming) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    in = PJSUA2_MOVE(g_incoming);
    TEST_ASSERT(in);
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());
    in.reset();

    /* The callee deletes itself when the ACK confirms the call */
    make_ringing_call(*callerAcc, port, out, in);
    in->deleteOnState = PJSIP_INV_STATE_CONFIRMED;
    prm.statusCode = PJSIP_SC_OK;
    in->answer(prm);
    in.release();
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  deleteCallInOwnCallback: PASSED\n";
}


/*****************************************************************************
 * Test 1i: deleteCallWhileClosing
 *
 * While the library is being destroyed, deleting a Call object only
 * detaches it from its call, and only if the call is still its own.
 *****************************************************************************/
void ObjectLifetimeTests::deleteCallWhileClosing()
{
    TestCallPtr out, in, second;
    bool detached, kept;
    unsigned elapsed = 0;
    int id;

    std::cout << "\n=== CALL TEST: deleteCallWhileClosing ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();

    /* As during libDestroy(), with no events polled meanwhile */
    pjsua_set_state(PJSUA_STATE_CLOSING);
    out.reset();
    detached = (pjsua_call_get_user_data(id) == NULL);
    out.reset(new TestCall(*callerAcc, id));
    second.reset(new TestCall(*callerAcc, id));
    out.reset();
    kept = (pjsua_call_get_user_data(id) == second.get());
    pjsua_set_state(PJSUA_STATE_RUNNING);

    pjsua_call_set_user_data(id, NULL);
    second.reset();

    /* The library hangs up the calls itself, the Calls don't */
    while (elapsed < 1000) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    TEST_ASSERT(in->isActive());

    pjsua_call_hangup_all();
    TEST_ASSERT(wait_no_calls());
    TEST_ASSERT(detached);
    TEST_ASSERT(kept);

    std::cout << "  deleteCallWhileClosing: PASSED\n";
}


/*****************************************************************************
 * Test 1j: hangupRetryWhileClosing
 *
 * The hangup of a deleted Call object is retried later, but the library
 * starts being destroyed first. The retry must not hang up the call, the
 * library ends it itself.
 *****************************************************************************/
void ObjectLifetimeTests::hangupRetryWhileClosing()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;
    unsigned elapsed = 0;
    bool ok, active;

    std::cout << "\n=== CALL TEST: hangupRetryWhileClosing ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);

    ok = delete_while_locked(out, pjsua_var.calls[out->getId()].inv->dlg);
    if (!ok)
        out.reset();
    TEST_ASSERT(ok);

    /* As during libDestroy(), past CALL_HANGUP_RETRY_INTERVAL (5 s) */
    pjsua_set_state(PJSUA_STATE_CLOSING);
    while (elapsed < WAIT_MS) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    active = in->isActive();
    pjsua_set_state(PJSUA_STATE_RUNNING);

    pjsua_call_hangup_all();
    TEST_ASSERT(wait_no_calls());
    TEST_ASSERT(active);

    std::cout << "  hangupRetryWhileClosing: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 2: deleteCallAfterSlotReuse
 *
 * The Call objects of a disconnected call are kept alive while a new call
 * takes their slots, then deleted. The new call must stay up and keep
 * reporting its state to its own Call objects.
 *****************************************************************************/
void ObjectLifetimeTests::deleteCallAfterSlotReuse()
{
    TestCallPtr out1, in1, out2, in2;
    CallOpParam prm(true);

    prm.opt.videoCount = 0;
    std::cout << "\n=== CALL TEST: deleteCallAfterSlotReuse ===" << std::endl;

    make_ringing_call(*callerAcc, port, out1, in1);
    prm.statusCode = PJSIP_SC_BUSY_HERE;
    in1->hangup(prm);
    TEST_ASSERT(wait_state(out1.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    make_ringing_call(*callerAcc, port, out2, in2);

    /* Both slots of the old call now belong to the new call. */
    TEST_ASSERT(out1->getId() != in1->getId());
    TEST_ASSERT(out2->getId() == out1->getId() ||
                out2->getId() == in1->getId());
    TEST_ASSERT(in2->getId() == out1->getId() ||
                in2->getId() == in1->getId());
    TEST_ASSERT(Call::lookup(out2->getId()) == out2.get());
    TEST_ASSERT(Call::lookup(in2->getId()) == in2.get());

    out1.reset();
    in1.reset();

    TEST_ASSERT(out2->isActive());
    TEST_ASSERT(in2->isActive());
    TEST_ASSERT(Call::lookup(out2->getId()) == out2.get());
    TEST_ASSERT(Call::lookup(in2->getId()) == in2.get());

    prm.statusCode = PJSIP_SC_OK;
    in2->answer(prm);
    TEST_ASSERT(wait_state(out2.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(wait_state(in2.get(), PJSIP_INV_STATE_CONFIRMED));

    prm.statusCode = PJSIP_SC_OK;
    out2->hangup(prm);
    TEST_ASSERT(wait_state(in2.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  deleteCallAfterSlotReuse: PASSED\n";
}


/*****************************************************************************
 * Test 3: deleteAccountAfterSlotReuse
 *
 * An Account object is kept alive after shutdown() while a new account
 * takes its id, then deleted. The new account must stay, and deleting it
 * must still delete its account.
 *****************************************************************************/
void ObjectLifetimeTests::deleteAccountAfterSlotReuse()
{
    std::unique_ptr<Account> acc1(new TestAccount);
    std::unique_ptr<Account> acc2(new TestAccount);
    AccountConfig cfg;
    int id, old_id;

    std::cout << "\n=== ACCOUNT TEST: deleteAccountAfterSlotReuse ==="
              << std::endl;

    cfg.idUri = "sip:old@127.0.0.1";
    acc1->create(cfg);
    old_id = acc1->getId();
    acc1->shutdown();
    TEST_ASSERT(!pjsua_acc_is_valid(old_id));

    cfg.idUri = "sip:new@127.0.0.1";
    acc2->create(cfg);
    id = acc2->getId();
    TEST_ASSERT(id == old_id);

    /* The old object no longer refers to the id */
    TEST_ASSERT(!acc1->isValid());
    {
        int def = pjsua_acc_get_default();
        bool failed = false;

        try {
            acc1->setDefault();
        } catch (const Error &) {
            failed = true;
        }
        TEST_ASSERT(failed);
        TEST_ASSERT(pjsua_acc_get_default() == def);
    }

    acc1.reset();

    TEST_ASSERT(pjsua_acc_is_valid(id));

    acc2.reset();

    TEST_ASSERT(!pjsua_acc_is_valid(id));

    std::cout << "  deleteAccountAfterSlotReuse: PASSED\n";
}


/*****************************************************************************
 * Test 4: deleteAccountDeletedUnderneath
 *
 * The account of an Account object is deleted without the object, e.g. by
 * a library restart, and a new account takes its id. Deleting the old
 * object must not touch the new account.
 *****************************************************************************/
void ObjectLifetimeTests::deleteAccountDeletedUnderneath()
{
    std::unique_ptr<Account> acc1(new TestAccount);
    std::unique_ptr<Account> acc2(new TestAccount);
    AccountConfig cfg;
    int id, old_id;

    std::cout << "\n=== ACCOUNT TEST: deleteAccountDeletedUnderneath ==="
              << std::endl;

    cfg.idUri = "sip:old@127.0.0.1";
    acc1->create(cfg);
    old_id = acc1->getId();
    TEST_ASSERT(pjsua_acc_del(old_id) == PJ_SUCCESS);

    cfg.idUri = "sip:new@127.0.0.1";
    acc2->create(cfg);
    id = acc2->getId();
    TEST_ASSERT(id == old_id);

    acc1.reset();

    TEST_ASSERT(pjsua_acc_is_valid(id));

    acc2.reset();

    TEST_ASSERT(!pjsua_acc_is_valid(id));

    std::cout << "  deleteAccountDeletedUnderneath: PASSED\n";
}


/*****************************************************************************
 * Test 5: detachWaitsForCallback
 *
 * Another thread holds the PJSUA lock, so that a callback blocks after
 * looking up the Call object and before reaching onCallState().
 * detachCallbacks() must not return until that callback has finished, and
 * no callback may be dispatched after that. Deleting the object must still
 * hang up the call.
 *****************************************************************************/

/* Dispatch the call's state to its Call object, as PJSUA-LIB does */
static void dispatch_state(int call_id)
{
    pjsip_event e;

    pj_bzero(&e, sizeof(e));
    (*pjsua_var.ua_cfg.cb.on_call_state)(call_id, &e);
}

#if PJ_HAS_THREADS
/* Run it in a new thread registered to PJLIB */
static std::thread start_thread(std::function<void()> fn)
{
    return std::thread([fn]() {
        pj_thread_desc desc;
        pj_thread_t *thread;

        pj_bzero(desc, sizeof(desc));
        if (pj_thread_register("lifetime", desc, &thread) == PJ_SUCCESS) {
            fn();
            pj_thread_unregister();
        }
    });
}

static bool wait_until(std::function<bool()> cond)
{
    unsigned elapsed = 0;

    while (elapsed < WAIT_MS && !cond()) {
        pj_thread_sleep(10);
        elapsed += 10;
    }
    return cond();
}

static bool in_callback(const Call *call)
{
    const pjsua_call_cb *cb;
    bool found = false;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    for (cb = pjsua_var.call_cb_list.next; cb != &pjsua_var.call_cb_list;
         cb = cb->next)
    {
        found = found || cb->owner == call;
    }
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    return found;
}

static bool is_detached(int call_id)
{
    bool detached;

    pj_mutex_lock(pjsua_var.call_owner_mutex);
    detached = pjsua_var.calls[call_id].cb_detached != PJ_FALSE;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
    return detached;
}

/* Detach from a new thread while a callback is blocked by the PJSUA lock */
static void detach_while_blocked(TestCall *call, bool register_thread)
{
    const int id = call->getId();
    const int before = call->callbacks;
    std::atomic<bool> locked(false), release(false), returned(false);
    std::atomic<int> seen(-1);
    std::atomic<bool> failed(false), left_registered(false);
    bool entered, waiting, early;

    std::thread holder = start_thread([&]() {
        PJSUA_LOCK();
        locked = true;
        while (!release)
            pj_thread_sleep(10);
        PJSUA_UNLOCK();
    });
    bool ok = wait_until([&]() { return locked.load(); });

    std::thread dispatcher = start_thread([&]() { dispatch_state(id); });
    entered = wait_until([&]() { return in_callback(call); });

    std::function<void()> detach = [&]() {
        try {
            call->detachCallbacks();
        } catch (const Error &) {
            failed = true;
        }
        seen = call->callbacks.load();
        returned = true;
    };
    std::thread detacher = register_thread ? start_thread(detach) :
                           std::thread([&]() {
                               detach();
                               left_registered = pj_thread_is_registered() !=
                                                 PJ_FALSE;
                           });
    waiting = wait_until([&]() { return is_detached(id); });
    pj_thread_sleep(300);
    early = returned;

    release = true;
    holder.join();
    dispatcher.join();
    detacher.join();

    TEST_ASSERT(ok);
    TEST_ASSERT(entered);
    TEST_ASSERT(waiting);
    TEST_ASSERT(!early);
    TEST_ASSERT(!failed);
    TEST_ASSERT(!left_registered);
    /* The blocked callback was delivered before detaching returned */
    TEST_ASSERT(seen == before + 1);

    dispatch_state(id);
    TEST_ASSERT(call->callbacks == before + 1);
    TEST_ASSERT(pjsua_call_get_user_data(id) == call);
}
#endif

void ObjectLifetimeTests::detachWaitsForCallback()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;

    std::cout << "\n=== CALL TEST: detachWaitsForCallback ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    detach_while_blocked(out.get(), true);

    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  detachWaitsForCallback: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 5a: detachWithLibraryLocked
 *
 * The detaching thread itself holds the PJSUA lock that the callback in
 * progress is waiting for. It must be released during the wait, and held
 * again afterwards.
 *****************************************************************************/
void ObjectLifetimeTests::detachWithLibraryLocked()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;
    bool entered, locked;
    unsigned level;
    int id, before, seen;

    std::cout << "\n=== CALL TEST: detachWithLibraryLocked ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();
    before = out->callbacks;

    PJSUA_LOCK();
    PJSUA_LOCK();
    std::thread dispatcher = start_thread([&]() { dispatch_state(id); });
    entered = wait_until([&]() { return in_callback(out.get()); });
    out->detachCallbacks();
    seen = out->callbacks;
    locked = PJSUA_LOCK_IS_LOCKED() != PJ_FALSE;
    level = pjsua_var.mutex_nesting_level;
    PJSUA_UNLOCK();
    PJSUA_UNLOCK();
    dispatcher.join();

    TEST_ASSERT(entered);
    TEST_ASSERT(seen == before + 1);
    TEST_ASSERT(locked);
    TEST_ASSERT(level == 2);

    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  detachWithLibraryLocked: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 5b: detachFromUnregisteredThread
 *
 * The same as test 5 from a thread not registered to PJLIB, such as a
 * garbage collector's. It must not be left registered.
 *****************************************************************************/
void ObjectLifetimeTests::detachFromUnregisteredThread()
{
#if PJ_HAS_THREADS
    TestCallPtr out, in;
    bool left_registered = true;

    std::cout << "\n=== CALL TEST: detachFromUnregisteredThread ==="
              << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    detach_while_blocked(out.get(), false);

    /* Delete it there as well, which hangs up the call */
    std::thread([&]() {
        out.reset();
        left_registered = pj_thread_is_registered() != PJ_FALSE;
    }).join();
    TEST_ASSERT(!left_registered);
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  detachFromUnregisteredThread: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 5c: detachInOwnCallback
 *
 * A Call object detaches and deletes itself in its own callback, when the
 * call is disconnected and while it is still up. It must not wait for the
 * callback it is in, and the live call must still be hung up. The call may
 * also be disconnected inside makeCall(), which must not use the object then.
 *****************************************************************************/
void ObjectLifetimeTests::detachInOwnCallback()
{
    std::cout << "\n=== CALL TEST: detachInOwnCallback ===" << std::endl;

    for (pjsip_inv_state state : {PJSIP_INV_STATE_DISCONNECTED,
                                  PJSIP_INV_STATE_CONFIRMED})
    {
        TestCallPtr out, in;
        CallOpParam prm(true);
        bool deleted = false;
        int id;

        make_ringing_call(*callerAcc, port, out, in);
        id = out->getId();
        out->hook = [state, &deleted](TestCall *call) {
            if (call->state != state)
                return false;
            call->detachCallbacks();
            delete call;
            deleted = true;
            return true;
        };
        out.release();

        if (state == PJSIP_INV_STATE_DISCONNECTED) {
            prm.statusCode = PJSIP_SC_BUSY_HERE;
            in->hangup(prm);
        } else {
            prm.statusCode = PJSIP_SC_OK;
            in->answer(prm);
        }
        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
        TEST_ASSERT(wait_no_calls());
        TEST_ASSERT(deleted);
        TEST_ASSERT(pjsua_call_get_user_data(id) == NULL);
    }

    /* Hang up on CALLING, i.e. inside makeCall(), which still succeeds */
    for (bool del : {false, true}) {
        TestCallPtr call(new TestCall(*callerAcc));
        CallOpParam prm(true);
        bool in_make_call = true, disconnected = false;

        call->hook = [&, del](TestCall *c) {
            if (c->state == PJSIP_INV_STATE_CALLING) {
                c->hangup(CallOpParam(true));
                return del;
            }
            if (c->state != PJSIP_INV_STATE_DISCONNECTED)
                return false;
            disconnected = in_make_call;
            if (del) {
                c->detachCallbacks();
                call.reset();
            }
            return del;
        };
        prm.opt.videoCount = 0;
        prm.opt.textCount = 0;
        call->makeCall("sip:callee@127.0.0.1:" + std::to_string(port), prm);
        in_make_call = false;
        TEST_ASSERT(disconnected);
        TEST_ASSERT(!call == del);
        TEST_ASSERT(del || call->getId() != PJSUA_INVALID_ID);
        TEST_ASSERT(wait_no_calls());
        g_incoming.reset();
    }

    std::cout << "  detachInOwnCallback: PASSED\n";
}


/*****************************************************************************
 * Test 5d: detachInNestedCallback
 *
 * Detaching in a callback dispatched from inside another callback of the
 * same object must not wait for either, and must stop further ones.
 *****************************************************************************/
void ObjectLifetimeTests::detachInNestedCallback()
{
    TestCallPtr out, in;
    int id, before, depth = 0;

    std::cout << "\n=== CALL TEST: detachInNestedCallback ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();
    before = out->callbacks;
    out->hook = [id, &depth](TestCall *call) {
        if (++depth == 1) {
            dispatch_state(id);
            /* Detached by the nested callback, not delivered */
            dispatch_state(id);
        } else {
            call->detachCallbacks();
        }
        return false;
    };
    dispatch_state(id);
    TEST_ASSERT(depth == 2);
    TEST_ASSERT(out->callbacks == before + 2);

    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  detachInNestedCallback: PASSED\n";
}


/*****************************************************************************
 * Test 5e: detachParentBeforeChildStarts
 *
 * The new call of a transfer refers to the old Call object until its first
 * callback. Detaching the old object at that point must not stop the
 * callbacks of the new object.
 *****************************************************************************/
void ObjectLifetimeTests::detachParentBeforeChildStarts()
{
    TestCallPtr out, in, child;
    pj_str_t dst = pj_str((char*)"sip:callee@127.0.0.1");
    pjsip_status_code code = PJSIP_SC_ACCEPTED;
    pjsua_call_setting opt;
    int id, before, child_callbacks, child_id;

    std::cout << "\n=== CALL TEST: detachParentBeforeChildStarts ==="
              << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = in->getId();
    out->transferHook = [&](OnCallTransferRequestParam &tprm) {
        child.reset(new TestCall(*callerAcc));
        tprm.newCall = child.get();
        out->detachCallbacks();
    };
    pjsua_call_setting_default(&opt);
    (*pjsua_var.ua_cfg.cb.on_call_transfer_request2)(out->getId(), &dst,
                                                     &code, &opt);
    before = out->callbacks;

    /* Let the callee's slot stand for the new call, not looked up yet */
    pjsua_call_set_user_data(id, out.get());
    pjsua_var.calls[id].owner_seen = PJ_FALSE;
    out->detachCallbacks();
    dispatch_state(id);
    child_callbacks = child ? child->callbacks.load() : -1;
    child_id = child ? child->getId() : PJSUA_INVALID_ID;

    pjsua_call_set_user_data(id, in.get());

    TEST_ASSERT(child_callbacks == 1);
    TEST_ASSERT(child_id == id);
    TEST_ASSERT(out->getId() != id);
    TEST_ASSERT(out->callbacks == before);

    child.reset();
    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  detachParentBeforeChildStarts: PASSED\n";
}


/*****************************************************************************
 * Test 5f: detachParentOfTransferredCall
 *
 * A Call object accepts a transfer with a new Call object and detaches
 * itself. The new object must still get its callbacks, also after the old
 * one is deleted, which hangs up only the old call.
 *****************************************************************************/
void ObjectLifetimeTests::detachParentOfTransferredCall()
{
    TestCallPtr out, in, child, target;
    CallOpParam prm(true);
    unsigned elapsed = 0;
    int before;

    std::cout << "\n=== CALL TEST: detachParentOfTransferredCall ==="
              << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    prm.opt.videoCount = 0;
    prm.statusCode = PJSIP_SC_OK;
    in->answer(prm);
    TEST_ASSERT(wait_state(out.get(), PJSIP_INV_STATE_CONFIRMED));
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_CONFIRMED));

    before = out->callbacks;
    out->transferHook = [&](OnCallTransferRequestParam &tprm) {
        child.reset(new TestCall(*callerAcc));
        tprm.newCall = child.get();
        out->detachCallbacks();
    };
    in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
             CallOpParam(true));
    while (elapsed < WAIT_MS && !g_incoming) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
    target = PJSUA2_MOVE(g_incoming);
    TEST_ASSERT(target);
    TEST_ASSERT(child);
    TEST_ASSERT(wait_state(child.get(), PJSIP_INV_STATE_EARLY));
    TEST_ASSERT(child->getId() != out->getId());

    dispatch_state(out->getId());
    TEST_ASSERT(out->callbacks == before);

    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    target->answer(prm);
    TEST_ASSERT(wait_state(child.get(), PJSIP_INV_STATE_CONFIRMED));

    child.reset();
    TEST_ASSERT(wait_state(target.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  detachParentOfTransferredCall: PASSED\n";
}


/*****************************************************************************
 * Test 5g: detachReusedInTransfer
 *
 * The Call accepts a transfer without giving a new Call:
 * - detached in its callback: the transfer is declined.
 * - detached after it, before the new call starts: the new call takes it as
 *   owner, and must be detached as well. It never moves the Call's ID, and
 *   deleting the Call hangs the new call up.
 * - detached and deleted, while the hangup of its call waits for the dialog:
 *   the call has no owner then, but a transfer of it is still declined.
 *****************************************************************************/
void ObjectLifetimeTests::detachReusedInTransfer()
{
    std::cout << "\n=== CALL TEST: detachReusedInTransfer ===" << std::endl;

    /* Detached in the callback */
    {
        TestCallPtr out, in;

        make_connected_call(*callerAcc, port, out, in);
        out->transferHook = [&](OnCallTransferRequestParam &) {
            out->detachCallbacks();
        };
        in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
                 CallOpParam(true));
        TEST_ASSERT(wait_transfer_status(in.get(), PJSIP_SC_DECLINE));
        TEST_ASSERT(!g_incoming);

        out.reset();
        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
        TEST_ASSERT(wait_no_calls());
    }

#if PJ_HAS_THREADS
    /* Detached after the callback, while the new call waits for the lock */
    {
        TestCallPtr out, in, target;
        std::atomic<bool> accepting(false), locked(false), detached(false);
        bool ok = false;
        int id, before, new_id = PJSUA_INVALID_ID;

        make_connected_call(*callerAcc, port, out, in);
        id = out->getId();
        out->transferHook = [&](OnCallTransferRequestParam &) {
            accepting = true;
            ok = wait_until([&]() { return locked.load(); });
        };
        std::thread detacher = start_thread([&]() {
            const Call *call = out.get();

            wait_until([&]() { return accepting.load(); });
            PJSUA_LOCK();
            locked = true;
            if (wait_until([&]() { return !in_callback(call); })) {
                out->detachCallbacks();
                detached = true;
            }
            PJSUA_UNLOCK();
        });
        in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
                 CallOpParam(true));
        bool started = wait_incoming();
        detacher.join();
        TEST_ASSERT(ok);
        TEST_ASSERT(detached);
        TEST_ASSERT(started);
        target = PJSUA2_MOVE(g_incoming);
        before = out->callbacks;
        TEST_ASSERT(out->getId() == id);

        /* Looking the new call up doesn't move the ID, nor dispatches */
        for (int i = 0; i < (int)pjsua_var.ua_cfg.max_calls; ++i) {
            if (i != id && pjsua_call_get_user_data(i) == out.get())
                new_id = i;
        }
        TEST_ASSERT(new_id != PJSUA_INVALID_ID);
        dispatch_state(new_id);
        TEST_ASSERT(out->callbacks == before);
        TEST_ASSERT(out->getId() == id);

        /* Deleting the Call ends both its call and the new one */
        out.reset();
        TEST_ASSERT(wait_state(target.get(), PJSIP_INV_STATE_DISCONNECTED));
        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
        target.reset();
        TEST_ASSERT(wait_no_calls());
    }

    /* Detached and deleted, while its hangup waits for the dialog */
    {
        TestCallPtr out, in;
        bool ok;
        int id;

        make_connected_call(*callerAcc, port, out, in);
        id = out->getId();
        out->detachCallbacks();
        ok = delete_while_locked(out, pjsua_var.calls[id].inv->dlg);
        if (!ok)
            out.reset();
        TEST_ASSERT(ok);
        /* No owner, and the hangup is retried later */
        TEST_ASSERT(pjsua_call_get_user_data(id) == NULL);
        TEST_ASSERT(!pjsua_var.calls[id].hanging_up);

        in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
                 CallOpParam(true));
        TEST_ASSERT(wait_transfer_status(in.get(), PJSIP_SC_DECLINE));
        TEST_ASSERT(!g_incoming);

        /* Rather than wait for the retry */
        in->hangup(CallOpParam(true));
        TEST_ASSERT(wait_no_calls());
    }
#endif

    std::cout << "  detachReusedInTransfer: PASSED\n";
}


/*****************************************************************************
 * Test 5h: deleteBeforeTransferStarts
 *
 * The Call is deleted by another thread after it has accepted a transfer,
 * while the new call waits for the PJSUA lock to start. The new call goes
 * ahead without an owner: it must not get the deleted object, and must have a
 * copy of the Call-ID the object gave. If the Call was detached first, or the
 * application has hung up the call, there is no new call.
 *****************************************************************************/
void ObjectLifetimeTests::deleteBeforeTransferStarts()
{
#if PJ_HAS_THREADS
    std::cout << "\n=== CALL TEST: deleteBeforeTransferStarts ==="
              << std::endl;

    enum { DELETE_ONLY, DETACH_DELETE, HANGUP, NUM_CASES };

    for (int i = 0; i < NUM_CASES; ++i) {
        TestCallPtr out, in, child, target;
        std::atomic<bool> accepting(false), locked(false), deleted(false);
        /* Allocated, and short enough for CallInfo */
        const string call_id(100, 'x');
        bool ok = false, started;
        const void *gone;

        make_connected_call(*callerAcc, port, out, in);
        gone = out.get();
        out->transferHook = [&](OnCallTransferRequestParam &tprm) {
            child.reset(new TestCall(*callerAcc));
            tprm.newCall = child.get();
            tprm.opt.customCallId = call_id;
            if (i == HANGUP)
                out->hangup(CallOpParam(true));
            accepting = true;
            ok = wait_until([&]() { return locked.load(); });
        };
        std::thread deleter = start_thread([&]() {
            const Call *call = out.get();

            wait_until([&]() { return accepting.load(); });
            PJSUA_LOCK();
            locked = true;
            if (wait_until([&]() { return !in_callback(call); })) {
                if (i != DELETE_ONLY)
                    out->detachCallbacks();
                out.reset();
                deleted = true;
            }
            PJSUA_UNLOCK();
        });
        in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
                 CallOpParam(true));
        started = (i == DELETE_ONLY) ? wait_incoming() :
                  wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED) &&
                  g_incoming;
        deleter.join();
        TEST_ASSERT(ok);
        TEST_ASSERT(deleted);
        TEST_ASSERT(started == (i == DELETE_ONLY));
        target = PJSUA2_MOVE(g_incoming);
        TEST_ASSERT(!target || target->getInfo().callIdString == call_id);
        /* The target may have been allocated at the deleted Call's address */
        for (int j = 0; j < (int)pjsua_var.ua_cfg.max_calls; ++j) {
            TEST_ASSERT((target && j == target->getId()) ||
                        pjsua_call_get_user_data(j) != gone);
        }
        TEST_ASSERT(child->getId() == PJSUA_INVALID_ID);

        target.reset();
        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
        in.reset();
        TEST_ASSERT(wait_no_calls());
    }

    std::cout << "  deleteBeforeTransferStarts: PASSED\n";
#endif
}


/*****************************************************************************
 * Test 5i: hangupInTransferRequest
 *
 * The application hangs up the call in onCallTransferRequest(), and:
 * - deletes the object in onCallState() but accepts the transfer: the
 *   dispatcher must not use the object after the callback, and declines it.
 * - the same, but rejects the transfer: its status code is kept.
 * - only detaches the object in onCallState(), and accepts the transfer
 *   without a new Call: nothing would own the new call, it is declined.
 *****************************************************************************/
void ObjectLifetimeTests::hangupInTransferRequest()
{
    enum { ACCEPT_DELETE, REJECT_DELETE, DETACH_ON_DISCONNECT, NUM_CASES };

    std::cout << "\n=== CALL TEST: hangupInTransferRequest ===" << std::endl;

    for (int i = 0; i < NUM_CASES; ++i) {
        TestCallPtr out, in, child;
        TestCall *call;
        bool requested = false;

        make_connected_call(*callerAcc, port, out, in);
        call = out.get();
        call->transferHook = [&](OnCallTransferRequestParam &tprm) {
            if (i == ACCEPT_DELETE) {
                child.reset(new TestCall(*callerAcc));
                tprm.newCall = child.get();
                tprm.opt.customCallId = string(200, 'x');
            } else if (i == REJECT_DELETE) {
                tprm.statusCode = PJSIP_SC_BUSY_HERE;
            }
            requested = true;
            call->hangup(CallOpParam(true));
        };
        if (i == DETACH_ON_DISCONNECT) {
            call->hook = [](TestCall *c) {
                if (c->state == PJSIP_INV_STATE_DISCONNECTED)
                    c->detachCallbacks();
                return false;
            };
        } else {
            call->deleteOnState = PJSIP_INV_STATE_DISCONNECTED;
            out.release();
        }
        g_refer_status = 0;
        in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
                 CallOpParam(true));
        TEST_ASSERT(wait_refer_status(i == REJECT_DELETE ?
                                      PJSIP_SC_BUSY_HERE :
                                      PJSIP_SC_DECLINE));
        TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
        TEST_ASSERT(requested);
        TEST_ASSERT(!g_incoming);
        TEST_ASSERT(!child || child->getId() == PJSUA_INVALID_ID);

        out.reset();
        TEST_ASSERT(wait_no_calls());
    }

    std::cout << "  hangupInTransferRequest: PASSED\n";
}


/*****************************************************************************
 * Test 5j: transferAfterDetach
 *
 * A request to transfer a detached call is declined.
 *****************************************************************************/
void ObjectLifetimeTests::transferAfterDetach()
{
    TestCallPtr out, in;

    std::cout << "\n=== CALL TEST: transferAfterDetach ===" << std::endl;

    make_connected_call(*callerAcc, port, out, in);
    out->detachCallbacks();
    in->xfer("sip:callee@127.0.0.1:" + std::to_string(port),
             CallOpParam(true));
    TEST_ASSERT(wait_transfer_status(in.get(), PJSIP_SC_DECLINE));

    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());
    TEST_ASSERT(!g_incoming);

    std::cout << "  transferAfterDetach: PASSED\n";
}


/*****************************************************************************
 * Test 5k: detachInStreamDestroyed
 *
 * On disconnect, onStreamDestroyed() is followed by onCallState(), unless
 * the call was detached in the former. The two are usually dispatched
 * separately, but in one go if a stream is still up. The object may also be
 * deleted in the former.
 *****************************************************************************/
void ObjectLifetimeTests::detachInStreamDestroyed()
{
    std::cout << "\n=== CALL TEST: detachInStreamDestroyed ===" << std::endl;

    for (int i = 0; i < 6; ++i) {
        const bool detach = (i % 3) != 0, del = (i % 3) == 2;
        const bool stream_up = i >= 3;
        TestCallPtr out, in;
        int before, streams = 0;

        make_connected_call(*callerAcc, port, out, in);
        before = out->callbacks;
        out->streamHook = [&]() {
            ++streams;
            if (detach)
                out->detachCallbacks();
            if (del)
                out.reset();
        };
        if (stream_up) {
            const int id = out->getId();
            pjsip_inv_session *inv = pjsua_var.calls[id].inv;

            /* PJSUA-LIB stops the streams first, so fake the state */
            inv->state = PJSIP_INV_STATE_DISCONNECTED;
            dispatch_state(id);
            inv->state = PJSIP_INV_STATE_CONFIRMED;
        } else {
            in->hangup(CallOpParam(true));
            TEST_ASSERT(wait_no_calls());
        }
        TEST_ASSERT(streams == 1);
        TEST_ASSERT(!out == del);
        TEST_ASSERT(del || out->callbacks == before + (detach ? 0 : 1));

        if (stream_up) {
            if (out)
                out->streamHook = NULL;
            in->hangup(CallOpParam(true));
            TEST_ASSERT(wait_no_calls());
        }
    }

    std::cout << "  detachInStreamDestroyed: PASSED\n";
}


/*****************************************************************************
 * Test 5l: dtmfDigitAfterSlotReuse
 *
 * onDtmfDigit() follows onDtmfEvent(), but not when the call's slot has got
 * another object in the meantime.
 *****************************************************************************/
void ObjectLifetimeTests::dtmfDigitAfterSlotReuse()
{
    TestCallPtr out, in, other;
    pjsua_dtmf_event event;
    int id;

    std::cout << "\n=== CALL TEST: dtmfDigitAfterSlotReuse ===" << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    id = out->getId();
    pj_bzero(&event, sizeof(event));
    event.method = PJSUA_DTMF_METHOD_RFC2833;
    event.digit = '1';

    (*pjsua_var.ua_cfg.cb.on_dtmf_event)(id, &event);
    TEST_ASSERT(out->digits == 1);

    /* This takes over the call */
    out->dtmfHook = [&]() { other.reset(new TestCall(*callerAcc, id)); };
    (*pjsua_var.ua_cfg.cb.on_dtmf_event)(id, &event);
    pjsua_call_set_user_data(id, out.get());
    TEST_ASSERT(out->digits == 1);
    TEST_ASSERT(other->digits == 0);

    other.reset();
    out.reset();
    TEST_ASSERT(wait_state(in.get(), PJSIP_INV_STATE_DISCONNECTED));
    TEST_ASSERT(wait_no_calls());

    std::cout << "  dtmfDigitAfterSlotReuse: PASSED\n";
}


/* Runs PJSUA2's replace callback, then leaves the state another thread would
 * by detaching and deleting the Call right after it: nothing can run between
 * the callback and the new call taking its owner, so it is set directly.
 */
static decltype(pjsua_callback::on_call_replace_request2) g_replace_cb;

static void replace_then_owner_gone(pjsua_call_id call_id,
                                    pjsip_rx_data *rdata, int *st_code,
                                    pj_str_t *st_text,
                                    pjsua_call_setting *opt)
{
    (*g_replace_cb)(call_id, rdata, st_code, st_text, opt);
    pj_mutex_lock(pjsua_var.call_owner_mutex);
    pjsua_var.calls[call_id].user_data = NULL;
    pjsua_var.calls[call_id].cb_detached = PJ_TRUE;
    pj_mutex_unlock(pjsua_var.call_owner_mutex);
}


/*****************************************************************************
 * Test 5m: replaceWithoutOwner
 *
 * A request to replace a call is declined if the call is detached, before or
 * in onCallReplaceRequest(), or if the application hangs it up there and
 * deletes or detaches the object in onCallState(). After deleting, the
 * dispatcher must not use the object, and keeps a rejection by the
 * application. It is also declined if the object is detached and deleted
 * after the callback, before the new call takes its owner.
 *****************************************************************************/
void ObjectLifetimeTests::replaceWithoutOwner()
{
    enum { DETACHED, DETACH_IN_CALLBACK, HANGUP_DELETE, REJECT_DELETE,
           DETACH_ON_DISCONNECT, OWNER_GONE, NUM_CASES };

    std::cout << "\n=== CALL TEST: replaceWithoutOwner ===" << std::endl;

    for (int i = 0; i < NUM_CASES; ++i) {
        TestCallPtr out, in, child, replacing;
        TestCall *call;
        CallOpParam prm(true);
        SipHeader hdr;
        const pjsip_dialog *dlg;
        bool requested = false;

        make_connected_call(*callerAcc, port, out, in);
        call = in.get();
        call->replaceHook = [&](OnCallReplaceRequestParam &rprm) {
            requested = true;
            if (i == DETACH_IN_CALLBACK) {
                call->detachCallbacks();
                return;
            }
            if (i == OWNER_GONE)
                return;
            if (i == HANGUP_DELETE) {
                child.reset(new TestCall(*calleeAcc));
                rprm.newCall = child.get();
            } else if (i == REJECT_DELETE) {
                rprm.statusCode = PJSIP_SC_BUSY_HERE;
            }
            call->hangup(CallOpParam(true));
        };

        dlg = pjsua_var.calls[in->getId()].inv->dlg;
        hdr.hName = "Replaces";
        hdr.hValue = string(dlg->call_id->id.ptr, dlg->call_id->id.slen) +
                     ";to-tag=" + string(dlg->local.info->tag.ptr,
                                         dlg->local.info->tag.slen) +
                     ";from-tag=" + string(dlg->remote.info->tag.ptr,
                                           dlg->remote.info->tag.slen);
        prm.txOption.headers.push_back(hdr);
        prm.opt.videoCount = 0;
        prm.opt.textCount = 0;

        if (i == DETACHED) {
            call->detachCallbacks();
        } else if (i == HANGUP_DELETE || i == REJECT_DELETE) {
            call->deleteOnState = PJSIP_INV_STATE_DISCONNECTED;
            in.release();
        } else if (i == DETACH_ON_DISCONNECT) {
            call->hook = [](TestCall *c) {
                if (c->state == PJSIP_INV_STATE_DISCONNECTED)
                    c->detachCallbacks();
                return false;
            };
        } else if (i == OWNER_GONE) {
            g_replace_cb = pjsua_var.ua_cfg.cb.on_call_replace_request2;
            pjsua_var.ua_cfg.cb.on_call_replace_request2 =
                &replace_then_owner_gone;
        }

        replacing.reset(new TestCall(*callerAcc));
        replacing->makeCall("sip:callee@127.0.0.1:" + std::to_string(port),
                            prm);
        bool ended = wait_state(replacing.get(),
                                PJSIP_INV_STATE_DISCONNECTED);
        if (i == OWNER_GONE) {
            /* Give the call back to its object for the cleanup below */
            pjsua_var.ua_cfg.cb.on_call_replace_request2 = g_replace_cb;
            pj_mutex_lock(pjsua_var.call_owner_mutex);
            pjsua_var.calls[in->getId()].user_data = in.get();
            pjsua_var.calls[in->getId()].cb_detached = PJ_FALSE;
            pj_mutex_unlock(pjsua_var.call_owner_mutex);
        }
        TEST_ASSERT(ended);
        TEST_ASSERT(replacing->lastStatus == (i == REJECT_DELETE ?
                                              PJSIP_SC_BUSY_HERE :
                                              PJSIP_SC_DECLINE));
        TEST_ASSERT(requested == (i != DETACHED));
        TEST_ASSERT(!child || child->getId() == PJSUA_INVALID_ID);
        TEST_ASSERT(!g_incoming);

        out.reset();
        in.reset();
        TEST_ASSERT(wait_no_calls());
    }

    std::cout << "  replaceWithoutOwner: PASSED\n";
}


/*****************************************************************************
 * Test 5n: deleteParentAfterLibDestroy
 *
 * A Call that has a call, and the new Call given in its transfer, are deleted
 * after the library is destroyed. The former returns before the hangup, but
 * must still remove its link to the latter, which is deleted after it.
 *****************************************************************************/
void ObjectLifetimeTests::deleteParentAfterLibDestroy()
{
    TestCallPtr out, in, child;
    pj_str_t dst = pj_str((char*)"sip:callee@127.0.0.1");
    pjsip_status_code code = PJSIP_SC_ACCEPTED;
    pjsua_call_setting opt;

    std::cout << "\n=== CALL TEST: deleteParentAfterLibDestroy ==="
              << std::endl;

    make_ringing_call(*callerAcc, port, out, in);
    out->transferHook = [&](OnCallTransferRequestParam &tprm) {
        child.reset(new TestCall(*callerAcc));
        tprm.newCall = child.get();
    };
    pjsua_call_setting_default(&opt);
    (*pjsua_var.ua_cfg.cb.on_call_transfer_request2)(out->getId(), &dst,
                                                     &code, &opt);
    TEST_ASSERT(child);

    ep.libDestroy();
    TEST_ASSERT(!pjsua_var.call_owner_mutex);
    TEST_ASSERT(out->getId() != PJSUA_INVALID_ID);
    out.reset();
    child.reset();
    in.reset();

    std::cout << "  deleteParentAfterLibDestroy: PASSED\n";
}
