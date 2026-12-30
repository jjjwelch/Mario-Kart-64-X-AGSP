#!/usr/bin/env python3
# programs.py LOG... -- adds the shaders that these runs built during play to Platform/arm/gpu_programs.inc (they are built at the start then)
import os, re, sys
inc = os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../../Platform/arm/gpu_programs.inc')
have = {int(x) for x in re.findall(r'\b\d+\b', open(inc).read().replace('0xFFFF', ''))}
new = {int(x) for f in sys.argv[1:] for x in re.findall(r'shader (\d+) built during play', open(f, errors='replace').read())} - have
have = sorted(have | new)
open(inc, 'w').write('\n'.join(','.join(map(str, have[i:i + 32])) + ',' for i in range(0, len(have), 32)) + ('\n' if have else '') + '0xFFFF\n')
print(len(have), 'shaders, new:', sorted(new))
