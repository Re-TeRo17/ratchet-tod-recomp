/*
 * tod_zurkon.cpp (11/11, user) -- game option "Mr. Zurkon as a weapon" (TOD_ZURKON_WEAPON=1, OPZIONI DI GIOCO row).
 *
 * Mr. Zurkon (WPN 16) is a device: its type descriptor (func_00462F38(16)) has [+0x18] & 3 == 2 and its data block
 * ([desc+0x48], 14 per-level tables of 0x50 bytes, entry n = level n) has one level ([blk+0x460] = 0). With the option on,
 * tod_zurkon_poll (every pad poll, guest thread, see tod_dualsense.cpp) makes it a weapon, as the test cheats wflags / wlevels
 * did (WIKI 30 "LIVELLI DELLE ARMI"):
 *   - [+0x18] low bits 0 (weapon): it gains XP and levels like the others (max level min(4, [blk+0x460]));
 *   - levels 1..4 filled from level 0, XP thresholds (+0x230) of the Combuster / grenade, [blk+0x460] = 4;
 *   - damage (+0x000): the device value x kDamage, then x1.15 per level like the grenade / Predator;
 *   - shop: get_item_cost (func_002D2028) reads [blk+0x6A8] for a weapon (0 for Zurkon) and [blk+0x6AC] for a device;
 *     for a weapon +0x6AC is the price of one round of ammo (func_002D1FD0). So +0x6A8 gets the device price (5000) and
 *     +0x6AC gets kAmmoPrice;
 *   - the models in the type descriptor stay (+0x04 / +0x0C = 0x4A, the egg, held in the hand); the robot 0x4B is set only
 *     in the upgrade screen's state (tod_zurkon_film).
 * Checked once a second (the descriptor is looked up again each time), so whatever reloads it is caught.
 * With the option off the saved original words are written back. A save where Zurkon already has a level keeps it: the
 * device block has only entry 0 (the others are 0: no damage, no ammo), so entries 1..4 are filled with copies of it, and
 * turning the option on again restores the progress. Nothing is touched when slot 16 has no level.
 * 22/12 (user), only while the option is on:
 *   - raritanium mods (kMods): the game's list at [blk+0x464], 24-byte records, count [blk+0x6A4] (readers func_002D1DD8
 *     type, func_002D1D60 value, func_002D1E50 cost, func_00466000 sum; bought = bit of the slot's u32 +0xC, func_00465AA8).
 *     Option off: count 0 and records zeroed, the bought bits stay in the save and are read by nobody;
 *   - V5: one egg deploys two robots (func_0035BC10, the egg's "spawn class 0x4B"; needs TOD_ZURKON_DEPLOY_HOOK, CMake);
 *   - selecting him (wheel, D-pad; not the pause nor a checkpoint) throws him, and while a robot is out the fire button is dropped (tod_zurkon_pad_filter).
 * TOD_ZURKON_LOG=1 logs deploys, selections and robot losses.
 * The menus (ARMI / DISPOSITIVI) are handled by the pause hook in tod_settings_menu.cpp (kZurkonHook), which asks
 * tod_zurkon_on().
 */
#include "ppu_recomp.h"
#include "win32_compat.h"      /* GetEnvironmentVariableA */
#include "cellPad.h"            /* CELL_PAD_CTRL_R1 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>

void func_00462F38(ppu_context* ctx);
extern "C" uint64_t tod_gcall(void (*fn)(ppu_context*), uint64_t a0, uint64_t a1);   /* tod_cheat.cpp */
extern "C" uint32_t tod_hero_entity(void);                                           /* tod_cheat.cpp */
extern "C" int tod_guest_ok(void);                                                   /* tod_cheat.cpp */
extern "C" uint32_t tod_hero_object(void);                                           /* tod_cheat.cpp */
extern "C" uint32_t g_tod_last_spawn;            /* combat_log.cpp: the last moby func_0068F0A8 made */
#ifdef TOD_ZURKON_DEPLOY_HOOK
void func_0035BC10_lifted(ppu_context* ctx);     /* tod_lift_rename, CMakeLists.txt */
void func_0035A0C8_lifted(ppu_context* ctx);
#endif

namespace {

bool gp(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
const uint32_t kZurkon = 16, kRobot = 0x4B, kLevels = 4;
const uint32_t kG_slot = 0x89F1B8;   /* -> player's weapon slots, 20 bytes each, +0x11 = level (0 = V1); as tod_cheat.cpp */
/* Ammo price per round (user, 29/12): it was 250, the dearest of the weapons with 4 rounds. */
const uint32_t kAmmoPrice = 1250;
/* Damage factor on the device's value. To be lowered together with the limit on simultaneous Zurkons (still in place):
 * lower now would only make the one Zurkon weaker. */
const float kDamage = 1.0f;

struct Saved { bool haveDesc, haveBlk; uint32_t desc, flags, top, price, ammo, dmg; } s_orig;
int s_applied = 0;   /* 1 while the descriptor is ours */

float f32(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
uint32_t w32(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }

/* Raritanium mods. Types = the game's MOD_* (1 START, 2 DAMAGE, 4 AOE, 6 RANGE, 9 AMMO). Only stats the robot's code or the
 * ammo code reads: damage (0046C5C0) and area (0046B240) from func_0035B268, range (0046A938) from func_003588A0, max ammo.
 * pct 1 = value is a fraction of the base, 0 = added to it; name / desc are the game's own text ids. The order matches the
 * grid layout (the grenade's shape, cells 1..10, 0 = start). */
struct Mod { uint32_t type, pct; float value; uint32_t cost, name, desc; };
const Mod kMods[] = {
    { 1, 0, 0.00f,   0,   0,   0 },
    { 2, 1, 0.05f, 150, 274, 276 }, { 9, 0, 1.0f, 200, 271, 273 }, { 6, 0, 2.0f, 150, 289, 291 },
    { 2, 1, 0.05f, 150, 274, 276 }, { 9, 0, 1.0f, 200, 271, 273 }, { 4, 1, 0.15f, 300, 268, 270 },
    { 2, 1, 0.10f, 300, 274, 276 }, { 6, 0, 2.0f, 150, 289, 291 },
    { 9, 0, 1.0f, 250, 271, 273 }, { 2, 1, 0.10f, 350, 274, 276 },
};
const uint32_t kModCount = sizeof kMods / sizeof kMods[0], kModList = 0x464, kModNum = 0x6A4;
bool s_mods = false;   /* the records in the block are ours (the device's were all 0, dump wm1) */

void write_mods(uint32_t b, bool on)
{
    if (on && !s_mods && vm_read32(b + kModNum) != 0) return;   /* the block has a list of its own: leave it */
    if (!on && !s_mods) return;
    for (uint32_t i = 0; i < kModCount; i++) {
        const Mod& m = kMods[i];
        const uint32_t w[6] = { m.type, m.pct, w32(m.value), m.cost, m.name, m.desc };
        for (uint32_t k = 0; k < 6; k++) vm_write32(b + kModList + i * 24 + k * 4, on ? w[k] : 0);
    }
    vm_write32(b + kModNum, on ? kModCount : 0);
    s_mods = on;
}

bool zlog()
{
    static const bool on = [] { char e[8] = ""; GetEnvironmentVariableA("TOD_ZURKON_LOG", e, sizeof e); return e[0] == '1'; }();
    return on;
}

/* Milliseconds of play: advanced by pad_state only outside pause, wheel, cutscenes and loading, so a pause does not eat the
 * time of an egg in flight. */
ULONGLONG s_play;
/* The robots our egg deployed (two at V5). Alive = the moby record still holds the same class (+0x50 half word = class, 0xFFFF
 * when free, WIKI 02; +0x54 class pointer), for at most kBotMax ms: a record left behind by a level change must not stop the
 * fire button for good. */
struct Bot { uint32_t m, w50, cls; ULONGLONG until; };
Bot s_bot[2];
const ULONGLONG kBotMax = 90000, kEggMax = 8000, kFiredMax = 4000;
ULONGLONG s_fired_until;   /* a press with unlimited ammo; cleared when the egg hatches */
ULONGLONG s_egg_until;   /* an egg is in flight: counts as active; cleared when it hatches */

void bot_note(int i, uint32_t m)
{
    s_bot[i] = Bot{ 0, 0, 0, 0 };
    if (gp(m)) s_bot[i] = Bot{ m, vm_read32(m + 0x50) >> 16, vm_read32(m + 0x54), s_play + kBotMax };
}

/* Is this moby the robot? Its +0x50 half word is the level's class index; the level's map (global id -> index, the one
 * func_006511D0 reads) says which index 0x4B has here. func_0035BC10 can make class 0xC3 instead, and the last moby made
 * can be something else. */
bool is_robot(uint32_t m)
{
    const uint32_t p = vm_read32(0x8AFE5Cu - 0x62F4u), M = gp(p) ? vm_read32(p) : 0, mt = gp(M) ? vm_read32(M + 8) : 0;
    if (!gp(m) || !gp(mt)) return false;
    const uint32_t want = vm_read32(mt + kRobot * 4) & 0xFFFFu, got = vm_read32(m + 0x50) >> 16;
    if (want != got) fprintf(stderr, "[zurkon] hatched class %u, the robot is %u: not counted\n", got, want);
    return want == got;
}

bool bot_active()
{
    bool any = false;
    for (Bot& r : s_bot) {
        if (!r.m) continue;
        if (s_play < r.until && vm_read32(r.m + 0x50) >> 16 == r.w50 && vm_read32(r.m + 0x54) == r.cls) { any = true; continue; }
        if (zlog()) fprintf(stderr, "[zurkon] robot %08X gone: class %04X -> %04X%s\n", r.m, r.w50, vm_read32(r.m + 0x50) >> 16,
                            s_play < r.until ? "" : " (time limit)");
        r.m = 0;
    }
    return any;
}

bool s_filled[14][kLevels + 1];   /* the table words fill_levels wrote: all were 0, revert() puts the 0 back */

/* Entries 1..4 of the 14 per-level tables that are still empty get a value from entry 0 (XP table: the thresholds, only as a
 * weapon). */
void fill_levels(uint32_t b, bool xp)
{
    static const float thr[kLevels] = { 1000, 2200, 3640, 5370 };   /* Combuster / grenade XP to reach level n */
    for (uint32_t f = 0; f < 0x460; f += 0x50)
        for (uint32_t n = 1; n <= kLevels; n++) {
            const uint32_t at = b + f + n * 4;
            if (vm_read32(at) || (!xp && f == 0x230)) continue;
            const uint32_t v = (xp && f == 0x230) ? w32(thr[n - 1]) : vm_read32(b + f);
            if (v) { vm_write32(at, v); s_filled[f / 0x50][n] = true; }
        }
}

void apply(uint32_t d, uint32_t b)
{
    /* originals: taken while the words are still the game's own */
    if (!s_orig.haveDesc || (vm_read32(d + 0x18) & 3u)) { s_orig.haveDesc = true; s_orig.desc = d; s_orig.flags = vm_read32(d + 0x18); }
    if (!s_orig.haveBlk || vm_read32(b + 0x460) != kLevels) {
        s_orig.haveBlk = true;
        s_orig.top = vm_read32(b + 0x460);
        s_orig.price = vm_read32(b + 0x6A8);
        s_orig.ammo = vm_read32(b + 0x6AC);
        s_orig.dmg = vm_read32(b);
    }
    fill_levels(b, true);
    float dmg = f32(s_orig.dmg) * kDamage;   /* always from the original: a second apply does not scale twice */
    for (uint32_t n = 0; n <= kLevels; n++, dmg *= 1.15f) vm_write32(b + n * 4, w32(dmg));
    vm_write32(b + 0x460, kLevels);
    vm_write32(b + 0x6A8, s_orig.price ? s_orig.price : s_orig.ammo);
    vm_write32(b + 0x6AC, kAmmoPrice);
    vm_write32(d + 0x18, vm_read32(d + 0x18) & ~3u);
    write_mods(b, true);
    s_applied = 1;
    fprintf(stderr, "[zurkon] weapon on: desc %08X blk %08X levels %u price %u ammo %u damage %.1f\n", d, b, kLevels,
            vm_read32(b + 0x6A8), kAmmoPrice, f32(vm_read32(b)));
}

void revert(uint32_t d, uint32_t b)
{
    if (s_orig.haveDesc && s_orig.desc == d) vm_write32(d + 0x18, s_orig.flags);
    else vm_write32(d + 0x18, (vm_read32(d + 0x18) & ~3u) | 2u);   /* not seen before: back to a device at least */
    if (s_orig.haveBlk) {
        vm_write32(b + 0x460, s_orig.top);
        vm_write32(b + 0x6A8, s_orig.price);
        vm_write32(b + 0x6AC, s_orig.ammo);
        vm_write32(b, s_orig.dmg);
    }
    write_mods(b, false);
    for (uint32_t t = 0; t < 14; t++)
        for (uint32_t n = 1; n <= kLevels; n++)
            if (s_filled[t][n]) { vm_write32(b + t * 0x50 + n * 4, 0); s_filled[t][n] = false; }
    s_applied = 0;
    fprintf(stderr, "[zurkon] weapon off: desc %08X back to a device\n", d);
}

/* Zurkon's level in the player's slots (> 0 only if it was levelled as a weapon). */
uint32_t slot_level()
{
    const uint32_t g = vm_read32(kG_slot);
    return gp(g) ? vm_read8(g + kZurkon * 20 + 0x11) : 0;
}

std::atomic<bool> s_no_menu{false};   /* the menu hooks are not installed: he would be a weapon nobody can pick */

int option_on()
{
    if (s_no_menu.load(std::memory_order_relaxed)) return 0;
    static int v = 0, n = 0;
    if (n-- <= 0) {
        n = 30;
        char e[8] = "";
        GetEnvironmentVariableA("TOD_ZURKON_WEAPON", e, sizeof e);
        v = e[0] == '1' ? 1 : 0;
    }
    return v;
}

/* ARMI experience bar. get_weapon_progress (func_00465D98) is (xp - thr[L]) / (thr[L+1] - thr[L]), not limited: XP the slot
 * holds beyond the next threshold (a device never levels up) draws a bar as long as the screen. Keep it just under. */
void clamp_xp(uint32_t b)
{
    const uint32_t g = vm_read32(kG_slot);
    if (!gp(g)) return;
    const uint32_t slot = g + kZurkon * 20, lvl = vm_read8(slot + 0x11);
    if (lvl >= kLevels) return;
    const float xp = f32(vm_read32(slot + 4)), next = f32(vm_read32(b + 0x230 + (lvl + 1) * 4));
    if (next <= 0.f || !(xp >= next)) return;
    fprintf(stderr, "[zurkon] xp %.1f at level %u is past the next threshold %.0f: set to %.0f\n", xp, lvl + 1, next, next - 1.f);
    vm_write32(slot + 4, w32(next - 1.f));
}

/* Selection -> throw, and the fire guard. State from the last pad poll, used by tod_zurkon_pad_filter. */
bool s_block, s_press;
unsigned s_pad;          /* port 0's buttons at the last host poll, as the player holds them */

/* TOD_ZURKON_TEST=1: an equip made by a script (hero_equip) counts as the player's choice. */
bool any_equip()
{
    static const bool on = [] { char e[8] = ""; GetEnvironmentVariableA("TOD_ZURKON_TEST", e, sizeof e); return e[0] == '1'; }();
    return on;
}

/* The game's own infinite-ammo flag, [[0x8993A0]] (tod_cheat.cpp): only then a throw leaves the count as it was. */
bool endless_ammo()
{
    const uint32_t p = vm_read32(0x8993A0u);
    return gp(p) && vm_read32(p) == 1;
}

void pad_state()
{
    static int s_cur = -1, s_old = -1, s_tries = 0;
    static float s_ammo = 0.f;
    static ULONGLONG s_next = 0, s_press_until = 0, s_user_until = 0, s_last = 0, s_held = 0, s_tri_at = 0, s_auto_end = 0;
    static bool s_menu = false, s_wheel = false;
    static uint32_t s_inv = 0;
    s_block = s_press = false;
    if (!option_on()) { s_tries = 0; s_cur = -1; return; }
    const uint32_t obj = tod_hero_object();
    const uint32_t inv = obj ? vm_read32(obj + 0x1A68) : 0;
    if (!gp(inv)) { s_inv = 0; return; }   /* loading */
    if (inv != s_inv) {   /* another level or a new hero: nothing of the old one counts */
        s_inv = inv; s_cur = -1; s_tries = 0; s_egg_until = s_fired_until = s_user_until = s_press_until = s_held = s_auto_end = 0;
        s_bot[0] = s_bot[1] = Bot{ 0, 0, 0, 0 };
    }
    const ULONGLONG real = GetTickCount64(), dt = real - s_last;
    s_last = real;
    if (s_pad & CELL_PAD_CTRL_TRIANGLE) s_tri_at = real;
    if (vm_read32(0x101B88E0u + 0x74u)) return;   /* cutscene (tod_dualsense.cpp) */
    /* An equip right after the weapon wheel is the player's; after the pause it can be the one of "restart from checkpoint".
     * Both set the same word: the wheel is the one that opens with Triangle held. */
    if (vm_read32(0x10731D00u)) {
        if (!s_menu) { s_menu = true; s_wheel = s_tri_at && real - s_tri_at < 300; }
        s_user_until = s_wheel ? s_play + 1500 : 0;
        if (!s_wheel) { s_cur = -1; s_tries = 0; s_press_until = s_held = s_auto_end = 0; }   /* a restart may follow: no throw left waiting, and its ammo count is not a throw */
        return;
    }
    s_menu = false;
    if (f32(vm_read32(obj + 0x1788)) > 0.f && !(f32(vm_read32(obj + 0x1784)) > 0.f)) { s_user_until = s_press_until = s_fired_until = s_held = s_auto_end = 0; s_cur = -1; s_tries = 0; return; }   /* dead: the equip of the restart is not the player's */
    s_play += dt < 100 ? dt : 100;
    const ULONGLONG now = s_play;
    if (s_pad & (CELL_PAD_CTRL_TRIANGLE | CELL_PAD_CTRL_UP | CELL_PAD_CTRL_DOWN | CELL_PAD_CTRL_LEFT | CELL_PAD_CTRL_RIGHT))
        s_user_until = now + 1500;
    const int cur = (int)vm_read32(inv + 0x42C), old = (int)vm_read32(inv + 0x430);   /* equipped, the one before */
    const float ammo = f32(vm_read32(inv + kZurkon * 20 + 8));
    const bool bot = bot_active();
    if (cur == (int)kZurkon) {
        if (s_cur == (int)kZurkon && ammo < s_ammo - 0.4f) { s_egg_until = now + kEggMax; s_tries = 0; }   /* thrown */
        /* selected by the player (not by a checkpoint or a vehicle): now equipped, or equipped again (every equip moves +0x42C
         * into +0x430) */
        const bool picked = s_cur >= 0 && (s_cur != (int)kZurkon || (old == (int)kZurkon && s_old != (int)kZurkon));
        if (picked && (now < s_user_until || any_equip()) && !bot && now >= s_egg_until) {
            s_tries = 2; s_next = now + 400;   /* after the draw animation */
            if (zlog()) fprintf(stderr, "[zurkon] selected (ammo %.0f)\n", ammo);
        }
    } else s_tries = 0;
    s_cur = cur; s_old = old; s_ammo = ammo;
    if (cur != (int)kZurkon) { s_press_until = s_held = s_auto_end = 0; return; }
    if (bot || now < s_egg_until) { s_block = true; s_tries = 0; return; }
    /* With unlimited ammo the count does not drop: a press shuts the fire button for a moment, until the egg has hatched. */
    if (now < s_fired_until) { s_block = true; s_held = 0; return; }
    if (!endless_ammo()) s_held = s_auto_end = 0;   /* the count tells: a refused press must not shut the button */
    else if (s_auto_end && now >= s_auto_end) { s_auto_end = 0; s_fired_until = now + kFiredMax; }
    else if (s_pad & CELL_PAD_CTRL_R1) { if (!s_held) s_held = now; if (now - s_held > 250) { s_fired_until = now + kFiredMax; s_held = 0; } }
    else if (s_held) { s_fired_until = now + kFiredMax; s_held = 0; }
    /* The throw is the game's own fire press, so swimming, vehicles etc. are refused by the game. Retried once. */
    if (s_tries > 0 && now >= s_next && ammo >= 1.f) { s_tries = endless_ammo() ? 0 : s_tries - 1;   /* endless: nothing says the egg left, a retry could throw a second */
        s_press_until = s_auto_end = now + 120; s_next = now + 2500; }
    s_press = now < s_press_until;
}

} // namespace

/* cellPad.c calls this with port 0's merged buttons (real pad + keyboard) after every host poll. */
extern "C" unsigned tod_zurkon_pad_filter(unsigned buttons)
{
    s_pad = buttons;
    if (s_block) return buttons & ~(unsigned)CELL_PAD_CTRL_R1;
    return s_press ? buttons | CELL_PAD_CTRL_R1 : buttons;
}

#ifdef TOD_ZURKON_DEPLOY_HOOK
/* func_0035BC10(r3 = the egg's update object): the egg hatches, it spawns class 0x4B at the egg's moby ([r3+0x14] +0x30).
 * At V5 it runs twice, the second time with the egg moved 1.5 aside; the round was spent once, at the throw. */
void func_0035BC10(ppu_context* ctx)
{
    const uint64_t egg = ctx->gpr[3], lr = ctx->lr;
    if (!option_on()) { func_0035BC10_lifted(ctx); return; }
    g_tod_last_spawn = 0;
    func_0035BC10_lifted(ctx);
    bot_note(0, is_robot(g_tod_last_spawn) ? g_tod_last_spawn : 0);
    s_bot[1] = Bot{ 0, 0, 0, 0 };
    if (zlog() && s_egg_until > s_play) fprintf(stderr, "[zurkon] egg hatched %llu ms after the throw\n", (unsigned long long)(s_play + kEggMax - s_egg_until));
    s_egg_until = s_fired_until = 0;
    const uint32_t mb = gp((uint32_t)egg) ? vm_read32((uint32_t)egg + 0x14) : 0;
    if (slot_level() >= kLevels && s_bot[0].m && gp(mb)) {
        const uint32_t x = vm_read32(mb + 0x30);
        vm_write32(mb + 0x30, w32(f32(x) + 1.5f));
        ctx->gpr[3] = egg; ctx->lr = lr;
        g_tod_last_spawn = 0;
        func_0035BC10_lifted(ctx);
        bot_note(1, is_robot(g_tod_last_spawn) ? g_tod_last_spawn : 0);
        vm_write32(mb + 0x30, x);
    }
    if (zlog()) fprintf(stderr, "[zurkon] deploy: level %u robots %08X %08X\n", slot_level() + 1, s_bot[0].m, s_bot[1].m);
}

/* func_0035A0C8(r3 = the robot's update object, +0x14 = its moby): the game allows one robot. Each new one writes its moby's
 * handle (moby +0x64) in the word +8 of the block at TOC + 0x18B8, and a robot that is not the one written there
 * leaves. While one of our robots updates, that word names it; then the game's own value goes back. */
void func_0035A0C8(ppu_context* ctx)
{
    const uint32_t obj = (uint32_t)ctx->gpr[3], m = gp(obj) && (s_bot[0].m || s_bot[1].m) ? vm_read32(obj + 0x14) : 0;
    const bool ours = m && option_on() && (m == s_bot[0].m || m == s_bot[1].m);
    const uint32_t blk = ours ? vm_read32((uint32_t)ctx->gpr[2] + 0x18B8u) : 0;   /* r2 = this code's own TOC */
    const uint32_t was = ours && zlog() ? vm_read32(obj + 0x104) : 0, toc = (uint32_t)ctx->gpr[2];
    if (!gp(blk)) { func_0035A0C8_lifted(ctx); return; }
    const uint32_t game = vm_read32(blk + 8), own = vm_read32(m + 0x64);
    vm_write32(blk + 8, own);
    func_0035A0C8_lifted(ctx);
    if (vm_read32(blk + 8) == own) vm_write32(blk + 8, game);
    if (zlog() && vm_read32(obj + 0x104) != was)
        fprintf(stderr, "[zurkon] robot %08X state %u -> %u (toc %08X, word %08X, its handle %08X, age %.1f)\n", m, was, vm_read32(obj + 0x104), toc, game, own, f32(vm_read32(obj + 0x60)));
}
#endif

extern "C" void tod_zurkon_no_menu(void)
{
    if (option_on()) fprintf(stderr, "[zurkon] weapon option ignored: the PC menu hooks are not installed\n");
    s_no_menu = true;
}

/* 1 when the option is on (the pause menu hook asks through the bridge, op 25) */
extern "C" int tod_zurkon_on(void) { return option_on(); }

/* The ARMI page has no picture for him: its script says every frame that the page is up and whether the cursor is on his cell,
 * the overlay draws the icon there (zurkon_icon_draw). Game thread -> window thread. */
static std::atomic<uint64_t> s_icon_ping{0};
static std::atomic<int> s_icon_sel{0};
extern "C" void tod_zurkon_icon_ping(int sel) { s_icon_sel = sel; s_icon_ping = GetTickCount64(); }
extern "C" int tod_zurkon_icon_state(int* sel)
{
    if (GetTickCount64() - s_icon_ping > 150 || !option_on()) return 0;
    const uint32_t slots = vm_read32(kG_slot);
    if (!gp(slots) || !vm_read8(slots + kZurkon * 20 + 0x10)) return 0;
    *sel = s_icon_sel;
    return 1;
}

/* For combat_log.cpp's hook of func_00488430, after the game has filled the upgrade screen's state S (+0 weapon id,
 * +0xC / +0x10 old / new model): Zurkon's screen shows the robot, the descriptor keeps the egg. */
extern "C" void tod_zurkon_film(uint32_t S)
{
    if (!option_on() || !gp(S) || vm_read32(S) != kZurkon) return;
    vm_write32(S + 0x0C, kRobot);
    vm_write32(S + 0x10, kRobot);
}

extern "C" void tod_zurkon_poll(void)
{
    pad_state();
    static int tick = 0;
    if (++tick < 60) return;   /* about once a second */
    tick = 0;
    const int on = option_on();
    if (!tod_guest_ok() || !tod_hero_entity()) return;
    const bool keep = !on && slot_level() > 0;   /* option off, but the save has a level */
    if (!on && !s_applied && !keep) return;
    const uint32_t d = (uint32_t)tod_gcall(func_00462F38, kZurkon, 0);
    if (!gp(d)) return;
    const uint32_t b = vm_read32(d + 0x48);
    if (!gp(b)) return;
    const bool weapon = (vm_read32(d + 0x18) & 3u) == 0;
    if (on) {
        if (!weapon || vm_read32(b + 0x460) != kLevels || vm_read32(b + 0x6AC) != kAmmoPrice ||
            vm_read32(b + kModNum) == 0) apply(d, b);
        clamp_xp(b);
        return;
    }
    if (s_applied) revert(d, b);
    if (keep) fill_levels(b, false);
}
