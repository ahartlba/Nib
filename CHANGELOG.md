# Changelog

## Unreleased

- Notebooks play videos in the cell on a Mac, such as `HTML(animation.to_html5_video())` and `Video("film.mp4")`, with a slider. Until now only `<IPython.core.display.HTML object>` showed
- HTML outputs that Nib cannot show have a button that opens them in the browser, on all systems

## 0.2.0

Work on other computers and in containers, a debugger, a commit graph, plugins, and a version for Linux. Shortcuts are those of macOS; on Windows and Linux it is `Ctrl` in place of `⌘` unless another one is named.

### Other computers and containers

- SSH: `SSH: Connect to Host…` opens a folder on a Linux, Windows or Mac computer, with its files, terminals, commands, search, Git, language servers, notebooks, tests and debugger. A lost connection comes back by itself, and `nib ssh host:/folder` opens a folder from a terminal (`docs/ssh.md`)
- Containers: `Containers: Reopen Folder in Container` builds and starts what a project describes in `devcontainer.json`, and `Containers: Attach to Container…` goes into any other, with everything that works over SSH (`docs/containers.md`)

### Running and testing

- Debugger for C, C++ and Python: breakpoints, stepping, variables, expressions to watch and the call stack, with `F5`
- Test panel for pytest, unittest and CTest

### Git

- Commit graph with `⌥⌘G`, on Windows and Linux `Ctrl+Alt+G`: all branches, tags and stashes as coloured lines. Check out, merge, rebase, cherry-pick, revert, reset, push and more from its menus, or drag one branch onto another
- Merge editor: both sides next to each other and the result below, with a switch for each conflict
- Switch, create, merge and delete branches, buttons for conflicts, and staging of single lines
- Rebase, cherry-pick and revert can be continued, skipped or given up, and changes can be stashed

### Editing

- Quick fixes with `⌘.`, parameter hints, symbols of the whole project with `⌘T`, and snippets with your own in VS Code's format
- Replace in files with `⇧⌘H`: a preview in every line, one result, one file or everything at a time, and `Undo Replace in Files`
- Code folding
- Word wrap with `⌥Z`, on Windows and Linux `Alt+Z`, and `editor.wordWrap`; Markdown wraps from the start
- Markdown preview, beside the text or in its place
- Vim mode, off until it is turned on
- Unsaved changes come back after a crash

### Files and terminals

- `nib` command for terminals: `nib file.cpp:12`, `nib folder`, `nib --new`, and `nib --wait` as Git's editor. It works at once in Nib's terminal and opens things in the same window; `Install the nib Command for Terminals` in the command palette makes it known everywhere
- Files and folders move by dragging them in the file tree, with `⌥` they are copied, and files from the Finder can be dropped there
- Several files can be chosen in the file tree, with `⌘` or `⇧` and a click or `⇧` and the arrows, and then moved, copied or deleted together
- VS Code's keys for renaming, deleting, copying, cutting and pasting in the file tree
- `Open in Default Program` opens a file in the program the system has for it

### Plugins

- Plugins from others, as WebAssembly files that run confined. Nib says what a plugin wants to do before you turn it on. `sdk/template` is one to start your own from
- Git, the debugger, tests, the Markdown preview and Vim mode are plugins that come with Nib, and `Plugins: Turn On or Off` turns off what you do not need. New ones besides these:
  - `TODO`, `FIXME` and others are highlighted in comments and can be listed
  - Bookmarks with `⌥⌘K`, `⌥⌘L` and `⌥⌘J`, on Windows and Linux `Ctrl+Alt` with the same letters; kept for each folder
  - `.editorconfig` files decide about indentation, trailing spaces, the last line and line ends

### Linux

- Nib for Linux on x86-64, as an AppImage or an archive to unpack (`docs/linux.md`)

### Changed

- A click in the file tree opens the file and leaves the keys with the tree, as in VS Code; a double-click goes on to the text

### Fixed

- Plots further down a notebook no longer stay blank when they are scrolled to, and plots on the screen no longer flash after a while in another app
- Search and quick open find files that appeared while the folder was being read, and the search those that came after it was opened
- Search in files also finds what is not saved yet, and marks the right place in files that start with a byte order mark
- On macOS, search patterns such as `[\]x]` find what they should, and a search with a pattern no longer misses a result now and then
- Completion for C and C++ no longer stays with plain words when clangd takes long to start

### Good to know

- The Linux and Windows versions are tested automatically, but have hardly been used by hand
- In `devcontainer.json`, `features` are not supported; Nib names those it leaves out. Podman is not tested
- On Windows, SSH and containers are tested with stand-ins for `ssh.exe` and Docker, not with the real programs

## 0.1.0

- Editor with a Metal renderer, VS Code's shortcuts, multiple cursors and JSON settings
- Light and dark themes that follow macOS, and bundled coding fonts
- Errors, completion and navigation for C, C++ and Python; checks for Common Lisp, LaTeX and BibTeX
- Code inside Python's f-strings is coloured and completed
- LaTeX typing help, with previews of formulas, TikZ pictures and tables on hover
- LaTeX formulas typeset in the Markdown and outputs of notebooks, and on hover in Markdown files
- File tree with file operations, project search, terminal and command palette
- Editor grid with drag and drop
- Terminals as tabs in the grid, next to files, and a menu on tabs
- Tabs belong to their folder and come back when it is opened again
- Git: authors of lines, history, changes, and a source control panel to stage, commit, push and pull
- Pictures in tabs, and SVG as picture and text side by side
- Jupyter notebooks: cells, outputs, Markdown and plots, run by the Python of the project, with Run All and the other usual commands above the cells and outputs you can select and copy
- Terminals can be resized and moved to the sides of the window with the mouse, and long lines wrap again
- Programs in the terminal can use the mouse
- Links in the terminal open with `⌘` and a click, or `Ctrl` and a click on Windows
- Your own commands in the palette: `/run`, `/lint`, `/format` and what you add to `"commands"`, depending on the open file, with flags passed on and suggested
- Zooming leaves the left edge of the text where it is
- A search typed right after opening a folder no longer comes back empty
- Completion after a dot in C and C++ no longer stops at guesses while clangd still reads the headers
- Windows version with Direct3D, VS Code's Windows shortcuts and PowerShell in the terminal (`docs/windows.md`)
- System-specific code gathered in one place (`docs/porting.md`)
