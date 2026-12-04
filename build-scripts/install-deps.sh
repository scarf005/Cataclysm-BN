#!/usr/bin/env bash
# Install the system packages for `just build` (the linux-full CMake preset).
# Package managers: apt (Ubuntu 24.04+, Debian 13+, Mint 22), dnf (Fedora 44+), pacman (Arch), zypper (openSUSE Tumbleweed).
# SDL3 libraries missing from the distro get built from source by CMake.
set -euo pipefail

sudo=()
[ "$(id -u)" -eq 0 ] || sudo=(sudo)
llvm=22

# Print the candidate version of the package: empty or `(none)` without a candidate.
apt_version() { LC_ALL=C apt-cache policy "$1" 2> /dev/null | sed -n 's/ *Candidate: //p'; }
# Exit with 0 for a package with a candidate version in apt.
apt_has() { [[ ! $(apt_version "$1") =~ ^(|\(none\))$ ]]; }

install_apt() {
    export DEBIAN_FRONTEND=noninteractive
    "${sudo[@]}" apt-get update
    if ! apt_has "clang-$llvm"; then
        # No Clang 22 in the Ubuntu 24.04 archive: add the LLVM apt repository.
        . /etc/os-release
        local codename=${UBUNTU_CODENAME:-$VERSION_CODENAME}
        "${sudo[@]}" apt-get install -y curl ca-certificates
        "${sudo[@]}" install -d /etc/apt/keyrings
        curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | "${sudo[@]}" tee /etc/apt/keyrings/apt.llvm.org.asc > /dev/null
        echo "deb [signed-by=/etc/apt/keyrings/apt.llvm.org.asc] https://apt.llvm.org/$codename/ llvm-toolchain-$codename-$llvm main" |
            "${sudo[@]}" tee "/etc/apt/sources.list.d/llvm-$llvm.list" > /dev/null
        "${sudo[@]}" apt-get update
    fi
    local packages=(git cmake ninja-build mold ccache gettext pkg-config
        "clang-$llvm" "llvm-$llvm" "llvm-$llvm-dev" "libclang-$llvm-dev" "clang-tidy-$llvm"
        libfreetype-dev libharfbuzz-dev libvorbis-dev libflac-dev libncurses-dev libsqlite3-dev zlib1g-dev libbz2-dev)
    # Install libstdc++ 14 for std::ranges::to (not in libstdc++ 13, the Ubuntu 24.04 default).
    if apt_has libstdc++-14-dev; then packages+=(libstdc++-14-dev); fi
    # With a system SDL3 older than 3.4.0 (3.2 on Debian 13), SDL3 and its modules get built from source.
    if apt_has libsdl3-dev && dpkg --compare-versions "$(apt_version libsdl3-dev)" ge 3.4.0; then
        local sdl
        for sdl in libsdl3-dev libsdl3-image-dev libsdl3-ttf-dev libsdl3-mixer-dev; do
            if apt_has "$sdl"; then packages+=("$sdl"); fi
        done
    else
        # Headers for the video and audio backends of an SDL3 built from source.
        packages+=(libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev
            libxkbcommon-dev libwayland-dev libdecor-0-dev libdrm-dev libgbm-dev libgl1-mesa-dev libegl1-mesa-dev
            libgles2-mesa-dev libdbus-1-dev libibus-1.0-dev libudev-dev libasound2-dev libpulse-dev libpipewire-0.3-dev)
    fi
    "${sudo[@]}" apt-get install -y "${packages[@]}"
    # Register the unversioned names for the preset.
    local tool
    for tool in clang clang++ llvm-ar llvm-ranlib; do
        "${sudo[@]}" update-alternatives --install "/usr/bin/$tool" "$tool" "/usr/bin/$tool-$llvm" 100
    done
}

if command -v apt-get > /dev/null; then
    install_apt
elif command -v dnf > /dev/null; then
    "${sudo[@]}" dnf install -y git cmake ninja-build mold ccache gettext \
        clang llvm clang-devel llvm-devel clang-tools-extra-devel \
        SDL3-devel SDL3_image-devel SDL3_ttf-devel SDL3_mixer-devel freetype-devel libvorbis-devel flac-devel \
        ncurses-devel sqlite-devel zlib-devel bzip2-devel
elif command -v pacman > /dev/null; then
    "${sudo[@]}" pacman -Syu --needed --noconfirm git cmake ninja mold ccache gettext base-devel \
        clang llvm sdl3 sdl3_image sdl3_ttf sdl3_mixer freetype2 libvorbis flac ncurses sqlite zlib bzip2
elif command -v zypper > /dev/null; then
    "${sudo[@]}" zypper --non-interactive install git cmake ninja mold ccache gettext-tools gcc-c++ \
        clang llvm-devel clang-devel \
        SDL3-devel SDL3_image-devel SDL3_ttf-devel SDL3_mixer-devel freetype2-devel libvorbis-devel flac-devel \
        ncurses-devel sqlite3-devel zlib-devel libbz2-devel
else
    echo "No apt-get, dnf, pacman or zypper found. See docs/en/dev/guides/building/cmake.md for the package list." >&2
    exit 1
fi
