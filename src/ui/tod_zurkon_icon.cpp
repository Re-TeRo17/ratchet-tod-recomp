/* Mr. Zurkon's icon (the game's own "mrzurkon") where the menus cannot show it: his cell of the pause menu's WEAPONS page,
 * and the weapon vendor (list and raritanium grid), whose scene has no such image.
 *
 * Read once, at the first draw, from the player's global_cached.psarc (nothing of it is shipped or written to disk):
 *   /built/anark/pause/built.dat             IGHW scene; an image object {u32 class 0xDB84D25B, u32 id, u32 nprops, props,
 *                                            u32 0} carries its name (key 0xAE1EAD2B) and the number N of its texture bank
 *                                            (key 0x84471A83). Property = u32 key, u32 type, value: type 0x0B = u32 length
 *                                            + bytes padded to 4, type bit 0x80 = u32 count + count words, else one word.
 *   /built/anark/pause/texturebank_N.bnkh    section 0x5200: u32 data offset, u8, u8 mips, u8 format, ..., +0x18 u16 w, h
 *   /built/anark/pause/texturebank_N.bnk     section 0x5300: the texels
 * The icon is DXT5 (0x88). It goes into ImGui's atlas as a custom rectangle, like the game-font glyphs. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>

#include "imgui.h"
#include "imgui_internal.h"   /* ImFontAtlasTextureBlockQueueUpload */

extern "C" int tod_game_archive_read(const char* entry, unsigned char** data, size_t* size);   /* src/patches/menu_archive.cpp */

namespace {

struct File {
    unsigned char* p = NULL;
    size_t n = 0;
    ~File() { free(p); }
    bool read(const char* entry) { return tod_game_archive_read(entry, &p, &n) != 0; }
};

uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint32_t be16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }

/* offset of an IGHW section, 0 when absent */
size_t section(const File& f, uint32_t id)
{
    if (f.n < 0x20 || memcmp(f.p, "IGHW", 4)) return 0;
    const uint32_t count = be32(f.p + 8);
    for (uint32_t i = 0; i < count && 0x20 + (size_t)(i + 1) * 16 <= f.n; i++) {
        const uint8_t* e = f.p + 0x20 + (size_t)i * 16;
        if (be32(e) == id) return be32(e + 4) < f.n ? be32(e + 4) : 0;
    }
    return 0;
}

/* texture bank number of the scene's image object with this name, -1 when not found */
int image_bank(const File& s, const char* name)
{
    const size_t len = strlen(name) + 1;                       /* the stored length counts the terminator */
    for (size_t at = 12; at + 12 + len <= s.n; at += 4) {
        const uint8_t* p = s.p + at;
        if (be32(p) != 0xAE1EAD2Bu || be32(p + 4) != 0x0B || be32(p + 8) != len || memcmp(p + 12, name, len)) continue;
        if (be32(p - 12) != 0xDB84D25Bu) continue;             /* a model or a group of the same name */
        const uint32_t nprops = be32(p - 4);
        size_t o = at;
        for (uint32_t i = 0; i < nprops && o + 12 <= s.n; i++) {
            const uint32_t key = be32(s.p + o), type = be32(s.p + o + 4), v = be32(s.p + o + 8);
            if (key == 0x84471A83u) return v < 0x10000 ? (int)v : -1;
            const size_t skip = type == 0x0B ? ((size_t)v + 3) & ~(size_t)3 : (type & 0x80) ? (size_t)v * 4 : 0;
            if (skip > s.n) break;
            o += 12 + skip;
        }
    }
    return -1;
}

/* one DXT5 block to 4x4 RGBA (block words little-endian, blocks in row order) */
void dxt5_block(const uint8_t* b, uint8_t out[16][4])
{
    const int a0 = b[0], a1 = b[1];
    uint64_t abits = 0;
    for (int i = 0; i < 6; i++) abits |= (uint64_t)b[2 + i] << (8 * i);
    const uint32_t c0 = (uint32_t)(b[8] | (b[9] << 8)), c1 = (uint32_t)(b[10] | (b[11] << 8));
    const uint32_t cbits = (uint32_t)b[12] | ((uint32_t)b[13] << 8) | ((uint32_t)b[14] << 16) | ((uint32_t)b[15] << 24);
    const int e0[3] = { (int)((c0 >> 11) & 31) * 255 / 31, (int)((c0 >> 5) & 63) * 255 / 63, (int)(c0 & 31) * 255 / 31 };
    const int e1[3] = { (int)((c1 >> 11) & 31) * 255 / 31, (int)((c1 >> 5) & 63) * 255 / 63, (int)(c1 & 31) * 255 / 31 };
    for (int i = 0; i < 16; i++) {
        const int ci = (cbits >> (2 * i)) & 3, ai = (int)((abits >> (3 * i)) & 7);
        for (int k = 0; k < 3; k++) {
            const int v = ci == 0 ? e0[k] : ci == 1 ? e1[k] : ci == 2 ? (2 * e0[k] + e1[k]) / 3 : (e0[k] + 2 * e1[k]) / 3;
            out[i][k] = (uint8_t)v;
        }
        int a = ai == 0 ? a0 : a1;
        if (ai > 1) a = a0 > a1 ? ((8 - ai) * a0 + (ai - 1) * a1) / 7
                                : ai == 6 ? 0 : ai == 7 ? 255 : ((6 - ai) * a0 + (ai - 1) * a1) / 5;
        out[i][3] = (uint8_t)a;
    }
}

/* NULL, or what went wrong */
const char* load(ImFontAtlas* atlas, ImFontAtlasRectId* id)
{
    ImTextureData* tex = atlas->TexData;
    if (!tex || tex->BytesPerPixel != 4) return "no RGBA atlas";
    File scene, head, bank;
    if (!scene.read("/built/anark/pause/built.dat")) return "pause scene not read";
    const int n = image_bank(scene, "mrzurkon");
    if (n < 0) return "no mrzurkon image in the pause scene";
    char path[96];
    snprintf(path, sizeof path, "/built/anark/pause/texturebank_%d.bnkh", n);
    if (!head.read(path)) return "texture header not read";
    snprintf(path, sizeof path, "/built/anark/pause/texturebank_%d.bnk", n);
    if (!bank.read(path)) return "texture not read";
    const size_t eo = section(head, 0x5200), base = section(bank, 0x5300);
    if (!eo || !base || eo + 0x20 > head.n) return "unknown texture bank layout";
    const uint8_t* e = head.p + eo;
    const uint32_t w = be16(e + 0x18), h = be16(e + 0x1A);
    if ((e[6] & ~0x20) != 0x88) return "texture is not DXT5";
    if (w < 4 || h < 4 || w > 512 || h > 512 || (w & 3) || (h & 3)) return "unexpected texture size";
    const size_t off = base + be32(e);
    if (off > bank.n || (size_t)w * h > bank.n - off) return "texture data is short";   /* DXT5 = 1 byte per texel */
    ImFontAtlasRect rr;
    *id = atlas->AddCustomRect((int)w, (int)h, &rr);
    if (*id == ImFontAtlasRectId_Invalid) return "no room in the atlas";
    tex = atlas->TexData;                                       /* adding a rectangle may grow the atlas */
    for (uint32_t by = 0; by < h / 4; by++)
        for (uint32_t bx = 0; bx < w / 4; bx++) {
            uint8_t px[16][4];
            dxt5_block(bank.p + off + ((size_t)by * (w / 4) + bx) * 16, px);
            for (int y = 0; y < 4; y++)
                memcpy(tex->GetPixelsAt(rr.x + (int)bx * 4, rr.y + (int)by * 4 + y), px[y * 4], 16);
        }
    ImFontAtlasTextureBlockQueueUpload(atlas, tex, rr.x, rr.y, (int)w, (int)h);
    fprintf(stderr, "[zurkon] icon: texturebank_%d, %ux%u\n", n, w, h);
    return NULL;
}

/* the icon's rectangle in ImGui's atlas, loaded at the first call; false when it cannot be read */
bool icon_rect(ImFontAtlasRect* rr)
{
    static ImFontAtlasRectId s_id = ImFontAtlasRectId_Invalid;
    static bool s_tried = false;
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    if (!s_tried) {
        s_tried = true;
        const char* err = load(atlas, &s_id);
        if (err) fprintf(stderr, "[zurkon] icon not drawn: %s\n", err);
    }
    return s_id != ImFontAtlasRectId_Invalid && atlas->GetCustomRect(s_id, rr);
}

/* A square around (cx, cy), in screen pixels. */
void icon_quad(const ImFontAtlasRect& rr, float cx, float cy, float half, int alpha)
{
    ImGui::GetBackgroundDrawList()->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(cx - half, cy - half), ImVec2(cx + half, cy + half),
                                             rr.uv0, rr.uv1, IM_COL32(255, 255, 255, alpha));
}

/* The weapon vendor's icons, sent every frame by kZurkonIconHook (tod_settings_menu.cpp) while they are on screen.
 * Stage units of the Anark scene: 1280x720, origin at the centre, y up. Slot 0 = the list's big hexagon, 1 = the raritanium
 * grid's start cell, 2 = the grid's info panel; slot 3 is never drawn (it logs where the list's icon object really is). */
struct VendorIcon { float x, y, size, opacity; long long at; };
constexpr int kVendorDrawn = 3, kVendorSlots = 4;
std::mutex s_vendor_mutex;
VendorIcon s_vendor[kVendorSlots];   /* at == 0: never sent */

long long now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool fresh(const VendorIcon& v) { return v.at != 0 && now_ms() - v.at <= 150; }

}  // namespace

/* Game thread. row = slot * 10 + field (0 x, 1 y, 2 size, 3 opacity 0..100, which also publishes the slot). */
extern "C" void tod_zurkon_icon_value(int row, float v)
{
    static float s_in[kVendorSlots][4];
    static bool s_logged[kVendorSlots];
    const int slot = row / 10, field = row % 10;
    if (row < 0 || slot >= kVendorSlots || field > 3) return;
    s_in[slot][field] = v;
    if (field != 3) return;
    const float x = s_in[slot][0], y = s_in[slot][1], size = s_in[slot][2];
    /* a value off the stage (a transform that is not what we think) draws nothing */
    const bool ok = std::isfinite(x) && std::isfinite(y) && std::isfinite(size) && std::isfinite(v) &&
                    std::fabs(x) <= 640.0f && std::fabs(y) <= 360.0f && size >= 16.0f && size <= 200.0f;
    if (!s_logged[slot]) {
        s_logged[slot] = true;
        const char* e = getenv("TOD_ZURKON_LOG");
        if (e && *e == '1') fprintf(stderr, "[zurkon] vendor icon %d: x %.1f y %.1f size %.1f opacity %.0f%s\n", slot, x, y, size, v,
                                    ok ? "" : " (rejected)");
    }
    if (!ok) return;
    std::lock_guard<std::mutex> lock(s_vendor_mutex);
    s_vendor[slot] = { x, y, size, std::max(0.0f, std::min(v, 100.0f)), now_ms() };
}

/* 1 while the vendor has an icon on screen */
bool tod_zurkon_icon_vendor()
{
    std::lock_guard<std::mutex> lock(s_vendor_mutex);
    for (int i = 0; i < kVendorDrawn; i++)
        if (fresh(s_vendor[i])) return true;
    return false;
}

void tod_zurkon_icon_vendor_draw(float W, float H)
{
    ImFontAtlasRect rr;
    if (!icon_rect(&rr)) return;
    const float u = std::min(W / 1920.0f, H / 1080.0f), k = 1.5f * u;   /* the 720p stage on a 1080p screen */
    std::lock_guard<std::mutex> lock(s_vendor_mutex);
    for (int i = 0; i < kVendorDrawn; i++) {
        const VendorIcon& v = s_vendor[i];
        if (fresh(v)) icon_quad(rr, W * 0.5f + v.x * k, H * 0.5f - v.y * k, v.size * 0.5f * k, (int)(v.opacity * 2.55f));
    }
}

/* Drawn over cell (4,1) of the WEAPONS grid; draws nothing when the icon cannot be read. */
void tod_zurkon_icon_draw(float W, float H, int sel)
{
    ImFontAtlasRect rr;
    if (!icon_rect(&rr)) return;
    /* Measured on a 1920x1080 screenshot: the cell's centre, and the page's icons as 96 px squares (64 px textures on the
     * scene's 720p stage), 1.2 times that and fully opaque when selected, 60 % otherwise. */
    const float u = std::min(W / 1920.0f, H / 1080.0f), half = 48.0f * u * (sel ? 1.2f : 1.0f);
    icon_quad(rr, W * 0.5f + 230.0f * u, H * 0.5f - 15.0f * u, half, sel ? 255 : 153);
}
