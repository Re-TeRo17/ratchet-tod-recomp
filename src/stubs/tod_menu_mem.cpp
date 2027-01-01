/*
 * tod_menu_mem.cpp -- how full the menus' memory is.
 *
 * The menu system (Anark) and its Lua states live in two fixed heaps that func_0062BB48 makes once. When a heap has no room the
 * game's allocator (func_006A9ED0) returns address 4 instead of failing, everything after that lands on the same bytes, and the
 * first Lua error with no handler ends the game with exit code 1 (GitHub #50).
 *
 * TOD_MENU_MEM=N: one line every N seconds. Always: one warning each time the largest free piece falls under 10% of the
 * heap, or a set of small blocks is more than 90% full (small blocks have a fixed number of places for each size).
 * Read only; the walk is bounded, so a list that changes under it can give one wrong number, never a hang.
 */
#include "ppu_recomp.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

const uint32_t kAnarkPool = 0x10721C00u + 0x474u, kLuaPoolPtr = 0x10724DD0u, kHeapTable = 0x10690690u;

struct Use { uint32_t total, used, largest, blocks, pool_blocks, base, tight_used, tight_cap, tight_size; };

bool ok(uint32_t a)
{
    MEMORY_BASIC_INFORMATION m;
    return a >= 0x10000u && a < 0xF0000000u && VirtualQuery(vm_base + a, &m, sizeof m) && m.State == MEM_COMMIT &&
           (m.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_EXECUTE_READWRITE));
}

/* pool: +0 bucket sizes, +4 buckets (0x20 each: +4 free list, +8 places, +0x10 places handed out so far, +0x14 blocks in use), +8 heap index. heap (0x30 bytes): +0 nodes,
 * +4 base, +0x1C units, +0x20 unit size, +0x24 first node; node: next, prev, start, size (16 bits each). */
bool measure(uint32_t pool, Use* u)
{
    *u = Use{};
    if (!ok(pool) || !ok(vm_read32(kHeapTable)) || vm_read32(pool + 8) == 0xFFFFFFFFu) return false;   /* -1: pool not set up */
    const uint32_t h = vm_read32(kHeapTable) + vm_read32(pool + 8) * 0x30u;
    if (!ok(h)) return false;
    const uint32_t nodes = vm_read32(h), units = vm_read32(h + 0x1C), unit = vm_read32(h + 0x20);
    if (!ok(nodes) || !unit || !units || units > 0x1000000u) return false;
    uint32_t end = 0, used = 0, gap = 0, n = 0;
    for (uint32_t i = vm_read16(h + 0x24); i != 0xFFFFu && n < 0x10000u; n++) {
        const uint32_t p = nodes + i * 8u, start = vm_read16(p + 4), size = vm_read16(p + 6);
        if (start > end && start - end > gap) gap = start - end;
        end = start + size; used += size;
        i = vm_read16(p);
    }
    if (end < units && units - end > gap) gap = units - end;
    u->total = units * unit; u->used = used * unit; u->largest = gap * unit; u->blocks = n; u->base = vm_read32(h + 4);
    const uint32_t sizes = vm_read32(pool), buckets = vm_read32(pool + 4);
    if (ok(sizes) && ok(buckets))
        for (uint32_t i = 0, c = vm_read32(sizes); i < c && i < 64u; i++) {
            const uint32_t b = buckets + i * 0x20u, in_use = vm_read32(b + 0x14u), cap = vm_read32(b + 8u);
            u->pool_blocks += in_use;
            if (cap && (!u->tight_cap || (uint64_t)in_use * u->tight_cap > (uint64_t)u->tight_used * cap)) {
                u->tight_used = in_use; u->tight_cap = cap; u->tight_size = vm_read32(sizes + 4u + i * 4u);
            }
        }
    return true;
}

DWORD WINAPI watch(void*)
{
    const char* e = getenv("TOD_MENU_MEM");
    const int every = e ? atoi(e) : 0;
    bool low[2] = { false, false };
    for (uint32_t s = 0;; s += 5) {
        Sleep(5000);
        if (!vm_base) continue;
        for (int k = 0; k < 2; k++) {
            const char* name = k ? "Lua" : "scenes";
            Use u;
            const uint32_t pool = k ? (ok(kLuaPoolPtr) ? vm_read32(kLuaPoolPtr) : 0u) : kAnarkPool;
            if (!measure(pool, &u)) {
                if (every > 0 && s % 60 == 0) {
                    const uint32_t tab = ok(kHeapTable) ? vm_read32(kHeapTable) : 0u, idx = ok(pool) ? vm_read32(pool + 8) : 0u, h = tab + idx * 0x30u;
                    fprintf(stderr, "[menumem] %u s %s: not there (pool %08X table %08X index %u heap %08X %08X %08X)\n", s, name, pool, tab, idx,
                            ok(h) ? vm_read32(h) : 0u, ok(h) ? vm_read32(h + 0x1C) : 0u, ok(h) ? vm_read32(h + 0x20) : 0u);
                }
                continue;
            }
            const bool now = u.largest < u.total / 10u || (u.tight_cap && (uint64_t)u.tight_used * 10u > (uint64_t)u.tight_cap * 9u);
            if (now && !low[k]) fprintf(stderr, "[menumem] %s: nearly full, %u of %u KB used, largest free piece %u KB, %u of %u blocks of %u bytes\n", name, u.used >> 10, u.total >> 10,
                                         u.largest >> 10, u.tight_used, u.tight_cap, u.tight_size);
            low[k] = now;
            if (every > 0 && s % (uint32_t)(every < 5 ? 5 : every / 5 * 5) == 0)
                fprintf(stderr, "[menumem] %u s %s: %u of %u KB, largest free %u KB, %u blocks, %u small (fullest: %u of %u of %u bytes), base %08X\n", s, name,
                        u.used >> 10, u.total >> 10, u.largest >> 10, u.blocks, u.pool_blocks, u.tight_used, u.tight_cap, u.tight_size, u.base);
        }
    }
}

struct Start { Start() { HANDLE t = CreateThread(nullptr, 0, watch, nullptr, 0, nullptr); if (t) CloseHandle(t); } } s_start;

}  // namespace
