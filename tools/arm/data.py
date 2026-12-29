#!/usr/bin/env python3
"""data.py -- the game's data folder (dc_data/) and the generated sources of the console build, from the ROM.

    python3 tools/arm/data.py

setup.py does the extraction; it wants the Xbox compiler for one thing, compiled objects of the data tables, whose bytes gen_segblobs.py and gen_dcdata.py
take. Zig's clang makes the same kind of object (i386 COFF), so this runs setup.py's extraction, compiles the tables with zig and runs setup.py again for the
rest. baserom.us.z64 (US 1.0) must be in the repository's folder; nothing made here is ever committed (see .gitignore)."""
import json, os, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SEG = ('ceremony_data', 'common_data', 'data_segment2', 'startup_logo')
PRE = ('Platform/xbox/gen', 'assets/code', 'courses/', 'src/data')


def setup():
    subprocess.run([sys.executable, 'setup.py', '--skip-build'], cwd=ROOT, check=True)


def tables():
    p = json.load(open(os.path.join(ROOT, 'rxdk.project.json')))['configurations']['Release']
    out = os.path.join(ROOT, p['outputDir']); os.makedirs(out, exist_ok=True)
    srcs = [s for s in p['sources'] if s.startswith(PRE) and s.endswith('.c') and 'gen_asm/' not in s and not s.endswith('_blob.c')]

    def one(s):
        o = os.path.join(out, s.replace('/', '_').rsplit('.c', 1)[0] + '.obj')
        r = subprocess.run([sys.executable, '-m', 'ziglang', 'cc', '-target', 'x86-windows-gnu', '-O0', '-w', '-fno-sanitize=all', '-c', '-Itools/arm/data_inc']
                           + ['-I' + i for i in p['includePaths']] + ['-D' + d for d in p['defines']] + p['compileFlags'] + [s, '-o', o],
                           cwd=ROOT, capture_output=True, text=True)
        return s, r.returncode, r.stderr
    with ThreadPoolExecutor(os.cpu_count() or 2) as ex: res = list(ex.map(one, srcs))
    bad = [(s, e) for s, rc, e in res if rc]
    for s, e in bad: print('! %s\n%s' % (s, e[:1500]))
    print('data tables: %d compiled, %d failed' % (len(res) - len(bad), len(bad)))
    return not bad


def main():
    gs = os.path.join(ROOT, 'Platform/xbox/gen_seg'); os.makedirs(gs, exist_ok=True)
    for n in SEG:               # setup.py would run the Xbox build for these; it writes the real ones once the objects are there
        f = os.path.join(gs, n + '_blob.c')
        if not os.path.exists(f): open(f, 'w').write('/* placeholder; gen_segblobs.py writes it */\n')
    if '--tables' not in sys.argv: setup()
    if not tables(): sys.exit(1)
    setup()


if __name__ == '__main__': main()
