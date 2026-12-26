#!/bin/sh
# Usage: dmg.sh Nib.app Nib.dmg   puts the app and a link to Applications on a disk image
set -eu
app=$1 dmg=$2
codesign --verify --deep --strict "$app"
dir=$(mktemp -d)
trap 'rm -r "$dir"' EXIT
mkdir "$dir/Nib"
cp -R "$app" "$dir/Nib/Nib.app"
ln -s /Applications "$dir/Nib/Applications"
for i in 1 2 3 4 5; do  # sometimes "Resource busy" on busy machines
    hdiutil create -quiet -volname Nib -srcfolder "$dir/Nib" -fs HFS+ -format UDZO -ov "$dmg" && exit 0
    sleep 5
done
exit 1
