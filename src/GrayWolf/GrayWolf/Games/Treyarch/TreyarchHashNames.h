#pragma once

// Black Ops 4 and Cold War name an asset by the 60-bit FNV-1a of its lower-case name, written
// <prefix>_<hex> when no name index knows it. An install index built before a name was known keeps
// that form: HashedAliases gives it for IDiskGame::IndexAliases.

#include "DiskGame.h"
#include "ExportNaming.h"

#include <format>
#include <string>
#include <vector>

namespace Treyarch
{
    inline std::vector<std::string> HashedAliases(DiskGame::Kind K, const std::string& Name)
    {
        using DiskGame::Kind;
        const char* Prefix = K == Kind::Model ? "xmodel" : K == Kind::Anim ? "xanim" : K == Kind::Image ? "ximage"
                           : K == Kind::Material ? "xmaterial" : K == Kind::Fx ? "fx" : K == Kind::Script ? "script"
                           : K == Kind::Rawfile ? "rawfile" : K == Kind::Data ? "stringtable" : nullptr;
        if (Prefix == nullptr || Name.starts_with(std::string(Prefix) + "_")) return {};
        const uint64_t Hash = ExportNaming::Fnv1a(ExportNaming::Lower(Name)) & 0x0FFFFFFFFFFFFFFFull;
        return { std::format("{}_{:x}", Prefix, (unsigned long long)Hash) };
    }
}
