# Bringing Nib to another system

Nib runs on macOS, Windows and Linux. This page says where the system-specific parts are.

## How the code is split

| Part | Where | macOS | Windows | Linux |
|---|---|---|---|---|
| Editing, search, highlighting, git, language servers, terminal screen | `src/core` | shared | shared | shared |
| Everything drawn in the window, commands, menus, test scripts | `src/ui` | shared | shared | shared |
| Files, folders, locks, regular expressions, confinement, tool locations | `src/core/system.h` | `src/posix/system.cpp` | `src/win/system.cpp` | `src/posix/system.cpp` |
| Starting programs | `src/core/programs.h` | `src/posix/process.cpp` | `src/win/process.cpp` | `src/posix/process.cpp` |
| The shell behind the terminal | `Terminal` in `src/core/terminal.h` | `src/posix/terminal.cpp` | `src/win/terminal.cpp` | `src/posix/terminal.cpp` |
| Window, input, dialogs, clipboard, pictures | `Platform` in `src/ui/app.h` | `src/mac/main.mm` | `src/win/main.cpp`, `pictures.cpp` | `src/linux/main.cpp`, `overlay.h`, `desktop.cpp`, `pictures.cpp` |
| Fonts and the graphics card | `Painter` in `src/ui/painter.h` | `src/mac/renderer.mm` | `src/win/renderer.cpp` | `src/linux/renderer.cpp` |

Three constants mark the few differences inside the shared code. `sys::kMac` is for shortcuts with Command and the menus at the top of the screen; without it, shortcuts use Ctrl and the menus are behind a button. `sys::kWindows` is for what only Windows does, such as its paths and PowerShell. `sys::kPdf` tells whether the window can draw PDFs, which previews of LaTeX need. The wording is in `words.h`.

The test `portable` fails when `src/core` or `src/ui` includes a system header or calls the system directly. `.github/workflows/windows.yml` builds and tests the Windows version on every push, `linux.yml` the one for Linux. `tests/window_linux.py` uses the real window there, with key presses and clicks.

## Rules an implementation keeps

- Paths are UTF-8 with `/`, also on Windows (`C:/Users/me/a.cpp`). Convert at the edge: in `sys::`, in `Process`, and where a dialog or a drop hands over a path.
- `runAsync` and `Process::start` take leading `NAME=value` arguments as environment for the program.
- `saveFile` never leaves half a file, and keeps permissions and links.
- `canConfine` is false if the system cannot confine a program, and `confined` then returns an empty command. Lisp checks and LaTeX previews are off in that case, because both run code from the open file.
- `playsVideos` and `openVideo` may be left out: outputs with a video then offer the browser. `src/mac/video.mm` shows what a `VideoPlayer` does. `browse` opens a page of this computer in the browser, not in the program for `.html` files.
- `loadPicture` also reads encoded pictures from memory (`PictureRequest::data`), and `openUrl` passes on `http` and `https` addresses only.
- `openLibrary` and `symbol` load Wasmtime, which runs plugins from others. `CMakeLists.txt` names its download and checksum for each system. Without it (`-DNIB_WASM=OFF`) only the plugins that come with Nib work.
- Callbacks from `runAsync` arrive on the main thread, through `postMain`.
