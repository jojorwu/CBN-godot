# Modding

CBN-Gotod runs the real CBN 0.13.0 engine, so **CBN 0.13.0 mods work unchanged**: JSON content, Lua
scripts, mod tilesets, soundpacks. Nothing is compiled or imported by Godot — the game reads mod files
directly when a world loads. You never need to rebuild the project to add or change a mod.

## Where mods go

| Folder | Use |
| --- | --- |
| `cbn/data/mods/<mod>/` | mods shipped with the game (in an export: `cbn/data/mods` next to the exe) |
| `user://mods/<mod>/` = `%APPDATA%/Godot/app_userdata/CBN-Gotod/mods/<mod>/` | your own mods |

A mod is a folder with a `modinfo.json`:

```json
[
  {
    "type": "MOD_INFO",
    "id": "my_mod",
    "name": "My mod",
    "authors": [ "me" ],
    "description": "What it does",
    "category": "content",
    "dependencies": [ "bn" ]
  }
]
```

Enable it for a world in the mod list when creating the world, or later in the main menu: *World → Edit World Mods*. Every other `.json`
file in the folder is loaded.

## JSON and Lua

Same as stock CBN 0.13.0. The upstream documentation applies as is:

- JSON: `docs/en/mod/json/` in the CBN checkout (tutorial, guides, reference).
- Lua: `docs/en/mod/lua/` (hooks, API reference). A Lua mod adds `"lua_api_version": 2` to `MOD_INFO`
  and has `preload.lua` / `main.lua` (/ `finalize.lua`). Example: `cbn/data/mods/ebook_lua`.
- Examples of every kind: the 79 mods in `cbn/data/mods`.

The Lua API stays compatible with CBN 0.13.0 during the port.

## Sounds in mods

A mod can bring its own sounds — no soundpack, no Godot import, no rebuild. Files must be `.ogg`, `.wav`
or `.mp3` (Godot can't decode flac/opus; convert those).

### Option 1: just drop files into `sound/`

Put files into a `sound/` folder next to `modinfo.json`. No JSON needed:

```
my_mod/sound/my_mod_beep.ogg            -> id "my_mod_beep", variant "default"
my_mod/sound/fire_gun/my_rifle.ogg      -> id "fire_gun",    variant "my_rifle"
my_mod/sound/fire_gun/my_rifle/1.ogg    -> id "fire_gun",    variant "my_rifle"  (all files in this
my_mod/sound/fire_gun/my_rifle/2.ogg                                              folder: one at random)
```

- Folder files play at volume 100.
- They are registered when the world loads; `debug.log` shows `Sound: N file(s) from mod sound/ folders`.
- If JSON (a soundpack or a mod) already defines the same id/variant, the JSON one is used.

### Option 2: `sound_effect` JSON

Use this to set volume or to keep files elsewhere. Add entries to any JSON file of the mod; `files` are
relative to that JSON file's folder or to the mod folder:

```json
[
  { "type": "sound_effect", "id": "fire_gun", "variant": "my_rifle", "volume": 90,
    "files": [ "sounds/my_rifle_1.ogg", "sounds/my_rifle_2.ogg" ] },
  { "type": "sound_effect", "id": "my_mod_beep", "files": [ "sounds/beep.wav" ] }
]
```

The active soundpack is searched first, so a soundpack can still override mod sounds. `playlist`
entries (music) resolve files the same way.

### Which id/variant does the game play?

The same ids soundpacks use, e.g. `fire_gun` with the gun's item id as variant, `melee_hit` with the
weapon id, `environment`, `footstep`... Look at a full soundpack's `soundset.json`, or search the CBN
sources for `sfx::play_variant_sound`. If a variant isn't found, the game falls back to `default`.

From Lua any sound can be played:

```lua
gapi.play_variant_sound( "my_mod_beep", "default", 100 )
```

### Reloading and troubleshooting

- New sound entries or files: reload the world. A changed file: restart the game (decoded files are cached).
- `sound file not found: ...` in `debug.log`: a JSON `files` path didn't resolve.
- `CBN sound: failed to load ...` in the Godot output: the file exists but Godot can't decode it.
- No sound at all: check the sound options in CBN's settings (volume, soundpack).

## Tilesets and soundpacks

Unchanged from CBN: tilesets in `cbn/gfx` or `user://gfx`, soundpacks in `cbn/data/sound` or
`user://sound`, mod tilesets via `mod_tileset` JSON. Soundpack audio must be `.ogg`/`.wav`/`.mp3`.
Stereo position and pitch of sounds are ignored for now.

## Translations

Same as CBN: a mod ships `lang/<lang>.mo` next to `modinfo.json` (`<lang>` is the game language id, e.g.
`ru_RU`, or its language part, e.g. `ru`). JSON strings are translated automatically; Lua strings only when
wrapped in `locale.gettext(...)`. Extract JSON strings with the CBN checkout's
`lang/extract_json_strings.py -i <mod> -o <mod>.pot`. Strings of the bundled CBN mods come from the base
catalogue `cbn/lang/mo` (full in Russian, partial in most other languages).

Our own mods: `sandevistan` and `any_starting_bionic` (any base-game bionic at character creation) have
`.po`/`.mo` for all 24 languages in `cbn/lang/mo`.
