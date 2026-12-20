#include "stdafx.h"

#include "GameModernWarfare.h"

#include "CoDAssets.h"
#include "GameReaders.h"
#include "Games/IW/StateBits.h"

// These readers serve the disk path (Games/IW3/DiskGame.cpp): a zone walked by the zonekit
// iw3 tables and served relocated as the game's memory (VirtualGameSession).

std::unique_ptr<XAnim_t> GameModernWarfare::ReadXAnim(const CoDAnim_t* Animation)
{
    return GameReaders::ReadAnim<MWXAnim, MWXAnimDeltaParts>(Animation, 2, { "viewmodel_" });
}

std::unique_ptr<XModel_t> GameModernWarfare::ReadXModel(const CoDModel_t* Model)
{
    return GameReaders::ReadModel<MWXModel, MWXModelSurface, uint32_t>(Model, 2, ReadXMaterial);
}

const XMaterial_t GameModernWarfare::ReadXMaterial(uint64_t MaterialPointer)
{
    XMaterial_t Result = GameReaders::ReadMaterial32<MWXMaterial, MWXMaterialImage, MWGfxImage>(MaterialPointer, 0x40);
    // the state of its colour pass: of its 34 techniques (the state of each a u8 from 0x18, 0xff none)
    // a lit one (7 to 20), else the emissive ones (5, 6), else the unlit one (4); the states' count at
    // 0x3c, their table at 0x4c, 8 bytes each
    const auto Game = CoDAssets::GameInstance.get();
    // the camera region at 0x3e: 3 none (shadowcaster, caulk_shadow, aa_default: shadows and the editor)
    Result.NoDraw = Game->Read<uint8_t>(MaterialPointer + 0x3e) == 3;
    const uint64_t States = Game->Read<uint32_t>(MaterialPointer + 0x4c);
    const uint8_t Count = Game->Read<uint8_t>(MaterialPointer + 0x3c);
    uint8_t State = 0xff;
    for (const auto& [First, Last] : { std::pair{ 7, 20 }, std::pair{ 5, 6 }, std::pair{ 4, 4 } })
        for (int T = First; State == 0xff && T <= Last; T++) State = Game->Read<uint8_t>(MaterialPointer + 0x18 + T);
    if (States != 0 && State < Count) IwState::Apply(Result, Game->Read<uint32_t>(States + State * 8ull));
    return Result;
}

std::unique_ptr<XImageDDS> GameModernWarfare::LoadXImage(const XImage_t& Image)
{
    return GameReaders::LoadIwdImage(Image);
}
