#!/usr/bin/env python3
"""Helps the release pipeline. The version is the one in CMakeLists.txt, the notes are its part of CHANGELOG.md.

Usage: release.py version       prints the version
       release.py check [TAG]   fails unless the changelog is ready, and the tag fits if there is one
       release.py notes         prints the text of the release
"""
import pathlib, re, sys

root = pathlib.Path(__file__).resolve().parent.parent
sys.stdout.reconfigure(encoding="utf-8")
version = re.search(r"project\(Nib VERSION (\d+\.\d+\.\d+)", (root / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)
parts = re.split(r"^## +(.*)$", (root / "CHANGELOG.md").read_text(encoding="utf-8"), flags=re.M)
title, text = next(((t, b.strip()) for t, b in zip(parts[1::2], parts[2::2]) if t.split()[0] == version), ("", ""))

INSTALL = f"""
## Install

**macOS 14 or later** (Apple silicon and Intel): open `Nib-{version}-mac.dmg` and drag Nib to Applications. Nib is not notarized by Apple, so macOS refuses to open it the first time. Then go to System Settings › Privacy & Security and choose "Open Anyway".

**Windows 10 version 1809 or later** (64-bit): unpack `Nib-{version}-windows.zip` and start `Nib.exe`; keep the `resources` folder next to it. It is not signed, so Windows may ask first: choose "More info", then "Run anyway".

**Linux** (x86-64, with glibc 2.35 or later, such as Ubuntu 22.04, Debian 12 or Fedora 36): make `Nib-{version}-linux-x86_64.AppImage` executable and start it. Or unpack the `.tar.gz` and start `Nib/Nib`.

`SHA256SUMS.txt` has the checksums. The symbols are only for reading crash reports."""

command = sys.argv[1] if len(sys.argv) > 1 else ""
if command == "version":
    print(version)
elif command == "check":
    tag = sys.argv[2] if len(sys.argv) > 2 else ""
    if tag and tag != "v" + version:
        sys.exit(f"The tag is {tag}, but CMakeLists.txt says {version}.")
    if not text:
        sys.exit(f"CHANGELOG.md has nothing about {version}.")
    if tag and "not released" in title:
        sys.exit(f'CHANGELOG.md still says "{title}".')
    print(f"Nib {version} is ready")
elif command == "notes":
    print(text + "\n" + INSTALL)
else:
    sys.exit(__doc__)
