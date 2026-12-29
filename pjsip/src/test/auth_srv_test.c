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
 * pjsip_auth_srv_verify() with client values that don't exactly match the
 * looked-up credential: these must fail authentication, not assert.
 */

#include "test.h"
#include <pjsip.h>
#include <pjlib.h>

#define THIS_FILE   "auth_srv_test.c"

#define REALM       "example.com"
#define USER        "alice"
#define PASSWD      "secret"
#define NONCE       "abc"
#define URI         "sip:example.com"

/* Credential returned by the lookup callback */
enum cred_kind
{
    CRED_PASSWD,
    CRED_MD5_HA1,
    CRED_SHA256_HA1,
};

static enum cred_kind cred_kind;

/* Matches the user name case-insensitively, returns the stored spelling */
static pj_status_t lookup(pj_pool_t *pool, const pj_str_t *realm,
                          const pj_str_t *acc_name,
                          pjsip_cred_info *cred_info)
{
    PJ_UNUSED_ARG(pool);

    if (pj_stricmp2(acc_name, USER) != 0)
        return PJSIP_EAUTHACCNOTFOUND;

    pj_bzero(cred_info, sizeof(*cred_info));
    cred_info->realm = *realm;
    cred_info->username = pj_str(USER);

    switch (cred_kind) {
    case CRED_PASSWD:
        cred_info->data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
        cred_info->data = pj_str(PASSWD);
        break;
    case CRED_MD5_HA1:
        cred_info->data_type = PJSIP_CRED_DATA_DIGEST;
        cred_info->data = pj_str("0123456789abcdef0123456789abcdef");
        cred_info->algorithm_type = PJSIP_AUTH_ALGORITHM_MD5;
        break;
    case CRED_SHA256_HA1:
        cred_info->data_type = PJSIP_CRED_DATA_DIGEST;
        cred_info->data = pj_str("0123456789abcdef0123456789abcdef"
                                 "0123456789abcdef0123456789abcdef");
        cred_info->algorithm_type = PJSIP_AUTH_ALGORITHM_SHA256;
        break;
    }

    return PJ_SUCCESS;
}

static pj_status_t lookup2(pj_pool_t *pool,
                           const pjsip_auth_lookup_cred_param *param,
                           pjsip_cred_info *cred_info)
{
    return lookup(pool, &param->realm, &param->acc_name, cred_info);
}

/* Applied to the valid response, so that the digest comparison itself is
 * exercised and not just the length check.
 */
enum resp_tweak
{
    RESP_AS_IS,
    RESP_LAST_CHAR,     /* one character changed, same length */
    RESP_UPPER_CASE,    /* same digest, upper case hex */
};

static struct test_case
{
    const char         *title;
    enum cred_kind      cred;
    pj_bool_t           is_proxy;
    const char         *user;
    const char         *realm;
    const char         *algorithm;      /* NULL: no algorithm parameter */
    const char         *response;       /* NULL: the valid response */
    enum resp_tweak     tweak;
    pj_bool_t           need_sha256;
    pj_status_t         status;
    int                 code;
} test_cases[] =
{
    { "valid response", CRED_PASSWD, PJ_FALSE, USER, REALM, NULL, NULL,
      RESP_AS_IS, PJ_FALSE, PJ_SUCCESS, 200 },
    { "valid SHA-256 response", CRED_PASSWD, PJ_FALSE, USER, REALM,
      "SHA-256", NULL, RESP_AS_IS, PJ_TRUE, PJ_SUCCESS, 200 },
    { "known SHA-256 response", CRED_PASSWD, PJ_FALSE, USER, REALM, "SHA-256",
      "82b3e138443a7681f294631313aaea674"
      "aaeb4c45060213cc017a9a85578be0e",
      RESP_AS_IS, PJ_TRUE, PJ_SUCCESS, 200 },
    { "valid response, upper case", CRED_PASSWD, PJ_FALSE, USER, REALM, NULL,
      NULL, RESP_UPPER_CASE, PJ_FALSE, PJ_SUCCESS, 200 },
    { "one character off", CRED_PASSWD, PJ_FALSE, USER, REALM, NULL, NULL,
      RESP_LAST_CHAR, PJ_FALSE, PJSIP_EAUTHINVALIDDIGEST, 403 },
    { "one character off, SHA-256", CRED_PASSWD, PJ_FALSE, USER, REALM,
      "SHA-256", NULL, RESP_LAST_CHAR, PJ_TRUE, PJSIP_EAUTHINVALIDDIGEST,
      403 },
    { "wrong response", CRED_PASSWD, PJ_FALSE, USER, REALM, NULL, "0",
      RESP_AS_IS, PJ_FALSE, PJSIP_EAUTHINVALIDDIGEST, 403 },
    { "unknown user", CRED_PASSWD, PJ_FALSE, "bob", REALM, NULL, "0",
      RESP_AS_IS, PJ_FALSE, PJSIP_EAUTHACCNOTFOUND, 403 },
    { "realm case", CRED_PASSWD, PJ_FALSE, USER, "EXAMPLE.COM", NULL, "0",
      RESP_AS_IS, PJ_FALSE, PJ_EINVALIDOP, 403 },
    { "username case", CRED_PASSWD, PJ_FALSE, "ALICE", REALM, NULL, "0",
      RESP_AS_IS, PJ_FALSE, PJ_EINVALIDOP, 403 },
    { "MD5 HA1, SHA-256 request", CRED_MD5_HA1, PJ_FALSE, USER, REALM,
      "SHA-256", "0", RESP_AS_IS, PJ_TRUE, PJSIP_EINVALIDALGORITHM, 403 },
    { "SHA-256 HA1, MD5 request", CRED_SHA256_HA1, PJ_FALSE, USER, REALM,
      "MD5", "0", RESP_AS_IS, PJ_TRUE, PJSIP_EINVALIDALGORITHM, 403 },
    { "unknown algorithm", CRED_PASSWD, PJ_FALSE, USER, REALM, "FOO", "0",
      RESP_AS_IS, PJ_FALSE, PJSIP_EINVALIDALGORITHM, 401 },
    { "AKAv1-MD5", CRED_PASSWD, PJ_FALSE, USER, REALM, "AKAv1-MD5", "0",
      RESP_AS_IS, PJ_FALSE, PJSIP_EINVALIDALGORITHM, 401 },
    { "AKAv2-MD5, proxy", CRED_PASSWD, PJ_TRUE, USER, REALM, "AKAv2-MD5",
      "0", RESP_AS_IS, PJ_FALSE, PJSIP_EINVALIDALGORITHM, 407 },
    { "unknown algorithm, proxy", CRED_PASSWD, PJ_TRUE, USER, REALM, "FOO",
      "0", RESP_AS_IS, PJ_FALSE, PJSIP_EINVALIDALGORITHM, 407 },
};

static int run_case(pj_pool_t *pool, const struct test_case *tc)
{
    const pjsip_auth_algorithm *alg;
    pjsip_auth_algorithm_type alg_type = PJSIP_AUTH_ALGORITHM_MD5;
    char digest_buf[PJSIP_AUTH_MAX_DIGEST_BUFFER_LENGTH * 2 + 1];
    char *msg_buf;
    pj_str_t response, empty = {NULL, 0};
    pj_str_t s_realm = pj_str(REALM), s_user = pj_str(USER);
    pj_str_t s_nonce = pj_str(NONCE);
    pj_str_t s_uri = pj_str(URI), s_method = pj_str("REGISTER");
    pjsip_parser_err_report err_list;
    pjsip_auth_srv auth_srv;
    pjsip_rx_data rdata;
    pjsip_msg *msg;
    pj_status_t status;
    int len, code = 0;
    const int msg_size = 1024;

    cred_kind = tc->cred;

    if (tc->algorithm) {
        pj_str_t s_alg = pj_str((char*)tc->algorithm);

        alg = pjsip_auth_get_algorithm_by_iana_name(&s_alg);
        if (alg)
            alg_type = alg->algorithm_type;
    }

    if (tc->response) {
        response = pj_str((char*)tc->response);
    } else {
        pjsip_cred_info cred;

        alg = pjsip_auth_get_algorithm_by_type(alg_type);
        PJ_TEST_NOT_NULL(alg, tc->title, return -10);
        PJ_TEST_SUCCESS(lookup(pool, &s_realm, &s_user, &cred),
                        tc->title, return -20);
        response.ptr = digest_buf;
        response.slen = alg->digest_str_length;
        PJ_TEST_SUCCESS(pjsip_auth_create_digest2(&response, &s_nonce,
                                                  &empty, &empty, &empty,
                                                  &s_uri, &s_realm, &cred,
                                                  &s_method, alg_type),
                        tc->title, return -30);

        if (tc->tweak == RESP_LAST_CHAR) {
            char *last = &response.ptr[response.slen - 1];

            *last = (*last == '0')? '1' : '0';
        } else if (tc->tweak == RESP_UPPER_CASE) {
            pj_ssize_t i;

            for (i=0; i<response.slen; ++i) {
                response.ptr[i] =
                    (char)pj_toupper((unsigned char)response.ptr[i]);
            }
        }
    }

    msg_buf = (char*)pj_pool_alloc(pool, msg_size);
    len = pj_ansi_snprintf(msg_buf, msg_size,
            "REGISTER " URI " SIP/2.0\r\n"
            "Via: SIP/2.0/UDP 127.0.0.1:5070;branch=z9hG4bKauthsrv\r\n"
            "From: <sip:" USER "@" REALM ">;tag=1\r\n"
            "To: <sip:" USER "@" REALM ">\r\n"
            "Call-ID: auth-srv-test\r\n"
            "CSeq: 1 REGISTER\r\n"
            "%s: Digest username=\"%s\", realm=\"%s\", nonce=\"" NONCE
            "\", uri=\"" URI "\", response=\"%.*s\"%s%s\r\n"
            "Content-Length: 0\r\n\r\n",
            tc->is_proxy ? "Proxy-Authorization" : "Authorization",
            tc->user, tc->realm, (int)response.slen, response.ptr,
            tc->algorithm ? ", algorithm=" : "",
            tc->algorithm ? tc->algorithm : "");
    PJ_TEST_TRUE(len > 0 && len < msg_size, tc->title, return -40);

    pj_list_init(&err_list);
    msg = pjsip_parse_msg(pool, msg_buf, len, &err_list);
    PJ_TEST_NOT_NULL(msg, tc->title, return -50);

    pj_bzero(&rdata, sizeof(rdata));
    rdata.msg_info.msg = msg;
    rdata.tp_info.pool = pool;

    /* Proxy cases go through pjsip_auth_srv_init2() */
    if (tc->is_proxy) {
        pjsip_auth_srv_init_param param;

        pj_bzero(&param, sizeof(param));
        param.realm = &s_realm;
        param.lookup2 = &lookup2;
        param.options = PJSIP_AUTH_SRV_IS_PROXY;
        PJ_TEST_SUCCESS(pjsip_auth_srv_init2(pool, &auth_srv, &param),
                        tc->title, return -60);
    } else {
        PJ_TEST_SUCCESS(pjsip_auth_srv_init(pool, &auth_srv, &s_realm,
                                            &lookup, 0),
                        tc->title, return -60);
    }

    status = pjsip_auth_srv_verify(&auth_srv, &rdata, &code);
    PJ_TEST_EQ(status, tc->status, tc->title, return -70);
    PJ_TEST_EQ(code, tc->code, tc->title, return -80);

    return 0;
}

/* The qop sent by pjsip_auth_srv_challenge()/challenge2(): "auth" when
 * the qop argument is NULL, none when it is empty.
 */
static int challenge_qop_test(void)
{
    static const struct
    {
        const char  *title;
        pj_bool_t    legacy;
        const char  *qop;       /* NULL to pass NULL */
        const char  *expected;  /* NULL when no qop must be sent */
    } cases[] =
    {
        { "challenge2, NULL qop", PJ_FALSE, NULL, "qop=\"auth\"" },
        { "challenge, NULL qop", PJ_TRUE, NULL, "qop=\"auth\"" },
        { "challenge2, empty qop", PJ_FALSE, "", NULL },
        { "challenge2, auth-int qop", PJ_FALSE, "auth-int",
          "qop=\"auth-int\"" },
    };
    pj_str_t s_realm = pj_str(REALM);
    pjsip_auth_srv auth_srv;
    pj_pool_t *pool;
    unsigned i;
    int rc = 0;

    pool = pjsip_endpt_create_pool(endpt, "authsrvqop", 1000, 1000);
    PJ_TEST_NOT_NULL(pool, NULL, return -200);
    PJ_TEST_SUCCESS(pjsip_auth_srv_init(pool, &auth_srv, &s_realm,
                                        &lookup, 0),
                    NULL, { rc = -210; goto on_return; });

    for (i = 0; i < PJ_ARRAY_SIZE(cases); ++i) {
        pjsip_tx_data *tdata;
        pjsip_hdr *hdr;
        pj_str_t s_qop;
        const pj_str_t *qop = NULL;
        char buf[256];
        int len;

        PJ_LOG(3, (THIS_FILE, "  %s", cases[i].title));

        if (cases[i].qop) {
            s_qop = pj_str((char*)cases[i].qop);
            qop = &s_qop;
        }

        PJ_TEST_SUCCESS(pjsip_endpt_create_tdata(endpt, &tdata),
                        cases[i].title, { rc = -220; goto on_return; });
        pjsip_tx_data_add_ref(tdata);
        tdata->msg = pjsip_msg_create(tdata->pool, PJSIP_RESPONSE_MSG);
        tdata->msg->line.status.code = PJSIP_SC_UNAUTHORIZED;

        if (cases[i].legacy) {
            PJ_TEST_SUCCESS(pjsip_auth_srv_challenge(&auth_srv, qop, NULL,
                                                     NULL, PJ_FALSE, tdata),
                            cases[i].title, { rc = -230; goto on_error; });
        } else {
            PJ_TEST_SUCCESS(pjsip_auth_srv_challenge2(&auth_srv, qop, NULL,
                                                      NULL, PJ_FALSE, tdata,
                                                PJSIP_AUTH_ALGORITHM_MD5),
                            cases[i].title, { rc = -230; goto on_error; });
        }

        hdr = (pjsip_hdr*)pjsip_msg_find_hdr(tdata->msg,
                                             PJSIP_H_WWW_AUTHENTICATE, NULL);
        PJ_TEST_NOT_NULL(hdr, cases[i].title, { rc = -240; goto on_error; });
        len = pjsip_hdr_print_on(hdr, buf, sizeof(buf) - 1);
        PJ_TEST_GT(len, 0, cases[i].title, { rc = -250; goto on_error; });
        buf[len] = '\0';

        if (cases[i].expected) {
            PJ_TEST_NOT_NULL(pj_ansi_strstr(buf, cases[i].expected),
                             buf, { rc = -260; goto on_error; });
        } else {
            PJ_TEST_TRUE(pj_ansi_strstr(buf, "qop=") == NULL, buf,
                         { rc = -270; goto on_error; });
        }

        pjsip_tx_data_dec_ref(tdata);
        continue;

on_error:
        pjsip_tx_data_dec_ref(tdata);
        break;
    }

on_return:
    pjsip_endpt_release_pool(endpt, pool);
    return rc;
}

static int sha256_qop_auth_test(void)
{
    char buffer[PJSIP_SHA256STRLEN];
    pj_str_t response = {buffer, sizeof(buffer)};
    pj_str_t nonce = pj_str(NONCE), realm = pj_str(REALM);
    pj_str_t nc = pj_str("00000001"), cnonce = pj_str("clientnonce");
    pj_str_t qop = pj_str("auth"), uri = pj_str(URI);
    pj_str_t method = pj_str("REGISTER");
    pjsip_cred_info cred;

    pj_bzero(&cred, sizeof(cred));
    cred.username = pj_str(USER);
    cred.data_type = PJSIP_CRED_DATA_PLAIN_PASSWD;
    cred.data = pj_str(PASSWD);

    PJ_TEST_SUCCESS(pjsip_auth_create_digest2(&response, &nonce, &nc,
                    &cnonce, &qop, &uri, &realm, &cred, &method,
                    PJSIP_AUTH_ALGORITHM_SHA256),
                    "SHA-256 Digest with qop=auth", return -290);
    PJ_TEST_EQ(pj_strcmp2(&response,
               "faea438034e1563269c388d17b7ca10ac"
               "10b4b3d4fa61b62c9e4a18fb71ed694"), 0,
               "Known SHA-256 Digest with qop=auth", return -300);

    return 0;
}

int auth_srv_test(void)
{
    pj_bool_t has_sha256;
    unsigned i;
    int rc = 0;

    has_sha256 = pjsip_auth_is_algorithm_supported(
                                        PJSIP_AUTH_ALGORITHM_SHA256);
#if defined(_MSC_VER) && _MSC_VER >= 1900 && \
    defined(PJ_HAS_SSL_SOCK) && PJ_HAS_SSL_SOCK != 0 && \
    PJ_SSL_SOCK_IMP == PJ_SSL_SOCK_IMP_SCHANNEL
    PJ_TEST_TRUE(has_sha256, "Schannel builds support SHA-256 Digest",
                 return -280);
#endif
#if defined(PJSIP_TEST_REQUIRE_SHA256_DIGEST) && \
    PJSIP_TEST_REQUIRE_SHA256_DIGEST
    PJ_TEST_TRUE(has_sha256, "SHA-256 Digest is required by this test build",
                 return -285);
#endif

    for (i = 0; i < PJ_ARRAY_SIZE(test_cases); ++i) {
        const struct test_case *tc = &test_cases[i];
        pj_pool_t *pool;

        if (tc->need_sha256 && !has_sha256) {
            PJ_LOG(3, (THIS_FILE, "  %s: skipped, no SHA-256", tc->title));
            continue;
        }

        PJ_LOG(3, (THIS_FILE, "  %s", tc->title));
        pool = pjsip_endpt_create_pool(endpt, "authsrv", 4000, 4000);
        rc = run_case(pool, tc);
        pjsip_endpt_release_pool(endpt, pool);
        if (rc != 0)
            break;
    }

    if (rc == 0)
        rc = challenge_qop_test();

    if (rc == 0 && has_sha256)
        rc = sha256_qop_auth_test();

    return rc;
}
