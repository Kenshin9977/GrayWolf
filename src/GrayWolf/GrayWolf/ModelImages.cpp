#include "stdafx.h"

#include "ModelImages.h"

#include "DiskGame.h"
#include "ExportNaming.h"     // Lower
#include "ExportWriters.h"    // MakeDirs
#include "LiveExport.h"       // SemanticName
#include "CamoDescription.h"
#include "MaterialDescription.h"
#include "MaterialSplit.h"
#include "SettingsManager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <format>
#include <functional>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace ModelImages
{
namespace
{
    // a model's own folder, as its files name it, and the shared one from there (sidecar paths)
    constexpr const char* Own = "images/";
    constexpr const char* Shared = "../../images/";

    std::string Generic(std::string P)
    {
        std::replace(P.begin(), P.end(), '\\', '/');
        return P;
    }
    // the part of a sidecar path below the model's own images/ folder; empty when it names another
    std::string BelowOwn(const std::string& Path)
    {
        const std::string P = Generic(Path);
        const size_t N = std::char_traits<char>::length(Own);
        // (never a path that climbs out of it: a link is made, and a stray removed, below images/ only)
        if (P.size() <= N || ExportNaming::Lower(P.substr(0, N)) != Own || ("/" + P + "/").find("/../") != std::string::npos) return std::string();
        return P.substr(N);
    }
    // Rest (below images/) as the shared file's path below images/: without its material's folder
    // when it starts with it (model_images=material; a sidecar of the other layouts never does)
    std::string SharedRest(const std::string& Rest, const std::string& Folder)
    {
        const size_t N = Folder.size();
        if (Rest.size() > N + 1 && Rest[N] == '/' && ExportNaming::Lower(Rest.substr(0, N)) == ExportNaming::Lower(Folder)) return Rest.substr(N + 1);
        return Rest;
    }

    // What the file system says a file is: the same file under two names shares Volume and Index
    struct FileId
    {
        bool Exists = false;
        DWORD Volume = 0, Links = 0;
        uint64_t Index = 0, Size = 0;
        FILETIME Written{};
        bool Same(const FileId& O) const { return Exists && O.Exists && Volume == O.Volume && Index == O.Index; }
        bool SameContentAs(const FileId& O) const
        {
            return Exists && O.Exists && Size == O.Size && CompareFileTime(&Written, &O.Written) == 0;
        }
    };
    FileId IdOf(const fs::path& P)
    {
        FileId Id;
        const HANDLE H = CreateFileW(P.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (H == INVALID_HANDLE_VALUE) return Id;
        BY_HANDLE_FILE_INFORMATION I{};
        if (GetFileInformationByHandle(H, &I) && !(I.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            Id.Exists = true;
            Id.Volume = I.dwVolumeSerialNumber;
            Id.Links = I.nNumberOfLinks;
            Id.Index = ((uint64_t)I.nFileIndexHigh << 32) | I.nFileIndexLow;
            Id.Size = ((uint64_t)I.nFileSizeHigh << 32) | I.nFileSizeLow;
            Id.Written = I.ftLastWriteTime;
        }
        CloseHandle(H);
        return Id;
    }
    bool Remove(const fs::path& P)
    {
        if (DeleteFileW(P.c_str())) return true;
        // a read-only copy (a texture copied from a read-only source keeps the attribute)
        SetFileAttributesW(P.c_str(), FILE_ATTRIBUTE_NORMAL);
        return DeleteFileW(P.c_str()) != 0;
    }

    struct Counts
    {
        std::atomic<size_t> Linked{ 0 }, Relinked{ 0 }, Kept{ 0 }, Copied{ 0 }, Missing{ 0 }, Failed{ 0 }, Pruned{ 0 }, Unread{ 0 };
        std::atomic<size_t> ListsWritten{ 0 }, ListsKept{ 0 }, ListsPruned{ 0 };
    };

    // The shared files' ids, asked once per run (most textures are read by many models)
    class Sources
    {
    public:
        FileId Of(const fs::path& P)
        {
            const std::wstring Key = P.native();
            {
                std::lock_guard<std::mutex> G(Lock);
                if (const auto It = Known.find(Key); It != Known.end()) return It->second;
            }
            const FileId Id = IdOf(P);
            std::lock_guard<std::mutex> G(Lock);
            return Known.emplace(Key, Id).first->second;
        }

    private:
        std::mutex Lock;
        std::unordered_map<std::wstring, FileId> Known;
    };

    // Target the shared file Source: kept when it already is (or is a copy of its current content)
    void Place(const fs::path& Target, const fs::path& Source, Sources& Known, Counts& N)
    {
        const FileId From = Known.Of(Source);
        if (!From.Exists)
        {
            N.Missing++;
            return;
        }
        const FileId To = IdOf(Target);
        bool Stale = false;
        if (To.Exists)
        {
            if (To.Same(From) || (To.Links == 1 && To.SameContentAs(From)))
            {
                N.Kept++;
                return;
            }
            // a link to a file the shared name no longer is (replaced since: deleted and written
            // again, or made a link to another copy), or an old copy: its name freed first, so the
            // file it was (another model's link may share it) is never written through
            if (!Remove(Target))
            {
                N.Failed++;
                return;
            }
            Stale = true;
        }
        else
            ExportWriters::MakeDirs(Target.parent_path());
        if (CreateHardLinkW(Target.c_str(), Source.c_str(), nullptr))
        {
            N.Linked++;
            if (Stale) N.Relinked++;
            return;
        }
        // another volume, FAT/exFAT, NTFS's 1023 links of one file: a copy (its write time kept)
        if (CopyFileW(Source.c_str(), Target.c_str(), FALSE)) N.Copied++;
        else N.Failed++;
    }

    // A sidecar's material as written (MaterialDescription.cpp's SidecarText): its name, its
    // "sources" (ReadSidecar leaves them out) and the role each map's path is read as
    struct RawMaterial
    {
        std::string Name;
        std::vector<std::pair<std::string, uint32_t>> Sources;   // path, semantic hash
        std::map<std::string, std::string> Roles;                // lower-case generic path -> its first role
    };
    std::vector<RawMaterial> RawMaterials(const fs::path& File)
    {
        std::vector<RawMaterial> Out;
        std::ifstream In(File, std::ios::binary);
        try
        {
            const nlohmann::json Root = nlohmann::json::parse(In);
            for (const auto& M : Root.value("materials", nlohmann::json::array()))
            {
                if (!M.is_object()) continue;
                RawMaterial R;
                R.Name = M.value("name", std::string());
                for (const auto& [Key, V] : M.items())
                    if (V.is_object() && V.contains("path") && V["path"].is_string())
                        R.Roles.emplace(ExportNaming::Lower(Generic(V["path"].get<std::string>())), Key);
                for (const auto& I : M.value("sources", nlohmann::json::array()))
                    if (I.is_object() && I.contains("path") && I["path"].is_string())
                    {
                        uint32_t Semantic = 0;
                        if (I.contains("semantic") && I["semantic"].is_string())
                            Semantic = (uint32_t)std::strtoul(I["semantic"].get<std::string>().c_str(), nullptr, 16);
                        R.Sources.emplace_back(I["path"].get<std::string>(), Semantic);
                    }
                Out.push_back(std::move(R));
            }
        }
        catch (const std::exception&) {}
        return Out;
    }

    // One CSV field: quoted when it holds a comma, a quote or a line break
    std::string CsvField(const std::string& S)
    {
        if (S.find_first_of(",\"\r\n") == std::string::npos) return S;
        std::string Q = "\"";
        for (char C : S) Q += C == '"' ? std::string("\"\"") : std::string(1, C);
        return Q + "\"";
    }
    // Greyhound's <material>_images.txt: "semantic,image_name", a line per image
    std::string ListingText(const RawMaterial& M)
    {
        std::string Text = "semantic,image_name\n";
        for (const auto& [Path, Semantic] : M.Sources)
        {
            std::string Name;
            if (const char* Known = Semantic != 0 ? LiveExport::SemanticName(Semantic) : nullptr) Name = Known;
            else if (const auto It = M.Roles.find(ExportNaming::Lower(Generic(Path))); It != M.Roles.end()) Name = It->second;
            else Name = std::format("unk_semantic_0x{:X}", Semantic);
            Text += CsvField(Name) + "," + CsvField(Path) + "\n";
        }
        return Text;
    }
    bool Holds(const fs::path& File, const std::string& Text)
    {
        std::ifstream In(File, std::ios::binary);
        if (!In) return false;
        const std::string Was((std::istreambuf_iterator<char>(In)), std::istreambuf_iterator<char>());
        return Was == Text;
    }
    bool EndsWith(const std::string& S, const char* Tail)
    {
        const size_t N = std::char_traits<char>::length(Tail);
        return S.size() >= N && ExportNaming::Lower(S.substr(S.size() - N)) == Tail;
    }

    // One model folder's listings (Lists): one per material its sidecars name, the first sidecar's
    // where two give the same one; a listing none gives any more removed, unless one was unread
    void WriteListings(const fs::path& Dir, const std::vector<std::vector<RawMaterial>>& Sides, bool Unread, Counts& N)
    {
        std::map<std::string, std::pair<fs::path, std::string>> Lists;   // lower-case file name -> file, text
        for (const auto& Side : Sides)
            for (const RawMaterial& M : Side)
            {
                const std::string File = MaterialFolder(M.Name) + "_images.txt";
                Lists.try_emplace(ExportNaming::Lower(File), Dir / File, ListingText(M));
            }
        for (const auto& [Key, List] : Lists)
        {
            if (Holds(List.first, List.second))
            {
                N.ListsKept++;
                continue;
            }
            std::ofstream Out(List.first, std::ios::binary | std::ios::trunc);
            Out << List.second;
            if (Out) N.ListsWritten++;
        }
        if (Unread) return;
        std::error_code Ec;
        std::vector<fs::path> Stale;
        for (fs::directory_iterator It(Dir, Ec), End; !Ec && It != End; It.increment(Ec))
        {
            const std::string Name = It->path().filename().string();
            if (It->is_regular_file(Ec) && EndsWith(Name, "_images.txt") && !Lists.count(ExportNaming::Lower(Name))) Stale.push_back(It->path());
        }
        for (const fs::path& P : Stale)
            if (Remove(P)) N.ListsPruned++;
    }

    // Every path of one material (its maps, its sources) below the model's own images/, with the path
    // below images/ of the shared file it links to (SharedRest)
    void OwnPaths(Materials::Description& D, Materials::Source* Src, const std::function<void(std::string& Path, const std::string& Rest, const std::string& Shared)>& F)
    {
        const std::string Folder = MaterialFolder(D.Name);
        const auto Visit = [&](std::string& Path) {
            if (const std::string Rest = BelowOwn(Path); !Rest.empty()) F(Path, Rest, SharedRest(Rest, Folder));
        };
        Materials::ForEachPath(D, Visit);
        if (Src != nullptr)
            for (Materials::Source::Image& I : Src->Images)
                if (!I.Path.empty()) Visit(I.Path);
    }

    // One model folder: (Link) its sidecars' images placed, the files of its images/ no sidecar names
    // removed; (Lists) its materials' listings
    void Folder(const fs::path& Dir, const std::vector<fs::path>& Sidecars, bool Link, bool Lists, bool Split, const std::string& SplitExt,
                Sources& Known, Counts& N)
    {
        // lower-case path below images/ -> (that path as the sidecar names it, the shared file's below images/)
        std::map<std::string, std::pair<std::string, std::string>> Wanted;
        std::map<std::string, std::pair<std::string, std::string>> Optional;   // sources and split files: placed when there
        std::vector<std::vector<RawMaterial>> Raw;
        bool Unread = false;
        for (const fs::path& S : Sidecars)
        {
            Materials::Sidecar Side;
            if (!Materials::ReadSidecar(S.string(), Side))
            {
                N.Unread++;
                Unread = true;
                continue;
            }
            std::vector<RawMaterial> Mats = RawMaterials(S);
            if (Link)
            {
                for (Materials::Description& D : Side.Materials)
                    OwnPaths(D, nullptr, [&](std::string&, const std::string& Rest, const std::string& Shared) {
                        Wanted.emplace(ExportNaming::Lower(Rest), std::make_pair(Rest, Shared));
                    });
                // the maps of the camo it wears, its mask being the base material's
                for (const Materials::CamoMaterial& M : Side.Camo ? Side.Camo->Materials : std::vector<Materials::CamoMaterial>())
                {
                    Materials::CamoSet One;
                    One.Materials = { M };
                    const std::string Folders[2] = { MaterialFolder(M.Material), MaterialFolder(M.Base) };
                    Materials::ForEachPath(One, [&](std::string& Path) {
                        const std::string Rest = BelowOwn(Path);
                        if (!Rest.empty()) Wanted.emplace(ExportNaming::Lower(Rest), std::make_pair(Rest, SharedRest(SharedRest(Rest, Folders[0]), Folders[1])));
                    });
                }
                // the material's other images (its "sources": a texture no role reads, an engine
                // built-in no zone writes): placed when there
                for (const RawMaterial& M : Mats)
                {
                    const std::string Folder = MaterialFolder(M.Name);
                    for (const auto& [Path, Semantic] : M.Sources)
                        if (const std::string Rest = BelowOwn(Path); !Rest.empty())
                            Optional.emplace(ExportNaming::Lower(Rest), std::make_pair(Rest, SharedRest(Rest, Folder)));
                }
                // Path's split file Suffix, placed when there
                const auto SplitFile = [&](const std::string& Path, const std::string& Suffix) {
                    const std::string Rest = BelowOwn(Path);
                    const auto Of = Wanted.find(ExportNaming::Lower(Rest));
                    if (Rest.empty() || Of == Wanted.end()) return;
                    const fs::path R(Rest), Sh(Of->second.second);
                    const std::string Out = (R.parent_path() / (R.stem().string() + Suffix + SplitExt)).generic_string();
                    const std::string SharedOut = (Sh.parent_path() / (Sh.stem().string() + Suffix + SplitExt)).generic_string();
                    Optional.emplace(ExportNaming::Lower(Out), std::make_pair(Out, SharedOut));
                };
                if (Split)
                {
                    for (const auto& [Path, Outputs] : MaterialSplit::Plan(Side.Materials))
                        for (const MaterialSplit::Output& O : Outputs) SplitFile(Path, O.Suffix);
                    // a colour that held no metalness after all: the black one its .cast names
                    for (const Materials::Description& D : Side.Materials)
                        if (D.Metalness.Empty() && !D.Albedo.Empty()) SplitFile(D.Albedo.Path, "_metalness");
                }
            }
            if (Lists) Raw.push_back(std::move(Mats));
        }
        if (Lists) WriteListings(Dir, Raw, Unread, N);
        if (!Link) return;
        const fs::path Images = Dir / "images";
        const fs::path SharedDir = (Dir / fs::path(Shared)).lexically_normal();
        for (const auto& [Key, P] : Wanted) Place(Images / fs::path(P.first), SharedDir / fs::path(P.second), Known, N);
        for (const auto& [Key, P] : Optional)
        {
            if (Wanted.count(Key)) continue;
            if (Known.Of(SharedDir / fs::path(P.second)).Exists) Place(Images / fs::path(P.first), SharedDir / fs::path(P.second), Known, N);
        }
        // what no sidecar names any more (a texture the model no longer reads, the other layout's
        // files): removed, never anything outside images/; nothing when a sidecar of the folder
        // could not be read
        std::error_code Ec;
        if (Unread || !fs::is_directory(Images, Ec)) return;
        std::vector<fs::path> Stray, Dirs;
        for (fs::recursive_directory_iterator It(Images, Ec), End; !Ec && It != End; It.increment(Ec))
        {
            if (It->is_directory(Ec))
            {
                Dirs.push_back(It->path());
                continue;
            }
            if (!It->is_regular_file(Ec)) continue;
            const std::string Rel = ExportNaming::Lower(It->path().lexically_relative(Images).generic_string());
            if (!Wanted.count(Rel) && !Optional.count(Rel)) Stray.push_back(It->path());
        }
        for (const fs::path& P : Stray)
            if (Remove(P)) N.Pruned++;
        // the folders left empty (a material no longer read, the per-material layout left), deepest first
        for (auto It = Dirs.rbegin(); It != Dirs.rend(); ++It) RemoveDirectoryW(It->c_str());
    }
}

bool On(const DiskGame::Context& C)
{
    const std::string V = DiskGame::ModelImagesFolder.Of(C.Settings);
    return V == "on" || V == "material";
}

bool PerMaterial(const DiskGame::Context& C)
{
    return DiskGame::ModelImagesFolder.Of(C.Settings) == "material";
}

bool Lists()
{
    return SettingsManager::GetSetting("exportimgnames", "false") == "true";
}

std::string Relative(const DiskGame::Context& C)
{
    return On(C) ? "images\\\\" : "..\\\\..\\\\images\\\\";
}

std::string MaterialRelative(const std::string& Relative, bool PerMaterial, const std::string& Material)
{
    return PerMaterial ? Relative + MaterialFolder(Material) + "\\\\" : Relative;
}

std::string MaterialFolder(const std::string& Material)
{
    std::string N = Material;
    if (!N.empty() && N[0] == ',') N.erase(0, 1);
    if (const auto Slash = N.find_last_of("/\\"); Slash != std::string::npos) N.erase(0, Slash + 1);
    if (!N.empty() && N[0] == ',') N.erase(0, 1);
    std::replace(N.begin(), N.end(), '@', '_');
    N = ExportNaming::SafeFileName(N);
    for (char& C : N)
        if ((unsigned char)C < 32) C = '_';
    // Windows drops a name's trailing dots and spaces ("." and ".." are no folder of their own)
    while (!N.empty() && (N.back() == '.' || N.back() == ' ')) N.pop_back();
    if (N.empty()) N = "material";
    constexpr size_t Most = 64;
    if (N.size() > Most) N = N.substr(0, Most - 17) + "_" + ExportNaming::Hex16(ExportNaming::Fnv1a(N));
    return N;
}

void ToShared(Materials::Sidecar& S, const fs::path& File)
{
    if (File.parent_path().parent_path().filename() != DiskGame::KindFolder(DiskGame::Kind::Model)) return;
    for (size_t I = 0; I < S.Materials.size(); I++)
        OwnPaths(S.Materials[I], I < S.Sources.size() ? &S.Sources[I] : nullptr,
                 [](std::string& Path, const std::string&, const std::string& Rest) { Path = Shared + Rest; });
}

namespace
{
    // the folders Note was given, not linked yet (lower case -> as given)
    std::mutex NotedLock;
    std::map<std::wstring, fs::path> Noted;
}

void Note(const std::string& ModelFileBase)
{
    const fs::path Dir = fs::path(ModelFileBase).parent_path().lexically_normal();
    std::wstring Key = Dir.native();
    std::transform(Key.begin(), Key.end(), Key.begin(), ::towlower);
    std::lock_guard<std::mutex> G(NotedLock);
    Noted.emplace(std::move(Key), Dir);
}

std::vector<fs::path> RunFolders(const DiskGame::Context& C, bool Forget)
{
    std::vector<fs::path> Dirs;
    std::wstring Root = (fs::path(C.OutRoot) / DiskGame::KindFolder(DiskGame::Kind::Model)).lexically_normal().native();
    std::transform(Root.begin(), Root.end(), Root.begin(), ::towlower);
    if (!Root.empty() && Root.back() != L'\\') Root += L'\\';
    std::lock_guard<std::mutex> G(NotedLock);
    for (auto It = Noted.lower_bound(Root); It != Noted.end() && It->first.compare(0, Root.size(), Root) == 0;)
    {
        Dirs.push_back(It->second);
        It = Forget ? Noted.erase(It) : std::next(It);
    }
    return Dirs;
}

void LinkForRun(const DiskGame::Context& C, DiskGame::Totals& T)
{
    C.Working("linking the models' images");
    const std::vector<fs::path> Dirs = RunFolders(C, true);
    std::map<fs::path, std::vector<fs::path>> Folders;
    std::error_code Ec;
    for (const fs::path& Dir : Dirs)
        for (fs::directory_iterator It(Dir, Ec), End; !Ec && It != End; It.increment(Ec))
        {
            const std::string Name = It->path().filename().string();
            if (Name.size() > 15 && Name.compare(Name.size() - 15, 15, ".materials.json") == 0 && It->is_regular_file(Ec))
                Folders[Dir].push_back(It->path());
        }
    if (Folders.empty())
    {
        C.Working("");
        return;
    }

    for (auto& [Dir, Sidecars] : Folders) std::sort(Sidecars.begin(), Sidecars.end());   // a listing two give: the first's
    const std::vector<std::pair<fs::path, std::vector<fs::path>>> List(Folders.begin(), Folders.end());
    const bool Link = On(C), Listing = Lists();
    const bool Split = DiskGame::SplitsModelMaps(C);
    const std::string SplitExt = MaterialSplit::Extension();
    Sources Known;
    Counts N;
    std::atomic<size_t> Next{ 0 }, Done{ 0 };
    const auto Work = [&] {
        for (size_t I; (I = Next++) < List.size() && !C.Cancelled(); Done++) Folder(List[I].first, List[I].second, Link, Listing, Split, SplitExt, Known, N);
    };
    const unsigned Threads = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    std::vector<std::thread> Pool;
    for (unsigned I = 0; I < Threads; I++) Pool.emplace_back(Work);
    while (Done < List.size() && !C.Cancelled())
    {
        C.Working("linking the models' images", Done, List.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    for (std::thread& Th : Pool) Th.join();
    C.Working("");
    const auto Add = [&](const char* Name, size_t V) {
        if (V) T.Counters[Name] += V;
    };
    Add("model_images_folders", List.size());
    Add("model_images_linked", N.Linked);
    Add("model_images_relinked", N.Relinked);
    Add("model_images_kept", N.Kept);
    Add("model_images_copied", N.Copied);
    Add("model_images_missing", N.Missing);
    Add("model_images_failed", N.Failed);
    Add("model_images_pruned", N.Pruned);
    Add("model_images_sidecars_unread", N.Unread);
    Add("model_image_lists_written", N.ListsWritten);
    Add("model_image_lists_kept", N.ListsKept);
    Add("model_image_lists_pruned", N.ListsPruned);
}
}
