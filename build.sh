#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
dir="${BUILD_DIR:-$HOME/.cache/si2027-build}"
cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE=Release
cmake --build "$dir" -j "${JOBS:-4}"
ctest --test-dir "$dir" --output-on-failure
cmake --install "$dir" --prefix "$PWD"
