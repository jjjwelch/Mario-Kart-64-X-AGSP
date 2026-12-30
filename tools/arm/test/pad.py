# pad.py OUT.pad STEP...  -- made-up pads for SB_PAD: each step is WAIT:KEYS[@PAD]; KEYS: a b x y start sel l r (shoulders) up down left right, + between them
# (wait that many pictures, then press for 8)
import sys
K = dict(a=1, b=2, x=4, y=8, sel=0x10, start=0x40, l=0x200, r=0x400, up=0x800, down=0x1000, left=0x2000, right=0x4000)
t, out = 0, []
for s in sys.argv[2:]:
    w, k = s.split(':'); k, _, p = k.partition('@'); t += int(w)
    out.append('%d %d %s %x 0 0 0 0' % (t, t + 8, p or 0, sum(K[x] for x in k.split('+'))))
open(sys.argv[1], 'w').write('\n'.join(out) + '\n'); print(t)
