#include "stdafx.h"

// Modern Warfare 4 on the disk template: Black Ops 7's engine (Games/BO7/BO7Family.h), its zones read
// by Black Ops 7's zone class with the mw4 profile and the offsets this game's loaders moved (the
// mw4 tables of Wolff's profiles/mw4 against bo7's, field by field). The state and what is left:
// graywolf-tools/docs/games/MW4.md.

#include "DiskGame.h"
#include "Games/BO7/BO7Family.h"
#include "Games/MW4/GameMW4.h"
#include "Games/MW4/TechsetFormat.h"
#include "Games/MW4/VfxLayout.h"
#include "Games/MW4/WeaponStats.h"
#include "Games/IW/IwctxReaders.h"

#include <format>

namespace
{
    // The multiplayer's Spec (cod26, profile mw4); the campaign's starts from it
    BO7Family::Spec Multiplayer()
    {
        BO7Family::Spec S;
        S.Id = "mw4", S.Title = "Call of Duty: Modern Warfare 4", S.Engine = "MW4", S.LiveGame = "MW4";
        S.Profile = "mw4", S.Folder = "cod26";
        // the package index's names: HashIWAsset is Black Ops 7's FNV-1a 64 (the xmodels' hash at 0
        // is it of the name at 8, 130 of 130 on ingame_mp), so the Black Ops 7 and 6 packages name
        // the assets this game shares with them (its sounds most: ingame_mp 538 of 6 919)
        S.NamePackages = { "bo7_names.wni", "bo6_names.wni" };
        // (the index lists Black Ops 7's parts: xmodelsurfs, xmodel, material, image; parts1 had
        // the xmodelsurfs alone; +skins the bodies its operator skins dress)
        S.IndexSuffix = "+parts2+skins";
        // material: 0x70 since the 2026-12-04 update (GameMW4::Material, Black Ops 7's fields 8 bytes earlier)
        S.Material = GameMW4::Material;
        // soundbank (0x48, 0x1d24830): aliases 0x20, u32 count 0x38 (Black Ops 7: 0x34); an alias
        // (0x48, 0x1c5b5b0) as Black Ops 7's
        S.SoundLinks = { 0x20, 0x38, 0x48, 0x18, 0x10, 0x34, 0x30, 0x20 };
        // particlesystem (0x80): Black Ops 7's, two modules larger (Games/MW4/VfxLayout.cpp)
        S.VfxLayout = &MW4::VfxLayout;
        // techset, technique, shader and material: Black Ops 7's, smaller (Games/MW4/TechsetFormat.cpp)
        S.Techsets = &MW4::TechsetFormat;
        // a script bundle value (its loader 0x20a0360, a hand table) of type 10 points to {an
        // animtree's string record}: animtree keys (Black Ops 7 reads nothing for 10); the other
        // codes read as Black Ops 7's (6/7 a table, 8 an array, 9/18 a record, 5 a string)
        S.BundleTypes = { { 10, BundleValue::Anim } };
        // scriptable (0xe8, 0x1fd6e10) and scriptablevariant (0x58): dumped by offset
        S.Scriptables = { { "scriptable" }, { "scriptablevariant" } };
        // the weapon assets as struct dumps, a weapon's name at 8 (0x1760), an attachment's at 0x210
        // (0x6f0), the fields the weapon stats prove named (Games/MW4/WeaponStats.cpp); the weapon
        // stats table from those fields
        {
            const auto& L = MW4::WeaponStatsLayout();
            S.Weapons = { { "weapon", 8, IwWeaponStats::DumpFields(L, "weapon") }, { "attachment", 0x210 },
                          { "weapontunables", -1, IwWeaponStats::DumpFields(L, "weapontunables") }, { "weaponaccuracy" }, { "weapontrigger" },
                          { "weaponarchetype" }, { "weaponblueprint" }, { "attachmentblueprint" }, { "grappleweapontunables" },
                          { "deployableweaponconfig" }, { "animpkg" }, { "suit" } };
            S.Stats = [] { return &MW4::WeaponStatsLayout(); };
        }
        // gfx_map_trzone (0x190): its draw data inline at 0x20 (Black Ops 7: 0x18)
        S.TzIndex = 0x18, S.TzDraw = 0x20;
        S.TzLightmap = 0x60, S.TzBoxes = 0xa0, S.Light = &BakedPages::ModernWarfare4, S.LightUnit = 1.0f;
        // map_ents (0x978): no spawn point list (map_spawn_points holds them); the scriptable
        // instances' struct at 0x308 (Black Ops 7: 0x318): count u32 0x308, 0x60 records at 0x378
        S.SpawnCount = -1, S.ScriptableCount = 0x308, S.ScriptableRecords = 0x378;
        // map_spawn_points (0x18, 0x2070b70): the list map_ents had, inline at 8 (u16 count, 0x48
        // records at 0x10, the record's table 0x20c7500 as Black Ops 7's)
        S.SpawnPoints = 8;
        // scriptable (0xe0 since the 2026-12-04 update, 0xe8 before): its models u32 0xbc, xmodel
        // pointers 0xc0 (November 0xc4, 0xc8; Black Ops 7: 0xb4, 0xb8)
        S.ScriptableSize = 0xe0, S.ScriptableModelCount = 0xbc, S.ScriptableModels = 0xc0;
        // perk (0xe8 since the 2026-12-04 update, 0xd0 before): its settings table at 8 (Black Ops
        // 7's), two impulsemotions at 0x60 and 0x90 (November 0x78; the perks kind, Games/BO7/Perks.h)
        S.PerkAssets = { { "impulsemotion", 0x60 }, { "impulsemotion_2", 0x90 } };
        // character (0xf0 since the update, 0xe8 before): body, head and archetype script strings
        // 0x68, 0x74, 0x8c (November 0x68, 0x70, 0x88: the same values in ingame_mp's characters)
        S.CharacterStrings = { 0x68, 0x74, 0x8c };
        // camo (0x510 since the update): image slots 8 to 0x128, its materialanimation 0x138
        S.CamoImagesTo = 0x130, S.CamoAssets = { { "materialanimation", 0x138 } }, S.CamoLayers = &IwCamoLayers::ModernWarfare4;
        S.CamoSlots.FlagsMoved = true;
        // movie (0xe0): its name at 8, its two encodings inline at 0x10 and 0x40 {u32 width 8, height 0xc, the
        // file's u64 size 0x10, f32 seconds 0x18, its stream's pointer 0x20}, the stream (0x10) as Black Ops 7's
        // without the size; the second the smaller
        S.Movies = { "movie", { { 0x30, 0, 8, 0xc, 0x20 }, { 0x60, 0, 8, 0xc, 0x50 } }, 8, 8 };
        // 79 of its films are HDR (Bink 2 header flag 0x4), 4 of them with an SDR 1080p encoding beside
        // the HDR 4K one (graywolf-tools docs/films/playback.md)
        S.Movies.MayBeHdr = true;
        S.Terrain = &IwTerrain::ModernWarfare4;
        S.Splines = &IwSplines::ModernWarfare4();
        // col_map (0x2220, 0x2122860): its shape list's size u32 0xe8 (Black Ops 7: 0xd8)
        S.ClipShapeListSize = 0xe8;
        // the cosmetic zones (operators' bodies, heads and arms, weapon and attachment models, charms)
        // are no .ff: whole fast files inside the *_tr.xpak packages (Games/BO7/PackedZones.cpp):
        // common26_tr's 5 475 (the multiplayer's, named by global_stream_mp), wz26_tr's 13 918 on
        // disk (Warzone's, named by global_stream_cfwd_mp), the language ones (fra_common26_tr: named
        // by fra_global_stream_mp), then wz26_tr_cdn's 46 066 (Xbox: wz26_tr_cdn_stub) only on the
        // CDN, downloaded when exported (PackedZones.h), never indexed. Not the HQ root's
        // cod26_shared_tr (2 470 fast files of an older build, named by no zone found so far: these
        // tables stop at once, mw4sp's walk all of them; models, images, materials, no anim)
        S.PackedPackages = { "cod26\\common26_tr.xpak", "cod26\\wz26_tr.xpak", "cod26\\*_tr.xpak", "cod26\\*_tr_cdn.xpak", "cod26\\*_tr_cdn_stub.xpak" };
        S.PackedNamers = { "global_stream_mp", "global_stream_cfwd_mp", "???_global_stream_mp", "???_global_stream_cfwd_mp" };
        return S;
    }

    const BO7Family::Spec& ModernWarfare4()
    {
        static const BO7Family::Spec S = Multiplayer();
        return S;
    }

    // The campaign (sp26, its own sp26-cod.exe, profile mw4sp): a later build of the same engine,
    // its tables generated from its own exe. The mw4sp tables against mw4's, field by field
    // (graywolf-tools docs/games/MW4.md, "Campaign"): xmodel, xmodelsurfs, material, image, xanim,
    // sndasset, particlesystem's modules, mapinfo, aitype, map_spawn_points and gfx_map's surfaces
    // and static models read the same; what moved:
    const BO7Family::Spec& ModernWarfare4Campaign()
    {
        static const BO7Family::Spec S = [] {
            BO7Family::Spec S = Multiplayer();
            // its live readers "MW4SP" (Games/MW4/LiveGame.cpp): the anim header is Black Ops 7's
            S.Id = "mw4sp", S.Title = "Call of Duty: Modern Warfare 4 (campaign)", S.Engine = "MW4SP", S.LiveGame = "MW4SP";
            S.Profile = "mw4sp", S.Folder = "sp26";
            // material, character and camo: Black Ops 7's (the campaign's tables, its own exe; the
            // multiplayer's moved with its 2026-12-04 update)
            {
                const BO7Family::Spec Base;
                S.Material = Base.Material, S.CharacterStrings = Base.CharacterStrings;
                // (its camo's layers not held against its zones: none written)
                S.CamoImagesTo = Base.CamoImagesTo, S.CamoAssets = Base.CamoAssets, S.CamoLayers = nullptr;
                S.VfxLayout = &MW4::CampaignVfxLayout;
            }
            // techsets: not compared against the campaign's tables yet
            S.Techsets = nullptr;
            // a level loads after code_pre_gfx, code_post_gfx, global, global_sp, ingame and ingame_sp
            // (sp26 has no _mp zone); the campaign's anim sets and characters are in global_sp and ingame_sp
            S.LevelZones = { "code_pre_gfx", "code_post_gfx", "global", "global_sp", "ingame", "ingame_sp" };
            S.AnimZones = { "global_sp", "ingame_sp" };
            // soundbank (0x40, 0x1e65e50): aliases 0x20, u32 count 0x34, as Black Ops 7's
            S.SoundLinks = { 0x20, 0x34, 0x48, 0x18, 0x10, 0x34, 0x30, 0x20 };
            // weapon (0x1710, 0x2226a30): its name at 8; attachment (0x9f8, 0x2224110) at 0x318; the
            // weapon stats' fields were proven on the multiplayer's exe only (weapontunables 0x4fa0
            // there, 0x4be8 here): no stats, the structs dumped by offset
            S.Weapons = { { "weapon", 8 }, { "attachment", 0x318 }, { "weapontunables" }, { "weaponaccuracy" }, { "weapontrigger" },
                          { "weaponarchetype" }, { "weaponblueprint" }, { "attachmentblueprint" }, { "grappleweapontunables" },
                          { "deployableweaponconfig" }, { "animpkg" }, { "suit" } };
            S.Stats = nullptr;
            // gfx_map_trzone (0x188, 0x21891d0): its index i32 0x14, its draw data inline at 0x18, as
            // Black Ops 7's (sp_rex_defection_def_ne_rock_formation_05_..._0_tr: index 0x33)
            S.TzIndex = 0x14, S.TzDraw = 0x18;
            S.TzLightmap = 0x58, S.TzBoxes = 0x98;
            // map_ents (0x948): the scriptable instances' struct still at 0x308 (count u32 0x308, 0x60
            // records at 0x378, the multiplayer's); scriptable (0xd8, 0x21d4f40): its models u32 0xb4, pointers 0xb8, as Black Ops 7's
            S.ScriptableSize = 0xd8, S.ScriptableModelCount = 0xb4, S.ScriptableModels = 0xb8;
            // perk (0x68, 0x21c3410): its table at 8, an impulsemotion at 0x40, as Black Ops 7's
            S.PerkAssets = { { "impulsemotion", 0x40 } };
            S.Terrain = &IwTerrain::ModernWarfare4Campaign;
            // no zone held in a package read yet (the multiplayer's are its cosmetics)
            S.PackedPackages.clear(), S.PackedNamers.clear();
            return S;
        }();
        return S;
    }

    class ModernWarfare4Game : public BO7Family::Game
    {
    public:
        explicit ModernWarfare4Game(const BO7Family::Spec& S = ModernWarfare4()) : Game(S) {}
        // char_heads, char_pieces, and video_hdr (its HDR films)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads, DiskGame::CharacterPieces, DiskGame::VideoHdr };
            return Own;
        }
        // a zone in sp26 is the campaign's whichever is asked (its tables, its index), one in cod26 not
        const DiskGame::IDiskGame& GameOfZone(const std::string& Zone) const override
        {
            return DiskGame::OfFolder(*this, Zone, { { "sp26", "mw4sp" }, { "cod26", "mw4" } });
        }
        // video:3, the films' HDR and SDR-twin bits in their weight (read again from an index of video:2); camo:3, the
        // camos' labels without the texts the rebuilt string cipher may have wrong (StringCipher::Trusted)
        int SideVersion(DiskGame::Kind K) const override
        {
            return K == DiskGame::Kind::Video ? 3 : K == DiskGame::Kind::Camo ? 3 : Game::SideVersion(K);
        }
        // its maps by the presence strings (code_post_gfx's map table names mp_rex_nautical
        // PRESENCE/MP_REX_NAUTICAL, "Nautical"), in English when installed (eng_code_post_gfx, the Steam
        // install's ens_code_post_gfx), else the install's language, a key as the zones
        // name it hashed (localize_<FNV-1a 64 of the key>, Black Ops 7's asset hash); a level the strings
        // do not name (or whose text the rebuilt cipher got wrong) by file name: mp_rex_nautical with
        // its _entities, _subset_ai, ww_, techsets_ and language zones, mp_rew_escape with its
        // transient _tr ones
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming = [] {
                LevelNaming N;
                N.From = { "???_code_post_gfx" };
                N.Before = { "eng_code_post_gfx", "ens_code_post_gfx" };
                N.Keys = { { "mp_*", { "PRESENCE/{NAME}" } } };
                N.Hashed = [](const std::string& Key) { return std::format("localize_{:x}", IwctxReaders::AssetHash(Key)); };
                N.ByFileName = { "mp_*", "sp_*", "cp_*", "wz_*" };
                return N;
            }();
            return &Naming;
        }
    };

    const ModernWarfare4Game Game, Campaign(ModernWarfare4Campaign());
    const DiskGame::Registration Registered(Game), RegisteredCampaign(Campaign);
}
