#!/usr/bin/env bash
# Run with xvfb-run on a fresh Ubuntu runtime, without Qt development packages.
set -euo pipefail
dir=$(mktemp -d)
pid=
cleanup() {
    if [[ -n $pid ]]; then kill "$pid" 2>/dev/null || true; fi
    rm -rf -- "$dir"
}
trap cleanup EXIT
export HOME="$dir" XDG_RUNTIME_DIR="$dir" QT_QPA_PLATFORM=xcb
unzip -q "$1" -d "$dir"
cmp /usr/bin/zml "$dir/zml-linux-x64/zml"
cmp /usr/bin/SandboxAgent.jar "$dir/zml-linux-x64/SandboxAgent.jar"
for exe in /usr/bin/zml "$dir/zml-linux-x64/zml"; do
    "$exe" &
    pid=$!
    window=$(timeout 25s xdotool search --sync --all --onlyvisible --pid "$pid" --name '.*' | head -n 1)
    xdotool getwindowgeometry "$window"
    sleep 2
    kill -0 "$pid"
    echo "Opened window with $exe"
    kill "$pid"
    wait "$pid" || [[ $? == 143 ]]
    pid=
done
