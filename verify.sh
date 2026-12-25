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
FPS_DIRECT_CAPTURE_PATH="$PWD/runtime/render.png" timeout 80 xvfb-run -a bash local.sh >runtime/render.log 2>&1
grep 'PRELOAD_FINISHED ready 3 of 3' runtime/render.log
test -s runtime/render.png
xvfb-run -a python3 smoke.py
echo 'PASS: local render, duel startup and RTL replay'
