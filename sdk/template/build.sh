#!/bin/sh
# Builds plugin.wasm. Needs clang with WebAssembly and wasm-ld; Apple's clang has neither: brew install llvm lld
set -eu
cd "$(dirname "$0")"
clang=clang
[ -x /opt/homebrew/opt/llvm/bin/clang ] && clang=/opt/homebrew/opt/llvm/bin/clang
[ -x /usr/local/opt/llvm/bin/clang ] && clang=/usr/local/opt/llvm/bin/clang
"$clang" --target=wasm32 -std=c11 -O2 -mbulk-memory -nostdlib -Wall -I. -I.. -Wl,--no-entry -Wl,--strip-all "${1:-plugin.c}" -o "${2:-plugin.wasm}"
