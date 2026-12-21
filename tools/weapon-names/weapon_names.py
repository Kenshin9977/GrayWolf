#!/usr/bin/env python3
"""Writes src/GrayWolf/Resources/weapon_names.json (WeaponNames.h reads it, its rules are there).

The names come from the Games folder of https://github.com/SadSlothXL/COD-Weapon-codenames, used
with its author's agreement. CORRECTIONS and ALIASES are GrayWolf's own, read off the games' weapon assets.

  py -3.11 tools/weapon-names/weapon_names.py                 the commit the file has now
  py -3.11 tools/weapon-names/weapon_names.py --commit latest the repository's last one
"""
import argparse, json, os, re, subprocess, sys

REPO = "SadSlothXL/COD-Weapon-codenames"
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "GrayWolf", "Resources", "weapon_names.json")

# GrayWolf's game ids and the repository's files
GAMES = {"cod1": "IW CoD", "cod2": "IW2 CoD2", "cod4": "IW3 CoD4", "waw": "T4 WaW", "mw2": "IW4 MW2", "bo1": "T5 BO", "mw3": "IW5 MW3",
         "bo2": "T6 BO2", "ghosts": "IW6 Ghosts", "aw": "S1 AW", "bo3": "T7 BO3", "iw": "IW7 IW", "mwr": "H1 MWR", "mw2cr": "H2 MW2CR",
         "ww2": "S2 WW2", "bo4": "T8 BO4", "mw2019": "IW8 MW19", "coldwar": "T9 BOCW", "mwii": "IW9 MW22", "vanguard": "S4 VG",
         "mwiii": "JUP MW23", "bo6": "T10 BO6", "bo7": "SAT BO7", "mw4": "REX MW4"}
# a campaign read under its own id
SAME = {"bo6sp": "bo6", "mw4sp": "mw4", "mwii_sp": "mwii", "mwiii_sp": "mwiii"}

# a game that carries over another's weapons (Modern Warfare III all of II's, its M4 in its mp_av_ zones),
# the names it does not have itself, with their code names no weapon of its own holds
CARRIED = {"mwiii": "mwii"}

# words that say an asset is a weapon's: what a weak code name needs beside it
CONTEXT = ("vm wm va npc wpn wpns weapon weapons weap wep viewmodel viewmodels worldmodel attach attachment attachments "
           "reticle weaponicon").split()

# the repository's slips: game -> in-game name -> its code names
CORRECTIONS = {
    "mw2": {"RPD": ["rpd"], "RPG-7": ["rpg"]},                  # swapped (weapon files rpd_mp, rpg_mp)
    "ww2": {"PPSh-41": ["ppsh41"], "Claymore": ["claymore"]},   # PTRS-41's code twice; "sword" is the Raven Sword's
    "iw": {"Stallion .44": ["magnum"]},                         # "mag" is a magazine
    "bo4": {"Auger DMR": ["surgeon", "tr_power_semi", "tr_powersemi"], "SDM": ["sniper_power_semi", "sniper_powersemi"]},   # one code for both
    "mw2cr": {"M9": ["beretta", "m9"], "PP2000": ["pp2000"]},   # "berett", "p2000"
}
RENAMED = {"KV Inhibtor": "KV Inhibitor"}

# what the assets call a weapon whose code name is another word
ALIASES = {
    "cod4": {"Desert Eagle": "desert_eagle", "M1014": "benellim4 benelli_m4 benelli", "M60E4": "m60", "G36C": "g36", "M249 SAW": "m249",
             "Mini-Uzi": "miniuzi mini_uzi", "R700": "remington", "W1200": "winchester winchest1200", "Barrett .50cal": "m82"},
    "waw": {"Arisaka": "type99_rifle", "Type 99": "type99_lmg", "Colt M1911": "colt45", "Double-Barreled Shotgun": "double_barrel double_barreled_shotgun",
            "Gewehr 43": "g43", "Kar98k": "kar98", "M1897 Trench Gun": "trenchgun", "Mosin-Nagant": "mosinnagant", "STG-44": "mp44",
            "Type 100": "type100", ".357 Magnum": "sw357", "Tokarev TT-33": "tt30", "Walther P38": "p38", "PTRS-41": "ptrs", "M1A1 Carbine": "m1_carbine"},
    "mw2": {"Desert Eagle": "desert_eagle", "M1014": "benellim4 benelli_m4", "M14 EBR/M21 EBR": "m14ebr m14_ebr", "AUG HBAR": "steyr",
            "Barrett .50cal": "m82", "TMP": "mp9", "Mini-Uzi": "miniuzi mini_uzi", "RPG-7": "rpg7", ".44 Magnum": "anaconda"},
    "bo1": {"M1911": "colt1911 colt45", "MP5K": "mp5", "China Lake": "ex41", "M16": "m16a1", "Olympia": "beretta682", "SPAS-12": "spas12",
            "FN FAL": "fn_fal", "RPG": "rpg7", "Ballistic Knife": "ballistic_knife"},
    "mw3": {".44 Magnum": "coltanaconda", "Desert Eagle": "desert_eagle", "FMG9": "fmg", "G36C": "g36", "MK14": "m14ebr", "Model 1887": "model1887",
            "G18": "glock", "Barrett .50cal": "m82", "MP9": "tmp", "L118A": "l96", "RPG-7": "rpg7", "USP .45": "uspmgs"},
    "bo2": {"MTAR": "tavor", "QBB LSW": "type95_lmg lmg_type95", "Skorpion EVO": "evo_skorpion skorpion_evo", "XPR-50": "xpr50", "B23R": "beretta2023r",
            "Five-seven": "fn57", "MSMC": "msmc", "Mk 48": "mark48"},
    "ghosts": {".44 Magnum": "coltanaconda", "SVU": "dragunovsvu", "Tac 12": "uts", "CBJ-MS": "cbj", "VKS": "rm22"},
    "aw": {"1911": "m1911", "AK-47": "ak47", "Ameli": "ameli", "ASM1": "asm", "Blunderbuss": "blunderbuss", "Crossbow": "crossbow", "Lever Action": "winchester",
           "M1 Garand": "m1garand", "M1 Irons": "irons", "M16": "m16", "MDL": "mdl", "MK14": "mk14", "MP11": "cbjms cbj", "MP40": "mp40",
           "MP443 Grach": "mp443 mp433", "STG44": "stg44", "SVO": "dragunov", "Sten": "sten", "AE4": "dear"},
    "mwr": {".44 Magnum": "pst_magnum 44magnum", "BOS14": "bos14", "Barrett .50cal": "m82 m82a1", "Bered MK8": "mk8", "BR9": "br9", "D-25S": "dmr25",
            "Desert Eagle": "de50", "Fang 45": "fang45", "Lynx CQ300": "asl_lynx cq300", "M1911 .45": "m1911", "M249 SAW": "m249 m249saw",
            "M4 Carbine": "m4a1", "M60E4": "m60", "M9": "pst_m9", "Mac-10": "mac10", "Mini-Uzi": "miniuzi", "PK-PSD9": "psd9", "PKM": "pkm",
            "Prokolot": "prokolot", "R700": "r700", "Rangers": "sho_ranger shotgun_ranger", "S-Tac Aggressor": "tac330", "W1200": "w1200", "G36C": "g36",
            "Barber": "melee_razor", "Bludgeon": "melee_mace", "CQB Bayonet": "melee_bayonet", "Cliffhanger": "melee_ice_pick", "Cleaver": "melee_cleaver",
            "Caveman": "melee_obsidian", "Danger Close": "melee_rpgdud", "Enforce": "melee_baton", "Gladiator": "melee_gladius",
            "Gravedigger": "melee_tac_shovel", "Hatchetman": "melee_hatchet", "Leprechaun": "melee_shillelagh", "Machete": "melee_machete",
            "Nauticus": "melee_harpoon", "Omsk Hammer": "melee_russian_hammer", "Samurai": "melee_katana", "Sawtooth": "melee_sawtooth",
            "Scorpion": "melee_scimtar", "Shamrock Blade": "melee_knuckle", "Sickle": "melee_sickle", "Thug": "melee_truckers", "Tribal": "melee_tribal"},
    "mw2cr": {".44 Magnum": "coltanaconda", "Model 1887": "winchester", "Mini-Uzi": "miniuzi"},
    "iw": {"Volk": "e_ak47 eak47", "OSA": "arx160iw7", "Trek-50": "dbl50", "Widowmaker": "m200", "Karma-45": "kbcrb", "FHR-40": "fhr40", "G-Rail": "gaussgun",
           "KBS Longbow": "kbsniper", "Titan": "lmg03", "NV4": "kbm4", "Hailstorm": "thunderstorm", "Mauler": "lmgturret",
           "M.2187": "1887", "Oni": "nrgpistol", "Raijin-EMX": "tac_burst", "Banshee": "sonicshotgun", "Rack-9": "spas12", "HVR": "ump",
           "X-Eon": "vrgun", "RVN": "rvn"},
    "ww2": {"AS-44": "as44", "Automaton": "fedorov", "Fire Axe": "fireaxe", "Reichsrevolver": "reichsrevolver", "GBD-79": "grossfuss", "Gewehr 43": "gewehr43",
            "Ice Pick": "iceaxe", "ITRA Burst": "bredapg1935", "Kar98k": "k98", "Karabin": "kbsp1938", "Enfield No. 2": "enfield_no2",
            "Lee Enfield": "enfield", "Lever Action": "winchester94", "PTRS-41": "ptrs", "Push Dagger": "pushdagger", "Sledgehammer": "sledgehammer",
            "Type 38": "type38", "Volkssturmgewehr": "volkssturmgewehr", "Chatellerault": "chatellerault", "Trench Knife": "trench_knife",
            "Crossbow": "crossbow", "Grease Gun": "grease_gun"},
    "bo3": {"ICR-1": "isr27 irs27", "HVK-30": "talon", "Man-O-War": "mnwr mow", "XR-2": "xr2", "M8A7": "m8a7 m8a4", "Sheiva": "shva shieva", "KN-44": "arak",
            "BlackCell": "blackcell", "XM-53": "xm53", "Dingo": "dingo", "48 Dredge": "ares", "BRM": "brm", "Gorgon": "hbor50", "RK5": "triton",
            "L-CAR 9": "spyder", "MR6": "mr6", "Haymaker 12": "tc12", "Argus": "shotty_prec argus", "KRM-262": "spartan", "205 Brecci": "shotty_gator gator",
            "Pharo": "pharaoh", "Weevil": "wvl weevil", "Vesper": "cqw", "Razorback": "rzrbk razorback", "Kuda": "ap9", "VMP": "vmp", "P-06": "p08",
            "Locus": "locus", "Drakon": "drakon", "SVG-100": "svg100", "Combat Knife": "combat_knife knife_combat"},
}

CLASSES = set("ar sm smg lm lmg sn pi sh la me dm sl br pistol shotgun launcher sniper melee special asl pst sho sni mid tr".split())
# what follows a class and names no weapon by itself ("ar_stealth", "smg_heavy")
GENERIC = set("""plr auto semi damage stealth handling heavy light standard burst pump fast accurate fullauto semiauto cqb minigun launcher shotgun sniper
 pistol multi energy infinite double lockonly loadout knife sword axe bat hammer fists mike special cannon capacity slowfire improvise""".split())
# words that are something else before they are a weapon
COMMON = set("""mpl bar sword axe hammer dagger shovel atlas bear fang hades titan vanguard locus argus demo pump revolver capacity fastfire fullauto
 semiauto prec surgeon crossbow pirate amulet striker ranger magnum judge commando vector python enfield spectre knife hamr masada saw rpg irons
 mag sonic mauler ripper shield riotshield thor rhino maul gauss katana bow launcher winchester remington carbine tokyo reich volk uzi asp usp sten
 dear asm uts fmg glock saiga ballista peacekeeper springfield talon ares triton spyder gator spartan dingo drakon brm mow tmp acr msr lad cbj aug fal ump
 thompson colt luger walther steyr magpul tavor barrett beretta blackcell midburst fastburst damageburst galil koshka swordfish
 scar shotgun claymore sudaev flechette coinbag arak vks usr fad pdw mdl mors crb kbs nrg crdb emc sdk lynx orion""".split())
PREFIX = re.compile(r"iw\d|h1|h2|s4|sat|t10|t8|t7")


def words(code):
    w = [t for t in re.split(r"[^a-z0-9]+", code.lower()) if t]
    while len(w) > 1 and w[-1] in ("mp", "m", "mpr", "sp"):
        w.pop()
    if len(w) > 1 and PREFIX.fullmatch(w[0]):
        w = w[1:]
    return w


def is_weak(w):
    """One word an asset's name can hold for another reason."""
    return len(w) == 1 and (w[0] in COMMON or len(w[0]) < 3 or w[0].isdigit() or (w[0].isalpha() and len(w[0]) < 4))


def table(text):
    for line in text.splitlines():
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if line.startswith("|") and len(cells) == 2 and cells[1] and not cells[1].startswith("-") and cells[0] != "In-game":
            yield cells[0], cells[1].split("/")


def weapons(game, text):
    rows = {}
    fixed = CORRECTIONS.get(game, {})
    for name, codes in table(text):
        name = RENAMED.get(name, name)
        rows.setdefault(name, []).extend(fixed.get(name, codes))
    for name, more in ALIASES.get(game, {}).items():
        if name not in rows:
            print(f"{game}: '{name}' is not in the repository: added")
        rows.setdefault(name, []).extend(more.split())
    taken = {}
    for name, codes in rows.items():
        for c in codes:
            w = tuple(words(c))
            if taken.setdefault(w, name) != name:
                print(f"{game}: code {'_'.join(w)} is {taken[w]}'s, {name}'s too: the first keeps it")
    # the last word of "ar_kite", when it is one weapon's alone
    tails = {}
    for w, name in taken.items():
        if len(w) == 2 and w[0] in CLASSES and w[1] not in GENERIC and len(w[1]) > 2 and not w[1].isdigit():
            tails.setdefault((w[1],), set()).add(name)
    out = []
    for name in rows:
        own = [w for w, n in taken.items() if n == name]
        tail = [t for t, names in tails.items() if names == {name} and t not in taken]
        entry = {"name": name, "codes": ["_".join(w) for w in own if not is_weak(w)], "weak": ["_".join(w) for w in [w for w in own if is_weak(w)] + tail]}
        if len(entry) > 1:
            out.append({k: v for k, v in entry.items() if v})
    return out


def gh(path, raw=False):
    cmd = ["gh", "api", path] + (["-H", "Accept: application/vnd.github.raw"] if raw else [])
    return subprocess.run(cmd, check=True, capture_output=True).stdout.decode("utf-8")


def carry(games):
    for game, From in CARRIED.items():
        if game not in games or From not in games:
            continue
        own = {w["name"] for w in games[game]}
        taken = {c for w in games[game] for c in w.get("codes", []) + w.get("weak", [])}
        for w in games[From]:
            if w["name"] in own:
                continue
            entry = {k: [c for c in w.get(k, []) if c not in taken] for k in ("codes", "weak")}
            if entry["codes"] or entry["weak"]:
                games[game].append({"name": w["name"], **{k: v for k, v in entry.items() if v}})


def write(out, head, games):
    lines = [f" {json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}," for k, v in head.items()]
    body = ",\n".join(f"  {json.dumps(g)}: [\n" + ",\n".join("   " + json.dumps(w, ensure_ascii=False) for w in ws) + "\n  ]" for g, ws in games.items())
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + "\n".join(lines) + '\n "games": {\n' + body + "\n }\n}\n")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--commit", help="the repository's commit, or 'latest'")
    ap.add_argument("--from", dest="folder", help="a folder of its .md files, of --commit, instead of GitHub")
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args()
    commit = a.commit or json.load(open(a.out, encoding="utf-8"))["commit"]
    if commit == "latest":
        commit = json.loads(gh(f"repos/{REPO}/commits?per_page=1"))[0]["sha"]
    games = {}
    for game, file in GAMES.items():
        if a.folder:
            text = open(os.path.join(a.folder, file + ".md"), encoding="utf-8").read()
        else:
            text = gh(f"repos/{REPO}/contents/Games/{file.replace(' ', '%20')}.md?ref={commit}", raw=True)
        found = weapons(game, text)
        if found:
            games[game] = found
        else:
            print(f"{game}: no code name in {file}.md")
    head = {"about": "Call of Duty weapons: in-game names and the code names their assets hold. Written by tools/weapon-names/weapon_names.py: change it there.",
            "credits": "SadSlothXL's COD-Weapon-codenames, with the author's agreement, and the sources it credits; corrections and aliases by GrayWolf.",
            "source": f"https://github.com/{REPO}", "commit": commit, "context": CONTEXT, "same": SAME}
    carry(games)
    write(a.out, head, games)
    print(f"{a.out}: {sum(map(len, games.values()))} weapons, {len(games)} games, commit {commit}")


if __name__ == "__main__":
    main()
