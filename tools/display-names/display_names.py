#!/usr/bin/env python3
"""Writes src/GrayWolf/Resources/display_names.json: the in-game names of the operators, their skins and the
camos, with the code names the assets hold (InGameNames.h reads it, its rules are there).

Everything is read from the installed games' own files, by GrayWolf itself: their English strings, string
tables, script bundles and global zone. A game that is not installed keeps the names the file has.

  py -3.11 tools/display-names/display_names.py --work K:/tmp/names                every game installed
  py -3.11 tools/display-names/display_names.py --work K:/tmp/names --game bo7     one
  ... --reuse                                                                      the exports of a run before

The exports run several at once (--jobs); those of zones that have not changed since a run before are kept.

A game whose strings or tables are not there keeps the names the file has, and the script says so and ends with 1.

skin_names_en.json holds the English strings of a game whose install is not in English, read by key from its English
zone: {game: {key: [text, zone]}}, those its skins' tables name and no other. It is written by

  py -3.11 tools/display-names/display_names.py --work K:/tmp/names --strings <folder>        (after a run without it)

  <folder>/<game>/localize/<zone>.csv is what disk-export --type localize --out <folder> --install <the install> writes
  of the zone (Modern Warfare 2019's eng_code_post_gfx, its .fp beside it).
"""
import argparse, collections, concurrent.futures, csv, ctypes, glob, json, os, re, shutil, struct, subprocess, sys, threading, time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
STRINGS_EN = os.path.join(HERE, "skin_names_en.json")
OUT = os.path.join(HERE, "..", "..", "src", "GrayWolf", "Resources", "display_names.json")
EXE = os.path.join(HERE, "..", "..", "src", "GrayWolf", "x64", "Dev", "GrayWolf.exe")
csv.field_size_limit(10 ** 8)

# a campaign read under its own id
SAME = {"bo6sp": "bo6", "mw4sp": "mw4", "mwii_sp": "mwii", "mwiii_sp": "mwiii"}

# the games of Infinity Ward's engine from Black Ops 6 on: `global` holds the operators (operator, operatorskin) and
# the camos' script bundles, <lang>_global their strings.
#   zones: whose string tables, bundles are read; text: their English zones; mask: the hash's bits kept
#   refs: the operators' ids are in no string table, read from the references
IW = {
    "bo7": dict(zones=["global", "code_post_gfx", "global_shared_mp"],
                text=["ens_global", "ens_code_post_gfx", "ens_global_shared_mp", "ens_global_stream_mp", "ens_ingame_shared_mp"], mask=2 ** 63 - 1, refs=True),
    "bo6": dict(zones=["global", "code_post_gfx", "global_shared_mp"],
                text=["ens_global", "ens_code_post_gfx", "ens_global_shared_mp", "ens_global_stream_mp", "ens_ingame_zm"], mask=2 ** 63 - 1),
    # its skins are script bundles; models: what their models' names hold (head_mp_hutch_iw9_8_1, body_c_jup_mp_kilo_11)
    # skins_only: an operator's record is laid out otherwise than Black Ops 7's, its name is not read
    # also: the games whose skins it has too, their names taken for the models it has
    # (Modern Warfare II's own files hold no operator's name any more: its camos only)
    "mwii": dict(zones=[], text=["eng_global", "eng_code_post_gfx", "eng_global_shared_mp", "eng_global_stream_mp"], mask=2 ** 63 - 1),
    "mwiii": dict(zones=["global", "code_post_gfx", "global_shared_mp", "global_stream_mp"],
                  text=["eng_global", "eng_code_post_gfx", "eng_global_shared_mp", "eng_global_stream_mp"], mask=2 ** 63 - 1),
    "mw4": dict(zones=["global", "code_post_gfx", "global_shared_mp", "global_stream_cfwd_mp"],
                text=["ens_global", "ens_code_post_gfx", "ens_global_shared_mp", "ens_global_stream_mp"], mask=2 ** 63 - 1,
                models=["_pl_", "body_", "head_"], also=["bo7", "bo6", "mwiii"], skins_only=True),
    # the skins' table is Modern Warfare 2019's (Warzone's: it holds Vanguard's too), the English strings Vanguard's
    "mw2019": dict(zones=["code_post_gfx", "global", "global_mp"], text=[], mask=2 ** 63 - 1, needs=["vanguard"]),
    "vanguard": dict(zones=[], text=["eng_global", "eng_global_mp", "eng_code_post_gfx"], mask=2 ** 63 - 1, needs=["mw2019"]),
    # (its zones are in its .ifs archives, given by name)
    # Treyarch's: its operators and their outfits are core_common's, its outfits' code names core_ui's
    # (Battle.net's storage: its zones are given by name)
    "coldwar": dict(zones=["core_common", "core_ui"], text=["en_core_common", "en_core_ui", "en_core_frontend"], mask=2 ** 60 - 1,
                    kinds={"core_common": "aitypes", "core_ui": "bundles"}, archived="casc:{}.ff"),
    "codol": dict(zones=["common_mp"], text=["localized_code_post_gfx_mp"], mask=2 ** 63 - 1, kinds="weapons", archived="{}"),
}

# a text that tells how an operator is had, before its name in the record
UNLOCK = re.compile(r"^(unlock|available|promotional|survive|purchase|complete|reward)", re.I)


# what the developers' operators, shown to nobody, are called
PLACEHOLDER = re.compile(r"^unknown$|mogadishu|\(tasmania\)", re.I)


# a model a character wears
WORN = re.compile(r".*_pl_|^(rex_)?(body|head)_(c_|mp_)")


def iw_hash(text):
    """Infinity Ward's asset hash: FNV-1a 64 on its own basis, lower case."""
    h = 0x47F5817A5EF961BA
    for b in text.lower().replace("\\", "/").encode():
        h = ((h ^ b) * 0x100000001B3) & (2 ** 64 - 1)
    return h


class Texts:
    """The strings a localize export holds, by their key's hash."""
    def __init__(self, files, mask):
        self.of, self.raw, self.mask = {}, {}, mask   # by hash; by key as it is
        for f in files:
            for r in csv.reader(open(f, encoding="utf-8", errors="replace", newline="")):
                if len(r) < 2 or r[0] == "key" or not r[1]:
                    continue
                self.raw.setdefault(r[0], r[1])
                hexed = re.fullmatch("localize_([0-9a-f]+)", r[0].lower())
                self.of.setdefault((int(hexed[1], 16) if hexed else iw_hash(r[0])) & mask, r[1])

    def hash(self, h):
        return self.of.get(h & self.mask, "")

    def key(self, k):
        hexed = re.fullmatch(r"(?:localize_)?([0-9a-f]{12,16})", k.lower())
        return self.hash(int(hexed[1], 16) if hexed else iw_hash(k))


def clean(text):
    """A name as it is shown: no colour code, no placeholder, one line."""
    text = re.sub(r"\^\d|\^:|&&\d", "", text)
    text = re.sub(r"\s+", " ", text).strip().replace("\u2019", "'").replace("\u201c", '"').replace("\u201d", '"')
    # a developer's (SAT_USA_PL_JACK_BASE), a withheld one
    return "" if re.search(r"[a-z0-9]_[a-z0-9]", text, re.I) or text.startswith("[") or len(text) < 2 or len(text) > 60 else text


def titled(name):
    """A name in capitals, as a word is written: WEI LIN is Wei Lin (R0-Z3, REAPER EWR-3 keep their code, PSYOP II its number)."""
    if not name.isupper():
        return name
    return " ".join(w if re.search(r"[\d.]", w) or re.fullmatch("[IVX]{2,}|[^AEIOUY]{2,}", w) else "-".join(p.capitalize() for p in w.split("-")) for w in name.split(" ")).replace("Blackcell", "BlackCell")


def places(zone, wanted):
    """Where a 64-bit number of `wanted` is in the zone, at any alignment: (offset, number)."""
    keys, out = np.array(sorted(wanted), dtype=np.uint64), []
    for shift in range(8):
        a = np.frombuffer(zone, dtype="<u8", offset=shift, count=(len(zone) - shift) // 8)
        out += [(int(i) * 8 + shift, int(a[i])) for i in np.nonzero(np.isin(a, keys))[0]]
    return sorted(out)


def full_name(texts, short):
    """An operator's own name beside the one shown: "Harper, Mike" is Mike Harper."""
    for t in texts:
        m = re.fullmatch(r"([^,]{2,30}), ([^,]{2,30})", t.strip())
        if m:
            return clean(f"{m[2].strip()} {m[1].strip()}")
    return short


def operator_names(records):
    """[(short, full)] of each record's texts in order: [how it is had], NAME, its nationality, "Last, First"..."""
    records = [[] if any(PLACEHOLDER.search(t) for t in r) else [t for t in r if not UNLOCK.match(t)] for r in records]
    # (a name that is a key of another build's strings is not there: the nationality is first then)
    last_first = re.compile(r"[^,]{2,30}, [^,]{2,30}$")
    nations = {x for r in records for x, y in zip(r, r[1:]) if last_first.match(y)}
    out = []
    for r in records:
        named = [t for t in r[:1] if t not in nations]
        short = titled(clean(named[0])) if named else ""
        full = full_name(r[1:4], short)
        out.append((short or full, full))
    return out


def iw_operators(game, conf, work, texts):
    """[(name, codes)]: the skins, "Wirecutter (Mike Harper)", then the operators."""
    # the ids: the string table that numbers what a player owns (id, kind, name, ..., %#hash)
    ids = {}
    for f in glob.glob(f"{work}/{game}/data/stringtables/*.csv"):
        for r in csv.reader(open(f, encoding="utf-8", errors="replace")):
            if len(r) > 3 and r[1] in ("operator_skin", "operator"):
                # (its hash, or the name it is of; Modern Warfare II's and III's tables have none: the row's name)
                own = r[7][2:] if len(r) > 7 and r[7].startswith("%#") else r[2]
                h = int(own, 16) if own != r[2] and re.fullmatch("[0-9a-f]+", own) else iw_hash(own) & conf["mask"]
                ids[h] = (r[1], r[2])
    if conf.get("refs"):
        for r in csv.reader(open(f"{work}/{game}/refs/global.csv", encoding="utf-8")):
            if r[0] == "operator" and re.fullmatch("[0-9a-f]{16}", r[1]):
                ids.setdefault(int(r[1], 16), ("operator", ""))
    zone = open(f"{work}/{game}.zone", "rb").read()
    found = places(zone, ids)
    word = lambda o: struct.unpack_from("<Q", zone, o)[0] if o + 8 <= len(zone) else 0
    # the models of the install, by their name's hash: a skin's are in its record, some called otherwise than it
    # (cdl_home_ranked_mp_250's are cdl_home_ranked_mp_top250)
    models = {}
    for line in open(f"{work}/{game}-models.txt", encoding="utf-8"):
        if line.startswith("asset=") and WORN.search(m := line[6:].rstrip("\n").split("\t")[1]):
            models[iw_hash(m) & conf["mask"]] = m
    worn = {}
    # operatorskin: its own hash, its name's
    skins = {}
    for o, h in found:
        if ids[h][0] == "operator_skin" and h not in skins and (t := clean(texts.hash(word(o + 8)) if word(o + 8) > 2 ** 32 else "")) and not PLACEHOLDER.search(t):
            skins[h] = t
            held = [word(o + 8 * k) & conf["mask"] for k in range(2, 9)]
            for b in held[:2]:   # Black Ops 6: its head's and body's script bundles, which hold them
                for p in glob.glob(f"{work}/{game}/bundles/*/{b:016x}.json"):
                    held += [int(v, 16) & conf["mask"] if re.fullmatch("[0-9a-f]{16}", v) else iw_hash(v) & conf["mask"]
                             for v in re.findall(r'"(\w*_pl_\w+|(?:body|head)_\w+|[0-9a-f]{16})"', open(p, encoding="utf-8").read())]
            worn[h] = [re.sub("_(high|mld|lod|ingame)$", "", models[w]) for w in held if w in models and not re.match("viewlegs|.*_(jack|jill)_base", models[w])]
    if conf.get("skins_only"):
        return worn_names([(titled(n), "", {model_code(w) for w in worn[h]} | {model_code(ids[h][1])}) for h, n in skins.items() if not UNNAMED.match(n)])
    # operator: its own hash, its first skin's; to the next one its texts and every skin it has
    # (its record is where a skin's hash follows its own, or the first place among those: one has none there)
    first, sure = {}, {}
    for o, h in found:
        if ids[h][0] == "operator":
            first.setdefault(h, o)
            if any(ids.get(word(o + 8 * k), ("",))[0] == "operator_skin" for k in (1, 2)):
                sure.setdefault(h, o)
    within = (min(sure.values()), max(sure.values())) if sure else (0, -1)
    starts = sorted(sure.get(h, o) for h, o in first.items() if h in sure or within[0] <= o <= within[1])
    named = places(zone[starts[0]:starts[-1] + 20000], [k for k in texts.of if k > 2 ** 40]) if starts else []
    code = lambda ref: re.sub(r"_skin(?=_|$)", "", ref)
    of_skin, operators = {}, []
    spans = [(at, min(end, at + 20000)) for at, end in zip(starts, starts[1:] + [2 ** 63])]
    names = operator_names([[texts.hash(h) for o, h in named if at < o + starts[0] < end] for at, end in spans])
    for (at, end), (short, full) in zip(spans, names):
        own = collections.OrderedDict((h, ids[h][1]) for o, h in found if at < o < end and ids[h][0] == "operator_skin")
        if not short:
            continue
        name = full if not short or re.sub(r"\W", "", short).lower() in re.sub(r"\W", "", full).lower() else f"{short} ({full})"
        for h in own:
            of_skin.setdefault(h, name)
        # its own code: the words its skins' begin with ("sat_usa_pl_black_seal", "sat_usa_pl_black_bot": pl_black)
        ref = ids[word(at)][1]
        if not ref:
            heads = collections.Counter(m[0] for r in own.values() if (m := re.search(r"pl_[^_]+", r)))
            head = heads.most_common(1)[0] if heads else ("", 0)
            # one skin alone, or a word several operators' skins begin with (pl_cdl): the skins' own codes only
            ref = head[0] if head[1] > 1 and head[1] * 2 > len(own) else ""
        operators.append((name, ref))
    clash = collections.Counter(r for _, r in {(n, r) for n, r in operators})
    rows = []
    for h, name in skins.items():
        who = of_skin.get(h, "")
        rows.append((f"{name} ({who.replace(' (', ', ').rstrip(')')})" if who and who.lower() != name.lower() else name, [code(ids[h][1])] + worn[h]))
    rows += [(n, [code(r)]) for n, r in dict.fromkeys(operators) if r and clash[r] == 1]
    # a skin with no name in the files is its operator's, not another skin's its code begins as
    known = {code(ids[h][1]) for h in skins}
    rows += [(name, [code(ids[h][1])]) for h, name in of_skin.items() if code(ids[h][1]) not in known]
    return [(n, [short_code(c) for c in cs]) for n, cs in rows]


# a skin with no name of its own
UNNAMED = re.compile(r"^(locked|default)$", re.I)


def model_code(model):
    """What a body's and a head's names share with their other assets: head_mp_hutch_iw9_8_1_lod1 is hutch_iw9_8_1."""
    return re.sub(r"(_lod\d|_blendshape|_pc|_ms|_sony)+$", "", re.sub("^(rex_)?(body|head)_(c_)?(mp_)?", "", model.lower()))


def worn_names(rows):
    """[(name, codes)] of [(name, operator, models)]: a head or a body that skins of several names wear is none of
    them; one several operators wear (a league's kit) has the kit's name alone."""
    names, owners = collections.defaultdict(set), collections.defaultdict(set)
    for name, whose, worn in rows:
        for m in worn:
            names[m].add(name)
            owners[m].add(whose)
    return [(f"{name} ({whose})" if whose and whose.lower() not in name.lower() and len(owners[m]) == 1 else name, [m])
            for name, whose, worn in rows for m in sorted(worn) if m and len(names[m]) == 1]


def bundle_skins(game, conf, work, texts):
    """[(name, codes)] of the operatorskin script bundles: its name's string and its body and head models. An
    operator is the string that a skin's begins with (operators/hutch_western of operators/hutch_western_10)."""
    keys, rows = {k.lower(): v for k, v in texts.raw.items()}, []
    text = lambda key: titled(clean(keys.get(key.lower()) or texts.key(key)))
    refs = {r[2] for f in glob.glob(f"{work}/{game}/data/stringtables/*.csv")
            for r in csv.reader(open(f, encoding="utf-8", errors="replace")) if len(r) > 3 and r[1] == "operator"}
    for f in glob.glob(f"{work}/{game}/bundles/*/*.json"):
        head = open(f, encoding="utf-8").read()
        if '"operatorskin"' not in head[:400]:
            continue
        fields = {x["key"]: x["value"] for x in json.loads(head)["fields"] if isinstance(x.get("value"), str)}
        key = fields.get("name", "").lower()
        if not (name := text(key)) or PLACEHOLDER.search(name):
            continue
        at, _, ref = key.rpartition("/")
        parts = ref.split("_")
        whose = next((w for n in range(len(parts), 0, -1) if (x := "_".join(parts[:n])) in refs and (w := text(f"{at}/{x}"))), "")
        if UNNAMED.match(name):
            name = whose
        rows.append((name, whose, {model_code(v) for v in fields.values() if WORN.match(v.lower())} - {""}))
    return worn_names(rows)


class Missing(Exception):
    """What a game's names are read from is not there."""


def strings_en(game, keys, folder):
    """Writes the English strings of `keys` that the exports of `folder` hold to skin_names_en.json."""
    said = {}
    for f in sorted(glob.glob(f"{folder}/{game}/localize/*.csv")):
        have = {k.lower(): v for k, v in Texts([f], 2 ** 63 - 1).raw.items()}
        for k in keys:
            if k.lower() in have:
                said.setdefault(k.lower(), [have[k.lower()], os.path.basename(f)[:-4]])
    if not said:
        raise Missing(f"no string of its tables in {folder}/{game}/localize")
    every = json.load(open(STRINGS_EN, encoding="utf-8")) if os.path.exists(STRINGS_EN) else {}
    every[game] = dict(sorted(said.items()))
    with open(STRINGS_EN, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + ",\n".join(f'"{g}": {{\n' + ",\n".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in of.items()) + "}"
                                    for g, of in sorted(every.items())) + "\n}\n")
    print(f"{game}: {len(said)} English strings kept")


# what the assets of Modern Warfare 2019's skins begin with or hold: its installs have most skins' images, few models
SKIN_ASSETS = "body_,head_,c_s4_,_codl_"


def codes_there(work):
    """Whether an asset of the Modern Warfare 2019 install, of any type, has a code in its name."""
    words = set()
    for line in open(f"{work}/mw2019-assets.txt", encoding="utf-8", errors="replace"):
        if line.startswith("asset="):
            for name in line.split("\t")[1].lower().split("&"):
                w = re.split("[^a-z0-9]+", name)
                words.update("_".join(w[i:j]) for i in range(min(len(w), 4)) for j in range(i + 1, len(w) + 1))
    return words


def table_keys(work):
    """The strings Modern Warfare 2019's tables name: its operators', its skins' that the install has."""
    read = lambda name: csv.reader(open(f"{work}/mw2019/data/stringtables/{name}.csv", encoding="utf-8", errors="replace"))
    there = codes_there(work)
    return {r[2] for r in read("operators") if len(r) > 2} | {r[3] for r in read("operatorskins") if len(r) > 5 and {model_code(r[4]), model_code(r[5])} & there}


def table_skins(game, conf, work, texts):
    """[(name, codes)] of Modern Warfare 2019's operatorskins table: a skin's code, its operator, its name's string,
    its body and head models."""
    read = lambda name: csv.reader(open(f"{work}/mw2019/data/stringtables/{name}.csv", encoding="utf-8", errors="replace"))
    keys = {k.lower(): v for k, v in Texts(sorted(glob.glob(f"{work}/vanguard/localize/*.csv")), conf["mask"]).raw.items()}
    if not keys:
        raise Missing("Vanguard's English strings")
    # Modern Warfare 2019's own first: Vanguard's copy of them is older ("Smoke" for Poloski) and without Cold War's
    own = {k: v[0] for k, v in json.load(open(STRINGS_EN, encoding="utf-8"))["mw2019"].items()} if game == "mw2019" else {}
    # (Vanguard's own strings are operator/wade_skin_j, the table's lua_menu_wz320/wade_skin_j)
    theirs = lambda key: clean(keys.get(key.lower()) or keys.get("operator/" + key.lower().split("/")[-1]) or "")
    text = lambda key: titled(clean(own.get(key.lower(), "")) or theirs(key))
    who = {r[1]: text(r[2]) for r in read("operators") if len(r) > 2}
    there, rows = codes_there(work) if own else set(), []
    for r in read("operatorskins"):
        name = text(r[3]) if len(r) > 5 else ""
        # (Vanguard's own are c_s4_mp_usa_wade_11; the table's others are Modern Warfare's and Cold War's)
        if not name or UNNAMED.match(name) or game == "vanguard" and not r[4].startswith("c_"):
            continue
        whose = who.get(r[2]) or text("operator/" + re.sub("^s4_", "", r[2]).split("_")[0])
        worn = {model_code(r[4]), model_code(r[5])}
        # (one that Vanguard's strings do not name: when the install has it)
        if own and not theirs(r[3]):
            worn &= there
        rows.append((name, whose, worn))
    return worn_names(rows)


def models_of(game, work):
    return "|".join("_" + line.rstrip("\n").split("\t")[1].lower() + "_" for line in open(f"{work}/{game}-models.txt", encoding="utf-8") if line.startswith("asset="))


def short_code(code):
    """From the "pl" on, as every asset of a skin names it: sat_usa_pl_black_seal is pl_black_seal. A model without
    one, from what follows its part: head_c_jup_mp_kilo_11 is jup_mp_kilo_11."""
    m = re.search(r"(?:^|_)(pl_.+)$", code)
    return m[1] if m else re.sub(r"^(rex_)?(body|head)_(c_)?", "", code)


# a part of a body: what follows an outfit's code in its models' names (c_t9_usa_pl_adler_vbss_torso_viewbody)
BODY_PART = re.compile(r"_(head|helmet|hat|hair|torso|arms|body|viewarms|viewlegs|viewbody|viewmodel|lowerbody|legs|gloves)\d*(?=_|$)")


def fnv(text):
    """Treyarch's asset hash: FNV-1a 64, lower case."""
    h = 0xCBF29CE484222325
    for b in text.lower().replace("\\", "/").encode():
        h = ((h ^ b) * 0x100000001B3) & (2 ** 64 - 1)
    return h


def treyarch_operators(game, conf, work, texts):
    """[[name, codes, other names]] of Black Ops Cold War: an operator (characterbodytype) lists its outfits
    (playeroutfit), an outfit its skins and the models they all wear. A model of several skins is shown as the first
    of them (variant 0), or as none when nothing tells which, and found by every one's name."""
    block = lambda field: field.get("fields", {}) if isinstance(field, dict) else {}
    bits = lambda field: int(field["id"], 16) & conf["mask"] if isinstance(field, dict) else 0
    read = lambda kind: [json.load(open(f, encoding="utf-8")) for f in sorted(glob.glob(f"{work}/{game}/aitypes/*/{kind}/*.json"))]
    named = lambda field: titled(clean(texts.hash(bits(field)))) if bits(field) else ""

    def skin_name(name, description):
        # (a word its description writes in capitals among others keeps them: "Portnova's EOD Skin")
        said, about = clean(texts.hash(bits(name))) if bits(name) else "", texts.hash(bits(description)) if bits(description) else ""
        kept = {w for w in re.findall(r"\w+", said) if len(w) > 1 and w.isupper() and not about.isupper() and re.search(rf"\b{w}\b", about)}
        return re.sub(r"\w+", lambda m: m[0].upper() if m[0].upper() in kept else m[0], titled(said))
    # the skins' code names, by hash: the bundles of the store's items hold them
    ids = {}
    for f in glob.glob(f"{work}/{game}/bundles/*/*.json"):
        for ref in re.findall(r'"#(\w+)"', open(f, encoding="utf-8").read()):
            ids.setdefault(fnv(ref) & conf["mask"], ref.lower())

    # the install's models: a dump gives their hash, not every name
    models_by = {}
    for line in open(f"{work}/{game}-models.txt", encoding="utf-8"):
        if line.startswith("asset="):
            m = line.rstrip("\n").split("\t")[1].lower()
            models_by[fnv(m) & conf["mask"]] = m

    whose = collections.defaultdict(set)
    for o in read("characterbodytype"):
        for outfit in block(o["fields"].get("0x0048")).values():
            if isinstance(outfit, dict) and outfit.get("asset", outfit.get("ref")) == "playeroutfit":
                whose[bits(outfit)].add(named(o["fields"]["0x0008 displayName"]))

    def full(name, who):
        return f"{name} ({who})" if who and who.lower() != name.lower() else name

    # what a code is: for each outfit it is of, (skin, operator) of the one shown (None: not told), then of all
    worn, skin_of = collections.defaultdict(list), {}
    for o in read("playeroutfit"):
        rows, at = [], lambda n, field: skins.get(next((k for k in skins if k.endswith(f" [{n}].{field}")), ""), 0)
        skins = block(o["fields"].get("0x00e8 skins"))
        # (one operator's in the files; a name true for each when there are more)
        who = next(iter(w)) if len(w := whose[int(o["id"], 16) & conf["mask"]] - {""}) == 1 else ""
        for n in range(o["fields"]["0x00e0 skinCount"]):
            # (the row's name, never the outfit's own; no id: the skin of nobody, a placeholder)
            if (skin := bits(at(n, "id"))) and (name := skin_name(at(n, "displayName"), at(n, "description"))):
                rows.append((name, who, at(n, "variant")))
                if skin in ids:
                    skin_of[short_code(re.sub("^po_", "", ids[skin]))] = (full(name, who), frozenset())
        if not rows:
            continue
        shown = next((r for r in rows if r[2] == 0), None) or (rows[0] if len({r[0] for r in rows}) == 1 else None)
        for m in sorted({models_by[h] for f in outfit_models(o["fields"]) if (h := bits(f)) in models_by}):
            worn[m].append((shown and shown[:2], {r[:2] for r in rows}))

    truth = {}
    for m, outfits in worn.items():
        every, shown = {s for _, rows in outfits for s in rows}, {s for s, _ in outfits}
        if len(outfits) > 60 or "_gibs_" in m:
            continue   # (what any body has)
        name = ""
        if None not in shown and len({n for n, _ in shown}) == 1:
            n, who = next(iter(shown))
            name = full(n, who) if len({w for _, w in every}) == 1 else n   # (two operators': the skin's alone)
        truth[m] = (name, frozenset(full(*s) for s in every) - {name})

    # the codes: what an outfit's models have in common (pl_adler_vbss) when all that hold it say the same, else the models'
    stem = lambda m: short_code(BODY_PART.split(m, maxsplit=1)[0])
    of_stem = collections.defaultdict(set)
    for m, t in truth.items():
        of_stem[stem(m)].add(t)
    # (never an operator's own word: pl_mason is a skin, and what every Mason's begins with, the campaign's too)
    head = re.compile(r"pl_(starter\d_)?[^_]+")
    codes = {c: t for c, t in skin_of.items() if not head.fullmatch(c)}
    for c, ts in of_stem.items():
        if len(ts) == 1 and not head.fullmatch(c) and (c not in skin_of or skin_of[c][0] == next(iter(ts))[0]):
            codes[c] = next(iter(ts))

    # an operator by the words its skins begin with (pl_adler, pl_mi6), where they are nobody else's
    heads = collections.defaultdict(collections.Counter)
    for m, outfits in worn.items():
        if m in truth and (h := head.search(stem(m))):
            for w in {w for _, rows in outfits for _, w in rows if w}:
                heads[h[0]][w] += 1
    for h, by in heads.items():
        if len(by) == 1:
            codes.setdefault(h, (next(iter(by)), frozenset()))

    # as InGameNames finds it: the code of most words, then the first
    def found(model):
        words, best = model.split("_"), None
        for i in range(len(words)):
            for j in range(len(words), i, -1):
                if (c := "_".join(words[i:j])) in codes and (best is None or j - i > best[0]):
                    best = (j - i, codes[c])
        return best and best[1]
    for _ in range(3):   # (a model's own code can be a part of another's)
        for m, t in truth.items():
            if found(m) != t:
                codes[short_code(m)] = t
    # a model no outfit holds, whose outfit's code is of several skins: its operator alone
    for m in sorted(models_by.values()):
        if m not in truth and len(ts := of_stem.get(stem(m), ())) > 1 and (h := head.search(stem(m))) and len(heads.get(h[0], ())) == 1:
            codes[short_code(m)] = (next(iter(heads[h[0]])), frozenset())
    wrong = [m for m, t in truth.items() if found(m) != t]
    print(f"   {game}: {len(skin_of)} skins with a code, {len(truth)} models, {sum(not t[0] for t in truth.values())} shown as none, {len(wrong)} not as their outfit says", wrong[:5])

    rows = collections.defaultdict(list)
    for c, t in codes.items():
        rows[t].append(c)
    return [[name, " ".join(sorted(cs))] + ([sorted(also)] if also else []) for (name, also), cs in sorted(rows.items(), key=lambda r: (r[0][0], sorted(r[0][1])))]


def outfit_models(fields):
    """The models an asset's dump points to, through its own blocks."""
    for v in fields.values():
        if isinstance(v, dict):
            if v.get("asset", v.get("ref")) == "xmodel":
                yield v
            yield from outfit_models(v.get("fields", {}))


def iw_camos(game, conf, work, texts):
    """[(name, codes)] of the script bundles that name a camo: ref its code name, name its string."""
    out = {}
    for f in glob.glob(f"{work}/{game}/bundles/*/*.json"):
        head = open(f, encoding="utf-8").read()
        if "camo" not in head:
            continue
        fields = {x.get("key"): x.get("value") for x in json.loads(head).get("fields", []) if isinstance(x, dict)}
        ref, name = fields.get("ref"), fields.get("name")
        if isinstance(ref, str) and isinstance(name, str) and "camo" in ref.split("_") and ref not in out and (t := clean(texts.key(name))):
            out[ref] = t
    return [(n, [r]) for r, n in out.items()]


def string_camos(game, conf, work, texts):
    """[(name, codes)] where a camo's name is the string of its code: camos/camo_01g."""
    return [(clean(v), [m[1]]) for k, v in texts.raw.items() if (m := re.fullmatch(r"camos/(\w*camo_\w+)", k.lower())) and not m[1].endswith("_desc")]


# what Call of Duty Online writes in Latin letters beside a weapon's name in Chinese: an event, a kind of launcher
CODOL_NOT = re.compile(r"^(QQ|EGM|CQC|Tech|S1|\.50)$|CCL")


def codol_weapons(game, conf, work, texts):
    """[(name, codes)]: the weapons of Call of Duty Online, whose names are in Chinese but for the weapon's own,
    kept when it is in Latin letters: "AK-47 <leopard print>" is AK-47."""
    out = []
    for f in sorted(glob.glob(f"{work}/{game}/weapons/common_mp/weapon/*.json")):
        m = re.search(r'displayName"\s*:\s*\{\s*"string"\s*:\s*"([^"]+)"', open(f, encoding="utf-8", errors="replace").read())
        latin = re.search(r"[A-Za-z.][A-Za-z0-9 .'/-]*[A-Za-z0-9]", texts.raw.get(m[1], "") if m else "")
        if not latin:
            continue
        words = latin[0].split()
        last = next((i for i, w in enumerate(words) if re.search(r"\d", w)), 0)
        name = " ".join(words[:last + 1])
        if not CODOL_NOT.search(name):
            out.append((name, [re.sub("_mp$", "", os.path.basename(f)[:-5])]))
    return out


# a game's kinds of names (InGameNames.h's groups) and what reads them
READERS = collections.defaultdict(lambda: {"operators": iw_operators, "camos": iw_camos}, codol={"weapons": codol_weapons},
                                  mwii={"camos": string_camos}, mwiii={"operators": bundle_skins, "camos": iw_camos},
                                  coldwar={"operators": treyarch_operators}, mw2019={"operators": table_skins}, vanguard={"operators": table_skins})


def merged(rows):
    """One entry a name, its codes together: [[name, "code code"]], in the name's order."""
    of, said = collections.OrderedDict(), collections.defaultdict(list)
    for name, codes in rows:
        for c in codes:
            if name and name not in said[c.lower()]:
                said[c.lower()].append(name)
    # a code of two names: the one that says the other too, else both ("A / B")
    one = {}
    for c, names in said.items():
        names = [n for n in names if not any(n != m and n.lower() in m.lower() for m in names)]
        one[c] = " / ".join(names[:3])
        if len(names) > 1:
            print("  ", c, "is", names)
    rows = [(one[c.lower()], [c]) for _, codes in rows for c in codes if c.lower() in one]
    for name, codes in rows:
        if name:
            of.setdefault(name, []).extend(c.lower() for c in codes if c)
    # a code that another of the same name begins finds its assets too
    short = lambda c: [x for x in dict.fromkeys(c) if not any(f"_{y}_" in f"_{x}_" for y in c if y != x)]
    return [[n, " ".join(short(c))] for n, c in sorted(of.items()) if c]


def installs(work):
    report = f"{work}/installs.txt"
    run(["list-installs", "--report", report])
    out = {}
    for line in open(report, encoding="utf-8", errors="replace"):
        if m := re.search(r"disk=(\S+) .*path=(.*)", line.strip()):
            out.setdefault(m[1], m[2])
    return out


def run(args):
    return subprocess.run([EXE] + args, env={**os.environ, "GRAYWOLF_NO_UPDATE": "1"}).returncode


# where a game's zones are: Call of Duty HQ holds several games', each in its own folder
FOLDER = {"mw4": "cod26", "bo7": "cod25", "bo6": "cod24", "mwiii": "cod23", "mwii": "cod22"}


def fast_files(game, install, stems):
    out = {}
    for sub in (FOLDER.get(game, ""), "", "zone", "main"):
        for s in stems:
            p = os.path.join(install, sub, s + ".ff")
            if s not in out and os.path.exists(p):
                out[s] = p
    return out


def kinds_of(conf, zone):
    kinds = conf.get("kinds", "data,bundles")
    return kinds[zone] if isinstance(kinds, dict) else kinds


def free_memory():
    """The memory free, in bytes."""
    class Status(ctypes.Structure):
        _fields_ = [("length", ctypes.c_uint32), ("load", ctypes.c_uint32)] + [(n, ctypes.c_uint64) for n in ("total", "free", "a", "b", "c", "d", "e")]
    s = Status(length=ctypes.sizeof(Status))
    return s.free if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s)) else 2 ** 63


def stamp(path, args):
    """What an export depends on: GrayWolf, the zone, the command. None when it is not known."""
    of = lambda p: [os.path.getsize(p), os.path.getmtime(p)]
    return json.dumps([of(EXE), of(path), args]) if path and os.path.exists(path) else None


def exports(game, conf, install, work):
    """[(arguments, what it writes, the file it reads)] of a game. Each zone has a folder of its own: two of them
    can hold a table of the same name."""
    stems = conf["zones"] + conf["text"]
    files = {s: conf["archived"].format(s) for s in stems} if conf.get("archived") else fast_files(game, install, stems)
    # (a zone in an archive is known by the install's own version)
    source = lambda s: os.path.join(install, ".build.info") if conf.get("archived") else files[s]
    out = []
    for s in stems:
        kinds = "localize" if s in conf["text"] else kinds_of(conf, s) + (",refs" if conf.get("refs") and s == "global" else "")
        if s in files:
            part = f"{work}/parts/{game}-{s}"
            out.append((["disk-export", "--game", game, files[s], "--install", install, "--type", kinds, "--out", part, "--report", f"{work}/{game}-{s}.txt"], part, source(s)))
    # (the models tell which of another game's skins it has, and what a record's hashes are; of the whole install: read each time)
    read = READERS[game].get("operators")
    where = lambda names, *more: out.append((["disk-where", install, "--game", game, *more, "--report", f"{work}/{game}-{names}.txt"], f"{work}/{game}-{names}.txt", None))
    if conf.get("also") or read in (iw_operators, treyarch_operators):
        where("models", "--type", "model", "--name-filter", ",".join(conf.get("models", ["_pl_"])))
    if game == "mw2019":
        where("assets", "--name-filter", SKIN_ASSETS)
    if read is iw_operators and "global" in files:
        out.append((["zone-decompress", files["global"], f"{work}/{game}.zone"], f"{work}/{game}.zone", files["global"]))
    return out


def export_all(todo, jobs):
    """Runs the exports, `jobs` at once, one more only while 5 GB of memory are free; one that a run before made of
    the same zone with the same GrayWolf is kept."""
    turn, started = threading.Lock(), []

    def one(job):
        args, made, source = job
        said, kept, report = stamp(source, args), made + ".stamp", args[-1] if args[-2] == "--report" else made
        if said and all(os.path.exists(f) for f in (made, report, kept)) and open(kept, encoding="utf-8").read() == said:
            return "kept"
        with turn:
            # (one just begun has not taken its own yet: 1 GB)
            while free_memory() < (5 + sum(time.time() - t < 30 for t in started)) * 2 ** 30:
                time.sleep(2)
            started.append(time.time())
            for before in (kept, report):
                if os.path.exists(before):
                    os.remove(before)
            if os.path.isdir(made):
                shutil.rmtree(made)
            at = subprocess.Popen([EXE] + args, env={**os.environ, "GRAYWOLF_NO_UPDATE": "1"}, creationflags=subprocess.BELOW_NORMAL_PRIORITY_CLASS)
            time.sleep(0.5)
        if at.wait() == 0 and said:
            with open(kept, "w", encoding="utf-8") as f:
                f.write(said)
        return "made"
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        print("exports:", dict(collections.Counter(pool.map(one, todo))))


def join_parts(game, conf, work):
    """One folder a game, <work>/<game>, of its zones' in their order: a later one's file replaces an earlier one's."""
    shutil.rmtree(f"{work}/{game}", ignore_errors=True)
    for s in conf["zones"] + conf["text"]:
        part = f"{work}/parts/{game}-{s}/{game}"
        for folder, _, names in os.walk(part):
            to = os.path.join(f"{work}/{game}", os.path.relpath(folder, part))
            os.makedirs(to, exist_ok=True)
            for n in names:
                if os.path.exists(t := os.path.join(to, n)):
                    os.remove(t)
                os.link(os.path.join(folder, n), t)


def names_of(game, conf, work, games):
    """{kind: [[name, "code code"]]} of a game; Missing when a zone, its strings or a kind's rows are not there."""
    for zone in conf["zones"] + conf["text"]:
        report = f"{work}/{game}-{zone}.txt"
        if not os.path.exists(report) or "result=ok" not in open(report, encoding="utf-8", errors="replace").read():
            raise Missing(f"zone {zone} was not read")
    texts = Texts(sorted(glob.glob(f"{work}/{game}/localize/*.csv")), conf["mask"])
    if any("data" in kinds_of(conf, zone) for zone in conf["zones"]) and not glob.glob(f"{work}/{game}/data/stringtables/*.csv"):
        raise Missing("no string table in its zones")
    if conf["text"] and not texts.raw:
        raise Missing("no string in its English zones")
    # (Cold War's are whole: a model's skins stay apart, merged() makes one name of them)
    whole = lambda rows, read: rows if read is treyarch_operators else merged(rows)
    out = {kind: whole(read(game, conf, work, texts), read) for kind, read in READERS[game].items()}
    for other in conf.get("also", []):
        models, has = models_of(game, work), {c for _, codes in out["operators"] for c in codes.split()}
        for name, codes in games.get(other, {}).get("operators", []):
            if codes := [c for c in codes.split() if c not in has and f"_{c}_" in models]:
                out["operators"].append([name, " ".join(codes)])
    if none := [kind for kind, rows in out.items() if not rows]:
        raise Missing(f"no {none[0]} read")
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", required=True, help="a folder for the exports")
    ap.add_argument("--game", action="append", choices=sorted(IW), help="these games only")
    ap.add_argument("--install", action="append", default=[], metavar="GAME=FOLDER", help="where a game list-installs does not find is (codol)")
    ap.add_argument("--reuse", action="store_true", help="read the exports a run before left in --work")
    ap.add_argument("--jobs", type=int, default=8, help="how many exports at once (8)")
    ap.add_argument("--strings", metavar="FOLDER", help="write skin_names_en.json from the English zones' exports in it, and stop")
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args()
    if a.strings:
        return strings_en("mw2019", table_keys(a.work), a.strings)
    os.makedirs(a.work, exist_ok=True)
    old = json.load(open(a.out, encoding="utf-8"))["games"] if os.path.exists(a.out) else {}
    where = {} if a.reuse else {**installs(a.work), **dict(i.split("=", 1) for i in a.install)}
    games, failed = dict(old), []
    if not a.reuse:
        needed = dict.fromkeys(g for game in a.game or IW if game in where for g in [game] + IW[game].get("needs", []) if g in where)
        export_all([job for g in needed for job in exports(g, IW[g], where[g], a.work)], a.jobs)
        for g in needed:
            join_parts(g, IW[g], a.work)
    for game in sorted(a.game or IW, key=lambda g: len(IW[g].get("also", []))):
        conf = IW[game]
        if not a.reuse and game not in where:
            print(f"{game}: not installed, kept as it is")
            continue
        try:
            made = names_of(game, conf, a.work, games)
        except (Missing, OSError, KeyError, ValueError) as e:
            print(f"ERROR: {game}: {type(e).__name__}: {e}: its names are left as they are", file=sys.stderr)
            failed.append(game)
            continue
        games[game] = made
        print(game, {k: len(v) for k, v in made.items()})
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write('{\n"same": ' + json.dumps(SAME) + ',\n"context": {"weapons": ["viewmodel", "weapon"], "operators": [], "camos": ["camo", "camos"]},\n"games": {\n')
        f.write(",\n".join(f'"{g}": {{\n' + ",\n".join(f'"{k}": [\n' + ",\n".join(json.dumps(r, ensure_ascii=False) for r in rows) + "]"
                                                       for k, rows in games[g].items()) + "}" for g in sorted(games)))
        f.write("\n}}\n")
    if failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
