#!/usr/bin/env bash
# Builds the video libraries of the Linux release, all static, into a prefix that
# packaging/linux/build-release.sh links mjrender against (MJ_FFMPEG_PREFIX):
#   FFmpeg's avcodec, avformat and swscale, LGPL only, with SVT-AV1 (AV1 in software), VAAPI
#   (H.264, HEVC and AV1 on Intel and AMD GPUs, through Mesa's or Intel's driver) and NVENC;
#   libva and libdrm for VAAPI, and NVIDIA's nv-codec-headers.
# Nothing here is a shared library: the GPU drivers are loaded at run time, by libva
# (radeonsi_drv_video.so, iHD_drv_video.so, ... from the system's driver directory) and by
# FFmpeg (libcuda.so and libnvidia-encode.so), through glibc's dlopen.
#
#   packaging/linux/build-deps.sh [PREFIX]
#
# PREFIX defaults to $MJ_LINUX_DEPS, or build/linux-deps. Sources are downloaded once, checked
# against the hashes below, and kept in PREFIX-work; each finished library leaves a stamp, so an
# interrupted run resumes where it stopped. Changing a version or the options here means
# deleting the prefix (CI keys its cache on this file).
#
# Needs: gcc, cmake, meson, ninja, make, nasm, pkg-config, curl, python3 (meson), xz and bzip2.
# Uses all cores, or CMAKE_BUILD_PARALLEL_LEVEL of them.
set -euo pipefail

repo=$(cd "$(dirname "$0")/../.." && pwd)
prefix=$(realpath -m "${1:-${MJ_LINUX_DEPS:-$repo/build/linux-deps}}")
work=$prefix-work
jobs=${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}

# name, version, URL, SHA-256
libdrm=(libdrm 2.4.134 https://dri.freedesktop.org/libdrm/libdrm-2.4.134.tar.xz
        ac5e74d157830eb8bee44c6a6bf3ad49774ef0dd2a72bdad74a8f20308b52a95)
libva=(libva 2.24.1 https://github.com/intel/libva/releases/download/2.24.1/libva-2.24.1.tar.bz2
       eec6050b52876f229bd35e9df17cd31a06785e18e6f7990c445b584628483d67)
# NVENC's API 12.2 needs NVIDIA driver 550 or newer; 13.0 would need 570.
nvcodec=(nv-codec-headers 12.2.72.0
         https://github.com/FFmpeg/nv-codec-headers/releases/download/n12.2.72.0/nv-codec-headers-12.2.72.0.tar.gz
         c295a2ba8a06434d4bdc5c2208f8a825285210d71d91d572329b2c51fd0d4d03)
svtav1=(SVT-AV1 4.3.0 https://gitlab.com/AOMediaCodec/SVT-AV1/-/archive/v4.3.0/SVT-AV1-v4.3.0.tar.gz
        95ce8fc2381ba707e65ac8b9b2e165915bfbe9cd4d2f7b0f58d64ce31bd98f6d)
ffmpeg=(ffmpeg 9.1 https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz
        1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433)

# Where libva looks for the VA drivers unless LIBVA_DRIVERS_PATH says otherwise, in this order:
# Debian and Ubuntu, Fedora and openSUSE (before /usr/lib/dri, which holds their 32-bit
# drivers), Arch and Void, Gentoo, NixOS. A directory without the driver is skipped.
va_drivers=/usr/lib/x86_64-linux-gnu/dri:/usr/lib64/dri:/usr/lib/dri:/usr/lib64/va/drivers:/run/opengl-driver/lib/dri

mkdir -p "$prefix" "$work/downloads"
export PKG_CONFIG_LIBDIR=$prefix/lib/pkgconfig PKG_CONFIG_PATH=
meson_options=(--prefix="$prefix" --libdir=lib --buildtype=release -Ddefault_library=static
               -Db_staticpic=true)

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
        curl -fL --retry 3 -o "$archive.part" "${lib[2]}"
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

# Only the core library, which libva's DRM backend uses to name the kernel driver.
if unpack libdrm; then
    meson setup build "${meson_options[@]}" -Dintel=disabled -Dradeon=disabled \
        -Damdgpu=disabled -Dnouveau=disabled -Dvmwgfx=disabled -Domap=disabled \
        -Dexynos=disabled -Dfreedreno=disabled -Dtegra=disabled -Dvc4=disabled \
        -Detnaviv=disabled -Dcairo-tests=disabled -Dman-pages=disabled -Dvalgrind=disabled \
        -Dtests=false -Dinstall-test-programs=false -Dudev=false
    ninja -C build -j "$jobs" install
    done_with libdrm
fi

# DRM only (render nodes; no X11 or Wayland, which encoding does not need). The patch makes the
# libraries static, and lets libva open drivers built against a newer libva too, as a rolling
# distribution's soon are. The configuration file stays the system's /etc/libva.conf.
if unpack libva; then
    patch -p1 < "$repo/packaging/linux/libva.patch"
    meson setup build "${meson_options[@]}" --sysconfdir=/etc -Ddriverdir="$va_drivers" \
        -Dwith_x11=no -Dwith_glx=no -Dwith_wayland=no -Dwith_win32=no -Denable_docs=false
    ninja -C build -j "$jobs" install
    done_with libva
fi

# Header-only: FFmpeg loads the NVIDIA driver at run time, when it is there.
if unpack nvcodec; then
    make PREFIX="$prefix" install
    done_with nv-codec-headers
fi

if unpack svtav1; then
    # Without LTO: its GIMPLE objects would make every link of mjrender a minute-long LTO run,
    # for an encoder whose hot loops are assembly and intrinsics anyway.
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
        -DBUILD_APPS=OFF -DBUILD_TESTING=OFF -DBUILD_DEC=OFF -DSVT_AV1_LTO=OFF
    cmake --build build -j "$jobs"
    cmake --install build
    done_with SVT-AV1
fi

# Only what mjrender uses (src/video/libav.cpp): its encoders and containers, and FFmpeg's own
# mpeg4 encoder, which the tests use. Nothing GPL, no network, nothing found by chance.
# configure links libatomic whenever there is one, though x86-64 needs it for nothing; that
# would make it a shared library of mjrender's. Tried second, it is left out.
if unpack ffmpeg; then
    sed -i 's/for LATOMIC in "-latomic" ""; do/for LATOMIC in "" "-latomic"; do/' configure
    grep -q 'for LATOMIC in "" "-latomic"; do' configure
    ./configure --prefix="$prefix" --pkg-config=pkg-config --pkg-config-flags=--static \
        --extra-cflags="-I$prefix/include" --extra-ldflags="-L$prefix/lib" \
        --enable-static --disable-shared --enable-pic --disable-programs --disable-doc \
        --disable-debug --disable-network --disable-autodetect --disable-everything \
        --disable-avdevice --disable-avfilter --disable-swresample \
        --enable-pthreads --enable-vaapi --enable-libdrm --enable-ffnvcodec --enable-nvenc \
        --enable-libsvtav1 \
        --enable-encoder=mpeg4,libsvtav1,h264_vaapi,hevc_vaapi,av1_vaapi,h264_nvenc,hevc_nvenc,av1_nvenc \
        --enable-muxer=mp4,mov,matroska,webm --enable-protocol=file
    make -j"$jobs"
    make install
    done_with ffmpeg
fi

echo "== done: $prefix"
