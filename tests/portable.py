#!/usr/bin/env python3
"""The engine and the interface must not call the operating system directly; that belongs in src/core/system.h."""
import pathlib, re, sys

STD = set("""algorithm array atomic chrono cctype cerrno climits cmath condition_variable cstddef cstdint cstdio cstdlib cstring ctime deque filesystem
fstream functional iterator limits map memory mutex numeric optional random regex set span sstream string string_view thread tuple unordered_map
unordered_set utility variant vector""".split())
CALLS = r"(?<![\w:.>])(?:::(?:open|close|read|write|rename|stat)|getenv|setenv|lstat|unlink|rmdir|mkdir|access|realpath|opendir|readdir|fork|execve|killpg|waitpid|getpid|localtime_r|gmtime_r|strcasecmp|usleep|copyfile|fnmatch|mkstemp|mkdtemp)\(|\bstruct stat\b"
bad = []
root = pathlib.Path(__file__).resolve().parent.parent / "src"
for f in sorted([*root.glob("core/*"), *root.glob("ui/*")]):
    for n, line in enumerate(f.read_text(encoding="utf-8").splitlines(), 1):
        code = re.sub(r'"(?:\\.|[^"\\])*"', '""', line.split("//")[0])
        inc = re.match(r"\s*#\s*include\s*<([^>]+)>", line)
        if inc and inc.group(1) not in STD:
            bad.append(f"{f.relative_to(root)}:{n}: <{inc.group(1)}> is not part of standard C++")
        elif m := re.search(CALLS, code):
            bad.append(f"{f.relative_to(root)}:{n}: {m.group(0).strip('(')} belongs in system.h")
print("\n".join(bad) or "portable")
sys.exit(1 if bad else 0)
