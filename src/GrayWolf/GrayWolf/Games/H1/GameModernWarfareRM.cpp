#include "stdafx.h"

#include "GameModernWarfareRM.h"

#include "GameReaders.h"
#include "Strings.h"

thread_local GameReaders::ImagesElsewhereFn GameModernWarfareRM::ImagesElsewhere;
thread_local std::function<bool(const std::string&, std::string&, int&, uint8_t&)> GameModernWarfareRM::DetailsElsewhere;

// Material: each technique's state number (u8, 0xff none) from 0x28, its state count 0x122, its camera
// region 0x124, its states 0x28 bytes each, the blend factors in the low byte of the word at 0xc (source,
// then destination: 1 ZERO, 2 ONE, 3 INV_SRC_COLOR, 5 SRC_ALPHA, 6 INV_SRC_ALPHA; 3 by the shader drawn
// with it, which writes 0 where its map is white). Over the 524 materials of techsets_mp_shipment: region 12 is the
// three with no lit technique (shadowcaster, caulk_shadow, mtl_foliage_df_evergreen_shadow: shadow maps
// only), region 2 the 118 laid on others (sort keys 7 to 17, none opaque); ONE ZERO for the opaque,
// ZERO INV_SRC_COLOR the stains, ONE ONE the containers' numbers, SRC_ALPHA or ONE with INV_SRC_ALPHA the
// glass, the decals and the clouds. The colour pass: the lit techniques from 21, else the unlit one, 16.
uint8_t GameModernWarfareRM::StateOf(const std::array<uint8_t, 0x148>& Material, const std::function<uint32_t(int K)>& Entry)
{
    constexpr size_t Techniques = 0x28, TechniqueEnd = 0x120, Unlit = 16, Lit = 21, StateCount = 0x122, Region = 0x124;
    constexpr uint8_t ShadowOnly = 12, OnOthers = 2;
    if (Material[Region] == ShadowOnly) return NoDraw;
    const uint8_t Over = Material[Region] == OnOthers ? Layer : 0;
    uint8_t K = 0xff;
    for (size_t T = Techniques + Lit; K == 0xff && T < TechniqueEnd; T++) K = Material[T];
    if (K == 0xff) K = Material[Techniques + Unlit];
    if (K >= Material[StateCount]) return Over;
    switch (Entry(K) & 0xff)
    {
    case 0x31: return Over | Multiplies;
    case 0x22: return Over | Adds;
    case 0x62:
    case 0x65: return Over | Blends;
    default: return Over;
    }
}

void GameModernWarfareRM::AddAliasSounds(const MWRSoundAlias& SoundResult, const std::string& SoundName, std::set<uint64_t>& UniqueEntries, std::vector<CoDAsset_t*>& Out,
                                         size_t EntrySize)
{
    for (uint32_t j = 0; j < SoundResult.EntryCount; j++)
    {
        auto SoundAliasEntry = CoDAssets::GameInstance->Read<MWRSoundAliasEntry>(SoundResult.EntriesPtr + (j * EntrySize));

        auto SoundFileSpec = CoDAssets::GameInstance->Read<MWRSoundAliasFileSpec>(SoundAliasEntry.FileSpecPtr);
        if (SoundFileSpec.Type == 1)
        {
            auto LoadedSoundPtr = CoDAssets::GameInstance->Read<uint64_t>(SoundAliasEntry.FileSpecPtr + 8);
            if (UniqueEntries.insert(LoadedSoundPtr).second == false)
                continue;
            auto LoadedSoundInfo = CoDAssets::GameInstance->Read<AWLoadedSound>(LoadedSoundPtr);
            auto LoadedSoundName = CoDAssets::GameInstance->ReadNullTerminatedString(LoadedSoundInfo.NamePtr);

            auto LoadedSound = GameReaders::LoadedSound(LoadedSoundInfo, LoadedSoundName, GameReaders::LoadedFormat(LoadedSoundInfo.Format));
            // a pak index: the samples are in soundfile<index>.pak, the zone holds zeros for them;
            // the byte at 8 (the StreamFileName's isLocalized, as a streamed spec's first byte)
            // puts that pak in the language folder (french/fra_soundfile<index>.pak)
            if (LoadedSoundInfo.PackFileIndex > 0)
            {
                LoadedSound->IsFileEntry = true;
                LoadedSound->PackageIndex = (uint32_t)LoadedSoundInfo.PackFileIndex;
                LoadedSound->AssetPointer = LoadedSoundInfo.PackFileOffset;
                LoadedSound->IsLocalized = LoadedSoundInfo.Padding1[0] != 0;
            }            Out.push_back(LoadedSound);
        }
        else if (SoundFileSpec.Type == 2)
        {
            auto StreamedSoundInfo = CoDAssets::GameInstance->Read<AWStreamedSound>(SoundAliasEntry.FileSpecPtr + 8);
            if (StreamedSoundInfo.Exists)
                Out.push_back(GameReaders::StreamedSound(StreamedSoundInfo, SoundName, j));
        }
        else if (SoundFileSpec.Type == 3)
        {
            auto PrimedAudioInfo = CoDAssets::GameInstance->Read<AWPrimedSound>(SoundAliasEntry.FileSpecPtr + 8);
            if (UniqueEntries.insert(PrimedAudioInfo.LoadedSoundPtr).second == false)
                continue;
            if (PrimedAudioInfo.Exists)
            {
                auto LoadedSoundInfo = CoDAssets::GameInstance->Read<AWLoadedSound>(PrimedAudioInfo.LoadedSoundPtr);
                auto LoadedSoundName = CoDAssets::GameInstance->ReadNullTerminatedString(LoadedSoundInfo.NamePtr);
                Out.push_back(GameReaders::PrimedSound(LoadedSoundInfo, LoadedSoundName, PrimedAudioInfo, GameReaders::LoadedFormat(LoadedSoundInfo.Format)));
            }
        }
    }
}

std::unique_ptr<XAnim_t> GameModernWarfareRM::ReadXAnim(const CoDAnim_t* Animation)
{
    return GameReaders::ReadAnim<MWRXAnim, MWRXAnimDeltaParts>(Animation, 4, { "viewmodel_", "vm_", "h1_wpn", "h1_vm" });
}

std::unique_ptr<XModel_t> GameModernWarfareRM::ReadXModel(const CoDModel_t* Model)
{
    return GameReaders::ReadModel<MWRXModel, MWRXModelSurface, uint64_t>(Model, 4, ReadXMaterial);
}

XMaterial_t GameModernWarfareRM::ReadXMaterial(uint64_t MaterialPointer)
{
    auto MaterialData = CoDAssets::GameInstance->Read<MWRXMaterial>(MaterialPointer);

    XMaterial_t Result(MaterialData.ImageCount);
    const std::string RawName = CoDAssets::GameInstance->ReadNullTerminatedString(MaterialData.NamePtr);
    Result.MaterialName = FileSystems::GetFileNameWithoutExtension(RawName);
    Result.MaterialName = Strings::Replace(Result.MaterialName, "*", "");

    // its technique set's name (its name first), its sort key and its state
    uint8_t State = 0;
    if (MaterialData.ImageCount != 0)
    {
        Result.SortKey = MaterialData.SortKey;
        if (MaterialData.TechsetPtr)
            Result.TechsetName = CoDAssets::GameInstance->ReadNullTerminatedString(CoDAssets::GameInstance->Read<uint64_t>(MaterialData.TechsetPtr));
        if (MaterialData.StateTablePtr)
            State = StateOf(CoDAssets::GameInstance->Read<std::array<uint8_t, 0x148>>(MaterialPointer),
                            [&](int K) { return CoDAssets::GameInstance->Read<uint32_t>(MaterialData.StateTablePtr + K * 0x28ull + 0xc); });
    }
    else if (DetailsElsewhere)
        DetailsElsewhere(!RawName.empty() && RawName[0] == ',' ? RawName.substr(1) : RawName, Result.TechsetName, Result.SortKey, State);
    if (!Result.TechsetName.empty() && Result.TechsetName[0] == ',') Result.TechsetName.erase(0, 1);
    Result.NoDraw = State & NoDraw, Result.MultipliesTarget = State & Multiplies, Result.AddsTarget = State & Adds, Result.BlendsTarget = State & Blends;
    Result.LiesOnOthers = State & Layer;

    // Image name pointer: end of image - 8
    GameReaders::AddMaterialImages<MWRXMaterialImage>(Result, MaterialData.ImageTablePtr, MaterialData.ImageCount,
                                                      [](uint64_t Image) { return GameReaders::ImageNameAt<uint64_t>(Image, sizeof(MWRGfxImage) - 8); },
                                                      GameReaders::SemanticUsage);

    if (MaterialData.ImageCount == 0)
        GameReaders::AddImagesElsewhere(Result, ImagesElsewhere, RawName, GameReaders::SemanticUsage);

    return Result;
}
