#!/usr/bin/env python3
"""Build the console port (ARM Linux: glibc 2.29, hard-float, Cortex-A7) with zig cc.

    python3 setup.py --skip-build           once: the assets, from your own baserom.us.z64
    python3 tools/arm/data.py               once: the data folder (build/arm/dc_data)
    python3 tools/arm/build.py [--jobs N] [--check] [--sdl DIR] [--file REGEX]

Output: build/arm/mk64.arm. It holds data from the ROM, as every build of this port does: never commit or share it (build/ is ignored).
Needs `pip install ziglang` and a static SDL2 for ARM (tools/arm/build_sdl.sh)."""
import argparse, json, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, "build", "arm")
ZIG = [sys.executable, "-m", "ziglang", "cc", "-target", "arm-linux-gnueabihf.2.29", "-mcpu=cortex_a7"]
PROJECT = json.load(open(os.path.join(ROOT, "rxdk.project.json")))["configurations"]["Release"]

# what the console's own files take the place of
GONE = re.compile(r"^(Platform/xbox/(gfx_nv2a\.cpp|gfx_xbox\.c|kos_xbox\.c|stubs_xbox\.c|xbox_savegame\.c|gen/aica_sample_table\.c|gen_asm/data_karts_.*)"
                  r"|src/gfx/gfx_(cc|retro_dc)\.c|src/audio/aica_synth\.c)$")
PLATFORM = ["Platform/arm/" + f for f in ("gpu_draw_arm.c", "tex_hd.c", "arm_sys.c", "arm_window.c", "arm_pads.c", "arm_audio.c", "arm_save.c", "gl_shim.c", "drm_shim.c")]
HOST = ["Platform/arm/" + f for f in ("gfx_arm.c", "mk_host.c", "mk_audio.c")]      # (with the game's headers)
CFLAGS = ["-O2", "-g1", "-ffp-contract=off", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-fno-common", "-mfloat-abi=hard", "-mfpu=neon-vfpv4",
          "-ffunction-sections", "-fdata-sections", "-fno-math-errno", "-fno-stack-protector", "-w",
          "-Wno-error=int-conversion", "-Wno-error=incompatible-pointer-types", "-Wno-error=implicit-function-declaration", "-Wno-error=implicit-int",
          "-Wno-error=incompatible-function-pointer-types", "-Wno-error=return-mismatch"]
DEFS = PROJECT["defines"] + ["TARGET_ARM=1", "_GNU_SOURCE"]


def sources():
    return [s for s in PROJECT["sources"] if not GONE.match(s)]


def asm_fix(src):
    """The wrappers round the ROM's files name their symbols as the Xbox's compiler does, with an underscore before; ELF has none."""
    path = os.path.join(ROOT, src)
    if not os.path.isfile(path) or "gen_" not in src:
        return src
    text = open(path, encoding="utf-8").read()
    if "__asm__" not in text:
        return src
    new = "\n".join(re.sub(r"(?<![\w.])_(?=[A-Za-z_])", "", ln) if ln.lstrip().startswith('"') and ".incbin" not in ln else ln for ln in text.split("\n"))
    p = os.path.join(OUT, "asmfix", src.replace("/", "_"))
    os.makedirs(os.path.dirname(p), exist_ok=True)
    if not os.path.exists(p) or open(p, encoding="utf-8").read() != new:
        open(p, "w", encoding="utf-8").write(new)
    return p


def command(src, obj, sdl, extra=()):
    inc = lambda ps: ["-I" + (p if os.path.isabs(p) else os.path.join(ROOT, p)) for p in ps]
    if src in PLATFORM:
        c = ["-std=gnu23"] + inc(["Platform/arm", "Platform/arm/gl", sdl])
    else:
        c = ["-std=gnu11"] + inc(["Platform/arm/game"] + PROJECT["includePaths"] + ["Platform/arm", "Platform/arm/gl"])
    real = asm_fix(src)
    return ZIG + CFLAGS + ["-D" + d for d in DEFS] + list(extra) + c + ["-c", real, "-o", obj, "-MD", "-MF", obj + ".d"]


def fresh(obj, cmd):
    try:
        if open(obj + ".cmd").read() != "\n".join(cmd):
            return False
        t = os.path.getmtime(obj)
        deps = open(obj + ".d").read().replace("\\\n", " ").split(":", 1)[1].split()
        return all(os.path.getmtime(d if os.path.isabs(d) else os.path.join(ROOT, d)) <= t for d in deps)
    except (OSError, IndexError):
        return False


def build(jobs, sdl, check=False, only=None, extra=(), out=OUT):
    obj = os.path.join(out, "obj")
    os.makedirs(obj, exist_ok=True)
    srcs = sources() + HOST + PLATFORM

    def comp(s):
        o = os.path.join(obj, s.replace("/", "__") + ".o")
        cmd = command(s, o, sdl, extra)
        if fresh(o, cmd):
            return s, o, 0, ""
        r = subprocess.run(cmd, capture_output=True, text=True, cwd=ROOT)
        if r.returncode == 0:
            open(o + ".cmd", "w").write("\n".join(cmd))
        return s, o, r.returncode, r.stderr
    todo = [s for s in srcs if not only or re.search(only, s)]
    bad, objs = 0, []
    with ThreadPoolExecutor(jobs) as ex:
        for s, o, rc, err in ex.map(comp, todo):
            objs.append(o)
            if rc:
                bad += 1
                print("FAIL", s)
                print("\n".join([l for l in err.splitlines() if "error" in l][:8]))
    if bad or check or only:
        print("compiled %d, failed %d" % (len(todo) - bad, bad))
        return None if bad else objs
    exe = os.path.join(out, "mk64.arm")
    # SDL's KMS/DRM driver calls libdrm, gbm and EGL; on the console all of those come from libmali.so.1. The program names it as a library it needs; for the
    # link, a stand-in of that name exports whatever the first link found undefined (the real one is used at run time).
    stub = os.path.join(out, "stub")
    os.makedirs(stub, exist_ok=True)
    rsp = os.path.join(out, "objs.rsp")
    open(rsp, "w").write("\n".join('"%s"' % o for o in objs) + "\n")

    def link(names):
        with open(os.path.join(stub, "stub.c"), "w") as f:
            f.write("int mk64_mali_stub;\n" + "".join("void %s(void){}\n" % n for n in names))
        subprocess.run(ZIG + ["-shared", "-Wl,-soname,libmali.so.1", "-o", os.path.join(stub, "libmali.so.1"), os.path.join(stub, "stub.c")], check=True)
        return subprocess.run(ZIG + ["-o", exe, "@" + rsp, os.path.join(sdl, "libSDL2.a"), "-Wl,--image-base=0x20000000", "-Wl,--gc-sections", "-L" + stub,
                              "-Wl,--no-as-needed", "-l:libmali.so.1", "-lm", "-lpthread", "-ldl", "-lrt"], capture_output=True, text=True)
    r = link([])
    if r.returncode:
        names = sorted(set(re.findall(r"undefined symbol: (\w+)", r.stderr)))
        if names and all(re.match(r"(drm|gbm_|egl|EGL)", n) for n in names):
            r = link(names)
        elif names:
            print("undefined:", " ".join(names))
            return None
    if r.returncode:
        print("\n".join(r.stderr.splitlines()[:40]))
        return None
    # the one with the symbols is for reading crash reports (tools/arm/test/where.sh); the console gets the same program without them
    os.replace(exe, exe + ".sym")
    subprocess.run([os.environ.get("STRIP", "arm-linux-gnueabihf-strip"), "-s", "-o", exe, exe + ".sym"], check=True)
    print("linked %s, %d bytes" % (exe, os.path.getsize(exe)))
    return objs


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    ap.add_argument("--check", action="store_true", help="compile only")
    ap.add_argument("--file", help="compile only what matches")
    ap.add_argument("--sdl", default=os.environ.get("MK64_SDL", os.path.expanduser("~/arm/sdl")))
    a = ap.parse_args()
    if not build(a.jobs, a.sdl, a.check, a.file):
        sys.exit(1)


if __name__ == "__main__":
    main()
