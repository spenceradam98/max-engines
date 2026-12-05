#!/bin/bash
# Packs the built plugins into dist/MAX-Engines-<version>-macOS.dmg: an installer (.pkg) that puts the 36 VST3s in
# /Library/Audio/Plug-Ins/VST3 and the 36 Audio Units in /Library/Audio/Plug-Ins/Components, plus a read-me.
#   packaging/macos/make_dmg.sh [version]      (run from the repository root after the build)
set -euo pipefail
VERSION="${1:-}"
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"
# not a version tag (a run by hand on a branch): use the project version from CMakeLists.txt
[[ "$VERSION" =~ ^[0-9] ]] || VERSION="$(sed -nE 's/^project\(MaxEngines VERSION ([0-9.]+).*/\1/p' CMakeLists.txt)"
WORK="$(mktemp -d)"
mkdir -p "$WORK/vst3/Library/Audio/Plug-Ins/VST3" "$WORK/au/Library/Audio/Plug-Ins/Components" "$WORK/scripts" "$WORK/pkgs" "$WORK/dmg" dist

nv=0; na=0
while IFS= read -r -d '' b; do
  codesign --force --deep --timestamp=none -s - "$b"   # ad-hoc: Apple Silicon refuses unsigned code
  case "$b" in
    *.vst3) cp -R "$b" "$WORK/vst3/Library/Audio/Plug-Ins/VST3/"; nv=$((nv + 1)) ;;
    *.component) cp -R "$b" "$WORK/au/Library/Audio/Plug-Ins/Components/"; na=$((na + 1)) ;;
  esac
done < <(find build -maxdepth 4 -path '*_artefacts/*' \( -name '*.vst3' -o -name '*.component' \) -print0)
echo "VST3: $nv  AU: $na"
[ "$nv" -gt 0 ] || { echo "no plugins built"; exit 1; }

cat > "$WORK/scripts/postinstall" <<'POST'
#!/bin/bash
# make Logic / GarageBand pick up the new Audio Units
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true
exit 0
POST
chmod +x "$WORK/scripts/postinstall"

pkgbuild --root "$WORK/vst3" --identifier com.maxaudio.engines.vst3 --version "$VERSION" --install-location / "$WORK/pkgs/vst3.pkg"
pkgbuild --root "$WORK/au" --identifier com.maxaudio.engines.au --version "$VERSION" --install-location / \
  --scripts "$WORK/scripts" "$WORK/pkgs/au.pkg"

cat > "$WORK/distribution.xml" <<DIST
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
  <title>MAX Engines $VERSION</title>
  <os-version min="11.0"/>
  <options customize="allow" require-scripts="false" hostArchitectures="x86_64,arm64"/>
  <domains enable_localSystem="true"/>
  <choices-outline>
    <line choice="vst3"/>
    <line choice="au"/>
  </choices-outline>
  <choice id="vst3" title="VST3 plugins ($nv)" description="For Ableton Live, Bitwig, Reaper, Cubase, Studio One, FL Studio..."><pkg-ref id="com.maxaudio.engines.vst3"/></choice>
  <choice id="au" title="Audio Units ($na)" description="For Logic Pro, GarageBand and MainStage."><pkg-ref id="com.maxaudio.engines.au"/></choice>
  <pkg-ref id="com.maxaudio.engines.vst3">vst3.pkg</pkg-ref>
  <pkg-ref id="com.maxaudio.engines.au">au.pkg</pkg-ref>
</installer-gui-script>
DIST
productbuild --distribution "$WORK/distribution.xml" --package-path "$WORK/pkgs" "$WORK/dmg/Install MAX Engines.pkg"

cp packaging/macos/READ_ME_FIRST.txt "$WORK/dmg/READ ME FIRST.txt"
cp packaging/macos/uninstall.command "$WORK/dmg/Uninstall MAX Engines.command"
chmod +x "$WORK/dmg/Uninstall MAX Engines.command"
OUT="dist/MAX-Engines-$VERSION-macOS.dmg"
rm -f "$OUT"
hdiutil create -volname "MAX Engines $VERSION" -srcfolder "$WORK/dmg" -fs HFS+ -format UDZO -ov "$OUT"
echo "Made $OUT"
