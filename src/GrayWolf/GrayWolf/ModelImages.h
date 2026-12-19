#pragma once

// Each exported model's textures in its own folder (the model_images setting): models/<model>/images/
// holds the files its materials read, as NTFS hard links to the image kind's shared images/ files
// (no disk space; a plain copy where a link cannot be made). The model files and the
// <model>.materials.json then name images/<file>, beside the model: the folder is whole when moved
// or zipped, and Blender finds the textures there. The links are made once the run has written
// every image (the ones another zone defines, pulled last, included), from the sidecars.
// model_images=material: images/<material>/<file>, each a link to images/<file>. Layout and
// listings: doc/export-formats.md.

#include <filesystem>
#include <string>
#include <vector>

namespace DiskGame { struct Context; struct Totals; }
namespace Materials { struct Sidecar; }

namespace ModelImages
{
    // model_images on or material for this run (each model's own images/ folder)
    bool On(const DiskGame::Context& C);
    // model_images=material: below a model's images/, a folder per material
    bool PerMaterial(const DiskGame::Context& C);
    // exportimgnames on (this run's value): each model folder's <material>_images.txt
    bool Lists();
    // How a model file in models/<model>/ names the folder of its textures (doubled backslashes, as
    // ExportWriters::ModelTextures::Relative): images\\ with model_images on or material, else
    // ..\\..\\images\\. With material, each material's below it (MaterialRelative).
    std::string Relative(const DiskGame::Context& C);
    // The folder one material's textures are named in: Relative + MaterialFolder(Material) + \\
    // when PerMaterial, else Relative
    std::string MaterialRelative(const std::string& Relative, bool PerMaterial, const std::string& Material);
    // A material's folder name below images/ (and its listing's): without its ',' prefix and folder
    // part (",mc/mtl_x" is mtl_x), '@' as '_', a file name Windows takes; over 64 characters, cut
    // and made unique by its hash
    std::string MaterialFolder(const std::string& Material);

    // A model sidecar's paths into its own images/ folder named as the shared files they link to
    // (../../images/...; images/<material>/<file> as ../../images/<file>): what a pass that writes
    // beside the images reads (MaterialGdt, MaterialSplit), so it works on the shared files once.
    // File: the sidecar's; one that is not a model's (models/<model>/) is left as it is.
    void ToShared(Materials::Sidecar& S, const std::filesystem::path& File);

    // A model's files at ModelFileBase (<dir>/<model>, no extension) written or found up to date:
    // its folder is one LinkForRun links (any thread)
    void Note(const std::string& ModelFileBase);
    // The folders noted below the run's models/ (another export's, a preview's, stay noted); Forget:
    // taken off the list
    std::vector<std::filesystem::path> RunFolders(const DiskGame::Context& C, bool Forget);

    // Every model sidecar in the folders of the run's models (Note, not the whole models/ folder).
    // On: each image it names in its images/ folder a hard link to the shared file (split_maps:
    // the split files too), else a copy; a stale one made again, one no sidecar names removed (and
    // a folder left empty). Counters model_images_* (linked, relinked, kept, copied, missing,
    // failed, pruned). Lists: each material's <folder>/<MaterialFolder>_images.txt, written when it
    // changed, one no sidecar gives removed; counters model_image_lists_* (written, kept, pruned).
    void LinkForRun(const DiskGame::Context& C, DiskGame::Totals& T);
}
