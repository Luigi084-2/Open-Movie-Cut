#!/bin/bash
# Runs the tests on a Mac of GitHub. usage: test.sh <build dir>
set -uo pipefail
here=$PWD
if ! command -v ffmpeg >/dev/null; then # the tests make their films with it
  python3 -m venv "$here/venv-ff" && "$here/venv-ff/bin/pip" install -q imageio-ffmpeg || exit 1
  mkdir -p "$here/tools-ff"
  ln -sf "$("$here/venv-ff/bin/python" -c 'import imageio_ffmpeg as f; print(f.get_ffmpeg_exe())')" "$here/tools-ff/ffmpeg"
  export PATH="$here/tools-ff:$PATH"
fi
ffmpeg -version | head -1; uname -m; sw_vers -productVersion
export QT_QPA_PLATFORM=offscreen
bad=
run() { # name, program: the end of a failed one is readable from the summary page
  "$2" -o "$1.txt,txt" -o -,txt || { bad="$bad $1"; report "$3" "$1" "$1.txt"; }
}
report() {
  local text; text=$(grep -A3 -E '^(FAIL!|QFATAL|Totals)' "$3" 2>/dev/null | head -60); [ -n "$text" ] || text="no result: $(tail -5 "$3" 2>/dev/null)"
  text=${text//'%'/'%25'}; text=${text//$'\n'/'%0A'}
  echo "::$1 title=Mac tests ($2, $(uname -m))::$text"
}
OMC_NO_GPU=1 run engine "$1/omc-tests" error
OMC_NO_GPU=1 run interface "$1/omc-ui-tests" error
must=$bad
# These Macs are virtual, and so is their graphics card: a failure is worth reading, no more.
run engine-on-metal "$1/omc-tests" warning
[ -z "$must" ]
