// CliCommands.Shared.cpp - the options every subcommand takes (--install/--out/--cache/--threads/
// --limit/--type/--report/--name-filter/format overrides/--acts-*/--oat-*), on the parent app with
// fallthrough().

#include "CliOptions.h"
#include "CliCommands.h"

#include <CLI/CLI.hpp>

void AddSharedOptions(CLI::App& App, CliOptions& Options)
{
    App.add_option("--install", Options.Install, "Game install / asset source directory")
        ->check(CLI::ExistingDirectory)->group("Shared options");
    App.add_option("--out", Options.Out, "Output file or directory (meaning depends on the command)")->group("Shared options");
    App.add_option("--cache", Options.Cache, "Persistent decompression cache directory")->group("Shared options");
    App.add_option("--threads", Options.Threads, "Worker thread count")->group("Shared options");
    App.add_option("--limit", Options.Limit, "Cap the number of assets exported (disk-export: per kind, what they pull from other zones not counted)")->group("Shared options");
    App.add_option("--type", Options.Type, "Asset type filter (model, image, sound, ...)")->group("Shared options");
    App.add_option("--report", Options.Report, "Write the result report to this file")->group("Shared options");
    App.add_flag("--export-all", Options.ExportAll, "Export every asset matching --type/--limit/--name-filter")->group("Shared options");
    App.add_option("--name-filter", Options.NameFilter,
        "Comma separated substrings, matches any (case-insensitive); =name matches that name only; "
        "a weapon's whole in-game name (AK-27) matches its assets")->group("Shared options");
    App.add_option("--model-format", Options.ModelFormat,
        "cast|semodel|obj|ma|xna|xmodel_export|xmodel_bin|smd|gltf|glb|none, or a comma list (cast,semodel)")->group("Shared options");
    App.add_option("--anim-format", Options.AnimFormat,
        "cast|seanim|xanim_export|xanim_bin|none, or a comma list (cast,seanim). xanim_bin (Black Ops III Mod Tools) "
        "needs --xanim-rig")->group("Shared options");
    App.add_option("--xanim-rig", Options.XAnimRig,
        "The model XANIM_BIN anims are written for (.xmodel_bin or .xmodel_export: the one their GDT entry names as "
        "\"model\"): each frame poses the anim's bones (and their parents) on its skeleton, an anim's bones it "
        "lacks are left out")
        ->check(CLI::ExistingFile)->group("Shared options");
    App.add_option("--image-format", Options.ImageFormat, "png|tga|dds")->group("Shared options");
    App.add_flag("--cdn-images", Options.CdnImages,
                 "Modern Warfare III, Black Ops 6 and 7: fetch the image mips (and any streamed object) that only the "
                 "game's CDN holds, its installed files keeping the low ones; kept in --cdn-dir "
                 "(setting cdn_images: ask, on, off; without --cdn-images a run downloads nothing and the report says "
                 "how many objects it skipped; the game's own xpak_cache is read either way)")
        ->group("Shared options");
    App.add_option("--cdn-dir", Options.CdnDir,
                   "The folder the objects --cdn-images downloads are kept in, made when missing (setting cdn_dir; by default "
                   "%LOCALAPPDATA%\\GrayWolf\\cdn). Those already in the default folder or in one used before are read from there, "
                   "not downloaded again; a folder that cannot be written downloads nothing and the report says so")
        ->group("Shared options");
    App.add_option("--temp-dir", Options.TempDir,
                   "The folder of GrayWolf's temporary files (install indexes, extracted zones...) for this run, made when missing "
                   "(setting temp_dir; by default the system's, %TEMP%). One that cannot be used leaves the system's in use and the "
                   "report says so (temp_dir_problem=)")
        ->group("Shared options");
    App.add_option("--image-cache", Options.ImageCache,
                   "a folder of image files shared by exports of one game (a sweep over its maps): an image an earlier export "
                   "wrote in the same format, from the same install and GrayWolf build, is hard-linked from there instead of "
                   "being read and converted again, and each image written is kept there (setting image_cache; off by default)")
        ->group("Shared options");
    App.add_flag("--keep-images", Options.KeepImages,
                 "keep the image files an earlier run wrote: neither decoded nor written again, nor pulled from other zones "
                 "(a re-export whose geometry alone changes)")
        ->group("Shared options");
    App.add_option("--ui-res", Options.UiRes,
                   "4k|1080|all: BO4 UI texture zones to read, 4K (default) or 1080p (the same images at half size)")
        ->group("Shared options");
    App.add_option("--map-textures", Options.MapTextures,
                   "full|2k|1k|none: map textures larger than that copied at that size with mips (maps/textures/), "
                   "which the import script reads (full: none); none: geometry only, no image read or written "
                   "(untextured materials, no .materials.json)")
        ->group("Shared options");
    App.add_option("--map-textures-encoder", Options.MapTexturesEncoder,
                   "best|fast: how --map-textures 2k|1k compresses a copy the game holds no mip for: best (the GPU for BC7), "
                   "or fast (the same formats on the CPU, several times faster, a little less exact)")
        ->group("Shared options");
    App.add_option("--map-png", Options.MapPng,
                   "on|off: also write PNG copies of map colour maps (maps/textures/) for glTF tools other than "
                   "Blender (off: the .glb names the DDS files, Blender's import script reads them)")
        ->group("Shared options");
    App.add_option("--map-cast", Options.MapCast,
                   "on|off: also write the map as a Cast scene (<map>.cast placing maps/models/<model>.cast), "
                   "for Maya and the Cast plugins (off: the .glb only)")
        ->group("Shared options");
    App.add_option("--map-radiant", Options.MapRadiant,
                   "on|off: also write the map as a Radiant source (<map>.map: the clip map's brushes, the entities, "
                   "misc_model placements; <map>_radiant/: the world and models as XMODEL_EXPORT, a GDT), for the mod tools")
        ->group("Shared options");
    App.add_option("--material-gdt", Options.MaterialGdt,
                   "auto|on|off: also write Black Ops III Mod Tools material and image GDT entries for the exported materials "
                   "(models: source_data/graywolf_<out folder>.gdt, their XMODEL_EXPORT files naming them; maps: in the "
                   "Radiant GDT with --map-radiant on). auto (the default): the models' alone, when --model-format has "
                   "xmodel_bin or xmodel_export; on: XMODEL_BIN added when neither is there")
        ->group("Shared options");
    App.add_option("--split-maps", Options.SplitMaps,
                   "auto|on|off: also write the packed maps the exported materials read (a \"nog\": gloss, normal, occlusion; a "
                   "specular with its gloss in alpha; a colour with its metalness in alpha) split into standard files beside "
                   "them: <image>_normal (x, y, z), _roughness, _ao, _metalness, _specular, _albedo. auto (the default): for the models "
                   "and maps written in Cast, whose material slots then name them; off: as stored (the .materials.json sidecars "
                   "describe the stored files either way)")
        ->group("Shared options");
    App.add_option("--model-images", Options.ModelImages,
                   "on|material|off: also give each exported model its own models/<model>/images/ folder holding the textures its "
                   "materials read, as hard links to the shared images/ files (no extra disk space; a copy where a link "
                   "cannot be made), which its model files and .materials.json then name (on, the default; material: one "
                   "folder per material, images/<material>/<image>; off: they name ../../images/)")
        ->group("Shared options");
    App.add_option("--image-lists", Options.ImageLists,
                   "on|off: also write each exported model material's <material>_images.txt beside the model "
                   "(Greyhound's \"semantic,image_name\" CSV, the images as the model names them; setting exportimgnames, "
                   "off by default)")
        ->check(CLI::IsMember({ "on", "off" }, CLI::ignore_case))
        ->group("Shared options");
    App.add_option("--sound-aliases", Options.SoundAliases,
                   "on|off: the sound kind also writes each zone's sound aliases as a Black Ops III mod tools alias CSV "
                   "(sounds/<zone>.csv, FileSpec relative to sounds/), to port sounds with their behaviour (off: audio only)")
        ->group("Shared options");
    App.add_option("--mod-tools", Options.ModTools,
                   "on|off: write the mod tools files (--map-radiant's map, --material-gdt's GDTs, --sound-aliases' CSVs and the "
                   "files they name) into an installed Black Ops III Mod Tools tree, in GrayWolf names (map_source/graywolf/, "
                   "model_export/graywolf/, source_data/graywolf_*.gdt, share/raw/sound/aliases/graywolf_*.csv, "
                   "sound_assets/graywolf/); a .map, GDT or CSV already there with other bytes is renamed .bak first, never "
                   "overwritten (off: under --out)")
        ->group("Shared options");
    App.add_option("--camo", Options.Camo,
                   "With --type model: the weapon camo the models wear, by its name (camo_darkmatter), as render-model --gpu and the "
                   "viewport draw it (Black Ops 4, Cold War, Black Ops 6 and 7, Infinite Warfare, Modern Warfare 2019, II, III and 4, "
                   "Vanguard); list: each model's camos in its camos.txt")
        ->group("Shared options");
    App.add_option("--mod-tools-root", Options.ModToolsRoot,
                   "--mod-tools on: the Black Ops III folder with the Mod Tools (default: graywolf.json's bo3_mod_tools_root, "
                   "else the BO3 install found with them)")
        ->check(CLI::ExistingDirectory)->group("Shared options");
    App.add_option("--map-surfaces", Options.MapSurfaces,
                   "models|patches: with --map-radiant, the drawn world no brush draws as models, tiles of the world "
                   "(the default: few objects for Radiant), or as patches: for Black Ops III the world as its source held it, "
                   "textured brushes and mesh patches; for the other games its triangles joined into mesh patches (small maps only). Radiant "
                   "holds each patch as an object: past 2600000 drawn triangles the models are written instead, with a warning")
        ->group("Shared options");
    App.add_option("--map-props", Options.MapProps,
                   "all|no_foliage|large: with --map-radiant, the placements the .map keeps: all (the default), all but "
                   "foliage (models named grass, foliage, weeds, bushes...), or neither foliage nor props under 24 units")
        ->group("Shared options");
    App.add_option("--map-fit", Options.MapFit,
                   "fit|strict|off: with --map-radiant and --mod-tools on, the level fitted to Black Ops III's tools' limits "
                   "while it is written: fit (the default: at 85 % of each limit, what a player misses least left out first, "
                   "each step a warning), strict (at 70 %), off (nothing left out; <map>.limits.txt tells what the tools refuse). "
                   "Without --mod-tools it only links near patches (--map-surfaces patches) of a map with too many of them")
        ->group("Shared options");
    App.add_option("--bo3-usermap", Options.Bo3Usermap,
                   "off|create|build: with --map-radiant and --mod-tools on, a ZM usermap around the map, made as the Mod Tools "
                   "launcher makes one (usermaps/zm_<map>/, map_source/zm/zm_<map>.map holding the map as a prefab; one already "
                   "there is kept); build: then compiled, lit and linked as the launcher's Compile, Light and Link do (minutes)")
        ->group("Shared options");
    App.add_option("--bo3-usermap-debug", Options.Bo3UsermapDebug,
                   "off|prone|cull|both: with --bo3-usermap, an in-game diagnostic in the usermap. prone: scripts measuring the "
                   "floor and the room around the player and forcing prone (by key, console dvar gwp_cmd, or over every spawn "
                   "point), logged as \"GWP key=value\" console lines (+set logfile 2: console_mp.log). cull: what hides the "
                   "placed models (an eye-height sweep, Umbra and LOD tests, script_model twins, the static models in view; "
                   "keys and console dvar gwc_cmd), logged as \"GWC key=value\" lines. Also zm_graywolf_ref, the ZM template's "
                   "room with the same scripts, to compare with. off (the default) takes the scripts out again")
        ->group("Shared options");
    App.add_option("--target", Options.ExportTarget,
                   "blender|radiant|bo3-modtools|bo3-usermap: what a map is exported for, the settings it needs set "
                   "together (an option among them given too wins). blender: --map-radiant off --material-gdt auto "
                   "--mod-tools off --bo3-usermap off (the defaults); radiant: --map-radiant on --material-gdt on (the "
                   "Radiant source and its GDT under --out); bo3-modtools: as radiant, --mod-tools on and --sound-aliases on "
                   "(into the Black Ops III Mod Tools tree); bo3-usermap: as bo3-modtools, --bo3-usermap build")
        ->group("Shared options");
    App.add_option("--map-collision", Options.MapCollision,
                   "on|off: also write the map's collision as <map>_collision.json (the clip map's brushes, brush "
                   "models, triggers and triangles), for navigation and top-down tools")
        ->group("Shared options");
    App.add_option("--map-navmesh", Options.MapNavmesh,
                   "on|off: also write the map's AI navigation mesh as <map>_navmesh.json (faces, edges, adjacency, "
                   "per-face data; Black Ops 4's Havok navmesh)")
        ->group("Shared options");
    App.add_option("--video-mp4", Options.VideosAsMp4,
                   "on|off: the video kind also writes each film as an MP4 (H.264, AAC, its first sound track) beside its Bink file")
        ->group("Shared options");
    App.add_option("--video-hdr", Options.VideosHdr,
                   "sdr|hdr (sdr): Modern Warfare 4's HDR films (Bink 2 flag 0x4): sdr writes the game's own SDR version when the film "
                   "has one (4 films) and maps the others to SDR in their MP4; hdr writes the HDR film as stored and its MP4 as HDR10 "
                   "(HEVC Main 10, BT.2020, PQ; needs a 10-bit HEVC encoder in the FFmpeg build)")
        ->group("Shared options");
    App.add_option("--map-lighting", Options.MapLighting,
                   "off|on|raw (on): the map's baked lighting (Black Ops III's probe volumes) in the .glb: each world "
                   "vertex's light as _BAKED_LIGHT, each placed model's ambient cube in its extras; raw also writes the "
                   "volumes and reflection probes as DDS with probes.json")
        ->group("Shared options");
    App.add_option("--map-lighting-state", Options.MapLightingState,
                   "0|1|2|3|all (0): which of the map's lighting states --map-lighting reads (Black Ops III: most maps "
                   "have data for state 0 only, zm_factory for 0 and 1); all: one .glb per state with data, "
                   "<map>_state<n>.glb beside <map>.glb, the states without data skipped")
        ->group("Shared options");
    App.add_option("--map-effects", Options.MapEffects,
                   "off|on|scripted (on): the map's placed effects as lights (Black Ops: its createfx placements' "
                   "light elements, a lamp's glow as a stand-in); scripted also exports what the level's client script "
                   "plays later (Kino: the projector's screen and beam)")
        ->group("Shared options");
    App.add_option("--map-content", Options.MapContent,
                   "all|terrain|materials: the whole map, or its terrain alone (meshes and their materials; no models, "
                   "lights or entities), or the materials of an earlier export of it here written again (.materials.json, "
                   "the material GDT with --map-radiant), its geometry left as it is")
        ->group("Shared options");
    App.add_flag("--decompile{on}", Options.Decompile,
                 "--type script: also decompile the compiled scripts (acts or gsc-tool, by the game's VM); "
                 "--type rawfile: the compiled Lua files (cod-luajit-decompiler or CoDLuaDecompiler, by the bytecode); "
                 "a file the tool does not decompile keeps its bytecode file (--decompile=off: bytecode only)")
        ->group("Shared options");
    App.add_flag("--with-heads{first}", Options.WithHeads,
                 "--type model: also write each character's body with its head joined, one model on one skeleton "
                 "(models/<body>+<head>/), as the game's character data pairs them, when the zone holds both; the "
                 "separate models are written as usual (the default: the body's first head). --with-heads=all: one per "
                 "head the body may wear (off: none). "
                 "Every game but CoD Online and the OAT readers")
        ->group("Shared options");
    App.add_flag("--one-by-one", Options.OneByOne,
                 "the --assets assets exported one after the other in this process, each alone, as Load Game previews them; "
                 "the report times each one's stages (stage_<stage>_ms, a measure of what a preview waits for)");
    App.add_flag("--join-models", Options.JoinModels,
                 "the models given to --assets that fit one skeleton (a body, its head, its armour) also as one file, "
                 "<body>_ASSEMBLED, as the viewport shows them together. Models that do not fit stay apart.");
    App.add_flag("--with-pieces{on}", Options.WithPieces,
                 "--type model: also write a character the game dresses with separate models (a boss's armour, helmet and "
                 "cannon) whole, one model on one skeleton, beside its body: models/<body>/<body>_COMPLETE_LOD0, its pieces "
                 "named in <body>_COMPLETE.parts.json (on by default; --with-pieces=off: the body alone). "
                 "Black Ops 6, Black Ops 7, Modern Warfare III, Modern Warfare 4")
        ->group("Shared options");
    App.add_flag("--model-hitboxes{on}", Options.ModelHitboxes,
                 "--type model: also write each model's hitboxes, <model>_HITBOX in the same formats and on the same "
                 "skeleton: a box per bone that has one, named <bone>__<hit location> (Black Ops III, Black Ops 4)")
        ->group("Shared options");
    App.add_flag("--bo3-skeleton{on}", Options.Bo3Skeleton,
                 "--type model: write each character's bones on Black Ops III's axes (its right side mirrored, its spine "
                 "turned), which its stock anims need; the mesh stays as it is. The XANIM_BIN anims written on such an "
                 "XMODEL_BIN (--xanim-rig) are on the same axes; the other anim formats keep the game's")
        ->group("Shared options");
    App.add_option("--language", Options.Language,
                   "english|french|german|italian|spanish|russian|polish: CoD1/CoD2, the localized archives that "
                   "replace the base ones' files (english: none, the base wins; auto: as --languages)")
        ->group("Shared options");
    App.add_option("--languages", Options.Languages,
                   "all|auto|<lang>,...: the languages exported (default all). auto: the install's, as Battle.net's "
                   ".product.db or Steam's app manifest says (all when neither does); en,fr...: those, auto among them "
                   "(auto,en). Content of no language is always exported; a zone named alone whatever its language")
        ->group("Shared options");
    App.add_option("--audio-format", Options.AudioFormat,
                   "opus|wav|flac: sounds (opus, the default: small and lossy, the game's own Opus packets kept as "
                   "they are, any other sound encoded; wav: lossless, as the game keeps them, or decoded; flac: "
                   "lossless, compressed)")
        ->transform(CLI::IsMember({ "wav", "flac", "opus" }, CLI::ignore_case))
        ->group("Shared options");
    App.add_option("--unit", Options.Unit, "Centimeter|Meter|Inch (model export scale)")->group("Shared options");
    App.add_flag("--lods", Options.Lods, "Export every available model LOD")->group("Shared options");
    App.add_option("--normal-map", Options.NormalMap, "none|opengl (flip normal-map green for Blender/DCC)")->group("Shared options");
    App.add_option("--acts-exe", Options.ActsExe, "Path to acts.exe (else acts.exe on PATH)")->group("Shared options");
    App.add_option("--gsc-tool-exe", Options.GscToolExe, "Path to gsc-tool.exe (else gsc-tool.exe on PATH)")->group("Shared options");
    App.add_option("--cod-luajit-decompiler-exe", Options.CodLuaJitExe,
                   "Path to cod-luajit-decompiler (else cod-luajit-decompiler[-windows-x86_64].exe on PATH)")->group("Shared options");
    App.add_option("--cod-lua-decompiler-exe", Options.CodLuaExe,
                   "Path to CoDLuaDecompiler.CLI.exe (else on PATH)")->group("Shared options");
    App.add_option("--ffmpeg-exe", Options.FfmpegExe,
                   "No longer used: GrayWolf decodes WMA sounds itself")->group("");
    App.add_option("--game-exe", Options.GameExe,
                   "--decompile: the game's dumped (unpacked) exe acts decrypts the scripts' encrypted strings with, "
                   "for a game that encrypts them (default: the game's dump in acts' deps folder; not found: strings left encrypted)")
        ->group("Shared options");
    App.add_option("--acts-handler", Options.ActsHandler, "Force a game handler for acts (bo4/cw/mwiii/bo6/...)")->group("Shared options");
    App.add_option("--oat-model-format", Options.OatModelFmt, "gltf|glb|obj|xmodel_export|xmodel_bin")->group("Shared options");
    App.add_option("--oat-image-format", Options.OatImageFmt, "dds|iwi")->group("Shared options");
    App.add_flag("--oat-gdt", Options.OatGdt, "Also emit a source_data/<zone>.gdt")->group("Shared options");
    App.add_flag("--with-sounds", Options.WithSounds, "Also extract sounds OAT can't dump (T5/BO1)")->group("Shared options");
}
