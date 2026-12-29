#!/usr/bin/env python3
"""Opens Nib's real window on Linux and uses it with real key presses and clicks. Run it with xvfb-run; needs xdotool, xprop, xclip, openbox and imagemagick.

Usage: window_linux.py path/to/Nib [--shots DIR]
"""
import os, shutil, subprocess, sys, tempfile, time

nib = os.path.abspath(sys.argv[1])
shots = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None
bad = 0


def x(*args):
    return subprocess.run(["xdotool", *map(str, args)], capture_output=True, text=True).stdout.strip()


def check(what, ok):
    global bad
    bad += not ok
    print(("ok    " if ok else "FAIL  ") + what, flush=True)


def until(f, seconds=10):
    end = time.time() + seconds
    while time.time() < end:
        if f():
            return True
        time.sleep(0.05)
    return False


def shot(name):
    if shots:
        os.makedirs(shots, exist_ok=True)
        subprocess.run(["import", "-window", "root", f"{shots}/{name}.png"])


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


d = os.path.realpath(tempfile.mkdtemp(prefix="nib-window-"))
env = {**os.environ, "XDG_CONFIG_HOME": d + "/config", "XDG_STATE_HOME": d + "/state", "XDG_DATA_HOME": d + "/data", "XDG_CACHE_HOME": d + "/cache", "SDL_VIDEO_DRIVER": "x11"}
os.makedirs(d + "/demo")
for name in ("a.txt", "b.txt"):
    with open(f"{d}/demo/{name}", "w") as f:
        f.write("one\n")
manager = subprocess.Popen(["openbox"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
time.sleep(1)
app = subprocess.Popen([nib, d + "/demo", d + "/demo/a.txt"], env=env)
try:
    check("the window opens", until(lambda: x("search", "--onlyvisible", "--class", "dev.nib.editor"), 20))
    w = x("search", "--onlyvisible", "--class", "dev.nib.editor").split("\n")[0]
    title = lambda: subprocess.run(["xprop", "-id", w, "_NET_WM_NAME"], capture_output=True, text=True).stdout
    check("its title", until(lambda: "a.txt" in title()))
    x("windowactivate", "--sync", w)
    x("windowmove", "--sync", w, 60, 40)
    time.sleep(1)
    x("type", "--delay", 30, "Hello (World) @")
    x("key", "ctrl+s")
    check("typing and saving", until(lambda: read(d + "/demo/a.txt") == "Hello (World) @one\n"))
    x("key", "--repeat", 9, "ctrl+z")  # typing comes back in parts
    x("key", "ctrl+s")
    check("undo", until(lambda: read(d + "/demo/a.txt") == "one\n"))
    x("key", "ctrl+a")
    x("key", "ctrl+c")
    check("the clipboard", until(lambda: subprocess.run(["xclip", "-o", "-selection", "clipboard"], capture_output=True, text=True, timeout=5).stdout == "one\n"))
    # The menu: the button at the top left, File, New File
    size = dict(l.split("=") for l in x("getwindowgeometry", "--shell", w).split("\n") if "=" in l)
    x("mousemove", "--window", w, 27, 20)
    x("click", 1)
    time.sleep(0.5)
    x("mousemove", "--window", w, 60, 56)
    time.sleep(0.5)
    shot("window-menu")
    x("key", "Escape")
    x("key", "Escape")
    # Closing with changes asks, and Escape keeps the window
    x("key", "ctrl+End")
    x("type", "two")
    time.sleep(0.5)
    x("mousemove", "--window", w, int(size["WIDTH"]) - 23, 16)
    x("click", 1)
    time.sleep(0.7)
    shot("window-ask")
    check("closing asks first", app.poll() is None)
    x("key", "Escape")
    time.sleep(0.5)
    check("the window stays", app.poll() is None)
    # The command and a second start use the window that is there
    subprocess.run([os.path.dirname(nib) + "/bin/nib", d + "/demo/b.txt"], env=env, timeout=20)
    check("the command opens a file here", until(lambda: "b.txt" in title()))
    again = subprocess.run([nib, d + "/demo/a.txt"], env=env, timeout=20)
    check("a second start opens a file here", again.returncode == 0 and until(lambda: "a.txt" in title()))
    x("mousemove", "--window", w, int(size["WIDTH"]) - 23, 16)
    x("click", 1)
    time.sleep(0.7)
    x("key", "Return")  # Save
    check("saving and closing", until(lambda: app.poll() == 0) and read(d + "/demo/a.txt") == "one\ntwo")
finally:
    for p in (app, manager):
        if p.poll() is None:
            p.kill()
    shutil.rmtree(d, ignore_errors=True)
sys.exit(1 if bad else 0)
