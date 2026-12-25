#!/bin/bash
set -eu
cd "$(dirname "$0")"
g++ -O3 -DNDEBUG -std=c++17 -pthread stream-gv.cpp -o stream669 $(pkg-config --cflags --libs sdl2 libavformat libavcodec libavutil libswscale freetype2 x11 xext)
