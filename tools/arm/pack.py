#!/usr/bin/env python3
"""pack.py OUT.zip -- the folder to copy to the console: the program, its data, mk64.ini and README.txt.
Everything in it but the last two holds the ROM's data: for the owner of that ROM only, never to be shared or committed."""
import os, sys, time, zipfile
here = os.path.dirname(os.path.abspath(__file__)); root = os.path.join(here, '..', '..')
name = 'Mario Kart 64'
files = [(os.path.join(root, 'build/arm/mk64.arm'), name + '.arm'), (os.path.join(here, 'package/README.txt'), 'README.txt'), (os.path.join(here, 'package/mk64.ini'), 'mk64.ini')]
files += [(os.path.join(root, 'dc_data', f), 'dc_data/' + f) for f in sorted(os.listdir(os.path.join(root, 'dc_data'))) if f != 'adpcm_pool.bin']  # (that one is for the Dreamcast's sound chip)
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for src, dst in files:
        i = zipfile.ZipInfo(name + '/' + dst, time.localtime(os.path.getmtime(src))[:6]); i.compress_type = zipfile.ZIP_DEFLATED
        i.external_attr = (0o755 if dst.endswith('.arm') else 0o644) << 16
        z.writestr(i, open(src, 'rb').read())
print(sys.argv[1], os.path.getsize(sys.argv[1]), 'bytes,', len(files), 'files')
