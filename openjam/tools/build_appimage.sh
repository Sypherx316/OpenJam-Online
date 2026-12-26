#!/bin/bash
# Pack the Linux build into OpenJam-Online-<version>-linux-x86_64.zip (AppImage + README). Run on Linux.
#
#   bash tools/build_appimage.sh <installed SDK> <appimage runtime> <output folder>
#
# Before this: build the game into build/ (see BUILD.md) and the Mod Manager with
# tools/build_manager.py. <appimage runtime> is a type 2 runtime file
# (https://github.com/AppImage/type2-runtime) or any existing AppImage.
set -euo pipefail
port="$(cd "$(dirname "$0")/.." && pwd)"
sdk="$1" runtime="$(readlink -f "$2")" out="$(mkdir -p "$3" && cd "$3" && pwd)"
version="${VERSION:-2.0}"
name="OpenJam-Online-$version-linux-x86_64"
manager="NBA JAM Mod Manager Online"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
dir="$work/AppDir" app="$work/AppDir/app"
mkdir -p "$app/controls" "$app/metadata"

cp "$port/build/nbajam_ofe" "$app/"
cp -L "$sdk"/lib/librex*.so "$sdk"/lib/libTracyClientrd.so "$sdk"/lib/libSDL3rd.so.0 "$app/"
# A library the port's own build made wins over the SDK's copy.
for lib in "$app"/*.so*; do
    built="$(find "$port/build" -name "$(basename "$lib")" -print -quit)"
    [ -z "$built" ] || cp -L "$built" "$lib"
done
cp "$port/out/manager/dist/$manager" "$app/"
cp "$port"/res/controls/*.png "$app/controls/"
cp "$port/res/gamecontrollerdb.txt" "$port/res/gamecontrollerdb.LICENSE.txt" "$app/"
cp "$port/metadata/achievements.toml" "$app/metadata/"
# INI_EXAMPLE: a copy with your server filled in, for the package you hand out.
cp "${INI_EXAMPLE:-$port/openjam_online.ini.example}" "$app/openjam_online.ini.example"

strip --strip-debug "$app/nbajam_ofe" "$app"/*.so*
# Required: without this the game closes a few seconds after starting (see BUILD.md).
python3 "$port/../tools/fixhdr.py" "$app/nbajam_ofe" "$app"/*.so*

glibc="$(objdump -T "$app/nbajam_ofe" "$app"/*.so* | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//' | sort -uV | tail -1)"
sed "s/@GLIBC@/$glibc/" "$port/res/linux/README.txt" > "$app/README.txt"

(cd "$app" && find . -type f ! -name SHA256SUMS.txt ! -name version.txt | sed 's#^\./##' | LC_ALL=C sort |
    xargs -d '\n' sha256sum > SHA256SUMS.txt)
sha256sum "$app/SHA256SUMS.txt" | cut -d' ' -f1 > "$app/version.txt"
cp "$port/res/linux/AppRun" "$port/res/linux/openjam.desktop" "$dir/"
cp "$port/res/linux/openjam.png" "$dir/openjam.png"
ln -s openjam.png "$dir/.DirIcon"
chmod +x "$dir/AppRun" "$app/nbajam_ofe" "$app/$manager"

# The runtime of an existing AppImage is everything before its squashfs: the end of its ELF sections.
size="$(python3 -c 'import struct,sys
d = open(sys.argv[1], "rb").read()
off, = struct.unpack_from("<Q", d, 0x28)
entry, count = struct.unpack_from("<HH", d, 0x3A)
print(off + entry * count)' "$runtime")"
head -c "$size" "$runtime" > "$work/$name.AppImage"
mksquashfs "$dir" "$work/fs.squashfs" -root-owned -noappend -comp zstd -b 131072 -quiet
cat "$work/fs.squashfs" >> "$work/$name.AppImage"
chmod +x "$work/$name.AppImage"

mkdir "$work/$name"
cp "$work/$name.AppImage" "$app/README.txt" "$work/$name/"
rm -f "$out/$name.zip"
python3 -c 'import os, sys, zipfile
root, name, target = sys.argv[1:4]
with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
    for f in sorted(os.listdir(os.path.join(root, name))):
        z.write(os.path.join(root, name, f), name + "/" + f)' "$work" "$name" "$out/$name.zip"
(cd "$out" && sha256sum "$name.zip" > "$name.zip.sha256")
echo "glibc needed: $glibc"
ls -l "$out/$name.zip"
