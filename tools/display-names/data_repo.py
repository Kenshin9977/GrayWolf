#!/usr/bin/env python3
"""Writes the data repository of in-game names (code name -> name shown in the game): one folder per game, a
Markdown table per kind and one names.json, with its README, schema.json and .gitattributes. Nothing in it is
edited by hand: change GrayWolf's data or this script, and run it again. The same input gives the same bytes.

The operators, skins and camos are display_names.json's (display_names.py writes it). The maps are read from the
installs by GrayWolf (level-names; the English strings themselves where STRINGS says so); a game that is not
installed keeps the maps the repository has. Every name is English: the maps of an install in another language are
named by english_maps (map_names_en.json first), or left out and counted. The weapons are weapon_names_games.json's,
read from the games' files, when it is there; never weapon_names.json's, most of which is a community list's.

  py -3.11 tools/display-names/data_repo.py --out <the repository's folder> --work K:/tmp/names-repo
  ... --reuse      the reports of a run before

map_names_en.json holds the English map names of the games whose install is in French, read by key from their English
zones: {game: {code: [name, key, zone]}}. It is written, from the exports of those zones, by

  py -3.11 tools/display-names/data_repo.py --work K:/tmp/names-repo --strings <folder>

  <folder>/<game>/localize/<zone>.csv is what disk-export --type localize --out <folder> --install <the French install>
  writes of a zone: the code_post_gfx, patch, ui and frontend ones, and Modern Warfare 3's common. A Black Ops II zone
  needs t6zm.exe in a folder above it. A Modern Warfare 2019 one needs its .fp beside it (its code_post_gfx is enough):
  without, it is an older version of itself, which GrayWolf refuses. A game with no export keeps the names the file has.
"""
import argparse, collections, csv, glob, json, os, re, sys

sys.dont_write_bytecode = True
from display_names import FOLDER, OUT as NAMES, SAME, Texts, clean, run

# the repository's name: here and nowhere else
REPO_NAME = "cod-dogtags"
REPO_URL = "https://github.com/Kenshin9977/" + REPO_NAME

GAMES = {"cod1": "Call of Duty", "cod2": "Call of Duty 2", "cod4": "Call of Duty 4: Modern Warfare", "waw": "World at War", "mw2": "Modern Warfare 2 (2009)", "bo1": "Black Ops",
         "mw3": "Modern Warfare 3 (2011)", "bo2": "Black Ops II", "ghosts": "Ghosts", "aw": "Advanced Warfare", "bo3": "Black Ops III",
         "iw": "Infinite Warfare", "mwr": "Modern Warfare Remastered", "ww2": "WWII", "codol": "Call of Duty Online", "bo4": "Black Ops 4", "mw2019": "Modern Warfare (2019)",
         "mw2cr": "Modern Warfare 2 Campaign Remastered", "coldwar": "Black Ops Cold War", "vanguard": "Vanguard", "mwii": "Modern Warfare II (2022)",
         "mwiii": "Modern Warfare III (2023)", "bo6": "Black Ops 6", "bo7": "Black Ops 7", "mw4": "Modern Warfare 4 / Warzone"}
WEAPONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "weapon-names", "weapon_names_games.json")
KINDS = {"weapons": "Weapons", "operators": "Operators and skins", "camos": "Camos", "maps": "Maps"}

# games whose map names are read from their English strings by key (PRESENCE/<map>), in the first install that has
# the zone, and not from level-names: Modern Warfare 4's rule asks for a zone the Steam install names otherwise, and
# both games' Xbox installs give names with wrong letters ("Isvcado Las Almas" for Mercado Las Almas)
STRINGS = {"mwii": ["eng_code_post_gfx"], "mw4": ["ens_code_post_gfx"]}

# an install that is not in English: map_names_en.json, by these keys of its English zones ({n}: the code, {r}: what
# follows the prefix; the same as each game's LevelNames in GrayWolf). Call of Duty 4's names are Modern Warfare
# Remastered's, which has all its maps
MAP_NAMES_EN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "map_names_en.json")
ZONES_OF = {"cod4": "mwr"}
KEYS = {"mwr": [("mp_", ["MPUI_{r}", "PRESENCE_{n}"]), ("", ["PRESENCE_SP_{n}", "LUA_MENU_MAPNAME_{n}"])],
        "bo1": [("mp_", ["MPUI_{r}"]), ("zombie_cod5_", ["WAW_MENU_ZOMBIE_{r}_CAPS"]), ("zombie_", ["MENU_{n}", "MENU_{n}_CAPS"]), ("", ["MENU_LEVEL_{n}_CAPS"])],
        "bo2": [("so_", ["ZMUI_{r}"]), ("", ["PRESENCE_{n}", "MENU_LEVEL_{n}_CAPS"])],
        "mw3": [("so_survival_mp_", ["SPECIAL_OPS_SURVIVAL_{r}"]), ("", ["PRESENCE_{n}", "PRESENCE_SP_{n}", "MENU_SP_{n}"])],
        "iw": [("mp_", ["PRESENCE_{n}", "LUA_MENU_MAPNAME_{r}"]), ("cp_", ["PRESENCE_{n}", "LUA_MENU_MP_{n}"]),
               ("shipcrib_", ["MENU_SP_{n}_TITLE", "PRESENCE_SP_SC_{r}"]), ("", ["PRESENCE_SP_{n}", "MENU_SP_{n}_TITLE"])],
        "ww2": [("mp_", [f"PRESENCE_{pack}{{n}}" for pack in ("", "DLC1_", "DLC2_", "DLC3_", "DLC4_", "MTX1_", "MTX3_5_", "MTX5_", "MTX7_")] + ["MPUI_{r}"]),
                ("", ["PRESENCE_SP_{n}"])],
        "mw2019": [("mp_", ["PRESENCE/{n}", "LUA_MENU/MAPNAME_{r}"]), ("townhoused", ["PRESENCE/SP_TOWNHOUSE"]), ("", ["PRESENCE/{n}", "PRESENCE/SP_{n}"])]}
# its missions' zones have no name in level-names: their codes are looked for as well
UNNAMED_TOO = {"mw2019"}
# or the game whose English strings have those of its maps, by the same key: Vanguard's still hold the ones of Ghosts
DONORS = {"ghosts": ["vanguard"]}
STRINGS_OF = {**STRINGS, "vanguard": ["eng_code_post_gfx"]}
# or the game whose missions have the same code names and are the same ones, in English
SAME_MISSIONS = {"mw2cr": "mw2"}
# or the French edition itself, which leaves the names of these games' multiplayer maps in English
LEFT_IN_ENGLISH = {"ghosts", "aw"}
# or, read once by hand, the missions of Advanced Warfare in their order in the menus' Lua (SpLevel: induction, atlas, traffic...)
ELSEWHERE = {"aw": {"seoul": "Induction", "recovery": "Atlas", "lagos": "Traffic", "fusion": "Fission", "detroit": "Aftermath", "greece": "Manhunt",
                    "betrayal": "Utopia", "irons_estate": "Sentinel", "crash": "Crash", "lab": "Bio Lab", "sanfran": "Collapse", "sanfran_b": "Armada",
                    "df_baghdad": "Throttle", "df_fly": "Throttle", "captured": "Captured", "finale": "Terminus"}}

# names whose letters Modern Warfare II's rebuilt cipher does not give for sure, and that something else gives: the same
# code's name in Modern Warfare III, Black Ops 6 and 7; the three other episodes' names
SURE_ELSEWHERE = {("mwii", "camos"): {"camo_l_11": "Bark Digital", "camo_f_13": "Deep Jungle", "camo_u_02": "MWII Season 5 Gold"},
                  ("mwii", "maps"): {"cp_raid1_trap": "Atomgrad Episode 2"}}

# a zone named as a map that is none: the lobby of Advanced Warfare and Modern Warfare Remastered
NOT_A_MAP = {"mp_vlobby_room"}
# games read for their weapons only: their maps are inside archives of several, which level-names lists
NO_MAPS = ("cod1", "cod2", "codol")

# what a map's other zones put before its name: always, or when the map's own zone is there too ("sa_" is Saudi
# Arabia's in Modern Warfare 2019, a ship assault of Infinite Warfare)
ALWAYS = re.compile(r"^(localized|patch|techsets?|srv|ww|4k|1080|[a-z0-9]+safe)_(?=.)")
LANGUAGE = re.compile(r"^(en|eng|ens|fr|fra|de|deu|ger|ge|it|ita|es|spa|ea|ru|rus|pl|pol|ja|jp|jpn|jpf|ko|kor|kr15|pt|por|ar|ara|sa|zh|chs|cht|tc|sc|po)_(?=.)")


def by_name(entry):
    return entry["name"].casefold(), entry["name"], entry["codes"]


def stem(zone):
    return re.sub(r"\.\w+$", "", zone.replace("\\", "/").rsplit("/", 1)[-1]).lower()


def base_of(zone, zones):
    """The map a zone is of: fra_patch_mp_dome is mp_dome's."""
    while True:
        if m := ALWAYS.match(zone):
            zone = zone[m.end():]
        elif (m := LANGUAGE.match(zone)) and (zone[m.end():] in zones or ALWAYS.match(zone[m.end():])):
            zone = zone[m.end():]
        elif (m := re.search("_(load|patch)$", zone)) and zone[:m.start()] in zones:
            zone = zone[:m.start()]
        else:
            return zone


def maps_of(rows):
    """{code: name} of level-names' (zone, name) rows: the maps' own zones, without their parts."""
    zones, own, other = {z for z, _ in rows}, {}, {}
    for z, name in rows:
        base, name = base_of(z, zones), re.sub(r"\s+", " ", re.sub(r"\^\d", "", name)).strip()
        if name and name != base:   # (a zone with no name can be given its own)
            (own if base == z else other).setdefault(base, name)
    named = {**other, **own}

    # a part of a map has its name and begins as it (mp_dome_tr_12); a number is a map cut in two (angola_2)
    def is_part(code, name):
        return any(named.get(code[:m.start()]) == name and not re.fullmatch(r"_\d+", code[m.start():]) for m in re.finditer("_", code))
    return {c: n for c, n in named.items() if c not in NOT_A_MAP and not is_part(c, n)}


def in_english(rows, said):
    """Whether an install's names are English: it has the zones of the English strings (they are read first), or is in English."""
    return said == "en" or any(re.match("(eng|ens)_code_post_gfx$|en_core_", stem(z)) or re.search(r"[\\/]english[\\/]", z.lower()) for z, _ in rows)


def installs(work, reuse):
    """[(game, language, folder)] of list-installs."""
    report = f"{work}/installs.txt"
    if not reuse:
        if os.path.exists(report):
            os.remove(report)
        run(["list-installs", "--report", report])
    return [m.groups() for line in open(report, encoding="utf-8", errors="replace")
            if (m := re.search(r" disk=(\S+) language=(\S+) .*?path=(.*)", line.strip()))]


def level_rows(report):
    rows = [line[5:].rstrip("\n").split("\t") for line in open(report, encoding="utf-8", errors="replace") if line.startswith("zone=")]
    return [(r[0], r[1] if len(r) > 1 else "") for r in rows]


def english_texts(game, folders, work, reuse):
    """The strings of the game's English zones, of the first install that has them."""
    out = f"{work}/strings-{game}"
    if not reuse:
        paths = [(os.path.join(f, sub, z + ".ff"), f) for f in folders for z in STRINGS_OF[game] for sub in (FOLDER.get(game, ""), "")]
        paths = [p for p in paths if os.path.exists(p[0])]
        for path, folder in [p for p in paths if p[1] == paths[0][1]]:
            run(["disk-export", "--game", game, path, "--install", folder, "--type", "localize", "--out", out, "--report", f"{out}.txt"])
    return Texts(sorted(glob.glob(f"{out}/{game}/localize/*.csv")), 2 ** 60 - 1)   # (some keys are kept with 60 bits)


def keyed_names(game, codes, folder):
    """{code: [name, key, zone]} of the maps, read by KEYS in the game's localize exports; a patch's string before the others'."""
    source, strings = ZONES_OF.get(game, game), {}
    files = glob.glob(f"{folder}/{source}/localize/*.csv")
    for path in sorted(files, key=lambda p: ("patch" not in stem(p), stem(p))):
        for row in csv.reader(open(path, encoding="utf-8", errors="replace", newline="")):
            if len(row) > 1 and row[1].strip():
                strings.setdefault(row[0].upper(), [clean(row[1]), row[0], stem(path)])
    found = {}
    for code in sorted(codes) if files else []:
        # (mp_carentan_s2_winter is MP_CARENTAN_WINTER, angola_2 is ANGOLA; "_2020" is written "2020")
        for form in (code, code.replace("_s2_winter", "_winter"), re.sub(r"_(v2|s2|free|slim|\d+)$", "", code)):
            prefix, keys = next(((p, k) for p, k in KEYS[source] if form.startswith(p)), ("", []))
            keys = [k.format(n=form, r=form[len(prefix):]).upper() for k in keys]
            row = next((strings[k] for key in keys for k in (key, re.sub(r"_(?=\d)", "", key)) if k in strings), None)
            if row:
                found[code] = row[:2] + [row[2] if source == game else f"{source}: {row[2]}"]
                break
    return found


def write_map_names(other, zones, folder):
    """map_names_en.json, of the games folder has the English strings of; zones: every zone of a game, named or not."""
    games = {g: {c: row for c, row in named.items() if c not in NOT_A_MAP} for g, named in read_map_names().items()}
    for game in [g for g in GAMES if g in KEYS or g in ZONES_OF]:
        codes = other[game].keys() | ({base_of(z, zones[game]) for z in zones[game]} if game in UNNAMED_TOO else set())
        if found := keyed_names(game, codes, folder):
            games[game] = found
            print(game, len(found), "maps; none for", " ".join(sorted(other[game].keys() - found.keys())) or "-")
    lines = [f" {json.dumps(g)}: {{\n" + ",\n".join(f"  {json.dumps(c)}: {json.dumps(row, ensure_ascii=False)}" for c, row in sorted(games[g].items())) + "\n }"
             for g in GAMES if g in games]
    write(MAP_NAMES_EN, "{\n" + ",\n".join(lines) + "\n}\n")


def read_map_names():
    return json.load(open(MAP_NAMES_EN, encoding="utf-8")) if os.path.exists(MAP_NAMES_EN) else {}


def english_maps(game, other, english, texts):
    """({code: name}, the codes left out) of an install in another language: other is its names, english the ones found."""
    named, read = {}, read_map_names().get(game, {})
    for code, name in other.items():
        name = read.get(code, [""])[0] or ELSEWHERE.get(game, {}).get(code) or english.get(SAME_MISSIONS.get(game), {}).get(code)\
            or (name if game in LEFT_IN_ENGLISH and code.startswith("mp_") else "")
        for donor in DONORS.get(game, []) if not name else []:
            keys = ["PRESENCE/" + code, "PRESENCE/SP_" + code] + ["LUA_MENU/MAPNAME_" + code[3:]] * code.startswith("mp_")
            name = name or next((clean(t) for k in keys if (t := texts[donor].key(k))), "")
        if name:
            named[code] = name
    # (a mission cut in two has one name in both languages)
    same = {other[c]: n for c, n in sorted(named.items())}
    named = {**{c: same[n] for c, n in other.items() if n in same and not c.startswith("mp_")}, **named}
    if game in UNNAMED_TOO:
        named.update({c: row[0] for c, row in read.items() if c not in named})
    return named, sorted(other.keys() - named.keys())


def maps(work, reuse, strings=None):
    """({game: {code: name}}, {game: [codes with no English name]}) of every install; strings: map_names_en.json is written first."""
    english, other = collections.defaultdict(dict), collections.defaultdict(dict)
    zones, folders = collections.defaultdict(set), collections.defaultdict(list)
    for i, (disk, said, folder) in enumerate(installs(work, reuse)):
        game, report = SAME.get(disk, disk), f"{work}/levels-{i:02d}-{disk}.txt"
        if game not in GAMES or game in NO_MAPS:
            continue
        if not reuse:
            if os.path.exists(report):
                os.remove(report)
            run(["level-names", folder, "--game", disk, "--report", report])
        if not os.path.exists(report):
            continue
        rows = level_rows(report)
        folders[game].append(folder)
        zones[game] |= {stem(z) for z, _ in rows}
        if game not in STRINGS:
            of = english if in_english(rows, said) else other
            for code, name in maps_of([(stem(z), n) for z, n in rows]).items():
                of[game].setdefault(code, name)
    if strings:
        write_map_names(other, zones, strings)
        return None
    texts = {game: english_texts(game, folders[game], work, reuse) for game in STRINGS_OF}
    for game in STRINGS:
        codes = {base_of(z, zones[game]) for z in zones[game]}
        english[game] = maps_of([(c, clean(texts[game].key("PRESENCE/" + c))) for c in sorted(codes)])
    # (Vanguard's missions: level-names has the only one it names, sp_prologue, from Ghosts' string)
    for code in {base_of(z, zones["vanguard"]) for z in zones["vanguard"]}:
        if code.startswith("sp_"):
            english["vanguard"].pop(code, None)
            if name := clean(texts["vanguard"].key("LEVELS/" + code[3:]) or ""):
                english["vanguard"][code] = name
    left = {}
    for game in [g for g in GAMES if g in other]:
        named, left[game] = english_maps(game, {c: n for c, n in other[game].items() if c not in english[game]}, english, texts)
        english[game].update(named)
    return english, left


def map_entries(found):
    of = collections.defaultdict(list)
    for code, name in found.items():
        of[name].append(code)
    return sorted(({"name": n, "codes": sorted(codes)} for n, codes in of.items()), key=by_name)


def cell(text):
    """A name in a Markdown table: nothing of it is markup."""
    return re.sub(r"([\\`*_\[\]<>|~#$])", r"\\\1", text)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def table(title, kind, entries):
    lines = [f"# {title}: {KINDS[kind].lower()}", "", f"{len(entries)} names. [All games](../../README.md)", "",
             "| Name in the game | Code names |", "|---|---|"]
    for e in entries:
        lines.append(f"| {cell(e['name'])} | {', '.join(f'`{c}`' for c in e['codes'])} |")
    return "\n".join(lines) + "\n"


def names_json(game, title, kinds):
    parts = [f' "schema": 1,\n "game": {json.dumps(game)},\n "title": {json.dumps(title)}']
    for kind in KINDS:
        rows = ",\n".join("  " + json.dumps(e, ensure_ascii=False) for e in kinds[kind])
        parts.append(f' "{kind}": [' + (f"\n{rows}\n ]" if rows else "]"))
    return "{\n" + ",\n".join(parts) + "\n}\n"


def schema():
    def entries(about):
        return {"type": "array", "description": about, "items": {
            "type": "object", "additionalProperties": False, "required": ["name", "codes"],
            "properties": {"name": {"type": "string", "description": "The name shown in the game"},
                           "codes": {"type": "array", "minItems": 1, "items": {"type": "string"},
                                     "description": "Lower-case code names: whole words, between underscores, of the names of its assets or zones"}}}}
    return json.dumps({"$schema": "https://json-schema.org/draft/2020-12/schema", "title": "names.json", "type": "object", "additionalProperties": False,
                       "required": ["schema", "game", "title", *KINDS],
                       "properties": {"schema": {"const": 1, "description": "Raised when a field changes its meaning or goes"},
                                      "game": {"type": "string", "description": "The game's short id, its folder's name"},
                                      "title": {"type": "string"},
                                      "weapons": entries("Weapons"),
                                      "operators": entries("Operators and their skins: a skin is written \"Skin (Operator)\" when its operator is known"),
                                      "camos": entries("Weapon camos"), "maps": entries("Maps and missions")}}, indent=1) + "\n"


README = """<p align="center"><img src="tag.svg" width="620" alt="Two dog tags: mp_sat_roji in the files, Toshin in the game"></p>

# {name}

Find the in-game name behind a Call of Duty code name, or the other way round: {kinds}.

| | In the game | In the files |
|---|---|---|
{sample}

Every name is in English and was read from the games' own files.

## Games

| Game | Weapons | Operators and skins | Camos | Maps |
|---|--:|--:|--:|--:|
{rows}

## How to search

- **One name**: type it in GitHub's search bar on this page, or open a game's table above and press Ctrl+F.
- **From a tool**: each game's folder has a `names.json`.

<details>
<summary><b>How to read a row</b></summary>

- **Name in the game**: a skin is written `Skin (Operator)`. A name without parentheses is an operator, or a skin
  whose operator I do not know. `A / B` means the files give the same code two names.
- **Code names**: a part of the asset names, not a whole one. `{code}` is in the names of the models, images and
  materials of that skin. It matches whole words between underscores. Several codes in a row all belong to the name.
- **Maps**: the code name is the map's zone file, without `.ff`.
- **Skins in two games**: a game that carries over the skins of others has them too: Modern Warfare 4 those
  of Black Ops 7, Black Ops 6 and Modern Warfare III, Modern Warfare (2019) those of Vanguard and Black Ops Cold War.
- **Old rows**: a skin or a camo listed here may no longer be in the game's current files.

</details>

<details>
<summary><b>What is missing</b></summary>

{gaps}
</details>

<details>
<summary><b>names.json</b></summary>

The same rows as the tables. The four lists are always there, empty when I have nothing. UTF-8, sorted by name, codes in
lower case; [schema.json](schema.json) is the full description.

```json
{{"schema": 1, "game": "bo7", "title": "Black Ops 7",
 "weapons": [{{"name": "...", "codes": ["..."]}}],
 "operators": [{{"name": "...", "codes": ["..."]}}],
 "camos": [{{"name": "...", "codes": ["..."]}}],
 "maps": [{{"name": "...", "codes": ["..."]}}]}}
```

</details>

## Something wrong?

Open an issue with the code name and what the game shows. The tables are written by a script of
[GrayWolf](https://github.com/Kenshin9977/GrayWolf), an asset extractor, so please do not edit them by hand.

## Licence

[CC BY 4.0](LICENSE): use the tables as you like, and credit [{name}]({url}). The names themselves are text of the games
and belong to Activision. This is a fan project, not made or approved by Activision.
"""


# the games whose skins are not in yet, and what a mission's code starts with where none has a name
NO_SKINS = {"coldwar": "its operators' skins are not in yet", "bo3": "its specialists' outfits are not in yet", "bo4": "its specialists' outfits are not in yet",
            "mwii": "no operators; its current files do not hold their names"}
# weapons whose name was not found, or not for sure (weapon_names_games.py's list), said while the name is missing
NO_WEAPON = {"bo2": ["Peacekeeper"], "mw2cr": ["TAR-21", "AUG HBAR"],
             "mw4": ["Han 86", "Hyeon Burst", "Oden", "Wz.55 Striga", "X-58 Nyx", "FiNN LMG", "Type 73", "APOC-338", "Handheld Railgun", "MAR-9", "Sang 9mm", "RPG-8", "PM-40 Anvil"]}
MISSIONS = {"coldwar": "cp_", "mwii": "(?!mp_|cp_)", "bo6": "sp_", "bo7": "(?!mp_|zm_)"}


def known_gaps(written, left):
    """The README's lines of what is missing, from what was written: a line goes when its data comes."""
    titles = lambda games: ", ".join(GAMES[g] for g in games)
    lines, bare = [], [g for g in written if not written[g]["weapons"]]
    if bare:
        lines.append("**Weapons**: none yet" + ("." if len(bare) == len(written) else f" for {titles(bare)}."))
    for game, guns in NO_WEAPON.items():
        have = {e["name"].casefold() for e in written[game]["weapons"]}
        if missing := [g for g in guns if g.casefold() not in have]:
            lines.append(f"**Weapons of {GAMES[game]}** with no name yet: {', '.join(missing)}.")
    if written["codol"]["weapons"]:
        lines.append("**Weapons of Call of Duty Online** that only have a Chinese name are left out.")
    lines += [f"**{GAMES[g]}**: {why}." for g, why in NO_SKINS.items() if not written[g]["operators"]]
    # (Dreadwood: one of the 184 rows of its operatorskins table whose name only its own English strings have)
    if not any("western_ghost_3_1" in e["codes"] for e in written["mw2019"]["operators"]):
        lines.append("**Modern Warfare (2019)**: some of its own skins have no name yet.")
    if any(c.startswith("rex_") and "(" not in e["name"] for e in written["mw4"]["operators"] for c in e["codes"]):
        lines.append("**Modern Warfare 4**: its own skins are named without their operator.")
    if no_missions := [g for g, code in MISSIONS.items() if not any(re.match(code, c) for e in written[g]["maps"] for c in e["codes"])]:
        lines.append(f"**Campaigns**: no mission names for {titles(no_missions)}.")
    lines.append(f"**Maps**: none yet for {titles(NO_MAPS)}.")
    if any(left.values()):
        lines.append("**Maps** with no English name found: " + ", ".join(f"{GAMES[g]} {len(codes)}" for g, codes in left.items() if codes) + ".")
    return "".join(f"- {line}\n" for line in lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", help="the data repository's folder")
    ap.add_argument("--strings", help="the English zones' localize exports: write map_names_en.json from them, and no repository")
    ap.add_argument("--work", required=True, help="a folder for the reports and exports")
    ap.add_argument("--reuse", action="store_true", help="read the reports a run before left in --work")
    a = ap.parse_args()
    if not a.out and not a.strings:
        ap.error("--out or --strings")
    os.makedirs(a.work, exist_ok=True)
    if a.strings:
        maps(a.work, a.reuse, a.strings)
        return
    names, (found, left) = json.load(open(NAMES, encoding="utf-8"))["games"], maps(a.work, a.reuse)
    weapons = json.load(open(WEAPONS, encoding="utf-8")) if os.path.exists(WEAPONS) else {}
    rows, written = [], {}
    for game, title in GAMES.items():
        folder = f"{a.out}/games/{game}"
        lists = {**names.get(game, {}), "weapons": weapons.get(game, [])}
        # ("~code": a common word, which GrayWolf's search takes with care; here a code name as another)
        # (a third value, where there is one, is other names GrayWolf finds the entry by)
        kinds = {kind: sorted(({"name": n, "codes": sorted({x.lstrip("~") for x in c.split()})} for n, c, *_ in lists.get(kind, [])), key=by_name)
                 for kind in ("weapons", "operators", "camos")}
        kinds["maps"] = map_entries(found[game])
        if not kinds["maps"] and game not in NO_MAPS and os.path.exists(f"{folder}/names.json"):
            kinds["maps"] = json.load(open(f"{folder}/names.json", encoding="utf-8"))["maps"]
            print(f"{game}: no map read, those of before are kept")
        for kind, entries in kinds.items():
            have = {c for e in entries for c in e["codes"]}
            entries += [{"name": n, "codes": [c]} for c, n in SURE_ELSEWHERE.get((game, kind), {}).items() if c not in have]
            entries.sort(key=by_name)
            if entries:
                write(f"{folder}/{kind}.md", table(title, kind, entries))
            elif os.path.exists(f"{folder}/{kind}.md"):
                os.remove(f"{folder}/{kind}.md")
        write(f"{folder}/names.json", names_json(game, title, kinds))
        written[game] = kinds
        cells = [f"[{len(kinds[k])}](games/{game}/{k}.md)" if kinds[k] else "-" for k in KINDS]
        rows.append(f"| [{title}](games/{game}) | {' | '.join(cells)} |")
        print(game, {k: len(kinds[k]) for k in KINDS}, "left out:", " ".join(left.get(game, [])) or "-")
    sample = [(label, next(e for e in written["bo7"][kind] if e["name"] == name)) for label, name, kind in
              (("Weapon", "AAROW 109", "weapons"), ("Skin", "Wirecutter (Mike Harper)", "operators"), ("Map", "Toshin", "maps"))]
    write(f"{a.out}/README.md", README.format(name=REPO_NAME, rows="\n".join(reversed(rows)), code=sample[1][1]["codes"][0],
                                              sample="\n".join(f"| {label} | {cell(e['name'])} | {', '.join(f'`{c}`' for c in e['codes'])} |" for label, e in sample),
                                              url=REPO_URL, gaps=known_gaps(written, left),
                                              kinds=("weapons, " if any(weapons.values()) else "") + "operators, skins, camos and maps"))
    write(f"{a.out}/tag.svg", open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "tag.svg"), encoding="utf-8").read())
    write(f"{a.out}/schema.json", schema())
    write(f"{a.out}/.gitattributes", "* text=auto eol=lf\n")


if __name__ == "__main__":
    main()
