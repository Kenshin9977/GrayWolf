#pragma once

// Black Ops 4's meshes another zone defines. An xmodel points to one xmodelmesh asset per LOD,
// and that asset may be a name-only header (its name hash, no surface, no mesh): the battery's
// heads in core_frontend, whose 8 LODs core_common defines. The game loads the common zones
// first; here the definitions are copied out of them and served beside the zone's image, so the
// readers find whole LODs.

#include "Bo4DiskExport.h"
#include "ByteView.h"

#include <cstdint>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

class Bo4Meshes
{
public:
    // whether the xmodelmesh at Pos is a name-only header
    static bool IsHeader(ByteView Zone, int64_t Pos);
    static uint64_t NameAt(ByteView Zone, int64_t Pos);

    // Copies the Wanted meshes Zone defines (its Assets with their links resolved), to be served
    // from Origin (the first call's is kept), and takes them out of Wanted
    void Take(ByteView Zone, const Bo4DiskExport::ZoneAssets& Assets, uint64_t Origin, std::set<uint64_t>& Wanted);
    // where a taken mesh is served, 0 when it was not taken
    uint64_t Find(uint64_t Name) const;
    // Serves them beside the current session's image (again for each new session)
    void Serve() const;

private:
    uint64_t Base = 0;
    std::vector<uint8_t> Bytes;
    std::vector<std::string> Strings;   // the blend shapes' names, from their own zone's string table
    std::unordered_map<uint64_t, uint64_t> Taken;
};
