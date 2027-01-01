/*
 * F1 > Boss fights: one ready-made fight per boss, and those made by the player (boss, equipment, name), kept in tod_fights.txt
 * beside tod.ini. They start with one press: the level is loaded, its story flags are set as they are when the boss is reached, Ratchet gets the equipment.
 * A fight changes the story flags in memory, so from its start no save is written until a save is loaded or the game restarts.
 */
#pragma once
#include <string>

enum { FIGHT_START, FIGHT_PICK, FIGHT_NEW, FIGHT_BOSS, FIGHT_NAME, FIGHT_EQUIP, FIGHT_DELETE, FIGHT_END };

/* window / render thread (the F1 page) */
std::string tod_fight_text(int item);
std::string tod_fight_change(int item, int dir);    /* returns the status line */
std::string tod_fight_summary();                    /* the equipment of the chosen fight, in words */
bool        tod_fight_running();                    /* one was started: the story in memory is not the player's */
bool        tod_fight_can_edit();                   /* a fight is chosen */
std::string tod_fight_name();
void        tod_fight_rename(const std::string& name);
unsigned    tod_fight_failed();                     /* how many times a boss of another level could not be brought */

/* guest main thread (tod_cheat.cpp) */
void tod_fight_poll();
