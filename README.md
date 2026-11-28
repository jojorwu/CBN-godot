# CBN-Gotod

Cataclysm-BN 0.13.0 running inside Godot 4.7 as a GDExtension. Plan: `plan.md`.

Documentation: [`docs/`](docs/README.md) — architecture, building, modding, guide for AI agents.

## Build (Windows x64)

Needs:

- Visual Studio 2026 Build Tools with the C++ workload and its bundled vcpkg (or any vcpkg; set `VCPKG_ROOT`).
- CMake 3.28+, Git.
- Godot 4.7.
- Cataclysm-BN 0.13.0 source checkout (unmodified; its `data/` is used at runtime).
- `native/godot-cpp`: godot-cpp checkout matching Godot 4.7.

```sh
cmake -S native -B native/build -G "Visual Studio 18 2026" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake" ^
  -DCBN_ROOT=D:/games/Cataclysm-BN-0.13.0
cmake --build native/build --config Release --target cbn_godot
```

vcpkg installs SDL3, SDL3_image, SDL3_ttf, sqlite3, zlib (static, `x64-windows-static`) on first configure.
Output: `bin/cbn_godot.dll`. The first build compiles ~1000 CBN files and takes a while.

vcpkg also brings mimalloc: C++ `new`/`delete` in the DLL go through it (`native/src/cbn_alloc.cpp`), since
CBN's data loading and mapgen spend much of their time allocating.

`native/cbn_patched/` holds patched copies of CBN source files, built instead of the originals (the CBN
checkout stays unmodified; changes are marked `cbn-gotod:`). `item_group.cpp`: item migrations no longer
re-walk every referenced item group, which took ~12 s of each world load.

Set the `CBN_PROFILE` environment variable to get a sampling profile of the game thread in
`<user_dir>/profile.txt` every 10 s.

## Run

Open the project in Godot and run `main.tscn`. Properties of the `CbnTerminal` root node:

- `base_path` — folder with CBN's `data/` and `gfx/` (default `res://cbn`, see Assets).
- `user_dir` — where `config/`, `save/`, `debug.log` go (default `user://`, i.e.
  `%APPDATA%/Godot/app_userdata/CBN-Gotod`).

## Assets

`cbn/` holds CBN 0.13.0's game data unchanged: `cbn/data` (JSON, mods, soundpacks, fonts) and
`cbn/gfx` (tilesets). It has a `.gdignore`, so Godot doesn't import it; CBN reads the files directly.
Refresh it from a CBN checkout with:

```
robocopy D:\games\Cataclysm-BN-0.13.0\data cbn\data /MIR
robocopy D:\games\Cataclysm-BN-0.13.0\gfx cbn\gfx /MIR
```

Extra soundpacks and tilesets go to `cbn/data/sound` and `cbn/gfx` (or `user://sound`, `user://gfx`).
An exported game looks for `cbn/` next to the executable: copy the folder there after exporting.

CBN's debug log is mirrored to the Godot output. When the game leaves its main menu, `CbnTerminal`
emits `game_exited(status)`; if nothing is connected to it, the scene tree quits with that status.

`cbn/lang/mo` holds the compiled translations. The CBN source checkout has none (`lang/po` is empty), so
they come from the official v0.13.0 release archive (`lang/mo` in any `cbn-*-v0.13.0` package).

## Sounds in mods

Drop `.ogg`/`.wav`/`.mp3` files into `<mod>/sound/` — no JSON, no rebuild. Details: [docs/modding.md](docs/modding.md).
