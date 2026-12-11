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
 * pjsip_auth_create_aka_response() must verify the challenge MAC with
 * the AMF carried inside AUTN, not with the AMF configured in the
 * credential: the network computes the MAC with the AUTN AMF
 * (3GPP TS 33.102 sec. 6.3, RFC 3310), and the AMF is a per-vector
 * value that the application cannot know in advance.
 */

#include "test.h"
#include <pjsip.h>
#include <pjsip/sip_auth_aka.h>
#include <pjlib.h>

#define THIS_FILE   "auth_aka_test.c"

#if PJSIP_HAS_DIGEST_AKA_AUTH

#define REALM       "ims.test"
#define USER        "user@ims.test"
#define URI         "sip:ims.test"

/*
 * Fixed AKA test vector, generated once with the in-tree milenage
 * (third_party/milenage) for:
 *   K    = 00112233445566778899aabbccddeeff
 *   OP   = 101112131415161718191a1b1c1d1e1f
 *   RAND = 0123456789abcdeffedcba9876543210
 *   SQN  = 000000000001
 *   AMF  = 8000 (the value placed inside AUTN)
 * which gives RES = 8114b098f1544945 and
 * AUTN = e5c96412218f80002fc3dbbd91be57e9. The challenge nonce is
 * base64(RAND || AUTN), exactly as a network would send it (RFC 3310),
 * and EXPECTED_RESPONSE is the AKAv1-MD5 digest response computed over
 * that RES for the realm, user name, method and URI used below.
 */
static const pj_uint8_t test_k[PJSIP_AKA_KLEN] =
    { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
      0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff };
static const pj_uint8_t test_op[PJSIP_AKA_OPLEN] =
    { 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
      0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f };
static const pj_uint8_t test_amf[PJSIP_AKA_AMFLEN] = { 0x80, 0x00 };

#define TEST_NONCE          "ASNFZ4mrze/+3LqYdlQyEOXJZBIhj4AAL8PbvZG+V+k="
/* Same nonce with the AMF in AUTN altered to 0x0000, MAC unchanged. */
#define TEST_NONCE_BAD_AMF  "ASNFZ4mrze/+3LqYdlQyEOXJZBIhjwAAL8PbvZG+V+k="
#define EXPECTED_RESPONSE   "ebe9213264f4d86ac2c43b00fccabcd7"

static struct test_case
{
    const char     *title;
    const char     *nonce;
    pj_bool_t       set_cred_amf;   /* set cred AMF to the AUTN AMF */
    pj_status_t     status;
} test_cases[] =
{
    /* The credential AMF is not set (the default, effectively 0x0000)
     * while AUTN carries AMF 0x8000: verification must use the AUTN
     * AMF and succeed. Before the fix this returned
     * PJSIP_EAUTHINNONCE.
     */
    { "AMF only in AUTN, credential AMF not set",
      TEST_NONCE, PJ_FALSE, PJ_SUCCESS },

    /* The previously working setup: the credential AMF happens to
     * match the AUTN AMF.
     */
    { "credential AMF matches AUTN AMF",
      TEST_NONCE, PJ_TRUE, PJ_SUCCESS },

    /* Negative case: the AMF in AUTN is altered (0x8000 -> 0x0000)
     * while the MAC is left unchanged. Verification must fail,
     * showing the AMF is still integrity-protected; this also fails
     * if the MAC check is removed altogether.
     */
    { "AMF in AUTN altered, MAC unchanged",
      TEST_NONCE_BAD_AMF, PJ_FALSE, PJSIP_EAUTHINNONCE },
};

static int run_case(pj_pool_t *pool, const struct test_case *tc)
{
    pjsip_digest_challenge chal;
    pjsip_cred_info cred;
    pjsip_digest_credential auth;
    pj_str_t method = pj_str("REGISTER");
    pj_status_t status;

    /* Build the challenge, as parsed from a 401/407 response. */
    pj_bzero(&chal, sizeof(chal));
    chal.realm = pj_str(REALM);
    chal.algorithm = pj_str("AKAv1-MD5");
    chal.nonce = pj_str((char*)tc->nonce);

    /* Build the credential, as an application would configure it. */
    pj_bzero(&cred, sizeof(cred));
    cred.scheme = pj_str("Digest");
    cred.realm = pj_str(REALM);
    cred.username = pj_str(USER);
    cred.data_type = PJSIP_CRED_DATA_EXT_AKA;
    cred.ext.aka.k.ptr = (char*)test_k;
    cred.ext.aka.k.slen = PJSIP_AKA_KLEN;
    cred.ext.aka.op.ptr = (char*)test_op;
    cred.ext.aka.op.slen = PJSIP_AKA_OPLEN;
    if (tc->set_cred_amf) {
        cred.ext.aka.amf.ptr = (char*)test_amf;
        cred.ext.aka.amf.slen = PJSIP_AKA_AMFLEN;
    }

    /* Build the credential response holder, as the auth client does
     * (respond_digest() pre-allocates the response buffer).
     */
    pj_bzero(&auth, sizeof(auth));
    auth.username = cred.username;
    auth.realm = chal.realm;
    auth.uri = pj_str(URI);
    auth.nonce = chal.nonce;
    auth.algorithm = chal.algorithm;
    auth.response.ptr = (char*)pj_pool_alloc(pool, 32);
    auth.response.slen = 32;

    status = pjsip_auth_create_aka_response(pool, &chal, &cred,
                                            &method, &auth);
    PJ_TEST_EQ(status, tc->status, tc->title, return -10);

    if (status == PJ_SUCCESS) {
        PJ_TEST_EQ(pj_strcmp2(&auth.response, EXPECTED_RESPONSE), 0,
                   tc->title, return -20);
    }

    return 0;
}

int auth_aka_test(void)
{
    unsigned i;
    int rc = 0;

    for (i = 0; i < PJ_ARRAY_SIZE(test_cases); ++i) {
        pj_pool_t *pool;

        PJ_LOG(3, (THIS_FILE, "  %s", test_cases[i].title));
        pool = pjsip_endpt_create_pool(endpt, "authaka", 4000, 4000);
        rc = run_case(pool, &test_cases[i]);
        pjsip_endpt_release_pool(endpt, pool);
        if (rc != 0)
            break;
    }

    return rc;
}

#else   /* PJSIP_HAS_DIGEST_AKA_AUTH */

int auth_aka_test(void)
{
    return 0;
}

#endif  /* PJSIP_HAS_DIGEST_AKA_AUTH */
