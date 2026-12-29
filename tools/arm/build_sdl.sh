#!/bin/sh
# build_sdl.sh [DIR] -- the static SDL2 the console programs are linked with (KMS/DRM and OpenGL ES 2; no sound, no renderer), put in DIR (~/arm/sdl).
# Needs cmake, `pip install ziglang`, and the libdrm and gbm headers (libdrm-dev, libgbm-dev). The other console ports use the same one.
set -e
out=${1:-$HOME/arm/sdl}; w=${SDL_WORK:-/tmp/sdl2}; t=$w-tools
[ -d "$w" ] || git clone -q --depth 1 -b release-2.30.12 https://github.com/libsdl-org/SDL "$w"
mkdir -p "$t/include" "$out"
printf '#!/bin/sh\nexec python3 -m ziglang cc -target arm-linux-gnueabihf.2.29 -mcpu=cortex_a7 -mfloat-abi=hard -mfpu=neon-vfpv4 "$@"\n' > "$t/zcc"
printf '#!/bin/sh\nexec python3 -m ziglang ar "$@"\n' > "$t/zar"; printf '#!/bin/sh\nexec python3 -m ziglang ranlib "$@"\n' > "$t/zranlib"; chmod +x "$t/zcc" "$t/zar" "$t/zranlib"
cp -r /usr/include/libdrm /usr/include/xf86drm.h /usr/include/xf86drmMode.h /usr/include/gbm.h "$t/include/"
for p in libdrm:2.4.120 gbm:23.0 egl:1.5; do
    printf 'Name: %s\nDescription: headers only\nVersion: %s\nLibs:\nCflags: -I%s/include -I%s/include/libdrm\n' "${p%:*}" "${p#*:}" "$t" "$t" > "$t/${p%:*}.pc"
done
PKG_CONFIG_LIBDIR=$t cmake -S "$w" -B "$w/b" -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=armv7l -DCMAKE_C_COMPILER="$t/zcc" -DCMAKE_AR="$t/zar" \
    -DCMAKE_RANLIB="$t/zranlib" -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS=-g1 -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF -DSDL_KMSDRM=ON \
    -DSDL_KMSDRM_SHARED=OFF -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=ON -DSDL_VULKAN=OFF -DSDL_ALSA=OFF -DSDL_PULSEAUDIO=OFF \
    -DSDL_OSS=OFF -DSDL_DISKAUDIO=OFF -DSDL_HIDAPI=OFF -DSDL_LIBUDEV=OFF -DSDL_DBUS=OFF -DSDL_IBUS=OFF -DSDL_HAPTIC=OFF -DSDL_SENSOR=OFF \
    -DSDL_RENDER=OFF -DSDL_RPI=OFF | grep "SDL_KMSDRM "
make -C "$w/b" -j"$(nproc)" | tail -1
cp "$w/b/libSDL2.a" "$out/"; rm -rf "$out/SDL2"; cp -rL "$w/b/include/SDL2" "$out/SDL2"; cp -L "$w/b/include-config-release/SDL2/"* "$out/SDL2/"; cp -r "$w/src/video/khronos/EGL" "$w/src/video/khronos/KHR" "$w/src/video/khronos/GLES2" "$out/"
