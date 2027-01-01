#include "stdafx.h"

#include "XAnimGdt.h"

#include "DiskGame.h"
#include "ExportWriters.h"
#include "GdtWriter.h"
#include "MaterialGdt.h"
#include "ModToolsTree.h"
#include "WraithAnim.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <sstream>

namespace fs = std::filesystem;

namespace
{
    struct Written
    {
        fs::path File;
        std::string Rig, Type;
        bool Looping = false;
    };
    std::mutex Lock;
    std::map<std::string, Written> Anims;   // by asset name

    const char* TypeOf(WraithAnimationType T)
    {
        switch (T)
        {
        case WraithAnimationType::Absolute: return "absolute";
        case WraithAnimationType::Additive: return "additive";
        case WraithAnimationType::Relative: return "relative";
        default: return "delta";
        }
    }

    // File below Folder, '/' between its parts; "" when it is not
    std::string Below(const fs::path& File, const fs::path& Folder)
    {
        std::error_code Ec;
        const fs::path R = fs::relative(File, Folder, Ec);
        return Ec || R.empty() || *R.begin() == ".." || R.is_absolute() ? std::string() : R.generic_string();
    }

    // The skeleton's file as the entry's model names it, below model_export/: one of this export (<out> is
    // copied to model_export/graywolf/<folder>), one already in a tree, else its name alone
    std::string ModelOf(const fs::path& Rig, const fs::path& Out, const std::string& Folder)
    {
        if (const std::string R = Below(Rig, Out); !R.empty()) return "graywolf/" + Folder + "/" + R;
        std::string S = Rig.generic_string(), L = S;
        std::transform(L.begin(), L.end(), L.begin(), [](unsigned char C) { return (char)std::tolower(C); });
        const size_t At = L.rfind("/model_export/");
        return At != std::string::npos ? S.substr(At + 14) : Rig.filename().string();
    }
}

namespace XAnimGdt
{
    void Wrote(const WraithAnim& Anim, const fs::path& File, const std::string& Rig)
    {
        const std::string Name = MaterialGdt::AssetName(Anim.AssetName);
        if (Name.empty()) return;
        const std::lock_guard<std::mutex> G(Lock);
        Anims[Name] = { File, Rig, TypeOf(Anim.AnimType), Anim.Looping };
    }

    void Clear()
    {
        const std::lock_guard<std::mutex> G(Lock);
        Anims.clear();
    }

    void WriteForAnims(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        std::map<std::string, Written> Run;
        {
            const std::lock_guard<std::mutex> G(Lock);
            Run.swap(Anims);
        }
        if (Run.empty()) return;
        const fs::path Out(C.OutRoot);
        const std::string Folder = Out.filename().string();
        const std::string Base = "graywolf/" + Folder + "/";
        const std::string Tree = DiskGame::ModToolsOutput.Of(C.Settings) == "on" ? ModToolsTree::RootOf(C) : std::string();
        const fs::path Dir = (Tree.empty() ? Out : fs::path(Tree)) / "source_data";
        const fs::path File = Dir / ("graywolf_" + MaterialGdt::AssetName(Folder) + "_anims.gdt");
        std::error_code Ec;

        std::map<std::string, std::string> Entries;
        // an earlier export's, whose files are still there
        if (std::ifstream In(File, std::ios::binary); In)
        {
            std::stringstream Text;
            Text << In.rdbuf();
            const std::string All = Text.str();
            static const std::regex One(R"gdt(\t"([^"\r\n]+)" \( "xanim\.gdf" \)\r?\n\t\{\r?\n[^}]*\t\}\r?\n?)gdt");
            static const std::regex Name(R"gdt("filename" "([^"]*)")gdt");
            for (std::sregex_iterator It(All.begin(), All.end(), One), End; It != End; ++It)
            {
                const std::string Entry = (*It)[0].str();
                std::smatch M;
                if (!std::regex_search(Entry, M, Name)) continue;
                std::string P = M[1].str();
                for (size_t At = 0; (At = P.find("\\\\", At)) != std::string::npos; At++) P.replace(At, 2, "/");
                if (P.rfind(Base, 0) != 0) continue;
                const fs::path Bin = Tree.empty() ? Out / fs::path(P.substr(Base.size())) : fs::path(Tree) / "xanim_export" / fs::path(P);
                if (fs::is_regular_file(Bin, Ec)) Entries[(*It)[1].str()] = Entry;
            }
        }
        for (const auto& [Name, A] : Run)
        {
            const std::string R = Below(A.File, Out);
            if (R.empty()) continue;
            Entries[Name] = Gdt::Entry(Name, "xanim.gdf",
                                       { { "filename", Gdt::Path(Base + R) },
                                         { "looping", A.Looping ? "1" : "0" },
                                         { "model", Gdt::Path(ModelOf(A.Rig, Out, Folder)) },
                                         { "type", A.Type },
                                         { "useBones", A.Type == "relative" ? "0" : "1" } });   // relative: a view model's
            if (!Tree.empty()) ModToolsTree::Place(A.File, fs::path(Tree) / "xanim_export" / fs::path(Base + R));
        }
        std::vector<std::string> List;
        for (auto& [Name, Entry] : Entries) List.push_back(std::move(Entry));
        if (!Tree.empty()) T.Counters["xanim_gdt_already_in_tree"] += ModToolsTree::LeaveOutDefined(File, List);
        if (List.empty()) return;
        fs::create_directories(Dir, Ec);
        const std::string Text = Gdt::Document(List);
        std::string Why;
        const bool Ok = Tree.empty() ? ExportWriters::WriteBytes(File, reinterpret_cast<const uint8_t*>(Text.data()), Text.size())
                                     : ModToolsTree::WriteKept(File, Text, &Why);
        if (!Ok) T.Fail("", DiskGame::Kind::Anim, File.filename().string(), Why.empty() ? "write failed" : "not written in the mod tools tree, " + Why);
        else T.Counters["xanim_gdt_entries"] = List.size();
    }
}
