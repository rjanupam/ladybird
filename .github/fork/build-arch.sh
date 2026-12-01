#!/usr/bin/env bash

# Builds the browser in an Arch Linux container for .github/workflows/fork-build.yml, and packs it into
# out/ladybird-arch-x86_64.tar.zst. The workspace is mounted at /src.
#
# It starts as root to install the build dependencies, then builds as a user with the runner's uid, which owns the
# workspace, because ladybird.py refuses to run as root and the runner has to read what the build writes.
#
# Environment: HOST_UID and HOST_GID (the runner's ids), DEADLINE (Unix time at which to stop building) and LTO (ON or OFF).

set -euo pipefail

if [ "$(id -u)" -eq 0 ]; then
    pacman -Syu --noconfirm --needed \
        autoconf-archive \
        base-devel \
        ccache \
        clang \
        cmake \
        curl \
        git \
        glslang \
        libdrm \
        libgl \
        libpipewire \
        libpulse \
        lld \
        llvm \
        nasm \
        ninja \
        python \
        qt6-base \
        qt6-positioning \
        qt6-tools \
        qt6-wayland \
        rustup \
        sccache \
        tar \
        ttf-liberation \
        unzip \
        vulkan-icd-loader \
        wayland \
        xcb-util-wm \
        zip \
        zstd

    getent group "${HOST_GID}" > /dev/null || groupadd --gid "${HOST_GID}" builder
    useradd --create-home --uid "${HOST_UID}" --gid "${HOST_GID}" builder
    exec runuser -u builder -- bash "$0"
fi

cd /src

export LADYBIRD_SOURCE_DIR=/src
export LADYBIRD_MAIN_SOURCE_DIR=/src
export VCPKG_ROOT=/src/Build/vcpkg-distribution
export PATH="${PATH}:${VCPKG_ROOT}"

export CCACHE_DIR=/src/.ccache
export CCACHE_BASEDIR=/src
export CCACHE_MAXSIZE=4G
export CCACHE_COMPILERCHECK=content
export SCCACHE_DIR=/src/.sccache
export RUSTC_WRAPPER=sccache
export SCCACHE_CACHE_SIZE=2G

build_dir=Build/distribution

# Runs a command, but stops it at the deadline so that the workflow still has time to save the caches.
until_deadline() {
    local remaining=$(( DEADLINE - $(date +%s) ))
    if (( remaining < 120 )); then
        echo "Out of time before running: $*" >&2
        exit 124
    fi
    timeout --signal=INT --kill-after=2m "${remaining}" "$@"
}

# Installs the toolchain that rust-toolchain.toml pins.
rustup toolchain install

ccache --zero-stats

# Builds the dependencies with vcpkg and configures, the same as a local build. The rebuild_cache target is a quick
# no-op build, which leaves the configured tree for the options below.
until_deadline ./Meta/ladybird.py build --preset Distribution --cc clang --cxx clang++ rebuild_cache

# The update check would compare this build against upstream's releases. The symbol files are for upstream's crash
# reports, and the install strips the binaries anyway.
cmake -S /src -B "${build_dir}" -DLADYBIRD_ENABLE_LTO="${LTO}" -DLADYBIRD_ENABLE_UPDATE_CHECK=OFF \
    -DLADYBIRD_GENERATE_SYMBOL_FILES=OFF

until_deadline ninja -C "${build_dir}"

ccache --show-stats

stage="$(mktemp -d)"
cmake --install "${build_dir}" --component ladybird_Runtime --strip --prefix "${stage}/ladybird"
git rev-parse HEAD > "${stage}/ladybird/REVISION"

mkdir -p out
tar -C "${stage}" -cf - ladybird | zstd -19 -T0 > out/ladybird-arch-x86_64.tar.zst
ls -lh out
