#!/bin/sh
# Installs mj's build dependencies on Debian and Ubuntu (CI's distribution jobs and the Linux
# release build), plus any packages given as arguments. Packages a release does not offer are
# skipped; cmake/Dependencies.cmake downloads what is then missing (SDL3 and yyjson
# everywhere, doctest on Ubuntu 22.04 for being too old).
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
want="build-essential cmake ninja-build pkg-config ca-certificates git ccache
  libegl-dev libgl-dev libegl1 libegl-mesa0 libgl1-mesa-dri
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxfixes-dev
  libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev
  libsdl3-dev libyyjson-dev doctest-dev libstb-dev libfmt-dev libtl-expected-dev
  libmpfr-dev libgmp-dev libavcodec-dev libavformat-dev libavutil-dev libswscale-dev
  glslang-tools $*"
have=""
for p in $want; do
    if apt-cache show "$p" > /dev/null 2>&1; then have="$have $p"; else echo "not offered: $p"; fi
done
apt-get install -y -q --no-install-recommends $have > /dev/null
