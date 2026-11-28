# Architecture

CBN-Gotod runs the unmodified Cataclysm-BN 0.13.0 engine (TILES build, the same code as the SDL
release) inside a Godot 4.7 process. CBN still thinks it owns an SDL window; a thin shim redirects its
frames, input, sound and idle waits to Godot. This is "phase A" of [`plan.md`](../plan.md); phase B
later turns CBN subsystems into Godot classes one by one.

```
 Godot main thread                          CBN game thread (64 MB stack)
 ─────────────────                          ─────────────────────────────
 CbnTerminal (Control)                      game_main()  [godot_sdl.cpp]
   _input ── key_event ──────┐                main_menu / game::do_turn ...
   _process ◄─ frame_batch ──┤                sdltiles.cpp (unmodified)
            ◄─ log_lines ────┤  cbn_bridge      │ SDL_* calls
   CbnAudio ◄─ sound_cmd ────┤  ::state         ▼
 CbnGame (Node)              │  (one mutex)   sdl_godot_shim.h  (#define SDL_X cbn_sdl_x)
   request_* ── post_call ───┘                  godot_sdl.cpp records draws, feeds input
   signals ◄── results                        cbn_sound.cpp (sdlsound.h on Godot audio)
```

## Processes and threads

- `CbnTerminal::_ready()` calls `cbn_bridge::start()`, which starts **one game thread** (`CreateThread`,
  64 MB stack: CBN recurses deeply in mapgen and Lua). It runs `game_main()` in `godot_sdl.cpp` — the
  same start-up sequence as CBN's `main.cpp`, then the main-menu / `do_turn` loop.
- Everything the two threads share is in `cbn_bridge::state` (`native/src/cbn_bridge.h`), guarded by one
  mutex. That header must not include CBN or godot-cpp headers: both sides include it.
- CBN can be started once per process (global state). When the game leaves its main menu,
  `CbnTerminal` emits `game_exited(status)`; with nothing connected, the tree quits.
- On Godot exit the DLL calls `TerminateProcess` (`register_types.cpp`): CBN's static destructors would
  otherwise wait forever for threads Windows already killed. Unsaved progress is lost, as in stock CBN
  when its window is closed.
- CBN's thread pool (`cata_thread_pool`) is sized once in `game`'s constructor. With
  `THREAD_POOL_WORKERS = 0` (auto) `game_main()` uses cores − 2 instead of CBN's cores − 1, leaving a core for
  Godot's main and render threads; the saved option stays 0. `debug.log` prints `Thread pool workers: N`.

## Rendering

1. `native/src/sdl_godot_shim.h` is **force-included into every CBN source** (`/FI`). It `#define`s
   SDL render, event, texture, joystick and cursor functions to `cbn_sdl_*` replacements implemented in
   `godot_sdl.cpp`. All files must see it, because inline SDL calls in CBN headers must resolve the same
   way in every translation unit (ODR).
2. CBN renders into a hidden **offscreen SDL window** with SDL's software renderer. Draw calls
   (`RenderTexture[Rotated]`, `FillRect`, `Rect`, `Point`, `Clear`) are recorded as `draw_cmd`s per render
   target. Draws aimed at the window or `display_buffer` are recorded only (SDL never draws them); small
   offscreen targets are still drawn by SDL too, because CBN reads them back on the CPU (sprite tinting,
   `dynamic_atlas`, minimap).
3. Each texture CBN creates gets a Godot `ImageTexture` mirror. Pixels come from the `SDL_Surface` at
   creation / whole-texture updates, or from a readback when a render target changed.
4. `SDL_RenderPresent` packs the commands for `display_buffer` plus texture uploads/frees into a
   `frame_batch`. `CbnTerminal::_process` takes all pending batches and replays them with
   `RenderingServer` canvas items into a viewport with `CLEAR_NEVER` — sdltiles only redraws dirty
   windows, so the viewport keeps the previous pixels. `_draw` stretches that viewport over the control.
   Draw order (`batch_order` in `godot_sdl.cpp`, game thread, at present): Godot batches consecutive
   sprites of one texture, but cata_tiles alternates atlases per tile. Each command gets a layer one above
   the earlier commands it may overlap (4 px grid); within a layer commands are sorted by
   blend/filter/clip/texture. `CbnTerminal::replay` makes one canvas item per blend/filter/clip run and
   one `canvas_item_add_triangle_array` per texture run in it, instead of a RenderingServer call per
   sprite. Same pixels (screenshots checked byte-equal), ~45k → a few hundred draw calls at the farthest
   zoom.
5. Atlases stay whole textures: CBN cuts every tile into its own texture when SDL renders in software
   (always, here); `cbn_patched/cata_tiles.cpp` turns that off and caps atlas chunks at 8192 px for
   Godot. `SDL_HINT_INVALID_PARAM_CHECKS=1` skips SDL's hash-table object validation on every call. The
   draw shims ask `SDL_GetRenderTarget` once per call (SDL 3.4 looks a texture property up by name there)
   and cache the target's list, the last source texture's mirror id and the screen list's capacity.
   shortcut: one `SDL_GetRenderTarget` per sprite remains (~5 % of `cata_tiles::draw`); shimming
   `SDL_SetRenderTarget` would remove it but means editing `sdl_godot_shim.h` (full rebuild).
6. Screenshots: `SDL_RenderReadPixels` on the window asks Godot for the viewport pixels.

Display options (`FULLSCREEN`, `VSYNC`) are copied on every present and applied to Godot's window:
`no` → windowed, `maximized` → maximized, `fullscreen` → exclusive fullscreen, `windowedbl` → borderless
fullscreen. Godot's stretch is disabled, so CBN renders at the window's native resolution (1:1 pixels).
`SCALING_FACTOR` still works: CBN renders a smaller buffer and `_draw` scales it up, as stock sdltiles
does. When CBN resizes its own window (changing `TERMINAL_X`/`TERMINAL_Y` in its options menu calls
`resize_term`), the Godot window follows, except in fullscreen where the monitor size wins. Window sizes
Godot asked for itself are ignored on the way back (they are the echo of a window drag).

## Input

Godot `_input` → `cbn_bridge::key_event` → `push_key` → the shim's `SDL_PollEvent` turns it into an SDL
event that `sdltiles.cpp` handles as usual. CBN takes **one input per `CheckMessages()` pass**; key echo
is dropped while the queue isn't empty and, on key release, the repeats still queued are dropped too
(otherwise held keys keep walking after release). Covered: keyboard, numpad without NumLock,
Shift/Ctrl+specials, mouse, wheel, IME composition, gamepad (buttons as events, d-pad/left stick through
a fake SDL joystick hat). The real SDL event queue is only pumped every 50 ms — it holds nothing but the
hidden window's bookkeeping.

## Calls from GDScript

`CbnGame` (`cbn_game.cpp`) exposes `request_player_info()` / `request_ui_state()`; answers come back as
the `player_info` / `ui_state` signals. Requests go through `cbn_bridge::post_call`, which runs the
function **on the game thread inside the `SDL_Delay` shim**, i.e. only while the game idles waiting for
input. During a long turn or mapgen there are no answers; cache the last one.

## Godot UI (option `GODOT_UI`)

A bool option on CBN's *Interface* page ("Новый интерфейс (Godot)", default on), added in `game_main()`
after the options load (then `options.json` is read again for its saved value). Off = CBN's classic UI,
unchanged. On:

- **HUD** (`ui/hud.gd`): health panel with a body figure, needs, weapon and load; round minimap; message
  log. Data: `request_ui_state()` → `cbn_bridge::query_hud()` (`cbn_ui_data.cpp`) as JSON plus a minimap
  `Image` (61×61 tiles, terrain/furniture/vehicle colors, seen creatures). The same call turns CBN's
  sidebar panels off (width 0, the map takes the window) or back on. The HUD shows only while the game
  screen is reached by the view walk below (`hud_on_top`): a curses window above the game hides it.
- **Views** (`cbn_bridge::set_view( json, owner )`): a CBN window (its `ui_adaptor` is the owner) publishes
  a JSON object Godot draws over it; CBN keeps all logic and input, the curses window still draws
  underneath. One view per window; the patched `ui_adaptor` destructor clears it. On every present and
  view change `publish_views()` (`godot_sdl.cpp`) walks CBN's window stack from the top
  (`cbn_ui_stack()`, `cbn_patched/ui_manager.cpp`) and shows views down to the first window Godot doesn't
  draw: a curses popup keeps its curses context below it. The game screen counts as drawn (HUD).
  `CbnGame.get_view(seq)` returns the shown views, bottom first; `ui/ui.gd` makes one node per view.
  - `loading` (`cbn_patched/loading_ui.cpp`, `init.cpp`): context, entry, index/count, per-file progress
    of each mod and CBN's loading image (from the world's mods, drawn to cover the screen).
    `ui/loading.gd` maps it to the mockup's stages; after `loading_ui` ends it stays on "done" until
    CBN's top window changes or the game runs.
  - `construction`, `crafting` (`cbn_patched/construction.cpp`, `crafting_gui.cpp`): tabs, visible rows,
    details as BBCode, key hints; `ui/menu.gd`.
  - `inventory` (`cbn_patched/inventory_ui.cpp`): every `inventory_selector` (inventory, wield, wear,
    drop, eat...): columns as CBN pages them, header stats, filter, and the selected item's info;
    `ui/inventory.gd`.
  - `uilist` (`cbn_patched/ui.cpp`, all list menus without a callback) and `popup` (`cbn_patched/popup.cpp`,
    `query_popup`: questions and messages): drawn at CBN's window rect, 1.3× larger; `ui/popup.gd`.
    One-line colored rows are drawn by `ui/rich.gd` (CBN's BBCode subset), not RichTextLabel.
- `ui/ui.gd` (node `Ui` in `main.tscn`) picks what is visible; `ui/l10n.gd` has the Russian text for
  strings CBN's catalogs don't have (by CBN's language id).

## Sound

`native/src/cbn_sound.cpp` (compiled into the engine with `SDL_SOUND` defined) implements `sdlsound.h`
and the `sfx::*` functions: soundpack loading, variant lookup, CBN volume options, channel groups,
repeat throttling. It sends `sound_cmd`s through the bridge; `CbnAudio` (`cbn_audio.cpp`, Godot side)
plays them on `AudioStreamPlayer` children: 64 one-shot voices, one player per reserved channel, a
music playlist, fades, seamless loops. Godot decodes `.ogg`, `.wav`, `.mp3` only. Stereo position and
pitch are ignored. Mod sound folders: see [modding.md](modding.md).

## Logging

`std::cerr` is teed into CBN's `debug.log` (`<user_dir>/config/debug.log`) and into `log_lines`, which
`CbnTerminal` prints to the Godot output (`ERROR`/`WARNING` lines as Godot errors/warnings).

`log_files.gd` (autoload `LogFiles`, a Godot `Logger`) writes every launch to `logs/runs/<start time>.log`
(all output: CBN's lines and Godot's) and its errors to `logs/errors/<start time>.log`, created on the
first error. `logs/` is next to the exe (the project folder in the editor), `user://cbn_logs` if that
isn't writable; the last 30 runs and 100 error files are kept. CBN's crash handler is installed in
`game_main()` (`init_crash_handlers`, process-wide): a crash writes `<user_dir>/config/crash.log` with a
backtrace plus a minidump, which `LogFiles` moves to `logs/errors/<crash time>_crash.log[.dmp]` on the
next start.

## Build layout

| CMake target | What | Notes |
| --- | --- | --- |
| `cbn_lua` | Lua 5.x C sources compiled as C++ | as CBN's own build |
| `cbn_engine` | static lib: every `src/*.cpp` of CBN except `main.cpp`, `wincurse.cpp`, `sdlsound.cpp`; plus `godot_sdl.cpp`, `cbn_sound.cpp`, `cbn_ui_data.cpp`, `cbn_profile.cpp` | shim force-included; `catalua_bindings*` built `/Od` to keep compile time sane |
| `cbn_godot` | the GDExtension DLL → `bin/cbn_godot.dll` | `register_types`, `CbnTerminal`, `CbnGame`, `CbnAudio`, `cbn_alloc` (mimalloc `new`/`delete`) |

- The CBN checkout (`CBN_ROOT`, default `D:/games/Cataclysm-BN-0.13.0`) is **never edited**.
- `native/cbn_patched/*.cpp` are patched copies of CBN files; CMake builds each instead of the
  original with the same name. Changes are marked `cbn-gotod:`. Currently: `debug.cpp`, `init.cpp` (also: JSON file cache 8 → 64), `json.cpp` (also: fast
  streambuf reads in `JsonIn`) (see their headers);
  for the Godot UI `loading_ui.cpp`, `construction.cpp`, `crafting_gui.cpp`, `inventory_ui.cpp`, `ui.cpp`,
  `popup.cpp`, `ui_manager.cpp`; `cata_tiles.cpp` (whole atlases, see Rendering); `item_group.cpp` (item
  migration no longer re-walks referenced item groups; that was ~12 s of every world load);
  `string_id.cpp` (thread-safe interning: shared_mutex map, chunked id table read without a lock);
  `mapgen/mapgen.cpp`: mapgen `check_consistency` runs on the thread pool; string_id lookups in checks
  go through `cbn_check_valid`, which validates a copy and remembers the shared id, and the remembered
  ids are warmed serially afterwards — the shared palette pieces' lookup caches end up as after CBN's
  serial check (runtime mapgen on the pool only reads them). As a safety net the pass only counts
  errors via `cbn_debugmsg_count_on` (`debug.cpp`); any error → CBN's serial check runs, with CBN's messages;
  json mapgen `setup` runs on the pool before CBN's serial loops (`cbn_setup_json_mapgens`): file texts
  come from a locked cache through per-task `ispanstream`s, `mapgen_defer` is `thread_local`, inline
  item groups are created under `cbn_item_groups_mtx`, anonymous color palettes ("colors") under
  `cbn_define_color_palette`'s lock, an exception is rethrown when the serial loop
  reaches that function; `jmapgen_nested::finalize` (shared palette pieces) is locked and the one
  option setup reads (`ITEM_SPAWNRATE`) is touched before the workers start (`get_option` can insert
  into the world options). Setup and checks are serial on libstdc++ (`shared_ptr_fast` is non-atomic there). `debug.cpp`
  locks its repetition counter for debugmsgs from workers.
  A file in a subfolder (`cbn_patched/mapgen/x.cpp`) replaces `src/mapgen/x.cpp` and gets that folder
  on its include path.
- vcpkg (`native/vcpkg.json`, triplet `x64-windows-static`): SDL3, SDL3_image (png, webp), SDL3_ttf,
  sqlite3, zlib, mimalloc.

## Source map

| File | Side | Role |
| --- | --- | --- |
| `native/src/cbn_bridge.h` | both | shared state and the API between threads |
| `native/src/sdl_godot_shim.h` | CBN | `#define`s of the replaced SDL functions |
| `native/src/godot_sdl.cpp` | CBN | game thread, `game_main`, shim implementation, draw recording |
| `native/src/cbn_sound.cpp` | CBN | `sdlsound.h` on the bridge, mod sound folders |
| `native/src/cbn_ui_data.cpp` | CBN | HUD data (`query_hud`), sidebar on/off, BBCode/color helpers |
| `native/src/cbn_godot_ui.h` | CBN | `cbn_godot_ui()`, `cbn_bbcode()` for patched CBN files |
| `native/src/cbn_profile.cpp` | CBN | sampling profiler (`CBN_PROFILE`) |
| `native/src/cbn_terminal.*` | Godot | `CbnTerminal`: replay, input, display options, log |
| `native/src/cbn_audio.*` | Godot | `CbnAudio`: playback |
| `native/src/cbn_game.*` | Godot | `CbnGame`: GDScript API |
| `native/src/register_types.cpp` | Godot | class registration, hard exit |
| `native/src/cbn_alloc.cpp` | DLL | mimalloc for C++ allocations |
| `native/cbn_patched/` | CBN | patched CBN sources |
| `log_files.gd` | Godot | log files per launch, errors, crash reports (autoload) |
| `main.tscn` | Godot | `CbnTerminal` + `CbnGame` + `Ui` (HUD, menus, loading screen) |
| `ui/ui.gd`, `hud.gd`, `loading.gd`, `menu.gd`, `inventory.gd`, `popup.gd`, `rich.gd`, `l10n.gd` | Godot | Godot UI (option `GODOT_UI`) |
| `cbn/` | data | CBN `data/`, `gfx/`, `lang/mo` (has `.gdignore`; read by CBN directly) |
