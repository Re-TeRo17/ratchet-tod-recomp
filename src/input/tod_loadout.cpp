#include "tod_loadout.h"
#include "ppu_recomp.h"
#include "win32_compat.h"      /* GetTickCount64 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <mutex>

extern "C" uint64_t tod_gcall(void (*fn)(ppu_context*), uint64_t a0, uint64_t a1);
extern "C" uint64_t tod_gcall4(void (*fn)(ppu_context*), uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
extern "C" uint64_t tod_gcall_toc(void (*fn)(ppu_context*), uint32_t toc, uint64_t a0, uint64_t a1);
extern "C" int tod_guest_ok(void);
extern "C" uint32_t tod_cheat_player_entity(void);
extern "C" uint32_t tod_ent_table(uint32_t* count);
extern "C" void tod_cheat_enqueue(const char* cmds);
extern "C" void cellSaveData_hold_writes(int on);     /* cellSaveData.c */
extern "C" unsigned cellSaveData_load_count(void);

namespace {

const uint32_t kTocMain   = 0x88FF38;
const uint32_t kRatchetVt = 0x0084A3F8;
const uint32_t kHealth    = 0x1780;      /* health component inside Ratchet's object: +4 current, +8 maximum */
const int      kArmors    = 5;
const int      kDevices   = 16;          /* ids from here on have one level */
const uint64_t kTickMs = 250, kWantMs = 2000, kResumeMs = 3000;

const char* const kName[LOADOUT_WEAPONS] = {
    NULL, "Combuster", "Fusion Grenade", "Shock Ravager", "Tornado Launcher", "Buzz Blades", "Predator Launcher",
    "Alpha Disruptor", "Pyro Blaster", "Plasma Beasts", "Shard Reaper", "Negotiator", "Nano-Swarmers", "Mag-Net Launcher",
    "Razor Claws", "RYNO IV", "Mr. Zurkon", "Confuzzler Gas", "Death Springs", "Groovitron", "Leech Bomb", "Mega Leech Bomb", "Transmorpher",
    "Visi-Copter",
};

struct Weapon { bool owned; int level, top; };        /* level from 0; top: the highest it can have */
struct View { bool ok; int armor; float taken[kArmors]; float hp, hp_max; Weapon w[LOADOUT_WEAPONS]; };

std::mutex s_mx;                         /* s_view, s_sent, s_done */
View s_view;
unsigned s_sent, s_done;                 /* commands of the page: its own guess stays shown until they have run */
std::atomic<uint64_t> s_want{ 0 };       /* the page asked at this time */
std::atomic<bool> s_active{ false };
std::atomic<bool> s_story{ false };      /* a boss fight changed the story: only a loaded save ends it */

/* the real equipment, guest thread only. An item is saved when it is first changed. */
struct Slot { bool saved; float xp, ammo, set_xp, gain; uint32_t mask, set_mask; uint8_t owned, level; bool set_owned; };   /* gain: XP earned meanwhile */
Slot s_slot[LOADOUT_WEAPONS];
struct { bool saved; uint32_t index, owned[kArmors]; uint32_t set; } s_armor;
struct { bool saved; float real, set; } s_hp;
unsigned s_loads;
bool s_loading;                          /* a save was read: its data is in place when Ratchet is back */
uint64_t s_resume;                       /* when the held writes start again */

bool gp(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
float rf(uint32_t a) { const uint32_t u = vm_read32(a); float f; memcpy(&f, &u, 4); return f; }
void wf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }

struct Hero { uint32_t h, obj, pd; };    /* pd: weapon slots (20 bytes each) and armor */
bool ratchet(Hero* o)                    /* dead or alive */
{
    const uint32_t ent = tod_cheat_player_entity();
    if (!ent) return false;
    o->h = vm_read32(ent + 0x64); o->obj = vm_read32(ent + 0x40);
    o->pd = gp(o->obj) ? vm_read32(o->obj + 0x1A68) : 0;
    if (!gp(o->pd)) return false;
    for (uint32_t i = 1; i < 4; i++) if (vm_read32(o->pd + i * 20) != i) return false;   /* not filled in yet */
    return true;
}
bool hero(Hero* o)                       /* alive: the game clears the maximum health too when he dies */
{
    if (!ratchet(o)) return false;
    const float mx = rf(o->obj + kHealth + 8);
    return isfinite(mx) && mx >= 1 && mx < 1e5f;
}
uint32_t slot(const Hero& o, int id) { return o.pd + (uint32_t)id * 20u; }

/* Every Ratchet of the level: Cragmite Ruins has more than one, and the first is not always the one played. */
template <class F> void each_ratchet(F f)
{
    uint32_t n = 0;
    const uint32_t base = tod_ent_table(&n);
    for (uint32_t i = 0; base && i <= n && i < 0x4000; i++) {
        const uint32_t e = base + i * 384u, h = vm_read32(e + 0x64), obj = vm_read32(e + 0x40);
        if (h && (h & 0xFFFF) == i && gp(obj) && !(obj & 3) && vm_read32(obj) == kRatchetVt) f(obj + kHealth);
    }
}

/* The weapon's type descriptor and its data block (level tables). */
uint32_t block(int id, uint32_t* flags)
{
    const uint32_t d = (uint32_t)tod_gcall(func_00462F38, (uint32_t)id, 0);
    if (!gp(d)) return 0;
    *flags = vm_read32(d + 0x18);
    const uint32_t b = vm_read32(d + 0x48);
    return gp(b) ? b : 0;
}

/* What the game allows (func_00465CB0): V5, or V10 for a weapon already past V5. "Already" also means before our change. */
int top_level(const Hero& o, int id)
{
    uint32_t flags = 0;
    const uint32_t b = block(id, &flags);
    if (!b || (flags & 3)) return 0;
    const Slot& s = s_slot[id];
    const int cap = vm_read8(slot(o, id) + 0x11) > 4 || (s.saved && s.level > 4) ? 9 : 4, n = (int)vm_read32(b + 0x460);
    return n < 0 ? 0 : n < cap ? n : cap;
}

/* XP at which the weapon has this level (the game works the level out from the XP, both ways) */
int level_xp(int id, int level)
{
    uint32_t flags = 0;
    const uint32_t b = level > 0 ? block(id, &flags) : 0;
    const float xp = b ? rf(b + 0x230 + (uint32_t)level * 4) : 0;
    return isfinite(xp) && xp > 0 && xp < 1e8f ? (int)xp + 1 : 0;
}

void begin()
{
    s_resume = 0;
    cellSaveData_hold_writes(1);
    if (s_active) return;
    s_loads = cellSaveData_load_count();
    s_loading = false;
    s_active = true;
    fprintf(stderr, "[loadout] on: saves held\n");
}

/* The equipment is real again. A save the game is already preparing may still carry ours: the writes wait a little. */
void finish(const char* why, bool loaded)
{
    for (Slot& s : s_slot) s.saved = false;
    s_armor.saved = s_hp.saved = false;
    if (s_story && !loaded) { fprintf(stderr, "[loadout] %s, saves still held: the story was changed\n", why); return; }
    s_story = false;
    s_active = false;
    s_resume = GetTickCount64() + kResumeMs;
    fprintf(stderr, "[loadout] off: %s\n", why);
}

void set_armor(const Hero& o, int n)
{
    if (!s_armor.saved) {
        s_armor.saved = true;
        s_armor.index = vm_read32(o.pd + 0x458);
        for (uint32_t i = 0; i < (uint32_t)kArmors; i++) s_armor.owned[i] = vm_read32(o.pd + 0x444 + i * 4);
    }
    s_armor.set = (uint32_t)n;
    tod_gcall(func_0028A390, o.h, (uint32_t)n);
}

void set_hp_max(const Hero& o, float v)
{
    if (!s_hp.saved) { s_hp.saved = true; s_hp.real = rf(o.obj + kHealth + 8); }
    s_hp.set = v;
    each_ratchet([v](uint32_t hc) { wf(hc + 8, v); wf(hc + 4, v); });
}

/* What the player earned or bought on a weapon we changed: it stays his after the restore. */
void note_gain(uint32_t p, Slot* s)
{
    const float d = rf(p + 4) - s->set_xp;
    if (d > 0 && d < 1e7f && s->owned) s->gain += d;
    s->mask |= vm_read32(p + 0xC) & ~s->set_mask;
    if (!s->set_owned && vm_read8(p + 0x10)) { s->owned = 1; s->ammo = rf(p + 8); }   /* bought while locked */
}

void set_weapon(const Hero& o, int id, int level)     /* level: -1 locked */
{
    const uint32_t p = slot(o, id);
    Slot& s = s_slot[id];
    if (!s.saved) {
        s.saved = true;
        s.xp = rf(p + 4); s.ammo = rf(p + 8); s.mask = vm_read32(p + 0xC); s.owned = vm_read8(p + 0x10); s.level = vm_read8(p + 0x11);
        s.gain = 0;
    } else note_gain(p, &s);
    if (level < 0) {
        vm_write8(p + 0x10, 0);
        tod_gcall(func_002890D8, o.h, 0);              /* it may be in his hand: the wrench */
    } else {
        if (!vm_read8(p + 0x10)) tod_gcall4(func_0028B4B8, o.h, (uint32_t)id, 0, (uint32_t)-1);   /* a new weapon starts from V1, whatever +0x11 says */
        const int top = top_level(o, id);
        vm_write8(p + 0x11, (uint8_t)top);             /* nothing to climb: the game does not start its upgrade movie */
        tod_gcall4(func_0028B4B8, o.h, (uint32_t)id, (uint32_t)level_xp(id, level < top ? level : top), 9999);   /* the ammo is clamped */
        if (id < kDevices) tod_gcall(func_002890D8, o.h, (uint32_t)id);   /* in his hand: the V5 model follows */
    }
    s.set_owned = level >= 0;
    s.set_xp = rf(p + 4);
    s.set_mask = vm_read32(p + 0xC);
}

void restore(const Hero& o)
{
    bool weapons = false;
    for (int id = 1; id < LOADOUT_WEAPONS; id++) {
        Slot& s = s_slot[id];
        if (!s.saved) continue;
        const uint32_t p = slot(o, id);
        note_gain(p, &s);
        wf(p + 4, s.xp); wf(p + 8, s.ammo); vm_write32(p + 0xC, s.mask); vm_write8(p + 0x10, s.owned); vm_write8(p + 0x11, s.level);
        if (s.gain >= 1) tod_gcall4(func_0028B4B8, o.h, (uint32_t)id, (uint32_t)(int)(s.xp + s.gain), (uint32_t)-1);
        weapons = true;
    }
    if (weapons) tod_gcall(func_002890D8, o.h, 0);
    if (s_armor.saved) {
        tod_gcall(func_0028A390, o.h, s_armor.index);
        for (uint32_t i = 0; i < (uint32_t)kArmors; i++) vm_write32(o.pd + 0x444 + i * 4, s_armor.owned[i]);
    }
    if (s_hp.saved) {
        const float v = s_hp.real;
        each_ratchet([v](uint32_t hc) { wf(hc + 8, v); wf(hc + 4, v); });
    }
    finish("equipment restored", false);
}

/* Only two things end it: the restore, and a loaded save, whose real values must not be "restored" over. The file is read
 * first and the level reloads after, so the saves stay held until Ratchet has gone and come back. */
void watch(bool ok, const Hero& o)
{
    static bool gone;
    if (cellSaveData_load_count() != s_loads) { s_loads = cellSaveData_load_count(); s_loading = true; gone = false; }
    if (!ok) { gone = true; return; }
    if (s_loading) {
        if (gone) finish("a save was loaded", true);
        return;
    }
    if (s_hp.saved) {
        const float mx = rf(o.obj + kHealth + 8);
        if (fabsf(mx - s_hp.set) > 0.01f) {            /* a new level or a level up wrote the real one */
            s_hp.real = mx > s_hp.set && s_hp.set > s_hp.real ? s_hp.real + mx - s_hp.set : mx;   /* a level up adds to ours */
            const float v = s_hp.set;
            each_ratchet([v, mx](uint32_t hc) { const float cur = rf(hc + 4); wf(hc + 8, v); wf(hc + 4, mx > 0 ? cur / mx * v : v); });
            fprintf(stderr, "[loadout] maximum health %.0f from the game, kept at %.0f\n", mx, v);
        }
    }
}

void read_view(const Hero& o, View* v)
{
    v->ok = true;
    v->armor = (int)vm_read32(o.pd + 0x458);
    if (v->armor < 0 || v->armor >= kArmors) v->armor = 0;
    const uint32_t tb = vm_read32(kTocMain + 0x55CC);
    for (uint32_t i = 0; i < (uint32_t)kArmors; i++) v->taken[i] = gp(tb) ? rf(tb + 0x11C20 + i * 40 + 8) : 1;
    v->hp = rf(o.obj + kHealth + 4); v->hp_max = rf(o.obj + kHealth + 8);
    for (int id = 1; id < LOADOUT_WEAPONS; id++) {
        const uint32_t p = slot(o, id);
        v->w[id] = { vm_read8(p + 0x10) != 0, vm_read8(p + 0x11), top_level(o, id) };
    }
}

int step(const int* list, int n, float cur, int dir)
{
    if (dir > 0) { for (int i = 0; i < n; i++) if (list[i] > cur + 0.5f) return list[i]; return list[0]; }
    for (int i = n - 1; i >= 0; i--) if (list[i] < cur - 0.5f) return list[i];
    return list[n - 1];
}
const int kHpMax[] = { 50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 175, 200, 250, 300, 400, 500, 750, 999 };
const int kHpPct[] = { 10, 25, 50, 75, 100 };

}   /* namespace */

const char* tod_loadout_weapon_name(int id) { return id >= 0 && id < LOADOUT_WEAPONS ? kName[id] : NULL; }
bool tod_loadout_active() { return s_active; }

bool tod_loadout_ready()
{
    s_want = GetTickCount64();
    std::lock_guard<std::mutex> g(s_mx);
    return s_view.ok;
}

std::string tod_loadout_text(int item)
{
    if (item == LOADOUT_RESTORE) return "Restore";
    std::lock_guard<std::mutex> g(s_mx);
    const View& v = s_view;
    if (!v.ok) return "-";
    char b[48];
    if (item == LOADOUT_ARMOR) {
        if (!v.armor) return "None";
        snprintf(b, sizeof b, "Armor %d (-%.0f%% damage)", v.armor, (1 - v.taken[v.armor]) * 100);
    } else if (item == LOADOUT_HP_MAX) snprintf(b, sizeof b, "%.0f", v.hp_max);
    else if (item == LOADOUT_HP) snprintf(b, sizeof b, "%.0f (%.0f%%)", v.hp, v.hp_max > 0 ? v.hp / v.hp_max * 100 : 0);
    else {
        const int id = item - LOADOUT_WEAPON;
        if (id < 1 || id >= LOADOUT_WEAPONS) return "?";
        const Weapon& w = v.w[id];
        if (!w.owned) return "Locked";
        if (id >= kDevices) return "Unlocked";
        snprintf(b, sizeof b, "V%d", w.level + 1);
    }
    return b;
}

std::string tod_loadout_snapshot()
{
    if (!tod_loadout_ready()) return "";
    std::lock_guard<std::mutex> g(s_mx);
    const View& v = s_view;
    char b[32];
    snprintf(b, sizeof b, "a%d:h%.0f", v.armor, v.hp_max);
    std::string r = b;
    for (int id = 1; id < LOADOUT_WEAPONS; id++) {
        if (!tod_loadout_weapon_name(id)) continue;
        snprintf(b, sizeof b, ":w%d.%d", id, v.w[id].owned ? v.w[id].level + 1 : 0);
        r += b;
    }
    return r;
}

float tod_loadout_hp()
{
    Hero o;
    return tod_guest_ok() && ratchet(&o) ? rf(o.obj + kHealth + 4) : -1;
}

void tod_loadout_refresh()
{
    if (!tod_guest_ok()) return;
    s_want.store(GetTickCount64());
    Hero o;
    View v = {};
    const bool ok = hero(&o);
    if (ok) read_view(o, &v);
    std::lock_guard<std::mutex> g(s_mx);
    if (s_sent == s_done || !ok) s_view = v;          /* else a change is on its way and the view has it already */
}

void tod_loadout_hold_story()
{
    s_story = true;
    cellSaveData_hold_writes(1);
}

bool tod_loadout_story_held() { return s_story; }

/* Guest thread. A save was read and its level is on the way: what was meant for the old game must stop now. */
bool tod_loadout_save_loading() { return s_active && (s_loading || cellSaveData_load_count() != s_loads); }

std::string tod_loadout_change(int item, int dir)
{
    if (!tod_loadout_ready()) return "Load a level first: this needs a running game.";
    char cmd[48];
    {
        std::lock_guard<std::mutex> g(s_mx);
        View& v = s_view;
        if (item == LOADOUT_RESTORE) {
            if (!s_active) return "This is already your own equipment.";
            snprintf(cmd, sizeof cmd, "loadout=restore");
        } else if (item == LOADOUT_ARMOR) {
            v.armor = (v.armor + dir + kArmors) % kArmors;
            snprintf(cmd, sizeof cmd, "loadout=a%d", v.armor);
        } else if (item == LOADOUT_HP_MAX) {
            v.hp_max = v.hp = (float)step(kHpMax, sizeof kHpMax / sizeof *kHpMax, v.hp_max, dir);
            snprintf(cmd, sizeof cmd, "loadout=h%.0f", v.hp_max);
        } else if (item == LOADOUT_HP) {
            const int pct = step(kHpPct, sizeof kHpPct / sizeof *kHpPct, v.hp_max > 0 ? v.hp / v.hp_max * 100 : 0, dir);
            v.hp = v.hp_max * pct / 100;
            snprintf(cmd, sizeof cmd, "loadout=c%d", pct);
        } else {
            const int id = item - LOADOUT_WEAPON;
            if (!tod_loadout_weapon_name(id)) return "";
            Weapon& w = v.w[id];
            const int n = w.top + 2, cur = ((w.owned ? w.level + 1 : 0) + dir + n) % n;   /* 0 locked, 1 = V1 */
            w.owned = cur > 0; w.level = cur > 0 ? cur - 1 : 0;
            snprintf(cmd, sizeof cmd, "loadout=w%d.%d", id, cur);
        }
        s_sent++;
    }
    tod_cheat_enqueue(cmd);
    if (item == LOADOUT_RESTORE) return s_story ? "Your own equipment is back. Saving works again when you load a save."
                                                : "Your own equipment is back. Saving works again in a moment.";
    if (item == LOADOUT_HP) return "Applied.";
    return s_story ? "Applied." : "Applied. Saving is paused until you restore your equipment.";
}

bool tod_loadout_command(const char* args)
{
    Hero o;
    if (!tod_guest_ok() || !hero(&o)) return false;
    if (s_active) watch(true, o);
    if (!strcmp(args, "restore")) {
        if (s_active && !s_loading) restore(o);
    } else for (const char* p = args; *p;) {
        char* e = NULL;
        const char k = *p;
        const long a = strtol(p + 1, &e, 10);
        if (e == p + 1) break;
        long lv = 0;
        if (*e == '.') { const char* q = e + 1; lv = strtol(q, &e, 10); }
        bool ok = true;
        if (k == 'a' && a >= 0 && a < kArmors) { begin(); set_armor(o, (int)a); }
        else if (k == 'h' && a >= 1 && a <= 9999) { begin(); set_hp_max(o, (float)a); }
        else if (k == 'c' && a >= 1 && a <= 100) each_ratchet([a](uint32_t hc) { wf(hc + 4, rf(hc + 8) * (float)a / 100); });
        else if (k == 'w' && a >= 1 && tod_loadout_weapon_name((int)a) && lv >= 0 && lv <= 10) { begin(); set_weapon(o, (int)a, (int)lv - 1); }
        else ok = false;
        fprintf(stderr, "[loadout] %c%ld.%ld%s\n", k, a, lv, ok ? "" : ": not valid, skipped");
        p = *e == ':' ? e + 1 : e + strlen(e);
    }
    std::lock_guard<std::mutex> g(s_mx);
    if (s_done != s_sent) s_done++;
    return true;
}

void tod_loadout_poll()
{
    const uint64_t now = GetTickCount64();
    static uint64_t next;
    const bool want = now - s_want.load() < kWantMs;
    if (now < next || (!want && !s_active && !s_resume && !s_story) || !tod_guest_ok()) return;
    next = now + kTickMs;
    if (s_story && (!s_active || s_resume)) begin();
    if (s_resume && now >= s_resume) {
        s_resume = 0;
        cellSaveData_hold_writes(0);
        fprintf(stderr, "[loadout] saves on again\n");
    }
    Hero o;
    const bool ok = hero(&o);
    if (s_active) watch(ok, o);
    if (!want) return;
    View v = {};
    if (ok) read_view(o, &v);
    std::lock_guard<std::mutex> g(s_mx);
    if (s_sent == s_done || !ok) s_view = v;
}
