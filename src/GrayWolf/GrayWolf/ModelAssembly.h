#pragma once

// Models picked together written as one file too, as the viewport shows them together: the pieces placed on
// the body's skeleton (WraithModel::Join, the placement ModelPreview.cpp draws by), one import script, one
// .materials.json: <body>_ASSEMBLED_LOD0 in the body's folder, with what it is made of in its .parts.json.
// An export's (Keep, WriteForRun): in every format it writes. Files already exported (WriteFromFiles):
// from their Cast files, in Cast. Only models whose skeletons fit (SkeletonBind::Fits) are joined.

#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

class WraithModel;
namespace DiskGame { struct Context; struct Totals; }

namespace ModelAssembly
{
    inline constexpr const char* Suffix = "_ASSEMBLED";
    // More models picked than this are a batch, not a model in pieces: nothing is joined
    inline constexpr size_t AtMost = 32;

    struct Skeleton
    {
        std::string Name;                     // the model's, without its _LOD<n>
        std::vector<std::string> Bones;       // its root first
        std::vector<std::string> Holds;       // the models it is made of already (an assembled file's)
    };
    struct Group
    {
        size_t Body = 0;
        std::vector<size_t> Pieces;
    };
    // The bodies among Models with the pieces that hang from each; a piece that fits two bodies is nobody's:
    // nothing says whose it is
    std::vector<Group> Groups(const std::vector<Skeleton>& Models);

    // The models an export keeps to join them once it has written everything: each as its reader gives it, before
    // the files' units and axes
    struct Kept
    {
        explicit Kept(const DiskGame::Context& C);   // the picked models
        ~Kept();
        bool Wants(const std::string& Model) const;  // Model: its file's name, _LOD<n> or not
        void Add(const WraithModel& Model, const std::string& Folder);
        struct One
        {
            std::unique_ptr<WraithModel> Model;
            std::filesystem::path Folder;
            int Lod = 0;
        };
        std::map<std::string, One> Models;           // by name, lower case, its most detailed LOD
    private:
        std::set<std::string> Names;
        mutable std::mutex Lock;
    };
    // The kept models joined and written (Totals::Assembled), after the run's images and sidecars, before the
    // passes that read the sidecars (the split maps, each model's images/)
    void WriteForRun(DiskGame::Totals& T, Kept& K);

    // A model file's bones (a .cast), root first; empty when it is not one
    std::vector<std::string> BonesOf(const std::string& Path);
    struct Result
    {
        std::string File, Error;              // the .cast written; why none was
        std::string Body;
        std::vector<std::string> Pieces, Apart;
    };
    // What WriteFromFiles would join of these model files (File empty), nothing written
    Result Check(const std::vector<std::string>& Files);
    Result WriteFromFiles(const std::vector<std::string>& Files);

    // For self-test: what failed, "" when none
    std::string SelfTest(const std::filesystem::path& Scratch);
}
