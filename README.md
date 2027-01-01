# Nib

A small, fast code editor for macOS, Windows and Linux, written in C++20 with a thin system layer: Cocoa and Metal, Win32 and Direct3D, or SDL and OpenGL. The code fills the window. The file tree, search, problems, terminal and command palette float in only when you call them, on VS Code's shortcuts.

![Dark theme](docs/dark.png)
![Light theme](docs/light.png)

## Speed

![Start time, memory and processor work of Nib, Zed and VS Code](docs/speed.png)

Measured in December 2026 on one MacBook Air (M4, 24 GB), with new profiles, no extensions and language servers off. Zed needs a little less memory for a normal project. How soon Zed shows the text could not be measured, and typing delay was not compared. The work of VS Code includes what it does in the background after the start.

## Install

Download Nib from the [releases](../../releases): a disk image for macOS 14 or later, on Apple silicon and Intel, a zip file for Windows, and an AppImage for Linux. The [changelog](CHANGELOG.md) tells what is new.

Nib is not notarized by Apple, so macOS refuses to open it the first time. Then go to System Settings › Privacy & Security and choose "Open Anyway".

This page describes the macOS version. [Nib on Windows](docs/windows.md) and [Nib on Linux](docs/linux.md) say what is different there.

## The `nib` command

In Nib's own terminal, `nib` is there from the start and opens things in the same window. For every other terminal, run `Install the nib Command for Terminals` from the command palette (`⇧⌘P`) once. It puts a link into `/opt/homebrew/bin`, `/usr/local/bin` or `~/.local/bin`, whichever can be written to first. There, `nib` uses the window you used last, or starts Nib.

| Command | |
|---|---|
| `nib file.cpp` | Opens a file; one that does not exist is a new one |
| `nib file.cpp:12:5` | Goes to a line and column |
| `nib folder`, `nib .` | Opens a folder |
| `nib a.cpp b.cpp` | Opens several |
| `nib --new folder` | Opens a new window |
| `nib --wait file` | Returns when the file is closed |

To write commit messages in Nib:

```bash
git config --global core.editor "nib --wait"
```

## Other computers

`SSH: Connect to Host…` in the command palette opens a folder on another computer, with its files, terminals, commands, search, Git, language servers, notebooks, tests and debugger, and `nib ssh host:/folder` does the same from a terminal. It uses your `ssh` with its keys and settings, and works with Linux, Windows and Macs. [docs/ssh.md](docs/ssh.md) tells how it works and what Nib puts on the other computer.

`Containers: Reopen Folder in Container` does the same in the container a project describes in its `devcontainer.json`, and `Containers: Attach to Container…` in any other. It takes Docker. [docs/containers.md](docs/containers.md) tells what is supported.

## Build and run

You need Xcode's command line tools and CMake.

```bash
cmake -S . -B build && cmake --build build -j8 && open build/Nib.app
```

Add `-DNIB_HELPERS=ON` to connect to other computers and containers; it downloads Zig (100 MB) into the build folder.

### Releases

1. Set the version in `CMakeLists.txt` and describe it under the same number in `CHANGELOG.md`. That text becomes the release notes.
2. Push to `main` and wait until the macOS, Windows and Linux workflows pass.
3. Push a tag with that version: `git tag v0.2.0 && git push origin v0.2.0`.

GitHub then builds and tests all three versions again and publishes them only if everything passes. Starting the Release workflow by hand does the same without publishing.

## Languages

| Language | Errors and warnings | Completion, hover, go to definition, rename |
| --- | --- | --- |
| C, C++ | clangd | clangd |
| Python | Pyright and Ruff | Pyright |
| Common Lisp | SBCL's compiler | Words from open files; go to definition finds `def…` forms in open files |
| LaTeX | chktex | digestif for commands, environments and packages; Nib finds labels and citation keys across the project. No rename |
| BibTeX | Repeated keys and entries that never end | Words from open files |

Where the server offers it:

- **Quick fixes**: `⌘.`, or the button when you rest the pointer on an error, lists repairs and refactorings. `⇧⌥O` sorts the imports.
- **Parameter hints** appear while you type the arguments of a call. `⇧⌘Space` asks for them, `↑↓` go through overloads. `editor.parameterHints.enabled` turns them off.
- **Symbols of the project**: `⌘T`.

Install the tools with `brew install ruff pyright sbcl`. clangd comes with Xcode, chktex and digestif with a full MacTeX or TeX Live. JSON, JavaScript, TypeScript, Rust, Go, shell, Markdown and others get highlighting only, unless you add a language server under `languages`.

- **C and C++**: clangd reads `compile_commands.json` or `compile_flags.txt` from your project. Without either, headers that contain C++ are treated as C++20.
- **Lisp**: compiling a Lisp file runs its macros, so SBCL runs in a macOS sandbox with no network and no write access outside a temporary folder.
- **Python**: Code inside f-strings is coloured, completed and paired like any other. Pyright and Ruff check against your project's version, shown in the pill at the bottom right. It comes from `.venv` or `venv`, then `.python-version`, then `requires-python` in `pyproject.toml`. A version set for Pyright or Ruff in the project's own configuration wins. Pyright needs that Python version installed; Nib tells you if it is missing. Packages in the virtual environment are picked up. Nothing from the project is run to find this out.
- **LaTeX**: chktex marks unmatched braces and environments as errors and typesetting advice as information. Turn single warnings off in `~/.chktexrc`; one inside the project is ignored, because it could make chktex write files. To build a PDF, run `latexmk -pdf main.tex` in the terminal.
- **Editor grid** ([picture](docs/grid.png)): drag a file from the tree, a tab, or a file from the Finder to an edge of a pane to split it there, or to the middle to open it in that pane. Every pane holds any number of tabs, files and terminals alike; what you open goes to the pane you used last. Right-click a tab for a new file or terminal beside it, splitting and closing the others. A tab moves; hold `⌥` to leave a copy. Drop on the tab strip to change the order, press Escape to cancel. Drag the line between panes to resize them, double-click it to make them equal. The layout comes back at the next start. Keys: `⌘\` splits right, `⌘K ⌘\` splits down, `⌘1` to `⌘8` and `⌘K` with `⌘` and an arrow choose a pane, `⌃⌘→` and `⌃⌘←` move the tab.
- **Folding**: `⌥⌘[` folds the block at the caret and `⌥⌘]` unfolds it, as does the arrow beside the line. `⌘K ⌘0` folds everything, `⌘K ⌘J` unfolds it, `⌘K ⌘1` to `⌘7` go by depth, `⌘K ⌘/` takes all block comments, and `⌘K ⌘,` makes a fold from the selection. Blocks come from the indentation, brackets, `#region` comments and Markdown headings.
- **Snippets**: those for C, C++, Python, Lisp and LaTeX show among the suggestions. Tab goes to the next place to fill in, `⇧Tab` back, Escape leaves. `Configure Snippets` in the command palette opens a file for your own, in VS Code's format; the `.code-snippets` files in a project's `.vscode` folder count as well.
- **Word wrap**: `⌥Z` wraps the long lines of a tab at its edge, or stops doing so. `editor.wordWrap` sets it for all files; Markdown wraps from the start. With `editor.centeredLayout`, lines wrap at the edge of the centred column. The arrows, Home and End then go by the rows you see.
- **Replace in files**: `⇧⌘H`, or `Replace` in the search panel, shows what goes and what comes in every line. `↩` in the lower field replaces the chosen result and goes to the next, `⇧⌘↩` all in its file, and `⌘↩` everything after asking. `×` leaves a result out. With `.*` on, `$1` stands for the first group. Open files are changed as if you had typed it and saved, unless they had unsaved changes before; all others are written at once, byte for byte the same everywhere else. What changed since the search is left alone. `Undo Replace in Files` takes the last replacement back.
- **Unsaved changes**: Nib keeps a copy of them about once a second. After a crash or a power cut they are back in their tabs, still unsaved, new files included. The copies stay on your computer and go away when you save or quit.
- **Tab out**: Tab right before a closing bracket, a quote or `: ; , . = >` moves past it, in LaTeX also past `$`, `\)`, `\]` and `\right)`. In the indentation, at the end of a line and with a selection it stays a normal Tab. While suggestions are open, Tab accepts one.
- **Pictures** ([picture](docs/picture.png)): PNG, JPEG, GIF, WebP, HEIC, AVIF, TIFF, BMP, ICO, PSD and more open in a tab. Pinch, or hold Control and scroll, to zoom at the pointer; drag or scroll to move around; double-click switches between the whole picture and its real size; `⌘0` fits it in again. A GIF shows its first frame. An SVG opens as a picture as well: `⌘⇧V`, or "Edit as Text" at the bottom right, switches to its text, and `⌘K V` shows both side by side, where the picture follows your typing. Files and addresses an SVG refers to are not loaded.
- **Git** ([hover](docs/git-hover.png), [changes](docs/git-changes.png)): rest the pointer anywhere on a line to see who last changed it, when, and the commit message, with buttons for the whole commit and the file's history. A faint note after the caret's line and the pointer's line says the same in short. On a line you have not committed, or on a click on its coloured bar, the card shows the text before your change and can revert it.
- **Jupyter notebooks** ([picture](docs/notebook.png)): an `.ipynb` file opens as cells, with formatted Markdown, outputs, colours and plots. The buttons above the cells run all of them, restart the kernel, clear the outputs and add cells; `…` has the rest, such as running the cells above or below, restarting and running all, and hiding all outputs. `⇧↩` runs a cell and goes to the next, `⌃↩` runs it, `⌥↩` runs it and adds one below. Escape leaves the text, and single keys then work on whole cells as in VS Code: `A` and `B` add one above or below, `M` and `Y` change it to Markdown or code, `D D` deletes, `X` `C` `V` cut, copy and paste, `Z` undoes, `⌥↑↓` moves, `1` to `6` make a heading, `O` folds the output, `S` saves, `F` finds, `P` opens the command palette, Space scrolls, `I I` interrupts, `0 0` restarts. Drag over an output or a formatted cell to select its text and copy it with `⌘C`; double-click takes a word of an output, triple-click a line, and `Copy Output` in the right-click menu everything. Undo, search, multiple cursors, completion, errors and formatting (Ruff) work across cells, and git shows changed cells instead of JSON. Cells run in the Python of the project, which needs the package `ipykernel`; Nib offers the command that installs it. Nothing runs until you ask. Saving changes only what you changed. LaTeX formulas in Markdown and in outputs such as those of SymPy are typeset (see below). On a Mac, videos in outputs play in the cell, such as Matplotlib's `HTML(animation.to_html5_video())` and `Video("film.mp4")`: click the picture to start or stop it, and drag the slider. One that a cell has just made starts by itself if its code says so. Other HTML, such as charts with scripts, shows as its text with a button that opens it in your browser, where its scripts run; `Open Output in Browser` in the right-click menu does it for any HTML output. Interactive widgets and pictures from the web are not shown.
- **Terminal**: drag its upper edge to change the height, double-click the edge for the usual size. Drag a terminal by its name to the left or right side of the window, or the empty space beside the names to take all of them along; on a side, the inner edge changes the width. Programs that use the mouse, such as Vim with `mouse=a`, tmux or htop, get clicks, drags and scrolling; hold `⇧` to select text there instead. `terminal.mouseReporting` turns this off. `⌘`-click opens links, web pages in the browser and files in Nib. A new terminal always starts at the bottom, and on the computer or in the container the open folder is on. `Move Terminal to the Left`, `Right` and `Bottom` are in the command palette as well.
- **Terminal in the grid**: drag a terminal by its name onto a pane, to an edge to split it or to the middle or the tab strip to add it as a tab. From then on it is a tab like any other; drag it to the edge of the window to make it a panel again. `New Terminal in This Pane`, `New Terminal to the Side` and `Move Terminal into This Pane` are in the command palette, and splitting a pane that shows a terminal starts another one. Such a terminal belongs to its folder: it goes on running while another folder is open. After a restart a new shell takes its place.
- **Source control** ([picture](docs/source-control.png)): `⌃⇧G`, or the branch symbol above the file tree, shows what is staged and what is not. Click a file for its changes, `+` stages it, `−` takes it back, the arrow discards its changes after asking (new files go to the Trash). Write a message and press `⌘↩` to commit; with nothing staged, that commits everything. Push and Pull buttons appear when the branch and its remote differ, as far as the last fetch knows (`Git: Fetch` in the command palette looks again). Pull only fast-forwards. Keys in the list: arrows, Enter opens, Space stages, `⌘⌫` discards. Changed files are coloured in the tree, too. A click on the branch, at the top of the panel, switches to another one; `Git: Create Branch…`, `Merge Branch…`, `Rebase onto a Branch…` and `Delete Branch…` are in the command palette. `⌘K ⌥⌘S` stages the selected lines or the change at the caret, `⌘K ⌘N` takes them back.
- **Commit graph** ([picture](docs/commit-graph.png)): `⌥⌘G`, or the first symbol at the top of source control, shows every branch, remote branch, tag and stash as coloured lines, with your uncommitted changes on top. The arrows walk through it and `⌘F` searches by message, author or commit number. A commit you select shows its message and files beside the graph; a click on a file shows what changed. A double-click on a branch checks it out. Right-click a branch, tag, stash or commit to merge, rebase, cherry-pick, revert, reset, rename, delete, push or pull, or drag one branch onto another to merge or rebase. Before something could be lost Nib asks, and says how many commits and files it concerns; it also warns before it rebases commits that are at the remote already.
- **Merge editor** ([picture](docs/merge-editor.png)): click a file with conflicts in source control. Your side and the other one stand next to each other, the result below. `Take` puts a side into the result, both are possible in the order you click them, and you can type in the result and undo as usual. `Finish` saves and stages the file once no conflict is left. The buttons above each conflict in the text still work, and a right-click on the file takes one side for all of it. A rebase, cherry-pick or revert that stopped is continued, skipped or given up at the top of source control.
- **Git pages**: `⌘K ⌘D` compares the file with the last commit (it follows your typing), `⌘K ⌘H` lists the file's history across renames, `⌘K ⌘G` opens the commit of the line, `⌘K ⌘B` puts authors beside the text, `⌘K ⌘R` reverts the change at the caret. On a page of changes, `⌥F5` goes to the next change and Enter or a double-click opens the file there. Looking at a repository never runs programs named in its own git settings. Staging, discarding, committing, pushing and pulling work as in the terminal, hooks and filters included, so use them only in repositories you trust.
- **Markdown preview**: `⇧⌘V` shows a Markdown file formatted, `⌘K V` shows it beside the text, where it follows your typing and scrolling. A double-click in it goes to that line of the text.
- **Tests**: the tick above the file tree lists the tests of the project, those of pytest and unittest, and those of CTest in a build folder. Finding them only reads files; nothing runs until you say so. `⌘; A` runs all, `⌘; F` those in this file, `⌘; C` the one at the caret, `⌘; E` those that failed, `⌘; L` repeats the last run. Failures show beside the line and in the panel.
- **Debugger**: `F9` or a click beside the line number sets a breakpoint, `⇧F9` one with a condition. `F5` starts, and asks what if there is a choice: a C or C++ program of a CMake project, the open C or C++ file by itself, the open Python file, or an entry of `.vscode/launch.json` for these languages. `F10` steps over, `F11` into, `⇧F11` out, `F6` pauses, `⇧F5` stops. The panel shows variables, expressions to watch, the call stack and breakpoints; rest the pointer on a name to see its value. C and C++ use `lldb-dap`, which comes with Xcode's command line tools. Python uses `debugpy` from the project, or Nib asks to install it into a folder of its own. Starting a program runs it, so do that only in projects you trust.
- **Vim**: `Vim: Turn On or Off` in the command palette gives you normal, insert and visual mode with operators, text objects, registers, marks, macros, `.`, search and the common `:` commands such as `:w`, `:%s/a/b/g` and `:12`. With word wrap on, `j` and `k` go by the rows you see. There is no visual block mode.
- **LaTeX typing**: finishing `\begin{name}` adds the matching `\end{name}`, and so do an environment picked from the list and Enter inside the braces. `\[`, `\(`, `\{` and `\left(` get their closers. Enter in `itemize` and `enumerate` starts the next `\item`; on an empty item it ends the list. `editor.autoClosingBrackets` turns the added closers off.
- **LaTeX previews** ([picture](docs/latex-preview.png)): hover over a formula, `tikzpicture`, `tikzcd`, `circuitikz`, `forest` or `tabular` to see it typeset, or over `\includegraphics` to see the picture. `⌘K ⌘I` does the same at the caret. The preamble comes from the document, its `% !TeX root`, or the file that includes it. Nib compiles with pdfLaTeX, or with XeLaTeX or LuaLaTeX if the preamble or `% !TeX program` asks for it, in a sandbox without network, shell commands or write access to your files.
- **Formulas in Markdown** ([picture](docs/markdown-math.png)): `$…$` in the text, `$$…$$` on its own and environments such as `\begin{align}` are typeset in the formatted cells of notebooks. In `.md` files and in a cell you are editing, hover over a formula to see it, or press `⌘K ⌘I`. `\newcommand`, `\def` and `\DeclareMathOperator` count for the whole notebook or file. This uses the LaTeX on your Mac, in the same sandbox as the previews; without it, and for formulas LaTeX does not understand, the source is shown. Copying gives the source. `markdown.math.enabled` turns it off.

## Shortcuts

The defaults are VS Code's. The ones used most:

| Keys | Action | Keys | Action |
| --- | --- | --- | --- |
| `⌘P` | Go to file (`:12` line, `@` symbol, `>` command) | `⇧⌘P` | All commands |
| `⌘B` / `⇧⌘E` | File tree | `⌃`` ` or `⌘J` | Terminal |
| `⇧⌘F` / `⇧⌘H` | Search / replace in files | `⇧⌘M` | Problems |
| `⌥Z` | Word wrap | `⌘,` | Settings |
| `⌘F` / `⌥⌘F` | Find / replace | `⌘\` | Split editor |
| `⌘D` / `⇧⌘L` | Select next / all occurrences | `⌥`-click, `⌥⌘↑↓` | More cursors |
| `⌥↑↓` / `⇧⌥↑↓` | Move / copy line | `⇧⌘K` | Delete line |
| `F12` / `⇧F12` | Definition / references | `F2` | Rename symbol |
| `F8` | Next problem | `⌃Space` | Suggest |
| `⇧⌥F` | Format | `⌘K ⌘T` | Theme |
| `⌥⌘G` | Commit graph | `⌃⇧G` | Source control |
| `⌥F5` | Next git change | `⌘K ⌘S` | Edit shortcuts |
| `⌃`-wheel or pinch | Text size | `⌘+` `⌘-` `⌘0` | Larger, smaller, reset |
| `⌘.` | Quick fix | `⇧⌘Space` | Parameter hints |
| `⌘T` | Symbol of the project | `⌥⌘[` / `⌥⌘]` | Fold / unfold |
| `F5` / `F9` | Debug / breakpoint | `⌘; A` | Run all tests |
| `⌥⌘K` | Set or remove a bookmark | `⌥⌘L` / `⌥⌘J` | Next / previous bookmark |

Your own go in `~/.config/nib/keybindings.json`, in VS Code's format, with `when` clauses. A `-` before a command removes a default. On keyboards where a key needs `Shift` or `Option`, both ways work: `⌘/` is `⌘⇧7` on a German layout.

Tabs belong to their folder. Opening another folder puts them away, and they come back with their panes when you return. Nib asks about unsaved changes first.

### In the file tree

Drag a file or folder onto another folder to move it there; hold `⌥` to copy it. A closed folder opens when you wait on it, and Escape cancels. Nib asks before it moves something (`explorer.confirmDragAndDrop`) and before it replaces a file, which then goes to the Trash. Files from the Finder are copied in. Dragged to the text, a file opens there.

Choose several with `⌘`-click, a range with `⇧`-click or `⇧↑↓`, and everything with `⌘A`; dragging, copying, cutting, duplicating and moving to the Trash then work on all of them. Escape lets go of them.

A click opens a file and leaves the keys with the tree; a double-click goes on to the text.

| Keys | Action | Keys | Action |
| --- | --- | --- | --- |
| `F2` | Rename | `⌘⌫` | Move to Trash |
| `⌘C` / `⌘X` / `⌘V` | Copy, cut, paste | `Space` / `↩` or `⌘↓` | Open and stay / go to the text |
| `⌥⌘C` / `⇧⌥⌘C` | Copy path / relative path | `⌥⌘R` | Reveal in Finder |
| `←` `→` | Close, open a folder | `⌃↩` | Open to the side |

VS Code for Mac renames with Enter. For that, add `{ "key": "enter", "command": "renameFile", "when": "filesExplorerFocus" }` to `keybindings.json`.

Right-click for the same and for new files and folders and duplicating. `Open in Default Program`, there and in the command palette, hands a file to the program your Mac uses for that kind; for a script, that may run it.

## Settings

`⌘,` opens `~/.config/nib/settings.json`. Comments and trailing commas are fine, and changes apply when you save. A project can override most settings in `.nib/settings.json`. It cannot set `commands`, `terminal.shell`, `ssh.program`, `ssh.arguments`, `containers.program`, `containers.arguments`, `notebook.python`, `lint.sbclPath`, `lint.chktexPath` or language `servers`, because a downloaded project could otherwise start programs on your Mac.

| Setting | Default | Values |
| --- | --- | --- |
| `editor.fontFamily` | `"SF Mono"` | Bundled: `JetBrains Mono`, `Commit Mono`, `IBM Plex Mono`, `Geist Mono`; or any installed font |
| `editor.fontSize` | `13` | 6 to 72; zooming updates it |
| `editor.lineHeight` | `1.65` | 1 to 3, times the font size |
| `editor.fontLigatures` | `true` | |
| `editor.tabSize` | `4` | 1 to 16 |
| `editor.insertSpaces` | `true` | |
| `editor.detectIndentation` | `true` | Follow the file's own style |
| `editor.formatOnSave` | `false` | |
| `editor.centeredLayout` | `true` | Centre the code in wide windows, and the cells of notebooks |
| `editor.centeredColumns` | `110` | 40 to 400 |
| `editor.wordWrap` | `"off"` | `"on"` at the edge, `"wordWrapColumn"` at that column, `"bounded"` at whichever comes first |
| `editor.wordWrapColumn` | `80` | |
| `editor.lineNumbers` | `"on"` | `"relative"`, `"off"` |
| `editor.rulers` | `[]` | Columns, such as `[80, 120]` |
| `editor.cursorStyle` | `"line"` | `"block"`, `"underline"` |
| `editor.cursorBlinking` | `true` | |
| `editor.renderWhitespace` | `true` | `false`, or `"selection"` for selected text only |
| `editor.renderLineHighlight` | `true` | |
| `editor.indentGuides` | `true` | |
| `editor.folding` | `true` | |
| `editor.showFoldingControls` | `"mouseover"` | The arrows beside the text: `"always"`, `"never"` |
| `editor.smoothScrolling` | `true` | |
| `editor.autoClosingBrackets` | `true` | |
| `editor.tabOut` | `true` | Tab moves past closing brackets, quotes and punctuation |
| `editor.autoIndent` | `true` | |
| `editor.quickSuggestions` | `true` | Suggest while typing |
| `editor.parameterHints.enabled` | `true` | |
| `editor.wordBasedSuggestions` | `true` | |
| `ui.fontFamily`, `ui.fontSize` | `"System"`, `13` | Panels and tabs |
| `terminal.fontFamily`, `terminal.fontSize` | editor font, `12` | |
| `terminal.mouseReporting` | `true` | Programs in the terminal can use the mouse |
| `terminal.shell` | your login shell | |
| `ssh.program`, `ssh.arguments` | `"ssh"`, `[]` | How [other computers](docs/ssh.md) are reached |
| `containers.program`, `containers.arguments` | `"docker"`, `[]` | How [containers](docs/containers.md) are reached and made |
| `notebook.python` | the project's Python | Runs the cells of notebooks |
| `files.autoSave` | `"off"` | `"afterDelay"`, `"onFocusChange"` |
| `files.autoSaveDelay` | `1000` | Milliseconds |
| `files.trimTrailingWhitespace` | `false` | |
| `files.insertFinalNewline` | `false` | |
| `files.exclude` | `.git`, `node_modules`, `__pycache__`, `.venv`, `.cache`, `.DS_Store` | Names such as `"dist"` or `"*.o"`, hidden from the tree, search and `⌘P`. Files ignored by git stay out of search and `⌘P` anyway |
| `theme.mode` | `"system"` | `"light"`, `"dark"` |
| `theme.light`, `theme.dark` | `"Lichen"`, `"Spruce"` | Any theme name; the ones listed under Themes are built in |
| `theme.overrides` | `{}` | Colours by theme name |
| `lint.enabled`, `lint.delay` | `true`, `500` | Milliseconds |
| `latex.hoverPreview` | `true` | Typeset formulas, drawings and tables on hover |
| `markdown.math.enabled` | `true` | Typeset formulas in notebooks and Markdown |
| `lint.sbclPath`, `lint.chktexPath` | `"sbcl"`, `"chktex"` | |
| `git.enabled` | `true` | Everything git, change marks beside the line numbers included |
| `git.blameLine` | `true` | Who last changed the line, as a note after it |
| `explorer.confirmDragAndDrop` | `true` | Ask before a drag in the file tree moves something |
| `git.blameHover` | `true` | The same on hover, with the full message |
| `plugins.disabled` | `[]` | Names of plugins to turn off |
| `markdown.preview.scrollWithEditor` | `true` | The preview beside the text scrolls along |
| `testing.python` | `"auto"` | `"pytest"`, `"unittest"` |
| `testing.saveBeforeTest`, `testing.buildFirst` | `true` | |
| `testing.exclude` | `node_modules`, `third_party`, `vendor`, `_deps` | Folders without tests of yours |
| `debug.buildFirst` | `true` | Build a CMake project before it starts |
| `debug.justMyCode` | `true` | Python: stay out of libraries |
| `debug.allowBreakpointsEverywhere` | `false` | Breakpoints in files of any language |
| `debug.lldbDap`, `debug.pythonAdapter` | `[]` | Another adapter, as a program and its arguments |
| `vim.enabled` | `false` | |
| `vim.ctrlKeys` | `true` | `Ctrl` keys such as `Ctrl+D` go to Vim |
| `vim.yankToClipboard`, `vim.highlightSearch` | `true` | |
| `todo.words` | `TODO`, `FIXME`, `HACK`, `XXX` | Highlighted in comments |
| `commands` | `/run`, `/lint`, `/format` | Your own commands, see below |
| `languages` | | Per language `tabSize`, `insertSpaces`, `formatOnSave`, `wordWrap`, `servers` |

## Your own commands

Open the palette with `⌘P` or `⇧⌘P` and type `/`. `/run`, `/lint` and `/format` (Python, with Ruff) are there from the start; `"commands"` in `settings.json` changes them and adds more:

```jsonc
"commands": {
  "run": {
    "python": "${python} ${file}",                  // a language
    "cpp": "cmake --build build && ./build/app",
    "*.test.py": "pytest ${file}",                  // a pattern for the name, or "src/*.py" for the path
    "*": "make run"                                 // every other file
  },
  "lint": { "cpp": "clang-tidy ${file}", "python": "ruff check ${file}" },
  "build": "make",                                  // the same for every file
  "format": { "cpp": ">editor.action.formatDocument" }  // > runs a command of Nib
}
```

The longest matching pattern wins, then the language, then `"*"`. Your lines are added to the built-in ones, and `""` takes one away. The file is saved first, then the line runs in a terminal in the project's folder. What you type after the name is passed on: `/run --fast` adds `--fast` at the end, or where the line has `${args}`. Nothing is checked, so a flag that does not exist gets its error from the program itself.

After `/lint` and a space, the palette suggests flags. `⇥` completes one, `↩` runs the command. Which ones it suggests is up to your settings, as a list or with a note for each:

```jsonc
"lint": {
  "python": {
    "run": "ruff check ${file}",
    "flags": { "--fix": "Repair what is safe to repair", "--select=": "Only these rules" }  // = waits for a value
  },
  "cpp": { "run": "clang-tidy ${file}", "flags": ["--fix", "--checks="] }
}
```

`/lint` and `/format` for Python have a few from the start. Leave out `"run"` to keep the line and only change its flags.

| Placeholder | |
| --- | --- |
| `${file}`, `${relativeFile}` | The open file, in full or from the project's folder |
| `${fileBasename}`, `${fileBasenameNoExtension}`, `${fileExtname}` | `main.cpp`, `main`, `.cpp` |
| `${fileDirname}`, `${workspaceFolder}` | The folder of the file, and of the project |
| `${lineNumber}` | Where the caret is |
| `${python}` | The project's Python, its virtual environment first |

Names with spaces and other special characters are quoted for you. For a shortcut, put the command in `keybindings.json`: `{ "key": "cmd+r", "command": "/run" }`.

## Themes

`⌘K ⌘T` lists every theme and previews each one as you move through the list.

| Theme | Kind | Look |
| --- | --- | --- |
| Spruce | dark, default | Deep green with apricot |
| [Soot](docs/theme-soot.png) | dark | Neutral near-black with lime |
| [Fjord](docs/theme-fjord.png) | dark | Deep blue with sky blue |
| [Peat](docs/theme-peat.png) | dark | Warm brown with ochre and brick |
| Lichen | light, default | Pale green-grey with rust |
| [Dark 2026](docs/theme-dark-2026.png) | dark | VS Code's 2026 default, with coloured bracket pairs |
| [Light 2026](docs/theme-light-2026.png) | light | Its light counterpart |

### Your own

Put a JSON file in `~/.config/nib/themes/`. Colours you leave out come from the built-in theme of the same `type`.

```json
{
  "name": "Harbour",
  "type": "dark",
  "background": "#10161d",
  "accent": "#7cc4ff",
  "syntax": { "keyword": "#7cc4ff", "string": "#b5d99c" }
}
```

- Interface: `background` `panel` `border` `text` `muted` `faint` `accent` `selection` `currentLine` `match` `shadow` `error` `warning` `info` `added` `modified` `deleted`, and optionally `cursor` (otherwise `accent`)
- `brackets`: a list of colours, used in turn by nesting depth. Without it all brackets look alike
- `syntax`: `plain` `keyword` `type` `function` `string` `number` `comment` `constant` `preprocessor` `operator` `bracket` `key` `builtin` (`int`, `char` and so on; otherwise `type`)
- `terminal`: a list of 16 ANSI colours

## Plugins

Much of Nib is a plugin that comes with it and can be turned off. `Plugins: Turn On or Off` in the command palette lists them.

| Plugin | What it does |
| --- | --- |
| Git | Source control, the commit graph, branches, merging, who wrote a line, history and changes |
| Debugger | For C, C++ and Python |
| Tests | Finds and runs those of pytest, unittest and CTest |
| Markdown Preview | A formatted page beside the text |
| Vim | Off until you turn it on with `Vim: Turn On or Off` |
| Notes in Comments | Highlights `TODO`, `FIXME` and others in comments. `Go to Note in Comments` lists those of the open file |
| Bookmarks | Marks lines to come back to. They move along with the text and are kept for each folder |
| EditorConfig | Follows a project's `.editorconfig`: indentation, trailing spaces, last line and line ends. This is stronger than your settings |

They run on a thread of their own, so a slow one never holds up typing.

### From others

Put a plugin's folder into `~/.config/nib/plugins`, then run `Plugins: Load Plugins from Others Again` and turn it on with `Plugins: Turn On or Off`. `Plugins: Show Folder for Plugins from Others` opens that folder.

Nib says what a plugin wants to do before it is turned on, and asks again if a new version wants more. A plugin from others is a WebAssembly file that runs confined: it can read the files you have open, but it has no network and never changes Nib's settings. Reading the rest of the folder, changing text, receiving your keys, starting a named program and running Nib's commands each need your agreement. One that hangs or breaks a rule is stopped, and Nib goes on.

[docs/plugins.md](docs/plugins.md) describes how it works, and [`sdk/template`](sdk/template) is a plugin to start your own from.

## Not planned

A minimap, live collaboration and a shop for plugins. [docs/roadmap.md](docs/roadmap.md) tells what was built in which order.

## Tests

```bash
cd build && ctest -j6
```

`tests/core_tests.cpp` covers the engine and talks to the real language servers. `tests/ui_tests.py` drives the whole app without a window. `tools/bench.py build/Nib.app` measures starting, opening files, typing and searching on a Mac. Add `-DNIB_SANITIZE=ON` to the CMake call to run both under the address and undefined behaviour sanitizers.

## Licence

Nib is under the [MIT License](LICENSE). The bundled fonts are under the SIL Open Font License; the texts are in `resources/fonts/licenses`. SF Mono is not bundled: it is read from macOS. The Windows and Linux versions draw SVGs with [LunaSVG](https://github.com/sammycage/lunasvg) and PlutoVG (MIT), which contain parts of the FreeType project; their texts are in its `resources/licenses`. Plugins from others run in [Wasmtime](https://github.com/bytecodealliance/wasmtime) (Apache License 2.0 with LLVM exception), whose text is there too. The Linux version uses [SDL](https://www.libsdl.org) (zlib licence). The helpers for SSH contain parts of musl, mingw-w64 and LLVM's libc++, whose texts are there as well.
