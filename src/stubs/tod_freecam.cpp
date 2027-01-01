/*
 * tod_freecam.cpp -- TOD_FREECAM=1: a free camera toggled with F6 (photo mode base, issue #43). Off by default.
 *
 * func_00599480(r3 = camera, r4 = camera world matrix) copies the matrix to camera+0xD0, inverts it into the view at
 * camera+0x90, multiplies by the projection (camera+0x110) into camera+0x150 and tail-calls the frustum builder. It is renamed
 * func_00599480_lifted (tod_lift_rename in CMakeLists.txt); the wrapper here hands the main camera a matrix of its own, so view,
 * view-projection and frustum all follow. The caller's matrix is never written: ours lives in a private guest buffer
 * (camera+0xD0, the copy, holds ours while the free camera is on).
 *
 * Matrix: four rows of four floats, the camera's three axes at +0/+0x10/+0x20 and its position at +0x30; the world is Y-up.
 * Which way each axis points on screen is read from the projection at run time (signs of P00, P11 and the w term).
 *
 * While on: WASD move, Q up, E down, mouse or right stick look, left stick move, Shift fast. The game gets a neutral pad.
 * TOD_MOUSE_SENS / TOD_MOUSE_INVERT_Y apply to the mouse look.
 * TOD_FREECAM_PATH=<file>: from F6 the camera follows the path in the file (format: tod_freecam_path.h); manual input is
 * ignored until F6 off. The file is read again at each F6 on.
 * F3 (free camera on): appends the current pose to log\freecam_path.txt, in the same format.
 * The game's own HUD is moved off screen while the free camera is on (tod_freecam_hud); TOD_FREECAM_HUD=1 keeps it.
 * Photo mode, while the free camera is on: Space stops and restarts the world, wheel = zoom (field of view), Z / X = tilt the
 * horizon, R = zoom and tilt back to normal, F9 = PNG in screenshots\ (src/ui/tod_photo.cpp). F6 off always restarts the world.
 * F11: the effect viewer (tod_viewer_*): same camera, turning around a pivot, with the world stopped by time_set_scale(0).
 * TOD_FREECAM_TEST: scripted keys, see test_keys().
 * TOD_FREECAM_LOG=1: for 3 s from the first main-camera call (and again at each F6 on) prints every call and calls per frame.
 */
#include "ppu_recomp.h"
#include "win32_compat.h"      /* GetAsyncKeyState, GetModuleHandleA */
#include "stubs/tod_freecam.h"
#include "stubs/tod_freecam_path.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

void func_00599480_lifted(ppu_context* ctx);
void tod_fov_poll(ppu_context* ctx);        /* aspect_hor.cpp: TOD_FOV changed from a menu */

extern "C" {
int64_t sys_memory_allocate(ppu_context* ctx);
int tod_photo_take(void);                      /* src/ui/tod_photo.cpp */
void tod_photo_notice(const char* text, int ms);
void rsx_host_mouse_capture(int on);
void rsx_host_mouse_take_motion(int* dx, int* dy);
int rsx_host_mouse_take_wheel(void);
int tod_player_pos(float p[3]);                /* tod_cheat.cpp */
void tod_lua_enqueue(const char* chunk);       /* tod_cheat.cpp */
void tod_lua_arm(void);                        /* tod_cheat.cpp */
extern volatile int g_cellPad_input_block;     /* cellPad.c */
}

namespace {

const uint32_t kMainCam = 0x1072BB80u;
const uint32_t kFrameCounter = 0x10731D00u + 0xD0u;   /* the Timer's frame count (docs/CAMERA.md 1) */

const float kSpeed = 6.0f;           /* world units per second (the follow camera sits 7.5 from Ratchet) */
const float kFast = 4.0f;            /* Shift */
const float kStickLook = 2.2f;       /* rad/s at full right stick */
const float kMouseLook = 0.0025f;    /* rad per mouse count at TOD_MOUSE_SENS 1 */
const float kRoll = 0.6f;            /* rad/s, Z / X */
const float kZoomMin = 0.5f, kZoomMax = 12.0f;
const float kPitchMax = 1.55f;       /* just short of straight up/down, where yaw stops meaning anything */
const float kDeg = 3.14159265f / 180.0f;
const char kRecordFile[] = "log\\freecam_path.txt";
const size_t kMaxKeys = 4096;
/* The y offset of the HUD's UI-units -> pixels transform (0x10724BF4: x offset, x scale, y offset, y scale), written by
 * func_00660CD8 and read by the HUD's quad writers 65B468 / 65F5A8 (y pixel = y * scale + offset). */
const uint32_t kHudYOffset = 0x10724BFCu;
const float kHudAway = -8192.0f;     /* above any screen */

bool env_on(const char* name) { const char* e = getenv(name); return e && e[0] == '1'; }
std::atomic<int> s_enabled{ -1 };             /* TOD_FREECAM: from the environment, then from the menu */
bool enabled() { int v = s_enabled.load(); if (v < 0) { v = env_on("TOD_FREECAM"); int e = -1; if (!s_enabled.compare_exchange_strong(e, v)) v = e; } return v > 0; }
bool logging() { static const bool on = env_on("TOD_FREECAM_LOG"); return on; }

/* Pad thread -> camera thread. */
struct Input {
    float fwd = 0, side = 0, up = 0;         /* held, -1..1 */
    float turn_rate = 0, tilt_rate = 0;      /* held stick, rad/s (+ = right, + = up) */
    float turn = 0, tilt = 0;                /* mouse, rad, accumulated until the camera takes it */
    bool fast = false;
    float roll_rate = 0;                     /* held, -1..1 (+ = clockwise) */
    float zoom = 0;                          /* wheel notches, accumulated like the mouse */
    bool level = false;                      /* R: zoom and tilt back to normal */
    std::chrono::steady_clock::time_point stamp{};
};
std::mutex s_lock;
Input s_in;
std::atomic<bool> s_active{ false };
std::atomic<uint32_t> s_activation{ 0 };     /* bumped at each F6 on: the camera restarts from the game's matrix */
std::chrono::steady_clock::time_point s_on_time;   /* under s_lock: the last F6 on, time 0 of the path */
std::atomic<bool> s_view{ false };           /* the viewer is open: applied by the pad thread, see tod_freecam_input */
std::atomic<bool> s_view_frozen{ false };
std::atomic<bool> s_photo_frozen{ false };   /* Space: what the world goes back to when the viewer closes over the free camera */
struct View { float turn = 0, tilt = 0, pan_x = 0, pan_y = 0, zoom = 0; bool start = false, center = false; };
View s_view_in;                              /* under s_lock: accumulated until the camera takes it */
std::atomic<bool> s_record{ false };         /* F3 pressed (pad thread), written by the camera thread */

static inline float rdf(uint32_t a) { uint32_t u = vm_read32(a); float f; memcpy(&f, &u, 4); return f; }
static inline void  wrf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }
static inline float sign_of(float f) { return f < 0.0f ? -1.0f : 1.0f; }

/* ---- TOD_FREECAM_LOG ---- */
void log_call(uint32_t cam, uint32_t mtx)
{
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    static uint32_t seen_activation, frame, calls, main_calls, lines;
    static std::chrono::steady_clock::time_point until;
    static bool armed;
    const auto now = std::chrono::steady_clock::now();
    const uint32_t act = s_activation.load();
    if (cam == kMainCam && (!armed || act != seen_activation)) {
        armed = true; seen_activation = act; until = now + std::chrono::seconds(3);
        frame = vm_read32(kFrameCounter); calls = main_calls = lines = 0;
    }
    if (!armed || now > until || lines >= 2000) return;   /* the cap: a scene with many cameras must not flood the log */
    const uint32_t f = vm_read32(kFrameCounter);
    if (f != frame) {
        fprintf(stderr, "[freecam-log] frame %u: %u calls, %u on the main camera\n", frame, calls, main_calls);
        frame = f; calls = main_calls = 0;
    }
    calls++;
    if (cam == kMainCam) main_calls++;
    lines++;
    float v[16];
    for (int i = 0; i < 16; i++) v[i] = rdf(mtx + 4u * i);
    fprintf(stderr, "[freecam-log] frame %u r3=%08X r4=%08X P00 %.4f P11 %.4f Pw %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | "
                    "%.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f\n", f, cam, mtx,
            (double)rdf(cam + 0x110), (double)rdf(cam + 0x124), (double)rdf(cam + 0x13C),
            (double)v[0], (double)v[1], (double)v[2], (double)v[3], (double)v[4], (double)v[5], (double)v[6], (double)v[7],
            (double)v[8], (double)v[9], (double)v[10], (double)v[11], (double)v[12], (double)v[13], (double)v[14], (double)v[15]);
}

/* ---- the camera (camera thread only) ---- */
struct FreeCam {
    uint32_t activation = 0;                 /* 0 = not started */
    float pos[3], yaw, pitch;                /* forward = (cos p sin y, sin p, cos p cos y) */
    float sr, su, sf;                        /* matrix row = sign * screen right / up / forward */
    float hand;                              /* screen right = hand * (-cos y, 0, sin y) */
    float m[16];
    float pivot[3], dist, p11;               /* viewer */
    float roll = 0, zoom = 1;                /* photo mode */
    std::chrono::steady_clock::time_point last;
};
FreeCam s_cam;

/* A guest buffer of our own for the matrix (64 KB once, as coll_sync.cpp does); 0 if the guest heap refuses. */
uint32_t scratch(ppu_context* ctx)
{
    static uint32_t buf;
    static bool tried;
    if (tried) return buf;
    tried = true;
    ppu_context fake;
    memset(&fake, 0, sizeof fake);
    const uint32_t out = (uint32_t)ctx->gpr[1] - 0x800u;   /* a throwaway word below the caller's stack pointer */
    vm_write32(out, 0);
    fake.gpr[3] = 0x10000; fake.gpr[4] = 0x200; fake.gpr[5] = out;
    sys_memory_allocate(&fake);
    buf = vm_read32(out);
    fprintf(stderr, "[freecam] matrix buffer at guest 0x%08X\n", buf);
    return buf;
}

std::vector<tod_path::Key> s_path;          /* camera thread only */

/* TOD_FREECAM_PATH, read at each F6 on. A bad line is skipped with one log line. */
void load_path()
{
    s_path.clear();
    const char* name = getenv("TOD_FREECAM_PATH");
    if (!name || !*name) return;
    FILE* f = fopen(name, "r");
    if (!f) { fprintf(stderr, "[freecam] path %s: cannot open, manual camera\n", name); return; }
    char line[256];
    for (int n = 1; s_path.size() < kMaxKeys && fgets(line, sizeof line, f); n++) {
        const bool cut = !strchr(line, '\n') && !feof(f);
        if (cut) for (int c = fgetc(f); c != EOF && c != '\n'; c = fgetc(f)) {}
        const char* p = line;
        if (n == 1 && !strncmp(p, "\xEF\xBB\xBF", 3)) p += 3;   /* UTF-8 BOM */
        tod_path::Key k;
        const tod_path::Line kind = tod_path::parse_line(p, &k);
        if (cut && !strchr(line, '#')) { fprintf(stderr, "[freecam] path line %d too long: skipped\n", n); continue; }
        if (kind == tod_path::kBlank) continue;
        if (kind == tod_path::kBad || !tod_path::add(s_path, k)) {
            fprintf(stderr, "[freecam] path line %d skipped (%s)\n", n, kind == tod_path::kBad ? "bad" : "time does not increase");
            continue;
        }
    }
    fclose(f);
    fprintf(stderr, "[freecam] path %s: %u points\n", name, (unsigned)s_path.size());
}

/* Take position and direction from the game's matrix. False (nothing changed) if it is not a usable one. */
bool start(uint32_t cam, uint32_t mtx)
{
    float m[16];
    for (int i = 0; i < 16; i++) { m[i] = rdf(mtx + 4u * i); if (!isfinite(m[i])) return false; }
    const float sr = sign_of(rdf(cam + 0x110)), su = sign_of(rdf(cam + 0x124)), sf = sign_of(rdf(cam + 0x13C));
    const float f[3] = { sf * m[8], sf * m[9], sf * m[10] };
    const float len = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(len > 0.5f && len < 2.0f)) return false;   /* not a camera basis */
    s_cam.sr = sr; s_cam.su = su; s_cam.sf = sf;
    s_cam.p11 = fabsf(rdf(cam + 0x124));
    s_cam.roll = 0.0f; s_cam.zoom = 1.0f;
    memcpy(s_cam.m, m, sizeof m);
    memcpy(s_cam.pos, m + 12, sizeof s_cam.pos);
    float y = f[1] / len;
    y = y < -1.0f ? -1.0f : y > 1.0f ? 1.0f : y;
    s_cam.pitch = asinf(y);
    s_cam.pitch = s_cam.pitch < -kPitchMax ? -kPitchMax : s_cam.pitch > kPitchMax ? kPitchMax : s_cam.pitch;
    s_cam.yaw = atan2f(f[0], f[2]);
    s_cam.hand = sign_of(sr * (m[0] * -cosf(s_cam.yaw) + m[2] * sinf(s_cam.yaw)));
    s_cam.last = std::chrono::steady_clock::now();
    load_path();
    fprintf(stderr, "[freecam] from r4=%08X pos %.2f %.2f %.2f yaw %.2f pitch %.2f signs %+.0f %+.0f %+.0f hand %+.0f, game up.y %.2f\n",
            mtx, (double)m[12], (double)m[13], (double)m[14], (double)s_cam.yaw, (double)s_cam.pitch,
            (double)sr, (double)su, (double)sf, (double)s_cam.hand, (double)(su * m[5]));
    return true;
}

float clamp_pitch(float p) { return p < -kPitchMax ? -kPitchMax : p > kPitchMax ? kPitchMax : p; }

/* The viewer's camera: choose the pivot when it opens or on request, then turn, slide and zoom around it. */
void step_view(const View& in)
{
    float f[3] = { cosf(s_cam.pitch) * sinf(s_cam.yaw), sinf(s_cam.pitch), cosf(s_cam.pitch) * cosf(s_cam.yaw) };
    if (in.start || in.center) {
        float r[3];
        bool on_ratchet = tod_player_pos(r) != 0;
        float d[3] = { 0, 0, 0 }, len = 0, ahead = 0;
        if (on_ratchet) {
            r[1] += 1.0f;                    /* his chest */
            for (int i = 0; i < 3; i++) { d[i] = r[i] - s_cam.pos[i]; len += d[i] * d[i]; ahead += d[i] * f[i]; }
            len = sqrtf(len);
            if (len < 0.1f || (!in.center && (len > 15.0f || ahead < 0.5f * len))) on_ratchet = false;   /* a cutscene looks elsewhere */
        }
        if (on_ratchet) {
            memcpy(s_cam.pivot, r, sizeof r);
            s_cam.dist = len < 15.0f ? len : 5.0f;
            s_cam.yaw = atan2f(d[0], d[2]);
            s_cam.pitch = clamp_pitch(asinf(d[1] / len));
        } else if (in.start) {
            s_cam.dist = 3.0f;
            for (int i = 0; i < 3; i++) s_cam.pivot[i] = s_cam.pos[i] + f[i] * s_cam.dist;
        }
        fprintf(stderr, "[viewer] pivot %s %.2f %.2f %.2f dist %.2f\n", on_ratchet ? "Ratchet" : "ahead",
                (double)s_cam.pivot[0], (double)s_cam.pivot[1], (double)s_cam.pivot[2], (double)s_cam.dist);
    }
    s_cam.yaw -= s_cam.hand * in.turn;
    s_cam.pitch = clamp_pitch(s_cam.pitch + in.tilt);
    s_cam.dist *= powf(0.88f, in.zoom);
    s_cam.dist = s_cam.dist < 0.3f ? 0.3f : s_cam.dist > 60.0f ? 60.0f : s_cam.dist;
    const float sy = sinf(s_cam.yaw), cy = cosf(s_cam.yaw), sp = sinf(s_cam.pitch), cp = cosf(s_cam.pitch);
    const float r0[3] = { s_cam.hand * -cy, 0.0f, s_cam.hand * sy }, u0[3] = { -sp * sy, cp, -sp * cy };
    const float sl = sinf(s_cam.roll), cl = cosf(s_cam.roll);          /* slide along the tilted screen, as in step() */
    float r[3], u[3];
    for (int i = 0; i < 3; i++) { r[i] = cl * r0[i] - sl * u0[i]; u[i] = cl * u0[i] + sl * r0[i]; }
    const float unit = 2.0f * s_cam.dist / (s_cam.p11 > 0.1f ? s_cam.p11 * s_cam.zoom : 1.0f);   /* the screen height at the pivot */
    f[0] = cp * sy; f[1] = sp; f[2] = cp * cy;
    for (int i = 0; i < 3; i++) {
        s_cam.pivot[i] += unit * (in.pan_y * u[i] - in.pan_x * r[i]);
        s_cam.pos[i] = s_cam.pivot[i] - f[i] * s_cam.dist;
    }
}

float clamp_zoom(float z) { return z < kZoomMin ? kZoomMin : z > kZoomMax ? kZoomMax : z; }

/* The zoom scales P00 and P11 of the main camera's projection, in place: the sky and the effects that read it follow too. The
 * game rebuilds it when it likes (aiming, films): what is found and is not our own last value is the game's, and is kept to be
 * put back. zoom 1 = the game's projection. */
void set_zoom(uint32_t cam, float zoom)
{
    static uint32_t game[2], ours[2];
    static bool on;
    const uint32_t at[2] = { cam + 0x110u, cam + 0x124u };
    if (!on && zoom == 1.0f) return;
    for (int i = 0; i < 2; i++) {
        const uint32_t cur = vm_read32(at[i]);
        if (!on || cur != ours[i]) game[i] = cur;
        float f;
        memcpy(&f, &game[i], 4);
        f *= zoom;
        if (zoom == 1.0f || !isfinite(f)) ours[i] = game[i]; else memcpy(&ours[i], &f, 4);
        if (cur != ours[i]) vm_write32(at[i], ours[i]);
    }
    on = zoom != 1.0f;
}

/* Move by the time really elapsed and rebuild the matrix. */
void step()
{
    const auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - s_cam.last).count();
    s_cam.last = now;
    if (dt > 0.1f) dt = 0.1f;                /* a stall or a load must not throw the camera across the level */
    Input in;
    std::chrono::steady_clock::time_point on_time;
    const bool view = s_view.load();
    View vin;
    {
        std::lock_guard<std::mutex> lk(s_lock);
        in = s_in;
        s_in.turn = s_in.tilt = s_in.zoom = 0;
        s_in.level = false;
        on_time = s_on_time;
        if (view) { vin = s_view_in; s_view_in = View(); }
    }
    if (view) s_path.clear();                /* the viewer takes the camera over from a path */
    if (!s_path.empty()) in = Input();       /* a path drives the camera */
    if (now - in.stamp > std::chrono::milliseconds(200)) in = Input();   /* the pad is no longer polled: nothing is held */

    s_cam.yaw -= s_cam.hand * (in.turn + in.turn_rate * dt);
    s_cam.pitch += in.tilt + in.tilt_rate * dt;
    s_cam.pitch = s_cam.pitch < -kPitchMax ? -kPitchMax : s_cam.pitch > kPitchMax ? kPitchMax : s_cam.pitch;

    if (!s_path.empty()) {
        const tod_path::Key k = tod_path::sample(s_path, std::chrono::duration<double>(now - on_time).count());
        for (int i = 0; i < 3; i++) s_cam.pos[i] = (float)k.v[i];
        s_cam.yaw = (float)k.v[3] * kDeg;
        const float p = (float)k.v[4] * kDeg;
        s_cam.pitch = clamp_pitch(p);
        s_cam.zoom = clamp_zoom((float)k.v[5]);
    }
    if (in.level) { s_cam.roll = 0.0f; s_cam.zoom = 1.0f; }
    s_cam.roll = remainderf(s_cam.roll + in.roll_rate * kRoll * dt, 360.0f * kDeg);
    if (in.zoom != 0.0f) {
        s_cam.zoom = clamp_zoom(s_cam.zoom * powf(1.1f, in.zoom));
        if (fabsf(s_cam.zoom - 1.0f) < 0.02f) s_cam.zoom = 1.0f;      /* back through the middle: exactly the game's */
    }
    if (view) { in = Input(); step_view(vin); }

    const float sy = sinf(s_cam.yaw), cy = cosf(s_cam.yaw), sp = sinf(s_cam.pitch), cp = cosf(s_cam.pitch);
    const float f[3] = { cp * sy, sp, cp * cy };
    const float r[3] = { s_cam.hand * -cy, 0.0f, s_cam.hand * sy };
    const float u[3] = { -sp * sy, cp, -sp * cy };
    const float v = kSpeed * (in.fast ? kFast : 1.0f) * dt;
    for (int i = 0; i < 3; i++) s_cam.pos[i] += v * (in.fwd * f[i] + in.side * r[i]);
    s_cam.pos[1] += v * in.up;
    const float sl = sinf(s_cam.roll), cl = cosf(s_cam.roll);          /* the camera leans to its right: r down, u to the right */
    for (int i = 0; i < 3; i++) {
        s_cam.m[i] = s_cam.sr * (cl * r[i] - sl * u[i]);
        s_cam.m[4 + i] = s_cam.su * (cl * u[i] + sl * r[i]);
        s_cam.m[8 + i] = s_cam.sf * f[i];
        s_cam.m[12 + i] = s_cam.pos[i];
    }
}

/* F3: append the current pose. Time = the previous point's plus the seconds elapsed since it was recorded; the first press of a
 * run continues 2 s after the last point already in the file (0 for an empty one), so the file stays increasing. */
void record_point()
{
    static bool have;
    static double last_t;
    static std::chrono::steady_clock::time_point last;
    const auto now = std::chrono::steady_clock::now();
    bool newline = false;
    double t = have ? last_t + std::chrono::duration<double>(now - last).count() : 0.0;
    if (!have) {
        if (FILE* f = fopen(kRecordFile, "r")) {
            char line[256];
            while (fgets(line, sizeof line, f)) {
                tod_path::Key k;
                const tod_path::Line kind = tod_path::parse_line(line, &k);
                if ((kind == tod_path::kPoint || kind == tod_path::kPointFov) && k.t + 2.0 > t) t = k.t + 2.0;
                newline = !strchr(line, '\n');          /* a hand-edited last line without one */
            }
            fclose(f);
        }
    }
#ifdef _WIN32
    CreateDirectoryA("log", NULL);
#endif
    FILE* f = fopen(kRecordFile, "a");
    if (!f) { fprintf(stderr, "[freecam] cannot write %s\n", kRecordFile); return; }
    fprintf(f, "%s%.3f %.3f %.3f %.3f %.2f %.2f %.3f\n", newline ? "\n" : "", t, (double)s_cam.pos[0], (double)s_cam.pos[1],
            (double)s_cam.pos[2], (double)remainderf(s_cam.yaw / kDeg, 360.0f), (double)(s_cam.pitch / kDeg), (double)s_cam.zoom);
    fclose(f);
    have = true; last_t = t; last = now;
    fprintf(stderr, "[freecam] point t=%.3f added to %s\n", t, kRecordFile);
}

static bool s_restore;   /* game thread: the free camera has changed the main camera and must still put it back */

/* The main camera's call: point r4 at our matrix while the free camera is on. */
void apply(ppu_context* ctx, uint32_t cam)
{
    const uint32_t mtx = (uint32_t)ctx->gpr[4];
    /* If the game ever passes camera+0xD0 itself as the source, our copy there would feed back into it: keep the
     * original and put it back once, when the free camera goes off. */
    static float saved[16];
    static bool aliased;
    tod_freecam_hud();
    if (!s_active.load()) {
        s_cam.activation = 0;
        set_zoom(cam, 1.0f);
        if (aliased && mtx == cam + 0xD0u) for (int i = 0; i < 16; i++) wrf(mtx + 4u * i, saved[i]);
        aliased = false;
        s_restore = false;
        return;
    }
    const uint32_t buf = scratch(ctx);
    if (!buf) return;                        /* no buffer: the game's camera stays */
    const uint32_t act = s_activation.load();
    if (s_cam.activation != act) {
        set_zoom(cam, 1.0f);                 /* off and on again between two calls: start() must see the game's projection */
        if (!start(cam, mtx)) {              /* retried at the next call */
            static uint32_t told;
            if (told != act) { told = act; fprintf(stderr, "[freecam] r4=%08X is not a camera matrix: game camera kept\n", mtx); }
            return;
        }
        s_cam.activation = act;
        if (mtx == cam + 0xD0u && !aliased) { aliased = true; memcpy(saved, s_cam.m, sizeof saved); }
    }
    s_restore = true;
    step();
    set_zoom(cam, s_cam.zoom);
    if (s_record.exchange(false)) record_point();
    for (int i = 0; i < 16; i++) wrf(buf + 4u * i, s_cam.m[i]);
    ctx->gpr[4] = buf;
}

/* ---- input (pad thread) ---- */
/* The real pad's sticks, -1..1. The pad is blocked for the game while the camera is on and cellPad has no getter for the
 * sticks, so they are read from the SDL2 the runtime already loaded and opened (nothing is linked or opened here). */
void read_sticks(float axis[4])
{
    axis[0] = axis[1] = axis[2] = axis[3] = 0.0f;
#ifdef _WIN32
    typedef int (*NumFn)(void);
    typedef int32_t (*IdFn)(int);
    typedef void* (*FromIdFn)(int32_t);
    typedef int16_t (*AxisFn)(void*, int);
    static NumFn num; static IdFn id; static FromIdFn from; static AxisFn get; static bool tried;
    if (!tried) {
        tried = true;
        if (HMODULE m = GetModuleHandleA("SDL2.dll")) {
            num = (NumFn)GetProcAddress(m, "SDL_NumJoysticks");
            id = (IdFn)GetProcAddress(m, "SDL_JoystickGetDeviceInstanceID");
            from = (FromIdFn)GetProcAddress(m, "SDL_GameControllerFromInstanceID");
            get = (AxisFn)GetProcAddress(m, "SDL_GameControllerGetAxis");
        }
        if (!(num && id && from && get)) fprintf(stderr, "[freecam] no SDL2: keyboard and mouse only\n");
    }
    if (!(num && id && from && get)) return;
    const int n = num();
    for (int j = 0; j < n; j++) {
        void* pad = from(id(j));
        if (!pad) continue;
        for (int a = 0; a < 4; a++) {        /* SDL axes: left x, left y, right x, right y */
            const float v = get(pad, a) / 32767.0f, mag = fabsf(v);
            if (mag <= 0.2f) continue;       /* dead zone: a resting stick must not drift the camera */
            const float out = sign_of(v) * ((mag > 1.0f ? 1.0f : mag) - 0.2f) / 0.8f;
            if (fabsf(out) > fabsf(axis[a])) axis[a] = out;
        }
    }
#endif
}

/* TOD_FREECAM_TEST="60:F6,62-64:W,66-67:R": keys held for these seconds after the first poll, for unattended runs (the window
 * may stay in the background). R = look right, SPACE = stop / restart the world, F9 = photo, + / - = one wheel notch, Z / X = tilt,
 * 0 = the R key. Times are ranges, or one time = 0.15 s. */
struct TestKey { double from, to; int vk; };
const std::vector<TestKey>& test_keys()
{
    static const std::vector<TestKey> keys = [] {
        std::vector<TestKey> v;
        const char* p = getenv("TOD_FREECAM_TEST");
        while (p && *p) {
            char* e;
            TestKey k;
            k.from = strtod(p, &e);
            if (e == p) break;
            k.to = *e == '-' ? strtod(e + 1, &e) : k.from + 0.15;
            if (*e != ':' || !e[1]) break;
            k.vk = e[1] == 'F' && e[2] == '6' ? VK_F6 : e[1] == 'F' && e[2] == '9' ? VK_F9 : !strncmp(e + 1, "SPACE", 5) ? VK_SPACE
                                                                                                    : (unsigned char)e[1];
            v.push_back(k);
            p = strchr(e, ',');
            if (p) ++p;
        }
        return v;
    }();
    return keys;
}
bool test_key(int vk)
{
    if (test_keys().empty()) return false;
    static const auto t0 = std::chrono::steady_clock::now();
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    for (const TestKey& k : test_keys())
        if (k.vk == vk && t >= k.from && t < k.to) return true;
    return false;
}

bool test_press(int vk, bool* was) { const bool d = test_key(vk), p = d && !*was; *was = d; return p; }

bool key(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
float clamp1(float v) { return v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v; }

}  // namespace

void tod_freecam_unzoom(void) { set_zoom(kMainCam, 1.0f); }

void func_00599480(ppu_context* ctx)
{
    if ((uint32_t)ctx->gpr[3] == kMainCam) tod_fov_poll(ctx);
    if (enabled() || s_restore || logging()) {
        const uint32_t cam = (uint32_t)ctx->gpr[3];
        if (logging()) log_call(cam, (uint32_t)ctx->gpr[4]);
        if ((enabled() || s_restore) && cam == kMainCam) apply(ctx, cam);   /* once more after an off in the menu */
    }
    func_00599480_lifted(ctx);
}

static std::atomic<bool> s_hud_moved{ false };   /* stays true after an off in the menu until the HUD is back */

extern "C" void tod_freecam_hud(void)
{
    if (!enabled() && !s_hud_moved.load()) return;
    static const bool keep = env_on("TOD_FREECAM_HUD");
    if (keep) return;
    static std::mutex m;
    static float saved;
    std::atomic<bool>& moved = s_hud_moved;
    std::lock_guard<std::mutex> lk(m);
    const float cur = rdf(kHudYOffset);
    if (s_active.load()) {
        if (cur != kHudAway) { saved = cur; moved = true; wrf(kHudYOffset, kHudAway); }   /* again if the game rewrote it */
    } else if (moved) {
        if (cur == kHudAway) wrf(kHudYOffset, saved);
        moved = false;
    }
}

extern "C" int tod_teleport_open(void);   /* tod_overlay.cpp */

extern "C" void tod_freecam_hold(void)
{
    if (!s_active.load()) return;
    rsx_host_mouse_capture(0);
    std::lock_guard<std::mutex> lk(s_lock);
    s_in = Input();
}

extern "C" void rsx_tune_set_frozen(int on);   /* rsx_tune.h */
extern "C" int rsx_tune_on(void);
/* The viewer's sliders are in the text of the shaders, decided at the start: turned on from the menu, the free camera works at
 * once and the viewer from the next start. */
extern "C" int tod_viewer_allowed(void) { return enabled() && rsx_tune_on() ? 1 : 0; }
extern "C" void tod_freecam_set(const char* v) { s_enabled.store(v && v[0] == '1'); }
extern "C" int tod_freecam_active(void) { return s_active.load() ? 1 : 0; }
extern "C" int tod_viewer_open(void) { return s_view.load() ? 1 : 0; }
extern "C" int tod_viewer_frozen(void) { return s_view_frozen.load() ? 1 : 0; }
extern "C" void tod_viewer_freeze(int on)
{
    static std::mutex m;                     /* window and render threads: the queue must keep the order of the flag */
    std::lock_guard<std::mutex> lk(m);
    if (!s_view.load() && !s_active.load()) on = 0;   /* never leave the world stopped behind a closed viewer or free camera */
    rsx_tune_set_frozen(on);
    if (s_view_frozen.exchange(on != 0) != (on != 0)) tod_lua_enqueue(on ? "time_set_scale(0)" : "time_set_scale(1)");
}
/* A level change is on its way: neither photo mode nor the viewer may keep the world stopped. */
extern "C" void tod_freecam_world_go(void)
{
    s_photo_frozen.store(false);
    tod_viewer_freeze(0);
}
extern "C" void tod_viewer_set(int on)
{
    if (on && !enabled()) return;
    {
        std::lock_guard<std::mutex> lk(s_lock);
        if (s_view.load() == (on != 0)) return;
        s_view_in = View();
        s_view_in.start = on != 0;
        s_view.store(on != 0);
    }
    tod_viewer_freeze(on || s_photo_frozen.load());
    fprintf(stderr, "[viewer] %s\n", on ? "open" : "closed");
}
extern "C" void tod_viewer_center(void) { std::lock_guard<std::mutex> lk(s_lock); s_view_in.center = true; }
extern "C" void tod_viewer_orbit(float turn, float tilt) { std::lock_guard<std::mutex> lk(s_lock); s_view_in.turn += turn; s_view_in.tilt += tilt; }
extern "C" void tod_viewer_pan(float x, float y) { std::lock_guard<std::mutex> lk(s_lock); s_view_in.pan_x += x; s_view_in.pan_y += y; }
extern "C" void tod_viewer_zoom(float steps) { std::lock_guard<std::mutex> lk(s_lock); s_view_in.zoom += steps; }

namespace {
void set_active(bool on)                     /* pad thread */
{
    int dx, dy;
    rsx_host_mouse_take_motion(&dx, &dy);    /* motion from before the toggle is not a look */
    {
        std::lock_guard<std::mutex> lk(s_lock);
        s_in = Input();
        if (on) s_on_time = std::chrono::steady_clock::now();
    }
    s_record.store(false);
    if (on) s_activation.fetch_add(1);
    s_active.store(on);
    s_photo_frozen.store(false);
    if (!on && !s_view.load()) tod_viewer_freeze(0);
    if (on && !s_view.load()) tod_photo_notice("Photo mode   Space: stop / start the world   Wheel: zoom   Z / X: tilt   R: reset   F9: take photo   F6: back to the game", 6000);
    else tod_photo_notice("", 0);
    if (!on) rsx_host_mouse_capture(0);      /* TOD_MOUSE takes it again at its next poll */
    fprintf(stderr, "[freecam] %s\n", on ? "on" : "off");
}
}  // namespace

extern "C" int tod_freecam_input(int focused, CellPadHostInput* out)
{
    (void)out;   /* the caller hands it over neutral and it stays so */
    static bool was_down, record_was_down, blocking;
    if (!enabled()) {                        /* perhaps turned off in the menu while it was in use */
        if (s_view.load()) tod_viewer_set(0);
        if (s_active.load()) set_active(false);
        if (blocking) { blocking = false; g_cellPad_input_block = 0; }
        return 0;
    }
    tod_lua_arm();                           /* so that the viewer stops the world at once */
    const bool down = (focused && key(VK_F6)) || test_key(VK_F6);
    if (tod_teleport_open()) {   /* the F5 menu owns the mouse and g_cellPad_input_block: no toggle, camera held still */
        was_down = down;
        if (!s_active.load()) return 0;
        if (s_photo_frozen.exchange(false) && !s_view.load()) tod_viewer_freeze(0);   /* a teleport needs the world running */
        tod_freecam_hold();
        return 1;
    }
    /* The viewer needs the free camera on: it turns it on itself and, if so, off again when it closes. */
    static bool view_was, view_turned_on;
    const bool view = s_view.load();
    if (view != view_was) {
        view_was = view;
        if (view) { view_turned_on = !s_active.load(); if (view_turned_on) set_active(true); }
        else {
            int dx, dy;
            rsx_host_mouse_take_motion(&dx, &dy);
            if (view_turned_on && s_active.load()) set_active(false);
        }
    }
    if (view) {                              /* its window owns keyboard and mouse */
        was_down = down;
        tod_freecam_hold();
        g_cellPad_input_block = 1;
        blocking = true;
        return 1;
    }
    if (down && !was_down) set_active(!s_active.load());
    was_down = down;
    if (!s_active.load()) {
        if (blocking) { blocking = false; g_cellPad_input_block = 0; }
        return 0;
    }
    /* Set at every poll, not only at the toggle: the F1 page and the save picker clear the same flag when they close. */
    g_cellPad_input_block = 1;
    blocking = true;

    const bool record_down = focused && key(VK_F3);
    if (record_down && !record_was_down) s_record.store(true);
    record_was_down = record_down;

    static bool space_was, photo_was, level_was, t_space, t_photo, t_level, t_in, t_out;
    const bool space_down = focused && key(VK_SPACE), photo_down = focused && key(VK_F9), level_down = focused && key('R');
    const bool do_space = (space_down && !space_was) | test_press(VK_SPACE, &t_space);
    const bool do_photo = (photo_down && !photo_was) | test_press(VK_F9, &t_photo);
    const bool do_level = (level_down && !level_was) | test_press('0', &t_level);
    const int notches = (int)test_press('+', &t_in) - (int)test_press('-', &t_out);
    space_was = space_down; photo_was = photo_down; level_was = level_down;
    if (do_space) {
        const bool stop = !s_photo_frozen.load();
        s_photo_frozen.store(stop);
        tod_viewer_freeze(stop);
        fprintf(stderr, "[freecam] world %s\n", stop ? "stopped" : "running");
    }
    if (do_photo) tod_photo_take();

    float axis[4];
    read_sticks(axis);
    int dx = 0, dy = 0;
    rsx_host_mouse_capture(focused ? 1 : 0);
    rsx_host_mouse_take_motion(&dx, &dy);
    int wheel = rsx_host_mouse_take_wheel();
    if (!focused) dx = dy = wheel = 0;
    float sens = 1.0f;
    if (const char* e = getenv("TOD_MOUSE_SENS")) { const double v = atof(e); if (v > 0.01 && v < 100.0) sens = (float)v; }
    const float inv = env_on("TOD_MOUSE_INVERT_Y") ? -1.0f : 1.0f;
    const float kf = (focused ? (float)(key('W') - key('S')) : 0.0f) + (float)(test_key('W') - test_key('S'));
    const float ks = (focused ? (float)(key('D') - key('A')) : 0.0f) + (float)(test_key('D') - test_key('A'));
    const float ku = (focused ? (float)(key('Q') - key('E')) : 0.0f) + (float)(test_key('Q') - test_key('E'));

    std::lock_guard<std::mutex> lk(s_lock);
    s_in.fwd = clamp1(kf - axis[1]);           /* stick y: + is towards the player */
    s_in.side = clamp1(ks + axis[0]);
    s_in.up = clamp1(ku);
    s_in.turn_rate = (axis[2] + (float)test_key('R')) * kStickLook;
    s_in.tilt_rate = -axis[3] * kStickLook;
    s_in.turn += dx * kMouseLook * sens;
    s_in.tilt -= dy * kMouseLook * sens * inv;
    s_in.fast = focused && key(VK_SHIFT);
    s_in.roll_rate = (focused ? (float)(key('X') - key('Z')) : 0.0f) + (float)(test_key('X') - test_key('Z'));
    s_in.zoom += (float)(wheel + notches);
    if (do_level) { s_in.level = true; s_in.zoom = 0; }
    s_in.stamp = std::chrono::steady_clock::now();
    return 1;
}
