#!/usr/bin/env bash
# Smoke test of the Linux release, on llvmpipe and a virtual X server (xvfb-run picks a free
# display):
#   .github/scripts/linux-smoke.sh RELEASE_DIR OUT_DIR [REFERENCE_DIR]
# RELEASE_DIR is mj-linux-x86_64/ from the tarball. mjrender renders a 2D, a 3D and a deep view,
# compared with REFERENCE_DIR's if given (the Arch job's, as for windows-smoke); mjmesh writes
# a small mesh; mjstate reads a render's view back and lists the examples; mj runs for 15 s
# and leaves a screenshot in OUT_DIR. Needs xvfb-run, xwd, ImageMagick, python3 and Mesa.
set -euo pipefail
bin=$(realpath "$1")/bin
repo=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$2"
out=$(realpath "$2")
references=${3:+$(realpath "$3")}
export LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe
cd "$out"

"$bin/mjrender" --size 320x180 --ss 1 --out-dir "$out" "$repo/states/mandelbrot.json" \
    "$repo/states/jan_default.json" "$repo/bench/2d_deep_spiral_1e-50.json"
if [[ -n $references ]]; then
    python3 "$repo/.github/scripts/compare_images.py" "$references" "$out" \
        mandelbrot.png jan_default.png 2d_deep_spiral_1e-50.png
fi

"$bin/mjmesh" --resolution 48 -o "$out/jan_default.stl" "$repo/states/jan_default.json"
[[ -s jan_default.stl ]]
"$bin/mjstate" "$out/jan_default.png" | grep -q '"schema"'
"$bin/mjstate" --list | grep -qx deep_spiral

xvfb-run -a -s "-screen 0 1280x800x24" bash -c '
    "$1" "$2" > mj.log 2>&1 &
    pid=$!
    sleep 15
    xwd -root -silent > screen.xwd
    if ! kill -0 $pid 2> /dev/null; then
        wait $pid && status=0 || status=$?
        echo "mj exited by itself with status $status"; cat mj.log; exit 1
    fi
    kill $pid' bash "$bin/mj" "$repo/states/jan_default.json"
convert screen.xwd mj-screenshot.png
rm screen.xwd
cat mj.log
echo "Linux smoke test passed"
