#!/bin/sh
# Loads the driver in a stand-in for SteamVR under Wine: it must announce the headset, keep 60 Hz and end cleanly.
set -e
cd "$(dirname "$0")/../dist/test"
export WINEPREFIX="$PWD/wine" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
export XDG_RUNTIME_DIR="$PWD/run"; mkdir -p "$WINEPREFIX" "$XDG_RUNTIME_DIR"; chmod 700 "$XDG_RUNTIME_DIR"   # Wine 9 crashes without one
xvfb-run -a -s "-screen 0 1280x720x24" sh -c 'wineboot -i >/dev/null 2>&1 || true; timeout 60 wine fake_steamvr.exe goggles3 5; wineserver -k || true' | tee out.txt
grep -q "^Activate 0" out.txt && grep -q "^LOG goggles3: first picture" out.txt && grep -q "^clean exit" out.txt && ! grep -qE "ERROR|BAD" out.txt
awk '/^t=/{split($0,a,"presents/s ");n=a[2]+0;if(n>max)max=n}END{exit !(max>=55&&max<=62)}' out.txt
echo "test passed"
