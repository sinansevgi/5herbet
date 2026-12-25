#!/usr/bin/env bash
# Release files from build/, into dist/. IDF environment active, after a build.
#   tools/package.sh VERSION
# full:   everything, for address 0x0; blanks the settings.
# update: the app alone, for address 0x10000; keeps settings and files.
set -euo pipefail
cd "$(dirname "$0")/.."
version="${1:?version}"
case "$version" in *[!A-Za-z0-9._-]*) echo "bad version: $version" >&2; exit 2 ;; esac
rm -rf dist
mkdir dist
out="$PWD/dist"
(cd build && python3 -m esptool --chip esp32p4 merge_bin -o "$out/5herbet-$version-full.bin" @flash_args)
cp build/5herbet.bin "dist/5herbet-$version-update.bin"
cp LICENSE THIRD-PARTY.md dist/
tar czf dist/LICENSES.tar.gz LICENSES assets/fonts/*.txt
(cd dist && sha256sum ./*.bin | sed 's# \./# #' > SHA256SUMS)
ls -l dist
