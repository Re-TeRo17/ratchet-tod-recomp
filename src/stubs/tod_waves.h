/* TOD_WAVES: waves of the current level's own enemies around Ratchet (tod_waves.cpp). */
#pragma once
#include <stdint.h>

/* One call per pad poll (tod_cheat_poll). Does nothing unless TOD_WAVES is 1..3 and the caller is the guest main thread. */
extern "C" void tod_waves_poll(void);

/* Exported by tod_cheat.cpp for the waves. */

/* Ratchet's live entity, 0 when there is none. */
extern "C" uint32_t tod_cheat_player_entity(void);
/* Runs "spawn=idx:n:dist" around Ratchet on the guest thread. Fills out[i] = { entity, handle } for the enemies made
 * (at most 16, at most max) and returns how many. */
extern "C" int tod_cheat_spawn_ring(unsigned idx, unsigned n, float dist, uint32_t (*out)[2], int max);
/* Wakes and alerts the enemy with this handle, as the level scripts do. */
extern "C" void tod_cheat_wake(uint32_t handle);
