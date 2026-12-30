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
# Some compilers find these without their header, because another header happens to bring it along. GCC on Linux does not.
NEEDS = {"cstring": r"(?:strn?cmp|strlen|mem(?:cpy|cmp|set|move)|strr?chr|strstr)\(", "cstdio": r"(?:printf|snprintf|sscanf|fprintf|fopen|fflush)\(",
         "cstdlib": r"(?:getenv|setenv|ato[if]|atoll|strto[ld]|malloc|free|_Exit|atexit)\(", "cstdint": r"u?int(?:8|16|32|64)_t\b",
         "algorithm": r"(?<=std::)(?:sort|stable_sort|find|find_if|any_of|all_of|none_of|clamp|min|max|remove|remove_if|replace|search|reverse|unique|count|count_if|min_element|max_element|transform|lower_bound|upper_bound)\("}
sources = [f for d in (root, root.parent / "tests", root.parent / "sdk") for e in ("*.cpp", "*.h") for f in d.rglob(e) if "win" not in f.relative_to(root.parent).parts]
named = {f.name: f for f in sources}
def headers(f, seen):
    if f in seen: return set()
    seen.add(f)
    out = set()
    for name in re.findall(r'^\s*#\s*include\s*[<"]([^">]+)', f.read_text(encoding="utf-8"), re.M):
        out.add(name)
        if (own := named.get(name.split("/")[-1])): out |= headers(own, seen)
    return out
for f in sorted(sources):
    has = headers(f, set())
    code = re.sub(r'"(?:\\.|[^"\\\n])*"|//[^\n]*', lambda m: '""' if m.group(0)[0] == '"' else "", f.read_text(encoding="utf-8"))
    for header, use in NEEDS.items():
        if header in has or header[1:] + ".h" in has: continue
        if m := re.search(use if header == "algorithm" else r"(?<![\w.>:])(?:std::)?" + use, code):
            bad.append(f"{f.relative_to(root.parent)}:{code[:m.start()].count(chr(10)) + 1}: {m.group(0).strip('(')} needs <{header}>")
print("\n".join(bad) or "portable")
sys.exit(1 if bad else 0)
