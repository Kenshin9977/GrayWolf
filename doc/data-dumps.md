# Data dumps

[README](../README.md) · [Games](games.md) · **Data dumps** · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · [Maps](maps.md) · [Updates and network](updates-and-network.md)

Kinds for naming hashed assets or reading the game's numbers rather than for its assets, each
exported only when named in `--type` (in the GUI, under **Data dumps**). One file per zone, or
per asset under its zone. Vanguard has `techsets` alone yet.

| `--type` | What | CoD | CoD 2 | CoD4 | WaW | MW2 | Black Ops | MW3 | Black Ops II | Ghosts | AW | CoD Online | Black Ops III | MWR | IW | WWII | MW2019 | MWIII | Black Ops 4 | Cold War | Black Ops 6 | Black Ops 7 | MW4 |
|---|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| `matlinks` | the images each material names, the materials of each model (CSV) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| `sndlinks` | the sound files each sound alias plays (TSV) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ✓ | ✓ | – | ✓ | ✓ | ✓ |
| `refs` | what each asset of a zone references: hashes, pointers, strings (CSV) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ✓ | ✓ | ✓ | – | ✓ | ✓ |
| `techsets` | techsets, their shaders (bytecode and reflection), the materials' bindings | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ~ | – | – | ~ | ✓ | ✓ |
| `bundles` | script bundles, the settings scripts read with `getscriptbundle` (JSON) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ~ | ✓ | ✓ | ~ | ✓ | ✓ |
| `mapents` | a map's entities, one key/value pair a line (TSV) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| `mapinfo` | each map's settings asset (JSON) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ~ | ~ | ~ | ~ | ✓ | ✓ |
| `aitypes` | each AI type and the name of its settings bundle (JSON) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ~ | ~ | ~ | ~ | ✓ | ✓ |
| `animclasses` | each AI's anim state machine: the anims that answer each state its scripts ask for, the sounds its anims' notes play (JSON) | – | – | – | – | – | – | – | – | ✓ | ✓ | – | – | – | – | ✓ | – | – | – | – | – | – | – |
| `scriptables` | scriptable assets as struct dumps (JSON) | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | – | ✓ | – | – | ✓ | ✓ | ✓ |
| `weapons` | the weapon assets (tunables, accuracy, attachments...) as struct dumps (JSON) | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | – | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| `weaponstats` | each weapon's stats in game units, with their units and formulas (CSV, JSON) | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ~ | ~ | ✓ | ~ |

~: multiplayer and zombies only, not the campaign.

## Weapons, game by game

`weapons` is the raw weapon data, `weaponstats` one table of each weapon's stats, with a README beside it
(units, formulas). Display names live in a localize zone: export it into the same `--out`.

| Game | `weapons` | `weaponstats` read from | Names in |
|---|---|---|---|
| CoD, CoD 2 | the game's weapon files (`weapons/mp/`, `weapons/sp/`) | their named fields | the `.str` files |
| CoD4, MW2, MW3 | the weapon files as OpenAssetTools writes them | their named fields | `localized_code_post_gfx_mp`, or the language folder's `common` (campaign) |
| World at War | same | same | `localized_common_mp`, or the language folder's `common` (campaign, zombies) |
| Black Ops, Black Ops II | same | same | `<lang>_code_post_gfx_mp`; zombies: `<lang>_code_post_gfx` (BO), `<lang>_code_post_gfx_zm` (BO2) |
| Black Ops III | the `gdt` kind's entries | each weapon's GDT entry | `<lang>_core_patch`, `<lang>_zm_patch` |
| Ghosts, AW, MWR, WWII | struct dumps of weapons and attachments | the game's WeaponDef (WWII: fewer columns) | |
| Infinite Warfare | same | same, plus animation times from `common_core_mp` (export it with `global_core_mp`) | |
| CoD Online | struct dumps of weapons and attachments | its WeaponDef (no start or max ammo: the game mode sets them) | `localized_code_post_gfx_mp` (guns in `common_mp`) |
| Black Ops 4 | struct dumps | the weapon layouts the `gdt` kind ports, in Black Ops III's units | `<lang>_core_ui` (guns in `core_ui`) |
| Cold War | struct dumps | same | `<lang>_core_common` (guns in `core_common`, `zm_common`, `mp_common`) |
| Modern Warfare III | struct dumps | the exes' proven fields, the multiplayer's and the campaign's (campaign: no muzzle velocity, movement speeds, raise and drop times) | |
| Modern Warfare 4 | struct dumps | the multiplayer exe's proven fields (none for the campaign), with the display name's hash | `ens_global_stream_mp`, `ens_global_stream_cfwd_mp` (US English; `eng_` is British) |
| Vanguard | struct dumps of weapons (`displayName`: its localize key) and attachments; `weapons` is its only data dump | – | `eng_code_post_gfx` |

Notes:
- **Attachments applied** (`weapon_attachments.csv`, each weapon with each attachment it takes):
  - Black Ops II: MP7 54 rounds, PDW-57 67 with Extended Mags, as published.
  - MW3, by its exe's rules: Extended Mags M4A1 45, MP7 60.
  - Call of Duty Online: also export `code_post_gfx_mp` (its attachment table) into the same `--out`.
    Extended Mags AK-47 45; Fast Mags reload x 0.7.
- **Shot cycle** (fire delay, bolt action and rechamber times, burst pause, charge, shot interval
  and RPM in `weapon_stats.csv` and `weapon_attachments.csv`, a cell only where an attachment
  changes them): Advanced Warfare, Infinite Warfare, WWII, Black Ops 4, Cold War and Black Ops 7.
  Infinite Warfare also has its charged fire and ammo per shot.
- **MW2019**: multiplayer only; ADS, raise and sprint times are left out until its exe confirms them.
  MW2019 and MWIII include hit multipliers; MWIII also has its damage table.
- **Black Ops 7**: an animation time the game marks as absent is an empty cell.
- **Each weapon's animations** (`weapon_anims.csv`: weapon, animation id, animation): Black Ops 7 and
  Modern Warfare 4 (its zones: [Games](games.md)).
- **Zombies**: Black Ops 6 and Black Ops 7 add the Pack-a-Punch tiers and rarity multipliers. MWIII
  has no such data.
- **Black Ops 4 and Cold War**: `mapinfo` is their map tables, `aitypes` their AI types (no settings
  bundle in either); Cold War's also has its operators (`characterbodytype`) and their outfits (`playeroutfit`: the skins
  of each, by the hash of their name's string, and the models they wear). Their `weaponstats` are matched by name against Black Ops III's fields, not
  read from the game's code.
