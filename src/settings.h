/*
 * tod.ini: the player's settings. KEY = VALUE lines; # or ; start a comment
 * (a whole line, or the end of a value). Every key is one of the environment
 * variables the port or the runtime already reads (TOD_FPS, RSX_SCALE, ...), so
 * the file is a friendlier spelling of the same switches. A variable that is
 * already set in the environment wins over the file. The file is looked for
 * beside the executable, then in the current directory. Same semantics as
 * dod3-recomp's dod3.ini (MIT, see THIRD_PARTY_NOTICES.md).
 *
 * tod_settings_load() must run first in main(), before anything reads getenv.
 */
#pragma once

/* Reads tod.ini and sets each key not already in the environment. Returns the
 * number of keys applied. argv0 is the program path (may be NULL). */
int tod_settings_load(const char* argv0);

/* The file that was read, else where it would be (beside the executable). */
const char* tod_settings_path();

/* variables this process set itself (tod.ini, defaults, F1): a restart must not inherit them */
void tod_env_track(const char* name);
int  tod_env_tracked(const char* name);
/* a value this process works out from another setting: applied here, but a restart gets the one that was there before */
void tod_env_derive(const char* name, const char* value);

#ifdef _WIN32
#include <string>
#include <utility>
#include <vector>
typedef std::vector<std::pair<std::string, std::string>> tod_env_list;

/* Environment block (CREATE_UNICODE_ENVIRONMENT) for a restart: this process's variables without the tracked ones, so the
 * new process reads tod.ini again, then `set` on top ("" removes). This process's own environment is left alone. */
std::vector<wchar_t> tod_env_child_block(const tod_env_list& set);
#endif
