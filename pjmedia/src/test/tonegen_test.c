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
#include <pjmedia/tonegen.h>
#include <pj/pool.h>
#include "test.h"

#define THIS_FILE "tonegen_test.c"

int tonegen_test(void)
{
    /* A DTMF 1 followed by silence, in three 20 ms frames. */
    const pjmedia_tone_desc tone = {697, 1209, 40, 20, 12000, 0};
    /* The whole tone is in the first half of a frame. */
    const pjmedia_tone_desc short_tone = {770, 1209, 10, 10, 12000, 0};
    pj_int16_t mono[160], stereo[320];
    /* 22050 Hz stereo, 10 ms: the port rounds the 440 samples to 439. The
     * freq2 of 0 is a single tone.
     */
    const pjmedia_tone_desc odd_tones[2] = {{770, 0, 100, 10, 12000, 0},
                                            {770, 1209, 100, 10, 12000, 0}};
    pj_int16_t odd[440];
    pjmedia_port *ports[2] = {NULL, NULL};
    pjmedia_frame frames[2] = {{0}, {0}};
    pj_pool_t *pool;
    pj_status_t status;
    unsigned i, ch, n;
    int rc = 0;

    pool = pj_pool_create(mem, "tonegen_test", 4000, 4000, NULL);
    PJ_TEST_NOT_NULL(pool, "pool", return -10);
    frames[0].buf = mono;
    frames[1].buf = stereo;
    for (i = 0; i < 2; ++i) {
        unsigned channels = i + 1;
        status = pjmedia_tonegen_create(pool, 8000, channels, 160 * channels,
                                        16, 0, &ports[i]);
        PJ_TEST_SUCCESS(status, "create", {rc = -20; goto cleanup;});
        status = pjmedia_tonegen_play(ports[i], 1, &tone, 0);
        PJ_TEST_SUCCESS(status, "play", {rc = -30; goto cleanup;});
    }

    for (n = 0; n < 3; ++n) {
        for (i = 0; i < 2; ++i) {
            frames[i].size = i == 0 ? sizeof(mono) : sizeof(stereo);
            status = pjmedia_port_get_frame(ports[i], &frames[i]);
            PJ_TEST_SUCCESS(status, "get frame", {rc = -40; goto cleanup;});
            PJ_TEST_EQ(frames[i].type, PJMEDIA_FRAME_TYPE_AUDIO, "frame",
                       {rc = -41; goto cleanup;});
        }
        for (i = 0; i < PJ_ARRAY_SIZE(mono); ++i) {
            for (ch = 0; ch < 2; ++ch) {
                PJ_TEST_EQ(stereo[2*i + ch], mono[i], "stereo tone",
                           {rc = -50; goto cleanup;});
            }
        }
    }

    /* The short tone must be faded out too. */
    status = pjmedia_tonegen_play(ports[0], 1, &short_tone, 0);
    PJ_TEST_SUCCESS(status, "play short", {rc = -60; goto cleanup;});
    frames[0].size = sizeof(mono);
    status = pjmedia_port_get_frame(ports[0], &frames[0]);
    PJ_TEST_SUCCESS(status, "get short", {rc = -61; goto cleanup;});
    PJ_TEST_EQ(frames[0].type, PJMEDIA_FRAME_TYPE_AUDIO, "short frame",
               {rc = -62; goto cleanup;});
#if PJMEDIA_TONEGEN_FADE_OUT_TIME > 0
    /* Rounding leaves a gain below 80/65536 on the last of 80 samples. */
    PJ_TEST_TRUE(mono[79] >= -40 && mono[79] <= 40, "fade out",
                 {rc = -63; goto cleanup;});
#endif

    /* An odd number of stereo samples must not be exceeded. */
    pjmedia_port_destroy(ports[1]);
    ports[1] = NULL;
    status = pjmedia_tonegen_create(pool, 22050, 2, 440, 16, 0, &ports[1]);
    PJ_TEST_SUCCESS(status, "create odd", {rc = -70; goto cleanup;});
    PJ_TEST_EQ(PJMEDIA_PIA_SPF(&ports[1]->info), 439, "odd samples",
               {rc = -71; goto cleanup;});
    for (i = 0; i < 2; ++i) {
        pjmedia_tonegen_stop(ports[1]);
        status = pjmedia_tonegen_play(ports[1], 1, &odd_tones[i], 0);
        PJ_TEST_SUCCESS(status, "play odd", {rc = -72; goto cleanup;});
        for (n = 0; n < 3; ++n) {
            odd[439] = 0x5A5A;
            frames[1].buf = odd;
            frames[1].size = 439 * sizeof(odd[0]);
            status = pjmedia_port_get_frame(ports[1], &frames[1]);
            PJ_TEST_SUCCESS(status, "get odd", {rc = -73; goto cleanup;});
            PJ_TEST_EQ(frames[1].type, PJMEDIA_FRAME_TYPE_AUDIO, "odd frame",
                       {rc = -74; goto cleanup;});
            PJ_TEST_EQ(odd[439], 0x5A5A, "frame overrun",
                       {rc = -75; goto cleanup;});
        }
    }

cleanup:
    for (i = 0; i < 2; ++i) {
        if (ports[i])
            pjmedia_port_destroy(ports[i]);
    }
    pj_pool_release(pool);
    return rc;
}
