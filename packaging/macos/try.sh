#!/bin/bash
# Installs the disk image as a user would, then uses and updates the program.
# usage: try.sh <disk image> <omc-tests>
set -euo pipefail
dmg=$(cd "$(dirname "$1")" && pwd)/$(basename "$1"); tests=$2
export PATH="$PWD/tools-ff:$PATH" # made by test.sh
tmp=$(mktemp -d); app=/Applications/Open-Movie-Cut.app; exe=$app/Contents/MacOS/open-movie-cut
stop() { echo "::error title=Installed program ($(uname -m))::$1"; exit 1; }
hdiutil attach -quiet -nobrowse -readonly -mountpoint "$tmp/disk" "$dmg"
[ -L "$tmp/disk/Applications" ] || stop "no shortcut to the applications"
ditto "$tmp/disk/Open-Movie-Cut.app" "$app"; hdiutil detach -quiet "$tmp/disk"
export -n QT_PLUGIN_PATH QT_ROOT_DIR DYLD_LIBRARY_PATH DYLD_FRAMEWORK_PATH 2>/dev/null || true
"$exe" --version || stop "it does not start"
[ -e "$app/Contents/Resources/models/flownet.bin" ] || stop "no network for the generated pictures"
sed "s|@|$PWD/tests/data/speaker.step|" > "$tmp/try.omc" <<'J'
{"format":"open-movie-cut","version":3,"width":320,"height":180,"fpsNum":25,"fpsDen":1,"media":[{"id":"m","kind":"model","path":"@"}],"tracks":[{"name":"V2","video":true,"clips":[{"type":"media","media":"m","start":0,"length":5,"in":0,"object":{}}]},{"name":"V1","video":true,"clips":[{"type":"title","start":0,"length":25,"in":0,"text":"Hello"}]}]}
J
OMC_NO_GPU=1 "$exe" "$tmp/try.omc" --export "$tmp/try.mp4" && [ -s "$tmp/try.mp4" ] || stop "it cannot export"
"$exe" "$tmp/try.omc" --export "$tmp/metal.mp4" && [ -s "$tmp/metal.mp4" ] || echo "::warning title=Metal ($(uname -m))::the export failed on the virtual graphics card"
# Opened from the Finder, then updated while it runs, and started again.
OMC_NO_UPDATE=1 "$exe" & old=$!
sleep 10; kill -0 $old 2>/dev/null || stop "the window did not stay open"
OMC_TEST_DMG=$dmg OMC_TEST_APP=$app QT_QPA_PLATFORM=offscreen "$tests" macUpdate || stop "the update failed"
kill $old; wait $old 2>/dev/null || true
open "$app" --args; sleep 10
pgrep -f "$exe" >/dev/null || stop "the new version does not start"
pkill -f "$exe" || true
echo "Installed, exported, updated while open, then started again."
