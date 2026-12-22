/* 
 * Copyright (C) 2008-2026 Teluu Inc. (http://www.teluu.com)
 * Copyright (C) 2003-2008 Benny Prijono <benny@prijono.org>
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
#include "test.h"


#if INCLUDE_XML_TEST

#include <pjlib-util/xml.h>
#include <pjlib.h>
#include <stdlib.h>

#define THIS_FILE   "xml_test"

static const char *xml_doc[] =
{
"   <?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
"   <p:pidf-full xmlns=\"urn:ietf:params:xml:ns:pidf\"\n"
"          xmlns:p=\"urn:ietf:params:xml:ns:pidf-diff\"\n"
"          xmlns:r=\"urn:ietf:params:xml:ns:pidf:rpid\"\n"
"          xmlns:c=\"urn:ietf:params:xml:ns:pidf:caps\"\n"
"          entity=\"pres:someone@example.com\"\n"
"          version=\"567\">\n"
"\n"
"    <tuple id=\"sg89ae\">\n"
"     <status>\n"
"      <basic>open</basic>\n"
"      <r:relationship>assistant</r:relationship>\n"
"     </status>\n"
"     <c:servcaps>\n"
"      <c:audio>true</c:audio>\n"
"      <c:video>false</c:video>\n"
"      <c:message>true</c:message>\n"
"     </c:servcaps>\n"
"     <contact priority=\"0.8\">tel:09012345678</contact>\n"
"    </tuple>\n"
"\n"
"    <tuple id=\"cg231jcr\">\n"
"     <status>\n"
"      <basic>open</basic>\n"
"     </status>\n"
"     <contact priority=\"1.0\">im:pep@example.com</contact>\n"
"    </tuple>\n"
"\n"
"    <tuple id=\"r1230d\">\n"
"     <status>\n"
"      <basic>closed</basic>\n"
"      <r:activity>meeting</r:activity>\n"
"     </status>\n"
"     <r:homepage>http://example.com/~pep/</r:homepage>\n"
"     <r:icon>http://example.com/~pep/icon.gif</r:icon>\n"
"     <r:card>http://example.com/~pep/card.vcd</r:card>\n"
"     <contact priority=\"0.9\">sip:pep@example.com</contact>\n"
"    </tuple>\n"
"\n"
"    <note xml:lang=\"en\">Full state presence document</note>\n"
"\n"
"    <r:person>\n"
"     <r:status>\n"
"      <r:activities>\n"
"       <r:on-the-phone/>\n"
"       <r:busy/>\n"
"      </r:activities>\n"
"     </r:status>\n"
"    </r:person>\n"
"\n"
"    <r:device id=\"urn:esn:600b40c7\">\n"
"     <r:status>\n"
"      <c:devcaps>\n"
"       <c:mobility>\n"
"        <c:supported>\n"
"         <c:mobile/>\n"
"        </c:supported>\n"
"       </c:mobility>\n"
"      </c:devcaps>\n"
"     </r:status>\n"
"    </r:device>\n"
"\n"
"   </p:pidf-full>\n"
}
;

static int xml_parse_print_test(const char *doc)
{
    pj_str_t msg;
    pj_pool_t *pool;
    pj_xml_node *root;
    char *output;
    int output_len;

    pool = pj_pool_create(mem, "xml", 4096, 1024, NULL);
    pj_strdup2(pool, &msg, doc);
    root = pj_xml_parse(pool, msg.ptr, msg.slen);
    if (!root) {
        PJ_LOG(1, (THIS_FILE, "  Error: unable to parse XML"));
        return -10;
    }

    output = (char*)pj_pool_zalloc(pool, msg.slen + 512);
    output_len = pj_xml_print(root, output, msg.slen+512, PJ_TRUE);
    if (output_len < 1) {
        PJ_LOG(1, (THIS_FILE, "  Error: buffer too small to print XML file"));
        return -20;
    }
    output[output_len] = '\0';


    pj_pool_release(pool);
    return 0;
}

/* Documents in buffers of their exact length, without a NUL terminator.
 * The buffers are malloc'd, so ASan catches a read past the end.
 */
static int xml_bounded_input_test(void)
{
    static const struct {
        const char *doc;
        pj_bool_t   valid;
    } docs[] = {
        { "<?xml version=\"1.0\"?>", PJ_FALSE },
        { "<?xml version=\"1.0\"?", PJ_FALSE },
        { "<!-- comment -->", PJ_FALSE },
        { "<", PJ_FALSE },
        { "<a", PJ_FALSE },
        { "<a/", PJ_FALSE },
        { "<a x", PJ_FALSE },
        { "<a x='1'", PJ_FALSE },
        { "<a>", PJ_FALSE },
        { "<a><", PJ_FALSE },
        { "<a>text", PJ_FALSE },
        { "<a/>", PJ_TRUE },
        { "<?xml version=\"1.0\"?><a x='1'><b/>text</a>", PJ_TRUE },
        { "<a><![CDATA[x]]></a>", PJ_TRUE },
    };
    unsigned i;

    for (i = 0; i < PJ_ARRAY_SIZE(docs); ++i) {
        pj_size_t len = pj_ansi_strlen(docs[i].doc);
        pj_pool_t *pool;
        pj_bool_t parsed;
        char *buf;

        buf = (char*)malloc(len);
        if (!buf)
            return -30;
        pj_memcpy(buf, docs[i].doc, len);

        pool = pj_pool_create(mem, "xmlb", 1024, 1024, NULL);
        if (!pool) {
            free(buf);
            return -31;
        }
        parsed = (pj_xml_parse(pool, buf, len) != NULL);
        pj_pool_release(pool);
        free(buf);

        if (parsed != docs[i].valid) {
            PJ_LOG(1, (THIS_FILE, "  Error: %s was %s", docs[i].doc,
                       parsed ? "parsed" : "not parsed"));
            return -32;
        }
    }
    return 0;
}

/* pj_xml_print() must report an overflow as a negative value, not a bogus
 * positive one made up of the prolog length. The buffers are malloc'd, so
 * ASan catches any write past the end.
 */
static int xml_print_overflow_test(void)
{
    const char *doc = "<?xml version=\"1.0\"?><a x='1'><b/>text</a>";
    pj_pool_t *pool;
    pj_xml_node *root;
    pj_str_t msg;
    pj_size_t full_len, i;

    pool = pj_pool_create(mem, "xmlp", 4096, 1024, NULL);
    pj_strdup2(pool, &msg, doc);        /* pj_xml_parse() modifies the buffer */
    root = pj_xml_parse(pool, msg.ptr, msg.slen);
    if (!root) {
        pj_pool_release(pool);
        return -40;
    }

    /* Find the exact printed length first (with a generous buffer). */
    {
        char big[512];
        int n = pj_xml_print(root, big, sizeof(big), PJ_TRUE);
        if (n < 1) {
            pj_pool_release(pool);
            return -41;
        }
        full_len = (pj_size_t)n;
    }

    /* Every non-empty buffer shorter than the full output must give a
     * negative result (not a positive one), and must not be written past.
     * A zero-length buffer is a documented no-op that returns 0.
     */
    for (i = 1; i < full_len; ++i) {
        char *buf = (char*)malloc(i);
        int n;

        if (!buf) {
            pj_pool_release(pool);
            return -42;
        }
        n = pj_xml_print(root, buf, i, PJ_TRUE);
        free(buf);
        if (n >= 0) {
            PJ_LOG(1, (THIS_FILE, "  Error: pj_xml_print() returned %d for a "
                       "%u-byte buffer (full output is %u bytes)",
                       n, (unsigned)i, (unsigned)full_len));
            pj_pool_release(pool);
            return -43;
        }
    }

    pj_pool_release(pool);
    return 0;
}

int xml_test()
{
    unsigned i;
    int status;
    for (i=0; i<PJ_ARRAY_SIZE(xml_doc); ++i) {
        if ((status=xml_parse_print_test(xml_doc[i])) != 0)
            return status;
    }
    if ((status=xml_bounded_input_test()) != 0)
        return status;
    return xml_print_overflow_test();
}

#else
/* To prevent warning about "translation unit is empty"
 * when this test is disabled. 
 */
int dummy_xml_test;
#endif  /* INCLUDE_XML_TEST */


