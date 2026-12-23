#!/usr/bin/env python3
"""Runs a command for GitHub Actions and shows what went wrong on the summary page, so nobody has to dig through the log.

Usage: ci.py TITLE command [argument...]
       ci.py --pictures FILE...   puts screenshots, made small, into the summary's notes
"""
import re, subprocess, sys

sys.stdout.reconfigure(encoding="utf-8", errors="replace")


def note(kind, title, text):
    print(f"::{kind} title={title}::" + text.replace("%", "%25").replace("\r", "").replace("\n", "%0A"), flush=True)


if sys.argv[1] == "--pictures":
    import base64, io, os
    from PIL import Image
    for f in sys.argv[2:]:
        if not os.path.exists(f):
            note("warning", os.path.basename(f), "missing")
            continue
        p = Image.open(f).convert("RGB")
        p = p.resize((p.width // 2, p.height // 2), Image.LANCZOS)
        for colours in (48, 24, 12, 6):
            out = io.BytesIO()
            p.quantize(colours, dither=Image.Dither.NONE).save(out, "PNG", optimize=True)
            if out.tell() < 46000:
                break
        note("notice", os.path.basename(f), base64.b64encode(out.getvalue()).decode())
    sys.exit(0)

title, command = sys.argv[1], sys.argv[2:]
p = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
lines = []
for line in p.stdout:
    print(line, end="", flush=True)
    lines.append(line)
code = p.wait()
if code:
    found = list(dict.fromkeys(l.strip() for l in lines if re.search(r"\berror\b|FAIL|TIMEOUT|step \d+:|UNHANDLED", l)))
    note("error", title, f"exit code {code}\n" + ("\n".join(found)[:48000] if title == "Build" else "\n".join(found)[:20000] + "\n----\n" + "".join(lines)[-28000:]))
sys.exit(code)
