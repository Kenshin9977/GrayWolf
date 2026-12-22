#pragma once

// The meshes of a Black Ops 4 or Cold War model that another zone defines. An xmodel points to one
// xmodelmesh asset per LOD, and that asset may be a name-only header (its name hash, no surface, no
// mesh): Black Ops 4's battery heads in core_frontend, whose 8 LODs core_common defines. The game
// loads the common zones first; here the definitions are copied out of them and served beside the
// zone's image, so the readers find whole LODs. A common zone is read once: every mesh it defines is
// kept in a book on disk (Cold War's core_common, 14 s to read, was read again for each map and each
// zone of its dependencies, even to find nothing there). The games differ by their structs' places
// (MeshLayout), their string tables and their common zones (User).

#include "ByteView.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Treyarch
{
    // Where the structs hold what is copied; -1 for what a game has not got
    struct MeshLayout
    {
        // xmodel: its LOD pointers, their count (a u16, or the low half of a u32)
        int64_t ModelLods = 0, ModelLodCount = 0;
        // xmodelmesh: its size, the surfaces pointer, their u8 count, a surface's size, the mesh info pointer
        int64_t LodSize = 0, Surfaces = 0, SurfaceCount = 0, SurfaceSize = 0, Info = 0;
        // the mesh info: its size, its vertex buffer and the buffer's u32 size (in the zone when bit 0
        // of the status, its first byte, is clear: MeshDecode::StreamedMesh)
        int64_t InfoSize = 0, Buffer = 0, BufferSize = 0;
        // its blend shapes: their count (the sum of one or two u32), the {u32 name string, u32 index}
        // pairs, a second list of 8 bytes each, a list of the names alone (not read: left out)
        int64_t ShapeCount = 0, ShapeCount2 = -1, Shapes = 0, ShapeData = -1, ShapeNames = -1;
    };

    class MeshesElsewhere
    {
    public:
        // The zone served, whose models need them
        struct User
        {
            ByteView Image;                                // as served, its pointers relocated
            uint64_t Origin = 0;                           // where it is served
            std::vector<int64_t> Models;                   // the xmodels to export
            const char* Profile = "";                      // the game's zonekit profile
            std::string BookDir;                           // where the common zones' books are kept
            bool DerefAssetPointers = false;               // ZonekitZone::DerefAssetPointers
            std::function<std::vector<std::string>()> CommonZones;                 // the fast files to look in, in turn
            std::function<std::vector<std::string>(ByteView)> StringTable;         // a zone's script strings by slot
            std::function<uint32_t(std::string)> Intern;                           // keeps a string for GameStringHandler, its index there
            std::function<void(uint64_t Field, uint64_t Address)> Poke;            // VirtualGameSession::Poke
            std::function<void()> ServeAgain;                                      // the zone served again, Serve included
            std::function<void(const std::string& Zone, const std::string& Why)> Fail;   // a common zone not read
        };

        explicit MeshesElsewhere(const MeshLayout& Layout) : L(Layout) {}

        // Copies the meshes U's models name and U does not define out of the common zones, each asked
        // only while a mesh is still wanted, and points the models' LODs at them. The
        // meshes asked, and those no common zone defined (not looked for again)
        std::pair<size_t, size_t> Load(const User& U);
        // Serves them beside the current session's image (again for each new session)
        void Serve() const;

    private:
        // whether the xmodelmesh at Pos is a name-only header
        bool IsHeader(ByteView Zone, int64_t Pos) const;
        // A mesh as a zone defines it, apart from it: what is copied, each piece 16-byte aligned
        struct Mesh
        {
            uint64_t Name = 0;
            std::vector<uint8_t> Bytes;
            // where the pieces are in Bytes, -1 for one it has not got
            int64_t Surfaces = -1, Info = -1, Lod = -1, Buffer = -1, Shapes = -1, ShapeData = -1;
            std::vector<std::string> ShapeNames;
        };
        using Strings = std::optional<std::vector<std::string>>;   // a zone's string table, once read
        // The xmodelmesh at Pos; false for a header, or one whose pieces the zone has not got
        bool Read(ByteView Zone, int64_t Pos, const std::unordered_map<int64_t, int64_t>& Links, const User& U, Strings& Names, Mesh& Out) const;
        // Takes the Wanted meshes of a common zone out of Wanted: from its book, else from the zone,
        // its book then written
        bool TakeFrom(const std::string& Ff, const User& U, std::set<uint64_t>& Wanted, std::string& Error);
        bool TakeFromBook(const std::string& Book, const User& U, std::set<uint64_t>& Wanted);
        // Keeps M beside the zone served
        void Keep(const Mesh& M, const User& U);

        MeshLayout L;
        uint64_t Base = 0;             // where they are served from: the first Load's, kept
        std::vector<uint8_t> Bytes;
        std::unordered_map<uint64_t, uint64_t> Taken;   // name hash -> where it is served
        std::set<uint64_t> Nowhere;
    };
}
