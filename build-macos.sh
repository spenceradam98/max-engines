#!/bin/bash
# Builds every MAX engine as a VST3 + AU and installs them into ~/Library/Audio/Plug-Ins.
#   ./build-macos.sh                 all 36 engines, this Mac's architecture
#   ./build-macos.sh --universal     Intel + Apple Silicon in one binary
#   ./build-macos.sh juno106 td3     only these engines (kinds are listed in README.md)
# Needs: Xcode or the Command Line Tools (xcode-select --install) and CMake 3.22+ (brew install cmake).
set -euo pipefail
cd "$(dirname "$0")"
UNIVERSAL=OFF
ENGINES=()
for a in "$@"; do
  if [ "$a" = "--universal" ]; then UNIVERSAL=ON; else ENGINES+=("$a"); fi
done
command -v cmake >/dev/null || { echo "CMake not found: brew install cmake"; exit 1; }
GEN=()
command -v ninja >/dev/null && GEN=(-G Ninja)
LIST=$(IFS=';'; echo "${ENGINES[*]:-}")
cmake -S . -B build "${GEN[@]}" -DCMAKE_BUILD_TYPE=Release -DMAX_UNIVERSAL=$UNIVERSAL -DMAX_ENGINES="$LIST"
cmake --build build --config Release --target max_all_plugins -j "$(sysctl -n hw.ncpu)"

VST3_DIR="$HOME/Library/Audio/Plug-Ins/VST3"
AU_DIR="$HOME/Library/Audio/Plug-Ins/Components"
mkdir -p "$VST3_DIR" "$AU_DIR"
n=0
while IFS= read -r -d '' b; do
  codesign --force --deep -s - "$b" >/dev/null 2>&1 || true   # ad-hoc signature so Logic / Live will load it
  case "$b" in
    *.vst3) rm -rf "$VST3_DIR/$(basename "$b")"; cp -R "$b" "$VST3_DIR/" ;;
    *.component) rm -rf "$AU_DIR/$(basename "$b")"; cp -R "$b" "$AU_DIR/" ;;
  esac
  n=$((n + 1))
done < <(find build -maxdepth 4 -path '*_artefacts/*' \( -name '*.vst3' -o -name '*.component' \) -print0)
# make Logic / GarageBand rescan the Audio Units
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true
echo "Installed $n plugin bundles into $VST3_DIR and $AU_DIR"
