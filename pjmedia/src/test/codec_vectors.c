/* 
 * Copyright (C) 2008-2026 Teluu Inc. (http://www.teluu.com)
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
#include <pjmedia-codec.h>

#define THIS_FILE   "codec_vectors.c"
#define TMP_OUT     "output.tmp"

/*
 * Encode test. Read input from WAV file, encode to temporary output file, 
 * and compare the temporary output file to the reference file.
 */
static int codec_test_encode(pjmedia_codec_mgr *mgr, 
                             char *codec_name, 
                             unsigned bitrate,
                             const char *wav_file,
                             const char *ref_encoded_file)
{
    pj_str_t codec_id = pj_str(codec_name);
    pj_pool_t *pool = NULL;
    unsigned count, samples_per_frame;
    pj_size_t encoded_frame_len = 0, pos;
    pjmedia_codec *codec = NULL;
    const pjmedia_codec_info *ci[1];
    pjmedia_codec_param codec_param;
    pjmedia_port *wav_port = NULL;
    pjmedia_frame in_frame, out_frame;
    FILE *output = NULL, *fref = NULL;
    int rc = 0;
    pj_status_t status;

    pool = pj_pool_create(mem, "codec-vectors", 512, 512, NULL);
    if (!pool)  {
        rc = -20;
        goto on_return;
    }

    /* Find and open the codec */
    count = 1;
    status = pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id, &count, ci, NULL);
    if (status != PJ_SUCCESS) {
        rc = -30;
        goto on_return;
    }

    status = pjmedia_codec_mgr_alloc_codec(mgr, ci[0], &codec);
    if (status != PJ_SUCCESS) {
        rc = -40;
        goto on_return;
    }

    status = pjmedia_codec_mgr_get_default_param(mgr, ci[0], &codec_param);
    if (status != PJ_SUCCESS) {
        rc = -50;
        goto on_return;
    }

    codec_param.info.avg_bps = bitrate;
    codec_param.setting.vad = 0;

    /* For G7221, the bitrate is set via param.setting.dec_fmtp, if it has
     * no info about bitrate, the codec will check info.avg_bps. So, let's
     * just clear the SDP fmtp.
     */
    if (pj_ansi_strstr(codec_name, "G7221/")) {
        codec_param.setting.dec_fmtp.cnt = 0;
    }

    status = pjmedia_codec_init(codec, pool);
    if (status != PJ_SUCCESS) {
        rc = -60;
        goto on_return;
    }

    status = pjmedia_codec_open(codec, &codec_param);
    if (status != PJ_SUCCESS) {
        rc = -70;
        goto on_return;
    }

    /* Open WAV file */
    status = pjmedia_wav_player_port_create(pool, wav_file, 
                                            codec_param.info.frm_ptime, 
                                            PJMEDIA_FILE_NO_LOOP, 0, 
                                            &wav_port);
    if (status != PJ_SUCCESS) {
        rc = -80;
        goto on_return;
    }

    /* Open output file */
    output = fopen(TMP_OUT, "wb");
    if (!output) {
        rc = -90;
        goto on_return;
    }

    /* Allocate buffer for PCM and encoded frames */
    samples_per_frame = codec_param.info.clock_rate * codec_param.info.frm_ptime / 1000;
    in_frame.buf = pj_pool_alloc(pool, samples_per_frame * 2);
    out_frame.buf = (pj_uint8_t*) pj_pool_alloc(pool, samples_per_frame);

    /* Loop read WAV file and encode and write to output file */
    for (;;) {
        in_frame.size = samples_per_frame * 2;
        in_frame.type = PJMEDIA_FRAME_TYPE_AUDIO;

        status = pjmedia_port_get_frame(wav_port, &in_frame);
        if (status != PJ_SUCCESS || in_frame.type != PJMEDIA_FRAME_TYPE_AUDIO)
            break;

        out_frame.size = samples_per_frame;
        status = pjmedia_codec_encode(codec, &in_frame, samples_per_frame,
                                   &out_frame);
        if (status != PJ_SUCCESS) {
            rc = -95;
            goto on_return;
        }

        if (out_frame.size) {
            fwrite(out_frame.buf, out_frame.size, 1, output);

            if (encoded_frame_len == 0)
                encoded_frame_len = out_frame.size;
        }    
    }

    fclose(output);
    output = NULL;
    
    /* Compare encoded files */
    fref = fopen(ref_encoded_file, "rb");
    if (!fref) {
        rc = -100;
        goto on_return;
    }

    output = fopen(TMP_OUT, "rb");
    if (!output) {
        rc = -110;
        goto on_return;
    }

    pos = 0;
    for (;;) {
        pj_size_t count2;
        
        count2 = fread(in_frame.buf, encoded_frame_len, 1, fref);
        if (count2 != 1)
            break;

        count2 = fread(out_frame.buf, encoded_frame_len, 1, output);
        if (count2 != 1)
            break;

        if (memcmp(in_frame.buf, out_frame.buf, encoded_frame_len)) {
            unsigned i;
            pj_uint8_t *in = (pj_uint8_t*)in_frame.buf;
            pj_uint8_t *out = (pj_uint8_t*)out_frame.buf;

            for (i=0; i<encoded_frame_len; ++i) {
                if (in[i] != out[i])
                    break;
            }

            PJ_LOG(1,(THIS_FILE,"     failed: mismatch at pos %lu",
                      (unsigned long)(pos+i)));
            rc = -200;
            break;
        }

        pos += encoded_frame_len;
    }

on_return:
    if (output)
        fclose(output);

    if (fref)
        fclose(fref);

    if (codec) {
        pjmedia_codec_close(codec);
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
    }

    if (wav_port)
        pjmedia_port_destroy(wav_port);

    if (pool)
        pj_pool_release(pool);

    return rc;
}


/*
 * Read file in ITU format (".itu" extension).
 *
 * Set swap_endian to TRUE if the ITU file is stored in little 
 * endian format (normally true).
 */
static int read_ITU_format(FILE  *fp_bitstream,
                           short *out_words,
                           short *p_frame_error_flag,
                           int number_of_16bit_words_per_frame,
                           pj_bool_t swap_endian)
{
    enum { MAX_BITS_PER_FRAME = 160*8 };
    int i,j;
    short nsamp;
    short packed_word;
    short bit_count;
    short bit;
    short in_array[MAX_BITS_PER_FRAME+2];
    short one = 0x0081;
    short zero = 0x007f;
    short frame_start = 0x6b21;

    nsamp = (short)fread(in_array, 2, 2 + 16*number_of_16bit_words_per_frame,
                         fp_bitstream);

    /* A short read is the end of the file: in_array holds no full frame */
    if (nsamp < 2 + 16*number_of_16bit_words_per_frame)
        return 0;

    j = 0;
    bit = in_array[j++];
    if (bit != frame_start) {
        *p_frame_error_flag = 1;
    } else {
        *p_frame_error_flag = 0;
        
        /* increment j to skip over the number of bits in frame */
        j++;

        for (i=0; i<number_of_16bit_words_per_frame; i++) {
            packed_word = 0;
            bit_count = 15;
            while (bit_count >= 0) {
                bit = in_array[j++];
                if (bit == zero) 
                    bit = 0;
                else if (bit == one) 
                    bit = 1;
                else 
                    *p_frame_error_flag = 1;

                packed_word <<= 1;
                packed_word = (short )(packed_word + bit);
                bit_count--;
            }

            if (swap_endian)
                out_words[i] = pj_ntohs(packed_word);
            else
                out_words[i] = packed_word;
        }
    }
    return (nsamp-1)/16;
}


/*
 * Decode test
 *
 * Decode the specified encoded file in "in_encoded_file" into temporary
 * PCM output file, and compare the temporary PCM output file with
 * the PCM reference file.
 *
 * Some reference file requires manipulation to the PCM output
 * before comparison, such manipulation can be done by supplying
 * this function with the "manip" function.
 */
static int codec_test_decode(pjmedia_codec_mgr *mgr, 
                             char *codec_name, 
                             unsigned bitrate,
                             unsigned encoded_len,
                             const char *in_encoded_file,
                             const char *ref_pcm_file,
                             void (*manip)(short *pcm, unsigned count))
{
    pj_str_t codec_id = pj_str(codec_name);
    pj_pool_t *pool = NULL;
    unsigned count, samples_per_frame, pos;
    pjmedia_codec *codec = NULL;
    const pjmedia_codec_info *ci[1];
    pjmedia_codec_param codec_param;
    pjmedia_frame out_frame;
    void *pkt;
    FILE *input = NULL, *output = NULL, *fref = NULL;
    pj_bool_t is_itu_format = PJ_FALSE;
    int rc = 0;
    pj_status_t status;

    pool = pj_pool_create(mem, "codec-vectors", 512, 512, NULL);
    if (!pool)  {
        rc = -20;
        goto on_return;
    }

    /* Find and open the codec */
    count = 1;
    status = pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id, &count, ci, NULL);
    if (status != PJ_SUCCESS) {
        rc = -30;
        goto on_return;
    }

    status = pjmedia_codec_mgr_alloc_codec(mgr, ci[0], &codec);
    if (status != PJ_SUCCESS) {
        rc = -40;
        goto on_return;
    }

    status = pjmedia_codec_mgr_get_default_param(mgr, ci[0], &codec_param);
    if (status != PJ_SUCCESS) {
        rc = -50;
        goto on_return;
    }

    codec_param.info.avg_bps = bitrate;
    codec_param.setting.vad = 0;

    /* For G7221, the bitrate is set via param.setting.dec_fmtp, if it has
     * no info about bitrate, the codec will check info.avg_bps. So, let's
     * just clear the SDP fmtp.
     */
    if (pj_ansi_strstr(codec_name, "G7221/")) {
        codec_param.setting.dec_fmtp.cnt = 0;
    }

    status = pjmedia_codec_init(codec, pool);
    if (status != PJ_SUCCESS) {
        rc = -60;
        goto on_return;
    }

    status = pjmedia_codec_open(codec, &codec_param);
    if (status != PJ_SUCCESS) {
        rc = -70;
        goto on_return;
    }

    /* Open input file */
    input = fopen(in_encoded_file, "rb");
    if (!input) {
        rc = -80;
        goto on_return;
    }

    /* Is the file in ITU format? */
    is_itu_format = pj_ansi_stricmp(in_encoded_file+strlen(in_encoded_file)-4,
                                    ".itu")==0;

    /* Open output file */
    output = fopen(TMP_OUT, "wb");
    if (!output) {
        rc = -90;
        goto on_return;
    }

    /* Allocate buffer for PCM and encoded frames */
    samples_per_frame = codec_param.info.clock_rate * codec_param.info.frm_ptime / 1000;
    pkt = pj_pool_alloc(pool, samples_per_frame * 2);
    out_frame.buf = (pj_uint8_t*) pj_pool_alloc(pool, samples_per_frame * 2);

    /* Loop read WAV file and encode and write to output file */
    for (;;) {
        pjmedia_frame in_frame[2];
        pj_timestamp ts;
        unsigned count2;
        pj_bool_t has_frame;

        if (is_itu_format) {
            int nsamp;
            short frame_err = 0;

            nsamp = read_ITU_format(input, (short*)pkt, &frame_err,
                                    encoded_len / 2, PJ_TRUE);
            if (nsamp != (int)encoded_len / 2)
                break;

            has_frame = !frame_err;
        } else {
            if (fread(pkt, encoded_len, 1, input) != 1)
                break;

            has_frame = PJ_TRUE;
        }

        if (has_frame) {
            count2 = 2;
            ts.u64 = 0;
            if (pjmedia_codec_parse(codec, pkt, encoded_len, &ts, 
                                    &count2, in_frame) != PJ_SUCCESS) 
            {
                rc = -100;
                goto on_return;
            }

            if (count2 != 1) {
                rc = -110;
                goto on_return;
            }

            if (pjmedia_codec_decode(codec, &in_frame[0], samples_per_frame*2,
                                     &out_frame) != PJ_SUCCESS) 
            {
                rc = -120;
                goto on_return;
            }
        } else {
            if (pjmedia_codec_recover(codec, samples_per_frame*2, 
                                      &out_frame) != PJ_SUCCESS)
            {
                rc = -125;
                goto on_return;
            }
        }

        if (manip)
            manip((short*)out_frame.buf, samples_per_frame);

        if (fwrite(out_frame.buf, out_frame.size, 1, output) != 1) {
            rc = -130;
            goto on_return;
        }
    }

    fclose(input);
    input = NULL;

    fclose(output);
    output = NULL;
    
    /* Compare encoded files */
    fref = fopen(ref_pcm_file, "rb");
    if (!fref) {
        rc = -140;
        goto on_return;
    }

    output = fopen(TMP_OUT, "rb");
    if (!output) {
        rc = -110;
        goto on_return;
    }

    pos = 0;
    for (;;) {
        pj_size_t count2;
        
        count2 = fread(pkt, samples_per_frame*2, 1, fref);
        if (count2 != 1)
            break;

        count2 = fread(out_frame.buf, samples_per_frame*2, 1, output);
        if (count2 != 1)
            break;

        if (memcmp(pkt, out_frame.buf, samples_per_frame*2)) {
            unsigned i;
            pj_int16_t *in = (pj_int16_t*)pkt;
            pj_int16_t *out = (pj_int16_t*)out_frame.buf;

            for (i=0; i<samples_per_frame; ++i) {
                if (in[i] != out[i])
                    break;
            }

            PJ_LOG(1,(THIS_FILE,"     failed: mismatch at samples %d", pos+i));
            rc = -200;
            break;
        }

        pos += samples_per_frame;
    }

on_return:
    if (output)
        fclose(output);

    if (fref)
        fclose(fref);

    if (input)
        fclose(input);

    if (codec) {
        pjmedia_codec_close(codec);
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
    }

    if (pool)
        pj_pool_release(pool);

    return rc;
}

#if PJMEDIA_HAS_G7221_CODEC
/* For ITU testing, off the 2 lsbs. */
static void g7221_pcm_manip(short *pcm, unsigned count)
{
    unsigned i;
    for (i=0; i<count; i++)
        pcm[i] &= 0xfffc;

}

/* A payload with a partial frame, or with more frames than requested, must
 * give the whole frames that fit instead of asserting.
 */
static int g7221_parse_test(pjmedia_codec_mgr *mgr)
{
    enum { FRAME_LEN = 60 };    /* 20 ms at 24 kbit/s */
    static const struct {
        unsigned len;
        unsigned max_cnt;
        unsigned exp_cnt;
    } cases[] = {
        { FRAME_LEN * 2,     4, 2 },
        { FRAME_LEN + 1,     4, 1 },
        { FRAME_LEN * 2 - 1, 4, 1 },
        { FRAME_LEN - 1,     4, 0 },
        { FRAME_LEN * 3,     2, 2 },
    };
    pj_str_t codec_id = pj_str("G7221/16000/1");
    const pjmedia_codec_info *ci;
    pjmedia_codec_param param;
    pjmedia_codec *codec = NULL;
    pj_bool_t opened = PJ_FALSE;
    pj_uint8_t pkt[FRAME_LEN * 3];
    pj_pool_t *pool;
    unsigned i, count = 1;
    int rc = 0;

    PJ_LOG(3,(THIS_FILE,"  parse test"));

    pool = pj_pool_create(mem, "g7221parse", 512, 512, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, return -200);

    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id,
                                                        &count, &ci, NULL),
                    NULL, {rc = -210; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, ci, &param),
                    NULL, {rc = -220; goto on_return;});
    param.info.avg_bps = 24000;
    param.setting.dec_fmtp.cnt = 0;
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_alloc_codec(mgr, ci, &codec), NULL,
                    {rc = -230; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_init(codec, pool), NULL,
                    {rc = -240; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_open(codec, &param), NULL,
                    {rc = -250; goto on_return;});
    opened = PJ_TRUE;

    pj_bzero(pkt, sizeof(pkt));
    for (i = 0; i < PJ_ARRAY_SIZE(cases); ++i) {
        pjmedia_frame frames[4];
        unsigned cnt = cases[i].max_cnt;
        pj_timestamp ts;
        char desc[40];

        pj_ansi_snprintf(desc, sizeof(desc), "%u bytes, up to %u frames",
                         cases[i].len, cases[i].max_cnt);
        ts.u64 = 0;
        PJ_TEST_SUCCESS(pjmedia_codec_parse(codec, pkt, cases[i].len, &ts,
                                            &cnt, frames),
                        desc, {rc = -260; goto on_return;});
        PJ_TEST_EQ(cnt, cases[i].exp_cnt, desc, {rc = -270; goto on_return;});
    }

on_return:
    if (opened)
        pjmedia_codec_close(codec);
    if (codec)
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
    pj_pool_release(pool);
    return rc;
}
#endif  /* PJMEDIA_HAS_G7221_CODEC */

int codec_test_vectors(void)
{
    pjmedia_endpt *endpt;
    pjmedia_codec_mgr *mgr;
    int rc, rc_final = 0;
    struct enc_vectors {
        char        *codec_name;
        unsigned     bit_rate;
        const char  *wav_file;
        const char  *ref_encoded_file;
    } enc_vectors[] = 
    {
#if PJMEDIA_HAS_G7221_CODEC
        { "G7221/16000/1", 24000, 
          "../src/test/vectors/g722_1_enc_in.wav", 
          "../src/test/vectors/g722_1_enc_out_24000_be.pak"
        },
        { "G7221/16000/1", 32000, 
          "../src/test/vectors/g722_1_enc_in.wav", 
          "../src/test/vectors/g722_1_enc_out_32000_be.pak"
        },
#endif
        { NULL }
    };
    struct dec_vectors {
        char        *codec_name;
        unsigned     bit_rate;
        unsigned     encoded_frame_len;
        void        (*manip)(short *pcm, unsigned count);
        const char  *enc_file;
        const char  *ref_pcm_file;
    } dec_vectors[] = 
    {
#if PJMEDIA_HAS_G7221_CODEC
        { "G7221/16000/1", 24000, 60,
          &g7221_pcm_manip,
          "../src/test/vectors/g722_1_enc_out_24000_be.pak", 
          "../src/test/vectors/g722_1_dec_out_24000.pcm"
        },
        { "G7221/16000/1", 32000, 80,
          &g7221_pcm_manip,
          "../src/test/vectors/g722_1_enc_out_32000_be.pak", 
          "../src/test/vectors/g722_1_dec_out_32000.pcm"
        },
        { "G7221/16000/1", 24000, 60,
          &g7221_pcm_manip,
          "../src/test/vectors/g722_1_dec_in_24000_fe.itu",
          "../src/test/vectors/g722_1_dec_out_24000_fe.pcm"
        },
        { "G7221/16000/1", 32000, 80,
          &g7221_pcm_manip,
          "../src/test/vectors/g722_1_dec_in_32000_fe.itu",
          "../src/test/vectors/g722_1_dec_out_32000_fe.pcm"
        },
#endif
        { NULL }
    };
    unsigned i;
    pj_status_t status;

    status = pjmedia_endpt_create2(mem, NULL, 0, &endpt);
    if (status != PJ_SUCCESS)
        return -5;

    mgr = pjmedia_endpt_get_codec_mgr(endpt);

#if PJMEDIA_HAS_G7221_CODEC
    status = pjmedia_codec_g7221_init(endpt);
    if (status != PJ_SUCCESS) {
        pjmedia_endpt_destroy2(endpt);
        return -7;
    }

    /* Set shift value to zero for the test vectors */
    pjmedia_codec_g7221_set_pcm_shift(0);
#endif

    PJ_LOG(3,(THIS_FILE,"  encode tests:"));
    for (i=0; i<PJ_ARRAY_SIZE(enc_vectors); ++i) {
        if (!enc_vectors[i].codec_name)
            continue;
        PJ_LOG(3,(THIS_FILE,"    %s @%d bps %s ==> %s", 
                  enc_vectors[i].codec_name, 
                  enc_vectors[i].bit_rate,
                  enc_vectors[i].wav_file,
                  enc_vectors[i].ref_encoded_file));
        rc = codec_test_encode(mgr, enc_vectors[i].codec_name,
                               enc_vectors[i].bit_rate,
                               enc_vectors[i].wav_file,
                               enc_vectors[i].ref_encoded_file);
        if (rc != 0)
            rc_final = rc;
    }

    PJ_LOG(3,(THIS_FILE,"  decode tests:"));
    for (i=0; i<PJ_ARRAY_SIZE(dec_vectors); ++i) {
        if (!dec_vectors[i].codec_name)
            continue;
        PJ_LOG(3,(THIS_FILE,"    %s @%d bps %s ==> %s", 
                  dec_vectors[i].codec_name, 
                  dec_vectors[i].bit_rate,
                  dec_vectors[i].enc_file,
                  dec_vectors[i].ref_pcm_file));
        rc = codec_test_decode(mgr, dec_vectors[i].codec_name,
                               dec_vectors[i].bit_rate,
                               dec_vectors[i].encoded_frame_len,
                               dec_vectors[i].enc_file,
                               dec_vectors[i].ref_pcm_file,
                               dec_vectors[i].manip);
        if (rc != 0)
            rc_final = rc;
    }

#if PJMEDIA_HAS_G7221_CODEC
    rc = g7221_parse_test(mgr);
    if (rc != 0)
        rc_final = rc;
#endif

    if (pj_file_exists(TMP_OUT))
        pj_file_delete(TMP_OUT);

    pjmedia_endpt_destroy2(endpt);
    return rc_final;
}

#if HAS_G711_PARSE_TEST
struct g711_packet {
    pj_uint32_t ts;         /* Input RTP timestamp */
    unsigned    len;        /* Payload size */
    unsigned    count;      /* Expected number of 80-byte frames */
    pj_uint64_t first;      /* Expected timestamp of the first frame */
};

struct g711_case {
    const char *name;
    struct g711_packet pkt[6];
};

/* Give each sample a predictable value, including across timestamp wrap. */
static void g711_fill(pj_uint8_t *buf, unsigned len, pj_uint32_t ts)
{
    unsigned i;
    for (i = 0; i < len; ++i, ++ts)
        buf[i] = (pj_uint8_t)(ts ^ (ts >> 8));
}

static int g711_check_parse(pjmedia_codec *codec, unsigned pt,
                            const struct g711_case *tc)
{
    pj_uint8_t pkt[240], expected[80];
    pjmedia_frame frames[4];
    char desc[64];
    unsigned i, j;

    for (i = 0; i < PJ_ARRAY_SIZE(tc->pkt) && tc->pkt[i].len; ++i) {
        const struct g711_packet *p = &tc->pkt[i];
        unsigned count = PJ_ARRAY_SIZE(frames);
        pj_uint32_t offset = 0;
        pj_timestamp ts;

        /* Direct callers may supply fresh audio with every timestamp zero. */
        if (i && p->ts == 0 && tc->pkt[i-1].ts == 0)
            offset = i * p->len;

        pj_ansi_snprintf(desc, sizeof(desc), "PT %u, %s, packet %u",
                         pt, tc->name, i + 1);
        ts.u64 = p->ts;
        pj_assert(p->len <= sizeof(pkt));
        g711_fill(pkt, p->len, p->ts + offset);
        pj_bzero(frames, sizeof(frames));
        PJ_TEST_SUCCESS(pjmedia_codec_parse(codec, pkt, p->len, &ts,
                                            &count, frames),
                        desc, return -10);
        PJ_TEST_EQ(count, p->count, desc, return -20);
        for (j = 0; j < count; ++j) {
            pj_uint64_t start = p->first + j * sizeof(expected);
            PJ_TEST_EQ(frames[j].type, PJMEDIA_FRAME_TYPE_AUDIO, desc,
                       return -30);
            PJ_TEST_EQ(frames[j].size, sizeof(expected), desc, return -40);
            PJ_TEST_TRUE(frames[j].timestamp.u64 == start, desc, return -50);
            PJ_TEST_NOT_NULL(frames[j].buf, desc, return -60);
            g711_fill(expected, sizeof(expected), (pj_uint32_t)start + offset);
            PJ_TEST_EQ(pj_memcmp(frames[j].buf, expected, sizeof(expected)),
                       0, desc, return -70);
        }
        /* Any pending samples must survive reuse of the RTP buffer. */
        pj_memset(pkt, 0xFF, sizeof(pkt));
    }
    return 0;
}

int codec_g711_parse_test(void)
{
    enum { LIMIT = PJMEDIA_MAX_FRAME_DURATION_MS * 8,
           BASE_TS = LIMIT + 300 * 8 };
    static const unsigned pts[] = {PJMEDIA_RTP_PT_PCMA, PJMEDIA_RTP_PT_PCMU};
    static const struct g711_case cases[] = {
        {"10/20/30 ms", {{0, 80, 1, 0}, {80, 160, 2, 80}, {240, 240, 3, 240}}},
        {"16 ms", {{0, 128, 1, 0}, {128, 128, 2, 80}, {256, 128, 1, 240},
                   {384, 128, 2, 320}, {512, 128, 2, 480}, {640, 80, 1, 640}}},
        {"5 ms", {{0, 40, 0, 0}, {40, 40, 1, 0},
                  {80, 40, 0, 0}, {120, 40, 1, 80}}},
        {"reordered", {{0, 128, 1, 0}, {256, 128, 1, 256},
                       {128, 128, 1, 128}, {384, 128, 2, 336}}},
        {"duplicate", {{0, 128, 1, 0}, {128, 128, 2, 80},
                       {128, 128, 1, 128}, {256, 128, 1, 240}}},
        {"constant timestamp", {{0, 128, 1, 0}, {0, 128, 1, 0},
                                {0, 128, 1, 0}, {0, 128, 1, 0},
                                {128, 128, 2, 80}}},
        {"loss", {{0, 128, 1, 0}, {256, 128, 1, 256}, {384, 128, 2, 336}}},
        {"late", {{BASE_TS, 128, 1, BASE_TS},
                  {BASE_TS+128, 128, 2, BASE_TS+80},
                  {2128, 128, 1, 2128}, {BASE_TS+256, 128, 1, BASE_TS+240}}},
        {"restart", {{BASE_TS, 128, 1, BASE_TS},
                     {BASE_TS+128, 128, 2, BASE_TS+80},
                     {2128, 128, 1, 2128}, {2256, 128, 2, 2208}}},
        /* The second packet is LIMIT or LIMIT+1 samples behind. Only
         * the latter may contribute its tail to the third packet.
         */
        {"at limit", {{LIMIT, 80, 1, LIMIT}, {80, 128, 1, 80},
                      {208, 128, 1, 208}}},
        {"past limit", {{LIMIT+1, 80, 1, LIMIT+1}, {80, 128, 1, 80},
                        {208, 128, 2, 160}}},
        {"wrap", {{0xFFFFFF80u, 128, 1, 0xFFFFFF80u},
                  {0, 128, 2, 0xFFFFFFD0u}}},
        {"25 ms reordered", {{0, 200, 2, 0}, {400, 200, 2, 400},
                             {200, 200, 2, 200}, {600, 200, 3, 560}}}
    };
    pjmedia_endpt *endpt;
    pjmedia_codec_mgr *mgr;
    pjmedia_codec *codec = NULL;
    pj_pool_t *pool = NULL;
    unsigned i, j;
    int rc = 0;

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &endpt), NULL,
                    return -1);
    mgr = pjmedia_endpt_get_codec_mgr(endpt);
    PJ_TEST_SUCCESS(pjmedia_codec_g711_init(endpt), NULL,
                    {rc = -2; goto on_return;});
    pool = pj_pool_create(mem, "g711parse", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, {rc = -3; goto on_return;});

    for (i = 0; i < PJ_ARRAY_SIZE(pts); ++i) {
        const pjmedia_codec_info *info;
        pjmedia_codec_param param;

        PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_codec_info(mgr, pts[i], &info),
                        NULL, {rc = -4; goto on_return;});
        PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, info, &param),
                        NULL, {rc = -5; goto on_return;});
        PJ_TEST_SUCCESS(pjmedia_codec_mgr_alloc_codec(mgr, info, &codec),
                        NULL, {rc = -6; goto on_return;});
        PJ_TEST_SUCCESS(pjmedia_codec_init(codec, pool), NULL,
                        {rc = -7; goto on_return;});
        for (j = 0; j < PJ_ARRAY_SIZE(cases); ++j) {
            int status;
            PJ_TEST_SUCCESS(pjmedia_codec_open(codec, &param), NULL,
                            {rc = -8; goto on_return;});
            status = g711_check_parse(codec, pts[i], &cases[j]);
            pjmedia_codec_close(codec);
            if (status != 0)
                rc = status;
        }
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
        codec = NULL;
    }

on_return:
    if (codec)
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
    if (pool)
        pj_pool_release(pool);
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
#endif  /* HAS_G711_PARSE_TEST */

#if HAS_AMR_MODE_SET_TEST
/* Open an AMR-NB codec with the given remote mode-set */
static pj_status_t amr_open(pjmedia_codec_mgr *mgr,
                            const pjmedia_codec_info *info, pj_pool_t *pool,
                            const char *mode_set)
{
    pjmedia_codec_param param;
    pjmedia_codec *codec;
    pj_status_t status;

    status = pjmedia_codec_mgr_get_default_param(mgr, info, &param);
    if (status != PJ_SUCCESS)
        return status;

    param.setting.enc_fmtp.cnt = 1;
    param.setting.enc_fmtp.param[0].name = pj_str("mode-set");
    param.setting.enc_fmtp.param[0].val = pj_str((char*)mode_set);

    status = pjmedia_codec_mgr_alloc_codec(mgr, info, &codec);
    if (status != PJ_SUCCESS)
        return status;

    status = pjmedia_codec_init(codec, pool);
    if (status == PJ_SUCCESS) {
        status = pjmedia_codec_open(codec, &param);
        if (status == PJ_SUCCESS)
            pjmedia_codec_close(codec);
    }
    pjmedia_codec_mgr_dealloc_codec(mgr, codec);

    return status;
}

/* A mode-set without any usable mode must fail the open */
int codec_amr_mode_set_test(void)
{
    static const struct {
        const char  *mode_set;
        pj_status_t  status;
    } cases[] = {
        { "0,2,4,7", PJ_SUCCESS },
        { "9",       PJMEDIA_CODEC_EINMODE },
        { "",        PJMEDIA_CODEC_EINMODE },
    };
    pj_str_t codec_id = pj_str("AMR/8000");
    pjmedia_endpt *endpt;
    pjmedia_codec_mgr *mgr;
    const pjmedia_codec_info *info;
    pj_pool_t *pool = NULL;
    unsigned i, cnt = 1;
    int rc = 0;

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &endpt), NULL,
                    return -1);
    mgr = pjmedia_endpt_get_codec_mgr(endpt);
    PJ_TEST_SUCCESS(pjmedia_codec_opencore_amrnb_init(endpt), NULL,
                    {rc = -2; goto on_return;});
    pool = pj_pool_create(mem, "amrmode", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, {rc = -3; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id, &cnt,
                                                        &info, NULL),
                    NULL, {rc = -4; goto on_return;});

    for (i = 0; i < PJ_ARRAY_SIZE(cases) && rc == 0; ++i) {
        char desc[32];

        pj_ansi_snprintf(desc, sizeof(desc), "mode-set \"%s\"",
                         cases[i].mode_set);
        PJ_TEST_EQ(amr_open(mgr, info, pool, cases[i].mode_set),
                   cases[i].status, desc, rc = -5);
    }

on_return:
    if (pool)
        pj_pool_release(pool);
    pjmedia_codec_opencore_amrnb_deinit();
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
#endif  /* HAS_AMR_MODE_SET_TEST */

#if PJMEDIA_HAS_OPUS_CODEC
#include <opus/opus.h>

static void opus_seed_fmtp(pjmedia_codec_param *param, const char *names[],
                           unsigned cnt)
{
    unsigned i;

    for (i = 0; i < cnt; ++i) {
        param->setting.dec_fmtp.param[i].name = pj_str((char*)names[i]);
        param->setting.dec_fmtp.param[i].val = pj_str((char*)names[i]);
    }
    param->setting.dec_fmtp.cnt = (pj_uint8_t)cnt;
}

/* Apply cfg and param, then check the stored decoder fmtp names in order.
 * On success, param receives the stored default param.
 */
static int opus_check_fmtp(pjmedia_codec_mgr *mgr,
                           const pjmedia_codec_info *info,
                           const pjmedia_codec_opus_config *cfg,
                           pjmedia_codec_param *param,
                           const char *exp_names[], unsigned exp_cnt)
{
    pjmedia_codec_param out;
    unsigned i;

    PJ_TEST_SUCCESS(pjmedia_codec_opus_set_default_param(cfg, param), NULL,
                    return -100);
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, info, &out),
                    NULL, return -110);
    PJ_TEST_EQ((unsigned)out.setting.dec_fmtp.cnt, exp_cnt, NULL,
               return -120);
    for (i = 0; i < exp_cnt; ++i) {
        const pj_str_t *got = &out.setting.dec_fmtp.param[i].name;
        pj_str_t name = pj_str((char*)exp_names[i]);
        const pj_str_t *want = &name;

        PJ_TEST_STREQ(got, want, NULL, return -130);
    }
    *param = out;
    return 0;
}

int codec_opus_fmtp_test(void)
{
    static const char *seed_first[] = {
        "maxaveragebitrate", "useinbandfec", "usedtx"
    };
    static const char *exp_first[] = { "useinbandfec", "usedtx" };
    static const char *seed_mid[] = {
        "useinbandfec", "cbr", "usedtx", "x-test"
    };
    static const char *exp_mid[] = { "useinbandfec", "usedtx", "x-test" };
    static const char *seed_dup[] = { "cbr", "cbr", "usedtx" };
    static const char *exp_dup[] = { "usedtx", "useinbandfec" };
    static const char *exp_16k[] = {
        "maxplaybackrate", "sprop-maxcapturerate", "useinbandfec", "usedtx"
    };
    static const char *exp_48k[] = { "useinbandfec", "usedtx" };
    pjmedia_endpt *endpt;
    pjmedia_codec_mgr *mgr;
    const pjmedia_codec_info *info;
    pjmedia_codec_opus_config def_cfg, cfg;
    pjmedia_codec_param def_param, param;
    pj_str_t codec_id = pj_str("opus/48000");
    pj_str_t xtest_str = pj_str("x-test");
    unsigned count = 1;
    int rc = 0;

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &endpt), NULL,
                    return -1);
    mgr = pjmedia_endpt_get_codec_mgr(endpt);

    PJ_TEST_SUCCESS(pjmedia_codec_opus_init(endpt), NULL,
                    {rc = -2; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id,
                                                        &count, &info,
                                                        NULL),
                    NULL, {rc = -3; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_opus_get_config(&def_cfg), NULL,
                    {rc = -4; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, info,
                                                        &def_param),
                    NULL, {rc = -5; goto on_return;});

    cfg = def_cfg;
    cfg.sample_rate = 48000;
    cfg.channel_cnt = 1;
    cfg.bit_rate = 0;
    cfg.cbr = PJ_FALSE;

    param = def_param;
    param.setting.plc = 1;
    param.setting.vad = 1;
    opus_seed_fmtp(&param, seed_first, PJ_ARRAY_SIZE(seed_first));
    rc = opus_check_fmtp(mgr, info, &cfg, &param, exp_first,
                         PJ_ARRAY_SIZE(exp_first));
    if (rc != 0)
        goto on_restore;

    opus_seed_fmtp(&param, seed_mid, PJ_ARRAY_SIZE(seed_mid));
    rc = opus_check_fmtp(mgr, info, &cfg, &param, exp_mid,
                         PJ_ARRAY_SIZE(exp_mid));
    if (rc != 0)
        goto on_restore;
    /* generate_fmtp() leaves the value of an unrelated entry alone */
    PJ_TEST_STREQ((&param.setting.dec_fmtp.param[2].val), (&xtest_str), NULL,
                  {rc = -140; goto on_restore;});

    opus_seed_fmtp(&param, seed_dup, PJ_ARRAY_SIZE(seed_dup));
    rc = opus_check_fmtp(mgr, info, &cfg, &param, exp_dup,
                         PJ_ARRAY_SIZE(exp_dup));
    if (rc != 0)
        goto on_restore;

    param.setting.dec_fmtp.cnt = 0;
    cfg.sample_rate = 16000;
    rc = opus_check_fmtp(mgr, info, &cfg, &param, exp_16k,
                         PJ_ARRAY_SIZE(exp_16k));
    if (rc != 0)
        goto on_restore;

    cfg.sample_rate = 48000;
    rc = opus_check_fmtp(mgr, info, &cfg, &param, exp_48k,
                         PJ_ARRAY_SIZE(exp_48k));

on_restore:
    pjmedia_codec_opus_set_default_param(&def_cfg, &def_param);
    pjmedia_codec_mgr_set_default_param(mgr, info, NULL);

on_return:
    pjmedia_codec_opus_deinit();
    pjmedia_endpt_destroy2(endpt);
    return rc;
}

/* Opus TOC: config 31 (CELT FB 20 ms), mono, code 3 */
#define OPUS_TOC_CODE3  0xFB

#define OPUS_MAX_TEST_FRAMES    3

/* "ext_frame" value: no padding */
#define OPUS_EXT_NONE           (-1)
/* "ext_frame" value: padding with an extension that cannot be parsed */
#define OPUS_EXT_BAD_LEN        (-2)

/*
 * Build a code 3 VBR packet of "cnt" frames. With "ext_frame" >= 0, the
 * padding holds "ext_frame" frame separators followed by an extension, so
 * the extension belongs to that frame. OPUS_EXT_NONE: no padding;
 * OPUS_EXT_BAD_LEN: padding holding a malformed extension.
 */
static unsigned opus_build_pkt(pj_uint8_t *pkt, const pj_uint8_t *pl[],
                               const unsigned len[], unsigned cnt,
                               int ext_frame)
{
    unsigned i, pos = 0;

    pkt[pos++] = OPUS_TOC_CODE3;
    pkt[pos++] = (pj_uint8_t)(0x80 | (ext_frame != OPUS_EXT_NONE ? 0x40 : 0) |
                              cnt);
    if (ext_frame == OPUS_EXT_BAD_LEN)
        pkt[pos++] = 2;
    else if (ext_frame >= 0)
        pkt[pos++] = (pj_uint8_t)(ext_frame + 1);
    for (i = 0; i + 1 < cnt; ++i) {
        pj_assert(len[i] < 252);
        pkt[pos++] = (pj_uint8_t)len[i];
    }
    for (i = 0; i < cnt; ++i) {
        pj_memcpy(pkt + pos, pl[i], len[i]);
        pos += len[i];
    }
    if (ext_frame == OPUS_EXT_BAD_LEN) {
        /* Long-form ID 32 whose 16-byte length runs past the padding end */
        pkt[pos++] = 0x41;
        pkt[pos++] = 0x10;
    } else if (ext_frame >= 0) {
        for (i = 0; i < (unsigned)ext_frame; ++i)
            pkt[pos++] = 0x02;
        pkt[pos++] = 0xFC;
    }
    return pos;
}

static int opus_check_parse(pjmedia_codec *codec, unsigned samples_per_frame,
                            unsigned cnt, const unsigned len[],
                            int ext_frame)
{
    pj_uint8_t pl_buf[OPUS_MAX_TEST_FRAMES][64], pkt[256];
    const pj_uint8_t *pl[OPUS_MAX_TEST_FRAMES];
    pjmedia_frame frames[4];
    unsigned i, j, pkt_len, frame_cnt = PJ_ARRAY_SIZE(frames);
    pj_timestamp ts;

    pj_assert(cnt <= OPUS_MAX_TEST_FRAMES);
    for (i = 0; i < cnt; ++i) {
        for (j = 0; j < sizeof(pl_buf[i]); ++j)
            pl_buf[i][j] = (pj_uint8_t)(0x10 + 0x40 * i + j);
        pl[i] = pl_buf[i];
    }

    pkt_len = opus_build_pkt(pkt, pl, len, cnt, ext_frame);
    ts.u64 = 0;

    PJ_TEST_SUCCESS(pjmedia_codec_parse(codec, pkt, pkt_len, &ts,
                                        &frame_cnt, frames),
                    ext_frame != OPUS_EXT_NONE ? "with padding" :
                                                 "no padding",
                    return -10);
    PJ_TEST_EQ(frame_cnt, cnt, NULL, return -20);

    for (i = 0; i < cnt; ++i) {
        const unsigned char *fr[48];
        opus_int16 fsize[48];
        unsigned char toc;

        PJ_TEST_EQ(opus_packet_parse((const unsigned char*)frames[i].buf,
                                     (opus_int32)frames[i].size, &toc, fr,
                                     fsize, NULL), 1, NULL, return -30);
        PJ_TEST_EQ(fsize[0], len[i], NULL, return -40);
        PJ_TEST_EQ(frames[i].timestamp.u64, i * samples_per_frame, NULL,
                   return -50);
        PJ_TEST_EQ(pj_memcmp(fr[0], pl[i], len[i]), 0, NULL, return -60);
    }

    /* A frame-0 extension must come out as libopus emits frame 0: catches an
     * up-front unpad on libopus >= 1.5; older libopus drops it in both. */
    if (ext_frame == 0) {
        OpusRepacketizer *rp;
        unsigned char ref[256];
        opus_int32 ref_len = -1;

        rp = opus_repacketizer_create();
        PJ_TEST_NOT_NULL(rp, NULL, return -70);
        if (opus_repacketizer_cat(rp, pkt, (opus_int32)pkt_len) == OPUS_OK)
            ref_len = opus_repacketizer_out_range(rp, 0, 1, ref,
                                                  sizeof(ref));
        opus_repacketizer_destroy(rp);

        PJ_TEST_GT(ref_len, 0, "libopus reference", return -70);
        PJ_TEST_EQ(frames[0].size, (pj_size_t)ref_len,
                   "frame-0 extension dropped", return -70);
        PJ_TEST_EQ(pj_memcmp(frames[0].buf, ref, ref_len), 0,
                   "frame-0 extension changed", return -71);
    }
    return 0;
}

int codec_opus_parse_test(void)
{
    pjmedia_endpt *endpt;
    pjmedia_codec_mgr *mgr;
    const pjmedia_codec_info *info;
    pjmedia_codec_param param;
    pjmedia_codec *codec = NULL;
    pj_pool_t *pool = NULL;
    pj_str_t codec_id = pj_str("opus/48000");
    static const unsigned len_one[] = {40};
    static const unsigned len_empty0[] = {0, 58};
    static const unsigned len_two[] = {20, 30};
    static const unsigned len_three[] = {20, 30, 40};
    unsigned count = 1, spf;
    int rc = 0;

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &endpt), NULL,
                    return -1);
    mgr = pjmedia_endpt_get_codec_mgr(endpt);

    PJ_TEST_SUCCESS(pjmedia_codec_opus_init(endpt), NULL,
                    {rc = -2; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id,
                                                        &count, &info,
                                                        NULL),
                    NULL, {rc = -3; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_get_default_param(mgr, info, &param),
                    NULL, {rc = -4; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_alloc_codec(mgr, info, &codec), NULL,
                    {rc = -5; goto on_return;});

    pool = pj_pool_create(mem, "opusparse", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, {rc = -6; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_init(codec, pool), NULL,
                    {rc = -7; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_open(codec, &param), NULL,
                    {rc = -8; goto on_return;});

    spf = param.info.clock_rate / 50;
    rc = opus_check_parse(codec, spf, 2, len_empty0, 1);
    if (rc == 0)
        rc = opus_check_parse(codec, spf, 2, len_two, 0);
    if (rc == 0)
        rc = opus_check_parse(codec, spf, 2, len_two, 1);
    if (rc == 0)
        rc = opus_check_parse(codec, spf, 3, len_three, 2);
    if (rc == 0)
        rc = opus_check_parse(codec, spf, 2, len_two, OPUS_EXT_NONE);
    if (rc == 0)
        rc = opus_check_parse(codec, spf, 1, len_one, OPUS_EXT_BAD_LEN);

    pjmedia_codec_close(codec);

on_return:
    if (codec)
        pjmedia_codec_mgr_dealloc_codec(mgr, codec);
    if (pool)
        pj_pool_release(pool);
    pjmedia_codec_opus_deinit();
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
#endif  /* PJMEDIA_HAS_OPUS_CODEC */

#if HAS_ILBC_MODE_TEST
/* Open an iLBC codec with the given decoder and encoder fmtp modes */
static pj_status_t ilbc_open(pjmedia_codec_mgr *mgr,
                             const pjmedia_codec_info *info, pj_pool_t *pool,
                             const char *dec_mode, const char *enc_mode,
                             unsigned *frm_ptime)
{
    pjmedia_codec_param param;
    pjmedia_codec *codec;
    pj_status_t status;

    status = pjmedia_codec_mgr_get_default_param(mgr, info, &param);
    if (status != PJ_SUCCESS)
        return status;

    param.setting.dec_fmtp.cnt = 1;
    param.setting.dec_fmtp.param[0].name = pj_str("mode");
    param.setting.dec_fmtp.param[0].val = pj_str((char*)dec_mode);
    param.setting.enc_fmtp.cnt = 1;
    param.setting.enc_fmtp.param[0].name = pj_str("mode");
    param.setting.enc_fmtp.param[0].val = pj_str((char*)enc_mode);

    status = pjmedia_codec_mgr_alloc_codec(mgr, info, &codec);
    if (status != PJ_SUCCESS)
        return status;

    status = pjmedia_codec_init(codec, pool);
    if (status == PJ_SUCCESS) {
        status = pjmedia_codec_open(codec, &param);
        if (status == PJ_SUCCESS) {
            *frm_ptime = param.info.frm_ptime;
            pjmedia_codec_close(codec);
        }
    }
    pjmedia_codec_mgr_dealloc_codec(mgr, codec);

    return status;
}

/* A mode other than 20 or 30 in either fmtp must fail the open */
int codec_ilbc_mode_test(void)
{
    static const struct {
        const char  *dec_mode;
        const char  *enc_mode;
        pj_status_t  status;
        unsigned     frm_ptime;
    } cases[] = {
        { "20", "20", PJ_SUCCESS, 20 },
        { "20", "30", PJ_SUCCESS, 30 },
        { "30", "25", PJMEDIA_CODEC_EINMODE, 0 },
        { "30", "",   PJMEDIA_CODEC_EINMODE, 0 },
        { "25", "30", PJMEDIA_CODEC_EINMODE, 0 },
    };
    pj_str_t codec_id = pj_str("iLBC/8000");
    pjmedia_endpt *endpt;
    pjmedia_codec_mgr *mgr;
    const pjmedia_codec_info *info;
    pj_pool_t *pool = NULL;
    unsigned i, cnt = 1;
    int rc = 0;

    PJ_TEST_SUCCESS(pjmedia_endpt_create2(mem, NULL, 0, &endpt), NULL,
                    return -1);
    mgr = pjmedia_endpt_get_codec_mgr(endpt);
    PJ_TEST_SUCCESS(pjmedia_codec_ilbc_init(endpt, 30), NULL,
                    {rc = -2; goto on_return;});
    pool = pj_pool_create(mem, "ilbcmode", 1000, 1000, NULL);
    PJ_TEST_NOT_NULL(pool, NULL, {rc = -3; goto on_return;});
    PJ_TEST_SUCCESS(pjmedia_codec_mgr_find_codecs_by_id(mgr, &codec_id, &cnt,
                                                        &info, NULL),
                    NULL, {rc = -4; goto on_return;});

    for (i = 0; i < PJ_ARRAY_SIZE(cases) && rc == 0; ++i) {
        char desc[48];
        unsigned frm_ptime = 0;

        pj_ansi_snprintf(desc, sizeof(desc), "dec mode \"%s\", enc mode \"%s\"",
                         cases[i].dec_mode, cases[i].enc_mode);
        PJ_TEST_EQ(ilbc_open(mgr, info, pool, cases[i].dec_mode,
                             cases[i].enc_mode, &frm_ptime),
                   cases[i].status, desc, rc = -5);
        PJ_TEST_EQ(frm_ptime, cases[i].frm_ptime, desc, rc = -6);
    }

on_return:
    if (pool)
        pj_pool_release(pool);
    pjmedia_codec_ilbc_deinit();
    pjmedia_endpt_destroy2(endpt);
    return rc;
}
#endif  /* HAS_ILBC_MODE_TEST */
