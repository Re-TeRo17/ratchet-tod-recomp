#!/usr/bin/env python3
"""anim_gen.py -- mechanical translation of one SPU function of the game's animation job into C.

    anim_gen.py <dump.txt> <NAME> <lo> <hi> <spu_interp.c>  > anim_gen_<NAME>.inc

The dump comes from spu_decode_dump (one decoded instruction per line). Registers become u128 R[n], branch targets become
labels, every instruction becomes the spu_* helper the interpreter uses for it (the table is read from spu_interp.c).
Register saves/restores (negative offsets from r1, r0 at 0x10(r1)) are left out, because the C function has its own locals;
loads and stores at offsets >= 0 from r1 are real (local arrays in local store).
The output is derived from the game: never commit or share it. make_native.py runs this for you."""
import re, sys
if len(sys.argv) != 6: sys.exit(__doc__)
dump, name, lo, hi, INTERP = sys.argv[1], sys.argv[2], int(sys.argv[3], 0), int(sys.argv[4], 0), sys.argv[5]

# op -> (destination, helper, arguments), read from the interpreter (case SPU_x: DST|DSTC = spu_x(...); break;)
tab = {}
for m in re.finditer(r"case SPU_(\w+):\s*(DSTC|DST)\s*=\s*(spu_\w+)\(([^;]*)\)\s*;\s*break;", open(INTERP).read()):
    tab[m.group(1)] = (m.group(2), m.group(3), [a.strip() for a in m.group(4).split(",")])

ins = []
for ln in open(dump):
    p = ln.split()
    pc, op = int(p[0], 16), p[1]
    rt, ra, rb, rc, imm = map(int, p[2:7]); tgt = int(p[7], 16); ch = int(p[8]); w = int(p[9], 16)
    ins.append(dict(pc=pc, op=op, rt=rt, ra=ra, rb=rb, rc=rc, imm=imm, tgt=tgt, ch=ch, w=w))
byp = {i['pc']: i for i in ins}
def L(pc): return "L_%05X" % pc
def R(n): return "R[%d]" % n
def W0(n): return "R[%d]._u32[0]" % n
def imm(v): return "(%d)" % v

calls = set(); tails = set(); labels = set()
out = []
def emit(pc, s): out.append((pc, s))
for k, i in enumerate(ins):
    op, rt, ra, rb, rc, im, pc = i['op'], i['rt'], i['ra'], i['rb'], i['rc'], i['imm'], i['pc']
    nxt = pc + 4
    s = None
    if op in ("nop", "lnop", "sync", "dsync", "hbr", "hbra", "hbrr"): s = ";"
    elif op == "il": s = "%s = spu_il(%s);" % (R(rt), imm(im))
    elif op == "ilh": s = "%s = spu_ilh((uint16_t)%s);" % (R(rt), imm(im))
    elif op == "ilhu": s = "%s = spu_splat_u32((uint32_t)%s << 16);" % (R(rt), imm(im))
    elif op == "ila": s = "%s = spu_splat_u32((uint32_t)%s & 0x3FFFF);" % (R(rt), imm(im))
    elif op == "iohl": s = "%s = spu_ori(%s, (int32_t)((uint32_t)%s & 0xFFFF));" % (R(rt), R(rt), imm(im))
    elif op == "fsmbi": s = "%s = spu_fsmbi(%s);" % (R(rt), imm(im))
    elif op in ("lqd", "lqx", "lqa", "lqr"):
        if op == "lqd":
            if ra == 1 and im < 0: s = ";"                       # register restore (not needed)
            elif ra == 1 and rt == 0: s = ";"
            else: a = "%s + (uint32_t)%s" % (W0(ra), imm(im))
        elif op == "lqx": a = "%s + %s" % (W0(ra), W0(rb))
        else: a = "0x%05X" % i['tgt']
        if s is None: s = "%s = LQ(ls, %s);" % (R(rt), a)
    elif op in ("stqd", "stqx", "stqa", "stqr"):
        if op == "stqd":
            if ra == 1 and im < 0: s = ";"
            elif ra == 1 and rt == 0 and im == 16: s = ";"
            elif ra == 1 and rt == 1: s = ";"                    # back-chain
            else: a = "%s + (uint32_t)%s" % (W0(ra), imm(im))
        elif op == "stqx": a = "%s + %s" % (W0(ra), W0(rb))
        else: a = "0x%05X" % i['tgt']
        if s is None: s = "SQ(ls, %s, %s);" % (a, R(rt))
    elif op == "wrch": s = "d_wrch(D, %d, %s);%s" % (i['ch'], W0(rt), " if (D->fault) return 5;" if i['ch'] == 21 else "")
    elif op == "rdch": s = "%s = d_rdch(D, %d);" % (R(rt), i['ch'])
    elif op == "br":
        t = i['tgt']
        if lo <= t < hi: s = "goto %s;" % L(t); labels.add(t)
        else: tails.add(t); s = "return G_%04X(D, R[3], R[4], R[5], R[6], R[7], R[8], %s);" % (t, W0(1))
    elif op in ("brz", "brnz", "brhz", "brhnz"):
        t = i['tgt']; assert lo <= t < hi, hex(pc)
        labels.add(t)
        cond = {"brz": "%s == 0", "brnz": "%s != 0", "brhz": "(%s & 0xFFFF) == 0", "brhnz": "(%s & 0xFFFF) != 0"}[op] % W0(rt)
        s = "if (%s) goto %s;" % (cond, L(t))
    elif op == "brsl":
        assert rt == 0
        t = i['tgt']; calls.add(t); s = "call_%04X(D, R);%s" % (t, " if (D->fault) return 5;" if t == 0x6F20 else "")
    elif op == "bi":
        if ra == 0: s = "return 0;"
        else:
            pv = byp[pc - 4]
            assert pv['op'] == "ila" and pv['rt'] == ra, hex(pc)
            t = pv['imm'] & 0x3FFFF; assert lo <= t < hi, hex(pc)
            labels.add(t); s = "goto %s;" % L(t)
    elif op == "heqi": s = "if (%s == (uint32_t)%s) return 4;" % (W0(ra), imm(im))
    elif op in ("rotqmbii",): s = "%s = spu_rotqmbii(%s, %s);" % (R(rt), R(ra), imm(im))
    elif op in tab:
        d, h, args = tab[op]
        a = []
        for x in args:
            if x == "A": a.append(R(ra))
            elif x == "B": a.append(R(rb))
            elif x in ("T", "DST"): a.append(R(rt))
            elif x == "I": a.append(imm(im))
            else: raise SystemExit("arg? %s in %s" % (x, op))
        dest = R(rc) if d == "DSTC" else R(rt)
        s = "%s = %s(%s);" % (dest, h, ", ".join(a))
    else:
        raise SystemExit("unhandled op: %s @%05X" % (op, pc))
    emit(pc, s)

print("/* GENERATED by anim_gen.py from %s: SPU function 0x%04X..0x%04X, 1:1 mechanical translation. Do not edit, do not share (game-derived). */" % (name, lo, hi))
print("/* calls: %s ; tail calls: %s */" % (", ".join("%04X" % c for c in sorted(calls)), ", ".join("%04X" % c for c in sorted(tails))))
print("static int G_%s(dctx* D, u128 a3, u128 a4, u128 a5, u128 a6, u128 a7, u128 a8, uint32_t sp)" % name)
print("{")
print("    uint8_t* ls = D->ls; u128 R[128]; for (int _i = 0; _i < 128; _i++) R[_i] = spu_zero();")
print("    R[1] = spu_zero(); R[1]._u32[0] = sp; R[3] = a3; R[4] = a4; R[5] = a5; R[6] = a6; R[7] = a7; R[8] = a8;")
for pc, s in out:
    lab = (L(pc) + ": ") if pc in labels else ""
    if s == ";" and not lab: continue
    print("    %s%s" % (lab, s))
print("    return 0;")
print("}")
