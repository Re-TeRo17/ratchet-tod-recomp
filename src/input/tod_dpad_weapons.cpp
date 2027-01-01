/*
 * tod_dpad_weapons.cpp -- D-pad left / right = previous / next weapon of the quick select wheel.
 *
 * OFF by default: TOD_DPAD_WEAPONS=1. Gameplay only (not pause, not quick select, not in-engine cutscene).
 * The equip goes through the cheat queue ("equip=N", tod_cheat.cpp), so func_002890D8 runs on the guest
 * thread. The D-pad bits still reach the game.
 *
 * Guest facts:
 *   D = [hero object + 0x1A68]; +slot*20+0x10 u8 owned; +0x42C equipped slot;
 *   +0x284 + i*4, i = 0..23: wheel slot ids, -1 = empty (writer: func_001E26C0).
 */
#include "ppu_recomp.h"        /* vm_read* */
#include "win32_compat.h"      /* GetTickCount64 */
#include "cellPad.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>

extern "C" uint32_t tod_hero_object(void);               /* tod_cheat.cpp: 0 without a valid hero */
extern "C" void tod_cheat_arm(void);                    /* tod_cheat.cpp: starts the search for the hero */
extern "C" void tod_cheat_enqueue(const char* cmds);     /* tod_cheat.cpp: runs on the guest thread */

namespace {
const uint32_t kModeWord  = 0x10731D00u;           /* 0 play, 2 pause menu or weapon wheel */
const uint32_t kCinematic = 0x101B88E0u + 0x74u;   /* 1 while an in-engine cutscene plays */
const int kSlots = 31;                             /* weapon slots 0..30 */
const int kWheel = 24;
const uint64_t kPendingMs = 500;                   /* +0x42C may still hold the old slot this long */
}

namespace {
const uint32_t kDpadLR = CELL_PAD_CTRL_LEFT | CELL_PAD_CTRL_RIGHT;
std::atomic<uint32_t> s_held{0};
}

/* The settings page or the free camera owns the input: a direction still held when it closes is not a new press. */
extern "C" void tod_dpad_weapons_hold(void) { s_held = kDpadLR; }

/* Called by host_input() on every pad poll with all the buttons held (keyboard, script and real pad). */
extern "C" void tod_dpad_weapons_poll(uint32_t buttons)
{
    char e[8] = "";                       /* each time, from the process environment: the menu changes it on another thread */
    const DWORD len = GetEnvironmentVariableA("TOD_DPAD_WEAPONS", e, sizeof e);
    if (len != 1 || e[0] != '1') { s_held = kDpadLR; return; }
    const uint32_t held = buttons & kDpadLR;
    const uint32_t press = held & ~s_held.exchange(held);   /* tracked also outside gameplay: no stale edge */
    if (press != CELL_PAD_CTRL_LEFT && press != CELL_PAD_CTRL_RIGHT) return;

    const uint32_t obj = tod_hero_object();
    if (!obj) tod_cheat_arm();
    if (!obj || vm_read32(kModeWord) || vm_read32(kCinematic)) return;
    const uint32_t data = vm_read32(obj + 0x1A68);
    if (data < 0x10000u || data >= 0xF0000000u) return;
    int cur = (int)vm_read32(data + 0x42C);
    if (cur < 0 || cur >= kSlots) return;   /* no weapon in hand (Clank, vehicles) */

    static int s_asked = -1;
    static uint64_t s_asked_at = 0;
    const uint64_t now = GetTickCount64();
    if (s_asked >= 0 && now - s_asked_at < kPendingMs) cur = s_asked;   /* quick double press */

    int ids[kWheel], n = 0, pos = -1;
    for (int i = 0; i < kWheel; i++) {
        const int id = (int)vm_read32(data + 0x284 + (uint32_t)i * 4);
        if (id < 0 || id >= kSlots || !vm_read8(data + (uint32_t)id * 20 + 0x10)) continue;
        if (id == cur) pos = n;
        ids[n++] = id;
    }
    if (!n) return;
    const bool right = press == CELL_PAD_CTRL_RIGHT;
    const int next = pos < 0 ? (right ? 0 : n - 1) : (pos + (right ? 1 : n - 1)) % n;
    if (ids[next] == cur) return;
    s_asked = ids[next];
    s_asked_at = now;

    fprintf(stderr, "[dpadwpn] %s: slot %d -> %d (wheel:", right ? "right" : "left", cur, ids[next]);
    for (int i = 0; i < n; i++) fprintf(stderr, " %d", ids[i]);
    fprintf(stderr, ")\n");
    char cmd[16];
    snprintf(cmd, sizeof cmd, "equip=%d", ids[next]);
    tod_cheat_enqueue(cmd);
}
