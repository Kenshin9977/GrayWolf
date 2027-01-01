#!/usr/bin/env python3
"""Writes weapon_names_games.json and weapon_names_games_more.json beside it: every weapon's in-game name in English with its code names, read from
the installed games' own files by GrayWolf itself. No community list is read.

  py -3.11 tools/weapon-names/weapon_names_games.py --work K:/tmp/weapons                every game installed
  py -3.11 tools/weapon-names/weapon_names_games.py --work K:/tmp/weapons --game bo7     one
  ... --reuse                                                                            the exports of a run before
  ... --install codol=<folder>                                                           a game list-installs does not find
  ... --english <folder>      <folder>/<game>/...: the English language zones of games installed in another language,
                              laid out as in the game (Steam's own files: one depot a language)

The link, the same in every game: the weapon asset names a localized string (its key, or the key's hash), the language
zones hold it. Both come from the disk exports (--type weaponstats: a zone's facts, or --type weapons: the asset's dump,
where there are no facts; --type localize).

weapon_names_games.json: {game: [[name, "code code ~weak"]]}, the weapons, each name an English string of the games'
files. `~`: a word that is something else elsewhere, which counts in a name with a weapon word only (InGameNames.h).
weapon_names_games_more.json, each {game: ...} too:
  equipment  the same for grenades, gadgets, streaks, turrets; upgraded: Pack-a-Punch names; variants: a weapon's
             own named variants (WWII's "Der Adler" of luger_loot3, Advanced Warfare's "AK12 - Bleeder", Black Ops 7's prestige "Killswitch" of ar_kite)
  counts     how many weapon assets each game has, and what became of each
weapon_names_en.json: {game: {key: [text, zone]}}, the strings used of --english's files, so that a run without them gives
the same names. A name with no English string is left out and counted (not_english), never guessed.
"""
import argparse, collections, concurrent.futures, csv, ctypes, glob, importlib.util, json, os, re, shutil, struct, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
OUT, MORE = os.path.join(HERE, "weapon_names_games.json"), os.path.join(HERE, "weapon_names_games_more.json")
ENGLISH = os.path.join(HERE, "weapon_names_en.json")
_spec = importlib.util.spec_from_file_location("display_names", os.path.join(HERE, "..", "display-names", "display_names.py"))
dn = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(dn)   # what runs GrayWolf, finds the installs, hashes and cleans a string

LANGUAGE = r"(localized_|patch_)*(code_|common|nazi_)"
IW_TEXT = r"(global|code_post_gfx|ingame)"
NOT_A_MAP = r"(?!.*(_load$|_load_|techset|playlist|_tr$)|ui)"
SHARED = NOT_A_MAP + r"(?!(eng|fra)_).*(common|global|patch|code|dlc|zm|cp_|loot|weapon)"

COLD_WAR_ZOMBIES = ("silver", "gold", "platinum", "tungsten")

# Where a game's strings and weapons are: (folder, the zones' names).
#   text: its English zones; french: its French ones (alone in an install in French, else what tells the languages apart)
#   casc: the zones by name, in the install's archives; archives: Call of Duty 1 and 2, read whole
#   dump: what --type besides weaponstats gives a weapon's models, or its display name when at display (a dump's field)
#   remade: the same game made again (or first), whose English string of the same key is this one's when it has none
#   carries: the games whose weapons it has too, by the same keys: their string where its own cannot be read (GrayWolf
#            keeps no text of a string cipher it is not sure of)
#   build: which install, where list-installs finds several (a part of its path); other: a second one, in French
GAMES = {
    "cod1": dict(archives="Main"),
    "cod2": dict(archives="main"),
    "cod4": dict(dump="", remade="mwr", french=("zone/french", LANGUAGE), weapons=[("zone/french", NOT_A_MAP + "(?!localized)")]),
    "waw": dict(build="Old Call of Duty World at War", text=("zone/english", LANGUAGE), weapons=[("zone/english", NOT_A_MAP + "(?!localized)")],
                other=("Call of Duty World at War", ("zone/French", LANGUAGE))),
    "mw2": dict(build="(32-bit)", text=("zone/english", LANGUAGE), weapons=[("zone/english", NOT_A_MAP + "(?!localized)")],
                other=("Call of Duty Modern Warfare 2", ("zone/french", LANGUAGE))),
    "bo1": dict(text=("zone/English", r"en_(patch|code|common|frontend|zombie)"), french=("zone/French", r"fr_(code|common|frontend|zombie|patch)"), weapons=[("zone/Common", NOT_A_MAP)]),
    "mw3": dict(build="Call of Duty Modern Warfare 3", text=("zone/english", LANGUAGE), french=("zone/french", LANGUAGE), weapons=[("zone/dlc", NOT_A_MAP), ("zone/french", NOT_A_MAP + "(?!localized)")]),
    "bo2": dict(build="K:", text=("zone/english", r"en_(code|common|patch|frontend)"), french=("zone/french", r"fr_(code|common|patch|frontend)"), weapons=[("zone/all", NOT_A_MAP)]),
    "ghosts": dict(text=("english", r"eng_(patch_)?(code|common|ui|mp_alien)"), french=("french", r"fra_(patch_)?(code|common|ui)"), weapons=[("", SHARED)]),
    "aw": dict(text=("english", r"eng_(patch_)?(code|common|ui)"), french=("french", r"fra_(patch_)?(code|common|ui)"), weapons=[("", SHARED)]),
    "bo3": dict(dump="gdt", text=("zone", r"en_(core|zm|mp|cp)_(patch|common)$"),
                weapons=[("zone", r"(core|mp|zm|cp)_(common|patch)$|core_frontend_patch$|zm_(?!.*(load|_patch|_all$))|cp_(?!.*(load|_patch|_all$|sh_|mrg_))")]),
    "iw": dict(text=("english", r"eng_(patch_)?(code|common|global|ui)"), french=("french", r"fra_(patch_)?(code|common|global|ui)"), weapons=[("", SHARED)]),
    "mwr": dict(text=("english", r"eng_(patch_)?(code|common|ui)"), french=("french", r"fra_(patch_)?(code|common|ui)"), weapons=[("", SHARED)]),
    "ww2": dict(text=("english", r"eng_(patch_)?(code|common|ui)"), french=("french", r"fra_(patch_)?(code|common|ui)"), weapons=[("", SHARED)]),
    "codol": dict(casc=dict(text=["localized_code_post_gfx_mp", "localized_common_mp"], weapons=["common_mp", "code_post_gfx_mp"]), chinese=True),
    "bo4": dict(casc=dict(text=["en_core_ui", "en_core_common", "en_core_frontend", "en_zm_common", "en_mp_common", "en_wz_common"], french=["fr_core_ui", "fr_core_common"],
                          weapons=["core_ui", "core_common", "core_frontend", "zm_common", "mp_common", "wz_common"])),
    "coldwar": dict(casc=dict(text=["en_core_ui", "en_core_common", "en_core_frontend", "en_zm_common", "en_mp_common", "en_cp_common"] + [f"en_zm_{m}" for m in COLD_WAR_ZOMBIES], french=["fr_core_ui", "fr_core_common"],
                              weapons=["core_common", "core_ui", "core_frontend", "mp_common", "zm_common", "cp_common"] + [f"zm_{m}" for m in COLD_WAR_ZOMBIES])),
    "mw2cr": dict(remade="mw2", casc=dict(french=["fra_common", "fra_code_post_gfx", "fra_patch_common", "fra_patch_code_post_gfx"],
                            weapons=["common", "code_post_gfx"] + """af_caves af_chase airport arcadia boneyard cliffhanger contingency dc_whitehouse dcburning
                             dcemp ending estate favela favela_escape gulag invasion oilrig roadkill trainer""".split())),
    "mw2019": dict(dump="", build="Steam", text=("english", r"eng_(global|code_post_gfx|common)"), french=("french", r"fra_(global|code_post_gfx|common)"), weapons=[("", r"(global|common)")]),
    "vanguard": dict(dump="weapons", display="0x0010", text=("", r"eng_"), weapons=[("", r"(global|common)")]),
    "mwii": dict(dump="weapons", carries=("mwiii",), display="0x0040", build="SteamLibrary", text=("", "eng_" + IW_TEXT), french=("", "fra_" + IW_TEXT), weapons=[("", r"(global|ingame)")]),
    "mwiii": dict(dump="", text=("cod23", "eng_" + IW_TEXT), french=("cod23", "fra_" + IW_TEXT), weapons=[("cod23", r"(global|ingame)")]),
    "mwiii_sp": dict(dump="", text=("sp23", "eng_" + IW_TEXT), weapons=[("sp23", r"(global|ingame)")]),
    "bo6": dict(dump="", text=("cod24", "ens_" + IW_TEXT), french=("cod24", "fra_" + IW_TEXT), weapons=[("cod24", r"(global|ingame)")]),
    "bo6sp": dict(dump="", text=("sp24", "ens_" + IW_TEXT), weapons=[("sp24", r"(global|ingame)")]),
    "bo7": dict(dump="", build="Call of Duty HQ", text=("cod25", "ens_" + IW_TEXT), french=("cod25", "fra_" + IW_TEXT), weapons=[("cod25", r"global")]),
    "mw4": dict(dump="", carries=("bo7", "bo6", "mwiii", "mwii"), build="Call of Duty HQ", text=("cod26", "ens_" + IW_TEXT), french=("cod26", "fra_" + IW_TEXT), weapons=[("cod26", r"(global|ingame)(?!_gametype)")]),
}
BITS = 2 ** 60 - 1   # the bits of a string key's hash every game keeps


# ---- the exports

def zones(install, where):
    folder, name = where
    at = os.path.join(install, folder)
    found = [f[:-3] for f in os.listdir(at) if f.lower().endswith(".ff")] if os.path.isdir(at) else []
    return sorted((os.path.join(at, f + ".ff") for f in found if re.match(name, f, re.I)), key=patch_first)


def patch_first(path):
    return "patch" not in os.path.basename(path), path


def memory_free():
    class Status(ctypes.Structure):
        _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in "total free a b c d e".split()]
    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.free


STARTING = threading.Lock()


def wait_for_memory():
    with STARTING:   # one at a time, each given the time to take its own
        while memory_free() < 5 << 30:
            time.sleep(2)
        time.sleep(0.3)


def stamp(*files):
    return [[os.path.basename(f), os.path.getsize(f), os.stat(f).st_mtime_ns] for f in files if os.path.isfile(f)]


def export_one(folder, done, args):
    """One zone's export, in a folder of its own (several run at once); kept when neither GrayWolf nor the zone has changed."""
    if os.path.isdir(folder) and os.path.exists(f"{folder}.json") and json.load(open(f"{folder}.json", encoding="utf-8")) == done:
        return
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(folder)
    if os.path.exists(f"{folder}.json"):
        os.remove(f"{folder}.json")
    wait_for_memory()
    dn.run(args + ["--out", folder, "--report", f"{folder}.txt"])
    if os.path.exists(f"{folder}.txt") and "result=ok" in open(f"{folder}.txt", encoding="utf-8", errors="replace").read():
        with open(f"{folder}.json", "w", encoding="utf-8") as f:
            json.dump(done, f)
    else:
        print(f"not exported: {args[3]}")


def exports(game, conf, install, work, others, english):
    """[(folder, stamp, command)] of a game's zones; what --work has of zones no longer read is deleted."""
    types = {"text": "localize", "english": "localize", "french": "localize", "weapons": ",".join(filter(None, (conf.get("dump", "weapons"), "weaponstats")))}
    if casc := conf.get("casc"):
        jobs = [(kind, s if conf.get("chinese") else f"casc:{s}.ff", install) for kind in casc for s in casc[kind]]
    elif "archives" in conf:
        jobs = [(kind, os.path.join(install, conf["archives"]), install) for kind in ("french", "weapons")]
        if english and os.path.isdir(at := os.path.join(english, game, conf["archives"])):
            jobs.append(("english", at, os.path.join(english, game)))   # (an archive is read as its own install's only)
    else:
        jobs = [(kind, z, install) for kind in ("text", "french") if kind in conf for z in zones(install, conf[kind])]
        if english and "text" in conf and not any(kind == "text" for kind, _, _ in jobs):
            jobs += [("english", z, install) for z in zones(os.path.join(english, game), conf["text"])]
        jobs += [("weapons", z, install) for w in conf["weapons"] for z in zones(install, w)]
        if "other" in conf and conf["other"][0] in others:
            other = others[conf["other"][0]]
            jobs += [("french", z, other) for z in zones(other, conf["other"][1])]
    out = {}
    for kind, zone, of in jobs:
        folder = f"{work}/{game}/{kind}/" + re.sub("[^A-Za-z0-9_]", "_", re.sub(r"\.ff$", "", os.path.basename(zone)))
        assert folder not in out, folder
        files = [os.path.join(zone, f) for f in sorted(os.listdir(zone))] if os.path.isdir(zone) else [zone, zone[:-3] + ".fp", os.path.join(of, ".build.info")]
        out[folder] = (folder, [types[kind], of] + stamp(dn.EXE, *files), ["disk-export", "--game", game, zone, "--install", of, "--type", types[kind]])
    for old in glob.glob(f"{work}/{game}/*/*"):
        if os.path.isdir(old) and old.replace("\\", "/") not in out:
            shutil.rmtree(old)
    return list(out.values())


# ---- the strings

def treyarch_hash(text):
    h = 0xCBF29CE484222325
    for b in text.lower().encode():
        h = ((h ^ b) * 0x100000001B3) & (2 ** 64 - 1)
    return h


HEXED = re.compile(r"(?:(?:localize|hash)_)?([0-9a-f]{9,16})", re.I)


class Strings:
    """A language's strings of a game, by their key or its hash (Infinity Ward's or Treyarch's); kept: {key: [text, zone]},
    those a run before read from files no longer there. used: what was asked for and found, the same way."""
    def __init__(self, *folders, kept=None):
        self.raw, self.of, self.used = {}, {}, {}
        for f in sorted((f for folder in folders for f in glob.glob(f"{folder}/*/*/localize/*.csv")), key=patch_first):
            for r in csv.reader(open(f, encoding="utf-8", errors="replace", newline="")):
                if len(r) >= 2 and r[0] != "key" and r[1].strip():
                    self.add(r[0], [r[1], os.path.splitext(os.path.basename(f))[0]])
        for key, entry in (kept or {}).items():
            self.add(key, entry)

    def add(self, key, entry):
        self.raw.setdefault(key.lower(), entry)
        hexed = HEXED.fullmatch(key)
        for h in [int(hexed[1], 16)] if hexed else [dn.iw_hash(key), treyarch_hash(key)]:
            self.of.setdefault(h & BITS, entry)

    def get(self, key):
        found = self.raw.get(key.lower())
        if not found:
            hexed = HEXED.fullmatch(key)
            hashes = [int(hexed[1], 16)] if hexed else [dn.iw_hash(key), treyarch_hash(key)]
            found = next((self.of[h & BITS] for h in hashes if h & BITS in self.of), None)
        if not found:
            return ""
        self.used[key.lower()] = found
        return found[0]


def code_word(name, code):
    """SWORDTITAN of me_swordtitan: a melee weapon's code itself in capitals, a name not written yet (FAMAS is one)."""
    return bool(re.fullmatch(r"[A-Z]{5,}\d*", name)) and "me_" + name.lower() in code


# ---- the weapons

Weapon = collections.namedtuple("Weapon", "name key klass type zone")


def dword(v):
    """A dump's dword: 5, "0x6c5724b2" or, when it looks like one, a float's shortest writing."""
    return int(v, 16) if isinstance(v, str) else struct.unpack("<I", struct.pack("<f", v))[0] if isinstance(v, float) else v & 0xFFFFFFFF


def weapons_of(folder, display=""):
    out = {}
    for f in sorted(glob.glob(f"{folder}/*/*/weapons/*/weapon/*.json"), key=patch_first) if display else []:
        w = json.load(open(f, encoding="utf-8"))
        at = {k.split()[0]: v for k, v in w["fields"].items()}
        x = at.get(display, {})
        if not isinstance(x, dict):   # a hash the dump has no name for: its two dwords
            x = {"hash": "%08x%08x" % (dword(at.get(f"0x{int(display, 16) + 4:04x}", 0)), dword(x))}
        name, key = w["name"].lower(), x.get("string") or x.get("name") or x.get("hash") or ""
        key = key if key.strip("0") else ""
        if name not in out or key and not out[name].key:
            out[name] = Weapon(name, key, "", "", w["zone"])
    for f in sorted(glob.glob(f"{folder}/*/*/weaponstats/facts/*.json"), key=patch_first):
        for w in json.load(open(f, encoding="utf-8")).get("weapons", []):
            x = w.get("fields", w)
            key = x.get("displayName") or w.get("display_key") or w.get("display") or ""
            key = key if key.strip("0") else ""
            name = w["name"].lower()
            if name not in out or key and not out[name].key:
                out[name] = Weapon(name, key, str(x.get("weaponClass") or w.get("class") or ""), str(x.get("weaponType") or ""), os.path.basename(f)[:-5])
    return sorted(out.values())


# what follows or begins a weapon's name and tells its mode or its game
MODES = {"mp", "sp", "zm", "cp", "wz", "ob", "br", "dmz", "zmb", "mpr"}
VARIANT_OF_MODE = re.compile(r"mp(v\d+\w?|mtx\w?\d*|dmb\d*|mc\d*|[a-z]\d?)")   # Modern Warfare 2019's: ar_mike4_mpmtx6
GAME = re.compile(r"iw\d|h1|h2|s1|s2|s4|sat|rex|jup|cer|t10|t9|t8|t7")
# names the developers left, or of no weapon
PLACEHOLDER = re.compile(r"^(none|name|default weapon|base ?weapon|no ?weapon( available)?|juiced shotgun|you don't want that|test|unknown|temp|weapon)$|placeholder|^\W*$", re.I)
# a weapon asset that is a gesture, a shot, a part, a test, whatever name it was copied with
SCRIPTED = re.compile(r"(^|_)(execut\w*|gestures?|ges|knifestab|climb\w*|swim\w*|proj|projectile|explosion|submunition|bomblet|test|dud|fake|killer|objective|child|clash|reload|impact|mutant|"
                      r"camera|laststand|laser|magicbullet|bite|default\w*|baseweapon|noweapon|nosound|stimpistol)(_|$)|^turret|_turret|gunner")
GRENADES = re.compile(r"grenade|throwing|item|ball|turret|killstreak|gadget", re.I)
LAUNCHER = re.compile(r"(^|_)(la|sl|\w*launcher\w*|china\w*|ex41|mk32\w*|xm25\w*|m79\w*|m32\w*|mgl\w*|mm1\w*|thumper|rgm\w*|warmachine|pineapplegun|mirg\w*)(_|$)")
EQUIPMENT = re.compile(r"(^|_)(gadget|ability|detonator|location|marker|vehicle|gunless\w*|ammo|eq|equip|ks|killstreak|inventory|super|deploy\w*|supplydrop\w*|airdrop\w*|helicopter\w*|remote|planemortar|"
                       r"drone\w*|uav|missile|bombs?|syrette\w*|scavenger\w*|flag|binoculars|facemask|gl|"
                       r"throwingknife\w*|camo_suit|(\w+_)?glove|green_beam|brick_blaster|destructible\w*|onemanarmy|oxygenmask|spotter|napalm)(_|$)")
# the same said by its name, for Modern Warfare 2 Campaign Remastered, whose dumps say no class
THROWN = re.compile(r"\b(grenade|claymore|c4|tactical insertion)$", re.I)
# what a weapon's own code is followed by in its variants: an optic, a part, a second in hand, a camo
PART = re.compile(r"acog|mars|hybrid|highvzoom|reflex|reddot|eotech|holo|thermal|scoped?|silence[rd]|sd|grenadier|gl|heartbeat|akimbo|dw|lh|left|grip|fmj|xmags|tactical|shotgun|attach|sopmod|"
                  r"digital|arctic|woodland|desert|snow|wet|gold|bayonet|bipod|aperture|telescopic|bigammo|flash|legendary|legend|epic|rare|cmn|lgn|sawed|player|drone|sound")
# the same said by its name
VARIANT = re.compile(r"\b(w/|scoped|silenced|sight|sensor|dual wield|grenadier|grenade launcher|suppressed|holographic|flashlight|variable zoom)(\W|$)", re.I)
UPGRADED = re.compile(r"(^|_)(upgraded\d?|pap\d*)(_|$)")
BATCH = re.compile(r"(jp|cp|p)\d\d")   # Black Ops 6 and Modern Warfare III number their weapons: ar_p54_aspen, p54_ar_aspen in its models
CLASSES = set("ar sm smg lm lmg sn sniper pi pistol sh shotgun la launcher me melee dm sl br tr mr mg gw special sig ww hero".split())
# what follows a class and names no weapon by itself ("ar_stealth", "smg_heavy")
GENERIC = set("""auto semi damage stealth handling heavy light standard burst pump fast accurate precision power fullauto semiauto cqb minigun launcher shotgun sniper pistol
 multi energy infinite double lockonly loadout knife sword axe bat hammer fists special cannon capacity slowfire improvise spray modular versatile fastfire
 longrange marksman quickscope revolver zombie""".split())


def words(name):
    w = [x for x in re.split(r"[^a-z0-9]+", name) if x]
    while len(w) > 1 and (w[-1] in MODES or VARIANT_OF_MODE.fullmatch(w[-1])):
        w.pop()
    while len(w) > 1 and (GAME.fullmatch(w[0]) or w[0] in MODES):
        w = w[1:]
    hand = [w.pop()] if len(w) > 1 and w[-1] in ("dw", "lh") else []
    while len(w) > 1 and GAME.fullmatch(w[-1]):
        w.pop()
    w += hand
    return tuple(w)


def holds(long, short):
    return any(long[i:i + len(short)] == short for i in range(len(long) - len(short) + 1))


def weak(code):
    """One word of letters alone, or of figures, or too short, is in other names for other reasons."""
    return len(code) == 1 and (code[0].isalpha() or code[0].isdigit() or len(code[0]) < 3)


def group(w, code):
    text = "_".join(code)
    if UPGRADED.search(text):
        return "upgraded"
    if not w.klass and not w.type and not CLASSES & set(code):   # a game whose dumps say no class: its weapons' names do
        return "equipment"
    if EQUIPMENT.search(text) or GRENADES.search(w.klass) and not (LAUNCHER.search(text) or w.type == "projectile" and "grenade" not in text):
        return "equipment"
    return "weapons"


def akin(code, key):
    """The key a weapon names is of its own code: WEAPON_M14_SCOPED of m14_scoped, not of barrett_fake."""
    key = [x for x in re.split(r"[^a-z0-9]+", key.lower()) if x and x != "weapon"]
    code = [c for c in code if not re.fullmatch(r"loot\d+", c)]
    one, whole = "".join(code), "".join(key)
    return any(len(c) > 2 and c in whole or len(c) > 1 and re.search(r"\d", c) and c in whole for c in code) or any(len(k) > 2 and k in one for k in key)


def code_of(w):
    code = words(w.name)
    if re.fullmatch(r"weapon_[0-9a-f]{9,16}", w.name):   # its own name is not known: its key's, when it is written as a weapon's
        code = words(re.split("[/]", w.key.lower())[-1]) if re.search(r"_t\d+(_|$)", w.key) and not HEXED.fullmatch(w.key) else ()
    return () if SCRIPTED.search("_".join(code)) else code


# what a model's, an animation's name begins with, before what it is of
OF_MODEL = re.compile(r"viewmodel|vm|viewweapon|vw|weapon|wpn|wm|worldmodel")
AFTER = re.compile(r"iw\d|h1|h2|s\d|t\d+|mp|sp|zm|zombie|base|view|world|loot|npc|usa|rus|ger|jap|brt|us|ru|uk|" + "|".join(sorted(CLASSES)))


class Dumps:
    """What each weapon asset names (its models, its animations), from its dump: masada's are viewmodel_magpul_masada_fire..."""
    def __init__(self, folder):
        self.files, self.gdt = {}, {}
        for f in sorted(glob.glob(f"{folder}/*/*/weapons/**/*", recursive=True)):
            if os.path.isfile(f):
                self.files.setdefault(re.sub(r"\.\w+$", "", os.path.basename(f)).lower(), f)
        for f in glob.glob(f"{folder}/*/*/gdt/*.gdt"):
            for m in re.finditer(r'^\t"(\w+)" \( "\w*weapon\.gdf" \)\s*\{(.*?)^\t\}', open(f, encoding="utf-8", errors="replace").read(), re.S | re.M):
                self.gdt.setdefault(m[1].lower(), m[2])

    def assets(self, name):
        """Its assets' names, after what they begin with."""
        text = self.gdt.get(name) or (open(self.files[name], encoding="utf-8", errors="replace").read() if name in self.files else "")
        out = []
        for x in sorted(set(re.findall(r"(?<![A-Za-z0-9_/])[a-z][a-z0-9]*_[a-z0-9_]+", text.lower()))):
            w = [t for t in x.split("_") if t]
            if OF_MODEL.fullmatch(w[0]):
                while len(w) > 1 and (OF_MODEL.fullmatch(w[0]) or AFTER.fullmatch(w[0])):
                    w = w[1:]
                out.append(tuple(w))
        return out


def own_words(assets, common):
    """The words most of a weapon's assets begin with: ("colt", "anaconda")."""
    code, of = (), [a for a in assets if a[0] not in common]
    while len(code) < 3:
        heads = collections.Counter(a[len(code)] for a in of if len(a) > len(code))
        if not heads:
            break
        word, n = min(heads.items(), key=lambda x: (-x[1], x[0]))
        if n < (0.9 if code else 0.4) * len(of):
            break
        code += (word,)
        of = [a for a in of if a[:len(code)] == code]
    return code


def model_codes(rows, named, dumps):
    """`rows` with, for each weapon, what its models are called too, when no other name's are."""
    assets = {w.name: a for w, _ in named if (a := dumps.assets(w.name))}
    of_head = collections.defaultdict(set)
    for w, name in named:
        for a in assets.get(w.name, []):
            of_head[a[0]].add(name)
    common = {h for h, names in of_head.items() if len(names) > max(4, len({n for _, n in named}) / 8)}   # hands, a knife, a silencer
    codes = {n: cs.split() for n, cs in rows}
    said = {n: {tuple(c.lstrip("~").split("_")) for c in cs} for n, cs in codes.items()}
    claims = collections.defaultdict(set)
    for w, name in named:
        if name in codes and code_of(w) in said[name] and (own := own_words(assets.get(w.name, []), common)):
            claims[own].add(name)
    every = {c for cs in said.values() for c in cs}
    for own, whose in claims.items():
        name = next(iter(whose))
        if len(whose) == 1 and len("".join(own)) > 2 and own not in every and not any(PART.fullmatch(x) for x in own) and not any(holds(own, c) for c in said[name]):
            codes[name].append(("~" if weak(own) else "") + "_".join(own))
    return [[n, " ".join(sorted(codes[n], key=lambda c: (c[0] == "~", c)))] for n, _ in rows]


def coded(named):
    """{group: [[name, codes]]} of [(Weapon, name)]: a weapon's variants (its optics, its camo, a second in hand) go
    under its own code, a copy that kept another's name is left out."""
    text, rank = {}, {}
    for w, name in named:
        if not (code := code_of(w)):
            continue
        # one code, two names (a campaign's "AT4", the multiplayer's "AT4-HS"): the multiplayer's
        # (before it, the name with the game's own mark: Black Ops 4's pistol_standard is Black Ops III's, pistol_standard_t8 its own)
        r = (not re.search(r"_t\d+(_|$)", w.name + w.key), 0 if w.name.endswith("_mp") else 2 if re.search("_(zm|cp)$", w.name) else 1, w.name)
        if code not in rank or r < rank[code]:
            text[code], rank[code] = (w, name), r
    of = collections.defaultdict(list)
    for code, (w, name) in text.items():
        of[name].append((code, w))
    # when some of a name's codes are of their key (or, by hash, of a class), the others are copies that kept it
    kept = {}
    for name, codes in of.items():
        own = {c for c, w in codes if (c[0] in CLASSES if HEXED.fullmatch(w.key) else akin(c, w.key))}
        for c, w in codes:
            # (a melee weapon with a gun's name kept it too: Cold War's knife, MP-40)
            gun = w.klass == "melee" and re.match(r"(ar|smg|lmg|sniper|pistol|shotgun)_", w.key.lower().split("/")[-1])
            if (not own or c in own) and not gun:
                kept[c] = (name, "equipment" if w.klass in ("", "none") and THROWN.search(name) else group(w, c))
    short = lambda t: re.sub(r"\W", "", t).lower()
    rows, names = collections.defaultdict(lambda: collections.defaultdict(list)), {n for n, _ in kept.values()}
    for c, (name, g) in sorted(kept.items()):
        if any(name.startswith(n + " ") and VARIANT.search(name[len(n):]) for n in names) or VARIANT.search(name) and any(PART.fullmatch(x) or re.search(r"tracker|scope|\Dlh$", x) for x in c):
            continue
        # a variant: its code and its name hold another's
        if any(o != c and (holds(c, o) and short(n) in short(name) and (h == g or n == name) or c[:len(o)] == o and all(PART.fullmatch(x) for x in c[len(o):]))
               for o, (n, h) in kept.items()):
            continue
        # (Advanced Warfare's M16 is dlcgun7loot6 itself: "M16 - Sandman" is of it)
        plain = any(n.startswith(name + " - ") for n in names)
        if re.search(r"exotic$|loot\d+$", c[-1]) and not plain or any(name.startswith(n + " - ") for n in names):
            g = "variants"
        rows[g][name].append(c)
    # "ar_p54_aspen": ar_aspen too, as its models have it
    short_of = collections.defaultdict(set)
    for g in rows:
        for name, codes in rows[g].items():
            for c in codes:
                if len(c) > 2 and (less := tuple(x for x in c if not BATCH.fullmatch(x))) != c and less[0] in CLASSES and less not in kept:
                    short_of[less].add((g, name))
    for less, whose in short_of.items():
        if len(whose) == 1:
            g, name = next(iter(whose))
            rows[g][name].append(less)
    # "ar_kite": kite too, when no other weapon's name holds the word
    tails = collections.defaultdict(set)
    for g in rows:
        for name, codes in rows[g].items():
            for c in codes:
                if len(c) == 2 and c[0] in CLASSES and c[1] not in GENERIC and len(c[1]) > 2 and not c[1].isdigit():
                    tails[c[1]].add((g, name))
    everyone = {c for g in rows for cs in rows[g].values() for c in cs}
    alone = {(t,): next(iter(whose)) for t, whose in tails.items() if len(whose) == 1 and (t,) not in everyone}
    for t, (g, name) in alone.items():
        rows[g][name].append(t)
    write = lambda cs: " ".join(sorted(("~" if weak(c) or c in alone else "") + "_".join(c) for c in cs))
    return {g: [[n, write(cs)] for n, cs in sorted(names.items())] for g, names in rows.items()}


# ---- a game

def english_elsewhere(key, own, games):
    """The English string of the same key in another game, when it is the same name: spelled as here, or in French there
    as here."""
    same = lambda a, b: a.strip().lower() == b.strip().lower()
    return next((text for en, fr in games if (text := en.get(key)) and (same(text, own) or same(fr.get(key), own))), "")


def latin(text):
    """Call of Duty Online's names are in Chinese but for the weapon's own, in Latin letters: "AK-47 <leopard print>"."""
    m = re.search(r"[A-Za-z.][A-Za-z0-9 .'/-]*[A-Za-z0-9]", text)
    w = m[0].split() if m else []
    name = " ".join(w[:next((i for i, x in enumerate(w) if re.search(r"\d", x)), 0) + 1])
    return "" if dn.CODOL_NOT.search(name) else name


def read_game(game, conf, strings, elsewhere, work, log):
    """A game's lists and counts; a campaign's own build (mwiii_sp) gives its game the weapons only it has."""
    weapons = {}
    for of in [k for k, v in dn.SAME.items() if v == game and k in GAMES] + [game]:   # the game's own last: it wins
        for w in weapons_of(f"{work}/{of}/weapons", GAMES[of].get("display", "")):
            if w.key or w.name not in weapons:
                weapons[w.name] = w, of
    counts, named, left = collections.Counter(weapons=len(weapons)), [], set()
    for w, of in weapons.values():
        en, fr = strings[of]
        own, why = en.get(w.key) if w.key else "", "named"
        if own and conf.get("chinese"):
            own, why = latin(own), "named" if latin(own) else "not_english"
        elif w.key and not own and (own := next(filter(None, (strings[g][0].get(w.key) for g in conf.get("carries", ()))), "")):
            why = "named_by_another_game"
        elif w.key and not own and (own := fr.get(w.key)):
            text = "remade" in conf and strings[conf["remade"]][0].get(w.key) or english_elsewhere(w.key, own, elsewhere)
            why = "named_by_another_game" if text else "not_english"
            own = text or own
        name = dn.clean(own)
        if not w.key:
            why = "no_name_key"
        elif not own and why != "not_english":
            why = "key_without_string"
        elif why != "not_english" and (not name or PLACEHOLDER.search(name) or code_word(name, w.name)):
            why = "placeholder"
        counts[why] += 1
        log.write(f"{game}\t{w.name}\t{w.key}\t{w.klass}\t{w.type}\t{why}\t{name}\t{w.zone}\n")
        if why == "not_english":
            left.add(name)
        elif why.startswith("named"):
            named.append((w, name))
    groups, dumps = coded(named), Dumps(f"{work}/{game}/weapons")
    groups["weapons"] = model_codes(groups.get("weapons", []), named, dumps)
    counts["names_left_out"] = len(left)
    return groups, dict(counts)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--work", required=True, help="a folder for the exports")
    ap.add_argument("--game", action="append", choices=sorted(set(GAMES) - set(dn.SAME)), help="these games only; the others' exports are read when --work has them")
    ap.add_argument("--install", action="append", default=[], metavar="GAME=FOLDER", help="where a game list-installs does not find is (codol)")
    ap.add_argument("--english", metavar="FOLDER", help="the English language zones of the games installed in another language, a folder a game")
    ap.add_argument("--reuse", action="store_true", help="read the exports in --work as they are, without GrayWolf (a run without it makes again those whose zone or GrayWolf.exe changed)")
    ap.add_argument("--jobs", type=int, default=8, help="how many exports at once, each started only while more than 5 GB of memory is free")
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    asked = [g for g in GAMES if not a.game or g in a.game or dn.SAME.get(g) in a.game]
    if not a.reuse:
        found, others, given = collections.defaultdict(list), {}, dict(i.split("=", 1) for i in a.install)
        dn.run(["list-installs", "--report", f"{a.work}/installs.txt"])
        for line in open(f"{a.work}/installs.txt", encoding="utf-8", errors="replace"):
            if m := re.search(r"disk=(\S+) .*path=(.*)", line.strip()):
                found[m[1]].append(m[2])
                others[os.path.basename(m[2])] = m[2]
        jobs = []
        for game in asked:
            build = GAMES[game].get("build", "")
            of = [given[game]] if game in given else sorted((p for p in found[game] if build in p), key=lambda p: os.path.basename(p) != build)
            if of:
                jobs += exports(game, GAMES[game], of[0], a.work, others, a.english)
            else:
                print(f"{game}: not installed, kept as it is")
        kernel = ctypes.windll.kernel32
        kernel.GetCurrentProcess.restype = ctypes.c_void_p
        kernel.SetPriorityClass(ctypes.c_void_p(kernel.GetCurrentProcess()), 0x4000)   # below normal, the exports with it
        with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
            list(pool.map(lambda job: export_one(*job), jobs))
    kept = lambda path: json.load(open(path, encoding="utf-8")) if os.path.exists(path) else {}
    lists = ("games", "equipment", "upgraded", "variants")
    old = {"games": kept(OUT), **kept(MORE)}
    out = {k: dict(old.get(k, {})) for k in lists + ("counts",)}
    # a game whose English files are not in --work has the strings kept of them
    given = {g for g in GAMES if glob.glob(f"{a.work}/{g}/english/*/*/localize")}
    english = kept(ENGLISH)
    strings = {g: (Strings(f"{a.work}/{g}/text", f"{a.work}/{g}/english", kept=None if g in given else english.get(g)), Strings(f"{a.work}/{g}/french")) for g in GAMES}
    elsewhere = [s for g, s in strings.items() if s[0].of and not GAMES[g].get("chinese")]
    log = open(f"{a.work}/weapons.tsv", "w", encoding="utf-8")   # each weapon asset, its key and what became of it
    for game in asked:
        if game in dn.SAME or not glob.glob(f"{a.work}/{game}/weapons/*/*/*"):
            continue
        groups, counts = read_game(game, GAMES[game], strings, elsewhere, a.work, log)
        for k, v in zip(lists + ("counts",), (groups.get("weapons"), groups.get("equipment"), groups.get("upgraded"), groups.get("variants"), counts)):
            out[k].pop(game, None)
            if v:
                out[k][game] = v
        print(game, {k: len(out[k].get(game, [])) for k in lists}, counts)
    body = lambda of: ",\n".join(f'"{g}": [\n' + ",\n".join(json.dumps(r, ensure_ascii=False) for r in of[g]) + "]" for g in GAMES if g in of)
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + body(out["games"]) + "\n}\n")
    for g in given:   # (of some games only: the others' keys stay)
        english[g] = {**(english.get(g, {}) if a.game else {}), **strings[g][0].used}
    with open(ENGLISH, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + ",\n".join(f'"{g}": {{\n' + ",\n".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in sorted(english[g].items())) + "\n}"
                                    for g in GAMES if english.get(g)) + "\n}\n")
    with open(MORE, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + ",\n".join(f'"{k}": {{\n{body(out[k])}\n}}' for k in lists[1:]))
        f.write(',\n"counts": {\n' + ",\n".join(f'"{g}": {json.dumps(out["counts"][g], sort_keys=True)}' for g in GAMES if g in out["counts"]) + "\n}\n}\n")


if __name__ == "__main__":
    main()
