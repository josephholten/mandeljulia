#!/usr/bin/env bash
# Smoke test of the Linux release, on llvmpipe and a virtual X server (xvfb-run picks a free
# display):
#   .github/scripts/linux-smoke.sh RELEASE_DIR OUT_DIR [REFERENCE_DIR]
# RELEASE_DIR is mj-linux-x86_64/ from the tarball. mjrender renders a 2D, a 3D and a deep view,
# compared with REFERENCE_DIR's if given (the Arch job's, as for windows-smoke), and encodes a
# short AV1 video with SVT-AV1 (checked with ffprobe if there is one, else by its header); mjmesh
# writes a small mesh; mjstate reads a render's view back and lists the examples; mj runs for
# 15 s and leaves a screenshot in OUT_DIR. Needs xvfb-run, xwd, ImageMagick, python3 and Mesa.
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

# Without a GPU there is no H.264 encoder, which mjrender has to say rather than crash over.
video=(--path "$repo/paths/deep_zoom.path.json" --frames 0:6 --size 320x180 --ss 1)
"$bin/mjrender" "${video[@]}" --codec av1 --video "$out/smoke-av1.mkv"
if command -v ffprobe > /dev/null; then
    probe=$(ffprobe -v error -count_packets -show_entries stream=codec_name,width,height,nb_read_packets \
        -of csv=p=0 smoke-av1.mkv)
    echo "ffprobe: $probe"
    [[ $probe == av1,320,180,6 ]]
else
    [[ $(head -c 4 smoke-av1.mkv | od -An -tx1 | tr -d ' \n') == 1a45dfa3 ]] # EBML
    (($(stat -c %s smoke-av1.mkv) > 1000))
fi
"$bin/mjrender" "${video[@]}" --codec h264 --video "$out/smoke-h264.mp4" && status=0 || status=$?
if ((status > 1)); then
    echo "mjrender --codec h264 failed with status $status"
    exit 1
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
