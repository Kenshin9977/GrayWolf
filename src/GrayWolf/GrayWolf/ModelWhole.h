#pragma once

// A character exported in pieces as the Library shows it: the body's row shows the whole character when
// its export wrote one (<body>_COMPLETE_LOD0 beside it, ZonekitZone::ExportComplete), a piece says whose
// it is, and one model is drawn once however many files of it are listed (a preview and an export, a
// Cast and an SEModel, several LODs).

#include <string>
#include <vector>

namespace ModelWhole
{
    inline constexpr const char* Suffix = "_COMPLETE";

    // A model file's name without its "_LOD<n>"
    std::string Bare(const std::string& Name);
    // The whole character's file beside the body's (Path, its name Name), in the same format; "" when none
    // (a whole character's own file has none)
    std::string FileOf(const std::string& Path, const std::string& Name);

    // What a whole character is made of, its .parts.json
    struct Parts
    {
        std::string Model;                          // the body
        std::vector<std::string> Pieces, Missing;   // joined to it; named by the game but in no zone read
    };
    Parts Read(const std::string& WholeFile);

    struct File
    {
        std::string Path, Name, Root;
        int Row = -1;
    };
    // Files, one per model (Bare, whatever the case): the one Shown is, else one under its folder, else the first
    std::vector<File> OnePerModel(const std::vector<File>& Files, const File& Shown);

    // What a model file's name says of a model shown alone: a character's part (its armour, its head), a
    // body without its head; "" when nothing
    std::string Hint(const std::string& Name);

    // For self-test: what failed, "" when none
    std::string SelfTest();
}
