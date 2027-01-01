/*
 * tod_list_guard.cpp -- TOD_LIST_FIX (default on, 0 = the game's own code): the follower lists of the animation nodes.
 *
 * A node is in at most one circular list: +4 owner, +8 next, +0xC prev; the owner keeps the head at +0x34. The game never checks
 * that: inserting a node that is still in a list, or removing it through a former owner, leaves the old list pointing at a node
 * that is later zeroed, and the clear (func_0048F380) then walks address 0 for ever (player report #217451: the game froze after
 * about 1.5 hours). Here a node leaves its list before it enters another one, is removed from the list it really is in, and the
 * clear ends on a broken link. On a sound list the memory written is the same as the game's.
 *
 * The three functions are leaves; the lock makes each of them whole if two guest threads use the lists at once.
 */
#include "ppu_recomp.h"

#include <stdio.h>
#include <stdlib.h>
#include <mutex>

extern "C" void ppu_dump_guest_stack(ppu_context*, const char*);
extern void func_0048F2D0_lifted(ppu_context*);
extern void func_0048F320_lifted(ppu_context*);
extern void func_0048F380_lifted(ppu_context*);
extern void func_00761CAC_lifted(ppu_context*);

namespace {

const uint32_t kOwner = 0x4, kNext = 0x8, kPrev = 0xC, kHead = 0x34;
const int kMaxNodes = 65536;   /* far above any real list: only a cycle that misses the head gets there */

const int kMaxDepth = 128;   /* a red-black tree this deep would hold billions of nodes */

std::mutex s_lock;

bool enabled()
{
    static const bool on = [] { const char* e = getenv("TOD_LIST_FIX"); return !(e && e[0] == '0'); }();
    return on;
}

bool ok(uint32_t a) { return a >= 0x10000u && a < 0xF0000000u; }

void report(ppu_context* ctx, const char* what, uint32_t owner, uint32_t node)
{
    static int n;
    if (n >= 8) return;
    n++;
    fprintf(stderr, "[listfix] %s: owner %08X head %08X, node %08X owner %08X next %08X prev %08X, lr %08X\n", what, owner,
            ok(owner) ? vm_read32(owner + kHead) : 0u, node, ok(node) ? vm_read32(node + kOwner) : 0u,
            ok(node) ? vm_read32(node + kNext) : 0u, ok(node) ? vm_read32(node + kPrev) : 0u, (uint32_t)ctx->lr);
    ppu_dump_guest_stack(ctx, "listfix");
}

void report_tree(ppu_context* ctx, const char* what, uint32_t header)
{
    static int n;
    if (n >= 8) return;
    n++;
    fprintf(stderr, "[listfix] %s: header %08X root %08X\n", what, header, ok(header) ? vm_read32(header + 0x4) : 0u);
    ppu_dump_guest_stack(ctx, "listfix");
}

void forget(uint32_t node)
{
    vm_write32(node + kOwner, 0);
    vm_write32(node + kNext, 0);
    vm_write32(node + kPrev, 0);
}

/* both neighbours point back at the node: it really is in a list (a pool block may hold old data) */
bool linked(uint32_t node)
{
    const uint32_t next = vm_read32(node + kNext), prev = vm_read32(node + kPrev);
    return ok(next) && ok(prev) && vm_read32(next + kPrev) == node && vm_read32(prev + kNext) == node;
}

/* `node` is linked. The head moves to the previous node, as in the game. */
void unlink(uint32_t owner, uint32_t node)
{
    const uint32_t next = vm_read32(node + kNext), prev = vm_read32(node + kPrev);
    if (prev != node) {
        vm_write32(prev + kNext, next);
        vm_write32(next + kPrev, prev);
    }
    if (ok(owner) && vm_read32(owner + kHead) == node) vm_write32(owner + kHead, prev == node ? 0 : prev);
    forget(node);
}

}  // namespace

/* insert at the end: r3 = owner, r4 = node */
void func_0048F2D0(ppu_context* ctx)
{
    if (!enabled()) { func_0048F2D0_lifted(ctx); return; }
    const uint32_t owner = (uint32_t)ctx->gpr[3], node = (uint32_t)ctx->gpr[4];
    std::lock_guard<std::mutex> l(s_lock);
    if (ok(node) && linked(node)) {
        report(ctx, "insert of a node already in a list", owner, node);
        unlink(vm_read32(node + kOwner), node);
    }
    func_0048F2D0_lifted(ctx);
}

/* remove: r3 = owner, r4 = node */
void func_0048F320(ppu_context* ctx)
{
    if (!enabled()) { func_0048F320_lifted(ctx); return; }
    const uint32_t owner = (uint32_t)ctx->gpr[3], node = (uint32_t)ctx->gpr[4];
    if (!ok(node)) { func_0048F320_lifted(ctx); return; }
    std::lock_guard<std::mutex> l(s_lock);
    if (linked(node)) {
        const uint32_t real = vm_read32(node + kOwner);
        if (real != owner) report(ctx, "remove through another owner", owner, node);
        unlink(ok(real) ? real : owner, node);
        return;
    }
    if (vm_read32(node + kNext) || vm_read32(node + kPrev)) report(ctx, "remove of a node with broken links", owner, node);
    if (ok(owner) && vm_read32(owner + kHead) == node) vm_write32(owner + kHead, 0);
    forget(node);
}

/* clear: r3 = owner */
void func_0048F380(ppu_context* ctx)
{
    if (!enabled()) { func_0048F380_lifted(ctx); return; }
    const uint32_t owner = (uint32_t)ctx->gpr[3];
    if (!ok(owner)) { func_0048F380_lifted(ctx); return; }
    std::lock_guard<std::mutex> l(s_lock);
    const uint32_t head = vm_read32(owner + kHead);
    if (!head) return;
    uint32_t back = ok(head) ? vm_read32(head + kPrev) : 0, cur = head;
    int left = kMaxNodes;
    while (ok(cur) && left-- > 0) {
        const uint32_t next = vm_read32(cur + kNext);
        if (next != head && (!ok(next) || vm_read32(next + kOwner) != owner)) {
            report(ctx, "clear met a broken link", owner, cur);
            /* the nodes behind the break are reached from the other side */
            while (ok(back) && back != cur && vm_read32(back + kOwner) == owner && left-- > 0) {
                const uint32_t prev = vm_read32(back + kPrev);
                forget(back);
                back = prev;
            }
            forget(cur);
            break;
        }
        forget(cur);
        if (next == head) break;
        cur = next;
    }
    vm_write32(owner + kHead, 0);
}

/* The whole tree is checked, not one path: the lifted walks follow left (+0), parent (+4) and right (+8). A child whose parent link
 * does not point back is a break, which also rules out cycles. */
static bool tree_sound(uint32_t header, uint32_t root)
{
    struct Item { uint32_t node, parent; } stack[kMaxDepth];
    int depth = 0, visits = 0;
    stack[depth++] = { root, header };
    while (depth > 0) {
        if (++visits > 4 * kMaxNodes) return false;   /* the same node as both children, again and again */
        const Item it = stack[--depth];
        if (!ok(it.node)) return false;
        if (vm_read8(it.node + 0x15)) continue;
        if (vm_read32(it.node + 0x4) != it.parent || depth + 2 > kMaxDepth) return false;
        stack[depth++] = { vm_read32(it.node + 0x8), it.node };
        stack[depth++] = { vm_read32(it.node + 0x0), it.node };
    }
    return true;
}

/* Anark: tells the listeners about a new element (r3 = the element manager, r4 = element), right after CreateElement. It follows the
 * same kind of tree (header at manager + 0x4EC, root at +4, sentinel byte at +0x15): with a dead manager or a zeroed link it would
 * read address 0 for ever. */
void func_00761CAC(ppu_context* ctx)
{
    if (enabled()) {
        const uint32_t mgr = (uint32_t)ctx->gpr[3], header = ok(mgr) ? vm_read32(mgr + 0x4EC) : 0;
        if (!ok(header) || !tree_sound(header, vm_read32(header + 0x4))) { report_tree(ctx, "broken listener tree", header); return; }
    }
    func_00761CAC_lifted(ctx);
}

extern void func_00765CC8_lifted(ppu_context*);
extern void func_00765AAC_lifted(ppu_context*);

/* Anark's element store (r3; header at +4: leftmost node at +0, root at +4; node: left +0, parent +4, right +8, key +0xC, sentinel byte
 * +0x11). Player report #186082: a zeroed root made every walk read address 0 for ever. The nodes are still linked, so the root is
 * found again by climbing from the leftmost node. */
static void elem_root_repair(ppu_context* ctx, uint32_t store)
{
    const uint32_t header = ok(store) ? vm_read32(store + 0x4) : 0;
    if (!ok(header) || vm_read32(header + 0x4)) return;
    report_tree(ctx, "broken element tree", header);
    uint32_t node = vm_read32(header + 0x0);
    if (node == header) { vm_write32(header + 0x4, header); return; }   /* empty tree */
    for (int i = 0; i < kMaxDepth && ok(node) && node != header; i++) {
        const uint32_t parent = vm_read32(node + 0x4);
        if (parent == header) {
            vm_write32(header + 0x4, node);
            static int n;
            if (n++ < 8) fprintf(stderr, "[listfix] element tree: root %08X put back\n", node);
            return;
        }
        node = parent;
    }
}

void func_00765CC8(ppu_context* ctx)
{
    if (enabled()) elem_root_repair(ctx, (uint32_t)ctx->gpr[3]);
    func_00765CC8_lifted(ctx);
}

void func_00765AAC(ppu_context* ctx)
{
    if (enabled()) elem_root_repair(ctx, (uint32_t)ctx->gpr[3]);
    func_00765AAC_lifted(ctx);
}

/* Takes an element out of the store (r3 = store): the same walk from the root. */
extern void func_007654F8_lifted(ppu_context*);
void func_007654F8(ppu_context* ctx)
{
    if (enabled()) elem_root_repair(ctx, (uint32_t)ctx->gpr[3]);
    func_007654F8_lifted(ctx);
}

/* Is this element (address at r4) still in the store? The game's std::set::count, ended also by a null node. */
extern void func_007653C4_lifted(ppu_context*);
void func_007653C4(ppu_context* ctx)
{
    if (!enabled()) { func_007653C4_lifted(ctx); return; }
    const uint32_t store = (uint32_t)ctx->gpr[3], key = vm_read32((uint32_t)ctx->gpr[4]);
    elem_root_repair(ctx, store);
    const uint32_t header = ok(store) ? vm_read32(store + 0x4) : 0;
    uint32_t node = ok(header) ? vm_read32(header + 0x4) : 0;
    bool found = false;
    for (int i = 0; i < kMaxDepth && ok(node) && !vm_read8(node + 0x11); i++) {
        const uint32_t k = vm_read32(node + 0xC);
        if (k == key) { found = true; break; }
        node = vm_read32(node + (k < key ? 0x8 : 0x0));
    }
    ctx->gpr[3] = found ? 1 : 0;
}

/* Anark's CElementStore::CreateElement met a null node (tools/combat_log_ppu_patch.cmake): the element is not stored. */
extern "C" void tod_elem_store_broken(ppu_context* ctx, uint32_t header)
{
    report_tree(ctx, "broken element tree", header);
}
