/*
 * tod_mouse_cam.cpp -- TOD_MOUSE_DIRECT=1 (with TOD_MOUSE=1): mouse motion turns the game's follow camera itself instead of
 * pushing the right stick, so the stick's dead zone, top turn speed and pitch smoothing do not apply (issue #22). Off by default.
 *
 * The follow camera (static analysis of the lifted code; docs/CAMERA.md 2):
 *   func_000713B0(camera, hero)                    the per-frame update; returns early in pause / weapon wheel
 *     func_00070CF8(out, camera, hero, target)     reads the stick (camera+0x74), turns the orbit offset; out -> camera+0xE0
 *       func_0006D4A8(camera, x) -> f1             yaw speed, rad/s. Applied as f1 * dt, dt = the float at 0x10731DA4
 *       func_0006D518(camera, target, y) -> f1     the pitch to aim for, rad; the camera closes on it at rate 1.5 /s
 *   camera+0xE0: offset of the orbit (x, y, z, w). Its elevation over the hero's up vector (hero+0xA0) is the current pitch:
 *   there is no stored yaw or pitch angle.
 *   camera+0x10: its world matrix (position at camera+0x40). The main render camera (0x1072BB80) keeps the matrix on screen at
 *   +0xD0: the follow camera is on screen when the two agree. (func_0006CEE8 never ran in play, runs ms1 / ms2.)
 * Yaw: counts -> radians -> added to func_0006D4A8's speed as radians / dt, so the turn does not depend on the frame rate.
 * Pitch: a mouse offset on top of func_0006D518's target; the same step is applied to camera+0xE0 before the game reads it, so
 * the movement is immediate (the game's smoothing sees no difference). The game's limits (-35 / +50 degrees) are kept.
 * Signs come from the game's own functions, so its camera invert options still apply; TOD_MOUSE_INVERT_Y on top.
 *
 * Active only while the follow camera is updating AND on screen, the game mode word is 0 and no in-engine cutscene plays.
 * Otherwise host_input.cpp keeps feeding the right stick as before.
 * TOD_MOUSE_LOG=1: a line per second with the state.
 *
 * The three functions are renamed *_lifted (tod_lift_rename in CMakeLists.txt).
 */
#include "ppu_recomp.h"
#include "win32_compat.h"      /* GetEnvironmentVariableA */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <atomic>
#include <chrono>

void func_00070CF8_lifted(ppu_context* ctx);
void func_0006D4A8_lifted(ppu_context* ctx);
void func_0006D518_lifted(ppu_context* ctx);

namespace {

const uint32_t kModeWord  = 0x10731D00u;          /* 0 play, 2 pause menu or weapon wheel */
const uint32_t kCinematic = 0x101B88E0u + 0x74u;  /* 1 while an in-engine cutscene plays (tod_dualsense.cpp) */

const float kRadPerCount = 0.0025f;   /* at TOD_MOUSE_SENS 1; the free camera's figure */
const uint32_t kMainCamMatrix = 0x1072BB80u + 0xD0u;
const int64_t kFreshMs = 150;         /* older than this: the camera is not running / not on screen */
const int64_t kYawHoldMs = 250;       /* after a movement, the game's auto-follow stays off */

bool env_on(const char* name) { char b[8]; const DWORD n = GetEnvironmentVariableA(name, b, sizeof b); return n > 0 && n < sizeof b && b[0] == '1'; }
bool enabled() { return env_on("TOD_MOUSE_DIRECT"); }   /* each time: the menus change it */
bool logging() { static const bool on = env_on("TOD_MOUSE_LOG"); return on; }

int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/* Pad thread -> camera thread. */
std::atomic<int> s_dx{ 0 }, s_dy{ 0 };
std::atomic<float> s_sens{ 1.0f };
std::atomic<bool> s_invert{ false }, s_reset{ false };
/* Camera thread -> pad thread. */
std::atomic<uint32_t> s_follow_cam{ 0 };
std::atomic<float> s_gap{ -1.0f }, s_turn{ -2.0f };   /* follow camera to the one on screen: distance, cosine of the angle (log) */
std::atomic<int64_t> s_updated{ -100000 }, s_shown{ -100000 };
std::atomic<int64_t> s_menu_at{ -100000 };   /* pad thread: last time the pause menu or the wheel was open */

/* Camera thread only. */
struct Call {                  /* the func_00070CF8 call in progress */
    bool in = false;
    uint32_t cam = 0, hero = 0;
    float yaw = 0, pitch = 0;  /* this call's mouse movement, rad: + = mouse right, + = mouse down */
};
Call s_call;
const float kMenuJump = 0.5f;
const float kJump = 8.0f;      /* units between two calls: running and grinding stay well below */
float s_pitch_off = 0.0f;      /* the mouse's pitch over the game's default, rad */
int64_t s_moved = -100000;

static inline float rdf(uint32_t a) { uint32_t u = vm_read32(a); float f; memcpy(&f, &u, 4); return f; }
static inline void  wrf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Sets the game's "camera stick in use" bit, as the stick does. */
void stick_in_use(uint32_t toc)
{
    const uint32_t flags = vm_read32(toc - 0x533Cu) + 0x5528u;
    vm_write64(flags, vm_read64(flags) | 0x10u);
}

/* Is the follow camera the one on screen? The camera object holds its own matrix at +0x10 (position at +0x40), read
 * live next to the main one: 0.02 units and cosine 1.000 apart while it is the one drawn. The tolerance covers shake. */
bool on_screen(uint32_t cam)
{
    if (cam < 0x10000000u || cam >= 0xD0000000u) return false;
    const uint32_t m = cam + 0x10u;
    float gap = 0.0f, turn = 2.0f;
    for (int i = 0; i < 3; i++) {
        const float d = rdf(m + 0x30u + 4u * i) - rdf(kMainCamMatrix + 0x30u + 4u * i);
        gap += d * d;
        float dot = 0.0f;   /* row i of both: an axis of the camera, unit length */
        for (int k = 0; k < 3; k++) dot += rdf(m + 0x10u * i + 4u * k) * rdf(kMainCamMatrix + 0x10u * i + 4u * k);
        if (!(dot >= turn) && turn == turn) turn = dot;   /* a NaN, once in, stays and fails the test */
    }
    gap = sqrtf(gap);
    s_gap = gap;
    s_turn = turn;
    return gap < 0.5f && turn > 0.98f;
}

/* The lifted leaf function on a copy of the registers with another stick value: it only reads guest memory. */
float probe(void (*fn)(ppu_context*), const ppu_context* ctx, double stick)
{
    ppu_context c = *ctx;
    c.fpr[1] = stick;
    fn(&c);
    return (float)c.fpr[1];
}

/* Raise (d > 0) the orbit offset by d radians over the hero's up vector, keeping its length and heading. */
void tilt_offset(uint32_t cam, uint32_t hero, float d)
{
    const uint32_t va = cam + 0xE0u, ua = hero + 0xA0u;
    const float v[3] = { rdf(va), rdf(va + 4), rdf(va + 8) };
    const float u[3] = { rdf(ua), rdf(ua + 4), rdf(ua + 8) };
    const float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    const float vert = v[0] * u[0] + v[1] * u[1] + v[2] * u[2];
    const float h[3] = { v[0] - u[0] * vert, v[1] - u[1] * vert, v[2] - u[2] * vert };
    const float hl = sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
    if (!(len > 1e-3f && hl > 1e-3f)) return;
    const float el = clampf(atan2f(vert, hl) + d, -1.55f, 1.55f);   /* short of straight up/down: the heading survives */
    const float ch = cosf(el) * len / hl, sv = sinf(el) * len;
    for (int i = 0; i < 3; i++) wrf(va + 4u * i, h[i] * ch + u[i] * sv);
}

}  // namespace

/* Pad thread, each poll with the mouse on. Nonzero: the camera takes the motion, the right stick must not. */
extern "C" int tod_mouse_cam_feed(int dx, int dy, double sens, int invert_y)
{
    if (!enabled()) return 0;
    const int64_t t = now_ms();
    const uint32_t mode = vm_read32(kModeWord), cut = vm_read32(kCinematic);
    if (mode) s_menu_at = t;
    const bool active = t - s_updated.load() < kFreshMs && t - s_shown.load() < kFreshMs && mode == 0 && cut == 0;
    if (logging()) {
        static int64_t next;
        if (t >= next) {
            next = t + 1000;
            fprintf(stderr, "[mcam] active %d: follow cam 0x%08X updated %lld ms ago, on screen %lld ms ago (gap %.2f, cos %.3f), mode %u cutscene %u\n",
                    (int)active, s_follow_cam.load(), (long long)(t - s_updated.load()), (long long)(t - s_shown.load()), s_gap.load(), s_turn.load(), mode, cut);
        }
    }
    if (!active) { s_dx = 0; s_dy = 0; return 0; }
    s_sens = (float)sens;
    s_invert = invert_y != 0;
    s_dx += dx;
    s_dy += dy;
    return 1;
}

/* The mouse was switched off: give the camera back its own pitch. */
extern "C" void tod_mouse_cam_reset(void)
{
    s_dx = 0; s_dy = 0;
    s_reset = true;
}

void func_00070CF8(ppu_context* ctx)
{
    if (!enabled()) { s_pitch_off = 0.0f; func_00070CF8_lifted(ctx); return; }
    /* the camera stood still for a second and it was not a pause: a cutscene, a death or a loading */
    const int64_t since = s_updated.load();
    if (now_ms() - since > 1000 && s_menu_at.load() < since) s_reset = true;
    const uint32_t cam = (uint32_t)ctx->gpr[4], hero = (uint32_t)ctx->gpr[5];
    if (s_reset.exchange(false) || cam != s_follow_cam.load() || hero != s_call.hero) s_pitch_off = 0.0f;   /* another camera or hero: a new level */
    /* A restart or a load from the pause menu: the camera is somewhere else at once. In a plain pause it stays where it was. */
    static float last[3];
    float jump = 0.0f;
    for (int i = 0; i < 3; i++) { const float p = rdf(cam + 0x40u + 4u * i); jump += (p - last[i]) * (p - last[i]); last[i] = p; }
    const float far_ = s_menu_at.load() >= since ? kMenuJump : kJump;   /* the first call after a menu: nothing should have moved */
    if (!(jump < far_ * far_)) s_pitch_off = 0.0f;
    s_follow_cam = cam;
    s_updated = now_ms();
    if (on_screen(cam)) s_shown = s_updated.load();
    const float k = kRadPerCount * s_sens.load();
    s_call.in = true;
    s_call.cam = cam;
    s_call.hero = hero;
    s_call.yaw = (float)s_dx.exchange(0) * k;
    s_call.pitch = (float)s_dy.exchange(0) * k * (s_invert.load() ? -1.0f : 1.0f);
    if (s_call.yaw != 0.0f || s_call.pitch != 0.0f) s_moved = s_updated.load();
    func_00070CF8_lifted(ctx);
    s_call.in = false;
    if (logging()) {   /* the orbit after this update: which way it turns for the stick and for the mouse */
        static int64_t next;
        static float mx, my;
        mx += s_call.yaw; my += s_call.pitch;
        if (s_updated.load() >= next) {
            next = s_updated.load() + 250;
            const float v[3] = { rdf(cam + 0xE0u), rdf(cam + 0xE4u), rdf(cam + 0xE8u) }, u[3] = { rdf(hero + 0xA0u), rdf(hero + 0xA4u), rdf(hero + 0xA8u) };
            const float up = v[0] * u[0] + v[1] * u[1] + v[2] * u[2], len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            fprintf(stderr, "[mcam] orbit: heading %.3f elevation %.3f, mouse so far %.3f right %.3f down\n", atan2f(v[2], v[0]), len > 0 ? asinf(clampf(up / len, -1.0f, 1.0f)) : 0.0f, mx, my);
        }
    }
}

/* Yaw. r3 = camera, f1 = stick x after the dead zone; returns rad/s. */
void func_0006D4A8(ppu_context* ctx)
{
    if (!s_call.in) { func_0006D4A8_lifted(ctx); return; }
    const uint32_t toc = (uint32_t)ctx->gpr[2];
    const float right = probe(func_0006D4A8_lifted, ctx, -1.0);  /* the game's turn for stick right (it passes the stick negated, run ms4): sign and invert option */
    func_0006D4A8_lifted(ctx);
    const float dt = rdf(vm_read32(toc - 0x52D8u) + 4u);
    if (s_call.yaw != 0.0f && right != 0.0f && dt > 1e-4f && dt < 0.5f) {
        ctx->fpr[1] = (float)ctx->fpr[1] + (right > 0.0f ? s_call.yaw : -s_call.yaw) / dt;
        stick_in_use(toc);
    } else if ((float)ctx->fpr[1] == 0.0f && now_ms() - s_moved < kYawHoldMs) {
        ctx->fpr[1] = 1e-6f;   /* at exactly 0 the game starts turning the camera by itself (func_0006E518) */
    }
}

/* Pitch. r3 = camera, r4 = follow target, f1 = stick y after the dead zone; returns the pitch to aim for, rad. */
void func_0006D518(ppu_context* ctx)
{
    if (!s_call.in || (s_call.pitch == 0.0f && s_pitch_off == 0.0f)) { func_0006D518_lifted(ctx); return; }
    const uint32_t toc = (uint32_t)ctx->gpr[2];
    const float stick = (float)ctx->fpr[1];
    const float def = probe(func_0006D518_lifted, ctx, 0.0);
    const float down = probe(func_0006D518_lifted, ctx, -1.0) - probe(func_0006D518_lifted, ctx, 1.0);   /* negated too */
    func_0006D518_lifted(ctx);
    const float want = (float)ctx->fpr[1];
    if (s_call.pitch == 0.0f && stick != 0.0f && now_ms() - s_moved > kYawHoldMs) { s_pitch_off = 0.0f; return; }   /* the pad's stick took over */
    const uint32_t limits = vm_read32(toc - 0x5324u);            /* two floats, degrees */
    const float d2r = rdf(toc - 0x5328u);
    float lo = rdf(limits) * d2r, hi = rdf(limits + 4u) * d2r;
    if (def < lo) lo = def;                                       /* a scripted default outside the limits stays */
    if (def > hi) hi = def;
    if (s_call.pitch != 0.0f && down != 0.0f) {
        const float d = down > 0.0f ? s_call.pitch : -s_call.pitch;
        float step = clampf(def + s_pitch_off + d, lo, hi) - def - s_pitch_off;
        step = d > 0.0f ? clampf(step, 0.0f, d) : clampf(step, d, 0.0f);
        s_pitch_off += step;
        if (step != 0.0f) tilt_offset(s_call.cam, s_call.hero, step);
        stick_in_use(toc);
    }
    ctx->fpr[1] = clampf(want + s_pitch_off, want < lo ? want : lo, want > hi ? want : hi);
    if (logging() && s_call.pitch != 0.0f)
        fprintf(stderr, "[mcam] pitch: mouse %.3f down %.3f def %.3f off %.3f want %.3f -> %.3f limits %.3f %.3f\n", s_call.pitch, down, def, s_pitch_off, want, (float)ctx->fpr[1], lo, hi);
}
