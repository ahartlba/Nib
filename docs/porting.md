# Bringing Nib to another system

Nib runs on macOS only so far. This page says where the system-specific parts are, for a Windows version.

## How the code is split

| Part | Where | On another system |
|---|---|---|
| Editing, search, highlighting, git, language servers, terminal screen | `src/core` | unchanged |
| Everything drawn in the window, commands, shortcuts | `src/ui` | unchanged, apart from the shortcut table and the names in `words.h` |
| Files, folders, regular expressions, confinement, tool locations | `src/core/system.h` | implement `sys::` (macOS: `src/posix/system.cpp`) |
| Starting programs | `src/core/programs.h` | implement (macOS: `src/posix/process.cpp`) |
| The shell behind the terminal | `Terminal` in `src/core/terminal.h` | implement (macOS: `src/posix/terminal.cpp`) |
| Window, input, menus, dialogs, clipboard, pictures | `Platform` in `src/ui/app.h` | implement (macOS: `src/mac/main.mm`) |
| Drawing and fonts | `Canvas` in `src/ui/canvas.h` | implement (macOS: `src/mac/renderer.mm`) |

The test `portable` fails when `src/core` or `src/ui` includes a system header or calls the system directly.

## Rules an implementation keeps

- Paths are UTF-8 with `/`, also on Windows (`C:/Users/me/a.cpp`). Convert at the edge: in `sys::`, in `Process`, and where a dialog or a drop hands over a path.
- `runAsync` and `Process::start` take leading `NAME=value` arguments as environment for the program.
- `saveFile` never leaves half a file, and keeps permissions and links.
- `confined` returns an empty command if the system cannot confine a program. Lisp checks and LaTeX previews are then off, because both run code from the open file.
- Callbacks from `runAsync` arrive on the main thread, through `postMain`.

## Still tied to macOS inside the shared code

- The default shortcuts in `src/core/config.cpp`, the ones handled directly in `src/ui/app.cpp` and `src/ui/scm.cpp`, and the key symbols in `keyLabel` (`src/ui/view.cpp`).
- The default fonts `SF Mono` and `System` in `src/core/config.{h,cpp}`.
- `pathToUri` and `uriToPath` in `src/core/lsp.cpp`, and the loops in `src/core/python.cpp` that walk up to `/`, do not know drive letters.
- Virtual environments are expected in `lib/pythonX.Y/site-packages`; Windows uses `Lib/site-packages`.
- `tests/core_tests.cpp` and `tests/ui_tests.py` use Unix commands and folders.
