/*
 * tod_subtitle_box.cpp -- TOD_SUBTITLE_BOX (default 1, 0 = subtitles without the dark box behind them).
 *
 * The caption queue is func_001E0338 (push) and func_001E08A8 (pop, once a frame). func_001E08A8 hands each line to the message
 * box of the HUD through a virtual call, func_0025F198(r3 = box, r4 = text). The box object holds a panel (+0x6C) with the icon
 * (+0x14E0) and the text (+0x13EC) as children; the dark frame is the panel's own widgets, built by func_00273160. Hiding those
 * widgets leaves icon and text. They stay hidden until shown again, so every line sets the state it wants.
 * Forced lines (queue node +0x14, shown even with subtitles off) are not subtitles and keep the box.
 * TOD_SUBTITLE_LOG=1 prints every line handed to the box.
 */
#include "ppu_recomp.h"

#include <stdio.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern void func_0025F198_lifted(ppu_context*);

namespace {
const uint32_t kQueueReturn = 0x001E0BCC;        /* lr of the virtual call in func_001E08A8 */
const uint32_t kCurrentNode = 0x101D5A88;        /* the line func_001E08A8 has just popped */
const uint32_t kNodeForced = 0x14;
const uint32_t kBoxLocked = 0x15A8, kPanel = 0x6C;   /* locked: func_0025F198 returns without showing the line */
const uint32_t kState = 0x3C, kVisible = 0x5C;   /* func_0065C5C0 shows a widget (2, 1), func_0065C5D8 hides it (0, 0) */
/* the panel's frame widgets (func_00273160): 19 quads of 0xAC bytes from +0x6C, then two composites */
const uint32_t kFirstQuad = 0x6C, kQuadSize = 0xAC, kQuads = 19, kComposites[] = { 0xD30, 0x1054 };

/* read at every call: the F1 menu changes TOD_SUBTITLE_BOX while the game runs */
bool env_is(const char* name, char v) { char b[4] = ""; return GetEnvironmentVariableA(name, b, sizeof b) && b[0] == v; }

struct Widget { uint32_t state, visible; };
const uint32_t kWidgets = kQuads + 2;
Widget g_before[kWidgets];                       /* the frame as the game had it */
uint32_t g_hidden_panel = 0;                     /* the panel whose frame is hidden now, 0 = none */

uint32_t widget_at(uint32_t panel, uint32_t i) { return panel + (i < kQuads ? kFirstQuad + i * kQuadSize : kComposites[i - kQuads]); }

void hide_frame(uint32_t panel)
{
    for (uint32_t i = 0; i < kWidgets; i++) {
        const uint32_t w = widget_at(panel, i);
        if (g_hidden_panel != panel) g_before[i] = { vm_read32(w + kState), vm_read32(w + kVisible) };
        vm_write32(w + kState, 0);
        vm_write32(w + kVisible, 0);
    }
    g_hidden_panel = panel;
}

void restore_frame(uint32_t panel)
{
    if (g_hidden_panel != panel) return;
    for (uint32_t i = 0; i < kWidgets; i++) {
        const uint32_t w = widget_at(panel, i);
        vm_write32(w + kState, g_before[i].state);
        vm_write32(w + kVisible, g_before[i].visible);
    }
    g_hidden_panel = 0;
}
}

void func_0025F198(ppu_context* ctx)
{
    static const bool log = env_is("TOD_SUBTITLE_LOG", '1');
    const uint32_t box = (uint32_t)ctx->gpr[3];
    const uint32_t lr = (uint32_t)ctx->lr;
    func_0025F198_lifted(ctx);
    const bool no_box = env_is("TOD_SUBTITLE_BOX", '0');
    if (!no_box && !g_hidden_panel && !log) return;

    const bool queued = lr == kQueueReturn;
    const bool forced = queued && vm_read8(vm_read32(kCurrentNode) + kNodeForced) != 0;
    const bool hide = no_box && queued && !forced;
    if (log) fprintf(stderr, "[subs] box %08X forced %d hidden %d locked %u lr %08X\n", box, forced, hide, vm_read8(box + kBoxLocked), lr);
    if (vm_read8(box + kBoxLocked)) return;
    if (hide) hide_frame(box + kPanel);
    else restore_frame(box + kPanel);
}
