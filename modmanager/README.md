# Total War Mod Manager (Rome 2)

Ships with the Rome 2 Engine Performance Fix (Steam Workshop item 3826423359, next to `dinput8.dll`). It takes the place
of CA's launcher at `launcher\launcher.exe` (CA's is kept as `launcher_ca.exe`), so Steam's Play button opens it: the mod
list of Total War: ROME II with presets, search, drag to reorder, export and import with Workshop links, a list code for
multiplayer, and CA's launcher one click away. With Sol Invictus's 64-bit Rome 2 installed, a 32-bit | 64-bit switch
picks the game Play starts (its Play writes the ticked mods into 64-bit Rome 2's own `mod_list.txt`), and a button opens
64-bit Rome 2's own window. One source with the Attila fix's Mod
Manager (`-DROME2` picks Rome 2); `src/game.h` holds what differs between the two games.

## Files
- `src/twmm.c` and the `src/*.inc` it includes: the mods on this PC, lists, presets, Steam (through the game's own
  `steam_api.dll`), Workshop updates, the window, Play, install and uninstall (`--install`, `--uninstall`, used by the
  engine fix's `install.bat` / `uninstall.bat` and its DLL).
- `res/`: the version resource, manifest and icon.
- `update.c`, `version.h`: the engine fix's Workshop self-update, which Play runs.

## Building
With [llvm-mingw](https://github.com/mstorsjo/llvm-mingw) 20261006 (UCRT, x86_64 host) on `PATH`, in this folder:

```
sh build.sh
```

The exe lands in `build/TotalWarModManager.exe`. It is the released exe (`TotalWarModManager.exe.sha256`) except for
the 8-byte build ID in its `.buildid` section: the linker derives the ID from the debug info,
which holds the folders it was built in. The code and data are the same byte for byte.

## License
See `../LICENSE`. Parts come from Sol Invictus's 64-bit Attila, used under the MIT licence (`SOL_INVICTUS_MIT.txt`).
