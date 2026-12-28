#!/usr/bin/env python3
"""coll_leaf.py -- speeds up the output of coll_gen.py, in place.

    coll_leaf.py <pro.inc> <all.inc> <111.inc>

Leaf functions (no calls, no channels) get a local register file, so the compiler can keep SPU registers in host registers.
An interprocedural liveness analysis over the three files then picks the registers that really have to be copied in and out.
Two facts it relies on: the caller of a ticket never reads the registers after it, and a call is only a possible write (it
never ends a register's life), so the result can only copy too much, never too little. Building with -DCOLL_LV_POISON=1 fills
the registers left out with 0xDEADBEEF: a wrong analysis then shows up in the compare mode (SPU_COLL_SYNC=2)."""
import re, sys
if len(sys.argv) != 4: sys.exit(__doc__)
FILES = sys.argv[1:4]
# registers (read, written) by the hand-written loops of spu_coll_hand.inc
HOOKS = {'COLL_HAND_FB_HOOK': (set(range(9, 25)), {9, 10, 11}), 'COLL_HAND_B60_HOOK': ({9, 10, 11, 12, 13, 14, 15, 16, 85, 90, 91, 92}, {9, 10})}
PRO = '    u128* R = N->R; uint8_t* ls = N->ls; int rc = 0; (void)rc; (void)ls;'
FN = re.compile(r'^static int (F_\w+)\(NC\* COLL_NR N\)([^\n]*)\n\{\n(.*?)\n\}\n', re.S | re.M)
RRE = re.compile(r'\bR\[(\d+)\]')
def regs(s): return set(int(x) for x in RRE.findall(s))

class Stmt:
    def __init__(s):
        s.use = set(); s.defs = set(); s.calls = []; s.succ = []; s.kind = 'seq'; s.label = None; s.idx = 0; s.text = ''

FUNCS = {}

def parse_body(body):
    stmts = []
    for raw in body.split('\n'):
        line = re.sub(r'/\*.*?\*/', '', raw).strip()
        if not line: continue
        if line.startswith('int rc = 0;') or line.startswith('u128* R = N->R;') or line.startswith('u128 R[128]'): continue
        if line.startswith('const int r_ =') or 'N->R[' in line and 'N->wrch' not in line and 'N->rdch' not in line: continue
        m = re.match(r'(L_\w+):\s*(.*)$', line)
        label = None
        if m: label, line = m.group(1), m.group(2).strip()
        st = Stmt(); st.label = label; st.text = line
        if line == '' or line == ';':
            st.kind = 'seq'
        elif line.startswith('{ uint32_t tg ='):
            m = re.match(r'\{ uint32_t tg = (.*?); R\[(\d+)\] = spu_link\(.*?\); switch \(tg\) \{(.*)\} if \(rc\) return rc; \}', line)
            st.use = regs(m.group(1)); st.defs = {int(m.group(2))}
            st.calls = re.findall(r'rc = (F_\w+)\(N\)', m.group(3)); st.kind = 'call'
        elif line.startswith('switch ('):
            m = re.match(r'switch \((.*?)\) \{(.*)\}', line)
            st.use = regs(m.group(1)); st.kind = 'switch'; st.succ = re.findall(r'goto (L_\w+)', m.group(2))
        elif line.startswith('goto '):
            st.kind = 'goto'; st.succ = [line[5:].rstrip(';')]
        elif line.startswith('if (') and 'goto' in line and 'rc = F_' not in line:
            m = re.match(r'if \((.*)\) goto (L_\w+);', line); st.use = regs(m.group(1)); st.kind = 'cgoto'; st.succ = [m.group(2)]
        elif line.startswith('if (') and 'return' in line and 'rc = F_' not in line:
            m = re.match(r'if \((.*)\) return (.*);', line); st.use = regs(m.group(1))
            if m.group(2).startswith('F_'): st.kind = 'ctail'; st.calls = [m.group(2)[:-3]]
            else: st.kind = 'cexit'
        elif line.startswith('return '):
            r = line[7:].rstrip(';')
            if r.startswith('F_'): st.kind = 'tail'; st.calls = [r[:-3]]
            elif r == '0': st.kind = 'ret0'
            else: st.kind = 'exit'
        else:
            mc = re.search(r'if \(\(rc = (F_\w+)\(N\)\) != 0\) return rc;\s*$', line)
            mt = re.search(r'\breturn (F_\w+)\(N\);\s*$', line)
            core = line
            if mc: core = line[:mc.start()]
            elif mt: core = line[:mt.start()]
            h = re.match(r'(COLL_HAND_\w+_HOOK)\(\);', core)
            if h:
                st.use, st.defs = set(HOOKS[h.group(1)][0]), set(HOOKS[h.group(1)][1])
            else:
                m = re.match(r'R\[(\d+)\]\s*=(?!=)\s*(.*)$', core)
                if m: st.defs = {int(m.group(1))}; st.use = regs(m.group(2))
                else: st.use = regs(core)
            if mc: st.calls = [mc.group(1)]; st.kind = 'call'
            elif mt: st.calls = [mt.group(1)]; st.kind = 'tail'
        st.idx = len(stmts); stmts.append(st)
    lab = {s.label: s.idx for s in stmts if s.label}
    for s in stmts:
        if s.kind in ('goto', 'cgoto', 'switch'): s.succ = [lab[x] for x in s.succ]
    return stmts


def is_leaf(rest): return not re.search(r'\bF_\w+\(', rest) and not re.search(r'\bN\b', rest)

TEXT = {f: open(f, encoding='utf-8').read() for f in FILES}
for f, t in TEXT.items():
    if '__b(u128* R' in t: sys.exit('coll_leaf: %s is already transformed' % f)
    for m in FN.finditer(t):
        lines = m.group(3).split('\n')
        assert lines[0] == PRO, m.group(1)
        st = parse_body(m.group(3))
        FUNCS[m.group(1)] = dict(leaf=f != FILES[0] and is_leaf('\n'.join(lines[1:])), stmts=st,
                                 wr=set().union(*[s.defs for s in st]), rd=set().union(*[s.use for s in st]))

def trans(key):
    memo = {}
    def go(n, stk=()):
        if n in memo: return memo[n]
        if n in stk or n not in FUNCS: return set()
        s = set(FUNCS[n][key])
        for x in FUNCS[n]['stmts']:
            for c in x.calls: s |= go(c, stk + (n,))
        memo[n] = s; return s
    return go
TW = trans('wr')
TR = trans('rd')

liveIn = {n: set() for n in FUNCS}
liveOut = {n: set() for n in FUNCS}
ALL = set(range(128))

def analyze(n):
    st = FUNCS[n]['stmts']; N_ = len(st)
    L_in = [set() for _ in range(N_ + 1)]
    calls_after = {}
    changed = True
    while changed:
        changed = False
        for i in range(N_ - 1, -1, -1):
            s = st[i]; nxt = L_in[i + 1]
            k = s.kind
            if k == 'ret0':
                lin = set(liveOut[n]) | s.use
            elif k == 'exit':
                lin = set(s.use)
            elif k == 'cexit':
                lin = nxt | s.use
            elif k == 'goto':
                lin = set(L_in[s.succ[0]])
            elif k == 'cgoto':
                lin = nxt | L_in[s.succ[0]] | s.use
            elif k == 'switch':
                lin = set(s.use)
                for t in s.succ: lin |= L_in[t]
            elif k == 'call':
                after = nxt
                lin = (after - s.defs) | s.use
                for c in s.calls: lin |= liveIn.get(c, ALL)
                calls_after[i] = after
            elif k == 'tail':
                after = set(liveOut[n])
                lin = (after - s.defs) | s.use
                for c in s.calls: lin |= liveIn.get(c, ALL)
                calls_after[i] = after
            elif k == 'ctail':
                after = set(liveOut[n])
                lin = nxt | s.use
                for c in s.calls: lin |= liveIn.get(c, ALL)
                calls_after[i] = after
            else:
                lin = (nxt - s.defs) | s.use
            if lin != L_in[i]:
                L_in[i] = lin; changed = True
    return L_in, calls_after

for it in range(80):
    ch = False
    for n in FUNCS:
        L_in, ca = analyze(n)
        li = L_in[0] if len(L_in) > 1 else set()
        if li != liveIn[n]: liveIn[n] = li; ch = True
        for i, after in ca.items():
            for c in FUNCS[n]['stmts'][i].calls:
                if c in liveOut and not after <= liveOut[c]: liveOut[c] |= after; ch = True
    if not ch: break
else: sys.exit('coll_leaf: the liveness analysis did not settle')


for f in FILES[1:]:
    leaves = []
    def rep(m):
        name, cmt, body = m.group(1), m.group(2), m.group(3)
        F = FUNCS[name]
        if not F['leaf']: return m.group(0)
        leaves.append(name)
        rd, wr, li, lo = F['rd'], F['wr'], liveIn[name], liveOut[name]
        cin = ' '.join('R[%d] = N->R[%d];' % (k, k) for k in sorted((li & rd) | (lo & wr)))
        cout = ' '.join('N->R[%d] = R[%d];' % (k, k) for k in sorted(lo & wr))
        dead = ' '.join('N->R[%d] = pz;' % k for k in sorted(wr - lo))
        poison = '#if COLL_LV_POISON\n    { const u128 pz = spu_splat_u32(0xDEADBEEFu); %s }\n#endif\n' % dead if dead else ''
        return ('static inline __attribute__((always_inline)) int %s__b(u128* R, uint8_t* COLL_NR ls)%s\n{\n    int rc = 0; (void)rc; (void)ls;\n%s\n}\n'
                'static int %s(NC* COLL_NR N)\n{\n    u128 R[128];\n    %s\n    const int r_ = %s__b(R, N->ls);\n    %s\n%s    return r_;\n}\n'
                % (name, cmt, body.split('\n', 1)[1], name, cin, name, cout, poison))
    out = FN.sub(rep, TEXT[f])
    open(f, 'w', encoding='utf-8', newline='\n').write('#ifndef COLL_LV_POISON\n#define COLL_LV_POISON 0\n#endif\n' + out)
    print('%s: %d leaf functions' % (f, len(leaves)))
