#include "stdafx.h"

#include "Games/IW/IwMaterial64.h"

#include "CoDAssets.h"
#include "GameReaders.h"

namespace IwMaterial
{
thread_local std::function<bool(const std::string&, Details&)> Elsewhere;

namespace
{
    Layout Of(int64_t Techniques, int64_t Unlit, int64_t Lit, int64_t LitEnd, int64_t StateCount, int64_t StateSize, int64_t StateWord, int64_t Region, uint8_t ShadowOnly,
              uint8_t OnOthers, int64_t SortKey, int64_t Techset, int64_t ConstantCount, int64_t Constants, int64_t States)
    {
        Layout L;
        L.Techniques = Techniques, L.Unlit = Unlit, L.Lit = Lit, L.LitEnd = LitEnd;
        L.StateCount = StateCount, L.States = States, L.StateSize = StateSize, L.StateWord = StateWord;
        L.Region = Region, L.ShadowOnly = ShadowOnly, L.OnOthers = OnOthers;
        L.SortKey = SortKey, L.Techset = Techset, L.ConstantCount = ConstantCount, L.Constants = Constants;
        return L;
    }
}

// Read off the materials and technique sets of 5 maps a title and their common zones (2026-12-22): a state number is
// other than 0xff exactly where the technique set holds that technique (600 materials a title, no exception), and the
// shadow-only region holds the materials with no lit technique (shadowcaster, caulk_shadow, mtl_tree_shadow_caster,
// nodraw) with the 2D ones. The sort key where the title's adapter reads it.
const Layout Ghosts = Of(0x28, 2, 7, 89, 0x1c6, 0x1c, 8, 0x1c8, 8, 1, -1, 0x1d0, 0x1c5, 0x1e0, 0x1e8);
const Layout AdvancedWarfare = Of(0x30, 8, 13, 37, 0xe6, 0x28, 0xc, 0xe8, 13, 2, -1, 0xf0, 0xe5, 0x100, 0x108);
const Layout WorldWar2 = Of(0x30, 8, 15, 27, 0xa4, 0x28, 0xc, 0xa6, 9, 2, -1, 0xb8, 0xa3, 0xc8, 0xd0);
const Layout Remastered = Of(0x30, 8, 13, 37, 0x122, 0x28, 0xc, 0x124, 12, 2, 9, 0x128, 0x121, 0x138, 0x140);
const Layout CampaignRemastered = Of(0x30, 8, 13, 37, 0x12e, 0x28, 0xc, 0x130, 14, 2, 9, 0x138, 0x12d, 0x148, 0x150);
const Layout InfiniteWarfare = Of(0x50, 8, 13, 27, 0xe8, 0x2c, 8, 0x33, 11, 2, 0xa, 0x38, 0x31, 0x48, 0xf0);

uint8_t StateOf(const Layout& L, const std::function<uint8_t(int64_t)>& Byte, const std::function<uint32_t(int)>& Word)
{
    const uint8_t Region = Byte(L.Region);
    if (Region == L.ShadowOnly) return NoDraw;
    const uint8_t Over = Region == L.OnOthers ? Layer : 0;
    uint8_t K = 0xff;
    for (int64_t T = L.Lit; K == 0xff && T < L.LitEnd; T++) K = Byte(L.Techniques + T);
    if (K == 0xff) K = Byte(L.Techniques + L.Unlit);
    if (K >= Byte(L.StateCount)) return Over;
    // the source factor, then the destination's: 1 ZERO, 2 ONE, 3 SRC_COLOR, 5 SRC_ALPHA, 6 INV_SRC_ALPHA, 9
    // DEST_COLOR, 10 INV_DEST_COLOR; Ghosts' 13 and 14 the second colour's alpha (its "abl" sets)
    switch (Word(K) & 0xff)
    {
    case 0x31:                                  // the target times what the shader writes
    case 0x39: return Over | Multiplies;        // twice that (the portals, distfalloff: 2 x 0.5 near them)
    case 0x22:
    case 0x25:
    case 0x2a: return Over | Adds;              // (0x2a: less where the target is bright, a screen)
    case 0x62:
    case 0x65:
    case 0xc2:
    case 0xe2:
    case 0xed: return Over | Blends;
    default: return Over;
    }
}

void Fill(XMaterial_t& M, uint64_t Pointer, const Layout& L, const std::string& RawName, bool Header)
{
    Details D;
    const auto& Game = CoDAssets::GameInstance;
    if (Header)
    {
        if (Elsewhere) Elsewhere(!RawName.empty() && RawName[0] == ',' ? RawName.substr(1) : RawName, D);
        M.Constants.clear();
        if (!D.Constants.empty()) M.Constants.assign(1, std::move(D.Constants)), M.IwNamedConstants = true;
    }
    else
    {
        if (L.SortKey >= 0) D.SortKey = Game->Read<uint8_t>(Pointer + L.SortKey);
        if (const uint64_t Techset = Game->Read<uint64_t>(Pointer + L.Techset)) D.Techset = Game->ReadNullTerminatedString(Game->Read<uint64_t>(Techset));
        if (const uint64_t States = Game->Read<uint64_t>(Pointer + L.States))
            D.State = StateOf(L, [&](int64_t At) { return Game->Read<uint8_t>(Pointer + At); },
                              [&](int K) { return Game->Read<uint32_t>(States + K * L.StateSize + L.StateWord); });
        GameReaders::AddIwMaterialConstants(M, Game->Read<uint64_t>(Pointer + L.Constants), Game->Read<uint8_t>(Pointer + L.ConstantCount));
    }
    if (!D.Techset.empty() && D.Techset[0] == ',') D.Techset.erase(0, 1);   // another zone defines the set
    M.TechsetName = std::move(D.Techset), M.SortKey = D.SortKey;
    M.NoDraw = D.State & NoDraw, M.MultipliesTarget = D.State & Multiplies, M.AddsTarget = D.State & Adds, M.BlendsTarget = D.State & Blends;
    M.LiesOnOthers = D.State & Layer;
}
}
