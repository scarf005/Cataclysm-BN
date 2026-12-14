#!/usr/bin/env bash
# Run from the repository root on Linux x64. No display server or host SDL library is used.
set -euo pipefail
bash build-scripts/portable/setup.sh cosmo
cd out/portable
export PATH="$PWD/cosmo/bin:$PATH"
unset DISPLAY WAYLAND_DISPLAY
export SDL_VIDEO_DRIVER=dummy

# Some Linux hosts reserve MZ binaries for Wine. Convert only this private copy
# of the build tools. The compiler still generates both target architectures.
cosmo/bin/ape-x86_64.elf cosmo/bin/assimilate -ex -o "$PWD/assimilate" cosmo/bin/assimilate
while IFS= read -r -d '' path; do
    if head -c6 "$path" | rg -aq '^(MZqFpD|jartsr)'; then
        ./assimilate -exc "$path"
    fi
done < <(find cosmo/bin cosmo/libexec -type f -perm /111 -print0)

cmake -S SDL3-3.4.8 -B sdl-fat -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
    -DCMAKE_C_FLAGS_RELEASE="-O1 -DNDEBUG" \
    -DCMAKE_C_COMPILER="$PWD/cosmo/bin/cosmocc" -DCMAKE_CXX_COMPILER="$PWD/cosmo/bin/cosmoc++" \
    -DCMAKE_AR="$PWD/cosmo/bin/cosmoar" -DCMAKE_RANLIB="$PWD/cosmo/bin/cosmoranlib" \
    -DCMAKE_DISABLE_PRECOMPILE_HEADERS=ON -DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=ON \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_UNIX_CONSOLE_BUILD=ON \
    -DSDL_AUDIO=OFF -DSDL_VIDEO=ON -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF \
    -DSDL_VULKAN=OFF -DSDL_GPU=OFF -DSDL_KMSDRM=OFF -DSDL_IBUS=OFF -DSDL_DBUS=OFF -DSDL_LIBUDEV=OFF \
    -DSDL_HIDAPI=OFF -DSDL_JOYSTICK=OFF -DSDL_HAPTIC=OFF -DSDL_SENSOR=OFF -DSDL_CAMERA=OFF \
    -DSDL_TRAY=OFF -DSDL_DIALOG=OFF -DSDL_POWER=OFF -DSDL_ASSEMBLY=OFF -DSDL_INSTALL=OFF -DSDL_LIBURING=OFF
cmake --build sdl-fat --parallel 2 --target SDL3-static
cosmoc++ -std=c++23 -ISDL3-3.4.8/include ../../build-scripts/portable/sdl_smoke.cpp sdl-fat/libSDL3.a -o render-fat
cosmo/bin/ape-x86_64.elf ./render-fat
file render-fat.aarch64.elf
if command -v qemu-aarch64-static >/dev/null; then
    qemu-aarch64-static cosmo/bin/ape-aarch64.elf ./render-fat
fi
