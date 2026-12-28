# Nib

A small, fast code editor for macOS and Windows, written in C++20 with a thin system layer: Cocoa and Metal, or Win32 and Direct3D. The code fills the window. The file tree, search, problems, terminal and command palette float in only when you call them, on VS Code's shortcuts.

![Dark theme](docs/dark.png)
![Light theme](docs/light.png)

## Install

Download Nib from the [releases](../../releases): a disk image for macOS 14 or later, on Apple silicon and Intel, and a zip file for Windows.

Nib is not notarized by Apple, so macOS refuses to open it the first time. Then go to System Settings › Privacy & Security and choose "Open Anyway".

This page describes the macOS version. [Nib on Windows](docs/windows.md) says what is different there.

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

## Build and run

You need Xcode's command line tools and CMake.

```bash
cmake -S . -B build && cmake --build build -j8 && open build/Nib.app
```

### Releases

1. Set the version in `CMakeLists.txt` and describe it under the same number in `CHANGELOG.md`. That text becomes the release notes.
2. Push to `main` and wait until the macOS and Windows workflows pass.
3. Push a tag with that version: `git tag v0.1.0 && git push origin v0.1.0`.

GitHub then builds and tests both versions again and publishes them only if everything passes. Starting the Release workflow by hand does the same without publishing.

## Languages

| Language | Errors and warnings | Completion, hover, go to definition, rename |
| --- | --- | --- |
| C, C++ | clangd | clangd |
| Python | Pyright and Ruff | Pyright |
| Common Lisp | SBCL's compiler | Words from open files; go to definition finds `def…` forms in open files |
| LaTeX | chktex | digestif for commands, environments and packages; Nib finds labels and citation keys across the project. No rename |
| BibTeX | Repeated keys and entries that never end | Words from open files |

Install the tools with `brew install ruff pyright sbcl`. clangd comes with Xcode, chktex and digestif with a full MacTeX or TeX Live. JSON, JavaScript, TypeScript, Rust, Go, shell, Markdown and others get highlighting only, unless you add a language server under `languages`.

- **C and C++**: clangd reads `compile_commands.json` or `compile_flags.txt` from your project. Without either, headers that contain C++ are treated as C++20.
- **Lisp**: compiling a Lisp file runs its macros, so SBCL runs in a macOS sandbox with no network and no write access outside a temporary folder.
- **Python**: Code inside f-strings is coloured, completed and paired like any other. Pyright and Ruff check against your project's version, shown in the pill at the bottom right. It comes from `.venv` or `venv`, then `.python-version`, then `requires-python` in `pyproject.toml`. A version set for Pyright or Ruff in the project's own configuration wins. Pyright needs that Python version installed; Nib tells you if it is missing. Packages in the virtual environment are picked up. Nothing from the project is run to find this out.
- **LaTeX**: chktex marks unmatched braces and environments as errors and typesetting advice as information. Turn single warnings off in `~/.chktexrc`; one inside the project is ignored, because it could make chktex write files. To build a PDF, run `latexmk -pdf main.tex` in the terminal.
- **Editor grid** ([picture](docs/grid.png)): drag a file from the tree, a tab, or a file from the Finder to an edge of a pane to split it there, or to the middle to open it in that pane. Every pane holds any number of tabs, files and terminals alike; what you open goes to the pane you used last. Right-click a tab for a new file or terminal beside it, splitting and closing the others. A tab moves; hold `⌥` to leave a copy. Drop on the tab strip to change the order, press Escape to cancel. Drag the line between panes to resize them, double-click it to make them equal. The layout comes back at the next start. Keys: `⌘\` splits right, `⌘K ⌘\` splits down, `⌘1` to `⌘8` and `⌘K` with `⌘` and an arrow choose a pane, `⌃⌘→` and `⌃⌘←` move the tab.
- **Tab out**: Tab right before a closing bracket, a quote or `: ; , . = >` moves past it, in LaTeX also past `$`, `\)`, `\]` and `\right)`. In the indentation, at the end of a line and with a selection it stays a normal Tab. While suggestions are open, Tab accepts one.
- **Pictures** ([picture](docs/picture.png)): PNG, JPEG, GIF, WebP, HEIC, AVIF, TIFF, BMP, ICO, PSD and more open in a tab. Pinch, or hold Control and scroll, to zoom at the pointer; drag or scroll to move around; double-click switches between the whole picture and its real size; `⌘0` fits it in again. A GIF shows its first frame. An SVG opens as a picture as well: `⌘⇧V`, or "Edit as Text" at the bottom right, switches to its text, and `⌘K V` shows both side by side, where the picture follows your typing. Files and addresses an SVG refers to are not loaded.
- **Git** ([hover](docs/git-hover.png), [changes](docs/git-changes.png)): rest the pointer anywhere on a line to see who last changed it, when, and the commit message, with buttons for the whole commit and the file's history. A faint note after the caret's line and the pointer's line says the same in short. On a line you have not committed, or on a click on its coloured bar, the card shows the text before your change and can revert it.
- **Jupyter notebooks** ([picture](docs/notebook.png)): an `.ipynb` file opens as cells, with formatted Markdown, outputs, colours and plots. The buttons above the cells run all of them, restart the kernel, clear the outputs and add cells; `…` has the rest, such as running the cells above or below, restarting and running all, and hiding all outputs. `⇧↩` runs a cell and goes to the next, `⌃↩` runs it, `⌥↩` runs it and adds one below. Escape leaves the text, and single keys then work on whole cells as in VS Code: `A` and `B` add one above or below, `M` and `Y` change it to Markdown or code, `D D` deletes, `X` `C` `V` cut, copy and paste, `Z` undoes, `⌥↑↓` moves, `1` to `6` make a heading, `O` folds the output, `S` saves, `F` finds, `P` opens the command palette, Space scrolls, `I I` interrupts, `0 0` restarts. Drag over an output or a formatted cell to select its text and copy it with `⌘C`; double-click takes a word of an output, triple-click a line, and `Copy Output` in the right-click menu everything. Undo, search, multiple cursors, completion, errors and formatting (Ruff) work across cells, and git shows changed cells instead of JSON. Cells run in the Python of the project, which needs the package `ipykernel`; Nib offers the command that installs it. Nothing runs until you ask. Saving changes only what you changed. LaTeX formulas in Markdown and in outputs such as those of SymPy are typeset (see below). HTML outputs as their text, interactive widgets and pictures from the web not at all.
- **Terminal**: drag its upper edge to change the height, double-click the edge for the usual size. Drag a terminal by its name to the left or right side of the window, or the empty space beside the names to take all of them along; on a side, the inner edge changes the width. Programs that use the mouse, such as Vim with `mouse=a`, tmux or htop, get clicks, drags and scrolling; hold `⇧` to select text there instead. `terminal.mouseReporting` turns this off. `⌘`-click opens links, web pages in the browser and files in Nib. A new terminal always starts at the bottom. `Move Terminal to the Left`, `Right` and `Bottom` are in the command palette as well.
- **Terminal in the grid**: drag a terminal by its name onto a pane, to an edge to split it or to the middle or the tab strip to add it as a tab. From then on it is a tab like any other; drag it to the edge of the window to make it a panel again. `New Terminal in This Pane`, `New Terminal to the Side` and `Move Terminal into This Pane` are in the command palette, and splitting a pane that shows a terminal starts another one. Such a terminal belongs to its folder: it goes on running while another folder is open. After a restart a new shell takes its place.
- **Source control** ([picture](docs/source-control.png)): `⌃⇧G`, or the branch symbol above the file tree, shows what is staged and what is not. Click a file for its changes, `+` stages it, `−` takes it back, the arrow discards its changes after asking (new files go to the Trash). Write a message and press `⌘↩` to commit; with nothing staged, that commits everything. Push and Pull buttons appear when the branch and its remote differ, as far as the last fetch knows (`Git: Fetch` in the command palette looks again). Pull only fast-forwards. Keys in the list: arrows, Enter opens, Space stages, `⌘⌫` discards. Changed files are coloured in the tree, too.
- **Git pages**: `⌘K ⌘D` compares the file with the last commit (it follows your typing), `⌘K ⌘H` lists the file's history across renames, `⌘K ⌘G` opens the commit of the line, `⌘K ⌘B` puts authors beside the text, `⌘K ⌘R` reverts the change at the caret. On a page of changes, `⌥F5` goes to the next change and Enter or a double-click opens the file there. Looking at a repository never runs programs named in its own git settings. Staging, discarding, committing, pushing and pulling work as in the terminal, hooks and filters included, so use them only in repositories you trust.
- **LaTeX typing**: finishing `\begin{name}` adds the matching `\end{name}`, and so do an environment picked from the list and Enter inside the braces. `\[`, `\(`, `\{` and `\left(` get their closers. Enter in `itemize` and `enumerate` starts the next `\item`; on an empty item it ends the list. `editor.autoClosingBrackets` turns the added closers off.
- **LaTeX previews** ([picture](docs/latex-preview.png)): hover over a formula, `tikzpicture`, `tikzcd`, `circuitikz`, `forest` or `tabular` to see it typeset, or over `\includegraphics` to see the picture. `⌘K ⌘I` does the same at the caret. The preamble comes from the document, its `% !TeX root`, or the file that includes it. Nib compiles with pdfLaTeX, or with XeLaTeX or LuaLaTeX if the preamble or `% !TeX program` asks for it, in a sandbox without network, shell commands or write access to your files.
- **Formulas in Markdown** ([picture](docs/markdown-math.png)): `$…$` in the text, `$$…$$` on its own and environments such as `\begin{align}` are typeset in the formatted cells of notebooks. In `.md` files and in a cell you are editing, hover over a formula to see it, or press `⌘K ⌘I`. `\newcommand`, `\def` and `\DeclareMathOperator` count for the whole notebook or file. This uses the LaTeX on your Mac, in the same sandbox as the previews; without it, and for formulas LaTeX does not understand, the source is shown. Copying gives the source. `markdown.math.enabled` turns it off.

## Shortcuts

The defaults are VS Code's. The ones used most:

| Keys | Action | Keys | Action |
| --- | --- | --- | --- |
| `⌘P` | Go to file (`:12` line, `@` symbol, `>` command) | `⇧⌘P` | All commands |
| `⌘B` / `⇧⌘E` | File tree | `⌃`` ` or `⌘J` | Terminal |
| `⇧⌘F` | Search in files | `⇧⌘M` | Problems |
| `⌘F` / `⌥⌘F` | Find / replace | `⌘\` | Split editor |
| `⌘D` / `⇧⌘L` | Select next / all occurrences | `⌥`-click, `⌥⌘↑↓` | More cursors |
| `⌥↑↓` / `⇧⌥↑↓` | Move / copy line | `⇧⌘K` | Delete line |
| `F12` / `⇧F12` | Definition / references | `F2` | Rename symbol |
| `F8` | Next problem | `⌃Space` | Suggest |
| `⇧⌥F` | Format | `⌘K ⌘T` | Theme |
| `⌥F5` | Next git change | `⌘K ⌘S` | Edit shortcuts |
| `⌃`-wheel or pinch | Text size | `⌘+` `⌘-` `⌘0` | Larger, smaller, reset |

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

`⌘,` opens `~/.config/nib/settings.json`. Comments and trailing commas are fine, and changes apply when you save. A project can override most settings in `.nib/settings.json`. It cannot set `commands`, `terminal.shell`, `notebook.python`, `lint.sbclPath`, `lint.chktexPath` or language `servers`, because a downloaded project could otherwise start programs on your Mac.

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
| `editor.lineNumbers` | `"on"` | `"relative"`, `"off"` |
| `editor.rulers` | `[]` | Columns, such as `[80, 120]` |
| `editor.cursorStyle` | `"line"` | `"block"`, `"underline"` |
| `editor.cursorBlinking` | `true` | |
| `editor.renderWhitespace` | `true` | `false`, or `"selection"` for selected text only |
| `editor.renderLineHighlight` | `true` | |
| `editor.indentGuides` | `true` | |
| `editor.smoothScrolling` | `true` | |
| `editor.autoClosingBrackets` | `true` | |
| `editor.tabOut` | `true` | Tab moves past closing brackets, quotes and punctuation |
| `editor.autoIndent` | `true` | |
| `editor.quickSuggestions` | `true` | Suggest while typing |
| `editor.wordBasedSuggestions` | `true` | |
| `ui.fontFamily`, `ui.fontSize` | `"System"`, `13` | Panels and tabs |
| `terminal.fontFamily`, `terminal.fontSize` | editor font, `12` | |
| `terminal.mouseReporting` | `true` | Programs in the terminal can use the mouse |
| `terminal.shell` | your login shell | |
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
| `commands` | `/run`, `/lint`, `/format` | Your own commands, see below |
| `languages` | | Per language `tabSize`, `insertSpaces`, `formatOnSave`, `servers` |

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

## Not there yet

Word wrap, code folding, quick fixes (`⌘.`), signature help while typing arguments, replace across files, a debugger, and extensions.

## Tests

```bash
cd build && ctest -j6
```

`tests/core_tests.cpp` covers the engine and talks to the real language servers. `tests/ui_tests.py` drives the whole app without a window. Add `-DNIB_SANITIZE=ON` to the CMake call to run both under the address and undefined behaviour sanitizers.

## Licence

Nib is under the [MIT License](LICENSE). The bundled fonts are under the SIL Open Font License; the texts are in `resources/fonts/licenses`. SF Mono is not bundled: it is read from macOS. The Windows version draws SVGs with [LunaSVG](https://github.com/sammycage/lunasvg) and PlutoVG (MIT), which contain parts of the FreeType project; their texts are in its `resources/licenses`.
