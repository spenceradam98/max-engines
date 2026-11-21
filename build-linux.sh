#!/bin/bash
# Builds every MAX engine as a VST3 and installs them into ~/.vst3.   ./build-linux.sh [kinds...]
# Needs: cmake g++ pkg-config libasound2-dev libx11-dev libxrandr-dev libxcursor-dev libxinerama-dev libxext-dev
#        libxcomposite-dev libfreetype-dev libfontconfig1-dev libgl1-mesa-dev
set -euo pipefail
cd "$(dirname "$0")"
LIST=$(IFS=';'; echo "$*")
GEN=(); command -v ninja >/dev/null && GEN=(-G Ninja)
cmake -S . -B build "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release -DMAX_ENGINES="$LIST"
cmake --build build --target max_all_plugins -j "$(nproc)"
mkdir -p ~/.vst3
find build -maxdepth 4 -path '*_artefacts/*' -name '*.vst3' -exec cp -R {} ~/.vst3/ \;
echo "Installed into ~/.vst3"
