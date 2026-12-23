#!/usr/bin/env python3
"""Runs a command for GitHub Actions and shows what went wrong on the summary page, so nobody has to dig through the log.

Usage: ci.py TITLE command [argument...]
       ci.py --pictures FILE [FILE]   puts screenshots, made small, into the summary's notes
"""
import re, subprocess, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")


def note(kind, title, text):
    for i in range(0, min(len(text), 31500), 3500):  # GitHub cuts a note at 4 KB, and keeps ten of a kind per step
        print(f"::{kind} title={title} {i // 3500 + 1}::" + text[i:i + 3500].replace("%", "%25").replace("\r", "").replace("\n", "%0A"), flush=True)


if sys.argv[1] == "--pictures":
    import base64, io, os
    from PIL import Image
    for f, kind in zip(sys.argv[2:], ("notice", "warning")):
        f, _, part = f.partition("@")  # shot.png@x,y,w,h shows only that part, in full size
        if not os.path.exists(f):
            continue
        p = Image.open(f).convert("RGB")
        if part:
            x, y, w, h = map(int, part.split(","))
            p = p.crop((x, y, x + w, y + h))
        for size, colours in ((1, 128), (1, 48), (2, 48), (2, 32), (2, 16), (2, 8), (3, 16), (3, 8), (4, 8)):
            out = io.BytesIO()
            p.resize((p.width // size, p.height // size), Image.LANCZOS).quantize(colours, dither=Image.Dither.NONE).save(out, "PNG", optimize=True)
            if out.tell() < 23000:
                break
        note(kind, os.path.basename(f), base64.b64encode(out.getvalue()).decode())
    sys.exit(0)

title, command = sys.argv[1], sys.argv[2:]
p = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
lines = []
for line in p.stdout:
    print(line, end="", flush=True)
    lines.append(line)
code = p.wait()
if code:
    found = list(dict.fromkeys(l.strip() for l in lines if re.search(r"\berror\b|FAIL|TIMEOUT|step \d+:|UNHANDLED|CRASH", l)))
    note("error", title, f"exit code {code}\n" + ("\n".join(found)[:48000] if title == "Build" else "\n".join(found)[:20000] + "\n----\n" + "".join(lines)[-28000:]))
sys.exit(code)
