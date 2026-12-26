#!/bin/sh
# sh driver/build.sh [test]   needs g++-mingw-w64-x86-64-posix
# -> dist/driver_goggles3.dll, or dist/test/ with the driver for fake_steamvr.exe
set -e
cd "$(dirname "$0")/.."
version=$(sed -n 's/.*"version": "\([^"]*\)".*/\1/p' package.json | head -1)
cxx="x86_64-w64-mingw32-g++-posix -std=c++17 -O2 -static -s -Wall -Wextra -Wno-unused-function -Wno-unknown-pragmas -Wno-cast-function-type -isystem driver/openvr"
libs="-ld3d11 -ldxgi -ldxguid -luuid -lws2_32 -lwinmm -lshell32 -lole32 -luser32"
if [ "$1" = test ]; then
  mkdir -p dist/test/goggles3/bin/win64 dist/test/goggles3/resources
  $cxx -shared -DVERSION="\"$version\"" -DTEST_IN_PROCESS -o dist/test/goggles3/bin/win64/driver_goggles3.dll driver/src/driver.cpp $libs
  $cxx -w -o dist/test/fake_steamvr.exe test/fake_steamvr.cpp $libs
else
  mkdir -p dist
  $cxx -shared -DVERSION="\"$version\"" -o dist/driver_goggles3.dll driver/src/driver.cpp $libs
fi
