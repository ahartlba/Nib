#!/bin/sh
set -eu
cd "$(dirname "$0")"
../../sdk/template/build.sh "$PWD/guest.c" "$PWD/guest.wasm"
