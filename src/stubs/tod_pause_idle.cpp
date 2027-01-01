/*
 * tod_pause_idle.cpp -- TOD_PAUSE_IDLE (default 1, 0 = off, 2 = on with counters): the Anark movie thread sleeps while it has no movie.
 *
 * AnarkMovieManagerThread (func_00637178) polls its mailbox with usleep(30) for ever (loc_00637244), with or without a movie,
 * paused or not. The runtime does a sleep that short as a QPC busy wait with SwitchToThread (sys_timer.c; the nap after a long
 * run of polls is for the main thread only), so the thread holds a whole core. Here that one usleep becomes usleep(1000), which
 * the runtime does on a timer, only while there is no open movie and no request: a new request is seen at most ~1 ms late.
 *
 * The poll is inside the function, so renaming the function cannot reach it: this chains on g_lv2_usleep_pre. main() sets that
 * pointer itself, so tod_pause_idle_install() must be called after it does.
 */
#include "ppu_recomp.h"

#include <stdio.h>
#include <stdlib.h>
#include <chrono>

extern "C" void (*g_lv2_usleep_pre)(ppu_context* ctx, uint64_t* usec);

namespace {

/* The manager object: func_00637178 loads it from TOC-0x65C4 (its TOC is 0x008AFE5C, OPD 0x0087C228) and keeps it in r30. */
const uint32_t kManagerPtr = 0x008AFE5Cu - 0x65C4u;
const uint32_t kRun = 0x000, kRequest = 0x004, kStop = 0x028, kHold = 0x038, kHandle = 0x1D8, kCommand = 0x1DC;
const uint64_t kPollUs = 30, kNapUs = 1000;

void (*s_prev)(ppu_context*, uint64_t*) = nullptr;
bool s_count = false;

void pause_idle_pre(ppu_context* ctx, uint64_t* usec)
{
    if (s_prev) s_prev(ctx, usec);
    if (*usec != kPollUs || (uint32_t)ctx->gpr[11] != 141u) return;   /* 141 = the raw sys_timer_usleep syscall */
    const uint32_t m = vm_read32(kManagerPtr);
    if (!m || (uint32_t)ctx->gpr[30] != m) return;                    /* every other usleep(30) of the title */

    const bool open = (int32_t)vm_read32(m + kHandle) >= 0;
    const bool idle = !open && vm_read8(m + kRun) && !vm_read32(m + kRequest) && !vm_read32(m + kCommand)
                      && !vm_read32(m + kStop) && !vm_read32(m + kHold);
    if (idle) *usec = kNapUs;

    if (!s_count) return;
    /* TOD_PAUSE_IDLE=2, every 5 s: how often the thread was idle (so it napped) and how often it had a movie open (left as the game's own). */
    static uint64_t naps, busy, movie;
    static auto last = std::chrono::steady_clock::now();
    if (idle) naps++; else { busy++; if (open) movie++; }
    const auto now = std::chrono::steady_clock::now();
    if (now - last >= std::chrono::seconds(5)) {
        fprintf(stderr, "[pause-idle] 5 s: %llu naps, %llu polls left alone (%llu with a movie open)\n",
                (unsigned long long)naps, (unsigned long long)busy, (unsigned long long)movie);
        naps = busy = movie = 0;
        last = now;
    }
}

}  // namespace

extern "C" void tod_pause_idle_install(void)
{
    const char* e = getenv("TOD_PAUSE_IDLE");
    if ((e && e[0] == '0') || g_lv2_usleep_pre == pause_idle_pre) return;
    s_count = e && e[0] == '2';
    s_prev = g_lv2_usleep_pre;
    g_lv2_usleep_pre = pause_idle_pre;
    fprintf(stderr, "[pause-idle] on: the movie thread naps while it has no movie\n");
}
