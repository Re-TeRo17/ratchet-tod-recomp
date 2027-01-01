#include "tod_fight.h"
#include "tod_loadout.h"
#include "../settings.h"
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>
#include <mutex>
#include <vector>

extern "C" void tod_level_go(const char* level_const, const char* folder, const char* spot);
extern "C" int  tod_level_go_state(void);
extern "C" void tod_level_go_cancel(void);
extern "C" void tod_lua_enqueue(const char* chunk);
extern "C" int  tod_lua_waiting(void);
extern "C" void tod_cheat_enqueue(const char* cmds);
extern "C" int  tod_cheat_state(int id);
extern "C" void tod_guest_fetch(const char* level);
extern "C" int  tod_guest_state(void);
extern "C" void tod_guest_forget(void);
extern "C" void tod_guest_leave(void);
extern "C" void tod_guest_ask(const char* cmd);
extern "C" void tod_guest_cancel(void);
extern "C" int (*g_rsx_level_hook)(char* out, size_t n);

namespace {

/* prepare: once, when the level is up. enter: repeated until it holds, so it must do nothing once Ratchet is in the fight; empty:
 * the level's scripts bring him there. respawn: those scripts read the flags only when they start, so Ratchet dies once after
 * prepare. enter also runs after every defeat, so it checks that the boss is not beaten yet
 * (Tachyon has no flag for it: beating him leaves the level). equip: what he has at that point of the story (the developers' own herosetup.lua of the level, read in game). */
/* The later arena challenges are chosen in a menu of the arena's script: while one is wanted, that menu answers with it by itself.
* A respawn loads the level's scripts again and forgets every global, so Ratchet comes back outside the arena and only then the
* menu is changed and the arena's script started, as the teleporter does (d1_warp_into_arena.lua); lost, the challenge starts over.
* Won once, the menu is the game's again: the game sets that flag but never reads it. Only globals: a Lua closure would keep its
* variables open on the game's stack. */
#define ARENA_WON "LVL_IFF_RETURN_CHALLENGE_13_DONE"
#define ARENA_PREPARE \
    "tod_fight_in=nil tod_arena_pick=nil clear_flag(" ARENA_WON ") " \
    "set_flag(LVL_IFF_CHALLENGE_1_DONE) set_flag(LVL_IFF_CHALLENGE_2_DONE) set_flag(LVL_IFF_INFLATOPOD_DONE) " \
    "set_flag(LVL_IFF_SET_TO_RETURN_CHALLENGES) set_flag(LVL_IFF_RETURN_CHALLENGE_9_DONE) set_flag(LVL_IFF_RETURN_CHALLENGE_10_DONE) " \
    "clear_flag(LVL_IFF_CKPT_IN_ARENA) checkpoint_volume(d1_outof_arena_warp_to_spot)"
#define ARENA_START \
    "if not is_script_running([[arena_2]]) then set_segment([[gameplay_arena]]) stop_item_bar() ratchet_set_stache(Ratchet1,true) " \
    "restrict_pirate_guise(Ratchet1,true) load_level_script([[arena_2]]) end"
#define ARENA_ENTER(script) \
    "if not tod_fight_in and not check_flag(" ARENA_WON ") then tod_fight_in=true tod_arena_pick=[[" script "]] " \
    "tod_arena_menu=tod_arena_menu or select_arena_challenge tod_arena_won=tod_arena_won or set_challenge_success " \
    "set_challenge_success=function(i) tod_arena_pick=nil set_flag(" ARENA_WON ") return tod_arena_won(i) end " \
    "select_arena_challenge=function(h,l) local i=1 while tod_arena_pick and l[i] do " \
    "if l[i].script==tod_arena_pick then return i end i=i+1 end return tod_arena_menu(h,l) end " \
    ARENA_START " end"
/* The challenges of the story start by themselves when Ratchet comes back inside the arena; left with the arena's menu open, the
 * level puts him back outside. */
#define ARENA_STORY "tod_arena_pick=nil "
#define STORY_ENTER(done) "if not tod_fight_in and not check_flag(" done ") then tod_fight_in=true " ARENA_START " end"

/* Takes Ratchet to a volume until he is in it, as long as the pirate stands. awake: the level's own note that he has already come
 * out, which a defeat may not clear. */
#define PIRATE_ENTER(pirate, volume, awake) \
    "if not tod_fight_in and is_alive(" pirate ") then if is_in_volume(Ratchet1," volume ") then tod_fight_in=true " \
    "else " awake "=nil hero_warp(Ratchet1," volume ") end end"

#define EQUIP_IRIS  "a2:h51:w1.3:w2.3:w3.5:w4.5:w5.3:w6.4:w7.1:w8.0:w9.5:w10.3:w11.0:w12.0:w13.0:w14.1:w15.0:w16.1:w17.1:w18.0:w19.1:w20.1:w21.0:w22.0:w23.0"
#define EQUIP_SLAGS "a3:h89:w1.3:w2.3:w3.5:w4.5:w5.4:w6.4:w7.5:w8.2:w9.5:w10.3:w11.2:w12.5:w13.1:w14.3:w15.0:w16.1:w17.1:w18.0:w19.1:w20.1:w21.1:w22.1:w23.1"

struct Boss { const char *id, *label, *level, *folder; bool respawn; const char *equip, *prepare, *enter, *guest_level = nullptr, *guest = nullptr; };
const Boss kBoss[] = {
    { "leviathan", "Cobalia Leviathan", "LEVEL_COBALIA", "cobalia", true,
      "a0:h12:w1.1:w2.1:w3.0:w4.0:w5.0:w6.0:w7.0:w8.0:w9.0:w10.0:w11.0:w12.0:w13.0:w14.0:w15.0:w16.0:w17.0:w18.0:w19.0:w20.0:w21.0:w22.0:w23.0",
      "tod_fight_in=nil tod_fight_new=true clear_flag(LVL_COBALIA_ROCK_WALL) checkpoint_volume(Checkpoint03_Pos)",
      /* Fought again after a victory, the level (or its checkpoint) can set the flag back more than once while Ratchet comes back:
       * with the boss there it is cleared until a later turn finds both the flag still off and Ratchet inside. */
      "if tod_fight_new and is_alive(C01_Lev01) then if check_flag(LVL_COBALIA_ROCK_WALL) then clear_flag(LVL_COBALIA_ROCK_WALL) "
      "unobviate(C01_Rock_Wall) tod_fight_in=nil elseif tod_fight_in then tod_fight_new=nil end end "
      "if not tod_fight_in and not check_flag(LVL_COBALIA_ROCK_WALL) then if is_in_volume(Ratchet1,C01_Lev_Camera_Trigger) then tod_fight_in=true "
      "else hero_warp(Ratchet1,C01_Lev_Camera_Trigger) end end" },
    { "crushto", "Crushto", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true,
      "a0:h21:w1.3:w2.4:w3.3:w4.0:w5.0:w6.2:w7.0:w8.0:w9.5:w10.0:w11.0:w12.0:w13.0:w14.0:w15.0:w16.0:w17.0:w18.0:w19.1:w20.1:w21.0:w22.0:w23.0",
      ARENA_STORY "set_flag(LVL_IFF_CHALLENGE_1_DONE) clear_flag(LVL_IFF_CHALLENGE_2_DONE) clear_flag(LVL_IFF_SET_TO_RETURN_CHALLENGES) "
      "set_flag(LVL_IFF_CKPT_IN_ARENA) checkpoint_volume(d1_in_arena_warp_to_spot)",  STORY_ENTER("LVL_IFF_CHALLENGE_2_DONE") },
    { "zorthan", "Zorthan", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true,
      "a2:h51:w1.3:w2.3:w3.5:w4.5:w5.3:w6.4:w7.1:w8.0:w9.5:w10.3:w11.0:w12.0:w13.0:w14.1:w15.0:w16.1:w17.1:w18.0:w19.1:w20.1:w21.0:w22.0:w23.0",
      ARENA_STORY "set_flag(LVL_IFF_CHALLENGE_1_DONE) set_flag(LVL_IFF_CHALLENGE_2_DONE) set_flag(LVL_IFF_INFLATOPOD_DONE) "
      "set_flag(LVL_IFF_SET_TO_RETURN_CHALLENGES) set_flag(LVL_IFF_RETURN_CHALLENGE_9_DONE) clear_flag(LVL_IFF_RETURN_CHALLENGE_10_DONE) "
      "set_flag(LVL_IFF_CKPT_IN_ARENA) checkpoint_volume(d1_in_arena_warp_to_spot)",  STORY_ENTER("LVL_IFF_RETURN_CHALLENGE_10_DONE") },
    { "kerchu", "Kerchu mech", "LEVEL_KERCHU_CITY", "kerchu city", true,
      "a2:h75:w1.3:w2.3:w3.5:w4.5:w5.2:w6.4:w7.1:w8.1:w9.5:w10.3:w11.1:w12.1:w13.0:w14.1:w15.0:w16.1:w17.1:w18.0:w19.1:w20.1:w21.1:w22.1:w23.1",
      "tod_fight_in=nil set_flag(LVL_KERCHU_BOSS_SEEN) clear_flag(LVL_KERCHU_BOSS_DEAD) checkpoint_volume(kboss_continuepoint_pos_1)",
      "if not tod_fight_in and not check_flag(LVL_KERCHU_BOSS_DEAD) then "
      "if is_in_volume(Ratchet1,kboss_vol_start_fight) then tod_fight_in=true else hero_warp(Ratchet1,kboss_vol_start_fight) end end" },
    { "slag", "Captain Slag", "LEVEL_SLAGS_FLEET", "slags_fleet", true,
      "a3:h89:w1.3:w2.3:w3.5:w4.5:w5.4:w6.4:w7.5:w8.2:w9.5:w10.3:w11.2:w12.5:w13.1:w14.3:w15.0:w16.1:w17.1:w18.0:w19.1:w20.1:w21.1:w22.1:w23.1",
      "tod_fight_in=nil set_flag(LVL_SLAG_CHECKPOINT) clear_flag(LVL_SLAG_BOSS_DEFEATED) checkpoint_volume(A_SlagFight_CheckpointTargetVol)",
      "if not tod_fight_in and not check_flag(LVL_SLAG_BOSS_DEFEATED) then if is_in_volume(Ratchet1,A_PirateDoor3_TriggerClose) then tod_fight_in=true "
      "else hero_warp(Ratchet1,A_PirateDoor3_TriggerClose) end end" },
    { "tachyon", "Emperor Tachyon", "LEVEL_FASTOON_II", "fastoon_return", false,
      "a3:h155:w1.3:w2.3:w3.5:w4.5:w5.4:w6.4:w7.5:w8.4:w9.5:w10.3:w11.4:w12.5:w13.5:w14.3:w15.0:w16.1:w17.1:w18.1:w19.1:w20.1:w21.1:w22.1:w23.1",
      "tod_fight_in=nil set_flag(LVL_FASTOON_RETURN_INTRO) set_flag(LVL_FASTOON_RETURN_SKYDIVE_DONE) set_flag(LVL_FASTOON_RETURN_TAL_INTRO_CINE) "
      "set_flag(LVL_FASTOON_RETURN_MISSION_2_DONE) set_flag(LVL_FASTOON_RETURN_MISSION_3_DONE) "
      "set_flag(LVL_FASTOON_RETURN_BOSS_1) set_flag(LVL_FASTOON_RETURN_BOSS_2) checkpoint_volume(checkpoint_boss_respawn_vol)",
      "if not tod_fight_in then if is_in_volume(Ratchet1,C_ally_aware) and not is_in_volume(Ratchet1,C_start_battle_trigger) "
      "then tod_fight_in=true else hero_warp(Ratchet1,C_start_battle_trigger) end end" },
    /* mini-bosses and later arena challenges */
    { "pirate_base", "Pirate Base armored pirate", "LEVEL_PIRATE_BASE", "pirate base", true,
      "a1:h30:w1.3:w2.4:w3.4:w4.1:w5.0:w6.3:w7.0:w8.0:w9.5:w10.1:w11.0:w12.0:w13.0:w14.0:w15.0:w16.0:w17.1:w18.0:w19.1:w20.1:w21.0:w22.0:w23.0",
      "tod_fight_in=nil set_flag(LVL_PIRATE_BASE_MINIBOSS_SPAWNED) checkpoint_volume(RadioTower_checkpointstart)",
      PIRATE_ENTER("PirateBase_MiniBoss", "Door1_RadioSkull_TriggerVolume", "shinglespawned") },
    { "iris1", "Iris armored pirate 1", "LEVEL_IRIS", "iris", true, EQUIP_IRIS,
      "tod_fight_in=nil clear_flag(LVL_IRIS_SHAMUS3_THEME) checkpoint_volume(A_Checkpoint_Lockoutroom)",
      PIRATE_ENTER("A_ShinglePirate1", "A_Shingle1_InnerVol", "A_Shingle1Awake") },
    { "iris2", "Iris armored pirate 2", "LEVEL_IRIS", "iris", true, EQUIP_IRIS,
      "tod_fight_in=nil clear_flag(LVL_IRIS_ICEBRIDGE_DESTROYED) checkpoint_volume(B_CheckpointTrigger_MidwayPoint)",
      PIRATE_ENTER("B_ShinglePirate1", "B_IceBridgeTriggerVol", "shingle1spawned") },
    { "iris3", "Iris armored pirate 3", "LEVEL_IRIS", "iris", true, EQUIP_IRIS,
      "tod_fight_in=nil clear_flag(LVL_IRIS_DESIGNER_CINEMA_5) checkpoint_volume(B_CheckpointTrigger_MidwayPoint)",
      PIRATE_ENTER("B_ShinglePirate2", "B_Shingle2_InnerVol", "b_shingle2awake") },
    { "slags1", "Slag's Fleet armored pirate 1", "LEVEL_SLAGS_FLEET", "slags_fleet", true, EQUIP_SLAGS,
      "tod_fight_in=nil set_flag(LVL_SLAG_DESIGNER_CINEMA_1) clear_flag(LVL_SLAG_CHECKPOINT) checkpoint_volume(A_TrigVol_RunawayPirate)",
      "if not tod_fight_in and is_alive(A1_Pirate15) then damage(Shingle1_ExplosiveBarrels,9999) enemy_wakeup(A1_Pirate15) end "
      PIRATE_ENTER("A1_Pirate15", "A_TrigVol_RunawayPirate", "tod_none") },
    { "slags2", "Slag's Fleet armored pirate 2", "LEVEL_SLAGS_FLEET", "slags_fleet", true, EQUIP_SLAGS,
      "tod_fight_in=nil clear_flag(LVL_SLAG_CHECKPOINT) checkpoint_volume(A_ClankLine2_TrigVol)",
      /* He comes out when the pirates around the fire are dead and Ratchet is in the arena. Its middle is a hole, where every volume
       * of it has its centre: Ratchet walks in from the checkpoint, at the bridge. */
      "if is_alive(A_ShinglePirate1) and get_num_alive(A_Arena_CampfirePirates)>0 then damage(A_Arena_CampfirePirates,99999) end" },
    { "arena8", "Arena: Return of Crushto", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true, EQUIP_IRIS, ARENA_PREPARE, ARENA_ENTER("challenge8") },
    { "arena16", "Arena: Crushto and Zorthan", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true, EQUIP_SLAGS, ARENA_PREPARE, ARENA_ENTER("challenge16") },
    { "arena18", "Arena: Zorthan's Revenge", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true, EQUIP_SLAGS, ARENA_PREPARE, ARENA_ENTER("challenge18") },
    { "arena20", "Arena: the final challenge", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true, EQUIP_SLAGS, ARENA_PREPARE, ARENA_ENTER("challenge20") },
    /* A boss of another level, brought here with its files read from the disc: the arena has no script for him, so tod_guest_* and
     * tod_fight_poll do that part. guest: the class of the pirate and of the three things he throws. */
    { "arena_pirate", "Arena: armored pirate", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true, EQUIP_IRIS, ARENA_PREPARE,
      "hero_warp(Ratchet1,d1_in_arena_warp_to_spot)", "pirate base", "guest=pirate+base|imperial+fight+fest|48.160.137.87|20" },
    /* Slag and the two things he throws (ART ids 0 and 14 of his level); tod_cheat.cpp guest_slag does what his level's script did */
    { "arena_slag", "Arena: Captain Slag", "LEVEL_IMPERIAL_FIGHT_FEST", "imperial fight fest", true, EQUIP_SLAGS, ARENA_PREPARE,
      "hero_warp(Ratchet1,d1_in_arena_warp_to_spot)", "slags_fleet", "guest=slags_fleet|imperial+fight+fest|22.155.102|20" },
};
const int kBosses = (int)(sizeof kBoss / sizeof *kBoss);
const size_t kNameMax = 32, kFightMax = 100;
const uint64_t kAgainMs = 6000, kConfirmMs = 6000, kStartMs = 20000 /* the pause menu keeps saying PRESS AGAIN */, kRespawnMs = 9000, kDieMs = 300000;
const int kTries = 10, kTriesBusy = 3;    /* enter: how often, and how long the page says "Loading" */

struct Fight { std::string name, equip; int boss; };      /* the first kBosses of the list are the ready-made ones, never in the file */

std::mutex s_mx;                          /* everything below, up to the atomics */
std::vector<Fight> s_list;
int s_cur;
bool s_read;
uint64_t s_ask_start, s_ask_delete;       /* the first press of a button that asks twice */
enum { RUN_KILL, RUN_DIE, RUN_HOP, RUN_TRAVEL, RUN_ENTER };
const char *const kHopLevel = "LEVEL_METROPOLIS", *const kHopFolder = "metropolis";   /* no boss there */
struct { int state, boss, tries; std::string equip; uint64_t next; bool god; uint64_t stop; } s_run;     /* god: the god mode goes back on */
bool s_down;                              /* Ratchet is dead, already taken note of */
bool s_guest_told;                         /* the player knows that the guest boss could not be brought */
std::atomic<unsigned> s_failed{ 0 };
bool s_guest_sent, s_guest_won;           /* a guest boss: Ratchet is on his way to the arena; beaten */
bool s_fought;                            /* this start got as far as the equipment: only then a defeat takes him in again */
std::atomic<bool> s_running{ false }, s_busy{ false }, s_live{ false };    /* started; loading; s_run has work left */

/* The name of the level can be missing for a moment (a movie, a menu): that is not another level. */
bool left_level(int boss)
{
    char at[64] = { 0 };
    if (g_rsx_level_hook) g_rsx_level_hook(at, sizeof at);
    return *at && _stricmp(at, kBoss[boss].folder);
}

bool in_level(int boss)
{
    char at[64] = { 0 };
    return g_rsx_level_hook && (g_rsx_level_hook(at, sizeof at), !_stricmp(at, kBoss[boss].folder));
}

std::string file_path()
{
    const std::string p = tod_settings_path();
    const size_t cut = p.find_last_of("/\\");
    return (cut == std::string::npos ? std::string() : p.substr(0, cut + 1)) + "tod_fights.txt";
}

int boss_index(const std::string& id)
{
    for (int i = 0; i < kBosses; i++) if (id == kBoss[i].id) return i;
    return -1;
}

/* One fight per line: name|boss|equipment (the argument of loadout=). A line that is not one is skipped. */
void read_file()
{
    if (s_read) return;
    s_read = true;
    for (int i = 0; i < kBosses; i++) s_list.push_back({ kBoss[i].label, kBoss[i].equip, i });
    FILE* f = fopen(file_path().c_str(), "rb");
    if (!f) return;
    char line[1024];
    while (s_list.size() < kBosses + kFightMax && fgets(line, sizeof line, f)) {
        std::string s = line;
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        const size_t a = s.find('|'), b = a == std::string::npos ? a : s.find('|', a + 1);
        if (b == std::string::npos || !a) continue;
        const int boss = boss_index(s.substr(a + 1, b - a - 1));
        const std::string eq = s.substr(b + 1);
        if (boss < 0 || eq.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.:") != std::string::npos) continue;
        s_list.push_back({ s.substr(0, a).substr(0, kNameMax), eq, boss });
    }
    fclose(f);
}

/* Written whole beside the old one, then swapped in: a crash never leaves half a file. */
bool write_file()
{
    const std::string p = file_path(), tmp = p + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    for (size_t i = kBosses; i < s_list.size(); i++)
        ok = fprintf(f, "%s|%s|%s\n", s_list[i].name.c_str(), kBoss[s_list[i].boss].id, s_list[i].equip.c_str()) > 0 && ok;
    ok = fclose(f) == 0 && ok;
    return ok && MoveFileExA(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

const char* const kNotWritten = "Changed, but tod_fights.txt could not be written: the change is lost when the game closes.";

bool name_used(const std::string& n)
{
    for (const Fight& x : s_list) if (x.name == n) return true;
    return false;
}

std::string free_name(const char* base)
{
    for (int i = 1;; i++) {
        const std::string n = std::string(base) + " " + std::to_string(i);
        if (!name_used(n)) return n;
    }
}

Fight* cur() { return &s_list[s_cur]; }     /* after read_file() there is always one */
bool ready_made() { return s_cur < kBosses; }
const char* const kReadyMade = "This fight is ready-made and stays as it is: press Create to make your own.";

/* The arena menu is the game's again: a challenge left half way must not answer for the player later. */
void drop_pick() { tod_lua_enqueue("tod_arena_pick=nil"); }

/* Nothing left to do, or the fight was left half way: the god mode never stays off. */
void run_done()
{
    if (s_run.state == RUN_HOP || s_run.state == RUN_TRAVEL) tod_level_go_cancel();
    if (s_run.god) { s_run.god = false; tod_cheat_enqueue("god"); }
    s_busy = s_live = false;
}

}   /* namespace */

bool tod_fight_running() { return s_running; }
bool tod_fight_can_edit() { std::lock_guard<std::mutex> g(s_mx); read_file(); return !ready_made(); }
std::string tod_fight_name() { std::lock_guard<std::mutex> g(s_mx); read_file(); return cur()->name; }

std::string tod_fight_text(int item)
{
    std::lock_guard<std::mutex> g(s_mx);
    read_file();
    const Fight* f = cur();
    const uint64_t now = GetTickCount64();
    switch (item) {
    case FIGHT_START:  return s_busy ? "Loading..." : now < s_ask_start ? "Start (are you sure?)" : "Start";
    case FIGHT_NEW:    return "Create";
    case FIGHT_END:    return "Main menu";
    case FIGHT_PICK:   return ready_made() ? f->name + " (ready-made)" : f->name;
    case FIGHT_NAME:   return f->name;
    case FIGHT_BOSS:   return kBoss[f->boss].label;
    case FIGHT_EQUIP:  return "Use what I have now";
    case FIGHT_DELETE: return now < s_ask_delete ? "Delete (are you sure?)" : "Delete";
    }
    return "";
}

std::string tod_fight_summary()
{
    std::lock_guard<std::mutex> g(s_mx);
    read_file();
    const Fight* f = cur();
    int armor = 0, hp = 0, weapons = 0, devices = 0;
    for (const char* p = f->equip.c_str(); *p;) {
        char* e = NULL;
        const char k = *p;
        const long a = strtol(p + 1, &e, 10);
        if (e == p + 1) break;
        long lv = 0;
        if (*e == '.') { const char* q = e + 1; lv = strtol(q, &e, 10); }
        if (k == 'a') armor = (int)a;
        if (k == 'h') hp = (int)a;
        if (k == 'w' && lv > 0) (a < 16 ? weapons : devices)++;
        p = *e == ':' ? e + 1 : e + strlen(e);
    }
    char b[160];
    snprintf(b, sizeof b, "%s: %s, armor %d, %d health, %d weapons, %d devices.", f->name.c_str(), kBoss[f->boss].label, armor, hp, weapons, devices);
    return b;
}

void tod_fight_rename(const std::string& name)
{
    std::string n;
    for (char c : name) if (c >= 32 && c < 127 && c != '|' && n.size() < kNameMax) n += c;
    while (!n.empty() && n.back() == ' ') n.pop_back();
    std::lock_guard<std::mutex> g(s_mx);
    Fight* f = cur();
    if (ready_made() || n.empty() || n == f->name) return;
    f->name = n;
    write_file();
}

std::string tod_fight_change(int item, int dir)
{
    const std::string now_equip = item == FIGHT_NEW || item == FIGHT_EQUIP ? tod_loadout_snapshot() : std::string();
    const bool ready = item != FIGHT_START || tod_loadout_ready();
    std::lock_guard<std::mutex> g(s_mx);
    read_file();
    Fight* f = cur();
    const uint64_t now = GetTickCount64();
    if (item == FIGHT_NEW) {
        if (now_equip.empty()) return "Load a level first: a fight starts from the equipment you have.";
        if (s_list.size() >= kBosses + kFightMax) return "There are 100 fights already: delete one first.";
        const int boss = f->boss;
        s_list.push_back({ free_name(kBoss[boss].label), now_equip, boss });
        s_cur = (int)s_list.size() - 1;
        s_ask_start = s_ask_delete = 0;
        return write_file() ? "Created with the equipment you have now." : kNotWritten;
    }
    if (ready_made() && (item == FIGHT_BOSS || item == FIGHT_EQUIP || item == FIGHT_DELETE)) return kReadyMade;
    switch (item) {
    case FIGHT_PICK:
        s_cur = (s_cur + dir + (int)s_list.size()) % (int)s_list.size();
        s_ask_start = s_ask_delete = 0;
        return "";
    case FIGHT_BOSS:
        f->boss = (f->boss + dir + kBosses) % kBosses;
        s_ask_start = 0;   /* the answer was for the other boss */
        return write_file() ? "Saved." : kNotWritten;
    case FIGHT_EQUIP:
        if (now_equip.empty()) return "Load a level first: this copies the equipment you have.";
        f->equip = now_equip;
        s_ask_start = 0;
        return write_file() ? "This fight now uses the equipment you have." : kNotWritten;
    case FIGHT_DELETE:
        if (now >= s_ask_delete) { s_ask_delete = now + kConfirmMs; return "Press again to delete this fight."; }
        s_ask_delete = 0;
        s_list.erase(s_list.begin() + s_cur);
        if (s_cur >= (int)s_list.size()) s_cur--;
        return write_file() ? "Deleted." : kNotWritten;
    case FIGHT_START:
        if (!ready) return "Load a save first: this needs a running level.";
        if (s_busy) return "The fight is loading.";
        if (!s_running && now >= s_ask_start) {
            s_ask_start = now + kStartMs;
            return "What you have not saved is lost, and nothing is saved until you load a save. Press again to start.";
        }
        s_ask_start = 0;
        /* The game does not reload the level it is in, and there a boss already beaten does not fight again: from his own level the way
         * goes through another one. */
        s_run = { in_level(f->boss) ? RUN_HOP : RUN_TRAVEL, f->boss, 0, f->equip, 0, false, 0 };
        tod_loadout_hold_story();
        drop_pick();
        s_running = s_busy = s_live = true; s_fought = false;
        if (s_run.state == RUN_HOP) tod_level_go(kHopLevel, kHopFolder, "");
        else tod_level_go(kBoss[f->boss].level, kBoss[f->boss].folder, "");
        fprintf(stderr, "[fight] '%s' (%s) %s\n", f->name.c_str(), kBoss[f->boss].id, f->equip.c_str());
        return s_run.state == RUN_HOP ? "Close this page: the fight loads as soon as a movie or a menu of the game is over."
                                      : "Loading the fight. Close this page to play.";
    }
    return "";
}

unsigned tod_fight_failed() { return s_failed; }

void tod_fight_poll()
{
    if (!s_running) return;
    const uint64_t now = GetTickCount64();
    std::lock_guard<std::mutex> g(s_mx);
    const bool held = tod_loadout_story_held();
    if (s_live && (!held || tod_loadout_save_loading())) { run_done(); fprintf(stderr, "[fight] start dropped: a save is loading\n"); }
    if (!held) {
        s_running = false;
        drop_pick();
        tod_guest_cancel();
        fprintf(stderr, "[fight] over: a save was loaded\n");
        return;
    }
    const Boss& b = kBoss[s_run.boss];
    if (b.guest && s_fought && !s_guest_won && !s_down && tod_guest_state() == 2 && tod_loadout_hp() > 0) {
        s_guest_won = true;
        fprintf(stderr, "[fight] the guest boss is beaten\n");
    }
    if (b.guest && s_fought && !s_guest_told && tod_guest_state() < 0) {
        s_guest_told = true; s_failed++;
        fprintf(stderr, "[fight] the guest boss could not be brought here\n");
    }
    /* Beaten: the checkpoint can be outside the room of the boss (Slag's corridor), so he is taken in again. */
    if (s_fought && left_level(s_run.boss)) { s_fought = false; drop_pick(); tod_guest_leave(); }
    if (held && s_fought && *b.enter) {
        const bool down = tod_loadout_hp() == 0;
        if (down && !s_down && !s_guest_won && !s_guest_told) {
            tod_guest_forget(); s_guest_sent = false;
            tod_lua_enqueue("tod_fight_in=nil");
            s_run.state = RUN_ENTER; s_run.next = now + kRespawnMs;
            s_run.tries = 1;                           /* not 0: the equipment is given once, at the start */
            s_live = true;
        }
        s_down = down;
    }
    if (!s_live) return;
    if (s_run.state == RUN_KILL) {
        s_run.god = tod_cheat_state(0) > 0;
        if (s_run.god) tod_cheat_enqueue("god=0");
        tod_lua_enqueue(b.prepare);
        s_run.state = RUN_DIE; s_run.next = now + 1000; s_run.stop = now + kDieMs;
        return;
    }
    if (s_run.state == RUN_DIE) {                      /* nothing hurts him while a level opens: again until he falls */
        if (tod_loadout_hp() == 0) { s_down = true; s_run.state = RUN_ENTER; s_run.next = now + kRespawnMs; return; }
        if (now < s_run.next) return;
        s_run.next = now + 1000;
        if (now > s_run.stop || !in_level(s_run.boss)) { run_done(); drop_pick(); fprintf(stderr, "[fight] Ratchet did not fall: not started\n"); return; }
        if (!tod_lua_waiting()) tod_lua_enqueue("damage(Ratchet1,99999)");   /* never two: the second would hit him after the respawn */
        return;
    }
    if (s_run.state == RUN_HOP) {
        const int st = tod_level_go_state();
        if (st == 3) { run_done(); fprintf(stderr, "[fight] the level could not be left\n"); return; }
        if (st != 4) return;
        tod_level_go(b.level, b.folder, "");
        s_run.state = RUN_TRAVEL;
        return;
    }
    if (s_run.state == RUN_TRAVEL) {
        const int st = tod_level_go_state();
        if (st == 3) { run_done(); tod_guest_cancel(); fprintf(stderr, "[fight] the level did not load\n"); return; }
        if (st != 4) return;
        tod_guest_leave();                             /* of an earlier fight: that load of the level is gone */
        s_guest_sent = s_guest_won = s_guest_told = false;
        if (b.guest) tod_guest_fetch(b.guest_level);
        if (b.respawn) { s_run.state = RUN_KILL; return; }
        tod_lua_enqueue(b.prepare);
        s_run.state = RUN_ENTER; s_run.next = now + 500;
    }
    if (now < s_run.next) return;
    if (s_run.tries == kTries || !in_level(s_run.boss)) { if (!in_level(s_run.boss)) { drop_pick(); tod_guest_cancel(); } run_done(); return; }
    if (!s_run.tries) {
        tod_cheat_enqueue(("loadout=" + s_run.equip).c_str());
        if (s_run.god) { s_run.god = false; tod_cheat_enqueue("god"); }
        s_fought = true;
    }
    if (b.guest && s_guest_sent) {
        if (tod_lua_waiting()) { s_run.next = now + 500; return; }      /* not in the arena yet */
        tod_guest_ask(b.guest);
        run_done();
        return;
    }
    s_guest_sent = true;
    if (++s_run.tries >= kTriesBusy) s_busy = false;
    s_run.next = now + (b.respawn ? kAgainMs / 3 : kAgainMs);   /* a respawn has put him there already: a late check would pull him back into the volume */
    if (!*b.enter) { run_done(); return; }
    tod_lua_enqueue(b.enter);
}
