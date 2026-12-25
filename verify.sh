#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
sha256sum --quiet -c SHA256SUMS
echo 'PASS: checksums'
for f in release/fps_host release/fps_server; do
  if ! test -x "$f"; then chmod u+x "$f"; fi
  if ldd "$f" | grep 'not found'; then exit 1; fi
done
python3 fpga/check.py
g++ -std=c++17 -fsyntax-only fpga/boardfine.cpp

mkdir -p runtime
FPS_SKIP_ENTRY=1 FPS_DIRECT_CAPTURE_DELAY_MS=8000 FPS_DIRECT_CAPTURE_PATH="$PWD/runtime/gameplay-$$.png" timeout 80 xvfb-run -a bash local.sh >runtime/render.log 2>&1
grep 'PRELOAD_FINISHED ready 3 of 3' runtime/render.log
shot="runtime/gameplay-$$.png"
test -s "$shot"
ffmpeg -v error -i "$shot" -frames:v 1 -vf scale=160:90 -pix_fmt gray -f rawvideo - | python3 -c '
import sys
b=sys.stdin.buffer.read()
if len(b)!=14400 or max(b)-min(b)<32 or sum(v>24 for v in b)<720:
    sys.exit("FAIL: empty or dark gameplay capture")
print("PASS: gameplay capture brightness check")'
mv -f "$shot" runtime/gameplay.png
xvfb-run -a python3 smoke.py
echo 'PASS: local render, duel startup and RTL replay'
