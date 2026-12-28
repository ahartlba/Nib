#!/bin/sh
# Packs a built Nib folder for Linux: appimage.sh build/Nib output-folder. Needs mksquashfs and curl.
set -eu
from=$1 out=$2 here=$(cd "$(dirname "$0")/.." && pwd)
# The small program at the start of every AppImage, which mounts the rest of the file
runtime=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
sum=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"
cp -R "$from" "$work/Nib"
strip "$work/Nib/Nib" "$work/Nib/bin/nib"
tar -C "$work" --owner=0 --group=0 -czf "$out/Nib.tar.gz" Nib
cp "$here/src/linux/dev.nib.editor.desktop" "$here/src/linux/dev.nib.editor.png" "$work/Nib/"
ln -s Nib "$work/Nib/AppRun"
ln -s dev.nib.editor.png "$work/Nib/.DirIcon"
curl -fsSL --retry 3 -o "$work/runtime" "$runtime"
echo "$sum  $work/runtime" | sha256sum -c - >/dev/null
mksquashfs "$work/Nib" "$work/files" -root-owned -noappend -comp zstd -quiet >/dev/null
cat "$work/runtime" "$work/files" > "$out/Nib.AppImage"
chmod +x "$out/Nib.AppImage"
ls -l "$out"
