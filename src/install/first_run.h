/*
 * nobat (1.4.0, issue #16): a double-click on tod.exe does what Install.bat and Play.bat did, with no .bat and
 * no PowerShell (they do not run under Proton/SteamOS).
 *  - tod_selflog_launch(): when tod.exe owns a console of its own (double-click, Steam/Proton launch), it starts
 *    itself again as the game process, with stdout and stderr in log\tod.log beside the exe (the previous run's in
 *    log\tod.previous.log, as Play.bat did) and no console, closes its console and waits; a crash gets a message
 *    box. Started from a script or a terminal that redirects or shares the console: nothing.
 *    TOD_SELF_LOG=0: never; =1: also with a shared console. Read from the environment only (tod.ini is not read yet).
 *  - tod_first_run_install(): the game files are missing: the player picks the decrypted disc in the Windows file
 *    window (or drags the .iso onto tod.exe), a progress window shows the install, PS3_LANG becomes the Windows
 *    language (changeable in the F1 page). Then the game starts.
 */
#pragma once
#include <filesystem>

#ifdef _WIN32
/* Call first in main(). True when this process was the launcher and the game has ended: return *exit_code. */
bool tod_selflog_launch(int* exit_code);
/* True in the game process the launcher started (TOD_SELF_LOGGED=1, inherited by tod_v2.exe and the restarts):
 * errors go to a message box because nobody sees a console. */
bool tod_selflog_active(void);

/* Installs into `base` (the exe's folder). `source`: a disc path given on the command line (drag and drop), or
 * empty to ask. Returns true when the game is installed. Shows its own messages. */
bool tod_first_run_install(const std::filesystem::path& base, const std::filesystem::path& source);
#endif
