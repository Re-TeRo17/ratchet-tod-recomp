#!/usr/bin/env python3
"""make_native.py -- builds the faster animation and collision code from YOUR copy of the game (optional step, see
docs/BUILDING.md). Needs the output of tools/lift_spu.ps1 and clang-cl (run it from a "x64 Native Tools" prompt).

    python -I tools/spu_native/make_native.py [--spu spu] [--ps3recomp ps3recomp] [--clang clang-cl]

It writes these files into <ps3recomp>/runtime/spu, where the build picks them up by itself (re-run CMake):
    anim_gen_5B78.inc  anim_gen_53B8.inc                          two functions of the animation job
    spu_coll_l2_gen_pro.inc  _all.inc  _111.inc                   the two collision programs
    spu_coll_l2_img.inc  spu_coll_sync_regs.inc                   their data and entry registers
and adds the animation hook to the lifted animation job in <spu> (the original is kept as spu_recomp.c.orig).
Everything it writes is derived from the game: it is git-ignored, never commit or share it."""
import argparse, glob, os, shutil, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('--spu', default=os.path.join(ROOT, 'spu'))
ap.add_argument('--ps3recomp', default=os.path.join(ROOT, 'ps3recomp'))
ap.add_argument('--clang', default='clang-cl')
ap.add_argument('--out', help='write the .inc files here and leave the lifted job alone (to compare or test)')
a = ap.parse_args()
RT = os.path.join(a.ps3recomp, 'runtime', 'spu')
INTERP = os.path.join(RT, 'spu_interp.c')
OUT = a.out or RT

# Where the functions are: addresses in the programs' local store, NAME:start:end
ANIM_JOB, ANIM_BASE = 'jobmod_00b730f78d78_*', 0x4000
ANIM = [('5B78', 0x5B78, 0x6248), ('53B8', 0x53B8, 0x57D8)]
COLL_BASE = 0x60
PRO = 'PRO:0x2640:0x28A8'
BROAD = '''
    H0:0x1A90:0x1B48 H2:0x20C0:0x2230 H1:0x2230:0x22FC C3310:0x3310:0x3360 W28A8:0x28A8:0x28E0
    Q28A8:0x28A8:0x2DC8 S198:0x198:0x3F8 B60:0xB60:0x1248 C1248:0x1248:0x1358 C1358:0x1358:0x1408
    S1408:0x1408:0x1438 S1438:0x1438:0x1468 S1468:0x1468:0x1498 FA:0x1498:0x15B0 FB:0x15B0:0x1720
    FC:0x1720:0x18A8 C18A8:0x18A8:0x19B0 C19B0:0x19B0:0x1A60 S1A60:0x1A60:0x1A90 C2FC0:0x2FC0:0x3088
    C3088:0x3088:0x3108 C3130:0x3130:0x32E8 D1B48:0x1B48:0x1F50 E4EF0:0x4EF0:0x4F40 E4F40:0x4F40:0x50BC
    E5300:0x5300:0x5458 E5618:0x5618:0x56D0 E56D0:0x56D0:0x5790 E5790:0x5790:0x5848 E5848:0x5848:0x58F8
    E58F8:0x58F8:0x59B4 E63D8:0x63D8:0x64F8 E64F8:0x64F8:0x662C E6468:0x6468:0x64F8 E6578:0x6578:0x662C
    P2:0x2D98:0x2DC8
'''.split()
BROAD_JUMPS = '0x1B88=0x1C80/0x1F30/0x1ECC/0x1EFC'
BROAD_CALLS = '0x28DC=H0/H1/H2;0x2DBC=S1438/S1468/S1A60;0x10FC=FA/FB/FC'
BROAD_HOOKS = '0x1004=COLL_HAND_B60_HOOK;0x1644=COLL_HAND_FB_HOOK'
NARROW = '''
    V00198:0x198:0x498 V00498:0x498:0x5B8 V005B8:0x5B8:0x7E0 V007E0:0x7E0:0xB70
    V00B70:0xB70:0x1188 V01188:0x1188:0x15C8 V015C8:0x15C8:0x1DD0 V01DD0:0x1DD0:0x22B8
    V022B8:0x22B8:0x2368 V02368:0x2368:0x2B40 V02B40:0x2B40:0x2BC8 V02BC8:0x2BC8:0x3428
    V03428:0x3428:0x3CA8 V03CA8:0x3CA8:0x4270 V04270:0x4270:0x47E0 V047E0:0x47E0:0x4E00
    V04E00:0x4E00:0x4F20 V04F20:0x4F20:0x57D0 V057D0:0x57D0:0x5880 V05880:0x5880:0x5F70
    V05F70:0x5F70:0x5FF8 V05FF8:0x5FF8:0x6460 V06460:0x6460:0x6598 V06598:0x6598:0x6848
    V06848:0x6848:0x6A08 V06A08:0x6A08:0x6B18 V06B18:0x6B18:0x6E48 V06E48:0x6E48:0x74B8
    V074B8:0x74B8:0x7D00 V07D00:0x7D00:0x8CF8 V08CF8:0x8CF8:0x8DE8 V08DE8:0x8DE8:0x8FA8
    V08FA8:0x8FA8:0x9630 V09630:0x9630:0x96C8 V096C8:0x96C8:0x9DC0 V09DC0:0x9DC0:0x9E30
    V09E30:0x9E30:0xA428 V0A428:0xA428:0xA580 V0A580:0xA580:0xA630 V0A630:0xA630:0xAE00
    V0AE00:0xAE00:0xB6E8 V0B6E8:0xB6E8:0xB768 V0B768:0xB768:0xBF18 V0BF18:0xBF18:0xC068
    V0C068:0xC068:0xC128 V0C128:0xC128:0xC680 V0C680:0xC680:0xCB58 V0CB58:0xCB58:0xCFE8
    V0CFE8:0xCFE8:0xD230 V0D230:0xD230:0xDBB0 V0DBB0:0xDBB0:0xDC58 V0DC58:0xDC58:0xEA50
    V0EA50:0xEA50:0xEB78 V0EB78:0xEB78:0xECD8 V0ECD8:0xECD8:0xF3E8 V0F3E8:0xF3E8:0xF588
    V0F588:0xF588:0xFE90 V0FE90:0xFE90:0xFF08 V0FF08:0xFF08:0xFF70 V0FF70:0xFF70:0x10068
    V10068:0x10068:0x10240 V10240:0x10240:0x10308 V10308:0x10308:0x10380 V10380:0x10380:0x104A0
    V104A0:0x104A0:0x10B98 V10B98:0x10B98:0x11278 V11278:0x11278:0x114F8 V114F8:0x114F8:0x11570
    V11570:0x11570:0x11800 V11800:0x11800:0x118D8 V118D8:0x118D8:0x11A88 V11A88:0x11A88:0x11CB0
    V11CB0:0x11CB0:0x11E28 V11E28:0x11E28:0x11E58 V11E58:0x11E58:0x11E70 V11F80:0x11F80:0x12080
    V12080:0x12080:0x120B8 V120B8:0x120B8:0x12240 V12240:0x12240:0x122A0 V122A0:0x122A0:0x129B0
    V129B0:0x129B0:0x129D8 V129D8:0x129D8:0x12A28 V12CC0:0x12CC0:0x12F20 V12F20:0x12F20:0x131E8
'''.split()
NARROW_JUMPS = '''
    0x17A8=0x1820/0x1918/0x1B20/0x16CC/0x1C88
    0x2558=0x25E0/0x2640/0x2718/0x2480/0x2790
    0x50B8=0x5118/0x5210/0x54A0/0x4FDC/0x5610
    0x5A48=0x5AC0/0x5B20/0x5B70/0x5970/0x5BC0
    0x7018=0x7088/0x7198/0x72C8/0x6F3C/0x73E8
    0x76C8=0x7750/0x77D0/0x7888/0x75E8/0x7910
    0x7FD0=0x7FE8/0x8308/0x85F8/0x7EA4/0x8988
    0xB068=0xB100/0xB180/0xB230/0xAF90/0xB340
    0xD420=0xD480/0xD698/0xD828/0xD338/0xDA10
    0xDEF0=0xDFC0/0xE018/0xE1F0/0xDE08/0xE3A8
    0xF750=0xF7D0/0xF900/0xF990/0xF678/0xFA98
    0x12418=0x128D0/0x1244C/0x12928/0x128FC/0x12890
'''.split()
# registers the collision entry point needs (r3, the ticket, is set at run time): return address, stack pointer + room, count
ENTRY_REGS = {0: (0x2F98, 0, 0, 0), 1: (0x3FFA0, 0xF7C0, 0x3FFA0, 0x3FFA0), 4: (1, 1, 1, 1)}

def run(cmd, **kw):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT if 'to' not in kw else None, text=True)
    if r.returncode: sys.exit('make_native: %s failed\n%s' % (os.path.basename(cmd[0]), r.stdout))
    if 'to' in kw: open(kw['to'], 'w', newline='\n').write(r.stdout)
    return r.stdout

def py(script, *args, **kw): return run([sys.executable, '-I', os.path.join(HERE, script), *args], **kw)
def ranges(spec): return [':'.join(x.split(':')[1:3]) for x in spec]
def need(path, hint):
    if not os.path.exists(path): sys.exit('make_native: %s not found: %s' % (path, hint))
    return path

need(INTERP, 'initialise the ps3recomp submodule')
broad = need(os.path.join(a.spu, 'images', 'igCollBroadSpu.bin'), 'run tools\\lift_spu.ps1 first')
narrow = need(os.path.join(a.spu, 'images', 'igcollspu.bin'), 'run tools\\lift_spu.ps1 first')
jobs = glob.glob(os.path.join(a.spu, 'jobmods', ANIM_JOB + '.bin'))
if len(jobs) != 1: sys.exit('make_native: animation job %s.bin not found in %s (other version of the game?)' % (ANIM_JOB, os.path.join(a.spu, 'jobmods')))
if not shutil.which(a.clang): sys.exit('make_native: %s not found: run this from a "x64 Native Tools" prompt with LLVM on the PATH, or pass --clang' % a.clang)
os.makedirs(OUT, exist_ok=True)

with tempfile.TemporaryDirectory() as tmp:
    T = lambda n: os.path.join(tmp, n)
    dec = T('spu_decode_dump.exe')
    run([a.clang, '/nologo', '/O1', '/W0', '-march=x86-64-v3', '-DSPU_RZ_FP_TLS', '-I' + RT, '-I' + os.path.join(a.ps3recomp, 'include'),
         os.path.join(HERE, 'spu_decode_dump.c'), '/Fo:' + T('dump.obj'), '/Fe:' + dec])
    for name, lo, hi in ANIM:
        run([dec, jobs[0], hex(ANIM_BASE), '0x%X:0x%X' % (lo, hi)], to=T('d.txt'))
        py('anim_gen.py', T('d.txt'), name, hex(lo), hex(hi), INTERP, to=T('anim_gen_%s.inc' % name))
    run([dec, broad, hex(COLL_BASE), *ranges([PRO])], to=T('pro.txt'))
    run([dec, broad, hex(COLL_BASE), *ranges(BROAD)], to=T('all.txt'))
    run([dec, narrow, hex(COLL_BASE), *ranges(NARROW)], to=T('111.txt'))
    G = [T('spu_coll_l2_gen_%s.inc' % n) for n in ('pro', 'all', '111')]
    py('coll_gen.py', T('pro.txt'), G[0], '--interp', INTERP, '--funcs', PRO, '--extern', ','.join(':'.join(x.split(':')[:2]) for x in BROAD))
    py('coll_gen.py', T('all.txt'), G[1], '--interp', INTERP, '--funcs', ','.join(BROAD), '--jumps', BROAD_JUMPS, '--calls', BROAD_CALLS, '--hooks', BROAD_HOOKS)
    py('coll_gen.py', T('111.txt'), G[2], '--interp', INTERP, '--funcs', ','.join(NARROW), '--jumps', ';'.join(NARROW_JUMPS))
    print(py('coll_leaf.py', *G).strip().replace(tmp + os.sep, ''))

    def table(f, decl, data):
        f.write('static const uint8_t %s[%d] = {\n' % (decl, len(data)))
        for i in range(0, len(data), 32): f.write(','.join(map(str, data[i:i + 32])) + ',\n')
        f.write('};\n')
    with open(T('spu_coll_l2_img.inc'), 'w', newline='\n') as f:
        f.write('/* GENERATED by make_native.py: the two collision programs (code and tables). Do not share (game data). */\n')
        for n, p in ((110, broad), (111, narrow)): table(f, 'k_l2_bin%d' % n, open(p, 'rb').read())
    regs = bytearray(2048)
    for r, v in ENTRY_REGS.items():
        for k in range(4): regs[r * 16 + k * 4:r * 16 + k * 4 + 4] = v[k].to_bytes(4, 'little')
    with open(T('spu_coll_sync_regs.inc'), 'w', newline='\n') as f:
        f.write('/* GENERATED by make_native.py: SPU registers at the collision entry point (r3 is set at run time). */\n')
        table(f, 'k_sync_regs', regs)
    for p in glob.glob(T('*.inc')): shutil.copyfile(p, os.path.join(OUT, os.path.basename(p))); print('wrote', os.path.join(OUT, os.path.basename(p)))

if not a.out:
    src = glob.glob(os.path.join(a.spu, ANIM_JOB, 'spu_recomp.c'))
    if len(src) != 1: sys.exit('make_native: the lifted animation job is missing from %s: run tools\\lift_spu.ps1' % a.spu)
    if 'SPU_ANIM_CAP_HOOK' in open(src[0], encoding='utf-8', errors='replace').read(): print('animation hook already there')
    else:
        shutil.copyfile(src[0], src[0] + '.orig')
        print(py('anim_cap_insert.py', src[0] + '.orig', src[0]).strip())
    # these include the new files only when they exist: an earlier build does not know it has to compile them again
    for n in ('anim_ref.c', 'spu_coll_sync.c'):
        if os.path.exists(os.path.join(RT, n)): os.utime(os.path.join(RT, n))
print('done: re-run CMake (tools\\build_win.bat)')
