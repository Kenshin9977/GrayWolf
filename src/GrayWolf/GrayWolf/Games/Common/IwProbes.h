#pragma once

// A map's reflection probes as the Infinity Ward engine keeps them in Black Ops 7 (and Modern Warfare 4, whose tables
// hold the same record: not checked): the places in the world, the boxes and the images in its transient zones' draw data.
// Facts and their proof: graywolf-tools docs/games/BO7/maps.md, "Reflection probes".

#include "MapLook.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace IwProbes
{
    // Where a title keeps them. World: a structure in GfxWorld, its probes' pointer 8 and u32 count 0x40, a probe's
    // record ProbeSize bytes (two name hashes 0, 8, the place 0x10, the angles 0x1c)
    struct Layout
    {
        int64_t World = 0x5ab8;
        int64_t Zone = 0xa8;          // a transient zone's record of its own (a pointer)
        uint32_t ProbeSize = 52, RecordSize = 1548, ImageSize = 0x20, ImageFormat = 0x32;   // (that format: BC6H, unsigned)
    };

    // The bytes at an address (N of them), nullptr outside; an object of the install's packages, nullptr when absent
    using Locate = std::function<const uint8_t*(uint64_t Address, uint64_t N)>;
    using Object = std::function<std::unique_ptr<uint8_t[]>(uint64_t Key, uint32_t& Size)>;

    // The probes of World (GfxWorld's address) into Out.Probes, with the boxes and images Zones (the addresses of
    // each transient zone's record) give them; an image is read when it is written (ReflectionProbe::Load)
    void Read(Maps::Look& Out, const Layout& L, uint64_t World, const std::vector<uint64_t>& Zones, const Locate& At, const Object& Get,
              std::map<std::string, size_t>& Counters);
}
