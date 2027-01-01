#include "stdafx.h"

#include "WeaponStats.h"

#include "Games/BO7/GameBlackOps7.h"

// Every field below was proven by the exe of November (RVAs of C:\tmp\mw4\mw4_flat.exe, cod.exe PE
// timestamp 0x6add5b92), found from the GSC builtins of its builtin table (file 0xcdc5350.., names by
// their script hash) and disassembled; the 2026-12-04 update (build 26884249, cod.exe 0x6b0296ae)
// moved them, placed again by their values: the same weapontunables of ingame_mp and global_stream_mp
// in both builds (185 assets matched by name hash), each field at one place only. A weapon's
// definition is the weapon asset itself (0x1690, November's 0x1760): every getter takes the weapon of
// a weapon index and reads its tunables through 0xd38 (0xd68). Fields Black Ops 7 names and this
// game's code was not read for are left out (-1).
namespace MW4
{
const IwWeaponStats::Layout& WeaponStatsLayout()
{
    static const IwWeaponStats::Layout L = [] {
        using F = IwWeaponStats::Field;
        IwWeaponStats::Layout L;
        L.WeaponName = 8, L.DefIsWeapon = true;
        // display name 0x28: its localize key's hash, as Black Ops 7's 0x40 (rex_smoke_grenade_mp_red: the
        // ens_ zones' "Smoke Grenade"; the carried guns' keys name them, weapon/ar_kilo53 of iw9_ar_kilo53_mp)
        L.WeaponDisplay = 0x28;
        // the tunables sets, Black Ops 7's {tunables **, u32 count, tags {u32 count, u64 *} per set}
        // and the set in use: tunables 0xd38 (every getter below reads it), the sets 0xd20 (count
        // 0xd28, their tags 0xd30: rex_ar_mike4_mp holds #1 to #4, #1 tagged "default", the one 0xd38
        // names in the zone). November's 0xd68 and 0xd50: since the update the weapon's table reads
        // the 0x18 sets struct and the tunables pointer 0x30 earlier
        L.DefSets = 0xd20, L.DefSetCount = 0xd28, L.DefSetTags = 0xd30, L.DefTunables = 0xd38;
        // the tags' names: their FNV-1a 64 (63 bits) is the tag; two more tags of the guns
        // (7e06fd237021ee60, 22fed8e110ca51d5) are not named yet
        L.TagNames = { "default", "rex_wz" };
        // (the tunables since the update: November's 0x4df0..0x4f00 at +0x584, 0x4f38.. at +0x5b0)
        // weaponfiretime (0x6bdbaf0 -> 0x31768b0): i32 0x5374 (November 0x4df0, 0x3176d51; 0x5390 in the
        // alternate mode, 0x3176cd3), returned * 0.001
        L.FireTime = F(0x5374);
        // weaponburstcount (0x6bdc790 -> 0x3155fa0): i32 0x53bc (0x4e38, 0x3155fe5)
        L.BurstCount = F(0x53bc);
        // weaponclipsize (0x6bdbe40 -> 0x327fd90 -> 0x314e040): i32 0x53e8 (0x4e64, 0x314e09c), then
        // scaled by the attachments (not applied here)
        L.ClipSize = F(0x53e8);
        // weaponstartammo (0x6bddac0 -> 0x315eec0): i32 0x53d8 when not 0 (0x4e54, 0x315ef9a), else 0x53d4 (0x4e50)
        L.StartAmmo = F(0x53d4), L.StartAmmoOverride = F(0x53d8);
        // weaponmaxammo (0x6bddc10 -> 0x315e710): i32 0x53e4 (0x4e60, 0x315e7ff; 0x53dc when not 0,
        // 0x315e7f1); with u8 0x54ef (0x4f3f) set the reserve counts magazines, i32 0x5400 (0x4e7c) of
        // them (0x315e912, 0x315e919)
        L.MaxAmmo = F(0x53e4), L.MaxAmmoByClips = F(0x54ef), L.ReserveClips = F(0x5400);
        // the base view animation package 0x850 (Black Ops 7's 0x350; rex_ar_mike4_mp: 2b26b1b7af972150,
        // in ingame_shared_mp), its anim table 8 (0x2141fa0): sorted u16 ids 0x278 (count u64 0x270),
        // their xanims 0x288 (count 0x280, the same). Its times (block 0x10) are not exported. The
        // packages attachments replace it with: 0x530 (count u32 0x1404), Black Ops 7's 0x30 records
        L.DefAnimPkg = 0x850, L.DefOverrides = 0x530, L.DefOverrideCount = 0x1404;
        L.PkgBlock = 0x10, L.PkgAnims = 8, L.PkgAnimCount = 0x270, L.PkgAnimIds = 0x278, L.PkgAnimXanims = 0x288;
        L.AnimName = [](uint64_t Hash) { return GameBlackOps7::HashName("xanim", Hash); };
        L.NameHash = [](const std::string& Name) { return GameBlackOps7::HashIWAsset(Name); };
        L.Title = "Modern Warfare 4 weapon stats";
        L.Columns =
            "\nThe guns are in global_stream_mp (and global_stream_cfwd_mp); export those zones into the same --out\n"
            "and the table is rebuilt from every facts file. Only the fields Modern Warfare 4's exe was read for\n"
            "are filled; the others (damage, ranges, reload and ADS times, speeds, fire type) stay empty.\n\n"
            "Columns and units (offsets of the 2026-12-04 update, build 26884249; the getters' RVAs are those of\n"
            "November's decrypted cod.exe, PE timestamp 0x6add5b92, where the fields were proven)\n"
            "- set: the tunables set (weapon 0xd20[set-1], tags 0xd30). The weapon asset is its own definition;\n"
            "  every getter reads the tunables through weapon 0xd38.\n"
            "- fire_time_ms: tunables i32 0x5374 (weaponfiretime 0x6bdbaf0 -> 0x31768b0; 0x5390 in an alternate\n"
            "  mode). rpm = 60000 / fire_time_ms.\n"
            "- burst_count: i32 0x53bc (weaponburstcount 0x6bdc790 -> 0x3155fa0).\n"
            "- clip_size: i32 0x53e8 (weaponclipsize 0x6bdbe40 -> 0x314e040), before attachments.\n"
            "- start_ammo: i32 0x53d8 when not 0, else 0x53d4 (weaponstartammo 0x6bddac0 -> 0x315eec0).\n"
            "- max_ammo: i32 0x53e4 (weaponmaxammo 0x6bddc10 -> 0x315e710; i32 0x53dc overrides it when not 0);\n"
            "  with u8 0x54ef set the reserve counts magazines: clip_size x i32 0x5400.\n";
        L.AnimNotes =
            "\nweapon_anims.csv: the first-person anims of each weapon, from its base animation package (weapon 0x850).\n"
            "The weapons are in global_stream_mp, their packages in ingame_shared_mp (Warzone's: global_stream_cfwd_mp and\n"
            "ingame_br): export both zones with weaponstats into the same --out. anim_id is the anim's role, one enum for every package: fire 0x4f, fire (ADS) 0x55, idle\n"
            "0x3fa, reload 0x490, reload_empty 0x493, reload_fast 0x4ba, raise 0x580, raise_first 0x581, drop 0x586,\n"
            "ads_up 0x8e6, inspect 0x969. xanim: the anim as --type anim names it; most are in ingame_shared_mp, the\n"
            "others (movement anims several weapons share) in global_stream_mp, global_shared_mp and code_post_gfx. A\n"
            "weapon also names packages its attachments replace the base one with (weapon 0x530): not listed here.\n";
        return L;
    }();
    return L;
}
}
