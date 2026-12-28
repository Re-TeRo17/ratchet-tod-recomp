/* spu_decode_dump.c -- decodes a range of a raw SPU image with the runtime's own decoder (spu_decode1 in
 * ps3recomp/runtime/spu/spu_interp.c), one line per instruction:  pc op rt ra rb rc imm target channel word
 * Input of anim_gen.py and coll_gen.py.
 *   spu_decode_dump <image.bin> <load address> <lo:hi> [<lo:hi> ...]  > dump.txt */
#define _CRT_SECURE_NO_WARNINGS
#include "spu_interp.c"
#undef A
#undef B
#undef T
#undef I
#undef DST
#undef DSTC
#undef PREF
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* what spu_interp.c expects from the rest of the runtime; nothing is executed here */
int g_spu_fixstats = 0;
int g_spu_fext = 1;
SPU_THREAD_LOCAL int g_spu_rz;
SPU_THREAD_LOCAL int g_spu_fast_fp;
int g_spu_ls_watch_n, g_spu_ls_probe, g_wws_read_probe, g_wws_code_probe, g_spu_smc_watch, g_spu_ls_dbg;
int (*g_spu_lv2_stop_hook)(spu_context*) = 0;
SPU_THREAD_LOCAL void (*g_spu_trampoline_fn)(spu_context*) = 0;
uint8_t* vm_base = 0;
void spu_fix_note(int kind, int reason) { (void)kind; (void)reason; }
void spu_rz_slow_note(void) {}
spu_lifted_fn spu_lifted_lookup(const spu_context* c, uint32_t a) { (void)c; (void)a; return 0; }
void spu_spurs_taskset_syscall(spu_context* c) { (void)c; }
void spu_trace_pc(spu_context* c, uint32_t pc) { (void)c; (void)pc; }
void spu_ls_watch_slow(uint32_t l, int w, const uint8_t* p, uint32_t pc, uint32_t lr) { (void)l; (void)w; (void)p; (void)pc; (void)lr; }
void spu_colltab_wr(spu_context* c, uint32_t lsa, const uint8_t* p) { (void)c; (void)lsa; (void)p; }
u128 spu_rdch(spu_context* c, uint32_t ch) { (void)c; (void)ch; return spu_zero(); }
uint32_t spu_rchcnt(spu_context* c, uint32_t ch) { (void)c; (void)ch; return 1; }
void spu_wrch(spu_context* c, uint32_t ch, u128 v) { (void)c; (void)ch; (void)v; }

int main(int argc, char** argv)
{
    static uint8_t ls[0x40000];
    if (argc < 4) { fprintf(stderr, "usage: spu_decode_dump <image.bin> <load address> <lo:hi> [...]\n"); return 2; }
    const uint32_t base = (uint32_t)strtoul(argv[2], 0, 0);
    FILE* f = fopen(argv[1], "rb");
    if (!f || base >= sizeof ls) { fprintf(stderr, "cannot load %s at 0x%X\n", argv[1], base); return 2; }
    const uint32_t end = base + (uint32_t)fread(ls + base, 1, sizeof ls - base, f);
    fclose(f);
    for (int k = 3; k < argc; k++) {
        char* e = 0;
        const uint32_t lo = (uint32_t)strtoul(argv[k], &e, 0), hi = (*e == ':') ? (uint32_t)strtoul(e + 1, 0, 0) : 0;
        if (lo < base || hi <= lo || hi > end || (lo & 3)) { fprintf(stderr, "bad range %s (image 0x%X..0x%X)\n", argv[k], base, end); return 2; }
        for (uint32_t pc = lo; pc < hi; pc += 4) {
            const uint8_t* p = ls + pc;
            const uint32_t w = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
            spu_ins d;
            spu_decode1(w, pc, &d);
            printf("%05X %s %d %d %d %d %d %05X %d %08X\n", pc, d.op < SPU_OP_COUNT ? spu_op_name[d.op] : "?", d.rt, d.ra, d.rb, d.rc, d.imm, d.tgt, d.ch, w);
        }
    }
    return 0;
}
