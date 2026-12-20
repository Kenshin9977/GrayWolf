#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <functional>
#include <set>
#include <vector>

#include "CoDAssetType.h"

// Modern Warfare 2 Campaign Remastered's live readers (h2-mod's assets.hpp layouts, checked on the
// install's zones): MWR's but for the XModel (0x2b8: no reactive motion parts pointer, so the
// material handles at 0x70 and six 0x48 LODs from 0x78, their count at 0x228), the Material (0x270:
// the image count at 0x12c, the images at 0x140) and the sound alias (0x100). The anims are MWR's.
class GameModernWarfare2RM
{
public:
    static std::unique_ptr<XAnim_t> ReadXAnim(const CoDAnim_t* Animation);
    static std::unique_ptr<XModel_t> ReadXModel(const CoDModel_t* Model);

    static XMaterial_t ReadXMaterial(uint64_t MaterialPointer);

    // A name-only material header (no image: another zone defines it, a level's techsets_<level>
    // zone or a common one) takes its texture slots from there: (semantic, image name) pairs, read
    // by the disk exporter. Unset, the header has no texture.
    static thread_local std::function<bool(const std::string& MaterialName, std::vector<std::pair<uint32_t, std::string>>& Images)> ImagesElsewhere;
    // and its technique set's name and sort key, from the same zone (the material adapter reads the
    // specular map's layout off the techset)
    static thread_local std::function<bool(const std::string& MaterialName, std::string& Techset, int& SortKey, uint8_t& State)> DetailsElsewhere;

    // snd_alias_t's size (MWR's 0xf8 and an hpfCurve pointer at 0xb0)
    static constexpr size_t AliasEntrySize = 0x100;
};
