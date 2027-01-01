#pragma once

// One asset the live readers read (the game being read: CoDAssets::Game, its memory a zone served
// by VirtualGameSession), or a model or animation a reader built itself, written in the formats
// the settings ask for. ExportWriters guards these calls for the disk exporters; the file mode
// (PackageFileMode.h) writes its images and sounds through them too.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "CoDAssetType.h"

class WraithAnim;
class WraithModel;
namespace ModelAssembly { struct Kept; }
namespace Materials { struct Sidecar; struct Source; class ICamo; }   // MaterialDescription.h, CamoDescription.h

enum class ExportGameResult
{
    Success,
    Placeholder,
    UnknownError
};

namespace LiveExport
{
    // The model as the game's reader reads it, nullptr when it does not
    std::unique_ptr<XModel_t> ReadModel(const CoDModel_t* Model);

    // A model into ExportPath. TakeImages, when given, receives each texture (it may rename it;
    // false drops it) instead of it being written to ImagesPath (flat, each once), and the model
    // names them in ImageRelativePath; MaterialFolders: each material's below its own folder there
    // (ModelImages::MaterialRelative, model_images=material).
    // FillMaterials, when given, receives each material the reader read without an image (a name-only
    // header another zone defines whole) before its textures are taken, to give it that one's.
    // Camo, when given: the model wears it (its largest LOD's sidecar says what it looks like, its
    // materials' textures beside the model's, the mesh with its second UV set).
    using ImageTaker = std::function<bool(XImage_t& Image)>;
    using MaterialFiller = std::function<void(XMaterial_t& Material)>;
    ExportGameResult ExportModel(const CoDModel_t* Model, const std::string& ExportPath, const std::string& ImagesPath,
                                 const std::string& ImageRelativePath, const std::string& ImageExtension,
                                 const ImageTaker* TakeImages = nullptr, const MaterialFiller* FillMaterials = nullptr,
                                 bool MaterialFolders = false, const Materials::ICamo* Camo = nullptr);
    // A material as its game's reader gives it, for the adapter that describes it
    Materials::Source SourceOf(const XMaterial_t& Material);
    // A composite model (WWII's: a list of part models; a character's body and head) as one model,
    // <Name>_LOD0: each part's largest LOD in place, the bones of the same name joined (WraithModel::Join);
    // RebindFrom: the parts from this index on (a head, a boss's armour plates) are bound in their own
    // space, each moved onto the joined bind pose; Tags: by part, the bone it hangs from by its root
    // ("": its own bones' names say), a part whose bone is not there left out;
    // PartsRead: how many parts were read and placed. Placeholder when the pieces of a body (RebindFrom 1)
    // hold no mesh: nothing written
    ExportGameResult ExportCompositeModel(const std::string& Name, const std::vector<CoDModel_t>& Parts, const std::string& ExportPath,
                                          const std::string& ImagesPath, const std::string& ImageRelativePath,
                                          const std::string& ImageExtension, const ImageTaker* TakeImages, size_t* PartsRead,
                                          const MaterialFiller* FillMaterials = nullptr, size_t RebindFrom = SIZE_MAX, bool MaterialFolders = false,
                                          const std::vector<std::string>& Tags = {});
    // The name of a material image's semantic hash (Greyhound's table), nullptr when unknown
    const char* SemanticName(uint32_t Semantic);
    ExportGameResult ExportAnim(const CoDAnim_t* Anim, const std::string& ExportPath);
    ExportGameResult ExportSound(const CoDSound_t* Sound, const std::string& ExportPath, const std::string& SoundExtension);
    ExportGameResult ExportImage(const CoDImage_t* Image, const std::string& ExportPath, const std::string& ImageExtension);

    // An animation or a model a reader built itself (from files, not game memory), written exactly
    // as the live exports write theirs. A model's materials are described by its reader
    // (Materials::Sidecar, its .materials.json and the .cast slots).
    ExportGameResult ExportWraithAnim(WraithAnim& Anim, const std::string& ExportPath);
    ExportGameResult ExportWraithModel(std::unique_ptr<WraithModel>& Model, const std::string& ExportPath,
                                       const Materials::Sidecar* Sidecar);

    // While set, each model it Wants is given to it as it is written, and written even where its files are there
    // (ModelAssembly.h). The process's, not the thread's: the files are written on a pool
    void KeepModels(ModelAssembly::Kept* Kept);

    // Forgets the textures written so far, so the next one is written again (a new export run)
    void ForgetWrittenImages();

    // Where ExportModel's files go on this thread while one is installed (ExportWriters::ModelFilesOnPool):
    // each model (a LOD) as a job writing its files and its sidecar, handed over with the model and
    // all it needs (the model is the job's own; Key: its files' path without extension, two jobs
    // of one Key never run at once). The read and the translation stay on this thread (the live
    // readers' state is the process's); none installed: written now.
    using ModelFileJobs = std::function<void(const std::string& Key, std::function<void()> Job)>;
    // installs Jobs (nullptr: none), returns the one it replaces
    const ModelFileJobs* WriteModelFilesWith(const ModelFileJobs* Jobs);
}
