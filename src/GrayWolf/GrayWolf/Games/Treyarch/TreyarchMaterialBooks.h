#pragma once

// The materials of a Black Ops 4 or Cold War zone that another zone defines: the zone holds a
// name-only header (its name hash, no image, no technique set, no constants). The game loads the
// common zones first, which define them. Each common zone's materials are read once into a book,
// kept on disk; the readers fill a header from them. The games differ by their structs' places
// (MaterialLayout) and their common zones.

#include "ByteView.h"
#include "DiskGame.h"
#include "FastFile.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Treyarch
{
    // A common zone read whole: its bytes, where its assets of one type are (those it holds the bytes
    // of, and all of them), its pointers resolved
    struct CommonZone
    {
        ZoneBytes Bytes;
        std::vector<int64_t> Assets, Held;
        std::vector<std::pair<int64_t, int64_t>> Links;
    };
    // Reads Ff (with its update patch) by Profile's tables, its assets of any of Types. CheckMemory:
    // refused, with why, when the free memory does not hold it
    bool ReadCommonZone(const std::string& Ff, const char* Profile, const std::set<std::string>& Types, bool DerefAssetPointers, bool CheckMemory,
                        CommonZone& Out, std::string& Error);

    // The file a book of Ff (with its update patch) read by Profile's tables is kept in: in BookDir, made
    // when missing; Kind is its version and extension (".v5.book"). "" when the profile does not load
    std::string BookFile(const std::string& Ff, const char* Profile, const std::string& BookDir, const char* Kind, std::string& Error);

    // What a defining zone gives a header: its images (name hash, semantic hash) in slot order, its
    // technique set's name hash, its constant blob, its instance data (Cold War), whether it is never
    // drawn, whether it lies on other surfaces
    struct MaterialElsewhere
    {
        std::vector<std::pair<uint64_t, uint32_t>> Images;
        uint64_t Techset = 0;
        std::vector<uint8_t> Constants, Instance;
        bool NoDraw = false, LiesOnOthers = false;
    };
    using MaterialBook = std::unordered_map<uint64_t, MaterialElsewhere>;   // by the material's name hash

    // The draw region of what the gbuffer blends over what lies below: every material of the zones read whose gbuffer
    // pass blends, multiplies or writes no colour, and none other (0 the gbuffer's opaque, 16 to 21 drawn forward:
    // glass, water, glows, sky; 29 never drawn). 20,844 materials of zm_red, mp_frenetic, mp_jungle2 (Black Ops 4),
    // zm_silver, mp_sm_central, mp_sm_market and mp_sm_vault (Cold War) against their technique sets' render states
    constexpr uint8_t DecalRegion = 1;

    // Where the material struct holds what a book keeps
    struct MaterialLayout
    {
        const char* Profile = "";
        bool DerefAssetPointers = false;                             // ZonekitZone::DerefAssetPointers
        int64_t Techset = 0, Images = 0, ImageCount = 0;             // pointers, and a u8 count
        int64_t ConstantsSize = 0, Constants = 0;                    // u64, pointer
        int64_t GameFlags = 0;                                       // u32 (GameReaders::NoDrawGameFlags)
        int64_t DrawRegion = 0;                                      // u8 (DecalRegion)
        // a pointer to {the instance data's pointer 0, its u32 count of dwords InstanceDwords}; 0: none
        int64_t Instance = 0, InstanceDwords = 0x10;
        // the tables' other name of a material: one held inside a model's list of them
        std::string InlineType;
        int64_t ImageStride = 0, ImageSemantic = 8, ImageHash = 0;   // an image record {image pointer 0, semantic}; the image's name hash
    };

    // Ff's book: from this process, else from its file in BookDir, else read off the zone and kept
    // there. Null when the zone cannot be read. CheckMemory, Error: ReadCommonZone's
    std::shared_ptr<const MaterialBook> BookOf(const MaterialLayout& L, const std::string& Ff, const std::string& BookDir,
                                               bool CheckMemory, std::string& Error);

    // A zone's headers looked up in the books of its common zones, in turn
    class MaterialsElsewhere
    {
    public:
        // Next: the next common zone's book, null when there is none left (called while a header is
        // not found in those before)
        using NextBook = std::function<std::shared_ptr<const MaterialBook>()>;
        explicit MaterialsElsewhere(std::vector<std::shared_ptr<const MaterialBook>> Books, NextBook Next = nullptr)
            : Books(std::move(Books)), Next(std::move(Next)) {}

        bool Find(uint64_t Material, MaterialElsewhere& Out);
        // the run's report: how many distinct headers a book filled, how many none did, and which (Name: a
        // hash's name, "" when unknown)
        void Measure(DiskGame::Totals& T, const std::string& Zone, const std::function<std::string(uint64_t)>& Name) const;

    private:
        std::vector<std::shared_ptr<const MaterialBook>> Books;
        NextBook Next;
        std::set<uint64_t> Booked, NotBooked;
    };
}
