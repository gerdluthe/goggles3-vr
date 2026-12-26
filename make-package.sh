#!/bin/sh
# sh make-package.sh   after build-pages.mjs and driver/build.sh -> dist/Goggles3-VR.zip
set -e
cd "$(dirname "$0")"
version=$(sed -n 's/.*"version": "\([^"]*\)".*/\1/p' package.json | head -1)
out=dist/Goggles3-VR; rm -rf $out dist/Goggles3-VR.zip; mkdir -p $out
cp -r package/. $out/
mkdir -p $out/goggles3/bin/win64
cp dist/driver_goggles3.dll $out/goggles3/bin/win64/; cp dist/index.html $out/goggles3/resources/; cp dist/Goggles3-3D-Test.html $out/
cp LICENSE $out/LICENSE.txt; cp driver/openvr/LICENSE $out/LICENSE-OpenVR.txt
sed -i "s/%VERSION%/$version/" $out/LIESMICH.txt
for f in $out/LIESMICH.txt $out/*.cmd $out/setup.ps1; do sed -i 's/\r$//; s/$/\r/' "$f"; done
(cd dist && zip -qr Goggles3-VR.zip Goggles3-VR)
echo "dist/Goggles3-VR.zip"
