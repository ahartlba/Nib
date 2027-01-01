# Nib on Windows

For Windows 10 version 1809 or later, 64-bit. The window, the panels, the editor grid, themes, git and settings work as described in the [README](../README.md). This page lists what is different.

This version is new. It is built and tested automatically on GitHub's Windows machines, but nobody has used it by hand yet, so expect rough edges in the window itself.

## Get it

Download the zip file for Windows from the [releases](../../../releases), unpack it and start `Nib.exe`. It is not signed, so Windows may ask the first time: choose "More info", then "Run anyway". Keep the `resources` folder next to it.

To build it yourself you need Visual Studio 2022 with "Desktop development with C++", and CMake:

```powershell
cmake -S . -B build -A x64
```

```powershell
cmake --build build --config Release --parallel
```

The result is in `build\Nib`.

## Shortcuts

VS Code's own for Windows. The ones that are more than `Ctrl` in place of `⌘`:

| Keys | Action | Keys | Action |
| --- | --- | --- | --- |
| `Ctrl+P` | Go to file | `Ctrl+Shift+P`, `F1` | All commands |
| `Ctrl+O` | Open file | `Ctrl+K Ctrl+O` | Open folder |
| `Ctrl+H` | Replace | `Ctrl+F2` | Change all occurrences |
| `Alt+←` / `Alt+→` | Back / forward | `Alt+1` to `Alt+9` | Choose a tab |
| `Ctrl+Alt+↑↓` | More cursors | `Shift+Alt+→` / `←` | Grow / shrink the selection |
| `Ctrl+Home` / `Ctrl+End` | Start / end of the file | `Ctrl+Y` | Redo |
| `F10` | Menu | `F11` | Full screen |
| `Ctrl+Shift+[` / `]` | Fold / unfold | `Ctrl+Shift+V`, `Ctrl+K V` | Markdown preview |

While a program is being debugged, `F10` and `F11` step over and into.

The menus are behind the button at the top left. `Ctrl`-click goes to the definition.

In the file tree, `F2` renames, `Delete` moves to the Recycle Bin, `Ctrl+C`, `Ctrl+X` and `Ctrl+V` copy, cut and paste, `Shift+Alt+C` copies the path and `Shift+Alt+R` shows the file in Explorer. Hold `Ctrl` or `Alt` while dragging to copy. `Ctrl`-click and `Shift`-click choose several files.

In the terminal, `Ctrl+C` copies if text is selected and interrupts the program otherwise. `Ctrl+V` pastes.

## The `nib` command

It works as in the [README](../README.md#the-nib-command). `Install the nib Command for Terminals` adds the `bin` folder next to `Nib.exe` to your own `PATH`; terminals opened after that know it. If you move Nib, run it again.

## Files and fonts

- Settings and shortcuts: `%APPDATA%\Nib`. Session and caches: `%LOCALAPPDATA%\Nib`.
- The default font is JetBrains Mono, and Segoe UI for panels and tabs.
- The terminal runs PowerShell 7 if it is installed, otherwise Windows PowerShell. For another shell set `terminal.shell`, for example to `"C:/Program Files/Git/bin/bash.exe"`.

## Tools

| For | Install |
| --- | --- |
| C and C++ | `winget install LLVM.LLVM` |
| Python | `npm install -g pyright` and `winget install astral-sh.ruff` |
| Git | `winget install Git.Git` |
| Debugging C and C++ | `winget install LLVM.LLVM`, which has `lldb-dap` |
| [Containers](containers.md) | Docker Desktop, with Linux containers |

[Other computers](ssh.md) are reached with the `ssh` of Windows. On Windows, this and the containers are tested with stand-ins for `ssh` and Docker, not with the real programs yet.

## Not on Windows

- Checks for Common Lisp, and typeset LaTeX: previews of formulas and drawings, and formulas in Markdown, which show as their source. Both run code from the open file, and Nib does not yet have a safe way to confine that on Windows. `\includegraphics` still shows pictures, but not PDFs.
- Videos in the outputs of notebooks. A button opens them in the browser.
- HEIC, AVIF and WebP pictures may need a free extension from the Microsoft Store. Nib says which one.
