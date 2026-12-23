# Bringing Nib to another system

Nib runs on macOS and Windows. This page says where the system-specific parts are.

## How the code is split

| Part | Where | macOS | Windows |
|---|---|---|---|
| Editing, search, highlighting, git, language servers, terminal screen | `src/core` | shared | shared |
| Everything drawn in the window, commands, menus, test scripts | `src/ui` | shared | shared |
| Files, folders, regular expressions, confinement, tool locations | `src/core/system.h` | `src/posix/system.cpp` | `src/win/system.cpp` |
| Starting programs | `src/core/programs.h` | `src/posix/process.cpp` | `src/win/process.cpp` |
| The shell behind the terminal | `Terminal` in `src/core/terminal.h` | `src/posix/terminal.cpp` | `src/win/terminal.cpp` |
| Window, input, dialogs, clipboard, pictures | `Platform` in `src/ui/app.h` | `src/mac/main.mm` | `src/win/main.cpp`, `pictures.cpp` |
| Fonts and the graphics card | `Painter` in `src/ui/painter.h` | `src/mac/renderer.mm` | `src/win/renderer.cpp` |

`sys::kWindows` marks the few differences inside the shared code: the shortcut table in `config.cpp`, key names in `view.cpp`, and the wording in `words.h`.

The test `portable` fails when `src/core` or `src/ui` includes a system header or calls the system directly. `.github/workflows/windows.yml` builds and tests the Windows version on every push.

## Rules an implementation keeps

- Paths are UTF-8 with `/`, also on Windows (`C:/Users/me/a.cpp`). Convert at the edge: in `sys::`, in `Process`, and where a dialog or a drop hands over a path.
- `runAsync` and `Process::start` take leading `NAME=value` arguments as environment for the program.
- `saveFile` never leaves half a file, and keeps permissions and links.
- `canConfine` is false if the system cannot confine a program, and `confined` then returns an empty command. Lisp checks and LaTeX previews are off in that case, because both run code from the open file.
- `loadPicture` also reads encoded pictures from memory (`PictureRequest::data`), and `openUrl` passes on `http` and `https` addresses only.
- Callbacks from `runAsync` arrive on the main thread, through `postMain`.
