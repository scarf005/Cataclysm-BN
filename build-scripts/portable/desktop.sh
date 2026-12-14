#!/usr/bin/env bash
# Cross-build a complete tiles package from a Linux host with precompiled shaders.
set -euo pipefail
platform=${1:?expected macos or windows}
d="$PWD/out/portable"
build="$PWD/out/$platform"
stage="$build/package"
mkdir -p lang/mo out/artifacts
opts=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DRELEASE=ON -DCMAKE_CXX_SCAN_FOR_MODULES=OFF
    -DTILES=ON -DSOUND=ON -DCURSES=OFF -DTESTS=OFF -DCATA_FORMAT_TARGETS=OFF
    -DLUA_DOCS_ON_BUILD=OFF -DBUILD_SHADERCROSS=OFF -DUSE_PREFIX_DATA_DIR=OFF
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_CXX_FLAGS_RELEASE="-O1 -g0 -DNDEBUG")
case $platform in
    macos)
        sdk="$d/MacOSX26.5.sdk"
        # Use the same libc++ release for headers and link stubs, even on hosts with LLVM libc++.
        opts+=("-DCMAKE_CXX_FLAGS=-nostdinc++ -isystem $sdk/usr/include/c++/v1"
            -DCMAKE_SYSTEM_NAME=Darwin -DCMAKE_SYSTEM_PROCESSOR=arm64
            -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0
            -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
            -DCMAKE_C_COMPILER_TARGET=arm64-apple-macos15 -DCMAKE_CXX_COMPILER_TARGET=arm64-apple-macos15
            -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -DCMAKE_AR="$(command -v llvm-ar)"
            -DCMAKE_RANLIB="$(command -v llvm-ranlib)" -DCMAKE_INSTALL_NAME_TOOL="$(command -v llvm-install-name-tool)"
            -DCMAKE_FRAMEWORK_PATH="$d/frameworks" -DCATA_OSX_FRAMEWORKS_DIR="$d/frameworks"
            -DSQLite3_LIBRARY="$sdk/usr/lib/libsqlite3.tbd" -DSQLite3_INCLUDE_DIR="$sdk/usr/include"
            -DZLIB_LIBRARY="$sdk/usr/lib/libz.tbd" -DZLIB_INCLUDE_DIR="$sdk/usr/include")
        target=osx-app
        ;;
    windows)
        mingw="$d/llvm-mingw-20261202-ucrt-ubuntu-22.04-x86_64"
        tool="$mingw/bin/x86_64-w64-mingw32"
        opts+=(-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64
            -DCMAKE_C_COMPILER="$tool-clang" -DCMAKE_CXX_COMPILER="$tool-clang++"
            -DCMAKE_RC_COMPILER="$tool-windres" -DCMAKE_FIND_ROOT_PATH="$d/win"
            -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY
            -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER
            -DCMAKE_PREFIX_PATH="$d/win")
        target=cataclysm-bn-tiles
        ;;
    *) exit 2 ;;
esac
cmake -S . -B "$build" "${opts[@]}"
if [[ ${2:-} == check ]]; then
    # Compile platform branches before spending time on the rest of the game.
    mapfile -t objects < <(ninja -C "$build" -t targets all |
        rg '/(main|language|debug|crash|game_info|path_info|filesystem|url|sdltiles|output|char_validity_check)\.cpp\.(obj|o):' |
        cut -d: -f1)
    (( ${#objects[@]} >= 10 ))
    ninja -C "$build" -j4 -k0 "${objects[@]}"
    exit
fi
cmake --build "$build" --parallel 4 --target "$target"
if [[ $platform == macos ]]; then
    exe=Cataclysm.app/Contents/Resources/cataclysm-bn-tiles
    file "$exe" | tee /dev/stderr | rg -q 'Mach-O 64-bit arm64'
    llvm-otool -L "$exe"
    zip -qry out/artifacts/macos-arm64.zip Cataclysm.app
else
    cmake --install "$build" --prefix "$stage" >/dev/null
    cp "$d"/win/bin/SDL3*.dll "$mingw"/x86_64-w64-mingw32/bin/{libc++,libunwind,libwinpthread-1}.dll "$stage/"
    exe="$stage/cataclysm-bn-tiles.exe"
    file "$exe" | tee /dev/stderr | rg -q 'PE32\+.*x86-64'
    llvm-readobj --coff-imports "$exe" | rg 'Name:'
    (cd "$stage" && zip -qr "$d/../artifacts/windows-x64.zip" .)
fi
