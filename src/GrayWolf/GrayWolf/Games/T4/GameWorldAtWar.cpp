#include "stdafx.h"

#include "GameWorldAtWar.h"
#include "CoDAssets.h"
#include "Games/IW/StateBits.h"

#include "GameReaders.h"

// These readers serve the disk path (Games/T4/DiskGame.cpp): a zone walked by the zonekit
// t4 tables and served relocated as the game's memory (VirtualGameSession).

std::unique_ptr<XAnim_t> GameWorldAtWar::ReadXAnim(const CoDAnim_t* Animation)
{
    return GameReaders::ReadAnim<WAWXAnim, WAWXAnimDeltaParts>(Animation, 2, { "viewmodel_" });
}

std::unique_ptr<XModel_t> GameWorldAtWar::ReadXModel(const CoDModel_t* Model)
{
    return GameReaders::ReadModel<WAWXModel, WAWXModelSurface, uint32_t>(Model, 2, ReadXMaterial);
}

const XMaterial_t GameWorldAtWar::ReadXMaterial(uint64_t MaterialPointer)
{
    XMaterial_t Result = GameReaders::ReadMaterial32<WAWXMaterial, WAWXMaterialImage, WAWGfxImage>(MaterialPointer, 0x60);
    // the state of its colour pass: of its 59 techniques (the state of each a u8 from 0x20, 0xff none)
    // a lit one (8 to 21), else the emissive ones (5 to 7), else the unlit one (4); the states' count at
    // 0x5d, their table at 0x6c, 8 bytes each
    const auto Game = CoDAssets::GameInstance.get();
    const uint64_t States = Game->Read<uint32_t>(MaterialPointer + 0x6c);
    const uint8_t Count = Game->Read<uint8_t>(MaterialPointer + 0x5d);
    uint8_t State = 0xff;
    for (const auto& [First, Last] : { std::pair{ 8, 21 }, std::pair{ 5, 7 }, std::pair{ 4, 4 } })
        for (int T = First; State == 0xff && T <= Last; T++) State = Game->Read<uint8_t>(MaterialPointer + 0x20 + T);
    if (States != 0 && State < Count) IwState::Apply(Result, Game->Read<uint32_t>(States + State * 8ull));
    // the camera region at 0x5f: 3 none (shadow casters, the editor's)
    Result.NoDraw = Game->Read<uint8_t>(MaterialPointer + 0x5f) == 3;
    return Result;
}

std::unique_ptr<XImageDDS> GameWorldAtWar::LoadXImage(const XImage_t& Image)
{
    return GameReaders::LoadIwdImage(Image);
}
