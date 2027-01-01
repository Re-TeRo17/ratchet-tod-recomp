/*
 * aspect_hor.cpp (r121u) -- TOD_ASPECT: a real wider view (Hor+) instead of the 16:9 picture stretched.
 *
 * With TOD_ASPECT the guest still renders its 1280x720 frame and the present stretches it to the chosen shape
 * (rsx_present_set_frame_shape); the game's own aspect constant (0x8A73FC) only feeds the display set-up, not the 3D camera.
 * Found 08/11 (scan of guest memory for view-projection matrices + hardware write breakpoints, log\r121u):
 *   - func_00597328 builds a camera's projection at camera+0x110 (column-major floats, P00 at +0, P11 at +0x14, P20 at +0x20)
 *     from near/far and the frustum's left/right/bottom/top, glFrustum style; func_005973E0 is the same builder that also stores
 *     near/far at camera+0/+4. The main camera is the object at 0x1072BB80 (projection 0x1072BC90): P00 = -1.29152,
 *     P11 = 2.29603 (horizontal field of view 75.5 deg, vertical 47.0 deg, |P11/P00| = 16/9). The projection is built when a
 *     camera is set up (and every frame in some scripted shots) and multiplied by the view each frame (func_00599480 ->
 *     camera+0x150), so the culling and every view-projection copy follow it.
 * Both builders are renamed *_lifted (tools/aspect_proj_ppu_patch.cmake); here the lifted code runs and then, for a projection
 * whose |P11/P00| is 16/9, P00 is divided by s = aspect / (16/9): the vertical field of view stays, the horizontal one widens
 * (tan(h'/2) = tan(h/2) * s). Off-centre terms (P20, jitter) are ratios of the same extents and do not change. Projections of
 * another shape (shadow maps, square render targets) are left alone.
 * The menus change it while the game runs (tod_aspect_hor_set, hor_poll).
 * Off (no TOD_ASPECT, or TOD_ASPECT_HOR=0): nothing is touched; the picture is stretched as in 1.2.0.
 */
#include "ppu_recomp.h"

#include <atomic>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void func_00597328_lifted(ppu_context* ctx);
void func_005973E0_lifted(ppu_context* ctx);

static float g_hor_s = 1.0f;     /* aspect / (16/9); 1 = off; the game thread's */
static std::atomic<float> g_hor_want{1.0f};   /* the menus' value, taken by hor_poll */
static uint32_t s_hor_cam[32];   /* the cameras whose projection was built 16:9 and widened by g_hor_s (1 included) */
static int s_hor_n, s_hor_next;
const uint32_t kFovMainCam = 0x1072BB80u, kFovPairCam = 0x1072BF00u;
void tod_freecam_unzoom(void);   /* tod_freecam.cpp */

static inline float rdf(uint32_t a) { uint32_t u = vm_read32(a); float f; memcpy(&f, &u, 4); return f; }
static inline void  wrf(uint32_t a, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(a, u); }

static void widen(uint32_t cam, int which)
{
    /* The pause menu (game mode word 0x10731D00 != 0) draws its blue band in 3D with the main camera, sized for a 16:9 view: a
     * camera set up while the mode is not 0 keeps its 16:9 projection (the band then reaches the sides of the stretched frame). */
    if (vm_read32(0x10731D00u) != 0) {
        static int np; if (g_hor_s != 1.0f && np < 4) { np++; fprintf(stderr, "[aspect-hor] cam 0x%08X set up in pause/menu mode: kept 16:9\n", cam); }
        return;
    }
    /* 09/11 night: 0x10721700 is the menus' 2D camera (orthographic over the 1251.6 x 704 UI: P00 0.00160, P11 0.00284). Its
     * draws are the Anark UI, which the renderer already narrows to the middle 16:9 (rsx_draw_engine.c, viewport of the UI
     * vertex programs): widened here as well, the main menu's text was narrowed twice (21:9: OPZIONI ended at 1729 instead of
     * 1868). It keeps its 16:9 projection, as in the pause. TOD_ASPECT_HOR_UICAM=1 widens it as before (comparison). */
    if (cam == 0x10721700u) {
        static int uc = -1;
        if (uc < 0) { const char* e = getenv("TOD_ASPECT_HOR_UICAM"); uc = e && e[0] == '1'; }
        if (!uc) return;
    }
    const uint32_t m = cam + 0x110u;
    const float p00 = rdf(m), p11 = rdf(m + 0x14);
    if (!(fabsf(p00) > 1e-3f && fabsf(p11) > 1e-3f)) return;
    if (fabsf(fabsf(p11 / p00) - 16.0f / 9.0f) > 0.01f) return;      /* not a 16:9 projection */
    int i = 0;
    while (i < s_hor_n && s_hor_cam[i] != cam) i++;
    if (i == s_hor_n) {
        if (s_hor_n < 32) s_hor_n++;
        else {   /* full: the oldest goes, never the two cameras of the game's view */
            while (s_hor_cam[s_hor_next] == kFovMainCam || s_hor_cam[s_hor_next] == kFovPairCam) s_hor_next = (s_hor_next + 1) % 32;
            i = s_hor_next; s_hor_next = (s_hor_next + 1) % 32;
        }
        s_hor_cam[i] = cam;
    }
    if (g_hor_s == 1.0f) return;
    wrf(m, p00 / g_hor_s);
    static int n;
    if (n < 6) { n++; fprintf(stderr, "[aspect-hor] %s cam 0x%08X P00 %.5f -> %.5f (P11 %.5f)\n", which ? "5973E0" : "597328",
                             cam, (double)p00, (double)(p00 / g_hor_s), (double)p11); }
}

void func_00597328(ppu_context* ctx)
{
    const uint32_t cam = (uint32_t)ctx->gpr[3];
    func_00597328_lifted(ctx);
    widen(cam, 0);
}

void func_005973E0(ppu_context* ctx)
{
    const uint32_t cam = (uint32_t)ctx->gpr[3];
    func_005973E0_lifted(ctx);
    widen(cam, 1);
}

/* A new shape from the menus, on the game thread and out of the pause: most projections are built once, so those already
 * widened go from the old factor to the new one. A camera freed or built again since does not have the old ratio: left alone. */
static void hor_poll(void)
{
    const float want = g_hor_want.load(std::memory_order_relaxed), old = g_hor_s;
    if (want == old) return;
    tod_freecam_unzoom();   /* the correction is for the game's projection; the free camera zooms again right after */
    g_hor_s = want;
    int done = 0;
    for (int i = 0; i < s_hor_n; i++) {
        const uint32_t m = s_hor_cam[i] + 0x110u;
        const float p00 = rdf(m), p11 = rdf(m + 0x14);
        if (!(fabsf(p00) > 1e-3f && fabsf(p11) > 1e-3f)) continue;
        if (fabsf(fabsf(p11 / p00) - 16.0f / 9.0f * old) > 0.01f * old) continue;
        wrf(m, p00 * old / want);
        done++;
    }
    fprintf(stderr, "[aspect-hor] x%.4f -> x%.4f: %d of %d cameras\n", (double)old, (double)want, done, s_hor_n);
}

/* TOD_FOV: degrees added to the gameplay view, measured at the game's 75.5 deg horizontal. Only the argument of the builder
 * changes: the game's own FOV state is never written. Seen in game (docs/CAMERA.md 1): play goes through 006396C8 (lr 00639790,
 * then the second camera at 006397B8) and 0006A534, cutscenes through 0006A46C, which stays as it is. The game builds the
 * projection only when its angle changes, so a new menu value rebuilds it (tod_fov_poll). */
void func_00598318_lifted(ppu_context* ctx);

static std::atomic<float> g_fov_k{1.0f};      /* ratio of the half-angle tangents; 1 = off (written by the menus' thread) */
static int g_fov_log = 0;

struct FovBuild { bool set; uint32_t lr, toc; double f[7]; };   /* the game's own arguments of the last build */
static FovBuild s_fov_last[2];                                  /* main camera, second camera; the game thread only */
static float s_fov_main_w, s_fov_k_used = 1.0f;
/* 00221120 reads the angle back from the camera (already widened), keeps it with near and far and builds the same view with other
 * planes (lr 002215BC); 00220D58 puts it back later (lr 00220EC0). Both must work from the game's own angle. */
static bool s_fov_polling;                                      /* tod_fov_poll is repeating the last builds */
static float s_fov_out;                                         /* the angle the main camera was built with */
static float s_fov_kept_in, s_fov_kept_raw, s_fov_kept_w;

/* 1 from 70 degrees up, 0 at 55 and below, a ramp between: an aim that zooms keeps its angle and gets there without a jump. */
static float fov_weight(float fov)
{
    if (fov >= 150.0f) return 0.0f;
    const float t = (fov - 55.0f) / 15.0f;
    return t <= 0.0f ? 0.0f : t >= 1.0f ? 1.0f : t;
}

/* Back to play after a cutscene, a change of angle, a level start or a respawn (the last one stays until the next change). */
static bool fov_in_play(uint32_t lr) { return lr == 0x0006A534u || lr == 0x00639790u || lr == 0x0063A128u; }

void func_00598318(ppu_context* ctx)
{
    const uint32_t lr = (uint32_t)ctx->lr, cam = (uint32_t)ctx->gpr[3];
    const int which = cam == kFovMainCam ? 0 : cam == kFovPairCam ? 1 : -1;
    if (which < 0) { func_00598318_lifted(ctx); return; }
    const float g = g_fov_k.load(std::memory_order_relaxed);
    float fov = (float)ctx->fpr[3], main_w = -1.0f;
    FovBuild& b = s_fov_last[which];
    if (which == 0 && !s_fov_polling) {
        if (lr == 0x002215BCu) {
            s_fov_kept_in = fov;
            if (b.set && fabsf(fov - s_fov_out) < 0.05f) {
                main_w = s_fov_main_w;
                if (s_fov_out != (float)b.f[3]) ctx->fpr[3] = fov = (float)b.f[3];     /* widened: back to the game's own */
            }
            s_fov_kept_raw = fov; s_fov_kept_w = main_w;
        } else if (lr == 0x00220EC0u && fabsf(fov - s_fov_kept_in) < 0.05f) {
            if (fov != s_fov_kept_raw) ctx->fpr[3] = fov = s_fov_kept_raw;
            main_w = s_fov_kept_w;
        }
    }
    b.set = true; b.lr = lr; b.toc = (uint32_t)ctx->gpr[2];
    for (int i = 1; i <= 6; i++) b.f[i] = ctx->fpr[i];
    if (which == 0 && !s_fov_polling)                            /* a rebuild keeps the weight of the view it repeats */
        s_fov_main_w = main_w >= 0.0f ? main_w : fov_in_play(lr) ? fov_weight(fov) : 0.0f;
    const float w = which == 0 || lr == 0x006397B8u || lr == 0x0063A14Cu ? s_fov_main_w : 0.0f;   /* the second one has a scaled angle: the main one decides */
    if (which == 0) s_fov_k_used = g;
    if (g_fov_log) {
        static float last[2]; static uint32_t last_lr[2]; static int n;
        if ((lr != last_lr[which] || fabsf(fov - last[which]) > 0.05f) && n < 1200) {
            n++; last_lr[which] = lr; last[which] = fov;
            fprintf(stderr, "[fov] lr 0x%08X cam 0x%08X fov %.2f mode %u weight %.2f k %.4f\n", lr, cam, (double)fov,
                    (unsigned)vm_read32(0x10731D00u), (double)w, (double)g);
        }
    }
    if (w > 0.0f && g != 1.0f) {
        const double k = 1.0 + (g - 1.0) * w;
        ctx->fpr[3] = (float)(2.0 * atan(tan((double)fov * 0.008726646259971648) * k) * 57.29577951308232);
    }
    if (which == 0) s_fov_out = (float)ctx->fpr[3];
    func_00598318_lifted(ctx);
}

/* Every frame, on the game thread, before the main camera takes its matrix (func_00599480 in tod_freecam.cpp). */
void tod_fov_poll(ppu_context* ctx)
{
    if (vm_read32(0x10731D00u) != 0) return;   /* pause or wheel: when it closes (widen() above keeps 16:9 for a build made there) */
    hor_poll();
    if (g_fov_k.load(std::memory_order_relaxed) == s_fov_k_used || !s_fov_last[0].set) return;
    const ppu_context keep = *ctx;
    s_fov_polling = true;
    for (int c = 0; c < 2; c++) {
        const FovBuild b = s_fov_last[c];
        if (!b.set) continue;
        ctx->gpr[2] = b.toc; ctx->gpr[3] = c ? kFovPairCam : kFovMainCam; ctx->lr = b.lr;
        for (int i = 1; i <= 6; i++) ctx->fpr[i] = b.f[i];
        func_00598318(ctx);
        *ctx = keep;
    }
    s_fov_polling = false;
}

/* The menus (any thread) and the start: NULL, "" or out of range = the original view. */
extern "C" void tod_fov_set(const char* v)
{
    const float d = v ? (float)atof(v) : 0.0f;
    g_fov_k = d >= -10.0f && d <= 25.0f && d != 0.0f
        ? (float)(tan((75.5 + d) * 0.008726646259971648) / tan(75.5 * 0.008726646259971648)) : 1.0f;
    fprintf(stderr, "[fov] TOD_FOV=%s -> tangent x%.4f\n", v ? v : "", (double)g_fov_k.load());
}

extern "C" void tod_fov_install(void)
{
    const char* l = getenv("TOD_FOV_LOG");
    g_fov_log = l && l[0] == '1';
    const char* e = getenv("TOD_FOV");
    if (e && *e) tod_fov_set(e);
}

/* The start (now = 1, before any game code) and the menus (any thread). 0 = 16:9. */
extern "C" void tod_aspect_hor_set(float aspect, int now)
{
    const char* m = getenv("TOD_ASPECT_HOR");
    if (m && m[0] == '0') { fprintf(stderr, "[aspect-hor] TOD_ASPECT_HOR=0: the 3D view stays 16:9 (stretched by the present)\n"); return; }
    const float s = aspect > 1.0f && aspect < 5.0f ? aspect / (16.0f / 9.0f) : 1.0f;
    g_hor_want = s;
    if (now) g_hor_s = s;
    fprintf(stderr, "[aspect-hor] Hor+: 16:9 projections widened x%.4f for aspect %.4f\n", (double)s, (double)aspect);
}
