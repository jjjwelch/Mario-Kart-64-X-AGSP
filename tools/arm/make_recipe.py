#!/usr/bin/env python3
"""make_recipe.py ROM OUT_DIR -- what the Game Tool needs to make the console's folder from a user's own ROM: mk64.template (build/arm/mk64.arm and dc_data/
without anything of the ROM's) and mk64.recipe (where each piece is in the ROM). mk64_conv.py puts them together again.

Checked here: the files made that way are the originals bit for bit, and nothing of the ROM longer than MINRUN bytes is left in the template."""
import base64, hashlib, json, os, re, struct, sys, zlib
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(os.path.dirname(HERE)); sys.path.insert(0, HERE)
import mk64_conv as C
MINRUN, W = 24, 16
K = np.uint64(0x100000001b3)


def hashes(a, step=1, w=W):
    idx = np.arange(0, max(0, len(a) - w + 1), step, dtype=np.int64); h = np.zeros(len(idx), np.uint64)
    for k in range(w): h = (h ^ a[idx + k]) * K
    return h, idx


def turned(a, x):
    n = len(a) & ~3; return a[:n].reshape(-1, 4)[:, C.ORDER[x]].reshape(-1)


def packed_end(d, o):
    n, cp, up = struct.unpack_from('>III', d, o + 4); cp += o; up += o; fp = o + 16; g = 0
    while g < n:
        fl = int.from_bytes(d[fp:fp + 4], 'big'); fp += 4; bit = 1 << 31
        while bit and g < n:
            if fl & bit: up += 1; g += 1
            else: g += (d[cp] >> 4) + 3; cp += 2
            bit >>= 1
    return max(up, cp)


def main():
    rom = C.load_rom(sys.argv[1]); out = sys.argv[2]; os.makedirs(out, exist_ok=True)
    assert hashlib.md5(rom).hexdigest() == C.MK64_US_MD5
    names = [('Mario Kart 64.arm', os.path.join(ROOT, 'build/arm/mk64.arm'))]
    names += [('dc_data/' + f, os.path.join(ROOT, 'dc_data', f)) for f in sorted(os.listdir(os.path.join(ROOT, 'dc_data'))) if f != 'adpcm_pool.bin']
    images = [('rom', 0)]; data = {0: rom}; o = 0; byvtx = {}
    while (o := rom.find(b'MIO0', o)) >= 0:
        n, cp, up = struct.unpack_from('>III', rom, o + 4)
        if 16 < cp < 1 << 20 and 16 < up < 1 << 20 and 0 < n < 1 << 20:
            try: d = C.mio0(rom, o)
            except IndexError: d = b''
            if len(d) == n: data[len(images)] = d; images.append(('mio0', o)); byvtx.setdefault(n, []).append(o)
        o += 4
    buf = bytearray(); files = []; refill = []; split = {}
    offs = dict((m[1], int(m[0], 16)) for m in re.findall(r'(0x[0-9a-f]{8}),// g +\.data\s+\w+ d_course_(\w+)_packed', open(os.path.join(ROOT, 'src/racing/memory.c')).read()))
    skeleton = []
    for name, path in names:
        b = open(path, 'rb').read(); at = len(buf); files.append((name, at, len(b), hashlib.sha1(b).hexdigest())); buf += b + bytes(-len(b) % 16)
        m = re.match(r'dc_data/(\w+)_geography\.bin', name)
        if m:                                                                       # the vertices, packed again by the port's own packer, and the drawing list
            v = C.mio0(b, 0); hit = [q for q in byvtx.get(len(v), []) if C.vertices(C.mio0(rom, q)) == v]
            assert hit, name
            refill.append((at, len(images))); data[len(images)] = b''; images.append(('vertices', hit[0]))
            up = struct.unpack_from('>I', b, 12)[0]; skeleton.append((at, at + offs[m[1]])); buf[at + up:at + offs[m[1]]] = bytes(offs[m[1]] - up)
            e = packed_end(rom, hit[0]); best = None
            for q in {(e + 3) & ~3, (e + 15) & ~15}:
                try: l = C.drawing_list(rom, q)
                except (IndexError, ValueError): continue
                if len(l) == len(b) - offs[m[1]]: best = (q, l)
            assert best, name
            data[len(images)] = best[1]; images.append(('list', best[0])); split[at + offs[m[1]]] = len(images) - 1
    a = np.frombuffer(bytes(buf), np.uint8); N = len(a)
    cov = np.zeros(N, bool); own = np.full(N // 4 + 1, -1, np.int64)
    for s, e in skeleton: cov[s:e] = True                                          # (its literals are out already; what is left is how it was packed)
    arr = {i: np.frombuffer(d, np.uint8) for i, d in data.items() if len(d)}
    start = {}; tot = 0
    for i, d in arr.items(): start[i] = tot; tot += len(d) + 64
    ids = np.array(list(start)); st = np.array([start[i] for i in ids])
    pool = np.zeros(tot + 64, np.uint8)
    for i, d in arr.items(): pool[start[i]:start[i] + len(d)] = d
    inside = np.zeros(tot + 64, bool)
    for i, d in arr.items(): inside[start[i]:start[i] + len(d)] = True
    runs = []                                                                      # (dst, pool position, bytes, order)
    eh, _ = hashes(a)
    print('%d images, %.1f MB; %.1f MB to cover' % (len(images), tot / 1e6, N / 1e6), flush=True)

    def seeds(x, phase, w=W, minrun=MINRUN, few=False):
        """copies of the pool (its words turned by x, counted from phase) in what is not covered yet"""
        t = pool[phase:]; t = turned(t, x) if x else t; ins = inside[phase:]
        h, idx = hashes(t, 1 if x == 0 else 4, w); o = np.argsort(h, kind='stable'); h = h[o]; idx = idx[o]
        e = eh if w == W else hashes(a, 1, w)[0]
        j = np.searchsorted(h, e); j[j >= len(h)] = len(h) - 1; hit = np.nonzero((h[j] == e) & ~cov[:len(e)])[0]; n = 0
        plain = np.zeros(len(e), np.int8)                                          # windows of few values are everywhere
        for k in range(1, w): plain += a[k:k + len(e)] != a[k - 1:k - 1 + len(e)]
        hit = hit[(plain[hit] > 0) & (plain[hit] <= 8) if few else plain[hit] > 2]; skip = 0
        for i in hit.tolist():
            if i < skip or cov[i:i + w].any(): continue
            p = int(idx[j[i]])
            if not ins[p:p + w].all() or not np.array_equal(a[i:i + w], t[p:p + w]): continue
            f = w; m = 64
            while True:
                q = min(m, N - i - f, len(t) - p - f); r = np.nonzero((a[i + f:i + f + q] != t[p + f:p + f + q]) | ~ins[p + f:p + f + q] | cov[i + f:i + f + q])[0]
                if len(r): f += int(r[0]); break
                f += q
                if q < m: break
                m = min(m * 2, 1 << 20)
            k = 0; m = 64
            while True:
                q = min(m, i - k, p - k); r = np.nonzero((a[i - k - q:i - k] != t[p - k - q:p - k]) | ~ins[p - k - q:p - k] | cov[i - k - q:i - k])[0]
                if len(r): k += q - 1 - int(r[-1]); break
                k += q
                if q < m: break
                m = min(m * 2, 1 << 20)
            s, e_, p0 = i - k, i + f, p - k; skip = i + 1
            if x:                                                                  # whole words of the pool
                c = -p0 % 4; s += c; p0 += c; e_ -= (e_ - s) % 4
            if e_ - s < minrun or not few and len(np.unique(a[s:e_])) <= 3: continue
            cov[s:e_] = True; runs.append((s, p0 + phase, e_ - s, x)); n += e_ - s
        print('  order %d from %d%s: %d bytes' % (x, phase, ', few colours' if few else '', n), flush=True)
    for at, im in split.items():                                                    # the drawing lists: known where they go
        d = arr[im]; t = turned(d, 1); same = (a[at:at + len(t)] == t).reshape(-1, 4).all(1); i = 0
        while i < len(same):
            if not same[i]: i += 1; continue
            j = i
            while j < len(same) and same[j]: j += 1
            runs.append((at + i * 4, start[im] + i * 4, (j - i) * 4, 1)); cov[at + i * 4:at + j * 4] = True; i = j
    seeds(0, 0); seeds(2, 0); seeds(1, 0); seeds(2, 2)
    seeds(0, 0, minrun=64, few=True); seeds(2, 0, minrun=64, few=True)              # chequered and two-coloured textures
    # In a table the numbers next to a copy come from next to it in the ROM, each word turned its own way (a vertex: three of 16 bits twice over, one of bytes)
    runs.sort(); mixed = []

    def words(s, e, shift):
        """the words of a[s:e] that the pool has at the same distance: runs of them"""
        s += -s % 4; n = (e - s) // 4
        if n <= 0: return
        p = s + shift
        if p < 0:
            c = (-p + 3) // 4; s += c * 4; p += c * 4; n -= c
        n = min(n, (len(pool) - p) // 4)
        if n <= 0: return
        A = a[s:s + n * 4].reshape(-1, 4); B = pool[p:p + n * 4].reshape(-1, 4); ok = inside[p:p + n * 4].reshape(-1, 4).all(1) & ~cov[s:s + n * 4].reshape(-1, 4).any(1)
        code = np.full(n, -1)
        for x in (3, 2, 1, 0): code[(A == B[:, C.ORDER[x]]).all(1)] = x
        code[~ok] = -1; nz = A.any(1); i = 0
        while i < n:
            if code[i] < 0 or not nz[i]: i += 1; continue
            j = i
            while j < n and code[j] >= 0: j += 1
            k = j
            while not nz[k - 1]: k -= 1
            mixed.append((s + i * 4, p + i * 4, k - i, code[i:k].astype(np.uint8).tobytes())); cov[s + i * 4:s + k * 4] = True; i = j
    FAR = 4096
    for r, nx in zip(runs, runs[1:] + [(N, 0, 0, 0)]):
        words(r[0] + r[2], min(nx[0], r[0] + r[2] + FAR), r[1] - r[0])
    prev = 0
    for r in runs:
        words(max(prev, r[0] - FAR), r[0], r[1] - r[0]); prev = r[0] + r[2]
    print('  next to those: %d bytes in %d' % (sum(m[2] * 4 for m in mixed), len(mixed)), flush=True)
    # ---- write
    pieces = [(d, p, n, x, None) for d, p, n, x in runs] + [(d, p, n * 4, 4, c) for d, p, n, c in mixed]
    rec = []
    for d, p, n, x, c in pieces:
        im = int(ids[np.searchsorted(st, p, 'right') - 1]); rec.append([im, d, p - start[im], n if c is None else n // 4, x if c is None or len(set(c)) > 1 else c[0], c])
    for r in rec:
        if r[5] is not None and r[4] < 4: r[3] *= 4
    rec.sort(key=lambda r: (images[r[0]][1], r[0], r[1])); used = sorted({r[0] for r in rec} | {i for _, i in refill}); new = {i: k for k, i in enumerate(used)}
    codes = b''.join(r[5] for r in rec if r[4] == 4)
    t = bytearray(buf)
    for im, d, s, n, x, c in rec: k = n * 4 if x == 4 else n; t[d:d + k] = bytes(k)
    template = zlib.compress(bytes(t), 9)
    J = {'rom_md5': C.MK64_US_MD5, 'files': files, 'images': [images[i] for i in used], 'refill': [(d, new[i]) for d, i in refill],
         'pieces': [(d, new[im], s, n, x) for im, d, s, n, x, c in rec], 'codes': base64.b64encode(zlib.compress(codes, 9)).decode()}
    recipe = zlib.compress(json.dumps(J, separators=(',', ':')).encode(), 9)
    open(os.path.join(out, 'mk64.template'), 'wb').write(template); open(os.path.join(out, 'mk64.recipe'), 'wb').write(recipe)
    print('%d pieces from %d images; template %d bytes, recipe %d' % (len(rec), len(used), len(template), len(recipe)), flush=True)
    made = C.assemble(rom, json.loads(zlib.decompress(recipe)), template)
    for name, path in names: assert made[name] == open(path, 'rb').read(), name
    print('put together again: all %d files are the originals bit for bit' % len(made))
    # ---- what is left of the ROM's
    T = np.frombuffer(bytes(t), np.uint8); th, _ = hashes(T, 1, MINRUN); bad = np.zeros(N + MINRUN, bool)
    for x, ph in ((0, 0), (1, 0), (2, 0), (2, 2)):
        v = pool[ph:]; v = turned(v, x) if x else v; h = np.sort(hashes(v, 1 if x == 0 else 4, MINRUN)[0])
        j = np.searchsorted(h, th); j[j >= len(h)] = len(h) - 1
        for i in np.nonzero(h[j] == th)[0].tolist():
            if len(np.unique(T[i:i + MINRUN])) > 3: bad[i:i + MINRUN] = True
    if os.environ.get('RECIPE_DEBUG'): np.save(os.path.join(os.environ['RECIPE_DEBUG'], 'left.npy'), T); np.save(os.path.join(os.environ['RECIPE_DEBUG'], 'bad.npy'), bad)
    left = int(bad.sum()); print('left in the template of the ROM, in runs of %d bytes and more: %d bytes' % (MINRUN, left))
    for name, at, n, _ in files:
        z = T[at:at + n]; b = int(bad[at:at + n].sum())
        if b or '-v' in sys.argv: print('  %-40s %8d bytes, %7d not 0, %d of the ROM' % (name, n, int((z != 0).sum()), b))


if __name__ == '__main__': main()
