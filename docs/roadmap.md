# Roadmap

What came between 0.1.0 and 0.2.0, by topic. Steps 5 and 6 came first, then 1, and the rest from the top.

1. **Every day** (built): word wrap, unsaved changes that survive a crash, replace in the whole project
2. **Language servers** (built): parameter hints, quick fixes, snippets, symbols of the whole project
3. **Git** (built): switch, create and merge branches, buttons for conflicts, stage parts of a file
4. **Folding** (built)
5. **Plugins, built in** (built): the interface in [plugins.md](plugins.md), with notes in comments, bookmarks and `.editorconfig` as the first three
6. **Plugins from others** (built): Wasmtime, permissions, a list to turn plugins on and off, a [template](../sdk/template)
7. **Linux** (built): a window with SDL 3, drawing with OpenGL, FreeType and HarfBuzz; files, programs and the terminal are shared with macOS. Built and tested on GitHub, and released as an AppImage
8. **More plugins that come with Nib** (built): Markdown preview, test panel, Vim mode
9. **Debugger** (built) as a plugin, for C, C++ and Python, over the Debug Adapter Protocol
10. **Other computers over [SSH](ssh.md)** (built): files, terminal, commands, Git, searching, language servers, notebooks, tests and the debugger on the other side, and `nib ssh host:/folder`
11. **[Containers](containers.md)** (built): the ones projects describe in `devcontainer.json`, and any other, over the same way as SSH

Not planned: a minimap, live collaboration, a shop for plugins.
