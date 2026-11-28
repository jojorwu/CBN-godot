# Working on this project (guide for AI agents)

Read [architecture.md](architecture.md) first. The project owner writes in Russian; answer in Russian.
Code, comments and docs are in English. The plan (`plan.md`) is in Russian.

## Hard rules

1. **Never edit the CBN checkout** (`D:\games\Cataclysm-BN-0.13.0`). To change a CBN source file, copy
   it to `native/cbn_patched/` (same file name), add the header comment and mark every change with
   `cbn-gotod:`. CMake builds the copy instead of the original. Mention the patch in docs/architecture.md.
2. **Don't touch `native/src/sdl_godot_shim.h` unless necessary**: any change (even a comment)
   rebuilds all ~1000 CBN files (>10 min). Put logic in `godot_sdl.cpp`.
3. **Keep `cbn_bridge.h` free of CBN and godot-cpp includes**: both sides include it.
4. Don't block or long-lock `cbn_bridge::state::mtx` on the Godot thread; the game thread uses it on
   every present and input poll.
5. Scope decisions already made by the owner (don't reopen): new Godot UI instead of curses layouts
   (but **agree on mockups before UI work** — the first Godot sidebar was reverted); Windows + Linux
   only, no Android; port all assets; keep Lua + sol2 with the 0.13.0 mod API; old saves don't matter.
6. Not a git repository: there's no history to fall back on. Look before overwriting or deleting.

## Tools

- **trail** (code map of the CBN sources, built in `D:\games\Cataclysm-BN-0.13.0\graft`):
  `trail skeleton <file>`, `trail grep`, `trail callers <symbol>`, `trail ask "<question>"`. Use
  `trail skeleton` before reading large CBN files (many are 3000–15000 lines).
- **Godot MCP** (`.mcp.json`): `run_project` (project path `D:\games\cbn-gotod`), `get_debug_output`,
  `stop_project`. Godot: `D:\SteamLibrary\steamapps\common\Godot Engine\godot.windows.opt.tools.64.exe`.
- **Context7**: fetch current docs for Godot 4.7 (`/godotengine/godot-docs`), godot-cpp
  (`/godotengine/godot-cpp`), SDL3, vcpkg packages before using their APIs. godot-cpp's generated API
  is the real reference: `native/build/godot-cpp/gen/include/godot_cpp/classes/*.hpp` (e.g. there is no
  `OS::get_exit_code`).

## Workflow

1. Read the code you touch and its callers (CBN: trail; ours: `native/src`).
2. Make the smallest change that solves the task; follow the surrounding style (CBN style: spaces
   inside parentheses, `auto f() -> T`, `const auto`). Mark known limits with
   `// shortcut: <limit>, <when to upgrade>`.
3. Build (PowerShell):
   `cmake --build native/build --config Release --target cbn_godot -- -m`
   — reconfigure with `cmake -S native -B native/build` after changing `CMakeLists.txt`/`vcpkg.json`.
   Write the build log to a file and grep it for ` error `; MSVC messages are localized (Russian).
4. Run with the Godot MCP or the Godot exe and check:
   - Godot output (errors appear as Godot errors),
   - `%APPDATA%/Godot/app_userdata/CBN-Gotod/config/debug.log` (only the part after the last
     `C locale on startup` line belongs to the latest run).
   - `logs/runs/` and `logs/errors/` in the project folder: one file per launch, errors separately,
     crash reports (`*_crash.log` + `.dmp`) of earlier runs.
5. Measure performance claims with `CBN_PROFILE=1` (see building.md) — before and after.
6. Update docs (`docs/`, and `plan.md` stage status if a plan stage moved) in the same change.

### Driving the game without a human

The main menu remembers the last world: pressing Enter on start opens *Load*, then picks the last world
and character. A temporary scene that instantiates `main.tscn` and sends a few `KEY_ENTER` events via
`Input.parse_input_event` (with timers) loads a save for timing. Delete such helper scenes afterwards.

## Pitfalls seen so far

- An unnoticed failed build leaves the **old DLL** in `bin/` — check the build exit code and the DLL
  timestamp before testing.
- Godot locks `bin/cbn_godot.dll` while running: stop the game before building.
- `std::filesystem::path::u8string()` returns `std::u8string` in C++23; convert explicitly.
- GDScript calls into the game (`post_call`) only run while CBN waits for input.
- Git Bash mangles `/m` for MSBuild; use PowerShell or `-- -m`.
- `cbn/` has `.gdignore`: Godot import settings don't apply to it, CBN reads the files directly.
