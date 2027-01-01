/* Pictures and readable names of the teleport window; see tod_teleport_pics.h. */
#include <windows.h>
#include <wincodec.h>
#include <atomic>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "imgui.h"
#include "imgui_internal.h"   /* RegisterUserTexture */
#include "tod_teleport_pics.h"
#include "rsx_d3d12_engine.h"

namespace {
const unsigned PW = 480, PH = 270;

template <class T> void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }
std::wstring wide(const std::string& s) { std::wstring w; for (char c : s) w += (wchar_t)(unsigned char)c; return w; }   /* ASCII names */
std::string file_of(const std::string& level, const std::string& point) { return "teleport_pics\\" + level + "\\" + point + ".jpg"; }

/* COM belongs to whoever runs on this thread already: S_FALSE and CHANGED_MODE are fine, only our own success is undone. */
struct Com { HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED); ~Com() { if (SUCCEEDED(hr)) CoUninitialize(); } };

IWICImagingFactory* wic()
{
    IWICImagingFactory* f = nullptr;
    CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

bool save_jpg(const std::string& path, std::vector<unsigned char>& bgr)
{
    Com com;
    IWICImagingFactory* f = wic();
    if (!f) return false;
    IWICStream* st = nullptr; IWICBitmapEncoder* en = nullptr; IWICBitmapFrameEncode* fr = nullptr;
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    const std::string tmp = path + ".tmp";   /* a window that is open must never read half a file */
    const bool ok = SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(wide(tmp).c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatJpeg, NULL, &en)) && SUCCEEDED(en->Initialize(st, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(en->CreateNewFrame(&fr, NULL)) && SUCCEEDED(fr->Initialize(NULL)) && SUCCEEDED(fr->SetSize(PW, PH)) &&
        SUCCEEDED(fr->SetPixelFormat(&pf)) && IsEqualGUID(pf, GUID_WICPixelFormat24bppBGR) &&
        SUCCEEDED(fr->WritePixels(PH, PW * 3, (UINT)bgr.size(), bgr.data())) && SUCCEEDED(fr->Commit()) && SUCCEEDED(en->Commit());
    drop(fr); drop(en); drop(st); drop(f);
    if (ok && MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileA(tmp.c_str());
    return false;
}

bool load_rgba(const std::string& path, std::vector<unsigned char>& out)
{
    Com com;
    IWICImagingFactory* f = wic();
    if (!f) return false;
    IWICBitmapDecoder* de = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICBitmapScaler* sc = nullptr; IWICFormatConverter* co = nullptr;
    out.assign((size_t)PW * PH * 4, 0);
    const bool ok = SUCCEEDED(f->CreateDecoderFromFilename(wide(path).c_str(), NULL, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &de)) &&
        SUCCEEDED(de->GetFrame(0, &fr)) && SUCCEEDED(f->CreateBitmapScaler(&sc)) &&
        SUCCEEDED(sc->Initialize(fr, PW, PH, WICBitmapInterpolationModeFant)) && SUCCEEDED(f->CreateFormatConverter(&co)) &&
        SUCCEEDED(co->Initialize(sc, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0.0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(co->CopyPixels(NULL, PW * 4, (UINT)out.size(), out.data()));
    drop(co); drop(sc); drop(fr); drop(de); drop(f);
    return ok;
}

struct Pic { ImTextureData* tex = nullptr; bool missing = false; };
std::map<std::string, Pic> s_pics;
std::vector<ImTextureData*> s_dying;
int s_loads;                      /* one decode a frame: opening the window must not stop the game */
std::string s_path;               /* the grab on its way */
std::atomic<bool> s_refused{ false };   /* the last grab was dark or in a film */
std::atomic<int> s_grab{ 0 };     /* 0 idle, 1 asked, 2 being written, 3 written (tp_pic_frame reloads it) */

/* Encoding thread: centre 16:9 part of the frame, box filter, then the file on a worker. */
void on_frame(const unsigned char* px, unsigned w, unsigned h, unsigned pitch, int bgra)
{
    if (!px) { s_grab.store(0); return; }   /* the copy was not possible */
    unsigned cw = w, ch = h;
    if (w * 9ull > h * 16ull) cw = h * 16 / 9; else ch = w * 9 / 16;
    const unsigned x0 = (w - cw) / 2, y0 = (h - ch) / 2;
    std::vector<unsigned char> o((size_t)PW * PH * 3);
    for (unsigned y = 0; y < PH; y++) for (unsigned x = 0; x < PW; x++) {
        const unsigned ax = x0 + x * cw / PW, bx = max(ax + 1, x0 + (x + 1) * cw / PW), ay = y0 + y * ch / PH, by = max(ay + 1, y0 + (y + 1) * ch / PH);
        unsigned sum[3] = { 0, 0, 0 }, n = 0;
        for (unsigned v = ay; v < by && v < h; v += 2) for (unsigned u = ax; u < bx && u < w; u += 2, n++)
            for (int c = 0; c < 3; c++) sum[c] += px[(size_t)v * pitch + u * 4ull + c];
        unsigned char* d = &o[((size_t)y * PW + x) * 3];
        if (n) for (int c = 0; c < 3; c++) d[bgra ? c : 2 - c] = (unsigned char)(sum[c] / n);
    }
    /* A loading screen, a fall into nothing or the bars of a film say nothing about the place: better no picture, the next visit takes it. */
    const size_t band = (size_t)PW * 3 * (PH / 20);
    unsigned long long all = 0, top = 0, bottom = 0;
    for (size_t i = 0; i < o.size(); i++) { all += o[i]; if (i < band) top += o[i]; if (i >= o.size() - band) bottom += o[i]; }
    const bool film = s_path.find("\\film_") != std::string::npos;      /* F5, Movies: asked for only while the movie plays, with bars or without */
    const bool bars = top < band * 4 && bottom < band * 4;
    if (all < o.size() * 8 || (!film && bars)) {
        fprintf(stderr, "[teleport] picture %s: dark or in a film, not kept\n", s_path.c_str());
        s_refused.store(true);
        s_grab.store(0);
        return;
    }
    s_grab.store(2);
    std::thread([o = std::move(o), path = s_path]() mutable {
        CreateDirectoryA("teleport_pics", NULL);
        CreateDirectoryA(path.substr(0, path.rfind('\\')).c_str(), NULL);
        const bool ok = save_jpg(path, o);
        fprintf(stderr, "[teleport] picture %s%s\n", path.c_str(), ok ? "" : " NOT written");
        s_grab.store(3);
    }).detach();
}

void retire(Pic& p) { if (p.tex) { s_dying.push_back(p.tex); p.tex = nullptr; } }
/* The file of the last grab is there: whatever was shown for it is out of date. */
void take_written()
{
    if (s_grab.load() != 3) return;
    auto it = s_pics.find(s_path);
    if (it != s_pics.end()) { retire(it->second); s_pics.erase(it); }
    s_grab.store(0);
}
}  // namespace

void tp_pic_frame()
{
    s_loads = 0;
    take_written();
    /* A texture goes away through the backend: ask for it, NewFrame counts the frames it was not used, then free the CPU side. */
    for (size_t i = 0; i < s_dying.size();) {
        ImTextureData* t = s_dying[i];
        if (t->Status == ImTextureStatus_Destroyed || t->Status == ImTextureStatus_WantCreate) {
            ImGui::UnregisterUserTexture(t); IM_DELETE(t);
            s_dying.erase(s_dying.begin() + i);
            continue;
        }
        t->WantDestroyNextFrame = true;   /* or SetStatus(Destroyed) turns into "create again" while the pixels are there */
        t->SetStatus(ImTextureStatus_WantDestroy);
        i++;
    }
}

bool tp_pic_exists(const std::string& level, const std::string& point)
{
    return GetFileAttributesA(file_of(level, point).c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool tp_pic_get(const std::string& level, const std::string& point, ImTextureRef* out)
{
    const std::string f = file_of(level, point);
    auto it = s_pics.find(f);
    if (it == s_pics.end()) {
        if (s_loads >= 1) return false;
        s_loads++;
        Pic p; std::vector<unsigned char> px;
        if (tp_pic_exists(level, point) && load_rgba(f, px)) {
            p.tex = IM_NEW(ImTextureData)();
            p.tex->Create(ImTextureFormat_RGBA32, (int)PW, (int)PH);
            memcpy(p.tex->GetPixels(), px.data(), px.size());
            p.tex->SetStatus(ImTextureStatus_WantCreate);
            ImGui::RegisterUserTexture(p.tex);
        } else { p.missing = true; s_loads--; }
        it = s_pics.emplace(f, p).first;
    }
    if (!it->second.tex) return false;
    *out = it->second.tex->GetTexRef();
    return true;
}

bool tp_pic_dying() { return !s_dying.empty(); }

bool tp_pic_refused() { return s_refused.exchange(false); }

void tp_pic_forget_all()
{
    for (auto& p : s_pics) retire(p.second);
    s_pics.clear();
}

bool tp_pic_busy() { take_written(); return s_grab.load() != 0; }

bool tp_pic_grab(const std::string& level, const std::string& point)
{
    if (tp_pic_busy()) return false;
    s_path = file_of(level, point);
    s_grab.store(1);
    if (rsx_d3d12_grab_frame(on_frame)) return true;
    s_grab.store(0);
    return false;
}

/* ---- names ------------------------------------------------------------------------------------------------------------------ */
const char* tp_level_title(const char* folder)
{
    static const char* const n[][2] = {
        { "apogee space station", "Apogee Space Station" }, { "cobalia", "Cobalia" }, { "cragmite ruins", "Cragmite Ruins, Reepor" },
        { "fastoon", "Fastoon" }, { "fastoon_return", "Fastoon, the return" }, { "imperial fight fest", "Imperial Fight Festival, Mukow" },
        { "iris", "Kreeli Comet (IRIS)" }, { "kerchu city", "Kerchu City, Jasindu" }, { "meridian city", "Meridian City, Igliak" },
        { "metropolis", "Metropolis, Kerwan" }, { "pirate base", "Pirate Base, Ardolis" }, { "rykan v", "Rykan V" },
        { "sargasso", "Sargasso" }, { "slags_fleet", "Slag's Fleet" }, { "space combat i", "Space battle 1" },
        { "space combat ii", "Space battle 2" }, { "space combat iii", "Space battle 3" }, { "stratus city", "Stratus City" },
        { "zordoom prison", "Zordoom Prison, Viceron" },
    };
    for (const auto& e : n) if (!_stricmp(e[0], folder)) return e[1];
    return folder;
}

std::string tp_point_title(const char* volume)
{
    /* words: split at '_', at a capital after a small letter, and between letters and digits */
    std::vector<std::string> w; std::string cur;
    char prev = 0;
    for (const char* p = volume;; p++) {
        const bool cut = !*p || *p == '_' || (isupper((unsigned char)*p) && islower((unsigned char)prev)) ||
                         (prev && prev != '_' && (isdigit((unsigned char)*p) != 0) != (isdigit((unsigned char)prev) != 0));
        if (cut && !cur.empty()) { w.push_back(cur); cur.clear(); }
        if (!*p) break;
        if (*p != '_') cur += (char)tolower((unsigned char)*p);
        prev = *p;
    }
    /* segment codes in front ("A", "c 4", "aa 1", "T 00") say nothing to a player */
    if (w.size() > 1 && (w[0].size() == 1 || w[0] == "aa") && isalpha((unsigned char)w[0][0])) {
        w.erase(w.begin());
        if (w.size() > 1 && isdigit((unsigned char)w[0][0])) w.erase(w.begin());
    }
    static const char* const junk[] = { "pos", "vol", "volume", "innervol", "target", "targetvol", "trigger", "trig", "warp", "hero", "spot", "to", "respawn",
                                        "startpoint", "point", "check", "set", "spawn", "temp", "debug", "zone", "destination" };
    static const char* const full[][2] = {
        { "checkpoint", "checkpoint" }, { "chkpt", "checkpoint" }, { "chkpnt", "checkpoint" }, { "ckpt", "checkpoint" }, { "continuepoint", "checkpoint" }, { "continue", "checkpoint" },
        { "checkpointtarget", "checkpoint" }, { "checkpointstart", "checkpoint" }, { "checkpointtrigger", "checkpoint" }, { "magcheckpoint", "magcycle checkpoint" },
        { "seg", "section" }, { "segment", "section" }, { "gel", "gelatonium" }, { "kboss", "boss" }, { "startarea", "start area" }, { "gravramp", "gravity ramp" },
        { "enemyseg", "enemy section" }, { "startdefaultseg", "start" }, { "defaultseg", "start" }, { "startenemyseg", "enemy section start" }, { "startfreefall", "free fall start" },
        { "startescape", "escape start" }, { "midescape", "halfway through the escape" }, { "platformseg", "platforms" }, { "startplatformingseg", "platforms start" },
        { "bat", "battle" }, { "mpg", "minigame" }, { "cutscene", "scene" }, { "intro", "arrival" }, { "extro", "way out" }, { "inflatopod", "Inflatopod" }, { "crushto", "Crushto" },
        { "levelstart", "level start" }, { "slags", "Slag's" }, { "slagfight", "Slag fight" }, { "iris", "IRIS" }, { "clank", "Clank" }, { "ratchet", "Ratchet" }, { "robowing", "Robo-Wings" },
    };
    std::vector<std::string> o;
    for (size_t i = 0; i < w.size(); i++) {
        if (w[i] == "check" && i + 1 < w.size() && !w[i + 1].compare(0, 5, "point")) { o.push_back("checkpoint"); i++; continue; }
        std::string x = w[i];
        bool skip = false;
        for (const char* j : junk) if (x == j) skip = true;
        if (skip) continue;
        for (const auto& f : full) if (x == f[0]) x = f[1];
        if (isdigit((unsigned char)x[0])) { while (x.size() > 1 && x[0] == '0') x.erase(0, 1); if (x == "0") continue; }
        if (!o.empty() && o.back() == x) continue;
        o.push_back(x);
    }
    if (o.empty()) return volume;
    std::string s;
    for (const auto& x : o) s += (s.empty() ? "" : " ") + x;
    s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}
