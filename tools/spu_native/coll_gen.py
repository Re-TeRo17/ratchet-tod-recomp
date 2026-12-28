#!/usr/bin/env python3
"""coll_gen.py -- 1:1 mechanical translation of SPU functions of the game's collision programs into C.

    coll_gen.py <dump.txt> <out.inc> --interp <spu_interp.c> --funcs NAME:lo:hi[,...]
                [--jumps "pc=target/target;..."] [--calls "pc=NAME/NAME;..."] [--extern NAME:lo[,...]]
                [--hooks "pc=MACRO;..."]

  dump.txt   output of spu_decode_dump covering every range in --funcs
  --jumps    targets of computed jumps (bi, not a return)
  --calls    functions a computed call (bisl) may reach; any other target returns 9 (not covered)
  --extern   functions generated in another file, reachable by branches and calls
  --hooks    macro to run every time execution reaches the loop head at pc (spu_coll_hand.inc)

Differences from anim_gen.py: the registers (N->R[128]) are shared by all functions with the real SPU ABI, local store is the
real one and nothing of the prologue/epilogue is left out, so local store ends up identical to the interpreter's. Channels go
through the N->wrch/rdch/rchcnt callbacks. Return codes: 0 ok, 8/9/10 not covered, 11 stop, 12 unknown instruction.
The output is derived from the game: never commit or share it. make_native.py runs this for you."""
import argparse, re
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('dump'); ap.add_argument('out')
for o in ('--interp', '--funcs'): ap.add_argument(o, required=True)
for o in ('--jumps', '--calls', '--extern', '--hooks'): ap.add_argument(o, default='')
a = ap.parse_args()
dump, outp, INTERP = a.dump, a.out, a.interp

def pairs(s): return [it.split('=') for it in s.split(';') if it]
funcs = [(n, int(lo, 0), int(hi, 0)) for n, lo, hi in (it.split(':') for it in a.funcs.split(','))]
BI = {int(k, 0): [int(x, 0) for x in v.split('/')] for k, v in pairs(a.jumps)}
BISL = {int(k, 0): set(v.split('/')) for k, v in pairs(a.calls)}
HOOKS = {int(k, 0): v for k, v in pairs(a.hooks)}
RETREGS = {0, 78}   # bi $r0 / bi $r78 = return (r78 is the link register of some computed calls)
entries = {lo: n for n, lo, hi in funcs}
for it in a.extern.split(','):
    if it: n, lo = it.split(':'); entries[int(lo, 0)] = n

# op -> (destination, helper, arguments), read from the interpreter
tab = {}
src = open(INTERP).read()
def split_args(s):
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch == '(': depth += 1
        if ch == ')': depth -= 1
        if ch == ',' and depth == 0: out.append(cur.strip()); cur = ''
        else: cur += ch
    out.append(cur.strip()); return out
for m in re.finditer(r"case SPU_(\w+):\s*(DSTC|DST)\s*=\s*(spu_\w+)\((.*?)\)\s*;\s*break;", src):
    tab[m.group(1)] = (m.group(2), m.group(3), split_args(m.group(4)))

ins = {}
for ln in open(dump):
    p = ln.split()
    pc, op = int(p[0], 16), p[1]
    rt, ra, rb, rc, im = map(int, p[2:7]); tgt = int(p[7], 16); ch = int(p[8]); w = int(p[9], 16)
    ins[pc] = dict(pc=pc, op=op, rt=rt, ra=ra, rb=rb, rc=rc, imm=im, tgt=tgt, ch=ch, w=w)

def R(n): return "R[%d]" % n
def W0(n): return "R[%d]._u32[0]" % n
def subst(expr, i):
    def rep(m):
        t = m.group(0)
        if t == 'A': return R(i['ra'])
        if t == 'B': return R(i['rb'])
        if t in ('T', 'DST'): return R(i['rt'])
        if t == 'I': return "(%d)" % i['imm']
        return t
    expr = re.sub(r"\bd\.rb\b", str(i['rb']), expr)
    return re.sub(r"\b(A|B|T|DST|I)\b", rep, expr)

SIMPLE_NOPS = ("nop", "lnop", "sync", "dsync", "hbr", "hbra", "hbrr", "mtspr", "fscrwr")
body = []
for name, lo, hi in funcs:
    labels = set(); out = []
    for pc in range(lo, hi, 4):
        i = ins[pc]; op = i['op']; rt, ra, rb, rc, im = i['rt'], i['ra'], i['rb'], i['rc'], i['imm']; t = i['tgt']
        s = None
        if op in SIMPLE_NOPS: s = ";"
        elif op == "il": s = "%s = spu_il(%d);" % (R(rt), im)
        elif op == "ilh": s = "%s = spu_ilh((uint16_t)%d);" % (R(rt), im)
        elif op == "ilhu": s = "%s = spu_splat_u32((uint32_t)%d << 16);" % (R(rt), im)
        elif op == "ila": s = "%s = spu_splat_u32((uint32_t)%d & 0x3FFFF);" % (R(rt), im)
        elif op == "iohl": s = "%s = spu_ori(%s, (int32_t)((uint32_t)%d & 0xFFFF));" % (R(rt), R(rt), im)
        elif op == "fsmbi": s = "%s = spu_fsmbi(%d);" % (R(rt), im)
        elif op in ("lqd", "lqx", "lqa", "lqr"):
            a = {"lqd": "%s + (uint32_t)%d" % (W0(ra), im), "lqx": "%s + %s" % (W0(ra), W0(rb))}.get(op, "0x%05X" % t)
            s = "%s = spu_ls_rd(ls, %s);" % (R(rt), a)
        elif op in ("stqd", "stqx", "stqa", "stqr"):
            a = {"stqd": "%s + (uint32_t)%d" % (W0(ra), im), "stqx": "%s + %s" % (W0(ra), W0(rb))}.get(op, "0x%05X" % t)
            s = "spu_ls_wr(ls, %s, %s);" % (a, R(rt))
        elif op == "wrch": s = "N->wrch(N, %d, %s);" % (i['ch'], R(rt))
        elif op == "rdch": s = "%s = N->rdch(N, %d);" % (R(rt), i['ch'])
        elif op == "rchcnt": s = "%s = spu_pref_u32(N->rchcnt(N, %d));" % (R(rt), i['ch'])
        elif op == "br":
            if lo <= t < hi: s = "goto L_%05X;" % t; labels.add(t)
            elif t in entries: s = "return F_%s(N);" % entries[t]
            else: s = "return 8; /* tail call to %05X, not generated */" % t
        elif op in ("brz", "brnz", "brhz", "brhnz"):
            cond = {"brz": "%s == 0", "brnz": "%s != 0", "brhz": "(%s & 0xFFFF) == 0", "brhnz": "(%s & 0xFFFF) != 0"}[op] % W0(rt)
            if lo <= t < hi:
                labels.add(t)
                s = "if (%s) goto L_%05X;" % (cond, t)
            elif t in entries:   # conditional branch to another generated function = tail call
                s = "if (%s) return F_%s(N);" % (cond, entries[t])
            else:                # to code that is not generated = not covered
                s = "if (%s) return 8; /* branch to %05X, not generated */" % (cond, t)
        elif op == "brsl":
            s = "R[%d] = spu_link(0x%05X); " % (rt, pc + 4)
            if t in entries and rt == 77: s += "return F_%s(N);   /* brsl r77: the return is the caller's */" % entries[t]
            elif t in entries: s += "if ((rc = F_%s(N)) != 0) return rc;" % entries[t]
            else: s += "return 8; /* call to %05X, not generated */" % t
        elif op == "bisl":
            cases = " ".join("case 0x%05X: rc = F_%s(N); break;" % (e, n) for e, n in sorted(entries.items()) if pc not in BISL or n in BISL[pc])
            s = "{ uint32_t tg = %s & 0x3FFFC; R[%d] = spu_link(0x%05X); switch (tg) { %s default: N->unc = tg; N->uncpc = 0x%05X; return 9; } if (rc) return rc; }" % (W0(ra), rt, pc + 4, cases, pc)
        elif op == "bi":
            if ra in RETREGS and pc not in BI: s = "return 0;"
            elif pc in BI:
                cs = []
                for tt in sorted(set(BI[pc])):
                    if lo <= tt < hi: cs.append("case 0x%05X: goto L_%05X;" % (tt, tt)); labels.add(tt)
                    elif tt in entries: cs.append("case 0x%05X: return F_%s(N);" % (tt, entries[tt]))
                    else: cs.append("case 0x%05X: return 8;" % tt)
                s = "switch (%s & 0x3FFFC) { %s default: return 10; }" % (W0(ra), " ".join(cs))
            else: s = "return 10; /* bi $r%d unresolved @%05X */" % (ra, pc)
        elif op in ("biz", "binz", "bihz", "bihnz"):
            cond = {"biz": "%s == 0", "binz": "%s != 0", "bihz": "(%s & 0xFFFF) == 0", "bihnz": "(%s & 0xFFFF) != 0"}[op] % W0(rt)
            if ra in RETREGS: s = "if (%s) return 0;" % cond
            else: s = "if (%s) return 10; /* %s $r%d unresolved */" % (cond, op, ra)
        elif op in ("stop", "stopd"): s = "return 11;"
        elif op == "heqi": s = "return 12; /* unhandled op: heqi */"   # halt if equal: leave this ticket to the lifted program
        elif op in tab:
            d, h, args = tab[op]
            a = ", ".join(subst(x, i) for x in args)
            dest = R(rc) if d == "DSTC" else R(rt)
            s = "%s = %s(%s);" % (dest, h, a)
        else:
            raise SystemExit("unhandled op: %s @%05X" % (op, pc))
        for h in HOOKS: s = s.replace("goto L_%05X;" % h, "goto L_HK%04X;" % h)   # branches to a hooked loop head go through the hook
        out.append((pc, s))
    body.append((name, lo, hi, labels, out))

with open(outp, "w") as f:
    f.write("/* GENERATED by coll_gen.py: 1:1 mechanical translation. Do not edit, do not share (game-derived).\n * Functions: %s */\n" % ", ".join("%s=%05X..%05X" % x for x in funcs))
    f.write("/* needs: NC {u128 R[128]; uint8_t* ls; wrch/rdch/rchcnt}, spu_helpers.h */\n")
    for n, lo, hi in funcs: f.write("static int F_%s(NC* COLL_NR N);\n" % n)
    for name, lo, hi, labels, out in body:
        f.write("static int F_%s(NC* COLL_NR N)   /* %05X..%05X */\n{\n    u128* R = N->R; uint8_t* ls = N->ls; int rc = 0; (void)rc; (void)ls;\n" % (name, lo, hi))
        for pc, s in out:
            lab = ("L_%05X: " % pc) if pc in labels else ""
            if pc in HOOKS: f.write("    L_HK%04X: %s();\n" % (pc, HOOKS[pc]))
            if s == ";" and not lab: continue
            f.write("    %s%s /* %05X */\n" % (lab, s, pc))
        f.write("    return 0;\n}\n")
print("ok", len(funcs), "functions")
