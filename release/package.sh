#!/bin/sh
# Makes the zip for a release. Usage: release/package.sh 0.1.0
set -e
cd "$(dirname "$0")/.."
version=${1:?version required}
./src/build.sh
out=$(mktemp -d)
mkdir "$out/Sidelight"
cp Sidelight.exe LICENSE release/*.txt release/unregister.bat "$out/Sidelight/"
mv "$out/Sidelight/LICENSE" "$out/Sidelight/LICENSE.txt"
rm -f "Sidelight-$version.zip"
(cd "$out" && zip -qr - Sidelight) > "Sidelight-$version.zip"
echo "Sidelight-$version.zip"
