#!/bin/bash
set -eu
cd "$(dirname "$0")"
mkdir -p runtime
export FPS_DIRECT_SCENE_MESH="$PWD/assets/park/industrial_district_refined.bfs"
export FPS_DIRECT_CHARACTER_ROOT="$PWD/assets/characters" FPS_DIRECT_RIFLE_DIR="$PWD/assets/rifle"
export FPS_DIRECT_LONG_MAP=1 FPS_LOCAL_WINDOWED=1 FPS_JEEP_PREFIX="$PWD/release/turn"
export FPS_SETTINGS_FILE="$PWD/runtime/local.ini" FPS_DIRECT_DMA_ALLOWED=0 FPS_BOARD_ASSIST=0
export QT_QPA_PLATFORM=xcb MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA
exec ./release/fps_host "$@"
