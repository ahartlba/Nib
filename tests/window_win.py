#!/usr/bin/env python3
"""Opens Nib's real window on Windows and uses it with real key presses and clicks. Needs a desktop nobody else is using.

Usage: window_win.py path/to/Nib.exe [--shots DIR]
"""
import ctypes, json, os, shutil, subprocess, sys, tempfile, time
from ctypes import wintypes as w

sys.stdout.reconfigure(encoding="utf-8")
u = ctypes.WinDLL("user32", use_last_error=True)
u.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
u.FindWindowW.restype = u.GetForegroundWindow.restype = w.HWND
u.FindWindowW.argtypes = [w.LPCWSTR, w.LPCWSTR]
u.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.SendMessageW.restype = ctypes.c_ssize_t
u.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
for f in (u.GetWindowRect, u.GetClientRect):
    f.argtypes = [w.HWND, ctypes.POINTER(w.RECT)]
u.ClientToScreen.argtypes = [w.HWND, ctypes.POINTER(w.POINT)]
for f in (u.IsZoomed, u.IsIconic, u.SetForegroundWindow, u.GetDpiForWindow, u.GetWindowTextLengthW, u.IsWindowVisible):
    f.argtypes = [w.HWND]
u.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
u.ShowWindow.argtypes = [w.HWND, ctypes.c_int]


class KEY(ctypes.Structure):
    _fields_ = [("vk", w.WORD), ("scan", w.WORD), ("flags", w.DWORD), ("time", w.DWORD), ("extra", ctypes.c_size_t)]


class MOUSE(ctypes.Structure):
    _fields_ = [("dx", w.LONG), ("dy", w.LONG), ("data", w.DWORD), ("flags", w.DWORD), ("time", w.DWORD), ("extra", ctypes.c_size_t)]


class EITHER(ctypes.Union):
    _fields_ = [("k", KEY), ("m", MOUSE)]


class INPUT(ctypes.Structure):
    _fields_ = [("type", w.DWORD), ("u", EITHER)]


def send(*items):
    a = (INPUT * len(items))(*items)
    if u.SendInput(len(items), a, ctypes.sizeof(INPUT)) != len(items):
        raise OSError("SendInput was refused")
    time.sleep(0.05)


VK = {"ctrl": 0x11, "shift": 0x10, "alt": 0x12, "enter": 13, "escape": 27, "f10": 0x79, "f11": 0x7A, "f4": 0x73, "home": 0x24, "end": 0x23, "=": 0xBB, "`": 0xC0, "/": 0xBF}


def key(chord):
    codes = [VK.get(k) or ord(k.upper()) for k in chord.split("+")]
    press = lambda c, up: INPUT(1, EITHER(k=KEY(c, u.MapVirtualKeyW(c, 0), (2 if up else 0) | (1 if c in (0x23, 0x24) else 0), 0, 0)))
    send(*[press(c, False) for c in codes], *[press(c, True) for c in reversed(codes)])


def text(s):
    b = s.encode("utf-16-le")
    for c in (b[i] | b[i + 1] << 8 for i in range(0, len(b), 2)):  # an emoji is two of these
        send(INPUT(1, EITHER(k=KEY(0, c, 4, 0, 0))), INPUT(1, EITHER(k=KEY(0, c, 6, 0, 0))))


def mouse(flags, data=0):
    send(INPUT(0, EITHER(m=MOUSE(0, 0, data & 0xFFFFFFFF, flags, 0, 0))))


fails = 0


def check(what, ok, more=""):
    global fails
    fails += not ok
    print(("ok    " if ok else "FAIL  ") + what + ("" if ok else f"  {more}"), flush=True)


def until(f, seconds=10):
    end = time.time() + seconds
    while time.time() < end:
        if f():
            return True
        time.sleep(0.1)
    return False


def main():
    nib = os.path.abspath(sys.argv[1])
    shots = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None
    d = os.path.realpath(tempfile.mkdtemp(prefix="nib-window-"))
    file, other = os.path.join(d, "a.py"), os.path.join(d, "b c.py")
    for f in (file, other):
        with open(f, "w", newline="\n") as h:
            h.write("import os\n\n\ndef area(width, height):\n    return width * height\n")
    read = lambda f: open(f, encoding="utf-8").read() if os.path.exists(f) else ""
    err = open(os.path.join(d, "err.txt"), "w")
    p = subprocess.Popen([nib, "--config", d + "/cfg", "--state", d + "/state", file], stderr=err, stdin=subprocess.DEVNULL)
    find = lambda: u.FindWindowW("NibWindow", None)
    check("window opens", until(lambda: find() and u.IsWindowVisible(find()), 20))
    h = find()
    if not h:
        print("exit code", p.poll(), read(os.path.join(d, "err.txt")))
        sys.exit(1)
    time.sleep(1.5)
    k = u.GetDpiForWindow(h) / 96

    def title():
        b = ctypes.create_unicode_buffer(500)
        u.GetWindowTextW(h, b, 500)
        return b.value

    def rects():
        a, c, o = w.RECT(), w.RECT(), w.POINT()
        u.GetWindowRect(h, a), u.GetClientRect(h, c), u.ClientToScreen(h, o)
        return a, c, o

    def move(x, y):  # in points from the top left; negative x counts from the right
        _, c, o = rects()
        u.SetCursorPos(int(o.x + (x * k if x >= 0 else c.right + x * k)), int(o.y + y * k))
        mouse(1)  # so that Windows notices
        time.sleep(0.15)

    def click(x, y, n=1):
        move(x, y)
        for _ in range(n):
            mouse(2), mouse(4)
        time.sleep(0.3)

    def hit(x, y):
        _, c, o = rects()
        px, py = int(o.x + (x * k if x >= 0 else c.right + x * k)), int(o.y + y * k)
        return u.SendMessageW(h, 0x84, 0, (py & 0xFFFF) << 16 | (px & 0xFFFF))

    def shot(name):
        if shots:
            from PIL import ImageGrab
            os.makedirs(shots, exist_ok=True)
            a = rects()[0]
            ImageGrab.grab((max(a.left, 0), max(a.top, 0), a.right, a.bottom)).save(os.path.join(shots, name + ".png"))

    print("screen", u.GetSystemMetrics(0), u.GetSystemMetrics(1), "scale", k, "title", title())
    u.SetForegroundWindow(h)
    check("comes to the front", until(lambda: u.GetForegroundWindow() == h, 3))
    a, c, o = rects()
    check("no title bar above the tabs", o.y == a.top and c.right > 400, (a.top, o.y, c.right))
    got = [hit(-20, 15), hit(-70, 15), hit(-115, 15), hit(200, 20), hit(300, 300), hit(27, 20), hit(300, 1)]
    check("close, maximise, minimise, drag area, text, menu button, top edge", got == [20, 9, 8, 2, 1, 1, 12], got)
    shot("window")

    key("ctrl+end")
    text("x = \u00e4\u4e16\U0001F44D"), key("a"), key("shift+b")
    key("ctrl+s")
    check("typing and saving", until(lambda: "x = \u00e4\u4e16\U0001F44DaB" in read(file), 4), repr(read(file)))
    key("ctrl+z"), key("ctrl+a"), key("ctrl+c")
    clip = subprocess.run(["powershell", "-NoProfile", "-Command", "Get-Clipboard -Raw"], capture_output=True, text=True).stdout
    check("copying", "def area(width, height):" in clip, repr(clip))
    subprocess.run(["powershell", "-NoProfile", "-Command", "Set-Clipboard \"one`r`ntwo\""])
    u.SetForegroundWindow(h)
    key("ctrl+v"), key("ctrl+s")
    check("pasting", until(lambda: read(file) in ("one\ntwo", "one\ntwo\n"), 4), repr(read(file)))
    key("ctrl+home"), key("ctrl+/"), key("ctrl+s")
    check("Ctrl+/ comments", until(lambda: read(file).startswith("# one"), 4), repr(read(file)))

    move(400, 300), key("escape")
    u.keybd_event(0x11, 0, 0, 0)
    mouse(0x800, 120), mouse(0x800, 120)
    u.keybd_event(0x11, 0, 2, 0)
    size = lambda: read(d + "/cfg/settings.json")
    check("Ctrl + wheel enlarges the text", until(lambda: '"editor.fontSize": 15' in size(), 5), size()[-300:])

    click(-70, 15)
    check("maximise button", until(lambda: u.IsZoomed(h), 3))
    a, c, o = rects()
    check("maximised window stays on the screen", o.y >= 0 and o.y - a.top > 0 or a.top == 0, (a.top, o.y))
    shot("window-maximised")
    click(-70, 15)
    check("restore button", until(lambda: not u.IsZoomed(h), 3))
    click(200, 20, 2)
    check("double-click on the title area", until(lambda: u.IsZoomed(h), 3))
    click(300, 20, 2)
    check("and back", until(lambda: not u.IsZoomed(h), 3))
    place = lambda: (lambda a: (a.left, a.top, a.right, a.bottom))(rects()[0])
    before = place()
    key("f11")
    check("full screen", until(lambda: (lambda a: (a.left, a.top, a.right, a.bottom) == (0, 0, u.GetSystemMetrics(0), u.GetSystemMetrics(1)))(rects()[0]), 3))
    time.sleep(0.3), shot("window-full")
    key("f11")
    check("leaves full screen", until(lambda: place() == before, 3), (before, place()))

    menu = lambda: u.FindWindowW("#32768", None) and u.IsWindowVisible(u.FindWindowW("#32768", None))
    key("f10")
    check("menu", until(menu, 3))
    time.sleep(0.3), shot("window-menu")
    key("escape")
    check("menu closes", until(lambda: not menu(), 3))
    click(27, 20)
    check("menu button", until(menu, 3))
    key("escape"), time.sleep(0.3)

    key("ctrl+`"), time.sleep(4)
    text("echo done > made.txt"), key("enter")
    check("terminal", until(lambda: os.path.exists(os.path.join(d, "made.txt")), 15))
    time.sleep(0.5), shot("window-terminal")
    key("ctrl+`")

    r = subprocess.run([nib, other], timeout=20)
    check("a second start hands its file over", r.returncode == 0 and until(lambda: "b c.py" in title(), 5), title())
    click(-115, 15)
    check("minimise button", until(lambda: u.IsIconic(h), 3))
    r = subprocess.run([nib], timeout=20)
    check("starting it again brings it back", until(lambda: not u.IsIconic(h) and u.GetForegroundWindow() == h, 5))

    time.sleep(0.5), click(400, 300), text("unsaved"), time.sleep(0.5)
    key("alt+f4")
    dialog = lambda: u.FindWindowW("#32770", "Nib")
    check("asks about unsaved text", until(dialog, 5), title())
    time.sleep(0.5), shot("window-ask")
    key("escape")
    check("Escape keeps the window", until(lambda: not dialog(), 3) and p.poll() is None)
    key("ctrl+s"), time.sleep(0.3), key("alt+f4")
    check("closes", until(lambda: p.poll() is not None, 8) and p.returncode == 0, p.poll())
    saved = json.loads(read(d + "/state/window.json") or "{}")
    check("remembers its place", saved.get("w", 0) > 100 and saved.get("maximized") is False, saved)
    if p.poll() is None:
        p.kill()
    err.close()
    e = read(os.path.join(d, "err.txt"))
    check("no complaints", not e, e[:1500])
    shutil.rmtree(d, ignore_errors=True)
    print("WINDOW " + ("FAILED" if fails else "ok"))
    sys.exit(1 if fails else 0)


main()
