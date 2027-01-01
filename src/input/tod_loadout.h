/*
 * F1 > Loadout: Ratchet's armor, health and weapon levels, changed while playing. The first change keeps a copy of the
 * real equipment and holds every save write (cellSaveData_hold_writes) until the equipment is real again.
 * Command (tod_cheat.cpp, runs on the guest main thread):
 *   loadout=a2:h120:c50:w2.5:w16.0   a armor 0..4, h maximum health, c current health %, w<id>.<level> 0 locked, 1 = V1
 *   loadout=restore                  puts the real equipment back
 */
#pragma once
#include <string>

enum { LOADOUT_ARMOR, LOADOUT_HP_MAX, LOADOUT_HP, LOADOUT_RESTORE, LOADOUT_WEAPON /* + weapon id */ };
enum { LOADOUT_WEAPONS = 24 };

/* any thread (the F1 page) */
const char* tod_loadout_weapon_name(int id);        /* NULL: no such row */
bool        tod_loadout_ready();                    /* a level is running and its values are known; keeps them fresh */
bool        tod_loadout_active();                   /* the equipment is not the real one: saving is held */
std::string tod_loadout_text(int item);
std::string tod_loadout_change(int item, int dir);  /* returns the status line */
std::string tod_loadout_snapshot();                 /* the equipment now, as a loadout= argument; "" without a level */
float       tod_loadout_hp();                       /* Ratchet's health now, -1 without a Ratchet; guest main thread */
void        tod_loadout_hold_story();               /* the story flags are about to change: no save until one is loaded */
bool        tod_loadout_story_held();
bool        tod_loadout_save_loading();

/* guest main thread (tod_cheat.cpp) */
void tod_loadout_refresh();                         /* the values as they are now: a menu that asks only at a key press */
bool tod_loadout_command(const char* args);         /* false: no Ratchet yet, ask again */
void tod_loadout_poll();
