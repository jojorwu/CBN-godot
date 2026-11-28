# Building, running, debugging

## Requirements (Windows x64)

- Visual Studio 2026 Build Tools with the C++ workload and its bundled vcpkg (or any vcpkg; set `VCPKG_ROOT`).
- CMake 3.28+, Git.
- Godot 4.7.
- Cataclysm-BN 0.13.0 source checkout (only its `src/` is used; never modified).
- `native/godot-cpp`: godot-cpp checkout matching Godot 4.7.

Linux is planned (plan.md stage 7) but not done: the bridge still uses WinAPI (`CreateThread`,
`TerminateProcess`, the profiler).

## Build

```powershell
cmake -S native -B native/build -G "Visual Studio 18 2026" -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DCBN_ROOT=D:/games/Cataclysm-BN-0.13.0
cmake --build native/build --config Release --target cbn_godot -- -m
```

- Output: `bin/cbn_godot.dll` (+ `.pdb`, needed for crash backtraces and the profiler).
- First build compiles ~1000 CBN files (>10 min). Afterwards only changed files rebuild — **except**
  `native/src/sdl_godot_shim.h`: it is force-included everywhere, touching it rebuilds all of CBN.
- Build from PowerShell. Git Bash rewrites MSBuild's `/m` into a path; use `-- -m`.
- vcpkg installs dependencies on the first configure (and again after `native/vcpkg.json` changes).
- Close the game before building: a running Godot locks `bin/cbn_godot.dll`.

## Run

Open the project in Godot and run `main.tscn`, or:

```powershell
& "D:\SteamLibrary\steamapps\common\Godot Engine\godot.windows.opt.tools.64.exe" --path D:\games\cbn-gotod
```

`CbnTerminal` properties:

- `base_path` — folder with CBN's `data/` and `gfx/` (default `res://cbn`; in an export, `cbn/` next to the exe).
- `user_dir` — where `config/`, `save/`, `mods/`, `debug.log` go (default `user://` =
  `%APPDATA%/Godot/app_userdata/CBN-Gotod`).

## Assets

`cbn/` holds CBN 0.13.0's data unchanged: `cbn/data` (JSON, mods, soundpacks, fonts), `cbn/gfx`
(tilesets), `cbn/lang/mo` (translations — taken from the official v0.13.0 release archive, the source
checkout has none). It has a `.gdignore`; Godot doesn't import it. Refresh from a checkout:

```
robocopy D:\games\Cataclysm-BN-0.13.0\data cbn\data /MIR
robocopy D:\games\Cataclysm-BN-0.13.0\gfx cbn\gfx /MIR
```

Extra soundpacks/tilesets: `cbn/data/sound`, `cbn/gfx` or `user://sound`, `user://gfx`.

## Export

No export preset is committed yet. After exporting, copy `cbn/` next to the executable. The window
icon and boot splash come from `icon.ico` / `icon.png` (`project.godot`); the `.exe` file icon needs
rcedit configured in Godot's editor settings.

## Debugging

- CBN log: `<user_dir>/config/debug.log`, also mirrored to the Godot output. The file keeps old runs;
  a run starts at its `C locale on startup` line.
- Mod sound diagnostics: `sound file not found` (debug.log), `CBN sound: failed to load` (Godot output).
- Crashes: CBN's own crash handler writes a backtrace using `bin/cbn_godot.pdb`.

## Profiling

Set `CBN_PROFILE=1` before starting Godot. A sampler suspends the game thread every ~1 ms, unwinds its
stack and every 10 s writes the busiest functions (inclusive and self) to `<user_dir>/profile.txt`. Idle
time (waiting for input) is skipped. `CBN_PROFILE=game` samples only while a game runs (no menus, no world load).

```bash
CBN_PROFILE=1 godot --path .
```

Reference timings (2026-11-10, stock mod set + own mods, 12-thread CPU): start to main menu ~2 s,
loading a saved world ~10 s to Lua `main` (2026-11-08: ~20.5 s; originally ~37 s). The 11-10 gain:
`JsonIn` reads the streambuf directly instead of `istream::get/peek` (`cbn_patched/json.cpp`) and the
loader's JSON file cache holds 64 files instead of 8 (`cbn_patched/init.cpp`). Biggest remaining costs:
tileset texture creation (~2.7 s). Mapgen setup (~2.7 s serial) and mapgen checks (~1.7 s serial)
run on the thread pool (`cbn_patched/mapgen/mapgen.cpp`); verified 2026-11-10 by a temporary checksum
over all 7658 set-up functions (equal parallel vs serial) and an identical error for a broken mapgen;
debug.log says `Mapgen checks: parallel pass found N issue(s)` when it falls back to the serial check.
`string_id` interning is thread-safe (`cbn_patched/string_id.cpp`), but the rest of data loading is
not: JSON object loading depends on order (`copy-from`, mod overrides) and factories are unlocked.
Farthest zoom-out (`Z`), 1920×1080, walking (2026-11-10): ~48k sprites a frame; Godot's frame 133 ms →
6 ms (screen viewport render 160 ms → 0.3 ms CPU / 1 ms GPU), game-thread `cata_tiles::draw` −45 %.
The pool (cores − 2 workers) is used in play: lighting, scent, submap loading, overmaps, saving.

### Tracy (all threads)

`CBN_PROFILE` sees only the game thread. For a timeline of the game thread, the CBN pool workers and
their `ZoneScoped` marks, build with Tracy (vcpkg feature `tracy`, on-demand client: zero cost until a
Tracy GUI connects). Toggling the option rebuilds every CBN file; use a separate build dir:

```powershell
cmake -S native -B native/build-tracy -DCBN_TRACY=ON
cmake --build native/build-tracy --config Release --target cbn_godot -- -m
```

Then start the game and connect the Tracy GUI (same Tracy version as the vcpkg port) to `localhost`.
Godot's own threads are not instrumented.
