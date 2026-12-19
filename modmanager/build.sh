#!/bin/sh
# Total War Mod Manager for ROME II, built with llvm-mingw 20261006 (its bin folder on PATH, or T=<that folder>).
# The same commands as the Mod Manager's own build: the same source gives the same exe, byte for byte.
#   sh build.sh  ->  build/TotalWarModManager.exe (shipped) and build/TotalWarModManager_syms.exe (the same with debug info)
# update.c and version.h beside this script: the engine fix's Workshop self-update, which the Mod Manager runs on Play.
set -e
cd "$(dirname "$0")"
T=${T:-$(dirname "$(command -v i686-w64-mingw32-clang)")}
mkdir -p build
"$T/i686-w64-mingw32-windres" -Ires "-DGAME_DESCRIPTION=\\\"Total War Mod Manager: mods, presets and Play for Total War: ROME II\\\"" res/launcher.rc -O coff -o build/res.o
# a fixed link time keeps the build the same byte for byte
"$T/i686-w64-mingw32-clang" -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-sign-compare \
    -ffunction-sections -fdata-sections -DROME2 -Isrc -I. src/twmm.c build/res.o -o build/TotalWarModManager_syms.exe \
    -mwindows -lgdiplus -ldwmapi -lshcore -lversion -Wl,--gc-sections -Wl,-Xlink=-timestamp:1795824000
"$T/llvm-strip" --strip-all -o build/TotalWarModManager.exe build/TotalWarModManager_syms.exe
python pe_checksum.py build/TotalWarModManager.exe
ls -l build/TotalWarModManager.exe
