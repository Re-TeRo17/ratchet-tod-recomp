/*
 * tod_menu_alloc.cpp -- the menus' allocator never hands out address 4 (GitHub #50, 28/12).
 *
 * func_006A9ED0(pool, size, ...) serves the menu system (Anark) and its Lua states. Small sizes come from buckets of fixed
 * capacity, the rest from a heap. It returns 4 instead of failing in two cases:
 *   1. the bucket of that size and all the bigger ones are full (the heap is never tried, even when half empty);
 *   2. the heap has no room (func_005BE928 gives 0 and the caller adds the 4 bytes of the block's size word).
 * Every block then lands on the same bytes; the next Lua state built there raises an error nobody handles and the game ends
 * with exit code 1.
 *
 * 1: ask for the biggest bucket size + 1, which the game's own code sends to the heap; its free and realloc look at the size
 *    word in front of the block, so they give it back to the heap by themselves.
 * 2: a reserve of our own, outside the console's memory. func_005BEAF0 (heap free) recognises its blocks; func_005BE778 (heap
 *    destroyed whole, blocks never freed one by one) drops all those of that heap. Freed space is used again.
 *
 * TOD_MENU_ALLOC_FIX=0 turns both off. Tests: TOD_MENU_ALLOC_TEST=1 treats the buckets as full, 2 the heap as well without asking
 * it, 3 really fills each heap the first time it is used, so the game's own failure path runs.
 * TOD_MENU_ALLOC_FIX=0 with test 3 shows the original failure.
 */
#include "ppu_recomp.h"

#include <map>
#include <mutex>
#include <set>
#include <stdio.h>
#include <stdlib.h>

void func_006A9ED0_lifted(ppu_context* ctx);
void func_005BEAF0_lifted(ppu_context* ctx);
void func_005BE778_lifted(ppu_context* ctx);

namespace {

/* 0xB0000000: above the runtime's sys_vm (0x60000000) and sys_memory overflow (0x70000000) windows, below the RSX local memory
 * (0xC0000000); committed on first touch. Only the PPU reads the menus' blocks: SPU DMA would refuse this range. */
const uint32_t kReserve = 0xB0000000u, kReserveSize = 16u << 20;
const uint32_t kFailed = 4u;

std::mutex s_lock;
struct Block { uint32_t len, heap; };
std::map<uint32_t, Block> s_used;                                     /* start of the block -> length, heap it stands in for */
std::map<uint32_t, uint32_t> s_free = { { kReserve, kReserveSize } };   /* start -> length; neighbours always joined */
std::set<uint32_t> s_filled;                                          /* test 3: heaps already filled */

int env_int(const char* name, int def)
{
    const char* e = getenv(name);
    return e && *e ? atoi(e) : def;
}

bool fix_on() { static const bool on = env_int("TOD_MENU_ALLOC_FIX", 1) != 0; return on; }
int test_mode() { static const int m = env_int("TOD_MENU_ALLOC_TEST", 0); return m; }

/* pool: +0 sizes (count, then the sizes), +4 buckets, +8 heap, +0xC first bucket for each size in words (-1: none).
 * bucket (0x20 bytes): +4 free list, +8 bytes in all, +0x10 bytes handed out so far. */
bool buckets_full(uint32_t pool, uint32_t size, uint32_t* biggest)
{
    const uint32_t sizes = vm_read32(pool), n = vm_read32(sizes);
    if (!n || n > 32u) return false;
    *biggest = vm_read32(sizes + n * 4u);
    if ((int32_t)size > (int32_t)*biggest) return false;
    const int32_t first = (int32_t)vm_read32(pool + 0xCu + ((size - 1u) >> 2) * 4u);
    if (first < 0) return false;
    if (test_mode() >= 1) return true;
    const uint32_t buckets = vm_read32(pool + 4);
    for (uint32_t i = (uint32_t)first; i < n; i++) {
        const uint32_t b = buckets + i * 0x20u;
        if (vm_read32(b + 4) || vm_read32(b + 8) > vm_read32(b + 0x10)) return false;
    }
    return true;
}

/* block: +8 heap handle, +0xC size word (the game's own header), +0x10 data */
uint32_t reserve_take(uint32_t heap, uint32_t size)
{
    if (size > kReserveSize) return 0;
    const uint32_t need = (size + 0x10u + 15u) & ~15u;
    std::lock_guard<std::mutex> g(s_lock);
    for (auto it = s_free.begin(); it != s_free.end(); ++it) {
        if (it->second < need) continue;
        const uint32_t p = it->first, left = it->second - need;
        s_free.erase(it);
        if (left) s_free[p + need] = left;
        s_used[p] = Block{ need, heap };
        vm_write32(p + 8u, heap);
        vm_write32(p + 0xCu, size);
        return p + 0x10u;
    }
    return 0;
}

/* s_lock held */
void give_back(uint32_t p, uint32_t len)
{
    auto next = s_free.lower_bound(p);
    if (next != s_free.end() && p + len == next->first) { len += next->second; next = s_free.erase(next); }
    if (next != s_free.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == p) { prev->second += len; return; }
    }
    s_free[p] = len;
}

/* test 3: take everything the heap has left, big pieces first */
void fill_heap(const ppu_context* ctx, uint32_t pool, uint32_t biggest)
{
    const uint32_t heap = vm_read32(pool + 8u);
    {
        std::lock_guard<std::mutex> g(s_lock);
        if (!s_filled.insert(heap).second) return;
    }
    const uint32_t word0 = vm_read32(0);
    uint32_t taken = 0;
    for (uint32_t size = 1u << 20; size; size = size == biggest + 1u ? 0u : size / 2u > biggest ? size / 2u : biggest + 1u) {
        for (;;) {
            ppu_context c = *ctx;
            c.gpr[3] = pool; c.gpr[4] = size;
            func_006A9ED0_lifted(&c);
            if ((uint32_t)c.gpr[3] == kFailed) break;
            taken += size;
        }
    }
    vm_write32(0, word0);
    fprintf(stderr, "[menualloc] TEST: heap %08X filled with %u KB\n", heap, taken >> 10);
}

void note(const char* what, uint32_t pool, uint32_t size, uint32_t lr, int* count)
{
    const int n = ++*count;
    if (n > 4 && (n & (n - 1))) return;   /* the first four, then at 8, 16, 32... */
    fprintf(stderr, "[menualloc] %s: pool %08X, %u bytes, lr %08X (%d times)\n", what, pool, size, lr, n);
}

}  // namespace

void func_006A9ED0(ppu_context* ctx)
{
    const uint32_t pool = (uint32_t)ctx->gpr[3], size = (uint32_t)ctx->gpr[4], lr = (uint32_t)ctx->lr;
    if (!size) { func_006A9ED0_lifted(ctx); return; }
    if (!fix_on()) {   /* with test 3: what the original game does when the heap runs out */
        const uint32_t sizes = vm_read32(pool), n = vm_read32(sizes);
        if (test_mode() == 3 && n && n <= 32u) fill_heap(ctx, pool, vm_read32(sizes + n * 4u));
        func_006A9ED0_lifted(ctx);
        return;
    }

    static int n_buckets, n_heap, n_none;
    uint32_t ask = size, biggest = 0;
    if (buckets_full(pool, size, &biggest)) {
        ask = biggest + 1u;
        ctx->gpr[4] = ask;
        note("small blocks used up, taken from the heap", pool, size, lr, &n_buckets);
    }
    const uint32_t word0 = vm_read32(0);
    if (test_mode() == 3 && biggest) fill_heap(ctx, pool, biggest);
    if (test_mode() == 2 && ask > biggest && biggest) {
        ctx->gpr[3] = kFailed;
    } else {
        func_006A9ED0_lifted(ctx);
    }
    if ((uint32_t)ctx->gpr[3] != kFailed) return;
    vm_write32(0, word0);   /* the game has just written the size word of the block it did not get at address 0 */

    /* the size word must be a heap size: a small one would send the block to the buckets when it is freed */
    if (!biggest) biggest = vm_read32(vm_read32(pool) + vm_read32(vm_read32(pool)) * 4u);
    const uint32_t p = reserve_take(vm_read32(pool + 8u), ask > biggest ? ask : biggest + 1u);
    if (p) { ctx->gpr[3] = p; note("heap full, taken from the reserve", pool, size, lr, &n_heap); }
    else note("NO MEMORY LEFT, the game will not survive this", pool, size, lr, &n_none);
}

/* heap free: r3 = heap handle, r4 = block (its size word) */
void func_005BEAF0(ppu_context* ctx)
{
    const uint32_t p = (uint32_t)ctx->gpr[4];
    if (p < kReserve || p >= kReserve + kReserveSize) { func_005BEAF0_lifted(ctx); return; }
    std::lock_guard<std::mutex> g(s_lock);
    const auto it = s_used.find(p - 0xCu);
    if (it == s_used.end()) return;   /* freed twice, or its heap is gone */
    const uint32_t start = it->first, len = it->second.len;
    s_used.erase(it);
    give_back(start, len);
}

/* heap destroyed: r3 = heap handle */
void func_005BE778(ppu_context* ctx)
{
    {
        const uint32_t heap = (uint32_t)ctx->gpr[3];
        std::lock_guard<std::mutex> g(s_lock);
        s_filled.erase(heap);
        for (auto it = s_used.begin(); it != s_used.end();) {
            if (it->second.heap != heap) { ++it; continue; }
            const uint32_t start = it->first, len = it->second.len;
            it = s_used.erase(it);
            give_back(start, len);
        }
    }
    func_005BE778_lifted(ctx);
}
