#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <functional>
#include <set>
#include <vector>

#include "CoDAssetType.h"

class GameModernWarfareRM
{
public:
    static std::unique_ptr<XAnim_t> ReadXAnim(const CoDAnim_t* Animation);
    static std::unique_ptr<XModel_t> ReadXModel(const CoDModel_t* Model);

    static XMaterial_t ReadXMaterial(uint64_t MaterialPointer);

    // What a material's state says, a set of these: the game draws it nowhere but into shadow maps; its
    // colour pass multiplies the target, adds to it, mixes with it; it lies on other surfaces. Material:
    // the first 0x148 bytes of its struct; Entry(k): the blend word of its state k.
    enum State : uint8_t { NoDraw = 1, Multiplies = 2, Adds = 4, Blends = 8, Layer = 16 };
    static uint8_t StateOf(const std::array<uint8_t, 0x148>& Material, const std::function<uint32_t(int K)>& Entry);

    // The technique set's name, the sort key and the state (State) of a material another zone defines
    static thread_local std::function<bool(const std::string& MaterialName, std::string& Techset, int& SortKey, uint8_t& State)> DetailsElsewhere;

    // A name-only material header (no image: another zone defines it, a map's techsets_<map> zone
    // or a common one) takes its texture slots from there: (semantic, image name) pairs, read by
    // the disk exporter. Unset, the header has no texture.
    static thread_local std::function<bool(const std::string& MaterialName, std::vector<std::pair<uint32_t, std::string>>& Images)> ImagesElsewhere;

    // The sounds one alias names (loaded, streamed, primed), each loaded sound once across calls;
    // its entries EntrySize apart (MW2 Campaign Remastered's 0x100, the file spec at 0x20 as here)
    static void AddAliasSounds(const MWRSoundAlias& Alias, const std::string& SoundName, std::set<uint64_t>& Unique, std::vector<CoDAsset_t*>& Out,
                               size_t EntrySize = sizeof(MWRSoundAliasEntry));
};