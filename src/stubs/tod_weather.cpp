// RSX_WEATHER_FX: which weather the current level has and how strong it is now. The draw backend asks once per frame,
// through g_rsx_weather_hook, at the game's stretch draw; with the option at 0 nothing here runs.
// Kind comes from the level name. Where it may not fall comes from the game: each of the two levels has one area made of
// volumes (IRIS_NoSnowArea, d1_no_rain_area in its scripts) that stops the game's own weather. With the camera inside
// one nothing is drawn; from outside the shaders drop the single particles that are in them. While the area is not
// loaded (the flight to the level) there is no weather.
// Areas: [[0x8A3B7C]], 16 bytes each (+4 list of u16 volume numbers, +0xA u16 how many). Volumes: [[0x8A9B2C]], 0x90
// bytes each (+0x30 centre, +0x40 inverse 3x3 in rows of 16 bytes, +0x80 u8 shape). As func_0064E3F0 and func_0064E200.
// RSX_WEATHER_LOG=1 prints it all; RSX_WEATHER_FORCE=1 ignores it.
#include "ppu_recomp.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

extern "C" {
struct RsxWeatherVolume { float centre[3], inv[3][3]; int kind; };          // as rsx_d3d12_engine.c
extern int (*g_rsx_weather_hook)(float* intensity, float guest_cam[3], RsxWeatherVolume* dry, int* dry_n);   // rsx_draw_engine.c
extern int (*g_rsx_level_hook)(char* out, size_t n);                      // rsx_draw_engine.c, set by the D3D12 backend
extern int (*g_rsx_cine_hook)(void);                                       // rsx_cine_pass.inc
int tod_freecam_active(void);                                              // tod_freecam.cpp
int tod_viewer_open(void);
}

namespace {

constexpr uint32_t kAreas = 0x8A3B7Cu, kVolumes = 0x8A9B2Cu;   // TOC slots, each the address of a pointer
constexpr uint32_t kSnowArea = 19u, kRainArea = 15u;
constexpr uint32_t kMaxVolumes = 16u;               // RSX_WX_VOLUMES
constexpr uint32_t kCamPos = 0x1072BB80u + 0xD0u + 0x30u;   // main camera world matrix, position row (tod_freecam.cpp)
constexpr float kFadeSeconds = 0.5f;
constexpr float kMapY = -150.0f;                    // the ship's planet map is a room of the level far under it (Kreeli: camera at -6.9 -250.7 6.0)
constexpr float kRaise = 6.0f;                      // metres, see raise_top

enum Kind { kNone = 0, kSnow = 1, kRain = 2 };

bool env_on(const char* name) { const char* e = getenv(name); return e && *e && *e != '0'; }

bool readable(uint32_t guest, uint32_t bytes) {
    if (!vm_base || guest < 0x10000u || guest > 0xFFFFFFFFu - bytes) return false;
    const uint8_t* p = vm_base + guest;
    const uint8_t* end = p + bytes;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        p = static_cast<const uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

int level_kind(char* name, size_t n) {
    name[0] = 0;
    if (!g_rsx_level_hook || !g_rsx_level_hook(name, n)) return kNone;
    const char* slash = strrchr(name, '/');
    const char* leaf = slash ? slash + 1 : name;
    if (!strcmp(leaf, "iris")) return kSnow;
    if (!strcmp(leaf, "imperial fight fest")) return kRain;
    return kNone;
}

float readf(uint32_t guest) { const uint32_t v = vm_read32(guest); float f; memcpy(&f, &v, 4); return f; }

// The volumes were made for the hero: in some rooms (Kreeli, pirate door 2) the camera is a couple of metres above them.
// The game's own snow falls there too, so the volume is changed in its memory, for both.
// Moves the top of an upright volume up by kRaise, the bottom stays.
void raise_top(RsxWeatherVolume& v) {
    if (v.kind == 2) return;
    for (int j = 0; j < 3; j++) {
        const float len = std::sqrt(v.inv[0][j] * v.inv[0][j] + v.inv[1][j] * v.inv[1][j] + v.inv[2][j] * v.inv[2][j]);
        if (!(len > 1e-6f) || std::fabs(v.inv[1][j]) < 0.95f * len) continue;
        const float half = 1.0f / len, k = half / (half + 0.5f * kRaise);
        for (int i = 0; i < 3; i++) v.inv[i][j] *= k;
        v.centre[1] += 0.5f * kRaise;
        return;
    }
}

void writef(uint32_t guest, float f) { uint32_t v; memcpy(&v, &f, 4); vm_write32(guest, v); }

void write_volume(uint32_t v, const RsxWeatherVolume& o) {
    for (uint32_t k = 0; k < 3; k++)
        for (uint32_t j = 0; j < 3; j++) writef(v + 0x40u + 16u * k + 4u * j, o.inv[k][j]);
    writef(v + 0x34u, o.centre[1]);
}

// The volumes changed in the game's memory: address, new height, the game's own values.
struct Raised { uint32_t at, height; RsxWeatherVolume own; };
Raised s_raised[2 * kMaxVolumes];

// The volumes of an area; 0 when it is not there (yet).
int read_area(uint32_t area, RsxWeatherVolume* out) {
    if (!readable(kAreas, 4) || !readable(kVolumes, 4)) return 0;
    const uint32_t slot_a = vm_read32(kAreas), slot_v = vm_read32(kVolumes);
    if (!readable(slot_a, 4) || !readable(slot_v, 4)) return 0;
    const uint32_t a = vm_read32(slot_a) + area * 16u, volumes = vm_read32(slot_v);
    if (!readable(a, 16)) return 0;
    const uint32_t list = vm_read32(a + 4u), n = vm_read16(a + 0xAu);
    if (n == 0 || n > kMaxVolumes || !readable(list, 2u * n)) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t v = volumes + vm_read16(list + 2u * i) * 0x90u;
        if (!readable(v, 0x90u)) return 0;
        RsxWeatherVolume& o = out[i];
        for (uint32_t k = 0; k < 3; k++) {
            o.centre[k] = readf(v + 0x30u + 4u * k);
            if (!(std::fabs(o.centre[k]) < 1e5f)) return 0;
            for (uint32_t j = 0; j < 3; j++) {
                o.inv[k][j] = readf(v + 0x40u + 16u * k + 4u * j);
                if (!(std::fabs(o.inv[k][j]) < 1e4f)) return 0;
            }
        }
        o.kind = vm_read8(v + 0x80u);
        const uint32_t slot = i + (area == kSnowArea ? 0u : kMaxVolumes);
        Raised& done = s_raised[slot];                           // already raised, until the level is loaded again
        if (done.at != v || done.height != vm_read32(v + 0x34u)) {
            done.own = o;
            raise_top(o);
            write_volume(v, o);
            done.at = v;
            done.height = vm_read32(v + 0x34u);
        }
    }
    return static_cast<int>(n);
}

bool inside(const RsxWeatherVolume& v, const float p[3]) {
    float q[3] = {0.0f, 0.0f, 0.0f};
    for (int j = 0; j < 3; j++) for (int k = 0; k < 3; k++) q[j] += (p[k] - v.centre[k]) * v.inv[k][j];
    if (v.kind == 1) return std::fabs(q[1]) <= 1.0f && q[0] * q[0] + q[2] * q[2] <= 1.0f;
    if (v.kind == 2) return q[0] * q[0] + q[1] * q[1] + q[2] * q[2] <= 1.0f;
    return std::fabs(q[0]) <= 1.0f && std::fabs(q[1]) <= 1.0f && std::fabs(q[2]) <= 1.0f;
}

}  // namespace

// Every frame (tod_overlay.cpp): with the option off the game's volumes get their own values back.
extern "C" int rsx_weather_on(void);
extern "C" void tod_weather_restore(void) {
    if (rsx_weather_on()) return;
    for (Raised& r : s_raised) {
        if (!r.at) continue;
        if (readable(r.at, 0x90u) && vm_read32(r.at + 0x34u) == r.height) write_volume(r.at, r.own);   // else another level is there
        r.at = 0;
    }
}

namespace {

int weather_state(float* intensity, float guest_cam[3], RsxWeatherVolume* dry, int* dry_n) {
    static const bool logging = env_on("RSX_WEATHER_LOG");
    static const bool force = env_on("RSX_WEATHER_FORCE");
    static std::chrono::steady_clock::time_point last, logged;
    static float level = 0.0f;
    static int kind = kNone;

    *intensity = 0.0f;
    *dry_n = 0;
    guest_cam[0] = guest_cam[1] = guest_cam[2] = 0.0f;

    const auto now = std::chrono::steady_clock::now();
    float dt = last.time_since_epoch().count() ? std::chrono::duration<float>(now - last).count() : 0.0f;
    last = now;
    if (dt > 0.1f) dt = 0.1f;

    char name[48];
    const int here = level_kind(name, sizeof name);
    if (here != kind) { kind = here; level = 0.0f; }   // another level: no fade out of the old weather in it
    if (kind == kNone) return kNone;

    if (readable(kCamPos, 12)) for (uint32_t i = 0; i < 3; i++) guest_cam[i] = readf(kCamPos + 4u * i);
    const uint32_t area = kind == kSnow ? kSnowArea : kRainArea;
    const int n = force ? 0 : read_area(area, dry);
    *dry_n = n;
    int in = -1;
    for (int i = 0; i < n && in < 0; i++) if (inside(dry[i], guest_cam)) in = i;

    const bool map = !force && guest_cam[1] < kMapY;
    if (map) level = 0.0f;                                    // no fade: the map opens with a cut
    const bool active = force || (n > 0 && in < 0 && !map);
    const float step = dt / kFadeSeconds;
    level = active ? level + step : level - step;
    if (level > 1.0f) level = 1.0f;
    if (level < 0.0f) level = 0.0f;
    *intensity = level;

    if (logging && std::chrono::duration<float>(now - logged).count() >= 1.0f) {
        logged = now;
        fprintf(stderr, "[weather] level '%s' kind %d camera %.1f %.1f %.1f: area %u with %d volumes, camera in %d, intensity %.2f%s\n",
                name, kind, guest_cam[0], guest_cam[1], guest_cam[2], area, n, in, static_cast<double>(level), force ? " (forced)" : "");
        static int listed = -1;
        for (int i = 0; listed != kind && i < n; i++) {
            const RsxWeatherVolume& v = dry[i];
            fprintf(stderr, "[weather]   volume %d shape %d centre %.1f %.1f %.1f half sides", i, v.kind, v.centre[0], v.centre[1], v.centre[2]);
            for (int j = 0; j < 3; j++) {
                const float s = std::sqrt(v.inv[0][j] * v.inv[0][j] + v.inv[1][j] * v.inv[1][j] + v.inv[2][j] * v.inv[2][j]);
                fprintf(stderr, " %.1f", s > 0.0f ? 1.0f / s : 0.0f);
            }
            fprintf(stderr, "\n");
        }
        if (n > 0) listed = kind;
    }
    return kind;
}

const bool s_registered = (g_rsx_weather_hook = weather_state, true);

// RSX_DOF: u32 at 0x101B88E0 + 0x74 is 1 while an in-engine cutscene plays (as tod_dualsense.cpp).
int cine_state() {
    constexpr uint32_t kCinematic = 0x101B88E0u + 0x74u;
    const int cutscene = readable(kCinematic, 4) && vm_read32(kCinematic) ? 1 : 0;
    return cutscene | (tod_viewer_open() || tod_freecam_active() ? 2 : 0);
}
const bool s_cine_registered = (g_rsx_cine_hook = cine_state, true);

}  // namespace

/* F5, Movies (tod_overlay.cpp). */
extern "C" int tod_cutscene_on(void) { return vm_read32(0x101B88E0u + 0x74u) != 0; }
