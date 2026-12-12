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
#ifndef __PJMEDIA_DENORMAL_H__
#define __PJMEDIA_DENORMAL_H__

/*
 * Disable denormal (subnormal) floats in the calling thread, see
 * PJMEDIA_DISABLE_DENORMALS: set flush-to-zero in MXCSR on x86 and in
 * FPCR/FPSCR on ARM. Only this bit is changed and restored, the rest of
 * the register is left alone. A no-op on other platforms.
 */

#include <pj/types.h>

#if defined(__SSE__) || defined(_M_X64) || defined(_M_AMD64) || \
    (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#   include <xmmintrin.h>

typedef unsigned pjmedia_denormal_reg;

/* MXCSR flush-to-zero (bit 15). Not denormals-are-zero (bit 6): setting
 * it faults on CPUs without DAZ, e.g: Pentium III, and FTZ alone is
 * enough.
 */
#   define PJMEDIA_DENORMAL_BITS        0x8000U

PJ_INLINE(pjmedia_denormal_reg) pjmedia_denormal_get_reg(void)
{
    return _mm_getcsr();
}
PJ_INLINE(void) pjmedia_denormal_set_reg(pjmedia_denormal_reg reg)
{
    _mm_setcsr(reg);
}

#elif defined(__aarch64__) && defined(__GNUC__)
typedef pj_uint64_t pjmedia_denormal_reg;

/* FPCR flush-to-zero (bit 24) */
#   define PJMEDIA_DENORMAL_BITS        (1U << 24)

PJ_INLINE(pjmedia_denormal_reg) pjmedia_denormal_get_reg(void)
{
    pjmedia_denormal_reg reg;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(reg));
    return reg;
}
PJ_INLINE(void) pjmedia_denormal_set_reg(pjmedia_denormal_reg reg)
{
    __asm__ __volatile__("msr fpcr, %0" : : "r"(reg));
}

#elif defined(__arm__) && defined(__GNUC__) && defined(__ARM_FP)
typedef pj_uint32_t pjmedia_denormal_reg;

/* FPSCR flush-to-zero (bit 24) */
#   define PJMEDIA_DENORMAL_BITS        (1U << 24)

PJ_INLINE(pjmedia_denormal_reg) pjmedia_denormal_get_reg(void)
{
    pjmedia_denormal_reg reg;
    __asm__ __volatile__("vmrs %0, fpscr" : "=r"(reg));
    return reg;
}
PJ_INLINE(void) pjmedia_denormal_set_reg(pjmedia_denormal_reg reg)
{
    __asm__ __volatile__("vmsr fpscr, %0" : : "r"(reg));
}

#else
typedef pj_uint32_t pjmedia_denormal_reg;

#   define PJMEDIA_DENORMAL_BITS        0U

PJ_INLINE(pjmedia_denormal_reg) pjmedia_denormal_get_reg(void)
{
    return 0;
}
PJ_INLINE(void) pjmedia_denormal_set_reg(pjmedia_denormal_reg reg)
{
    PJ_UNUSED_ARG(reg);
}
#endif

/* What pjmedia_denormal_restore() needs to undo pjmedia_denormal_disable() */
typedef struct pjmedia_denormal_state
{
    pj_bool_t               changed;
    pjmedia_denormal_reg    prev_bits;
} pjmedia_denormal_state;

/*
 * Disable denormals in the calling thread. Pass a state to restore the
 * previous mode later with pjmedia_denormal_restore(), or NULL to leave
 * denormals disabled, which is only right in a thread owned by pjmedia.
 * The register is written only if denormals are not disabled yet.
 */
PJ_INLINE(void) pjmedia_denormal_disable(pjmedia_denormal_state *state)
{
    pjmedia_denormal_reg reg = pjmedia_denormal_get_reg();

    if (state)
        state->changed = PJ_FALSE;

    if ((reg & PJMEDIA_DENORMAL_BITS) != PJMEDIA_DENORMAL_BITS) {
        if (state) {
            state->prev_bits = reg & PJMEDIA_DENORMAL_BITS;
            state->changed = PJ_TRUE;
        }
        pjmedia_denormal_set_reg(reg | PJMEDIA_DENORMAL_BITS);
    }
}

/*
 * Restore the mode saved by pjmedia_denormal_disable(), if it changed it.
 */
PJ_INLINE(void) pjmedia_denormal_restore(const pjmedia_denormal_state *state)
{
    if (state->changed) {
        pjmedia_denormal_reg reg = pjmedia_denormal_get_reg();

        reg &= ~(pjmedia_denormal_reg)PJMEDIA_DENORMAL_BITS;
        pjmedia_denormal_set_reg(reg | state->prev_bits);
    }
}

#endif  /* __PJMEDIA_DENORMAL_H__ */
