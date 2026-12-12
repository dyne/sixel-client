#!/usr/bin/env bash
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

if [[ $# != 2 && $# != 3 ]]; then
    printf 'Usage: %s DYNE_MUSL_CC OUTPUT_BINARY [RELEASE_ARCHIVE]\n' "$0" >&2
    exit 2
fi

source_root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
compiler=${1:-${CC:-}}
if [[ -z $compiler ]] || ! compiler=$(command -v -- "$compiler"); then
    printf 'Set SIXEL_XSIXEL_CC to the CC output from dyne/musl-action.\n' >&2
    exit 2
fi
compiler=$(realpath -- "$compiler")
triplet=$("$compiler" -dumpmachine)
cpu=${triplet%%-*}
case "$cpu" in
    armv*) cpu_family=arm ;;
    *) cpu_family=$cpu ;;
esac
bin_dir=$(dirname -- "$compiler")
sdk_prefix=$(realpath -m -- "$bin_dir/../../$triplet")
if [[ $triplet != *-linux-musl* || ! -f $sdk_prefix/lib/libncursesw.a ||
      ! -f $sdk_prefix/lib/libpixman-1.a || ! -f $sdk_prefix/lib/libfreetype.a ]]; then
    printf 'Expected the dyne/musl SDK with static ncursesw, Pixman and FreeType.\n' >&2
    exit 2
fi

output=$(realpath -m -- "$2")
output_dir=$(dirname -- "$output")
downloads=$(realpath -m -- "${SIXEL_STATIC_SOURCES:-"$output_dir/downloads"}")
mkdir -p -- "$output_dir" "$downloads"
work=$(mktemp -d "$output_dir/.xsixel-build.XXXXXXXX")
download_part=
cleanup() {
    if [[ -n $download_part ]]; then rm -f -- "$download_part"; fi
    rm -rf -- "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

prefix="$work/deps"
jobs=${SIXEL_BUILD_JOBS:-4}
export AR="$bin_dir/$triplet-ar" RANLIB="$bin_dir/$triplet-ranlib"
export PKG_CONFIG_PATH='' PKG_CONFIG_SYSROOT_DIR=''
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig:$prefix/share/pkgconfig:$sdk_prefix/lib/pkgconfig:$sdk_prefix/share/pkgconfig"
build_triplet=$(cc -dumpmachine)
dependency_cc=$compiler
meson_cc="'$compiler'"
if [[ ${SIXEL_USE_CCACHE:-1} != 0 ]] && command -v ccache >/dev/null; then
    dependency_cc="ccache $compiler"
    meson_cc="'ccache', $meson_cc"
fi
cat > "$work/musl.ini" <<EOF
[binaries]
c = [$meson_cc]
ar = '$AR'
strip = '$bin_dir/$triplet-strip'
pkg-config = 'pkg-config'

[host_machine]
system = 'linux'
cpu_family = '$cpu_family'
cpu = '$cpu'
endian = 'little'

[properties]
needs_exe_wrapper = true

[built-in options]
c_link_args = ['-static']
default_library = 'static'
prefer_static = true
EOF

unpack() {
    local digest=$1 name=$2 url=$3 filename=${3##*/}
    if [[ $filename != *.tar.* ]]; then filename="$name.tar.gz"; fi
    local archive="$downloads/$filename"
    if [[ ! -f $archive ]] || ! printf '%s  %s\n' "$digest" "$archive" | sha256sum --check --status; then
        download_part=$(mktemp "$downloads/$name.part.XXXXXXXX")
        curl --fail --silent --show-error --location --retry 3 --output "$download_part" "$url"
        printf '%s  %s\n' "$digest" "$download_part" | sha256sum --check
        mv -f -- "$download_part" "$archive"
        download_part=
    fi
    mkdir -- "$work/$name"
    tar -xf "$archive" --strip-components=1 -C "$work/$name"
}

build_xorg_dependency() (
    cd -- "$work/$1"
    local name=$1
    shift
    local -a make_args=()
    if [[ $name == libXfont2-* ]]; then
        # Skip the upstream test utility, which libtool tries to link dynamically.
        make_args+=(noinst_PROGRAMS=)
    fi
    CC="$dependency_cc" CPPFLAGS="-I$prefix/include -I$sdk_prefix/include" \
        LDFLAGS="-L$prefix/lib -L$sdk_prefix/lib -static" \
        ./configure --quiet --prefix="$prefix" --libdir="$prefix/lib" \
        --build="$build_triplet" --host="$triplet" --disable-shared --enable-static "$@"
    make -s -j "$jobs" "${make_args[@]}"
    make -s install "${make_args[@]}"
)

while read -r digest url; do
    name=${url##*/}
    name=${name%.tar.*}
    extra=()
    case "$name" in
        xorgproto-*|xtrans-*|libXau-*|libXdmcp-*|xcb-proto-*) ;;
        libxcb-*) extra+=(--disable-devel-docs --without-doxygen) ;;
        libX11-*) extra+=(--disable-loadable-i18n --disable-specs) ;;
        *) continue ;;
    esac
    unpack "$digest" "$name" "$url"
    build_xorg_dependency "$name" "${extra[@]}"
done < "$source_root/tools/static-sources.txt"

while read -r digest name url; do
    unpack "$digest" "$name" "$url"
    case "$name" in
        libxkbfile-*|libfontenc-*|libXfont2-*) build_xorg_dependency "$name" ;;
        libsixel-*)
            meson setup "$work/libsixel-build" "$work/$name" --cross-file "$work/musl.ini" \
                --prefix "$prefix" --libdir lib --buildtype release --wrap-mode=nofallback \
                -Dimg2sixel=disabled -Dsixel2png=disabled -Dgd=disabled -Dpng=disabled -Djpeg=disabled
            meson compile -C "$work/libsixel-build" -j "$jobs"
            meson install -C "$work/libsixel-build" --no-rebuild
            ;;
        xlibre-xserver-*) xserver="$work/$name" ;;
    esac
done < "$source_root/tools/xsixel-sources.txt"

# The SDK provides ncursesw without a pkg-config file.
cat > "$prefix/lib/pkgconfig/ncursesw.pc" <<EOF
Name: ncursesw
Description: Wide-character ncurses from the dyne/musl SDK
Version: 1
Libs: -L$sdk_prefix/lib -lncursesw
Cflags: -I$sdk_prefix/include/ncursesw
EOF

cp -R -- "$source_root/src/xsixel" "$xserver/hw/xsixel"
printf '\nsubdir('\''xsixel'\'')\n' >> "$xserver/hw/meson.build"
meson setup "$work/server-build" "$xserver" --cross-file "$work/musl.ini" \
    --prefix /usr --buildtype release --wrap-mode=nofallback \
    -Dxorg=false -Dxvfb=false -Dxnest=false -Dxephyr=false -Dxfbdev=false \
    -Dglamor=false -Dglx=false \
    -Ddri1=false -Ddri2=false -Ddri3=false -Ddrm=false -Dudev=false \
    -Dudev_kms=false -Dsystemd_notify=false -Dsystemd_logind=false \
    -Dseatd_libseat=false -Ddocs=false -Ddevel-docs=false -Dtests=false
meson compile -C "$work/server-build" -j "$jobs" Xsixel
binary="$work/server-build/hw/xsixel/Xsixel"
readelf -l -d "$binary" > "$work/elf.txt"
if grep -Eq 'INTERP|\(NEEDED\)' "$work/elf.txt"; then
    printf 'Expected a fully static Xsixel binary.\n' >&2
    exit 1
fi
install -m 0755 -- "$binary" "$work/Xsixel"
if [[ $# == 3 ]]; then
    package="$work/package"
    mkdir -p -- "$package/licenses"
    cp -- "$work/Xsixel" "$package/"
    cp -- "$source_root/LICENSE" "$package/licenses/sixel-desktop.txt"
    cp -- "$source_root/COPYING" "$package/licenses/COPYING"
    for source in "$xserver" "$work"/xorgproto-* "$work"/libXau-* "$work"/libXdmcp-* \
                  "$work"/xtrans-* "$work"/xcb-proto-* "$work"/libxcb-* "$work"/libX11-* \
                  "$work"/libxkbfile-* "$work"/libfontenc-* "$work"/libXfont2-* "$work"/libsixel-*; do
        for notice in "$source"/COPYING* "$source"/LICENSE*; do
            [[ -f $notice ]] || continue
            cp -- "$notice" "$package/licenses/${source##*/}-${notice##*/}"
        done
    done
    for dependency in pixman freetype brotli bzip2 libpng; do
        if [[ -d $sdk_prefix/share/licenses/$dependency ]]; then
            cp -R -- "$sdk_prefix/share/licenses/$dependency" "$package/licenses/"
        fi
    done
    tar -czf "$3" -C "$package" .
fi
mv -fT -- "$work/Xsixel" "$output"
