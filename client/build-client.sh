#!/bin/sh
# Run on the ARM board, from the directory containing stream_client.cpp.
set -eu
output=${1:-stream_client}
g++ -O3 -DNDEBUG -std=c++17 -pthread stream_client.cpp -o "$output.next" \
    $(pkg-config --cflags --libs sdl2 libavformat libavcodec libavutil libswscale freetype2 x11 xext)
strip "$output.next"
mv -f "$output.next" "$output"
