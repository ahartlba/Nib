# Changelog

## Unreleased

- Work on other computers over SSH: `SSH: Connect to Host…` opens a folder on a Linux, Windows or Mac computer, with its files, terminals, commands, search, Git, language servers, notebooks, tests and debugger. A lost connection comes back by itself, and `nib ssh host:/folder` opens a folder from a terminal
- Work in containers: `Containers: Reopen Folder in Container` builds and starts what a project describes in `devcontainer.json`, and `Containers: Attach to Container…` goes into any other, with everything that works over SSH
- Debugger for C, C++ and Python: breakpoints, stepping, variables, expressions to watch and the call stack, with `F5`
- Test panel for pytest, unittest and CTest
- Markdown preview, beside the text or in its place
- Vim mode, off until it is turned on
- Code folding
- Quick fixes with `⌘.`, parameter hints, symbols of the whole project with `⌘T`, and snippets with your own in VS Code's format; on Windows and Linux with `Ctrl`
- Git: switch, create, merge and delete branches, buttons for conflicts, and staging of single lines. Git is a plugin now and can be turned off
- Commit graph with `⌥⌘G`, on Windows and Linux `Ctrl+Alt+G`: all branches, tags and stashes as coloured lines. Check out, merge, rebase, cherry-pick, revert, reset, push and more from its menus, or drag one branch onto another
- Merge editor: both sides next to each other and the result below, with a switch for each conflict
- Rebase, cherry-pick and revert can be continued, skipped or given up, and changes can be stashed
- Linux version, as an AppImage
- Plots further down a notebook no longer stay blank when they are scrolled to, and plots on the screen no longer flash after a while in another app
- Search patterns such as `[\]x]` find what they should on macOS
- New files are found by search and quick open also when they appear while the folder is being read
- The search finds files that appeared after it was opened
- Docker is found when Nib is started from the Finder
- The terminal panel follows the folder: on another computer or in a container it shows a terminal from there, and tabs say where the others run
- Leaving Nib while it connects over SSH no longer leaves an empty folder among the temporary files
- Completion for C and C++ no longer stays with plain words when clangd takes long to start
- Searching in files with a pattern no longer misses a result now and then on macOS
- Word wrap with `⌥Z`, on Windows `Alt+Z`, and `editor.wordWrap`; Markdown wraps from the start
- Unsaved changes come back after a crash
- Replace in files with `⇧⌘H`, on Windows `Ctrl+Shift+H`: a preview in every line, one result, one file or everything at a time, and `Undo Replace in Files`
- Search in files also finds what is not saved yet, and marks the right place in files that start with a byte order mark
- Plugins from others, as WebAssembly files that run confined. Nib says what a plugin wants to do before you turn it on. `sdk/template` is one to start your own from
- Plugins, those that come with Nib can be turned off with `Plugins: Turn On or Off`:
  - `TODO`, `FIXME` and others are highlighted in comments and can be listed
  - Bookmarks with `⌥⌘K`, `⌥⌘L` and `⌥⌘J`, on Windows `Ctrl+Alt` with the same letters; kept for each folder
  - `.editorconfig` files decide about indentation, trailing spaces, the last line and line ends
- `nib` command for terminals: `nib file.cpp:12`, `nib folder`, `nib --new`, and `nib --wait` as Git's editor. It works at once in Nib's terminal and opens things in the same window; `Install the nib Command for Terminals` in the command palette makes it known everywhere
- Files and folders move by dragging them in the file tree, with `⌥` they are copied, and files from the Finder can be dropped there
- Several files can be chosen in the file tree, with `⌘` or `⇧` and a click or `⇧` and the arrows, and then moved, copied or deleted together
- `Open in Default Program` opens a file in the program the system has for it
- VS Code's keys for renaming, deleting, copying, cutting and pasting in the file tree
- A click in the file tree opens the file and leaves the keys with the tree, as in VS Code; a double-click goes on to the text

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
