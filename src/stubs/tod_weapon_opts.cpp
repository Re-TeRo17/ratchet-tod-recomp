/*
 * tod_weapon_opts.cpp -- two optional weapon tweaks, each off by default (OPZIONI DI GIOCO rows):
 *   TOD_BUZZ_BOOST=1   Buzz Blades (WPN 5): damage x1.5 and ammo 300 instead of 200.
 *   TOD_NANO_NOWAIT=1  Nano-Swarmers (WPN 12): no long wait between one swarm and the next.
 *
 * Both edit the weapon's data block ([desc+0x48], desc = func_00462F38(id); 14 tables of 0x50 bytes, entry n = level n,
 * levels 0..9 used):
 *   +0x000 damage (reader func_00466178, what get_weapon_power returns);
 *   +0x0F0 shots per second: the "ready to fire" test of the weapon classes (func_0046B520, func_0047EDF8) lets a shot go
 *          only when now - last shot > 1.0 / value (reader func_004661F0). The Nano-Swarmers have 0.2 = one swarm every 5 s;
 *   +0x280 ammo (reader func_004662A8).
 * The game applies the mods when it reads a table, so the words in memory are the file's ones: a word is written only when it
 * holds the known original (option on) or our value (option switched off again). Nothing else is ever touched, which makes
 * this safe to repeat; polling once a second also catches a block that a level load has reloaded.
 * tod_weapon_opts_poll runs every pad poll on the guest thread (tod_dualsense.cpp).
 */
#include "ppu_recomp.h"
#include "win32_compat.h"      /* GetEnvironmentVariableA */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void func_00462F38(ppu_context* ctx);
extern "C" uint64_t tod_gcall(void (*fn)(ppu_context*), uint64_t a0, uint64_t a1);   /* tod_cheat.cpp */
extern "C" uint32_t tod_hero_entity(void);                                           /* tod_cheat.cpp */
extern "C" int tod_guest_ok(void);                                                   /* tod_cheat.cpp */

namespace {

bool gp(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }

const uint32_t kBuzz = 5, kNano = 12;
const uint32_t kDamage = 0x000, kRate = 0x0F0, kAmmo = 0x280;
const int kLevels = 10;

const float kBuzzDamageMul = 1.5f;
const float kBuzzAmmo = 300.0f;    /* original 200 */
const float kNanoRate = 2.0f;      /* swarms per second; original 0.2 */

/* The original words (dump of the game's data, 'wdesc' cheat). */
const uint32_t kBuzzDamageOrig[kLevels] = { 0x40900000, 0x40ACCCCD, 0x40CCCCCD, 0x40F66666, 0x4114CCCD,
                                            0x41B40000, 0x41EA6666, 0x42180000, 0x4245999A, 0x4280999A };
const uint32_t kBuzzAmmoOrig = 0x43480000;   /* 200 */
const uint32_t kNanoRateOrig = 0x3E4CCCCD;   /* 0.2 */

float f32(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
uint32_t w32(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }

/* Writes `to` over `from` only; returns 1 if it wrote. */
int swap_word(uint32_t at, uint32_t from, uint32_t to)
{
    if (vm_read32(at) != from) return 0;
    vm_write32(at, to);
    return 1;
}

int set_buzz(uint32_t blk, bool on)
{
    int n = 0;
    for (int i = 0; i < kLevels; i++) {
        const uint32_t dmg = kBuzzDamageOrig[i], boosted = w32(f32(dmg) * kBuzzDamageMul);
        n += swap_word(blk + kDamage + i * 4, on ? dmg : boosted, on ? boosted : dmg);
        const uint32_t ammo = w32(kBuzzAmmo);
        n += swap_word(blk + kAmmo + i * 4, on ? kBuzzAmmoOrig : ammo, on ? ammo : kBuzzAmmoOrig);
    }
    return n;
}

int set_nano(uint32_t blk, bool on)
{
    int n = 0;
    const uint32_t fast = w32(kNanoRate);
    for (int i = 0; i < kLevels; i++)
        n += swap_word(blk + kRate + i * 4, on ? kNanoRateOrig : fast, on ? fast : kNanoRateOrig);
    return n;
}

struct Opt {
    const char* env;
    uint32_t id;
    int (*set)(uint32_t blk, bool on);
    bool on;        /* the variable, as last read */
    bool applied;   /* true while the block may hold our values */
};
Opt s_opts[] = {
    { "TOD_BUZZ_BOOST", kBuzz, set_buzz, false, false },
    { "TOD_NANO_NOWAIT", kNano, set_nano, false, false },
};

} // namespace

extern "C" void tod_weapon_opts_poll(void)
{
    static int tick = 0;
    if (++tick < 60) return;   /* about once a second */
    tick = 0;
    for (Opt& o : s_opts) {
        char e[8] = "";   /* not getenv: the menu changes it from the window thread (see diff_lock.cpp) */
        GetEnvironmentVariableA(o.env, e, sizeof e);
        o.on = e[0] == '1';
        if (!o.on && !o.applied) continue;
        if (!tod_guest_ok() || !tod_hero_entity()) continue;
        const uint32_t d = (uint32_t)tod_gcall(func_00462F38, o.id, 0);
        if (!gp(d)) continue;
        const uint32_t b = vm_read32(d + 0x48);
        if (!gp(b)) continue;
        const int n = o.set(b, o.on);
        o.applied = o.on;
        if (n) fprintf(stderr, "[wpnopt] %s %s: weapon %u blk %08X, %d words written\n", o.env, o.on ? "on" : "off", o.id, b, n);
    }
}
