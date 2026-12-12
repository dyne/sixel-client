#!/usr/bin/env bash
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if [[ $# != 3 || ! ${2:-} =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
    printf 'Usage: CC=... CXX=... %s WORK_DIRECTORY VERSION OUTPUT_DIRECTORY\n' "$0" >&2
    exit 2
fi

source_root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(realpath -m -- "$1")
version=$2
output=$(realpath -m -- "$3")
jobs=${SIXEL_BUILD_JOBS:-4}
mkdir -p -- "$work" "$output"

# The action installs a fresh, writable SDK in RUNNER_TEMP. The build below
# adds X.Org libraries and installs the same SDL version with its X11 backend.
CC=$(realpath -- "${CC:?set CC to the musl-action compiler output}")
CXX=$(realpath -- "${CXX:?set CXX to the musl-action compiler output}")
export CC CXX
use_ccache=OFF
dependency_cc=$CC
dependency_cxx=$CXX
if [[ ${SIXEL_USE_CCACHE:-1} != 0 ]] && ccache_path=$(command -v ccache); then
    use_ccache=ON
    dependency_cc="$ccache_path $CC"
    dependency_cxx="$ccache_path $CXX"
fi
triplet=$("$CC" -dumpmachine)
case "$triplet" in
    x86_64-linux-musl) arch=x86_64; machine='Advanced Micro Devices X86-64' ;;
    aarch64-linux-musl) arch=aarch64; machine=AArch64 ;;
    arm-linux-musleabihf|armv7l-linux-musleabihf) arch=armhf; machine=ARM ;;
    riscv64-linux-musl) arch=riscv64; machine=RISC-V ;;
    *) printf 'Unsupported SDK target %s\n' "$triplet" >&2; exit 2 ;;
esac
bin_dir=$(dirname -- "$CC")
toolchain=$(dirname -- "$bin_dir")
sdk_prefix=$(dirname -- "$toolchain")/$triplet
test -f "$sdk_prefix/lib/libSDL3.a"
test -f "$sdk_prefix/lib/libSDL3_ttf.a"
test -w "$sdk_prefix/lib"
export AR="$bin_dir/$triplet-ar" RANLIB="$bin_dir/$triplet-ranlib"
export PKG_CONFIG_LIBDIR="$sdk_prefix/lib/pkgconfig:$sdk_prefix/share/pkgconfig"
export PKG_CONFIG_PATH='' PKG_CONFIG_SYSROOT_DIR=''
build_triplet=$(cc -dumpmachine)
download_dir=${SIXEL_STATIC_SOURCES:-"$work/downloads"}
mkdir -p -- "$download_dir" "$work/sources" "$work/notices"

verify_download() {
    local archive=$1 digest=$2 url=$3
    if [[ -f $archive ]]; then
        if printf '%s  %s\n' "$digest" "$archive" | sha256sum --check --status; then
            return 0
        fi
        printf 'Checksum mismatch for cached %s; downloading a fresh copy.\n' "$archive" >&2
    fi
    curl --fail --silent --show-error --location --retry 3 --output "$archive.part" "$url"
    printf '%s  %s\n' "$digest" "$archive.part" | sha256sum --check
    mv -- "$archive.part" "$archive"
}

while read -r digest url; do
    archive="$download_dir/${url##*/}"
    verify_download "$archive" "$digest" "$url"
    name=${url##*/}
    name=${name%.tar.*}
    if [[ ! -d $work/sources/$name ]]; then
        tar -xf "$archive" -C "$work/sources"
    fi
    dependency="$work/sources/$name"
    case "$name" in
        SDL3-*) sdl_source=$dependency ;;
        libssh2-*) ssh_source=$dependency ;;
        *)
            (
                cd -- "$dependency"
                extra=()
                case "$name" in
                    libxcb-*) extra+=(--disable-devel-docs --without-doxygen) ;;
                    libX11-*) extra+=(--disable-loadable-i18n --disable-specs) ;;
                    libXext-*) extra+=(--disable-malloc0returnsnull) ;;
                esac
                CC="$dependency_cc" CXX="$dependency_cxx" \
                    CPPFLAGS="-I$sdk_prefix/include" LDFLAGS="-L$sdk_prefix/lib -static" \
                    ./configure --quiet --prefix="$sdk_prefix" --libdir="$sdk_prefix/lib" \
                    --build="$build_triplet" --host="$triplet" --disable-shared \
                    --enable-static "${extra[@]}" &&
                make -s -j "$jobs" &&
                make -s install &&
                mkdir -p -- "$work/notices/$name" &&
                cp -- COPYING* "$work/notices/$name/"
            ) >"$work/$name.log" 2>&1 || {
                tail -n 50 "$work/$name.log" >&2
                exit 1
            }
            ;;
    esac
done < "$source_root/tools/static-sources.txt"

cmake_sdk=(
    -G Ninja
    "-DCMAKE_TOOLCHAIN_FILE=$toolchain/settings.cmake"
    "-DARCH=$triplet" "-DTOOLCHAIN_PREFIX=$toolchain" "-DTARGET_PREFIX=$sdk_prefix"
    -DCMAKE_BUILD_TYPE=Release -DFORCE_STATIC=ON "-DCCACHE=$use_ccache"
)
cmake -S "$sdl_source" -B "$work/sdl" "${cmake_sdk[@]}" \
    "-DCMAKE_INSTALL_PREFIX=$sdk_prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    "-DCMAKE_C_STANDARD_LIBRARIES=$sdk_prefix/lib/libxcb.a $sdk_prefix/lib/libXau.a $sdk_prefix/lib/libXdmcp.a" \
    -DSDL_STATIC=ON -DSDL_SHARED=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_DEPS_SHARED=OFF \
    -DSDL_X11=ON -DSDL_X11_SHARED=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF \
    -DSDL_X11_XCURSOR=OFF -DSDL_X11_XFIXES=OFF -DSDL_X11_XINPUT=OFF \
    -DSDL_X11_XRANDR=OFF -DSDL_X11_XSCRNSAVER=OFF -DSDL_X11_XTEST=OFF -DSDL_FRIBIDI=OFF \
    -DSDL_AUDIO=OFF -DSDL_CAMERA=OFF -DSDL_JOYSTICK=OFF -DSDL_HAPTIC=OFF \
    -DSDL_HIDAPI=OFF -DSDL_LIBUDEV=OFF -DSDL_LOADSO=OFF -DSDL_DBUS=OFF \
    -DSDL_OPENGL=OFF -DSDL_OPENGLES=OFF -DSDL_VULKAN=OFF -DSDL_GPU=OFF \
    -DSDL_SAMPLES=OFF -DSDL_TESTS=OFF
grep -q '^#define SDL_VIDEO_DRIVER_X11 1$' "$work/sdl/include-config-release/build_config/SDL_build_config.h"
cmake --build "$work/sdl" --parallel "$jobs"
cmake --install "$work/sdl"

cmake -S "$ssh_source" -B "$work/libssh2" "${cmake_sdk[@]}" \
    "-DCMAKE_INSTALL_PREFIX=$sdk_prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF \
    -DCRYPTO_BACKEND=OpenSSL -DOPENSSL_USE_STATIC_LIBS=ON -DENABLE_ZLIB_COMPRESSION=ON
cmake --build "$work/libssh2" --parallel "$jobs"
cmake --install "$work/libssh2"

desktop_tests=OFF
build_tests=OFF
if [[ $arch == x86_64 ]]; then
    build_tests=ON
fi
if [[ $arch == x86_64 && ${SIXEL_TEST_X11:-0} == 1 ]]; then
    desktop_tests=ON
fi
cmake -S "$source_root" -B "$work/client" "${cmake_sdk[@]}" \
    -DSIXEL_STATIC_LINUX=ON "-DSIXEL_BUILD_VERSION=$version" \
    "-DBUILD_TESTING=$build_tests" "-DSIXEL_DESKTOP_TESTS=$desktop_tests"
cmake --build "$work/client" --parallel "$jobs"

stage="$work/sixel-desktop"
cmake --install "$work/client" --prefix "$stage"
cp -R -- "$sdk_prefix/share/X11/locale/." "$stage/share/sixel-desktop/x11-locale/"
binary="$stage/bin/sixel-desktop"
readelf -h "$binary" > "$work/elf-header.txt"
grep -F "$machine" "$work/elf-header.txt"
if [[ $arch == armhf ]]; then
    grep -q 'hard-float ABI' "$work/elf-header.txt"
fi
readelf -l "$binary" > "$work/elf-program.txt"
readelf -d "$binary" > "$work/elf-dynamic.txt"
if grep -Eq 'INTERP|\(NEEDED\)' "$work/elf-program.txt" "$work/elf-dynamic.txt"; then
    printf 'Expected a fully static ELF for %s\n' "$arch" >&2
    exit 1
fi
if [[ $arch == x86_64 ]]; then
    ctest --test-dir "$work/client" --output-on-failure
    test "$("$binary" --version)" = "sixel-desktop $version"
else
    case "$arch" in
        aarch64) emulator=qemu-aarch64 ;;
        armhf) emulator=qemu-arm ;;
        riscv64) emulator=qemu-riscv64 ;;
    esac
    if command -v "$emulator" >/dev/null; then
        test "$("$emulator" "$binary" --version)" = "sixel-desktop $version"
    fi
fi

mkdir -p -- "$stage/share/sixel-desktop/notices"
notices="$stage/share/sixel-desktop/notices"
cp -- "$source_root/LICENSE" "$source_root/COPYING" "$source_root/docs/decoder-provenance.md" "$notices/"
cp -R -- "$work/notices/"* "$notices/"
for component in SDL3 SDL3_ttf freetype harfbuzz; do
    cp -R -- "$sdk_prefix/share/licenses/$component" "$notices/"
done
while read -r digest url name member destination; do
    archive="$download_dir/$name"
    verify_download "$archive" "$digest" "$url"
    if [[ $member == - ]]; then
        cp -- "$archive" "$notices/$destination"
    else
        tar -xOf "$archive" "$member" > "$notices/$destination"
    fi
done < "$source_root/tools/static-notices.txt"
cp -- "$source_root/README.md" "$source_root/LICENSE" "$source_root/COPYING" "$source_root/docs/linux-delivery.md" "$stage/"
cp -R -- "$source_root/docs" "$stage/"
tar -czf "$output/sixel-desktop-linux-$arch.tar.gz" -C "$work" sixel-desktop

if [[ $arch == x86_64 && ${SIXEL_TEST_XSIXEL:-0} == 1 ]]; then
    xsixel_binaries=${SIXEL_XSIXEL_TEST_BINARIES:-}
    if [[ -z $xsixel_binaries ]]; then
        xsixel_binaries="$work/xsixel/Xsixel"
        bash "$source_root/tools/build-xsixel.sh" "$CC" "$xsixel_binaries"
    fi

    zstd_name=zstd-1.5.7
    zstd_archive="$download_dir/$zstd_name.tar.gz"
    verify_download "$zstd_archive" 37d7284556b20954e56e1ca85b80226768902e2edabd3b649e9e72c0c9012ee3 \
        https://codeload.github.com/facebook/zstd/tar.gz/refs/tags/v1.5.7
    if [[ ! -d $work/sources/$zstd_name ]]; then
        tar -xf "$zstd_archive" -C "$work/sources"
    fi
    zstd_prefix="$work/xsixel-zstd"
    cmake -S "$work/sources/$zstd_name/build/cmake" -B "$work/xsixel-zstd-build" "${cmake_sdk[@]}" \
        "-DCMAKE_INSTALL_PREFIX=$zstd_prefix" -DCMAKE_INSTALL_LIBDIR=lib \
        -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF \
        -DZSTD_MULTITHREAD_SUPPORT=OFF
    cmake --build "$work/xsixel-zstd-build" --target install --parallel "$jobs"

    cmake -S "$source_root" -B "$work/xsixel-integration" "${cmake_sdk[@]}" \
        -DSIXEL_STATIC_LINUX=ON "-DSIXEL_BUILD_VERSION=$version" \
        -DBUILD_TESTING=ON -DSIXEL_DESKTOP_TESTS=ON -DSIXEL_SSH_TESTS=ON \
        "-DSIXEL_XSIXEL_BINARIES=$xsixel_binaries" "-Dzstd_DIR=$zstd_prefix/lib/cmake/zstd"
    cmake --build "$work/xsixel-integration" --target sixel-desktop --parallel "$jobs"
    ctest --test-dir "$work/xsixel-integration" --no-tests=error -R '^(ssh-connection-form|ssh-xsixel)$' --verbose
fi
