/*
 * tod_hero_state_log.cpp -- logs the hero state byte and the Cross presses (why do the gravity boots
 * block the double jump?).
 *
 * OFF by default: TOD_HERO_STATE_LOG=1. Read only. Sampled once per pad poll: a state shorter than a
 * poll is missed. Lines start with "[herostate]"; t = seconds from the first poll, f = present counter.
 *
 * Guest fact: u8 [hero object + 0x1C8D] is a state byte, but it stays 5 during a jump on the ground (run dp1, 22/12).
 *
 * TOD_HERO_STATE_LOG=2 also looks for the field that does follow the jump: every word of the hero object that held still for a
 * second before the first Cross press of a burst (presses less than 1.2 s apart: a double jump is one burst) and then changes
 * between two small numbers, or in one byte, in the 1.2 s after a press is logged ("[herostate] field"). Left out: floats,
 * the words below +0x1000 (a ring, one entry per frame) and a counter after two +1 steps (a reset is still logged).
 * The same presses on the ground and on a magnetic floor, compared, show where the two jumps part.
 */
#include "ppu_recomp.h"        /* vm_read8 */
#include "win32_compat.h"      /* GetTickCount64 */
#include "cellPad.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" uint32_t tod_hero_object(void);   /* src/input/tod_cheat.cpp: 0 without a valid hero */
extern "C" uint32_t g_rsx_engine_frame;      /* rsx_draw_engine.c: present counter */

namespace {
constexpr uint32_t kWords = 0x2400 / 4;   /* the object reaches at least +0x1C8D */
uint32_t s_val[kWords]; uint64_t s_when[kWords];
uint32_t s_scan_obj; uint64_t s_press, s_burst;
uint8_t s_steps[kWords];                  /* +1 steps of each word already logged since the last press */
constexpr uint32_t kRingEnd = 0x1000 / 4;
constexpr int kLinesPerPress = 400;

bool looks_float(uint32_t v) { const uint32_t e = (v >> 23) & 0xFF; return e >= 0x60 && e <= 0x9F; }   /* 2^-31 .. 2^32 */

void scan_fields(uint32_t obj, uint64_t now, bool pressed, double t)
{
    static int lines = 0;
    if (pressed) {
        if (!s_press || now - s_press >= 1200) s_burst = now;
        s_press = now; lines = 0; memset(s_steps, 0, sizeof s_steps);
    }
    const bool first = obj != s_scan_obj;
    s_scan_obj = obj;
    for (uint32_t i = 0; i < kWords; i++) {
        const uint32_t v = vm_read32(obj + i * 4);
        if (first) { s_val[i] = v; s_when[i] = now; continue; }
        if (v == s_val[i]) continue;
        /* still for a second before the burst, small on both sides (a state, a count, a flag; not a float or a pointer).
         * "again" counts from the burst, not from the last press: what moved in the first jump moves again in the second. */
        const bool recent = s_press && now - s_press < 1200;
        const bool was_still = recent && s_when[i] + 1000 < s_burst;
        const bool again = recent && s_when[i] >= s_burst;
        const uint32_t x = v ^ s_val[i];   /* or a byte state: only one byte of the word moves */
        const bool one_byte = !(x & ~0xFFu) || !(x & ~0xFF00u) || !(x & ~0xFF0000u) || !(x & ~0xFF000000u);
        const bool small = v < 0x400 && s_val[i] < 0x400;
        const bool is_float = looks_float(v) || looks_float(s_val[i]);
        const bool step = v == s_val[i] + 1;
        if (i >= kRingEnd && (was_still || again) && (small || (one_byte && !is_float)) && !(step && s_steps[i] >= 2)
            && lines < kLinesPerPress) {
            if (step) s_steps[i]++;
            lines++;
            fprintf(stderr, "[herostate] field +0x%04X %08X -> %08X at t=%.3f (%llu ms after the press)\n", i * 4, s_val[i], v, t,
                    (unsigned long long)(now - s_press));
        }
        s_val[i] = v; s_when[i] = now;
    }
}
}

/* Called by host_input() on every pad poll with all the buttons held (keyboard, script and real pad). */
extern "C" void tod_hero_state_log(uint32_t buttons)
{
    static const int on = [] { const char* e = getenv("TOD_HERO_STATE_LOG"); return e ? atoi(e) : 0; }();
    if (on <= 0) return;
    static const uint64_t t0 = GetTickCount64();
    static int s_state = -1;          /* -1: no hero */
    static bool s_cross = false;

    const uint32_t obj = tod_hero_object();
    const int state = obj ? (int)vm_read8(obj + 0x1C8D) : -1;
    const bool cross = (buttons & CELL_PAD_CTRL_CROSS) != 0;
    const double t = (double)(GetTickCount64() - t0) / 1000.0;
    if (state != s_state)
        fprintf(stderr, "[herostate] t=%.3f f=%u state %d -> %d\n", t, g_rsx_engine_frame, s_state, state);
    if (cross && !s_cross)
        fprintf(stderr, "[herostate] t=%.3f f=%u cross press, state %d\n", t, g_rsx_engine_frame, state);
    if (on > 1 && obj) scan_fields(obj, GetTickCount64(), cross && !s_cross, t);
    s_state = state;
    s_cross = cross;
}
