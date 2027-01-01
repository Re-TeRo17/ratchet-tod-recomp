/*
 * TOD_WAVES=1|2|3 (env / tod.ini, read live; unset or 0 = off): small / medium / large waves of the CURRENT level's own
 * enemies, cloned around Ratchet with the existing spawn= path of tod_cheat.cpp. No enemies are imported from other levels.
 *
 * A wave starts when the previous one is dead or after kTimeoutMs of play. Nothing happens (and the timers stand still) in
 * pause / weapon wheel, in-engine cutscenes, without a live Ratchet, while the follow camera is on someone else and in the
 * space levels; after any of these, kPauseMs of play must pass again. A level change resets everything.
 */
#include "tod_waves.h"
#include "ppu_recomp.h"
#include "win32_compat.h"      /* GetEnvironmentVariableA, GetTickCount64 */

#include <math.h>
#include <stdio.h>
#include <string.h>

extern "C" uint64_t tod_gcall(void (*fn)(ppu_context*), uint64_t a0, uint64_t a1);   /* tod_cheat.cpp */
extern "C" uint32_t tod_hero_entity(void);                                           /* tod_cheat.cpp */
extern "C" uint32_t tod_ent_table(uint32_t* count);                                  /* tod_cheat.cpp */
extern "C" int tod_guest_ok(void);                                                   /* tod_cheat.cpp */
extern "C" unsigned g_tod_hero_handle;                  /* main.cpp: target of the level's last set_follow_cam */
/* combat_log.cpp: (class index, record, entity) of every moby the level load placed; spawn= clones from it */
extern "C" uint32_t g_tod_inst_list[8192][3], g_tod_inst_rec[0x400], g_tod_inst_n;

namespace {

const uint32_t kModeWord    = 0x10731D00u;           /* 0 play, 2 pause menu or weapon wheel */
const uint32_t kCinematic   = 0x101B88E0u + 0x74u;   /* 1 while an in-engine cutscene plays */
const uint32_t kLevelPath   = 0x101E7E50u;           /* "<level>/level_cached" */
const uint32_t kClassArray  = 0x8AFE5Cu - 0x5B10u;   /* -> u32[class index] = class */
const uint32_t kRatchetVt   = 0x0084A3F8u;           /* vtable of Ratchet's object */

struct Size { int first, most, alive; };   /* enemies in wave 1, in the largest wave, alive at once */
const Size kSize[3] = { { 3, 5, 8 }, { 4, 8, 12 }, { 6, 12, 15 } };   /* 15: below the 19 of the 14/11 brawl (rissa3) */
const uint64_t kPauseMs = 8000, kTimeoutMs = 60000, kTickMs = 250;

/* first animation name of the classes that are walking / flying enemies (log/spawnx main.dat of all levels). Left out:
 * bosses, turrets, ships, the kerchuu flamethrower (freeze in the 14/11 brawl) and the classes seen to stay still. */
const char* const kEnemy[] = {
    "guard_melee", "bot_security", "pirate_melee", "pirate_hunchback", "bat_idle", "kerchuu_roller",
    "antara_swarmer", "antaracentipede", "leviathan", "cragmite_swarmer", "cragmite_youngadult", "cragmite_adult",
    "scavengerbomber", "scavengerclubber", "wasp_", "beetle_",
};

struct Foe { uint32_t ent, handle, obj, hc; int wave; uint16_t idx; float x, z, path, x0, z0; uint32_t age; int woken; };   /* from x on: only for the log and TOD_WAVES_WAKE */
Foe s_foe[32];
int s_nfoe;
uint16_t s_cls[64];   /* enemy class indices of this level */
int s_ncls;
bool s_pruned, s_told_none;
char s_level[48];
int s_wave;
uint64_t s_ready_ms, s_wave_ms, s_clear_ms;   /* play time: since the last block, since the wave, since it was cleared */
const char* s_why = "";

bool gp(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }
float rf(uint32_t a) { const uint32_t u = vm_read32(a); float f; memcpy(&f, &u, 4); return f; }

int wave_size()
{
    char v[8];
    const DWORD n = GetEnvironmentVariableA("TOD_WAVES", v, sizeof v);   /* live: the menu changes it */
    return n == 1 && v[0] >= '1' && v[0] <= '3' ? v[0] - '0' : 0;
}

/* back to the first wave; the enemies still alive stay counted */
void restart_waves()
{
    s_wave = 0;
    s_ready_ms = s_wave_ms = s_clear_ms = 0;
    for (int i = 0; i < s_nfoe; i++) s_foe[i].wave = 0;   /* survivors do not count for the new wave 1 */
}

void reset()
{
    restart_waves();
    s_nfoe = 0; s_ncls = 0;
    s_pruned = false; s_told_none = false;
}

void read_str(uint32_t a, char* out, size_t n, char stop)
{
    size_t i = 0;
    for (; i + 1 < n; i++) {
        const char c = (char)vm_read8(a + (uint32_t)i);
        if (!c || c == stop) break;
        out[i] = c;
    }
    out[i] = 0;
}

/* the entity of a handle, 0 once it is gone */
uint32_t entity_of(uint32_t h)
{
    uint32_t count = 0;
    const uint32_t base = h ? tod_ent_table(&count) : 0;
    if (!base || (h & 0xFFFF) > count) return 0;
    const uint32_t ent = base + (h & 0xFFFF) * 384u;
    return vm_read32(ent + 0x64) == h ? ent : 0;
}

uint32_t health_of(uint32_t obj)
{
    const uint32_t hc = (uint32_t)tod_gcall(func_00251F68, obj, 0x6C);
    return gp(hc) ? hc : 0;
}

/* nullptr = waves may run now */
const char* blocked()
{
    if (!strncmp(s_level, "space combat", 12)) return "space level";
    const uint32_t pe = tod_cheat_player_entity();
    if (!pe) { s_pruned = false; return "no Ratchet (loading / menu)"; }
    /* Ratchet's health: on the live entity or on the hero-handle one, whichever has the component */
    const uint32_t obj = vm_read32(pe + 0x40);
    uint32_t hc = gp(obj) ? health_of(obj) : 0;
    if (!hc) {
        const uint32_t he = tod_hero_entity(), ho = he ? vm_read32(he + 0x40) : 0;
        hc = gp(ho) ? health_of(ho) : 0;
    }
    /* before the camera and cutscene tests, which may hide the death */
    if (hc && !(rf(hc + 4) > 0.f)) { restart_waves(); return "hero dead"; }
    if (vm_read32(kModeWord)) return "pause / weapon wheel";
    if (vm_read32(kCinematic)) return "cutscene";
    const uint32_t cam = entity_of(g_tod_hero_handle), cobj = cam ? vm_read32(cam + 0x40) : 0;
    if (gp(cobj) && vm_read32(cobj) != kRatchetVt) return "camera not on Ratchet";
    return nullptr;
}

/* Is entry i of the instance list a live moby of its class in THIS level? */
bool entry_live(uint32_t i, uint32_t classes)
{
    const uint32_t idx = g_tod_inst_list[i][0], rec = g_tod_inst_list[i][1], ent = g_tod_inst_list[i][2];
    if (idx >= 0x400 || !gp(rec) || !gp(ent) || vm_read16(rec + 0x3C) != idx) return false;
    return entity_of(vm_read32(ent + 0x64)) == ent && vm_read32(ent + 0x54) == vm_read32(classes + idx * 4u);
}

/* The list is never cleared by the game hooks: without this, spawn= could clone a record of a level already unloaded. */
void prune_instances(uint32_t classes)
{
    static bool had[0x400], kept[0x400];
    memset(had, 0, sizeof had); memset(kept, 0, sizeof kept);
    const uint32_t n = g_tod_inst_n < 8192 ? g_tod_inst_n : 8192;
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t idx = g_tod_inst_list[i][0];
        if (idx >= 0x400) continue;
        had[idx] = true;
        if (!entry_live(i, classes)) continue;
        if (!kept[idx]) { kept[idx] = true; g_tod_inst_rec[idx] = g_tod_inst_list[i][1]; }
        memmove(g_tod_inst_list[w++], g_tod_inst_list[i], sizeof g_tod_inst_list[0]);
    }
    g_tod_inst_n = w;
    for (int i = 0; i < s_ncls; i++) {   /* a class of this level stays clonable after its placed enemies are dead */
        const uint32_t rec = g_tod_inst_rec[s_cls[i]];
        if (gp(rec) && vm_read16(rec + 0x3C) == s_cls[i]) kept[s_cls[i]] = true;
    }
    for (uint32_t idx = 0; idx < 0x400; idx++) if (had[idx] && !kept[idx]) g_tod_inst_rec[idx] = 0;
    int kc = 0;
    for (int i = 0; i < s_ncls; i++) if (g_tod_inst_rec[s_cls[i]]) s_cls[kc++] = s_cls[i];   /* no record left: not clonable */
    s_ncls = kc;
    s_pruned = true;
    fprintf(stderr, "[waves] level '%s': %u of %u placed instances are live\n", s_level, w, n);
}

bool enemy_class(uint32_t cls)
{
    if (!gp(cls)) return false;
    const uint32_t count = vm_read16(cls + 0x14), anims = vm_read32(cls + 0x24);
    if (!count || !gp(anims)) return false;
    for (uint32_t i = 0; i < count && i < 8; i++) {
        const uint32_t a = vm_read32(anims + i * 4u), s = gp(a) ? vm_read32(a + 8) : 0;
        if (!gp(s)) continue;
        char name[40];
        read_str(s, name, sizeof name, 0);
        for (const char* e : kEnemy) if (!strncmp(name, e, strlen(e))) return true;
        return false;
    }
    return false;
}

/* The level's enemy classes: a known enemy name, and a live placed instance with health to take. Kept for the whole level,
 * so that the waves go on after the placed enemies are dead. */
void find_classes(uint32_t classes)
{
    static bool seen[0x400];
    memset(seen, 0, sizeof seen);
    for (uint32_t i = 0; i < g_tod_inst_n && i < 8192 && s_ncls < 64; i++) {
        const uint32_t idx = g_tod_inst_list[i][0];
        if (idx >= 0x400 || seen[idx] || !entry_live(i, classes)) continue;
        if (!enemy_class(vm_read32(classes + idx * 4u))) { seen[idx] = true; continue; }
        const uint32_t obj = vm_read32(g_tod_inst_list[i][2] + 0x40), hc = gp(obj) ? health_of(obj) : 0;
        if (!hc || !(rf(hc + 4) > 0.f)) continue;   /* another instance of the class may qualify */
        seen[idx] = true;
        s_cls[s_ncls++] = (uint16_t)idx;
    }
}

bool alive(const Foe& f)
{
    if (entity_of(f.handle) != f.ent || vm_read32(f.ent + 0x40) != f.obj) return false;
    return !f.hc || rf(f.hc + 4) > 0.f;
}

int spawn(uint16_t idx, int n, float dist)
{
    uint32_t out[16][2];
    const int got = tod_cheat_spawn_ring(idx, (unsigned)n, dist, out, 16);
    for (int i = 0; i < got && s_nfoe < 32; i++) {
        const uint32_t ent = out[i][0], obj = vm_read32(ent + 0x40);
        if (!gp(obj)) continue;
        s_foe[s_nfoe++] = { ent, out[i][1], obj, health_of(obj), s_wave, idx, rf(ent + 0x30), rf(ent + 0x38), 0.f, rf(ent + 0x30), rf(ent + 0x38), 0, 0 };
    }
    return got;
}

void start_wave(const Size& sz, const char* reason, uint32_t classes)
{
    int n = sz.first + s_wave / 2;   /* one enemy more every second wave */
    if (n > sz.most) n = sz.most;
    if (n > sz.alive - s_nfoe) n = sz.alive - s_nfoe;
    if (n <= 0) return;   /* at the cap: try again when something dies */
    if (!s_pruned) prune_instances(classes);
    if (!s_ncls) find_classes(classes);
    if (!s_ncls) {
        if (!s_told_none) fprintf(stderr, "[waves] level '%s': no enemy to clone here (yet)\n", s_level);
        s_told_none = true;
        return;
    }
    static uint32_t s_rng;
    if (!s_rng) s_rng = (uint32_t)GetTickCount64() | 1u;
    auto pick = [&]() { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return s_cls[s_rng % (uint32_t)s_ncls]; };   /* xorshift: wraps on purpose */
    const uint16_t a = pick(), b = pick();
    const int nb = n >= 4 && a != b ? n / 2 : 0;
    s_wave++;
    int got = spawn(a, n - nb, 8.f);
    if (nb) got += spawn(b, nb, 11.f);   /* a second ring: both start at angle 0 */
    s_wave_ms = 0; s_clear_ms = 0;
    fprintf(stderr, "[waves] wave %d: %d enemies spawned (class %u x%d, class %u x%d), reason %s, alive %d of max %d\n",
            s_wave, got, a, n - nb, nb ? b : a, nb, reason, s_nfoe, sz.alive);
}

/* TOD_WAVES_WAKE=1 (test): an enemy that is less than a metre from where it was made is alerted again after 2, 4 and 6 s */
void wake_idle(uint64_t dt)
{
    static const bool on = [] { char v[4]; return GetEnvironmentVariableA("TOD_WAVES_WAKE", v, sizeof v) == 1 && v[0] == '1'; }();
    if (!on) return;
    for (int i = 0; i < s_nfoe; i++) {
        Foe& f = s_foe[i];
        f.age += (uint32_t)dt;
        if (f.woken >= 3 || f.age < 2000u * (uint32_t)(f.woken + 1)) continue;
        const float dx = rf(f.ent + 0x30) - f.x0, dz = rf(f.ent + 0x38) - f.z0;
        f.woken++;
        if (dx * dx + dz * dz > 1.f) continue;
        fprintf(stderr, "[wave-foe] wave %d class %u idle after %u ms: alerted again\n", f.wave, f.idx, f.age);
        tod_cheat_wake(f.handle);
    }
}

/* TOD_WAVES_LOG=1: every 5 s, what each living enemy does (metres walked since it was made, distance to Ratchet, health) */
void log_foes(uint64_t dt)
{
    static const bool on = [] { char v[4]; return GetEnvironmentVariableA("TOD_WAVES_LOG", v, sizeof v) == 1 && v[0] == '1'; }();
    static uint64_t s_ms;
    if (!on || !s_nfoe) return;
    for (int i = 0; i < s_nfoe; i++) {
        Foe& f = s_foe[i];
        const float x = rf(f.ent + 0x30), z = rf(f.ent + 0x38);
        f.path += sqrtf((x - f.x) * (x - f.x) + (z - f.z) * (z - f.z));
        f.x = x; f.z = z;
    }
    if ((s_ms += dt) < 5000) return;
    s_ms = 0;
    const uint32_t pe = tod_cheat_player_entity();
    if (!pe) return;
    const float px = rf(pe + 0x30), py = rf(pe + 0x34), pz = rf(pe + 0x38);
    for (int i = 0; i < s_nfoe; i++) {
        const Foe& f = s_foe[i];
        fprintf(stderr, "[wave-foe] wave %d class %u walked %.1f dist %.1f dy %.1f hp %.0f\n", f.wave, f.idx, f.path,
                sqrtf((f.x - px) * (f.x - px) + (f.z - pz) * (f.z - pz)), rf(f.ent + 0x34) - py, f.hc ? rf(f.hc + 4) : -1.f);
    }
}

}  // namespace

extern "C" void tod_waves_poll(void)
{
    static uint64_t s_last;
    const uint64_t now = GetTickCount64();
    if (now - s_last < kTickMs) return;
    const uint64_t gap = now - s_last, dt = gap < 2 * kTickMs ? gap : kTickMs;   /* a stall or a closed page is not play time */
    s_last = now;
    const int size = wave_size();
    static bool s_was_on;
    if (!size) {
        if (s_was_on) { restart_waves(); s_pruned = false; s_was_on = false; }   /* the level may be reloaded meanwhile */
        return;
    }
    if (!tod_guest_ok()) return;
    s_was_on = true;

    char level[sizeof s_level];
    read_str(kLevelPath, level, sizeof level, '/');
    if (strcmp(level, s_level)) { memcpy(s_level, level, sizeof s_level); reset(); }
    if (!s_level[0]) return;
    const char* why = blocked();
    if (why) {
        if (strcmp(why, s_why)) { s_why = why; fprintf(stderr, "[waves] waiting: %s\n", why); }
        s_ready_ms = 0;
        return;
    }
    s_why = "";
    s_ready_ms += dt;
    s_wave_ms += dt;

    int current = 0, w = 0;
    for (int i = 0; i < s_nfoe; i++) {
        if (!alive(s_foe[i])) continue;
        if (s_foe[i].wave == s_wave) current++;
        s_foe[w++] = s_foe[i];
    }
    s_nfoe = w;
    log_foes(dt);
    wake_idle(dt);
    if (s_wave && !current) s_clear_ms += dt;
    if (s_ready_ms < kPauseMs) return;

    const char* reason = !s_wave ? "first" : s_clear_ms >= kPauseMs ? "cleared" : current && s_wave_ms >= kTimeoutMs ? "timeout" : nullptr;
    const uint32_t classes = vm_read32(kClassArray);
    if (reason && gp(classes)) start_wave(kSize[size - 1], reason, classes);
}
