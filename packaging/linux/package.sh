#!/bin/bash
# Builds one self-contained tree in /opt, then a .deb and a .rpm from it.
# usage: package.sh <build dir> <ffmpeg dir> <output dir> <opencascade dir> <ncnn dir>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd)
build=$(realpath "$1"); ff=$(realpath "$2"); mkdir -p "$3"; out=$(realpath "$3"); occt=$(realpath "$4"); nc=$(realpath "$5")
ver=$(sed -n 's/^project(open-movie-cut VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
tree=$work/tree; app=$tree/opt/open-movie-cut
mkdir -p "$app"/{bin,lib,plugins,translations,doc,models}
cp "$root"/third_party/rife/* "$app/models/"; cp "$root/third_party/ncnn/LICENSE.txt" "$app/doc/ncnn-LICENSE.txt"
cp "$root/third_party/ufbx/LICENSE" "$app/doc/ufbx-LICENSE.txt"; cp "$root/third_party/cgltf/LICENSE" "$app/doc/cgltf-LICENSE.txt"

install -m755 "$build/open-movie-cut" "$app/bin/"
strip "$app/bin/open-movie-cut"
printf '[Paths]\nPrefix=..\nPlugins=plugins\nTranslations=translations\n' > "$app/bin/qt.conf"
qtplugins=$(qmake6 -query QT_INSTALL_PLUGINS)
for p in platforms/libqxcb.so platforms/libqoffscreen.so xcbglintegrations imageformats iconengines/libqsvgicon.so \
         platformthemes/libqxdgdesktopportal.so platforminputcontexts tls; do
  [ -e "$qtplugins/$p" ] && mkdir -p "$app/plugins/$(dirname "$p")" && cp -rL "$qtplugins/$p" "$app/plugins/$(dirname "$p")/"
done
cp "$(qmake6 -query QT_INSTALL_TRANSLATIONS)"/qtbase_fr.qm "$app/translations/" 2>/dev/null || echo "note: Qt's French translation not found"
cp "$root/LICENSE" "$root/THIRD_PARTY.md" "$app/doc/"; cp "$ff/LICENSE.txt" "$app/doc/FFmpeg-LICENSE.txt"; cp "$occt/licenses/LICENSE_LGPL_21.txt" "$app/doc/OpenCASCADE-LICENSE.txt"

# Libraries every desktop has, or that must match the system's driver, stay out.
system='^(ld-linux.*|lib(c|m|dl|rt|pthread|resolv|mvec|util|gcc_s|stdc\+\+|GL|EGL|GLX|OpenGL|GLdispatch|drm|gbm|va.*|vulkan|X11|X11-xcb|Xext|Xau|Xdmcp|Xrender|xcb|xcb-(dri[23]|glx|randr|render|shape|shm|sync|xfixes|xkb|present)|xkbcommon|xkbcommon-x11|fontconfig|freetype|expat|z|dbus-1|glib-2\.0|gthread-2\.0|gobject-2\.0|gio-2\.0|gssapi_krb5|SM|ICE|uuid|systemd|udev|wayland-client|zstd|lzma|ffi|png16|harfbuzz|graphite2|brotli(common|dec)))\.so'
declare -A needed=()
# Loaded by name at run time; must come from the same OpenSSL as libcrypto.
cp -L "$(ldconfig -p | awk '$1=="libssl.so.3" && /x86-64/ {print $NF; exit}')" "$app/lib/"
queue=$(find "$app" -type f \( -name '*.so*' -o -path '*/bin/open-movie-cut' \))
while [ -n "$queue" ]; do
  next=
  for f in $queue; do
    while read -r lib; do
      if [[ $lib =~ $system ]]; then needed[$lib]=1; continue; fi
      [ -e "$app/lib/$lib" ] && continue
      if [ -e "$ff/lib/$lib" ]; then src=$ff/lib/$lib
      elif [ -e "$occt/lib/$lib" ]; then src=$occt/lib/$lib
      elif [ -e "$nc/lib/$lib" ]; then src=$nc/lib/$lib
      else src=$(ldconfig -p | awk -v l="$lib" '$1==l && /x86-64/ {print $NF; exit}'); fi
      [ -n "$src" ] || src=$(find /usr/lib/x86_64-linux-gnu -name "$lib" -print -quit) # private folders such as libproxy/
      [ -n "$src" ] || { echo "missing $lib (needed by $f)"; exit 1; }
      cp -L "$src" "$app/lib/$lib"; chmod 755 "$app/lib/$lib"
      next="$next $app/lib/$lib"
    done < <(readelf -d "$f" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
  done
  queue=$next
done
patchelf --force-rpath --set-rpath '$ORIGIN/../lib' "$app/bin/open-movie-cut"
for f in "$app"/lib/*.so*; do patchelf --force-rpath --set-rpath '$ORIGIN' "$f"; done
find "$app/plugins" -name '*.so' -exec patchelf --force-rpath --set-rpath '$ORIGIN/../../lib' {} +

install -Dm644 "$here/open-movie-cut.desktop" "$tree/usr/share/applications/open-movie-cut.desktop"
install -Dm644 "$here/open-movie-cut.xml" "$tree/usr/share/mime/packages/open-movie-cut.xml"
install -Dm644 "$root/resources/open-movie-cut.svg" "$tree/usr/share/icons/hicolor/scalable/apps/open-movie-cut.svg"
install -Dm644 "$here/open-movie-cut.png" "$tree/usr/share/icons/hicolor/256x256/apps/open-movie-cut.png"
mkdir -p "$tree/usr/bin"; ln -s /opt/open-movie-cut/bin/open-movie-cut "$tree/usr/bin/open-movie-cut"
size=$(du -sk "$tree" | cut -f1)

# --- deb (built on a copy, the rpm must not contain DEBIAN/)
deb=$work/deb; cp -a "$tree" "$deb"; mkdir -p "$deb/DEBIAN"
deps=$(for l in "${!needed[@]}"; do
  p=$(ldconfig -p | awk -v l="$l" '$1==l && /x86-64/ && $NF !~ "/local/" {print $NF; exit}')
  dpkg -S "*/$l" 2>/dev/null | grep -E 'x86_64-linux-gnu/[^/]*$' || dpkg -S "$p" 2>/dev/null || dpkg -S "$(realpath "$p")" 2>/dev/null || dpkg -S "/usr$p" 2>/dev/null || { echo "no package for $l" >&2; exit 1; }
done | cut -d: -f1 | sort -u | sed 's/^libc6$/libc6 (>= 2.39)/' | paste -sd, | sed 's/,/, /g')
cat > "$deb/DEBIAN/control" <<C
Package: open-movie-cut
Version: $ver
Architecture: amd64
Maintainer: Luigi Laplace <noreply@github.com>
Installed-Size: $size
Section: video
Priority: optional
Homepage: https://github.com/${OMC_REPO:-Luigi084-2/Open-Movie-Cut}
Depends: $deps
Recommends: pkexec, mesa-vulkan-drivers | vulkan-driver, mesa-va-drivers | va-driver
Description: Free video editor
 Multi-track timeline, titles, fades, Vulkan rendering and GPU encoding.
C
dpkg-deb --root-owner-group -Zxz --build "$deb" "$out/open-movie-cut_${ver}_amd64.deb"

# --- rpm
req=$(for l in "${!needed[@]}"; do [[ $l == ld-linux* ]] || echo "Requires: $l()(64bit)"; done | sort)
cat > "$work/omc.spec" <<S
Name: open-movie-cut
Version: $ver
Release: 1
Summary: Free video editor
License: GPL-3.0-or-later
URL: https://github.com/${OMC_REPO:-Luigi084-2/Open-Movie-Cut}
AutoReqProv: no
$req
Requires: glibc >= 2.39
Recommends: polkit, mesa-vulkan-drivers
%description
Multi-track timeline, titles, fades, Vulkan rendering and GPU encoding.
%global debug_package %{nil}
%global __os_install_post %{nil}
%define _build_id_links none
%install
mkdir -p %{buildroot}
cp -a $tree/. %{buildroot}/
%files
%defattr(-,root,root,-)
/opt/open-movie-cut
/usr/bin/open-movie-cut
/usr/share/applications/open-movie-cut.desktop
/usr/share/mime/packages/open-movie-cut.xml
/usr/share/icons/hicolor/scalable/apps/open-movie-cut.svg
/usr/share/icons/hicolor/256x256/apps/open-movie-cut.png
S
rpmbuild -bb --quiet --define "_topdir $work/rpm" --define "_binary_payload w6.xzdio" --target x86_64 "$work/omc.spec"
cp "$work"/rpm/RPMS/x86_64/*.rpm "$out/open-movie-cut-${ver}-1.x86_64.rpm"
ls -l "$out"
