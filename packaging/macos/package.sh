#!/bin/bash
# Makes Open-Movie-Cut.app complete, then a disk image from it.
# usage: package.sh <build dir> <ffmpeg dir> <output dir> <opencascade dir> <moltenvk dir>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
full() { (cd "$1" && pwd); }
build=$(full "$1"); ff=$(full "$2"); mkdir -p "$3"; out=$(full "$3"); occt=$(full "$4"); mvk=$(full "$5")
ver=$(sed -n 's/^project(open-movie-cut VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
stage=$work/stage; app=$stage/Open-Movie-Cut.app; res=$app/Contents/Resources
mkdir -p "$stage"; ditto "$build/open-movie-cut.app" "$app"
mkdir -p "$app/Contents/Frameworks" "$res"/{models,translations,licenses,en.lproj}

# Qt and its plugins, FFmpeg, OpenCASCADE: found from the paths written in the program.
macdeployqt "$app" -always-overwrite -libpath="$ff/lib" -libpath="$occt/lib"
cp "$mvk/lib/libMoltenVK.dylib" "$app/Contents/Frameworks/" # loaded by name

cp "$root"/third_party/rife/* "$res/models/"
cp "$(qmake -query QT_INSTALL_TRANSLATIONS)/qtbase_fr.qm" "$res/translations/"
cp -R "$here/fr.lproj" "$res/"
cp "$root/LICENSE" "$root/THIRD_PARTY.md" "$res/licenses/"
cp "$occt/licenses/LICENSE_LGPL_21.txt" "$res/licenses/OpenCASCADE-LICENSE.txt"
cp "$mvk/LICENSE" "$res/licenses/MoltenVK-LICENSE.txt"
cp "$root/third_party/ncnn/LICENSE.txt" "$res/licenses/ncnn-LICENSE.txt"
cp "$root/third_party/ufbx/LICENSE" "$res/licenses/ufbx-LICENSE.txt"; cp "$root/third_party/cgltf/LICENSE" "$res/licenses/cgltf-LICENSE.txt"

# Nothing may look into the folders of the computer that built it.
exe=$app/Contents/MacOS/open-movie-cut
strip -x "$exe"
rpaths() { otool -arch arm64 -l "$1" | awk '/LC_RPATH/ {r=1} r && $1=="path" {print $2; r=0}' | sort -u; }
find "$app/Contents" -type f \( -name '*.dylib' -o -path '*.framework/Versions/*/Qt*' -o -path "$exe" \) -print0 | while IFS= read -r -d '' f; do
  for r in $(rpaths "$f"); do case $r in /*) install_name_tool -delete_rpath "$r" "$f";; esac; done
done
[[ $'\n'$(rpaths "$exe")$'\n' == *$'\n@executable_path/../Frameworks\n'* ]] || install_name_tool -add_rpath '@executable_path/../Frameworks' "$exe"

# Sealed from the inside out. Without an identity ("-") the seal only proves that
# nothing changed: macOS asks the user to agree at the first start.
seal() { codesign --force --timestamp=none --sign "${OMC_MAC_IDENTITY:--}" "$@"; }
find "$app/Contents/Frameworks" "$app/Contents/PlugIns" -name '*.dylib' -type f -print0 | while IFS= read -r -d '' f; do seal "$f"; done
for f in "$app"/Contents/Frameworks/*.framework; do seal "$f"; done
seal "$app"
codesign --verify --deep --strict "$app"
python3 "$root/tools/macho.py" check "$app"

ln -s /Applications "$stage/Applications"
dmg=$out/Open-Movie-Cut-$ver-macos-universal.dmg
for try in 1 2 3 4 5; do # the system sometimes keeps the new disk busy
  hdiutil create -quiet -volname "Open-Movie-Cut" -srcfolder "$stage" -fs HFS+ -format UDZO -ov "$dmg" && break
  [ $try = 5 ] && exit 1; sleep 10
done
ls -l "$out"
