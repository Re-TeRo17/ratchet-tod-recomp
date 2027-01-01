/* nobat (1.4.0): see first_run.h. */
#ifdef _WIN32
#include "install/first_run.h"
#include "install/install.h"
#include "settings.h"

#include <windows.h>
#include <commctrl.h>
#include <shobjidl.h>
#include <stdio.h>
#include <stdlib.h>
#include <atomic>
#include <string>

void tod_ini_write_key(const char* key, const char* value);   /* src/ui/tod_overlay.cpp */

namespace fs = std::filesystem;

static const wchar_t* kTitle = L"Ratchet & Clank: Tools of Destruction Recompiled";
static bool s_active = false;

static fs::path exe_dir(void)
{
    wchar_t m[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(NULL, m, MAX_PATH * 2);
    if (!n || n >= MAX_PATH * 2) return fs::path();
    return fs::path(m).parent_path();
}

bool tod_selflog_active(void) { return s_active; }

/* Is this the game's own crash (an exception code, or abort()'s 3), not a normal end (0) or a start error that
 * the game already showed in a box (1)? */
static bool crash_code(DWORD c) { return c == 3 || c >= 0xC0000000u; }

bool tod_selflog_launch(int* exit_code)
{
    const char* inh = getenv("TOD_SELF_LOGGED");
    if (inh && inh[0] == '1') { s_active = true; return false; }   /* the game process the launcher started */
    const char* e = getenv("TOD_SELF_LOG");
    if (e && e[0] == '0') return false;
    const bool force = e && e[0] == '1';
    /* A console of its own: the stdout handle is that console and no other process shares it. A script that
     * redirects stdout (FILE_TYPE_DISK/PIPE) or a terminal (cmd, PowerShell: 2 processes) keeps its output. */
    if (!force) {
        if (GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_CHAR) return false;
        DWORD pids[4];
        if (GetConsoleProcessList(pids, 4) != 1) return false;
    }
    const fs::path dir = exe_dir();
    if (dir.empty()) return false;
    std::error_code ec;
    fs::create_directories(dir / "log", ec);
    const fs::path log = dir / "log" / "tod.log";
    const fs::path prev = dir / "log" / "tod.previous.log";
    MoveFileExW(log.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };   /* inheritable: the game, tod_v2.exe and the restarts write here */
    HANDLE h = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    /* The same program and command line, as the game process: stdout and stderr into the log, no console. A
     * second process instead of redirecting this one: the CRT's stdout and stderr share one console handle here,
     * and replacing them one by one closes it twice (the 1st test lost all of stderr). */
    wchar_t exe[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
    if (!n || n >= MAX_PATH * 2) { CloseHandle(h); return false; }
    std::wstring cmd = GetCommandLineW();
    HANDLE job = CreateJobObjectW(NULL, NULL);   /* closing the launcher (Steam's stop) ends the game too */
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = {};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    }
    STARTUPINFOW si = { sizeof si };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = NULL;
    si.hStdOutput = h;
    si.hStdError = h;
    PROCESS_INFORMATION pi = {};
    _putenv_s("TOD_SELF_LOGGED", "1");
    _putenv_s("TOD_LAUNCHER_JOB", "1");   /* the game's restarts leave this job (tod_relaunch_create) */
    if (!CreateProcessW(exe, &cmd[0], NULL, NULL, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        _putenv_s("TOD_SELF_LOGGED", "");
        _putenv_s("TOD_LAUNCHER_JOB", "");
        if (job) CloseHandle(job);
        CloseHandle(h);
        return false;   /* start as before, in this console */
    }
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(h);
    FreeConsole();   /* the black window goes away; the game opens its own */
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    /* A restart (back to the main menu, teleport) leaves the job (CREATE_BREAKAWAY_FROM_JOB) and lives on: only
     * the first process ended here. */
    if (job) CloseHandle(job);
    if (crash_code(code)) {
        wchar_t msg[600];
        _snwprintf_s(msg, _TRUNCATE,
                     L"The game closed with an error (code 0x%08lX).\n\nThe log is in %ls\\log\\tod.log "
                     L"(and tod_crash.txt): please attach it to your report on GitHub.", (unsigned long)code,
                     dir.wstring().c_str());
        MessageBoxW(NULL, msg, kTitle, MB_OK | MB_ICONERROR);
    }
    *exit_code = (int)code;
    return true;
}

/* ---- language -------------------------------------------------------------------------------------------- */

/* PS3_LANG from the Windows display language, among the 15 the EU disc carries (install.ps1's list). */
static const char* windows_lang(void)
{
    const LANGID id = GetUserDefaultUILanguage();
    switch (PRIMARYLANGID(id)) {
    case LANG_ENGLISH: return SUBLANGID(id) == SUBLANG_ENGLISH_US ? "english" : "english_gb";
    case LANG_FRENCH: return "french";
    case LANG_GERMAN: return "german";
    case LANG_SPANISH: return "spanish";
    case LANG_ITALIAN: return "italian";
    case LANG_DUTCH: return "dutch";
    case LANG_PORTUGUESE: return "portuguese";
    case LANG_SWEDISH: return "swedish";
    case LANG_NORWEGIAN: return "norwegian";
    case LANG_DANISH: return "danish";
    case LANG_FINNISH: return "finnish";
    case LANG_KOREAN: return "korean";
    case LANG_CHINESE: return "chinese_t";
    case LANG_JAPANESE: return "japanese";
    default: return "english";
    }
}

/* ---- picking the disc ------------------------------------------------------------------------------------ */

/* A file inside a disc folder (PS3_DISC.SFB, PARAM.SFO, EBOOT.BIN...) means its folder: the nearest parent that
 * holds PS3_GAME. A .iso (or anything else) is passed as it is; identify() says what it is. */
static fs::path disc_of(const fs::path& picked)
{
    std::error_code ec;
    if (fs::is_directory(picked, ec)) return picked;
    fs::path p = picked.parent_path();
    for (int i = 0; i < 4 && !p.empty(); i++, p = p.parent_path()) {
        if (fs::is_directory(p / "PS3_GAME", ec)) return p;
        if (p == p.parent_path()) break;
    }
    return picked;
}

static fs::path ask_disc(void)
{
    fs::path out;
    const HRESULT co = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = NULL;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        const COMDLG_FILTERSPEC types[] = {
            { L"Decrypted PS3 disc (*.iso, PS3_DISC.SFB)", L"*.iso;PS3_DISC.SFB" },
            { L"All files (*.*)", L"*.*" },
        };
        dlg->SetFileTypes(2, types);
        dlg->SetTitle(L"Choose your decrypted disc: the .iso, or PS3_DISC.SFB in the disc folder");
        DWORD o = 0;
        dlg->GetOptions(&o);
        dlg->SetOptions(o | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
        if (SUCCEEDED(dlg->Show(NULL))) {
            IShellItem* it = NULL;
            if (SUCCEEDED(dlg->GetResult(&it))) {
                PWSTR s = NULL;
                if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &s))) { out = s; CoTaskMemFree(s); }
                it->Release();
            }
        }
        dlg->Release();
    }
    /* The game may set COM up its own way later on this thread (audio): leave it as it was. */
    if (SUCCEEDED(co)) CoUninitialize();
    return out;
}

/* ---- progress window ------------------------------------------------------------------------------------- */

#define WM_TOD_PROGRESS (WM_APP + 1)
#define WM_TOD_DONE (WM_APP + 2)

struct InstallJob {
    fs::path base, source;
    std::atomic<bool> cancel{ false };
    std::atomic<int> pct{ 0 };
    std::string what;           /* written by the worker under the window's lock: only read in WM_TOD_PROGRESS */
    CRITICAL_SECTION lock;
    bool ok = false;
    std::string err;
    HWND wnd = NULL, bar = NULL, text = NULL;
};

static LRESULT CALLBACK progress_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    InstallJob* j = (InstallJob*)GetWindowLongPtrW(w, GWLP_USERDATA);
    switch (m) {
    case WM_CLOSE:
        if (j && MessageBoxW(w, L"Stop the installation? Nothing is changed until the last step.", kTitle,
                             MB_YESNO | MB_ICONQUESTION) == IDYES) {
            j->cancel = true;
            SetWindowTextW(j->text, L"Stopping...");
        }
        return 0;
    case WM_TOD_PROGRESS:
        if (j) {
            std::string what;
            EnterCriticalSection(&j->lock); what = j->what; LeaveCriticalSection(&j->lock);
            const int p = j->pct.load();
            SendMessageW(j->bar, PBM_SETPOS, (WPARAM)p, 0);
            wchar_t t[160];
            _snwprintf_s(t, _TRUNCATE, L"%hs... %d%%", what.c_str(), p);
            SetWindowTextW(j->text, t);
        }
        return 0;
    case WM_TOD_DONE:
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static DWORD WINAPI install_worker(void* arg)
{
    InstallJob* j = (InstallJob*)arg;
    int last = -1;
    std::string last_what;
    auto progress = [&](uint64_t d, uint64_t t, const std::string& what) {
        const int p = t ? (int)(d * 100 / t) : 0;
        if (p != last || what != last_what) {
            /* the log: one line per step and every 10% (the window shows every 1%) */
            if (what != last_what || p / 10 != last / 10) fprintf(stderr, "[install] %-24s %3d%%\n", what.c_str(), p);
            last = p; last_what = what;
            EnterCriticalSection(&j->lock); j->what = what; LeaveCriticalSection(&j->lock);
            j->pct = p;
            PostMessageW(j->wnd, WM_TOD_PROGRESS, 0, 0);
        }
        return !j->cancel.load();
    };
    j->ok = todsetup::install_disc(j->base, j->source, progress, &j->err);
    fprintf(stderr, "[install] %s%s\n", j->ok ? "done" : "failed: ", j->ok ? "" : j->err.c_str());
    PostMessageW(j->wnd, WM_TOD_DONE, 0, 0);
    return 0;
}

static bool run_install(const fs::path& base, const fs::path& source, std::string* err)
{
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&icc);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = progress_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"tod_install";
    RegisterClassW(&wc);
    /* sharp on a 4K screen: this thread's windows are DPI aware (put back at the end; the game sets its own) and
     * every size is scaled from 96 dpi */
    const DPI_AWARENESS_CONTEXT prev_dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    const UINT dpi = prev_dpi ? GetDpiForSystem() : 96;
    auto S = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
    const int W = S(520), H = S(150);
    RECT r = { 0, 0, W, H };
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, style, FALSE);
    const int ww = r.right - r.left, wh = r.bottom - r.top;
    InstallJob j;
    InitializeCriticalSection(&j.lock);
    j.base = base;
    j.source = source;
    j.wnd = CreateWindowExW(0, wc.lpszClassName, L"Installing Ratchet & Clank: Tools of Destruction", style,
                            (GetSystemMetrics(SM_CXSCREEN) - ww) / 2, (GetSystemMetrics(SM_CYSCREEN) - wh) / 2, ww, wh,
                            NULL, NULL, wc.hInstance, NULL);
    if (!j.wnd) {
        DeleteCriticalSection(&j.lock);
        if (prev_dpi) SetThreadDpiAwarenessContext(prev_dpi);
        *err = "could not open the progress window";
        return false;
    }
    HFONT font = CreateFontW(-S(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    const std::wstring src = L"From: " + source.wstring();
    HWND from = CreateWindowExW(0, L"STATIC", src.c_str(), WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS, S(16), S(16),
                                W - S(32), S(20), j.wnd, NULL, wc.hInstance, NULL);
    j.text = CreateWindowExW(0, L"STATIC", L"Checking the disc...", WS_CHILD | WS_VISIBLE, S(16), S(44), W - S(32),
                             S(20), j.wnd, NULL, wc.hInstance, NULL);
    j.bar = CreateWindowExW(0, PROGRESS_CLASSW, NULL, WS_CHILD | WS_VISIBLE, S(16), S(74), W - S(32), S(22), j.wnd,
                            NULL, wc.hInstance, NULL);
    HWND note = CreateWindowExW(0, L"STATIC", L"The game starts by itself when this is done. (Close the window to stop.)",
                                WS_CHILD | WS_VISIBLE, S(16), S(110), W - S(32), S(20), j.wnd, NULL, wc.hInstance, NULL);
    for (HWND c : { from, j.text, note }) SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    SendMessageW(j.bar, PBM_SETRANGE32, 0, 100);
    SetWindowLongPtrW(j.wnd, GWLP_USERDATA, (LONG_PTR)&j);
    ShowWindow(j.wnd, SW_SHOWNORMAL);
    UpdateWindow(j.wnd);
    HANDLE th = CreateThread(NULL, 0, install_worker, &j, 0, NULL);
    if (!th) {
        DestroyWindow(j.wnd);
        DeleteCriticalSection(&j.lock);
        if (font) DeleteObject(font);
        if (prev_dpi) SetThreadDpiAwarenessContext(prev_dpi);
        *err = "could not start the install";
        return false;
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    DeleteCriticalSection(&j.lock);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    if (font) DeleteObject(font);
    if (prev_dpi) SetThreadDpiAwarenessContext(prev_dpi);
    /* empty = stopped by the player; a real error that came with the stop is still shown */
    if (!j.ok) *err = (j.cancel.load() && j.err.find("cancel") != std::string::npos) ? std::string() : j.err;
    return j.ok;
}

/* ---- the whole first run --------------------------------------------------------------------------------- */

/* a path for the log, in UTF-8 (path::string() throws on letters outside the ANSI code page) */
static std::string narrow(const fs::path& p)
{
    const std::wstring& w = p.native();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    std::string s(n > 0 ? n : 0, '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}

static std::wstring widen(const std::string& s)
{
    std::wstring w(s.size() + 1, L'\0');
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], (int)w.size());
    if (n <= 0) return std::wstring(s.begin(), s.end());
    w.resize(n - 1);
    return w;
}

bool tod_first_run_install(const fs::path& base, const fs::path& given)
{
    /* TOD_INSTALL_SOURCE: the disc for a test run, as if picked in the window. */
    fs::path source = given;
    if (source.empty()) if (const char* t = getenv("TOD_INSTALL_SOURCE")) source = t;
    const bool was_ready = todsetup::installed(base).ready();
    bool asked = false;
    for (;;) {
        if (source.empty()) {
            if (!asked && MessageBoxW(NULL,
                    L"The game files are not installed yet.\n\n"
                    L"Choose your decrypted disc of the European release (BCES00052): the .iso file, "
                    L"or PS3_DISC.SFB in the disc folder. The game is copied next to tod.exe (about 24 GB of free space needed).",
                    kTitle, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
                return false;
            asked = true;
            source = ask_disc();
            if (source.empty()) return false;   /* closed the file window */
        }
        source = disc_of(source);
        todsetup::Source s;
        std::string err;
        if (todsetup::identify(source, &s, &err) && s.kind == todsetup::SourceKind::Disc) {
            fprintf(stderr, "[install] disc: %s (%s)\n", narrow(source).c_str(), s.what.c_str());
            if (run_install(base, source, &err)) break;
            if (err.empty()) return false;   /* stopped by the player */
        } else if (err.empty()) {
            err = s.what.empty() ? "this is not the game's disc" : s.what + ": the whole disc is needed, not this file";
        }
        fprintf(stderr, "[install] %s: %s\n", narrow(source).c_str(), err.c_str());
        const std::wstring msg = L"This did not work:\n" + widen(err) + L"\n\n" + source.wstring() +
                                 L"\n\nA raw redump .iso is still encrypted: decrypt it first (PS3 Disc Dumper, ps3dec)."
                                 L"\n\nChoose another file?";
        if (MessageBoxW(NULL, msg.c_str(), kTitle, MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY) return false;
        source.clear();
        asked = true;
    }
    /* The language only on a first install: a reinstall over a working game (a .iso dropped again) keeps the
     * player's choice from the F1 page. */
    if (!was_ready) {
        const char* lang = windows_lang();
        tod_ini_write_key("PS3_LANG", lang);
        tod_env_track("PS3_LANG");
        _putenv_s("PS3_LANG", lang);
        fprintf(stderr, "[install] installed; PS3_LANG = %s (from the Windows language; F1 page to change)\n", lang);
    } else {
        fprintf(stderr, "[install] installed again; PS3_LANG kept\n");
    }
    return true;
}
#endif
