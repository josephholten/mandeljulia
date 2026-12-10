#!/usr/bin/env bash
# Builds mj-linux-x86_64.AppImage: mj, with mjrender and mjmesh inside (packaging/linux/AppRun
# picks one), the licences, a desktop entry and an icon.
#
#   packaging/linux/build-appimage.sh [BUILD_DIR]     (default build/appimage)
#
# The AppImage runs on distributions with the glibc of the one it was built on or newer, so
# CI builds it in an ubuntu:22.04 container (glibc 2.35). Linked in: SDL3 (it loads X11,
# Wayland and libGL/libEGL itself at run time), libstdc++ and libgcc (so the system's newer
# ones stay free for Mesa's drivers), {fmt}. Bundled by linuxdeploy: MPFR (GMP, like libc, is
# on every system and on the AppImage exclude list). Without FFmpeg: Ubuntu's is built with
# GPL encoders, so mjrender writes PNG frames instead of --video.
#
# Needs the build dependencies of the README's Ubuntu 22.04 line, curl and file. linuxdeploy,
# appimagetool and the AppImage runtime are downloaded into BUILD_DIR/tools, pinned by hash;
# they run without FUSE (APPIMAGE_EXTRACT_AND_RUN), so containers work.
set -euo pipefail

repo=$(cd "$(dirname "$0")/../.." && pwd)
build=$(realpath -m "${1:-$repo/build/appimage}")
tools=$build/tools
appdir=$build/AppDir
output=$build/mj-linux-x86_64.AppImage

# name, URL, SHA-256
linuxdeploy=(linuxdeploy-x86_64.AppImage
    https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
    c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d)
appimagetool=(appimagetool-x86_64.AppImage
    https://github.com/AppImage/appimagetool/releases/download/1.9.1/appimagetool-x86_64.AppImage
    ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0)
runtime=(runtime-x86_64
    https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
    2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d)

# fetch <array name>: downloads the file into $tools once and checks its hash.
fetch() {
    local -n tool=$1
    local file=$tools/${tool[0]}
    if [[ ! -e $file ]]; then
        curl -fsSL --retry 3 -o "$file.part" "${tool[1]}"
        mv "$file.part" "$file"
    fi
    echo "${tool[2]}  $file" | sha256sum -c --quiet
    chmod +x "$file"
}
mkdir -p "$tools"
fetch linuxdeploy
fetch appimagetool
fetch runtime
export APPIMAGE_EXTRACT_AND_RUN=1

cmake -S "$repo" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DMJ_BUILD_TESTS=OFF -DMJ_SOURCE_SHADERS=OFF -DMJ_FFMPEG=OFF -DMJ_MPFR=ON \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DCMAKE_DISABLE_FIND_PACKAGE_fmt=ON \
    -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc"
cmake --build "$build"
rm -rf "$appdir"
DESTDIR=$appdir cmake --install "$build" --component app --strip

# linuxdeploy copies the libraries the programs need (except those every distribution has,
# by the AppImage exclude list) and points the programs' RPATH at them.
"$tools/${linuxdeploy[0]}" --appdir "$appdir" \
    --executable "$appdir/usr/bin/mj" --executable "$appdir/usr/bin/mjrender" \
    --executable "$appdir/usr/bin/mjmesh" --executable "$appdir/usr/bin/mjstate" \
    --desktop-file "$appdir/usr/share/applications/mj.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/mj.png" \
    --custom-apprun "$repo/packaging/linux/AppRun"

ARCH=x86_64 "$tools/${appimagetool[0]}" --no-appstream --runtime-file "$tools/${runtime[0]}" \
    "$appdir" "$output"
echo "$output"
