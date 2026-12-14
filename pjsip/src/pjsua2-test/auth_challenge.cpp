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
 * pjsua2-level tests for the AuthChallenge class.
 *
 * Scenarios covered:
 *   1. Immediate (sync) response: onAuthChallenge calls respond() directly.
 *   2. Deferred response: onAuthChallenge calls defer(), event loop responds
 *      with existing account credentials.
 *   3. Deferred respond with credentials: no creds on account, event loop
 *      calls respond(creds).
 *   4. Deferred abandon: event loop calls abandon().
 *   5. Account deletion with outstanding deferred challenge.
 *   6. DigestChallenge/DigestCredential::toPj() into a pool.
 *   7. AKA credential: parameters added in onCredAuth are sent.
 *   8. Deferred respond after the account unregistered: nothing is sent.
 *   9. Deferred respond/respond(creds) after the account was deleted: the
 *      challenge is released.
 *  10. MD5 and AKA challenges for one realm, password credential only: the
 *      MD5 response is sent.
 */

#include <iostream>
#include <string>
#include <memory>

#include "auth_challenge.hpp"

#define THIS_FILE "auth_challenge.cpp"

/* Always-active assertion (not compiled out by NDEBUG). */
#define TEST_ASSERT(expr) \
    do { \
        if (!(expr)) { \
            PJ_LOG(1,(THIS_FILE, "TEST ASSERT FAILED: %s (%s:%d)", \
                      #expr, THIS_FILE, __LINE__)); \
            pj_log_push_indent(); \
            throw Error(PJ_EINVAL, "test assertion", \
                        #expr, THIS_FILE, __LINE__); \
        } \
    } while (0)
#define TEST_USER "pjsua2-auth-test"

using namespace pj;

/*****************************************************************************
 * Mock registrar (C-level module on pjsua's endpoint)
 *
 *   - First REGISTER without Authorization -> 401 + WWW-Authenticate,
 *     and a second WWW-Authenticate if g_mock_chal2 is set
 *   - REGISTER with Authorization present  -> 200 OK
 *   - Any REGISTER while disabled          -> 200 OK, no challenge
 *****************************************************************************/

static unsigned g_mock_req_count;
static unsigned g_mock_auth_count;
static const char *g_mock_chal;
static const char *g_mock_chal2;
static const char *g_mock_user;
static std::string g_mock_auth_param;

static pj_bool_t g_mock_enabled;

static pj_bool_t mock_registrar_on_rx_request(pjsip_rx_data *rdata)
{
    pjsip_msg *msg = rdata->msg_info.msg;
    pjsip_hdr  hdr_list;
    pjsip_authorization_hdr *hauth;
    int        code;

    if (msg->line.req.method.id != PJSIP_REGISTER_METHOD)
        return PJ_FALSE;

    /* Accept without a challenge, so that the unregistration of a deleted
     * account completes instead of being retransmitted into later tests.
     */
    if (!g_mock_enabled) {
        pjsip_endpt_respond_stateless(pjsua_get_pjsip_endpt(), rdata,
                                       200, NULL, NULL, NULL);
        return PJ_TRUE;
    }

    /* Filter by From user */
    {
        pjsip_sip_uri *uri;
        uri = (pjsip_sip_uri*)pjsip_uri_get_uri(
                  rdata->msg_info.from->uri);
        if (pj_strcmp2(&uri->user, g_mock_user) != 0)
            return PJ_FALSE;
    }

    g_mock_req_count++;
    pj_list_init(&hdr_list);

    hauth = (pjsip_authorization_hdr*)
            pjsip_msg_find_hdr(msg, PJSIP_H_AUTHORIZATION, NULL);
    if (hauth == NULL) {
        const pj_str_t hname  = pj_str((char*)"WWW-Authenticate");
        const pj_str_t hvalue = pj_str((char*)g_mock_chal);
        pjsip_generic_string_hdr *hwww =
            pjsip_generic_string_hdr_create(rdata->tp_info.pool,
                                            &hname, &hvalue);
        pj_list_push_back(&hdr_list, hwww);
        if (g_mock_chal2) {
            const pj_str_t hvalue2 = pj_str((char*)g_mock_chal2);

            hwww = pjsip_generic_string_hdr_create(rdata->tp_info.pool,
                                                   &hname, &hvalue2);
            pj_list_push_back(&hdr_list, hwww);
        }
        code = 401;
    } else {
        const pj_str_t pname = pj_str((char*)"x-test");
        pjsip_param *param;

        param = pjsip_param_find(&hauth->credential.digest.other_param,
                                 &pname);
        if (param)
            g_mock_auth_param.assign(param->value.ptr, param->value.slen);
        g_mock_auth_count++;
        code = 200;
    }

    pjsip_endpt_respond_stateless(pjsua_get_pjsip_endpt(), rdata,
                                   code, NULL, &hdr_list, NULL);
    return PJ_TRUE;
}

static pjsip_module g_mock_reg_mod;

static void reset_mock_registrar()
{
    g_mock_req_count  = 0;
    g_mock_auth_count = 0;
    g_mock_chal       = "Digest realm=\"test\", nonce=\"testnonce\"";
    g_mock_chal2      = NULL;
    g_mock_user       = TEST_USER;
    g_mock_auth_param.clear();
    g_mock_enabled    = PJ_TRUE;
}


/*****************************************************************************
 * Test state
 *****************************************************************************/

enum TestAction {
    ACTION_SYNC_RESPOND,
    ACTION_DEFER_RESPOND,
    ACTION_DEFER_RESPOND_CREDS,
    ACTION_DEFER_ABANDON,
    ACTION_DEFER_DELETE_ACC
};

struct AuthTestState {
    TestAction                  action;
    bool                        challengeReceived;
    bool                        regDone;
    int                         regCode;
    bool                        deferEnabled;
    std::unique_ptr<AuthChallenge> deferred;
};

static AuthTestState g_state;


/*****************************************************************************
 * TestAccount — overrides onAuthChallenge and onRegState
 *****************************************************************************/

class TestAccount : public Account
{
public:
    using Account::Account;

    virtual void onRegState(OnRegStateParam &prm) override
    {
        g_state.regDone = true;
        g_state.regCode = prm.code;
    }

    virtual void onAuthChallenge(OnAuthChallengeParam &prm) override
    {
        g_state.challengeReceived = true;

        switch (g_state.action) {
        case ACTION_SYNC_RESPOND:
            /* Respond immediately (sync path) */
            prm.challenge.respond();
            break;

        case ACTION_DEFER_RESPOND:
        case ACTION_DEFER_RESPOND_CREDS:
        case ACTION_DEFER_ABANDON:
        case ACTION_DEFER_DELETE_ACC:
            if (!g_state.deferEnabled) {
                /* Let the library handle it */
                return;
            }
            try {
                g_state.deferred.reset(prm.challenge.defer());
            } catch (Error &err) {
                std::cerr << "defer() failed: " << err.info() << std::endl;
            }
            break;
        }
    }
};


/*****************************************************************************
 * AuthTestEndpoint — answers AKA challenges with an extra parameter
 *****************************************************************************/

pj_status_t AuthTestEndpoint::onCredAuth(OnCredAuthParam &prm)
{
    prm.digestCredential.response = "00000000000000000000000000000000";
    prm.digestCredential.otherParam["x-test"] = "value1";
    return PJ_SUCCESS;
}


/*****************************************************************************
 * Helpers
 *****************************************************************************/

static void poll_events(unsigned max_ms)
{
    unsigned elapsed = 0;
    while (elapsed < max_ms && !g_state.regDone) {
        pjsua_handle_events(50);
        elapsed += 50;
    }
}

/* Pump for the whole period: pjsua_handle_events() may return early */
static void pump_for(unsigned ms)
{
    pj_time_val end, now;

    pj_gettickcount(&end);
    end.msec += ms;
    pj_time_val_normalize(&end);
    do {
        pjsua_handle_events(10);
        pj_gettickcount(&now);
    } while (PJ_TIME_VAL_LT(now, end));
}

static void init_state(TestAction action)
{
    g_state.action = action;
    g_state.challengeReceived = false;
    g_state.regDone = false;
    g_state.regCode = 0;
    g_state.deferEnabled = true;
    g_state.deferred.reset();
    reset_mock_registrar();
}

static AccountConfig make_acc_config(int port, bool with_creds)
{
    AccountConfig cfg;
    cfg.idUri = "sip:" TEST_USER "@pjsip.org";
    cfg.regConfig.registrarUri = "sip:127.0.0.1:" + std::to_string(port);
    cfg.regConfig.registerOnAdd = false;

    if (with_creds) {
        AuthCredInfo cred("digest", "*", TEST_USER, 0, "secret");
        cfg.sipConfig.authCreds.push_back(PJSUA2_MOVE(cred));
    }

    cfg.natConfig.contactRewriteUse = 0;

    return cfg;
}


/*****************************************************************************
 * AuthChallengeTests implementation
 *****************************************************************************/

AuthChallengeTests::AuthChallengeTests()
    : port(0)
{
    ep.libCreate();

    EpConfig epCfg;
    epCfg.logConfig.level = 3;
    epCfg.logConfig.consoleLevel = 3;
    epCfg.uaConfig.userAgent = "pjsua2-auth-test";
    epCfg.uaConfig.threadCnt = 0;  /* Single-threaded: drive events manually */
    ep.libInit(epCfg);

    TransportConfig tcfg;
    tcfg.port = 0; /* ephemeral */
    TransportId tpId = ep.transportCreate(PJSIP_TRANSPORT_UDP, tcfg);

    ep.libStart();

    /* Get ephemeral port via C API */
    {
        pjsua_transport_info ti;
        pjsua_transport_get_info(tpId, &ti);
        port = pj_sockaddr_get_port(&ti.local_addr);
    }

    /* Initialize and register mock registrar module */
    {
        pj_status_t status;
        pj_bzero(&g_mock_reg_mod, sizeof(g_mock_reg_mod));
        pj_str_t name = pj_str((char*)"mod-pjsua2-auth-reg");
        g_mock_reg_mod.name = name;
        g_mock_reg_mod.id = -1;
        g_mock_reg_mod.priority = PJSIP_MOD_PRIORITY_APPLICATION;
        g_mock_reg_mod.on_rx_request = &mock_registrar_on_rx_request;

        status = pjsip_endpt_register_module(pjsua_get_pjsip_endpt(),
                                              &g_mock_reg_mod);
        TEST_ASSERT(status == PJ_SUCCESS);
        (void)status;
    }

    std::cout << "*** AuthChallengeTests started on port " << port << std::endl;
}

AuthChallengeTests::~AuthChallengeTests()
{
    g_state.deferred.reset();

    if (g_mock_reg_mod.id != -1) {
        pjsip_endpt_unregister_module(pjsua_get_pjsip_endpt(),
                                       &g_mock_reg_mod);
    }

    try {
        ep.libDestroy();
    } catch (const Error &e) {
        std::cerr << "Error during libDestroy: " << e.reason << std::endl;
    }
}


/*****************************************************************************
 * Test 1: immediateResponse
 *
 * Account has credentials. 401 -> onAuthChallenge calls respond()
 * synchronously. Expect 200 OK.
 *****************************************************************************/
void AuthChallengeTests::immediateResponse()
{
    std::cout << "\n=== AUTH TEST: immediateResponse ===" << std::endl;
    init_state(ACTION_SYNC_RESPOND);

    AccountConfig cfg = make_acc_config(port, true);
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    poll_events(30000);

    TEST_ASSERT(g_state.challengeReceived == true);
    TEST_ASSERT(g_state.regDone == true);
    TEST_ASSERT(g_state.regCode == 200);
    TEST_ASSERT(g_mock_req_count >= 2);
    TEST_ASSERT(g_mock_auth_count >= 1);

    /* Disable mock registrar before destroying account so the
     * unregister doesn't trigger a 401 on a deleted account.
     */
    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  immediateResponse: PASSED\n";
}


/*****************************************************************************
 * Test 2: deferredResponse
 *
 * Account has credentials. 401 -> onAuthChallenge calls defer().
 * Event loop later calls respond(). Expect 200 OK.
 *****************************************************************************/
void AuthChallengeTests::deferredResponse()
{
    std::cout << "\n=== AUTH TEST: deferredResponse ===\n";
    init_state(ACTION_DEFER_RESPOND);

    AccountConfig cfg = make_acc_config(port, true);
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    /* Wait for the deferred state to be captured */
    {
        unsigned elapsed = 0;
        while (elapsed < 10000 && !g_state.deferred) {
            pjsua_handle_events(50);
            elapsed += 50;
        }
    }
    TEST_ASSERT(g_state.deferred != nullptr);
    TEST_ASSERT(g_state.deferred->isValid() == true);

    /* Now respond */
    pj_status_t status = g_state.deferred->respond();
    TEST_ASSERT(status == PJ_SUCCESS);
    TEST_ASSERT(g_state.deferred->isValid() == false);
    g_state.deferred.reset();

    poll_events(10000);

    TEST_ASSERT(g_state.regDone == true);
    TEST_ASSERT(g_state.regCode == 200);
    TEST_ASSERT(g_mock_auth_count >= 1);

    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  deferredResponse: PASSED\n";
}


/*****************************************************************************
 * Test 3: deferredRespondWithCreds
 *
 * Account has NO credentials. 401 -> onAuthChallenge calls defer().
 * Event loop calls respond(creds) with credentials. Expect 200 OK.
 *****************************************************************************/
void AuthChallengeTests::deferredRespondWithCreds()
{
    std::cout << "\n=== AUTH TEST: deferredRespondWithCreds ===\n";
    init_state(ACTION_DEFER_RESPOND_CREDS);

    AccountConfig cfg = make_acc_config(port, false /* no creds */);
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    /* Wait for deferred state */
    {
        unsigned elapsed = 0;
        while (elapsed < 10000 && !g_state.deferred) {
            pjsua_handle_events(50);
            elapsed += 50;
        }
    }
    TEST_ASSERT(g_state.deferred != nullptr);
    TEST_ASSERT(g_state.deferred->isValid() == true);

    /* Respond with credentials */
    AuthCredInfoVector creds;
    creds.push_back(AuthCredInfo("digest", "*", TEST_USER, 0, "secret"));
    pj_status_t status = g_state.deferred->respond(creds);
    TEST_ASSERT(status == PJ_SUCCESS);
    g_state.deferred.reset();

    poll_events(10000);

    TEST_ASSERT(g_state.regDone == true);
    TEST_ASSERT(g_state.regCode == 200);
    TEST_ASSERT(g_mock_auth_count >= 1);

    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  deferredRespondWithCreds: PASSED\n";
}


/*****************************************************************************
 * Test 4: deferredAbandon
 *
 * Account has credentials. 401 -> onAuthChallenge calls defer().
 * Event loop calls abandon(). No authenticated REGISTER should be sent
 * for this challenge.
 *****************************************************************************/
void AuthChallengeTests::deferredAbandon()
{
    std::cout << "\n=== AUTH TEST: deferredAbandon ===\n";
    init_state(ACTION_DEFER_ABANDON);

    AccountConfig cfg = make_acc_config(port, true);
    /* Disable auto-registration so we control the flow */
    cfg.regConfig.registerOnAdd = false;
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);

    /* Manually trigger registration */
    acc->setRegistration(true);

    /* Wait for deferred state */
    {
        unsigned elapsed = 0;
        while (elapsed < 10000 && !g_state.deferred) {
            pjsua_handle_events(50);
            elapsed += 50;
        }
    }
    TEST_ASSERT(g_state.deferred != nullptr);
    TEST_ASSERT(g_state.deferred->isValid() == true);
    TEST_ASSERT(g_state.challengeReceived == true);

    /* Abandon the challenge from the event loop. */
    pj_status_t status = g_state.deferred->abandon();
    TEST_ASSERT(status == PJ_SUCCESS);
    g_state.deferred.reset();

    poll_events(5000);

    /* The challenge was given up, so no authenticated REGISTER may have
     * been sent, and the registration must have failed.
     */
    TEST_ASSERT(g_mock_auth_count == 0);
    TEST_ASSERT(g_state.regDone == true);

    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;

    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  deferredAbandon: PASSED" << std::endl;
}


/*****************************************************************************
 * Test 5: accountDeleteWithPending
 *
 * Account has credentials. 401 -> onAuthChallenge calls defer().
 * Account is deleted while deferred state is outstanding. The
 * AuthChallenge destructor must handle the invalid account gracefully.
 *****************************************************************************/
void AuthChallengeTests::accountDeleteWithPending()
{
    std::cout << "\n=== AUTH TEST: accountDeleteWithPending ===\n";
    init_state(ACTION_DEFER_DELETE_ACC);

    AccountConfig cfg = make_acc_config(port, true);
    cfg.regConfig.registerOnAdd = false;
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);

    /* Manually trigger registration */
    acc->setRegistration(true);

    /* Wait for deferred state */
    {
        unsigned elapsed = 0;
        while (elapsed < 10000 && !g_state.deferred) {
            pjsua_handle_events(50);
            elapsed += 50;
        }
    }
    TEST_ASSERT(g_state.deferred != nullptr);
    TEST_ASSERT(g_state.deferred->isValid() == true);

    /* Delete the account while deferred state is outstanding.
     * Disable mock registrar to prevent 401 on unregister (which would
     * trigger on_auth_challenge on a deleted account).
     */
    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();

    /* Let transactions settle */
    pjsua_handle_events(500);

    /* The deferred AuthChallenge should still exist but its account
     * is gone. isValid() should return false because the account
     * has been deleted.
     */
    TEST_ASSERT(g_state.deferred->isValid() == false);

    /* Destroy the deferred state — this exercises the destructor's
     * TRY_LOCK + is_valid guard path. Must not crash.
     */
    g_state.deferred.reset();

    pjsua_handle_events(500);

    std::cout << "  accountDeleteWithPending: PASSED\n";
}


/*****************************************************************************
 * Test 8: deferredRespondAfterUnregister
 *
 * Account has credentials. 401 -> onAuthChallenge calls defer(). The
 * account unregisters, and the challenged transaction ends. respond() must
 * return PJ_ECANCELLED and send nothing.
 *****************************************************************************/
void AuthChallengeTests::deferredRespondAfterUnregister()
{
    std::cout << "\n=== AUTH TEST: deferredRespondAfterUnregister ===\n";
    init_state(ACTION_DEFER_RESPOND);

    /* Another user, so earlier tests' retransmissions are not answered */
    g_mock_user = TEST_USER "-unreg";

    /* End the challenged transaction soon after its 401 (Timer K) */
    unsigned t4 = pjsip_cfg()->tsx.t4;
    pjsip_tsx_set_timers(0, 0, 1, 0);

    AccountConfig cfg = make_acc_config(port, true);
    cfg.idUri = "sip:" TEST_USER "-unreg@pjsip.org";
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    {
        unsigned elapsed = 0;
        while (elapsed < 10000 && !g_state.deferred) {
            pjsua_handle_events(50);
            elapsed += 50;
        }
    }

    g_state.deferEnabled = false;
    g_state.regDone = false;
    if (g_state.deferred)
        acc->setRegistration(false);
    poll_events(10000);

    /* Let the challenged transaction end (Timer K) */
    pump_for(500);

    unsigned req_count = g_mock_req_count;
    pj_status_t status = PJ_SUCCESS;
    if (g_state.deferred)
        status = g_state.deferred->respond();
    g_state.deferred.reset();
    pjsua_handle_events(500);
    pjsip_tsx_set_timers(0, 0, t4, 0);

    TEST_ASSERT(g_state.regDone == true);
    TEST_ASSERT(g_state.regCode == 200);
    TEST_ASSERT(status == PJ_ECANCELLED);
    TEST_ASSERT(g_mock_req_count == req_count);

    g_mock_enabled = PJ_FALSE;
    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  deferredRespondAfterUnregister: PASSED\n";
}


/*****************************************************************************
 * Test 9: deferredRespondAfterDelete
 *
 * Account has credentials. 401 -> onAuthChallenge calls defer(). The
 * account is deleted and the challenged transaction ends. respond() and
 * respond(creds) must return PJ_EINVALIDOP and release the transaction.
 *****************************************************************************/
void AuthChallengeTests::deferredRespondAfterDelete(bool with_creds)
{
    std::cout << "\n=== AUTH TEST: deferredRespondAfterDelete"
              << (with_creds ? " (creds)" : "") << " ===\n";
    init_state(ACTION_DEFER_DELETE_ACC);
    /* Own user each run, as in deferredRespondAfterUnregister */
    g_mock_user = with_creds ? TEST_USER "-delc" : TEST_USER "-del";

    unsigned t4 = pjsip_cfg()->tsx.t4;
    pjsip_tsx_set_timers(0, 0, 1, 0);

    AccountConfig cfg = make_acc_config(port, true);
    cfg.idUri = std::string("sip:") + g_mock_user + "@pjsip.org";
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    {
        unsigned elapsed = 0;
        while (elapsed < 10000 && !g_state.deferred) {
            pjsua_handle_events(50);
            elapsed += 50;
        }
    }

    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();
    pump_for(500);

    /* The transaction pool is released once the token lets it go */
    pj_caching_pool *cp = (pj_caching_pool*)pjsua_get_pool_factory();
    unsigned used = (unsigned)cp->used_count;
    pj_status_t status = PJ_SUCCESS;
    if (g_state.deferred && with_creds)
        status = g_state.deferred->respond(AuthCredInfoVector());
    else if (g_state.deferred)
        status = g_state.deferred->respond();
    unsigned used_after = (unsigned)cp->used_count;
    g_state.deferred.reset();
    pjsip_tsx_set_timers(0, 0, t4, 0);

    TEST_ASSERT(status == PJ_EINVALIDOP);
    TEST_ASSERT(used_after < used);

    std::cout << "  deferredRespondAfterDelete: PASSED\n";
}


/*****************************************************************************
 * Test 6: digestToPj
 *
 * toPj() copies every field and parameter into the pool, so the result
 * stays valid after the pjsua2 object is gone.
 *****************************************************************************/
void AuthChallengeTests::digestToPj()
{
    std::cout << "\n=== AUTH TEST: digestToPj ===\n";

    pj_pool_t *pool = pjsua_pool_create("digest-topj", 512, 512);
    pjsip_digest_challenge chal;
    pjsip_digest_credential cred;
    const pj_str_t name_a = pj_str((char*)"x-a");
    const pj_str_t name_b = pj_str((char*)"x-b");
    pjsip_param *param;

    TEST_ASSERT(pool != NULL);
    {
        DigestChallenge dc;
        dc.realm = "test";
        dc.nonce = "testnonce";
        dc.stale = 1;
        dc.otherParam["x-a"] = "1";
        dc.otherParam["x-b"] = "2";
        dc.toPj(pool, chal);

        DigestCredential dcred;
        dcred.realm = "test";
        dcred.username = TEST_USER;
        dcred.otherParam["x-a"] = "3";
        dcred.otherParam["x-b"] = "4";
        dcred.toPj(pool, cred);
    }

    TEST_ASSERT(pj_strcmp2(&chal.realm, "test") == 0);
    TEST_ASSERT(pj_strcmp2(&chal.nonce, "testnonce") == 0);
    TEST_ASSERT(chal.stale == 1);
    TEST_ASSERT(pj_list_size(&chal.other_param) == 2);
    param = pjsip_param_find(&chal.other_param, &name_a);
    TEST_ASSERT(param && pj_strcmp2(&param->value, "1") == 0);
    param = pjsip_param_find(&chal.other_param, &name_b);
    TEST_ASSERT(param && pj_strcmp2(&param->value, "2") == 0);

    TEST_ASSERT(chal.domain.ptr == NULL && chal.domain.slen == 0);

    TEST_ASSERT(pj_strcmp2(&cred.realm, "test") == 0);
    TEST_ASSERT(pj_strcmp2(&cred.username, TEST_USER) == 0);
    TEST_ASSERT(cred.cnonce.ptr == NULL && cred.cnonce.slen == 0);
    TEST_ASSERT(pj_list_size(&cred.other_param) == 2);
    param = pjsip_param_find(&cred.other_param, &name_a);
    TEST_ASSERT(param && pj_strcmp2(&param->value, "3") == 0);
    param = pjsip_param_find(&cred.other_param, &name_b);
    TEST_ASSERT(param && pj_strcmp2(&param->value, "4") == 0);

    pj_pool_release(pool);

    std::cout << "  digestToPj: PASSED\n";
}


/*****************************************************************************
 * Test 7: credAuthOtherParam
 *
 * Account has an AKA credential. 401 with AKAv1-MD5 -> onCredAuth adds
 * a parameter to the credential. Expect it in the Authorization header.
 *****************************************************************************/
void AuthChallengeTests::credAuthOtherParam()
{
    std::cout << "\n=== AUTH TEST: credAuthOtherParam ===\n";
#if PJSIP_HAS_DIGEST_AKA_AUTH
    init_state(ACTION_SYNC_RESPOND);
    g_mock_chal = "Digest realm=\"test\", nonce=\"testnonce\", "
                  "algorithm=AKAv1-MD5";

    AccountConfig cfg = make_acc_config(port, false);
    AuthCredInfo cred("digest", "*", TEST_USER, PJSIP_CRED_DATA_EXT_AKA,
                      "secret");
    cred.akaK = "secret";
    cfg.sipConfig.authCreds.push_back(PJSUA2_MOVE(cred));

    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    poll_events(30000);

    TEST_ASSERT(g_state.regDone == true);
    TEST_ASSERT(g_state.regCode == 200);
    TEST_ASSERT(g_mock_auth_count >= 1);
    TEST_ASSERT(g_mock_auth_param == "value1");

    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  credAuthOtherParam: PASSED\n";
#else
    std::cout << "  credAuthOtherParam: SKIPPED (needs AKA)\n";
#endif
}


/*****************************************************************************
 * Test 10: md5AndAkaChallenges
 *
 * Account has a password credential only. 401 with an MD5 challenge and
 * an AKAv1-MD5 challenge for the same realm, with different nonces. The
 * AKA challenge can't be answered, and must not remove the MD5 response.
 *****************************************************************************/
void AuthChallengeTests::md5AndAkaChallenges()
{
    std::cout << "\n=== AUTH TEST: md5AndAkaChallenges ===\n";
    init_state(ACTION_SYNC_RESPOND);
    g_mock_chal2 = "Digest realm=\"test\", nonce=\"akanonce\", "
                   "algorithm=AKAv1-MD5";

    AccountConfig cfg = make_acc_config(port, true);
    std::unique_ptr<TestAccount> acc(new TestAccount);
    acc->create(cfg);
    acc->setRegistration(true);

    poll_events(30000);

    TEST_ASSERT(g_state.regDone == true);
    TEST_ASSERT(g_state.regCode == 200);
    TEST_ASSERT(g_mock_req_count == 2);
    TEST_ASSERT(g_mock_auth_count == 1);

    g_mock_enabled = PJ_FALSE;
    g_state.deferEnabled = false;
    acc.reset();
    pjsua_handle_events(500);

    std::cout << "  md5AndAkaChallenges: PASSED\n";
}
