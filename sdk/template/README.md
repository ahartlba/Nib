# A plugin for Nib

A working plugin to start from: it underlines a word that is there twice in a row.

1. Copy this folder and `nib_plugin.h` from the folder above to `~/.config/nib/plugins/repeats`. `Plugins: Show Folder for Plugins from Others` in Nib's command palette opens the right place.
2. Build it with `./build.sh`. On the Mac this needs `brew install llvm lld`. On Windows, with LLVM installed:

   ```
   clang --target=wasm32 -std=c11 -O2 -mbulk-memory -nostdlib -I. -Wl,--no-entry -Wl,--strip-all plugin.c -o plugin.wasm
   ```
3. Run `Plugins: Load Plugins from Others Again`, then `Plugins: Turn On or Off`.

Then give it a name of its own in `plugin.json`. Its commands and settings have to begin with that name.

After each build, `Plugins: Load Plugins from Others Again` starts the new version. `nib_toast` is the simplest way to see what a plugin does.

There is no C library; `nib_plugin.h` is all a plugin can call. Other languages work as well, as long as the file exports `memory`, `nib_place` and `nib_event`, and imports nothing but functions from `nib`.
