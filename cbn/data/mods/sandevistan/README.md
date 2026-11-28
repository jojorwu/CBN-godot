# Sandevistan

A Cataclysm: Bright Nights mod that adds the Sandevistan, the spinal speedware from *Cyberpunk: Edgerunners*. The core mod is Lua + JSON and runs on a stock engine. Two optional features need the C++ patch that ships with it:

- translucent afterimage copies of the character (tiles);
- sound effects.

## Content

Speed = SPEED and MOVE/ATTACK_COST enchantments (`bionics.json`); world = share of their speed other creatures keep; heat, per-action cost and world live in `main.lua` `TIERS`.

| CBM | Points | Speed | World | Heat/turn | Per action | Activate / per turn |
| --- | --- | --- | --- | --- | --- | --- |
| `bio_sandevistan_mk1` | 3 | ×2, cost −20% | 50% | 6 | 1.0 kJ | 15 / 2 kJ |
| `bio_sandevistan_mk2` | 4 | ×2.5, −30% | 40% | 5.5 | 0.9 kJ | 20 / 2 kJ |
| `bio_sandevistan_mk3` | 5 | ×3, −35% | 30% | 5 | 0.8 kJ | 25 / 3 kJ |
| `bio_sandevistan_mk4` | 6 | ×3.5, −40% | 25% | 5 | 0.7 kJ | 30 / 3 kJ |
| `bio_sandevistan` (military) | 7 | ×4, −50% | 15% | 4.5 | 0.6 kJ | 40 / 4 kJ |
| `bio_sandevistan_proto` | 9 | ×5, −60% | 8% | 6 | 0.45 kJ | 50 / 5 kJ |

Every tier is faster, slows the world more and spends less energy per action than the one below it; military
runs longest before overload. All CBMs can be picked at character creation on the Bionics tab. They need
bionic power, so pick a power storage CBM too (`bio_power_storage` is enough for Mk.1–Mk.3).

Traits (`traits.json`, effects in `main.lua` `TRAIT_MODS`), pickable at character creation:

| Trait | Points | Effect |
| --- | --- | --- |
| `SANDE_HEAT_TOLERANT` | 2 | heat ×0.75, overload limit +25% |
| `SANDE_CHROME_ADAPTED` | 4 | heat ×0.6, cooling ×1.5, overload damage ×0.5 |
| `SANDE_HEAT_SENSITIVE` | −2 | heat ×1.4, overload limit −25% |
| `SANDE_NEURAL_FRAGILE` | −2 | cooling ×0.6, overload damage ×2 |

Where to find them (`items.json`):

| Where | Group | Units |
| --- | --- | --- |
| Hospitals: operating rooms, labs, medical supplies | `surgery`, `hospital_lab`, `bionics_common` | Mk.1, Mk.2, Mk.3, Mk.4 |
| Corpses of soldiers, lab security, SWAT, Kevlar zombies | `bionics_mil` via `harvest_maybe_military` | Mk.2, Mk.3, Mk.4, military |
| Corpses of bionic operators | `bionics_op` via `harvest_bionics_op` | Mk.3, Mk.4, military, prototype |
| Corpses of scientists, nurses, surgeons, hazmat zombies | `bionics_sci` via `harvest_bionics_sci` / `harvest_maybe_sci` | Mk.1, Mk.2, prototype |
| Corpses of electric (civilian cyborg) zombies | `bionics_common` via `harvest_bionics_common` | Mk.1, Mk.2 |

Corpse CBMs are extracted by dissecting the corpse (butchery menu → *Dissect*), as with any CBM.

## Effects

- **The world turns green.** While engaged, the unit applies an effect with `EFFECT_NIGHT_VISION`, which switches the renderer to its green night-vision filter.
- **Time slows down.**
  - The avatar gets `SPEED` / `MOVE_COST` / `ATTACK_COST` enchantments.
  - Monsters and NPCs only gain the tier's "world" share (50% for Mk.1 … 8% for the prototype) of their speed in moves per turn, via `on_monster_do_turn` / `on_npc_do_turn`, so they act that fraction of the time.
- **Energy.** The engine charges `act_cost` once on activation and `react_cost` every turn. The mod also charges a per-action cost for every step and melee swing, because a boosted character takes several actions per game turn. When power runs out, the unit shuts down.
- **Rainbow afterimages, like in the anime.** Every step leaves an afterimage; the hue cycles red → orange → yellow → green → cyan → blue → violet.
  - Tiles with the engine patch: a translucent copy of the whole character, gear included, filled with its hue. Older copies fade out.
  - ASCII, or an unpatched engine: a coloured `@` field. The mod picks this automatically.
- **Sound** (engine patch + `SOUND=ON` build). Three original synthesized effects in `sound/`:
  - activation: a deep "time stops" drop with a glassy shimmer and heartbeats;
  - deactivation: a snap back up to speed;
  - overheat: crackle plus a warning tone.
- **Heat and overload.** Heat builds every engaged turn. Past 100% the unit is overloaded: it keeps running, but every turn costs pain, a nosebleed and sometimes torso HP. At the overload limit (150%, moved by traits) it crashes: nosebleed, stun, pain and a 300-turn cooldown. A unit can't be engaged while overloaded or cooling down. Heat bleeds off at 1.5% per idle turn.
- **Sidebar widget** with state, a heat gauge (0 to the overload limit) and a power gauge, shown only while a Sandevistan is installed.
- NPCs cannot run the unit: heat is only tracked for the player, so activation is refused (and refunded) for NPCs.

## Tileset (UnDeadPeople style)

`tileset.json` and `gfx/` hold a `mod_tileset` with the same compatibility list as UDP Redux (`UNDEAD_PEOPLE_BASE`, `UNDEAD_PEOPLE`). It works with MSX++UnDeadPeopleEdition, with or without the UDP Redux mod, and uses no sprite ids that Redux overrides.

- CBM item icons: a steel Mk.1 spine with cyan nodes, and a gunmetal military spine with red heat sinks and green nodes.
- `fd_sande_trail_1..7`: chibi afterimage silhouettes in UDP proportions, one per hue. These are only used without the engine patch.
- `overlay_effect_sande_vision`: an animated green halo with rainbow speed streaks while engaged.
- `overlay_effect_sande_heat`: rising heat shimmer while the spine is hot.

All art is original and generated by a script, not copied from UDP. Other tilesets fall back to the generic CBM sprite (`looks_like`) and ASCII fields.

## Translations

`lang/<lang>.po` / `.mo` for all 24 languages of the game (JSON strings and the Lua messages wrapped in `locale.gettext`).
After changing a string, update every `.po` and rebuild the `.mo` (`msgfmt lang/xx.po -o lang/xx.mo`).

## Engine limits

- Afterimages are drawn per tile: there is no smooth motion between tiles, and every copy faces the character's current direction.
- The screen filter colour is fixed by the engine to green.
- Sounds are loaded from `data/mods/sandevistan/sound/`, so the mod must live in `data/mods`, not in the user mod folder.

## Testing

```sh
./cataclysm-bn-tiles --check-mods sandevistan
./tests/cata_test-tiles --mods=sandevistan "[sandevistan]"
./tests/cata_test-tiles "[afterimage]"
```

Quick in-game check: Debug menu → Player → Bionics, install `bio_sandevistan`, add power and activate it.
