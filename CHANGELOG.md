# Changelog

## Unreleased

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
