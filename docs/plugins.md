# Plugins

Both ways below are built. The interface is [`sdk/nib_plugin.h`](../sdk/nib_plugin.h), which holds only what works today. Nib's own plugins are in [`src/plugins`](../src/plugins), and [`sdk/template`](../sdk/template) is one to start from.

## The idea

One interface, two ways to run a plugin:

| | Comes with Nib | From anyone else |
|---|---|---|
| Built as | part of Nib | one WebAssembly file, the same for macOS, Windows and Linux |
| Speed | a normal function call | compiled to machine code when it starts; see the numbers below |
| A mistake in it | can crash Nib, so it is tested like Nib | ends the plugin, not the editor |
| Can reach | what its `plugin.json` says | what its `plugin.json` says, enforced |

Both are built from the same source. Nib's own plugins therefore use exactly what others get, and a plugin can move from one side to the other without being rewritten. Plugins can be written in C, C++, Rust, Zig and other languages that compile to WebAssembly.

## Why it stays fast

1. **Nothing runs until it is needed.** Nib reads only `plugin.json` when it starts. The code is loaded at the first command, language or file the plugin names there.
2. **The window never waits.** Plugins run on a thread of their own. They hand over results, and Nib draws the newest ones it has. Keys for a plugin such as Vim mode go there and back in order: the next one waits until everything the last one led to is done.
3. **Whole arrays, few calls.** A plugin gets thousands of lines, or hands over thousands of marks, in one call. No struct holds a pointer, so an array is copied as it is.
4. **Old results stay useful.** Every result says which revision of the file it belongs to. Nib moves marks along with later edits, so nothing flickers. An edit for an old revision is refused as a whole.
5. **Only what changed.** `NIB_DOC_CHANGE` names the changed lines, quick changes arrive as one, and `NIB_VIEW` tells what is visible.
6. **Panels are data.** A plugin describes rows, Nib draws the visible ones. They look right in every theme.

Measured on an Apple silicon Mac, with Nib's three plugins running on a C++ file of about 70,000 lines (3.8 MB), once built in and once confined. The results are identical.

| | Built in | Confined |
|---|---|---|
| What the window does for them at each key | 0.001 ms | 0.001 ms |
| From a key to the new marks | 0.08 ms | 0.10 ms |
| Going through all comments of the file | 24 ms | 26 ms |
| Starting all three, on their own thread | 5 ms | 16 ms |

## A plugin

A folder with a `plugin.json`. Those that come with Nib are in [`resources/plugins`](../resources/plugins), those of others in `~/.config/nib/plugins`:

```json
{
  "name": "bookmarks",
  "title": "Bookmarks",
  "version": "1.0.0",
  "api": 1,
  "code": "bookmarks.wasm",
  "start": ["command", "file"],
  "commands": [{ "id": "bookmarks.toggle", "title": "Toggle Bookmark" }],
  "keybindings": [{ "key": "alt+cmd+k", "windows": "ctrl+alt+k", "command": "bookmarks.toggle", "when": "editorTextFocus" }],
  "settings": { "bookmarks.colour": "accent" },
  "permissions": { "files": "read", "names": [".editorconfig"], "edit": true, "commands": ["workbench.action.files.save"] }
}
```

`code` is the WebAssembly file, for plugins from others. `start` can be `command`, `file`, `language:python` or `always`. A command always starts its plugin. Commands and settings have to begin with the name of the plugin, and keys can only run its own commands. `windows` is the key for Windows and Linux.

What else can be there:

| Entry | |
|---|---|
| `"panel": { "title": "Tests", "icon": "tests", "command": "tests.show" }` | A panel in the sidebar, filled with `nib_panel`, and the command that shows it |
| `"gutter": "Set a Mark"` | Clicks beside the line numbers come as `NIB_TOUCH`; the text says what they do |
| `"fileMenu": [{ "title": "History…", "command": "x.history", "when": "x.ready" }]` | Entries in the menu of the file tree. `nib_said` then tells the path, and `nib_context` sets what `when` asks for |

| Permission | What it allows |
|---|---|
| none | Reading the files that are open, marks, lists, messages, its own settings and storage |
| `"files": "read"` | Reading everything in the open folder |
| `"names": [".editorconfig"]` | Reading files of that name in the folders above an open file, also outside of the open folder |
| `"edit": true` | Changing open files, and how they are indented and saved |
| `"run": ["ruff"]` | Starting these programs, which are not confined |
| `"trash": true` | Moving files in the open folder to the trash |
| `"keys": true` | Receiving the keys pressed in a file |
| `"commands": ["…"]` | Running these commands of Nib, besides its own |

## What a plugin can do

| | Functions | Events |
|---|---|---|
| Read a file | `nib_text`, `nib_lines`, `nib_tokens`, `nib_info`, `nib_front`, `nib_read`, `nib_stamp` | `NIB_DOC_OPEN`, `_CHANGE`, `_SAVED`, `_CLOSE`, `NIB_SELECTION`, `NIB_VIEW` |
| Change it | `nib_edit`, `nib_select`, `nib_join`, `nib_option`, `nib_reload`, `nib_trash` | |
| Mark places: colours, lines, signs, dots, notes, buttons | `nib_marks` | `NIB_TOUCH` |
| Ask and tell | `nib_pick`, `nib_menu`, `nib_ask`, `nib_prompt`, `nib_toast`, `nib_status`, `nib_copy` | `NIB_PICK` |
| Show a panel, a card on hover, a page, formatted Markdown, colours in the file tree | `nib_panel`, `nib_field`, `nib_card`, `nib_page`, `nib_markdown`, `nib_files` | `NIB_PANEL`, `NIB_HOVER`, `NIB_CARD`, `NIB_PAGE` |
| Show a graph of points and lines with a bar and details, or two sides to choose from above a file | `nib_graph`, `nib_about`, `nib_sides` | `NIB_GRAPH`, `NIB_SIDES` |
| Take over the keys | `nib_keys`, `nib_again`, `nib_caret` | `NIB_KEY` |
| Run programs | `nib_run` for one that ends, `nib_start`, `nib_send` and `nib_end` for one to talk with | `NIB_RAN`, `NIB_OUTPUT` |
| Remember things | `nib_store`, `nib_stored`, `nib_setting`, `nib_set` | `NIB_SETTINGS` |

The header describes each of them. Nib's own plugins in C++ use [`kit.h`](../src/plugins/kit.h), which wraps the header; [`git.cpp`](../src/plugins/git.cpp) has a panel, pages and cards, [`debug.cpp`](../src/plugins/debug.cpp) talks to a program, and [`vim.cpp`](../src/plugins/vim.cpp) takes the keys.

Not possible yet: writing files that are not open, and drawing of one's own.

## Safety

- A plugin from others has no access to files, programs or the network but for what you agreed to. It can only call the functions in the header, and every place in memory it hands over is checked.
- Nib names the permissions when such a plugin is turned on. A new version that wants more is off until you agree again.
- It never changes Nib's own settings, not even with `edit`, because those decide which programs Nib starts.
- A project can never bring a plugin, turn one on or off, or agree to its permissions.
- One is stopped when it does not answer for 5 seconds, touches memory that is not its own, or asks for more than Nib can do. It can use 256 MB of memory and keep 8 MB in storage. Nib says why it was stopped; `Plugins: Load Plugins from Others Again` starts it again.
- All plugins from others share one thread, apart from Nib's own plugins. While one of them hangs, the others wait, but neither the window nor Nib's own plugins do.
- What this does not protect from: with `edit`, a plugin can write anything into the code you have open. A program named under `run` is a normal program and can do what you can do. Turn on only what you trust that far.

## What becomes a plugin

| In Nib itself | Plugins that come with Nib |
|---|---|
| Word wrap, folding, undo, crash recovery, coloured brackets | Notes in comments, bookmarks, `.editorconfig` |
| Search and replace | Git |
| Language servers, parameter hints, quick fixes, snippets | Markdown preview |
| Terminal, notebooks, pictures | Test panel, debugger, Vim mode |

The left side is what every key press goes through, or what the plugins themselves need. What some people do not want goes to the right, and each one can be turned off.

## What Nib needs for it

- **Wasmtime** runs the confined plugins. It is under the Apache licence, has ready-made libraries for all three systems, compiles to machine code, and can stop a plugin that hangs. It adds 19 MB to the app, which is more than the rest of Nib. It is a library of its own that is loaded only when a plugin from others starts, so it costs nobody else memory or time. CMake downloads it and checks its checksum; `-DNIB_WASM=OFF` builds Nib without it.
- A **copy of the text** on each plugin thread, kept up to date with the same edits. It exists only while a plugin that reads text is running.
