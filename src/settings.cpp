/* tod.ini loader: see settings.h. Logic follows dod3-recomp's
 * load_settings_file (MIT). */
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <mutex>
#include <string>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

static std::string s_path = "tod.ini";

static int tod_putenv(const char* name, const char* value)
{
#ifdef _WIN32
    return _putenv_s(name, value) ? -1 : 0;
#else
    return setenv(name, value, 1);
#endif
}

static std::vector<std::string> s_tracked;
static std::mutex s_tracked_lock;   /* the menus and the game thread both track */

static int tracked_locked(const char* n)
{
    for (const auto& k : s_tracked) if (!_stricmp(k.c_str(), n)) return 1;   /* names are case-insensitive, tod.ini keys too */
    return 0;
}

void tod_env_track(const char* n)
{
    std::lock_guard<std::mutex> l(s_tracked_lock);
    if (!tracked_locked(n)) s_tracked.push_back(n);
}

int tod_env_tracked(const char* n)
{
    std::lock_guard<std::mutex> l(s_tracked_lock);
    return tracked_locked(n);
}

static tod_env_list s_outside;   /* the values that tod_env_derive replaced ("" = there was none) */

void tod_env_derive(const char* n, const char* value)
{
    {
        std::lock_guard<std::mutex> l(s_tracked_lock);
        bool known = tracked_locked(n) != 0;
        for (const auto& kv : s_outside) if (!_stricmp(kv.first.c_str(), n)) known = true;
        const char* cur = getenv(n);
        if (!known) s_outside.push_back({ n, cur ? cur : "" });
    }
    tod_putenv(n, value);
}

#ifdef _WIN32
static std::wstring widen(const std::string& s)
{
    std::wstring w(s.size(), 0);   /* never longer than the ANSI text */
    w.resize(MultiByteToWideChar(CP_ACP, 0, s.c_str(), (int)s.size(), &w[0], (int)w.size()));
    return w;
}

std::vector<wchar_t> tod_env_child_block(const tod_env_list& set)
{
    std::vector<std::wstring> drop, vars;
    tod_env_list put = set;
    {
        std::lock_guard<std::mutex> l(s_tracked_lock);
        for (const auto& k : s_tracked) drop.push_back(widen(k));
        for (const auto& kv : s_outside) {
            bool given = tracked_locked(kv.first.c_str()) != 0;   /* chosen in a menu since: tod.ini has it */
            for (const auto& s : set) if (!_stricmp(s.first.c_str(), kv.first.c_str())) given = true;
            if (!given) put.push_back(kv);
        }
    }
    for (const auto& kv : put) drop.push_back(widen(kv.first));

    LPWCH all = GetEnvironmentStringsW();
    for (const wchar_t* p = all; p && *p; p += wcslen(p) + 1) {
        const wchar_t* eq = wcschr(p + 1, L'=');   /* + 1: "=C:=C:\\dir" entries start with '=' */
        const std::wstring name(p, eq ? (size_t)(eq - p) : wcslen(p));
        bool keep = true;
        for (const auto& d : drop) if (!_wcsicmp(d.c_str(), name.c_str())) keep = false;
        if (keep) vars.push_back(p);
    }
    if (all) FreeEnvironmentStringsW(all);
    for (const auto& kv : put) if (!kv.second.empty()) vars.push_back(widen(kv.first) + L"=" + widen(kv.second));

    std::sort(vars.begin(), vars.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::vector<wchar_t> block;
    for (const auto& v : vars) block.insert(block.end(), v.c_str(), v.c_str() + v.size() + 1);
    if (block.empty()) block.push_back(0);
    block.push_back(0);
    return block;
}
#endif

const char* tod_settings_path() { return s_path.c_str(); }

/* Options of older versions that the remastered effects replaced (1.4.0): RT_AO by RSX_CONTACT_SHADOWS and RSX_GI,
 * RSX_SSR by RSX_METAL_FX, RSX_FLOOR_REFL and RSX_ICE_FX. They have no menu row, so an old tod.ini must not leave them on.
 * The environment still sets them, for tests. */
static bool retired(const char* key)
{
    for (const char* k : { "RT_AO", "RT_AO_QUALITY", "RSX_SSR" }) if (!_stricmp(key, k)) return true;
    return false;
}

/* The process code page is UTF-8 since 1.4.0 (res/tod.manifest). A value that is not UTF-8 was saved by an editor in the
 * system's own code page, and up to 1.3.0 it worked: bring it over. Plain ASCII and UTF-8 stay as they are. */
static std::string ini_value(const char* v)
{
#ifdef _WIN32
    if (GetACP() != CP_UTF8 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, v, -1, NULL, 0) > 0) return v;
    UINT cp = 0;
    GetLocaleInfoW(LOCALE_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&cp, sizeof cp / sizeof(WCHAR));
    wchar_t w[512];   /* a line of tod.ini is shorter */
    char u[2048];
    if (cp && MultiByteToWideChar(cp, 0, v, -1, w, 512) > 0 && WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof u, NULL, NULL) > 0) return u;
#endif
    return v;
}

int tod_settings_load(const char* argv0)
{
    std::string beside;
    std::string a = argv0 ? argv0 : "";
#ifdef _WIN32
    /* 1.01: the exe's real path (argv[0] is only "tod" when it was started from PATH or by some launchers) */
    { char m[MAX_PATH * 4]; const DWORD n = GetModuleFileNameA(NULL, m, sizeof m); if (n && n < sizeof m) a = m; }
#endif
    {
        const size_t cut = a.find_last_of("/\\");
        if (cut != std::string::npos) beside = a.substr(0, cut + 1) + "tod.ini";
    }
    /* TOD_INI=<file>: use (and write) that file instead -- test runs must not touch the shared tod.ini */
    const char* ov = getenv("TOD_INI");
    if (ov && *ov) beside = ov; else ov = NULL;
    /* 1.01: the release ships tod.default.ini (an update unzipped over an older version must not replace the
     * player's tod.ini); the first start makes tod.ini from it. */
    if (!ov && !beside.empty()) {
        FILE* t = fopen(beside.c_str(), "r");
        if (t) fclose(t);
        else {
            const std::string def = beside.substr(0, beside.size() - 7) + "tod.default.ini";
            FILE* in = fopen(def.c_str(), "rb");
            FILE* out = in ? fopen(beside.c_str(), "wb") : NULL;
            if (in && out) {
                char buf[8192];
                size_t n;
                while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
                fprintf(stderr, "[settings] made %s from tod.default.ini\n", beside.c_str());
            }
            if (out) fclose(out);
            if (in) fclose(in);
        }
    }
    const std::string tried[2] = { beside, ov ? std::string() : std::string("tod.ini") };
    FILE* f = NULL;
    const char* used = NULL;
    for (int i = 0; i < 2 && !f; i++)
        if (!tried[i].empty() && (f = fopen(tried[i].c_str(), "r")) != NULL) used = tried[i].c_str();
    s_path = used ? used : !beside.empty() ? beside : "tod.ini";
    if (!f) return 0;

    char line[512];
    int applied = 0;
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == ';' || *p == '\n' || *p == '\r' || !*p) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        char* ke = eq;                                   /* key: trimmed */
        while (ke > p && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
        *ke = 0;
        char* v = eq + 1;                                /* value: up to a comment, trimmed */
        while (*v == ' ' || *v == '\t') v++;
        for (char* c = v; *c; c++)
            if (*c == '#' || *c == ';' || *c == '\n' || *c == '\r') {
                *c = 0;
                break;
            }
        char* ve = v + strlen(v);
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
        *ve = 0;
        if (!*p || !*v) continue;                        /* an empty value is "unset" */
        if (retired(p)) { fprintf(stderr, "[settings] tod.ini: %s is ignored, the remastered effects replaced it\n", p); continue; }
        const char* cur = getenv(p);
        if (cur && *cur) continue;                       /* the environment wins */
        if (tod_putenv(p, ini_value(v).c_str()) == 0) { applied++; tod_env_track(p); }
    }
    fclose(f);
    if (applied) fprintf(stderr, "[settings] %d from %s\n", applied, used);
    return applied;
}
