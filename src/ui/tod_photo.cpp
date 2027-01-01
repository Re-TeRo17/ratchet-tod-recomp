/*
 * tod_photo.cpp -- photo mode (F9 with the free camera, tod_freecam.cpp): the finished frame, without this port's own windows, as
 * screenshots\tod_<date>_<time>.png at the size of the game's window; and the one-line note the overlay shows for it.
 */
#include <windows.h>
#include <wincodec.h>
#include <atomic>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>
#include <stdio.h>
#include <string.h>
#include "rsx_d3d12_engine.h"

namespace {
std::atomic<bool> s_busy{ false };
std::mutex s_note_lock;
std::string s_note;
ULONGLONG s_note_until;

template <class T> void drop(T*& p) { if (p) { p->Release(); p = nullptr; } }

/* px: rows of w 4-byte pixels, without padding. */
bool save_png(const std::string& path, std::vector<unsigned char>& px, unsigned w, unsigned h, bool bgra)
{
    size_t o = 0;
    for (size_t i = 0; i < px.size(); i += 4) {      /* to BGR, in place */
        const unsigned char a = px[i], g = px[i + 1], c = px[i + 2];
        px[o++] = bgra ? a : c; px[o++] = g; px[o++] = bgra ? c : a;
    }
    const HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IWICImagingFactory* f = nullptr; IWICStream* st = nullptr; IWICBitmapEncoder* en = nullptr; IWICBitmapFrameEncode* fr = nullptr;
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    const std::wstring wpath(path.begin(), path.end());   /* ASCII */
    const bool ok = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(wpath.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, NULL, &en)) && SUCCEEDED(en->Initialize(st, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(en->CreateNewFrame(&fr, NULL)) && SUCCEEDED(fr->Initialize(NULL)) && SUCCEEDED(fr->SetSize(w, h)) &&
        SUCCEEDED(fr->SetPixelFormat(&pf)) && IsEqualGUID(pf, GUID_WICPixelFormat24bppBGR) &&
        SUCCEEDED(fr->WritePixels(h, w * 3, (UINT)o, px.data())) && SUCCEEDED(fr->Commit()) && SUCCEEDED(en->Commit());
    drop(fr); drop(en); drop(st); drop(f);
    if (SUCCEEDED(co)) CoUninitialize();
    if (!ok) DeleteFileA(path.c_str());
    return ok;
}
}  // namespace

/* Any thread; "" or 0 ms = take the note away. */
extern "C" void tod_photo_notice(const char* text, int ms)
{
    std::lock_guard<std::mutex> lk(s_note_lock);
    s_note = text;
    s_note_until = GetTickCount64() + (ms > 0 ? ms : 0);
}

extern "C" int tod_photo_note(char* out, int n)
{
    std::lock_guard<std::mutex> lk(s_note_lock);
    if (s_note.empty() || GetTickCount64() >= s_note_until) return 0;
    snprintf(out, n, "%s", s_note.c_str());
    return 1;
}

namespace {
void failed(const char* why)
{
    fprintf(stderr, "[photo] not saved: %s\n", why);
    tod_photo_notice("Photo not saved", 3000);
    s_busy.store(false);
}

/* Encoding thread: only the copy; the file is made on a thread of its own. */
void on_frame(const unsigned char* src, unsigned w, unsigned h, unsigned pitch, int bgra)
{
    if (!src) { failed("no copy of the frame"); return; }
    try {
        std::vector<unsigned char> px((size_t)w * h * 4);
        for (unsigned y = 0; y < h; y++) memcpy(&px[(size_t)y * w * 4], src + (size_t)y * pitch, (size_t)w * 4);
        std::thread([px = std::move(px), w, h, bgra]() mutable {
            SYSTEMTIME t; GetLocalTime(&t);
            char name[96];
            snprintf(name, sizeof name, "screenshots\\tod_%04d%02d%02d_%02d%02d%02d_%03d.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
            CreateDirectoryA("screenshots", NULL);
            if (!save_png(name, px, w, h, bgra != 0)) { failed(name); return; }
            fprintf(stderr, "[photo] %s %ux%u\n", name, w, h);
            tod_photo_notice((std::string("Photo saved: ") + name).c_str(), 3000);
            s_busy.store(false);
        }).detach();
    } catch (const std::exception& e) { failed(e.what()); }   /* no memory, no thread */
}
}  // namespace

/* 0 = one is still being written, or the teleport window is taking its picture. */
extern "C" int tod_photo_take(void)
{
    if (s_busy.exchange(true)) return 0;
    if (rsx_d3d12_grab_frame(on_frame)) return 1;
    s_busy.store(false);
    return 0;
}
