#!/usr/bin/env python3
"""Measures Nib on a Mac: starting, loading a project, opening files, typing, scrolling and searching.

Usage: bench.py path/to/Nib.app [--no-window]     The real window opens a few times unless --no-window is there.

Everything happens in a temporary folder, with settings of its own. Times are in milliseconds, the middle of several runs.
"""
import json, os, random, shutil, signal, statistics, subprocess, sys, tempfile, time

app = os.path.abspath(sys.argv[1])
nib = app + "/Contents/MacOS/Nib"
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
d = os.path.realpath(tempfile.mkdtemp(prefix="nib-bench-"))
proj = d + "/project"


def args(state, *more):
    return [nib, "--dark", "--config", d + "/cfg", "--state", d + "/" + state, *more]


def script(state, steps, *more, timeout=60):
    """Runs without a window. Returns the clocks, from the start of the process, and the times of steps."""
    f = f"{d}/{state}.json"
    with open(f, "w") as h:
        json.dump(steps, h)
    began = time.time() * 1000
    r = subprocess.run(args(state, "--script", f, *more), capture_output=True, text=True, timeout=timeout, stdin=subprocess.DEVNULL)
    if r.returncode:
        print(r.stdout[-1500:], r.stderr[-500:])
        raise SystemExit("a script failed: " + state)
    clocks, times = {}, {}
    for l in r.stdout.split("\n"):
        w = l.split(" ")
        if w[0] == "clock":
            clocks[w[1]] = float(w[2]) - began
        if w[0] == "time":
            times[w[1]] = [float(x) for x in w[2:]]
    return clocks, times


def window(program, state, *more, stay=0):
    """Opens the real window. Returns when a frame was on the screen for the first time, and what it used while nothing happened."""
    began = time.time() * 1000
    p = subprocess.Popen([program, *args(state, *more)[1:]], stdout=subprocess.PIPE, text=True, env={**os.environ, "NIB_TIMES": "1"}, stdin=subprocess.DEVNULL)
    shown = float(p.stdout.readline().split()[2]) - began
    used = None
    if stay:
        time.sleep(6)
        cpu = lambda: subprocess.run(["ps", "-o", "cputime=", "-p", str(p.pid)], capture_output=True, text=True).stdout.strip()
        seconds = lambda t: sum(float(x) * 60 ** i for i, x in enumerate(reversed(t.split(":"))))
        a = seconds(cpu())
        time.sleep(stay)
        b = seconds(cpu())
        foot = subprocess.run(["footprint", "-p", str(p.pid)], capture_output=True, text=True).stdout
        line = next((l for l in foot.split("\n") if "Footprint:" in l), "")
        used = (100 * (b - a) / stay, line.split("Footprint:")[1].split("(")[0].strip() if line else "?")
    p.send_signal(signal.SIGTERM)
    p.wait()
    return shown, used


def show(name, value, note=""):
    print(f"{name:52} {value:>10}  {note}", flush=True)


def ms(values):
    return f"{statistics.median(values):.0f}" if statistics.median(values) >= 10 else f"{statistics.median(values):.2f}"


try:
    # The project: Nib's own source, with a mistake for clangd to find and changes for Git
    os.makedirs(d + "/cfg")
    shutil.copytree(here, proj, ignore=lambda at, names: [n for n in names if at == here and (n == ".git" or n.startswith("build"))])
    with open(proj + "/compile_flags.txt", "w") as f:
        f.write("-std=c++20\n-xc++\n-Isrc/core\n-Isrc/ui\n-Isdk\n")
    git = ["git", "-c", "user.name=t", "-c", "user.email=t@example.com", "-C", proj]
    for c in (["init", "-q", "-b", "main"], ["add", "-A"], ["commit", "-qm", "init"]):
        subprocess.run(git + c, check=True)
    big = proj + "/src/ui/app.cpp"
    with open(big, "a") as f:
        f.write("\nint benchMistake = benchNowhere;\n")
    with open(proj + "/tools/mistake.py", "w") as f:
        f.write(open(proj + "/tests/ui_tests.py").read().replace("\nmain()\n", "\nbench_nowhere()\n# needle" + "InHay\n"))
    random.seed(1)
    line = lambda i: f'    if (values[{i}] > {i % 97}) total += compute("{i}", {i * 7 % 1000}); // step {i}\n'
    for name, count in (("ten", 10_000), ("hundred", 100_000), ("million", 1_000_000)):
        with open(f"{d}/{name}.cpp", "w") as f:
            f.writelines(line(i) if i % 40 else f"}}\nint part{i}(const std::vector<int>& values) {{\n" for i in range(count))
    with open(d + "/small.py", "w") as f:
        f.writelines(f"value_{i} = {i}\n" for i in range(100))
    with open(d + "/log.txt", "w") as f:
        f.writelines(f"2026-01-01 12:00:{i % 60:02} worker {i % 8} finished item {i} with result {i * 31 % 977}\n" for i in range(1_500_000))
    size = lambda p: f"{os.path.getsize(p) / 1e6:.1f} MB" if os.path.getsize(p) > 1e6 else f"{os.path.getsize(p) / 1e3:.0f} KB"
    lines = lambda p: sum(1 for _ in open(p, "rb"))

    if "--no-window" not in sys.argv:
        print("Start, until the first frame is on the screen")
        fresh = d + "/copy/Nib.app"
        shutil.copytree(app, fresh, symlinks=True)
        first, _ = window(fresh + "/Contents/MacOS/Nib", "w0")
        show("  very first start of a new copy", ms([first]), "macOS checks the signature, one run")
        window(nib, "w1")
        show("  without a folder", ms([window(nib, "w1")[0] for _ in range(9)]))
        window(nib, "w2", proj, big)
        show("  with a project and app.cpp", ms([window(nib, "w2", proj, big)[0] for _ in range(9)]))
        _, used = window(nib, "w3", proj, big, stay=8)
        show("  memory with the project", used[1], "without the language server")
        show("  processor while nothing happens", f"{used[0]:.1f} %")

    print("Loading a project, from the start of Nib")
    runs = []
    for i in range(3):
        runs.append(script(f"load{i}", [["clock", "frame"], ["until", "\"status\": \"main", 20000], ["clock", "branch"], ["until", "M", 20000], ["until", "benchNowhere'", 60000], ["clock", "clangd"]], proj, big)[0])
    show("  first frame computed", ms([r["frame"] for r in runs]))
    show("  Git: branch and changed lines", ms([r["branch"] for r in runs]))
    show(f"  clangd: errors in app.cpp ({lines(big)} lines)", ms([r["clangd"] for r in runs]), "everything loaded")
    runs = [script(f"py{i}", [["until", "bench_nowhere\\\"", 60000], ["clock", "py"]], proj, proj + "/tools/mistake.py")[0] for i in range(3)]
    show("  Pyright: errors in a Python file", ms([r["py"] for r in runs]))

    print("Opening a file, until it is drawn")
    files = [("small.py", d + "/small.py"), ("app.cpp", big), ("ten.cpp", d + "/ten.cpp"), ("hundred.cpp", d + "/hundred.cpp"), ("million.cpp", d + "/million.cpp"), ("log.txt", d + "/log.txt")]
    with open(d + "/cfg/settings.json", "w") as f:
        json.dump({"languages": {"cpp": {"servers": []}, "python": {"servers": []}}}, f)
    for name, path in files:
        # Once before, so that the file is in the system's memory and the fonts are ready
        t = [sum(script("open", [["wait", 300], ["time", "open", ["open", path]]], proj)[1]["open"][::2]) for _ in range(5 if os.path.getsize(path) < 1e7 else 3)]
        show(f"  {lines(path):,} lines, {size(path)}", ms(t), name)

    print("Working in it, for one key or one step: the middle, and 99 of 100 are faster than")
    for name, path in (("app.cpp", big), ("million.cpp", d + "/million.cpp")):
        if name == "app.cpp":  # with clangd, as in real work
            os.rename(d + "/cfg/settings.json", d + "/cfg/off.json")
        elif os.path.exists(d + "/cfg/off.json"):
            os.rename(d + "/cfg/off.json", d + "/cfg/settings.json")
        _, t = script("work", [["wait", 1500], ["key", "ctrl+g"], ["text", "1200"], ["key", "enter"], ["wait", 300], ["key", "end"],
                               ["time", "type", ["text", "x"], 300], ["time", "enter", ["key", "enter"], 100], ["time", "undo", ["key", "cmd+z"], 20],
                               ["time", "scroll", ["scroll", 0, -90], 300], ["wait", 200]], proj, path)
        for what, label in (("type", "typing a letter"), ("enter", "a new line"), ("scroll", "scrolling")):
            a, a99, f, f99 = t[what]
            show(f"  {name}: {label}", f"{a + f:.2f}", f"{a99 + f99:.2f}, of which drawing {f:.2f}")
    found = [script("find", [["wait", 500], ["key", "shift+cmd+f"], ["wait", 200], ["clock", "a"], ["text", "needle" + "InHay"], ["until", "\"hits\": 1,", 9000], ["clock", "b"]], proj)[0] for _ in range(3)]
    show("  searching the project for a word", ms([f["b"] - f["a"] for f in found]), "from the last letter to the result")
    t = [script("pick", [["wait", 1000], ["time", "open", ["key", "cmd+p"]], ["time", "filter", ["text", "a"]]], proj)[1] for _ in range(3)]
    show("  opening the palette", ms([x["open"][0] + x["open"][2] for x in t]))
finally:
    shutil.rmtree(d, ignore_errors=True)
