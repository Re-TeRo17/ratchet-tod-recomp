#!/usr/bin/env python3
"""anim_cap_insert.py -- adds the native animation hook, SPU_ANIM_CAP_HOOK(ctx, self), to the prologue of func_00006248
(and its _p / _pn variants) in the lifted animation job.

    anim_cap_insert.py <in spu_recomp.c> <out spu_recomp.c>

The hook goes after the spu_pcheck_enter line when there is one, otherwise right after the opening brace. The macro lives in
ps3recomp/runtime/spu/capture_patch.h. Exit code 1 = already patched, 3 = function not found."""
import re, sys
def main():
    if len(sys.argv) != 3: print(__doc__); return 2
    src = open(sys.argv[1], encoding='utf-8', errors='replace').read()
    if 'SPU_ANIM_CAP_HOOK' in src: print('already patched'); return 1
    lines = src.split('\n'); out = []; i = 0; n = 0
    pat = re.compile(r'^(?:SPU_PN )?void (\w+_spu_func_00006248(?:_pn|_p)?)\(spu_context\* ctx\) \{\s*$')
    while i < len(lines):
        out.append(lines[i]); m = pat.match(lines[i])
        if m:
            name = m.group(1)
            if i + 1 < len(lines) and 'spu_pcheck_enter' in lines[i + 1]:
                i += 1; out.append(lines[i])
            out.append('    SPU_ANIM_CAP_HOOK(ctx, %s);' % name); n += 1
        i += 1
    if n == 0: print('func_00006248 not found'); return 3
    res = '\n'.join(out)
    if '#include "capture_patch.h"' not in res:
        res = '#include "capture_patch.h"\n' + res
    open(sys.argv[2], 'w', encoding='utf-8', newline='\n').write(res)
    print('hook added to %d functions' % n)
    return 0
sys.exit(main())
