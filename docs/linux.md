# Nib on Linux

For x86-64 with glibc 2.35 or later, such as Ubuntu 22.04, Debian 12 or Fedora 36, on Wayland and X11, with a graphics driver that offers OpenGL 3.3. The window, the panels, the editor grid, themes, git, plugins and settings work as described in the [README](../README.md). This page lists what is different.

This version is new. It is built and tested automatically on GitHub's machines, but nobody has used it by hand yet, so expect rough edges in the window itself.

## Get it

Download the AppImage from the [releases](../../../releases), make it executable and start it:

```bash
chmod +x Nib-*.AppImage
```

If it does not start because FUSE is missing, unpack the `.tar.gz` instead and start `Nib/Nib`. Keep the folder together.

To build it yourself on Ubuntu or Debian, you need CMake 3.24, a compiler for C++20 and these packages:

```bash
sudo apt install build-essential ninja-build cmake libfreetype-dev libharfbuzz-dev libfontconfig-dev libgl1-mesa-dev libegl1-mesa-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libdbus-1-dev libdecor-0-dev
```

```bash
cmake -S . -B build -G Ninja && cmake --build build
```

The result is in `build/Nib`. SDL is downloaded and built along with it. `tools/appimage.sh build/Nib out` packs both files of a release.

## Shortcuts

The same as [on Windows](windows.md#shortcuts), which are VS Code's own with `Ctrl`. The menus are behind the button at the top left or `F10`.

In the terminal, `Ctrl+C` copies if text is selected and interrupts the program otherwise. `Ctrl+V` pastes.

## Files and fonts

- Settings and shortcuts: `~/.config/nib`. Session and caches: `~/.local/state/nib`. `XDG_CONFIG_HOME` and `XDG_STATE_HOME` count.
- The default font is JetBrains Mono, and the system's font for panels and tabs.
- Deleted files go to the trash of the desktop.
- `Install the nib Command for Terminals` puts a link into `~/.local/bin`. If you move the AppImage, run it again.

## Tools

| For | Install |
| --- | --- |
| C and C++ | `sudo apt install clangd` |
| Python | `npm install -g pyright` and `pip install ruff` |
| Common Lisp | `sudo apt install sbcl bubblewrap` |
| LaTeX | `sudo apt install chktex texlive-latex-extra` |
| Debugging C and C++ | `sudo apt install lldb`, version 18 or later |

For [containers](containers.md), your user has to be allowed to use Docker, which means that `docker ps` works in a terminal without `sudo`.

Lisp checks run code from the open file, so they need `bubblewrap`, which confines it. Where the system does not allow that, they are off.

## Not on Linux

- Typeset LaTeX: previews of formulas and drawings, and formulas in Markdown, which show as their source. `\includegraphics` shows pictures, but not PDFs.
- Videos in the outputs of notebooks. A button opens them in the browser.
- TIFF, AVIF, HEIC and PSD pictures. WebP needs the package `libwebp7`, which most systems have.
- Emoji fonts that consist of vector drawings instead of pictures, such as those of recent Fedora versions, show as empty places.
