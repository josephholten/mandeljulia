#!/usr/bin/env bash
# Cross-builds mj's Windows dependencies on Linux with MinGW-w64, all static, into a prefix
# that the mingw preset (cmake/mingw/toolchain.cmake) links against:
#   SDL3; GMP and MPFR (deep zoom); FFmpeg's avcodec, avformat and swscale (mjrender --video),
#   LGPL only, with SVT-AV1, Media Foundation, NVENC and AMF as encoders.
# The small libraries (yyjson, stb, doctest, Dear ImGui) are left to cmake/Dependencies.cmake.
#
#   cmake/mingw/build-deps.sh [PREFIX]
#
# PREFIX defaults to $MJ_MINGW_PREFIX, or build/mingw-deps. Sources are downloaded once,
# checked against the hashes below, and kept in PREFIX-work; each finished library leaves a
# stamp, so an interrupted run resumes where it stopped. Changing a version or the options
# here means deleting the prefix (CI keys its cache on this file).
#
# Needs: mingw-w64-gcc, cmake, ninja, make, m4, nasm, pkgconf, curl. Uses all cores, or
# CMAKE_BUILD_PARALLEL_LEVEL of them.
set -euo pipefail

host=x86_64-w64-mingw32
# Named explicitly: with wine registered for .exe files, configure would think it isn't
# cross-compiling and use the MinGW compiler for its build-time helpers.
build=$(gcc -dumpmachine)
repo=$(cd "$(dirname "$0")/../.." && pwd)
prefix=$(realpath -m "${1:-${MJ_MINGW_PREFIX:-$repo/build/mingw-deps}}")
work=$prefix-work
# Parallel jobs, for make and cmake alike: all cores unless CMAKE_BUILD_PARALLEL_LEVEL says.
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}

# name, version, URL (alternatives separated by |), SHA-256
sdl3=(SDL3 3.4.18 https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz
      c4b08b950bd29d83caae0ab8d884298d27046a9d30700fb42841c50992665c90)
gmp=(gmp 6.3.0 'https://gmplib.org/download/gmp/gmp-6.3.0.tar.xz|https://ftpmirror.gnu.org/gnu/gmp/gmp-6.3.0.tar.xz'
     a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898)
mpfr=(mpfr 4.2.2 'https://www.mpfr.org/mpfr-4.2.2/mpfr-4.2.2.tar.xz|https://ftpmirror.gnu.org/gnu/mpfr/mpfr-4.2.2.tar.xz'
      b67ba0383ef7e8a8563734e2e889ef5ec3c3b898a01d00fa0a6869ad81c6ce01)
# NVENC's API 12.2 needs NVIDIA driver 550 or newer; 13.0 would need 570.
nvcodec=(nv-codec-headers 12.2.72.0
         https://github.com/FFmpeg/nv-codec-headers/releases/download/n12.2.72.0/nv-codec-headers-12.2.72.0.tar.gz
         c295a2ba8a06434d4bdc5c2208f8a825285210d71d91d572329b2c51fd0d4d03)
amf=(AMF-headers 1.5.3
     https://github.com/GPUOpen-LibrariesAndSDKs/AMF/releases/download/v1.5.3/AMF-headers-v1.5.3.tar.gz
     0f521ad98041f8001147cded4a660127f18b1c27a801a5cd691bda1fa48381be)
svtav1=(SVT-AV1 4.3.0 https://gitlab.com/AOMediaCodec/SVT-AV1/-/archive/v4.3.0/SVT-AV1-v4.3.0.tar.gz
        95ce8fc2381ba707e65ac8b9b2e165915bfbe9cd4d2f7b0f58d64ce31bd98f6d)
ffmpeg=(ffmpeg 9.1 https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz
        1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433)

mkdir -p "$prefix" "$work/downloads"
export PKG_CONFIG_LIBDIR=$prefix/lib/pkgconfig PKG_CONFIG_PATH=
toolchain=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/mingw/toolchain.cmake"
           -DMJ_MINGW_PREFIX="$prefix" -DCMAKE_BUILD_TYPE=Release
           -DCMAKE_INSTALL_PREFIX="$prefix" -DBUILD_SHARED_LIBS=OFF)

# unpack <array name>: downloads and checks the archive, unpacks it into a fresh $work/<name>
# and changes into it. Returns 1 if the library is already installed.
unpack() {
    local -n lib=$1
    stamp=$prefix/.stamps/${lib[0]}-${lib[1]}
    if [[ -e $stamp ]]; then
        echo "== ${lib[0]} ${lib[1]}: installed"
        return 1
    fi
    echo "== ${lib[0]} ${lib[1]}"
    local archive=$work/downloads/${lib[2]##*/}
    if [[ ! -e $archive ]]; then
        local url urls
        IFS='|' read -ra urls <<< "${lib[2]}"
        for url in "${urls[@]}"; do
            curl -fL --retry 3 -o "$archive.part" "$url" && break
        done
        mv "$archive.part" "$archive"
    fi
    echo "${lib[3]}  $archive" | sha256sum -c --quiet
    rm -rf "${work:?}/${lib[0]}"
    mkdir -p "$work/${lib[0]}"
    tar -xf "$archive" -C "$work/${lib[0]}" --strip-components=1
    cd "$work/${lib[0]}"
}
done_with() {
    mkdir -p "$prefix/.stamps"
    touch "$stamp"
    cd "$work"
    rm -rf "${work:?}/$1"
}

if unpack sdl3; then
    cmake -S . -B build "${toolchain[@]}" -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF
    cmake --build build -j "$jobs"
    cmake --install build
    done_with SDL3
fi

# GMP with its assembly, for every x86-64 CPU (--enable-fat picks at run time). GMP 6.3's
# configure tests are not valid C23, GCC's default since 15.
if unpack gmp; then
    ./configure --build="$build" --host=$host --prefix="$prefix" --enable-static --disable-shared \
        --enable-fat CC="$host-gcc -std=gnu17" CC_FOR_BUILD="gcc -std=gnu17"
    make -j"$jobs"
    make install
    done_with gmp
fi

if unpack mpfr; then
    ./configure --build="$build" --host=$host --prefix="$prefix" --enable-static --disable-shared \
        --with-gmp="$prefix" CC="$host-gcc -std=gnu17"
    make -j"$jobs"
    make install
    done_with mpfr
fi

# Header-only: FFmpeg loads the NVIDIA and AMD drivers at run time, when they are there.
if unpack nvcodec; then
    make PREFIX="$prefix" install
    done_with nv-codec-headers
fi
if unpack amf; then
    mkdir -p "$prefix/include"
    cp -r AMF "$prefix/include/"
    done_with AMF-headers
fi

if unpack svtav1; then
    # Without LTO: its GIMPLE objects would make every link of mjrender a minute-long LTO run,
    # for an encoder whose hot loops are assembly and intrinsics anyway.
    cmake -S . -B build "${toolchain[@]}" -DBUILD_APPS=OFF -DBUILD_TESTING=OFF -DBUILD_DEC=OFF \
        -DSVT_AV1_LTO=OFF
    cmake --build build -j "$jobs"
    cmake --install build
    done_with SVT-AV1
fi

# Only what mjrender uses (src/video/libav.cpp): its encoders and containers, and FFmpeg's own
# mpeg4 encoder, which the tests use. Nothing GPL, no network, nothing found by chance.
if unpack ffmpeg; then
    ./configure --prefix="$prefix" --enable-cross-compile --target-os=mingw32 --arch=x86_64 \
        --cross-prefix=$host- --pkg-config=pkg-config --pkg-config-flags=--static \
        --extra-cflags="-I$prefix/include" --extra-ldflags="-L$prefix/lib" \
        --enable-static --disable-shared --disable-programs --disable-doc --disable-debug \
        --disable-network --disable-autodetect --disable-everything \
        --disable-avdevice --disable-avfilter --disable-swresample \
        --enable-w32threads --enable-mediafoundation --enable-ffnvcodec --enable-nvenc \
        --enable-amf --enable-libsvtav1 \
        --enable-encoder=mpeg4,libsvtav1,h264_mf,hevc_mf,av1_mf,h264_nvenc,hevc_nvenc,av1_nvenc,h264_amf,hevc_amf,av1_amf \
        --enable-muxer=mp4,mov,matroska,webm --enable-protocol=file
    make -j"$jobs"
    make install
    done_with ffmpeg
fi

echo "== done: $prefix"
