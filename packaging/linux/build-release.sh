#!/usr/bin/env bash
# Builds the Linux release: mj, mjrender, mjmesh and mjstate as plain executables that need
# nothing but glibc, and packs them.
#
#   packaging/linux/build-release.sh [BUILD_DIR]     (default build/linux-release)
#
# BUILD_DIR/dist then holds the two release assets:
#   mj-linux-x86_64          the viewer alone (like mj-windows-x64.exe)
#   mj-linux-x86_64.tar.gz   mj-linux-x86_64/ with bin/ (all four), share/mj/states,
#                            share/licenses/mj, a desktop entry and an icon: an install prefix,
#                            as cmake --install lays it out
#
# The programs run on distributions with the glibc of the one they were built on or newer, so
# CI builds them in an ubuntu:22.04 container (glibc 2.35). Linked in: SDL3 (it loads X11,
# Wayland and libGL/libEGL itself at run time, which is why glibc stays dynamic), libstdc++
# and libgcc (so the system's newer ones stay free for Mesa's drivers), {fmt}, GMP and MPFR,
# and for mjrender --video an LGPL-only FFmpeg with SVT-AV1, VAAPI (libva, libdrm) and NVENC,
# built by packaging/linux/build-deps.sh into $MJ_LINUX_DEPS (default build/linux-deps) first,
# unless it is there already. The GPU drivers are loaded at run time, the VA driver by libva.
# Fails if a program needs any shared library besides glibc's.
#
# Needs the build dependencies of the README's Ubuntu 22.04 line (.github/scripts/apt-deps.sh),
# and build-deps.sh's: meson, nasm, curl, xz-utils, bzip2.
set -euo pipefail

repo=$(cd "$(dirname "$0")/../.." && pwd)
build=$(realpath -m "${1:-$repo/build/linux-release}")
deps=$(realpath -m "${MJ_LINUX_DEPS:-$repo/build/linux-deps}")
name=mj-linux-x86_64
stage=$build/stage/$name
dist=$build/dist

"$repo/packaging/linux/build-deps.sh" "$deps"
cmake -S "$repo" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DMJ_BUILD_TESTS=OFF -DMJ_SOURCE_SHADERS=OFF -DMJ_FFMPEG=ON -DMJ_FFMPEG_PREFIX="$deps" \
    -DMJ_MPFR=ON -DMJ_STATIC_MPFR=ON \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DCMAKE_DISABLE_FIND_PACKAGE_fmt=ON \
    -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc"
cmake --build "$build"
rm -rf "$build/stage" "$dist"
cmake --install "$build" --component app --prefix "$stage" --strip

# Only glibc's own libraries may be needed (libdl, libpthread and librt are part of libc since
# glibc 2.34, but a program built on an older one would name them).
status=0
for program in "$stage"/bin/*; do
    needed=$(readelf -d "$program" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | tr '\n' ' ')
    glibc=$(objdump -T "$program" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -n 1)
    echo "$(basename "$program"): needs ${needed}(newest symbol $glibc)"
    for library in $needed; do
        case $library in
            libc.so.6 | libm.so.6 | libdl.so.2 | libpthread.so.0 | librt.so.1 | ld-linux-x86-64.so.2) ;;
            *) echo "  $library is not part of glibc" >&2; status=1 ;;
        esac
    done
done
if ((status)); then exit 1; fi

mkdir -p "$dist"
cp "$stage/bin/mj" "$dist/$name"
tar -C "$build/stage" --sort=name --owner=0 --group=0 --numeric-owner -czf "$dist/$name.tar.gz" "$name"
ls -l "$dist"
