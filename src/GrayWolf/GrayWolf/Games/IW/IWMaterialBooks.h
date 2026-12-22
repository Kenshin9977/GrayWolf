#pragma once

#include "ByteView.h"
#include "DiskGame.h"
#include "Games/IW/IwMaterial64.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// What a name-only material header (",name", no image slot) stands for, in the Infinity Ward
// engine's titles: the game loads other zones first (the common zones, a level's techsets_ zone)
// that define the materials a level's, a weapon's or a transient zone's headers name. A book is
// one such zone's materials and their images (semantic hash, image name), read off its walk once
// and kept on disk keyed by the profile and the fast file's size and time.
namespace IWMaterialBooks
{
    using ImageList = std::vector<std::pair<uint32_t, std::string>>;
    // what else a layout may read of a material: its flipbook grid, its techset's name, its sort key
    struct Extra
    {
        uint8_t Rows = 0, Cols = 0;
        std::string Techset;
        int SortKey = -1;
        uint8_t State = 0;                  // Layout::State, or Whole's (IwMaterial::State), or RowState's
        uint32_t Surface = 0xffffffff;      // its surface flags (Layout::Surface), all ones: not read
        std::vector<uint8_t> Constants;     // its constants: {u32 semantic, 16 bytes} rows (Layout::Constants), or Whole's MaterialConstantDefs
    };
    // a zone's book, kept on disk and read in place (IWMaterialBooks.cpp)
    class Book;

    // Where a game's Material keeps its images: a u8 count and a table of {u32 semantic, pad,
    // image*} slots; and where its GfxImage keeps its name.
    struct Layout
    {
        const char* Profile = nullptr;
        int64_t ImageCount = 0, Images = 0, SlotSize = 0x10, SlotImage = 8;
        int64_t ImageName = 0;
        // Only a material with image slots is booked, named without its ',' (otherwise every
        // material named in place is, with or without slots, and a ",name" header never)
        bool WithSlotsOnly = false;
        bool Hashed = false;   // (below)
        // its u8 atlas row and column counts, its techset pointer (the name at 0; a hashed title's
        // hash) and its u8 sort key (-1: not read).
        int64_t AtlasRows = -1, AtlasCols = -1, Techset = -1, SortKey = -1;
        // where the title's Material keeps its technique set, sort key, state and constants, all booked then
        // (Techset and SortKey not read); null: none
        const IwMaterial::Layout* Whole = nullptr;
        // with a sort key: what else the title reads of a material's bytes (its state, a set of its own
        // flags), given them and the word at StateWord of its state table's entry k, StateSize bytes each
        // (States: the table's pointer); null: none
        uint8_t (*State)(const std::array<uint8_t, 0x148>& Material, const std::function<uint32_t(int K)>& Entry) = nullptr;
        int64_t States = -1, StateSize = 0, StateWord = 0;
        // its surface flags (u32) and its constants, records {u32 semantic, 16 bytes} (their count a u8): a book with
        // them keeps both (Constants < 0: not read)
        int64_t Surface = -1, ConstantCount = -1, Constants = -1;
        bool WithConstants() const { return Constants >= 0; }
        // A book of its own, of one text a material (Extra::Techset) read by Note from the zone, its material at Pos
        // and where a pointer field leads: by the material's name without its folder, no images; "" not kept (not a
        // hashed title's). Kept beside the others
        using Reader = std::string (*)(const ByteView& Zone, int64_t Pos, const std::function<int64_t(int64_t Field)>& At);
        Reader Note = nullptr;
        const char* NoteKey = "";   // what its file's name says of it: another when Note reads otherwise
        bool WithAtlas() const { return AtlasRows >= 0 && AtlasCols >= 0; }
        bool WithExtras() const { return WithAtlas() || Whole != nullptr || (Hashed && SortKey >= 0); }
        // A hashed title's (Modern Warfare III, Black Ops 7): a material and its images named by the
        // name hash at their 0 (under HashMask; the book keeps it in hex; all ones: no image), its
        // slots {u8 semantic, u8 image} at the pointer at Slots (count u8 ImageCount) picking from
        // the image pointers at Images (count u8 TableCount); an image pointer the zone leaves
        // unresolved is the image's hash. A material without slots is not booked. Slots < 0: its
        // images are SlotSize-byte records {u32 semantic, image* SlotImage} at Images instead
        // (Modern Warfare III's campaign build).
        uint64_t HashMask = ~0ull;
        int64_t Slots = -1, TableCount = -1;
        // such a title's Extra::State, given the word at RowAt of its constant of semantic RowSemantic (null: none): with
        // RowSlots, {u8 semantic, u8 row} slots at the pointer there (count u8 RowCount) picking from 16-byte rows at the
        // pointer at Rows; without, records {u32 semantic, 16 bytes} at Rows (count u8 RowCount)
        uint8_t (*RowState)(uint32_t Word) = nullptr;
        int64_t RowSlots = -1, RowCount = 0, Rows = 0, RowAt = 0;
        uint32_t RowSemantic = 0;
    };

    // The fast file's book, nullptr when it does not read. CacheDir keeps the books across runs.
    std::shared_ptr<const Book> ZoneBook(const std::filesystem::path& FastFile, const std::string& CacheDir, const Layout& L);

    // The fast files in Dir whose names match Pattern (case ignored), patch_ zones first: a
    // material the patch redefines is the patch's
    std::vector<std::filesystem::path> ZonesMatching(const std::filesystem::path& Dir, const std::string& Pattern);

    // The folder of a zone's install: its own, or one up for a localized zone (french/fra_*.ff),
    // the one holding Marker
    std::filesystem::path InstallDir(const std::string& FastFile, const char* Marker);

    // A zone's material headers looked up in the books Zones lists, in that order, the books
    // read on the first header met
    class Lookup
    {
    public:
        using ZoneList = std::function<std::vector<std::filesystem::path>()>;
        Lookup(Layout L, std::string CacheDir, ZoneList Zones);

        bool Find(const std::string& Name, ImageList& Out);
        // the material's atlas grid, techset and sort key, false when no book has them (Layout::WithExtras)
        bool Details(const std::string& Name, Extra& Out);
        // what the 64-bit readers read of it (Layout::Whole)
        bool Whole(const std::string& Name, IwMaterial::Details& Out);
        // How many headers a book filled (Filled) and how many none did (Unfilled)
        void Measure(DiskGame::Totals& T, const char* Filled, const char* Unfilled) const;

    private:
        Layout L;
        std::string CacheDir;
        ZoneList Zones;
        bool Read = false;
        std::vector<std::shared_ptr<const Book>> Books;
        std::set<std::string> Booked, NotBooked;
        void Open();
    };

    // An effect's JSON (the fx kind's) given what its name-only materials lack: each object naming
    // a "material" the books know gains its "atlas" grid and "techset" when it has none. KeyOf: what
    // the books name a material by when it is not its name (a hashed title's: its hash), "" for none;
    // such a title's techset, a hash too, is left out
    void AddEffectDetails(std::string& Json, Lookup& Books, const std::function<std::string(const std::string& Material)>& KeyOf = {});
}
