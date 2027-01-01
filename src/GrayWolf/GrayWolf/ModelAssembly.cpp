#include "stdafx.h"

#include "ModelAssembly.h"

#include "CastExport.h"
#include "CastMaterials.h"
#include "CastReader.h"
#include "DiskGame.h"
#include "ExportNaming.h"
#include "LiveExport.h"
#include "MaterialDescription.h"
#include "ModelImportScript.h"
#include "ModelWhole.h"
#include "WraithModel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace ModelAssembly
{
namespace
{
    std::vector<std::string> NamesOf(const WraithModel& M)
    {
        std::vector<std::string> Out;
        Out.reserve(M.Bones.size());
        for (const WraithBone& B : M.Bones) Out.push_back(B.TagName);
        return Out;
    }

    // One part: its mesh, its materials as described ("": not) or as its .cast names them, where it is
    struct Part
    {
        std::string Name;
        fs::path Folder;
        std::unique_ptr<WraithModel> Model;
        Materials::Sidecar Sidecar;
        bool Described = false;
        std::vector<CastMaterialSlots> Slots;
    };

    // A texture's path as a part's files name it, as a file in Into names it: one below the part's own folder is
    // linked below Into (copied where a link cannot be made; one the run writes later is linked by its own pass)
    void Rebase(std::string& Path, const fs::path& From, const fs::path& Into)
    {
        if (Path.empty() || From == Into) return;
        std::string Plain = Path;
        for (size_t At; (At = Plain.find("\\\\")) != std::string::npos;) Plain.erase(At, 1);
        const fs::path P(Plain);
        if (P.is_absolute()) return;
        std::error_code Ec;
        if (const fs::path First = P.lexically_normal(); !First.empty() && *First.begin() != "..")
        {
            const fs::path Source = From / First, To = Into / First;
            if (!fs::is_regular_file(Source, Ec) || fs::exists(To, Ec)) return;
            fs::create_directories(To.parent_path(), Ec);
            fs::create_hard_link(Source, To, Ec);
            if (Ec) fs::copy_file(Source, To, fs::copy_options::skip_existing, Ec);
            return;
        }
        const fs::path Now = (From / P).lexically_normal().lexically_relative(Into.lexically_normal());
        if (Now.empty() || Now == P.lexically_normal()) return;
        const bool Doubled = Path.find("\\\\") != std::string::npos, Back = Path.find('\\') != std::string::npos;
        std::string New = Back ? Now.string() : Now.generic_string();
        if (Doubled)
            for (size_t At = 0; (At = New.find('\\', At)) != std::string::npos; At += 2) New.insert(At, 1, '\\');
        Path = New;
    }

    // Where the assembly of Body and Pieces goes in Folder: its own name, or _2, _3 when another selection's holds
    // it; "" when the game's own list is the same (<body>_COMPLETE, Whole)
    std::string NameFor(const std::string& Body, const std::vector<std::string>& Pieces, const fs::path& Folder, std::string& Whole)
    {
        const auto Sorted = [](const std::vector<std::string>& Names) {
            std::set<std::string> Out;
            for (const auto& N : Names) Out.insert(ExportNaming::Lower(N));
            return Out;
        };
        const auto Want = Sorted(Pieces);
        std::error_code Ec;
        const std::string Complete = Body + ModelWhole::Suffix;
        for (const auto& E : fs::directory_iterator(Folder, Ec))
            if (ModelWhole::Bare(E.path().stem().string()) == Complete && Sorted(ModelWhole::Read(E.path().string()).Pieces) == Want)
            {
                Whole = Complete;
                return {};
            }
        for (int N = 1;; N++)
        {
            const std::string Name = Body + Suffix + (N == 1 ? std::string() : "_" + std::to_string(N));
            if (!fs::exists(Folder / (Name + ".parts.json"), Ec)) return Name;
            if (Sorted(ModelWhole::Read((Folder / (Name + "_LOD0.cast")).string()).Pieces) == Want) return Name;
        }
    }

    void WriteParts(const fs::path& Folder, const std::string& Name, const std::string& Body, const std::vector<std::string>& Pieces)
    {
        nlohmann::ordered_json J;
        J["model"] = Body;
        J["parts"] = nlohmann::ordered_json::array();
        for (const auto& P : Pieces) J["parts"].push_back({ { "model", P } });
        std::ofstream(Folder / (Name + ".parts.json"), std::ios::binary) << J.dump(1) << "\n";
    }

    // Parts (the body first) as one model, its paths as a file in the body's folder names them
    Part Joined(std::vector<Part>& Parts)
    {
        Part Out;
        Out.Folder = Parts.front().Folder;
        Out.Model = std::make_unique<WraithModel>();
        Out.Described = true;
        for (Part& P : Parts)
        {
            for (WraithMaterial& M : P.Model->Materials)
                for (std::string* Path : { &M.DiffuseMapName, &M.NormalMapName, &M.SpecularMapName }) Rebase(*Path, P.Folder, Out.Folder);
            for (CastMaterialSlots& S : P.Slots)
                for (auto& [Slot, Path] : S.Files) Rebase(Path, P.Folder, Out.Folder);
            Materials::ForEachPath(P.Sidecar, [&](std::string& Path) { Rebase(Path, P.Folder, Out.Folder); });
            Out.Model->Join(*P.Model, nullptr, nullptr, &P != &Parts.front());
            Out.Described = Out.Described && P.Described;
            if (Out.Sidecar.Game.empty()) Out.Sidecar.Game = P.Sidecar.Game, Out.Sidecar.Adapter = P.Sidecar.Adapter;
            if (!Out.Sidecar.Camo) Out.Sidecar.Camo = P.Sidecar.Camo;
            for (size_t M = 0; M < P.Sidecar.Materials.size(); M++)
            {
                const auto& D = P.Sidecar.Materials[M];
                if (std::any_of(Out.Sidecar.Materials.begin(), Out.Sidecar.Materials.end(), [&](const auto& X) { return X.Name == D.Name; })) continue;
                Out.Sidecar.Materials.push_back(D);
                Out.Sidecar.Sources.push_back(M < P.Sidecar.Sources.size() ? P.Sidecar.Sources[M] : Materials::Source{});
            }
            for (const CastMaterialSlots& S : P.Slots)
                if (std::none_of(Out.Slots.begin(), Out.Slots.end(), [&](const auto& X) { return X.Name == S.Name; })) Out.Slots.push_back(S);
        }
        return Out;
    }

    const CastFile::Node* ModelNode(const std::vector<CastFile::Node>& Roots)
    {
        for (const auto& R : Roots)
            for (const auto& N : R.Children)
                if (N.Id == CastFile::IdModel) return &N;
        return nullptr;
    }

    bool Bytes(const std::string& Path, std::vector<uint8_t>& Out)
    {
        std::ifstream In(fs::path(Path), std::ios::binary | std::ios::ate);
        if (!In) return false;
        Out.resize((size_t)In.tellg());
        In.seekg(0);
        return (bool)In.read(reinterpret_cast<char*>(Out.data()), (std::streamsize)Out.size());
    }

    Vector3 V3(const CastFile::Property* P, size_t I, const Vector3& Default)
    {
        return P != nullptr && P->Floats() >= (I + 1) * 3 ? Vector3(P->Float(I * 3), P->Float(I * 3 + 1), P->Float(I * 3 + 2)) : Default;
    }
    Quaternion Q4(const CastFile::Property* P)
    {
        return P != nullptr && P->Floats() >= 4 ? Quaternion(P->Float(0), P->Float(1), P->Float(2), P->Float(3)) : Quaternion::Identity();
    }

    // A .cast GrayWolf wrote, whole: every weight, UV set and colour (the preview's reader keeps what it draws).
    // Why: what it holds that is not kept, or why it was not read
    bool ReadCast(const std::string& Path, Part& Out, std::string& Why)
    {
        std::vector<uint8_t> Data;
        std::vector<CastFile::Node> Roots;
        const CastFile::Node* Node = nullptr;
        if (!Bytes(Path, Data) || !CastFile::Parse(ByteView(Data.data(), Data.size()), Roots) || (Node = ModelNode(Roots)) == nullptr)
        {
            Why = fs::path(Path).filename().string() + " did not read as a Cast model";
            return false;
        }
        const fs::path File(Path);
        Out.Name = ModelWhole::Bare(File.stem().string());
        Out.Folder = File.parent_path();
        Out.Model = std::make_unique<WraithModel>();
        WraithModel& M = *Out.Model;
        std::unordered_map<uint64_t, int32_t> MaterialAt;
        for (const auto& N : Node->Children)
            if (N.Id == CastFile::IdSkeleton)
            {
                for (const auto& B : N.Children)
                {
                    if (B.Id != CastFile::IdBone) continue;
                    if (B.Find("wp") == nullptr || B.Find("wr") == nullptr)
                    {
                        Why = File.filename().string() + " does not say where its bones are";
                        return false;
                    }
                    WraithBone& Bone = M.AddBone();
                    Bone.TagName = B.String("n");
                    Bone.BoneParent = (int32_t)(uint32_t)B.Integer("p", 0xFFFFFFFF);
                    Bone.GlobalPosition = V3(B.Find("wp"), 0, Vector3(0, 0, 0));
                    Bone.GlobalRotation = Q4(B.Find("wr"));
                    Bone.LocalPosition = V3(B.Find("lp"), 0, Bone.GlobalPosition);
                    Bone.LocalRotation = B.Find("lr") != nullptr ? Q4(B.Find("lr")) : Bone.GlobalRotation;
                    Bone.BoneScale = V3(B.Find("s"), 0, Vector3(1, 1, 1));
                }
            }
            else if (N.Id == CastFile::IdMaterial)
            {
                std::unordered_map<uint64_t, std::string> Files;
                for (const auto& F : N.Children)
                    if (F.Id == CastFile::IdFile) Files[F.Hash] = F.String("p");
                CastMaterialSlots S;
                S.Name = N.String("n");
                for (const auto& [Slot, P] : N.Properties)
                    if (const auto It = P.Type == 'l' ? Files.find(P.Integer()) : Files.end(); It != Files.end()) S.Files.emplace_back(Slot, It->second);
                MaterialAt[N.Hash] = (int32_t)M.Materials.size();
                M.AddMaterial().MaterialName = S.Name;
                Out.Slots.push_back(std::move(S));
            }
        for (const auto& N : Node->Children)
        {
            if (N.Id == CastFile::IdBlendShape) Why = "face shapes are not kept in the joined file";
            if (N.Id != CastFile::IdMesh) continue;
            const auto *Vp = N.Find("vp"), *Vn = N.Find("vn"), *C0 = N.Find("c0"), *F = N.Find("f"), *Wb = N.Find("wb"), *Wv = N.Find("wv");
            if (Vp == nullptr || F == nullptr) continue;
            std::vector<const CastFile::Property*> UVs;
            for (size_t L = 0; L < 8; L++)
                if (const auto* U = N.Find("u" + std::to_string(L))) UVs.push_back(U);
                else break;
            const size_t Count = Vp->Floats() / 3, Most = (size_t)N.Integer("mi", 0);
            WraithSubmesh& Sub = M.AddSubmesh();
            Sub.Name = N.String("n");
            Sub.PrepareMesh((uint32_t)Count, F->Count / 3);
            for (size_t I = 0; I < Count; I++)
            {
                WraithVertex& V = Sub.AddVertex();
                V.Position = V3(Vp, I, Vector3(0, 0, 0));
                V.Normal = V3(Vn, I, Vector3(0, 0, 1));
                const uint32_t Color = C0 != nullptr && I < C0->Count ? (uint32_t)C0->Integer(I) : 0xFFFFFFFFu;
                std::memcpy(V.Color, &Color, 4);
                for (const auto* U : UVs) V.AddUVLayer(U->Float(I * 2), U->Float(I * 2 + 1));
                for (size_t K = 0; Wb != nullptr && Wv != nullptr && K < Most; K++)
                    if (const float W = Wv->Float(I * Most + K); W > 0) V.AddVertexWeight((uint32_t)Wb->Integer(I * Most + K), W);
            }
            for (size_t I = 0; I + 2 < F->Count; I += 3)   // (written last corner first: CastMeshBuilder::Face)
                Sub.AddFace((uint32_t)F->Integer(I + 2), (uint32_t)F->Integer(I + 1), (uint32_t)F->Integer(I));
            const auto Mat = N.Find("m") != nullptr ? MaterialAt.find(N.Integer("m")) : MaterialAt.end();
            Sub.AddMaterial(Mat != MaterialAt.end() ? Mat->second : -1);
        }
        Out.Described = Materials::ReadSidecar(Materials::SidecarPath(Path), Out.Sidecar);
        if (!Out.Described) Out.Sidecar = {};
        return true;
    }

    // The files that can be read, as Groups takes them
    Result Planned(const std::vector<std::string>& Files, std::vector<std::string>& Order)
    {
        Result Out;
        std::vector<Skeleton> Models;
        std::vector<std::string> Read;
        for (const auto& F : Files)
        {
            const std::string Name = ModelWhole::Bare(fs::path(F).stem().string());
            auto Bones = BonesOf(F);
            if (Bones.empty())
            {
                if (ExportNaming::Lower(fs::path(F).extension().string()) != ".cast") Out.Error = "only Cast files can be joined here: export these models in Cast";
                Out.Apart.push_back(Name);
                continue;
            }
            Models.push_back({ Name, std::move(Bones), ModelWhole::Read(F).Pieces });
            Read.push_back(F);
        }
        const auto All = Groups(Models);
        // the largest: what is shown has one body
        const auto Best = std::max_element(All.begin(), All.end(), [](const Group& A, const Group& B) { return A.Pieces.size() < B.Pieces.size(); });
        std::set<size_t> In;
        if (Best != All.end())
        {
            Out.Error.clear();
            Out.Body = Models[Best->Body].Name;
            Order.push_back(Read[Best->Body]);
            In.insert(Best->Body);
            for (const size_t P : Best->Pieces)
            {
                Out.Pieces.push_back(Models[P].Name);
                Order.push_back(Read[P]);
                In.insert(P);
            }
        }
        else if (Out.Error.empty()) Out.Error = "these models do not fit on one skeleton";
        for (size_t M = 0; M < Models.size(); M++)
            if (!In.count(M)) Out.Apart.push_back(Models[M].Name);
        return Out;
    }
}

std::vector<Group> Groups(const std::vector<Skeleton>& Models)
{
    std::vector<std::vector<size_t>> Onto(Models.size());   // the models each fits on
    for (size_t P = 0; P < Models.size(); P++)
        for (size_t B = 0; B < Models.size(); B++)
            if (P != B && SkeletonBind::Fits(Models[B].Bones, Models[P].Bones)) Onto[P].push_back(B);
    std::map<size_t, Group> By;
    for (size_t P = 0; P < Models.size(); P++)
    {
        // (a helmet fits the head and the body: the body, which hangs from nothing, is meant)
        std::vector<size_t> Bodies;
        for (const size_t B : Onto[P])
            if (Onto[B].empty()) Bodies.push_back(B);
        if (Bodies.size() != 1) continue;
        const auto& Has = Models[Bodies.front()].Holds;
        if (std::any_of(Has.begin(), Has.end(), [&](const std::string& H) { return ExportNaming::Lower(H) == ExportNaming::Lower(Models[P].Name); })) continue;
        Group& G = By[Bodies.front()];
        G.Body = Bodies.front();
        G.Pieces.push_back(P);
    }
    std::vector<Group> Out;
    for (auto& [Body, G] : By) Out.push_back(std::move(G));
    return Out;
}

Kept::Kept(const DiskGame::Context& C)
{
    if (!C.Only) return;
    for (const auto& A : *C.Only)
        if (A.K == DiskGame::Kind::Model) Names.insert(ExportNaming::Lower(ExportNaming::SafeFileName(A.Name)));
    if (Names.size() < 2 || Names.size() > AtMost) Names.clear();
}
Kept::~Kept() = default;

bool Kept::Wants(const std::string& Model) const
{
    return !Names.empty() && Names.count(ExportNaming::Lower(ModelWhole::Bare(Model))) != 0;
}

void Kept::Add(const WraithModel& Model, const std::string& Folder)
{
    if (!Wants(Model.AssetName)) return;
    const std::string Name = ModelWhole::Bare(Model.AssetName);
    const int Lod = Name.size() == Model.AssetName.size() ? 0 : std::atoi(Model.AssetName.c_str() + Name.size() + 4);
    auto Copy = std::make_unique<WraithModel>(Model);
    const std::lock_guard<std::mutex> G(Lock);
    One& O = Models[ExportNaming::Lower(Name)];
    if (O.Model == nullptr || Lod < O.Lod) O = { std::move(Copy), fs::path(Folder), Lod };
}

void WriteForRun(DiskGame::Totals& T, Kept& K)
{
    std::vector<Skeleton> Skeletons;
    std::vector<Kept::One*> Of;
    for (auto& [Name, O] : K.Models)
    {
        Skeletons.push_back({ ModelWhole::Bare(O.Model->AssetName), NamesOf(*O.Model), {} });
        Of.push_back(&O);
    }
    for (const Group& G : Groups(Skeletons))
    {
        std::vector<size_t> Order{ G.Body };
        Order.insert(Order.end(), G.Pieces.begin(), G.Pieces.end());
        DiskGame::Totals::Joined J;
        J.Body = Skeletons[G.Body].Name;
        for (const size_t P : G.Pieces) J.Pieces.push_back(Skeletons[P].Name);
        try
        {
            std::string Whole;
            const fs::path Folder = Of[G.Body]->Folder;
            const std::string Name = NameFor(J.Body, J.Pieces, Folder, Whole);
            J.Name = Name.empty() ? Whole : Name;
            J.Folder = Folder.string();
            if (!Name.empty())
            {
                std::vector<Part> Parts;
                for (const size_t M : Order)
                {
                    Part P;
                    P.Name = Skeletons[M].Name;
                    P.Folder = Of[M]->Folder;
                    P.Described = Materials::ReadSidecar((P.Folder / (Of[M]->Model->AssetName + ".materials.json")).string(), P.Sidecar);
                    P.Model = std::move(Of[M]->Model);
                    Parts.push_back(std::move(P));
                }
                Part One = Joined(Parts);
                One.Model->AssetName = Name + "_LOD0";
                if (LiveExport::ExportWraithModel(One.Model, Folder.string(), One.Described ? &One.Sidecar : nullptr) != ExportGameResult::Success)
                    throw std::runtime_error("not written");
                WriteParts(Folder, Name, J.Body, J.Pieces);
                T.Kinds[DiskGame::Kind::Model].Written++;
            }
            T.Counters["models_joined"]++;
            T.Assembled.push_back(std::move(J));
        }
        catch (const std::exception& E)
        {
            T.Fail("", DiskGame::Kind::Model, J.Body + Suffix, std::string("the picked models were not joined: ") + E.what());
        }
    }
}

std::vector<std::string> BonesOf(const std::string& Path)
{
    std::vector<std::string> Out;
    std::vector<uint8_t> Data;
    std::vector<CastFile::Node> Roots;
    if (ExportNaming::Lower(fs::path(Path).extension().string()) != ".cast") return Out;
    if (!Bytes(Path, Data) || !CastFile::Parse(ByteView(Data.data(), Data.size()), Roots)) return Out;
    if (const auto* M = ModelNode(Roots))
        for (const auto& N : M->Children)
            if (N.Id == CastFile::IdSkeleton)
                for (const auto& B : N.Children)
                    if (B.Id == CastFile::IdBone) Out.push_back(B.String("n"));
    return Out;
}

Result Check(const std::vector<std::string>& Files)
{
    std::vector<std::string> Order;
    return Planned(Files, Order);
}

Result WriteFromFiles(const std::vector<std::string>& Files)
{
    std::vector<std::string> Order;
    Result Out = Planned(Files, Order);
    if (Order.empty()) return Out;
    try
    {
        std::vector<Part> Parts;
        for (const auto& F : Order)
        {
            Part P;
            if (!ReadCast(F, P, Out.Error)) return Out;
            Parts.push_back(std::move(P));
        }
        const fs::path Folder = Parts.front().Folder;
        std::string Whole;
        const std::string Name = NameFor(Out.Body, Out.Pieces, Folder, Whole);
        if (Name.empty())
        {
            Out.File = (Folder / (Whole + "_LOD0.cast")).string();
            return Out;
        }
        Part One = Joined(Parts);
        One.Model->AssetName = Name + "_LOD0";
        const fs::path Base = Folder / One.Model->AssetName;
        Cast::ExportCastModel(*One.Model, Base.string() + ".cast", false, &One.Slots);
        std::error_code Ec;
        if (fs::file_size(Base.string() + ".cast", Ec) == 0 || Ec) throw std::runtime_error("the file could not be written in " + Folder.string());
        if (One.Described)
        {
            Materials::WriteSidecar(Base.string() + ".materials.json", One.Sidecar);
            Models::WriteImportScript(Base.string(), true, false, false);
        }
        WriteParts(Folder, Name, Out.Body, Out.Pieces);
        Out.File = Base.string() + ".cast";
    }
    catch (const std::exception& E)
    {
        Out.Error = E.what();
    }
    return Out;
}

std::string SelfTest(const fs::path& Scratch)
{
    const std::vector<Skeleton> Some = {
        { "body", { "tag_origin", "j_mainroot", "j_spine4", "j_elbow_ri", "j_head", "j_hip_le" }, { "worn" } },
        { "head", { "j_spine4", "j_head", "j_eye" }, {} }, { "helmet", { "j_head" }, {} }, { "crate", { "tag_origin" }, {} }, { "worn", { "j_hip_le" }, {} } };
    const auto One = Groups(Some);
    if (One.size() != 1 || One[0].Body != 0 || One[0].Pieces != std::vector<size_t>{ 1, 2 }) return "Groups: a body, its head, its helmet";
    auto Two = Some;
    Two.push_back({ "other", Some[0].Bones, {} });
    for (const Group& G : Groups(Two))
        if (G.Body == 0 && std::count(G.Pieces.begin(), G.Pieces.end(), 1u)) return "Groups: a head that fits two bodies";

    // a cannon bound at its own origin, turned a quarter turn there, on an arm away from the body's
    const auto Write = [&](const std::string& Name, const std::vector<std::tuple<std::string, Vector3, Quaternion>>& Bones, const Vector3& At) {
        WraithModel M;
        M.AssetName = Name + "_LOD0";
        for (const auto& [Tag, Pos, Rot] : Bones)
        {
            WraithBone& B = M.AddBone();
            B.TagName = Tag, B.BoneParent = (int32_t)M.Bones.size() - 2, B.GlobalPosition = Pos, B.GlobalRotation = Rot;
        }
        M.AddMaterial().MaterialName = "mtl_" + Name;
        WraithSubmesh& S = M.AddSubmesh();
        S.AddMaterial(0);
        for (int I = 0; I < 3; I++)
        {
            WraithVertex& V = S.AddVertex();
            V.Position = At + Vector3((float)(I == 1), (float)(I == 2), 0);
            V.Normal = Vector3(0, 0, 1);
            V.AddUVLayer(0.25f, 0.75f), V.AddUVLayer(1, 2);
            for (int C = 0; C < 4; C++) V.Color[C] = (uint8_t)(10 + C);
            for (int W = 0; W < 5; W++) V.AddVertexWeight((uint32_t)M.Bones.size() - 1, 0.2f);
        }
        S.AddFace(0, 1, 2);
        const fs::path Dir = Scratch / Name;
        fs::create_directories(Dir / "images");
        std::ofstream(Dir / "images" / (Name + ".dds")) << Name;
        const std::vector<CastMaterialSlots> Slots = { { "mtl_" + Name, { { "albedo", "images/" + Name + ".dds" } } } };
        Cast::ExportCastModel(M, (Dir / (Name + "_LOD0.cast")).string(), false, &Slots);
        return (Dir / (Name + "_LOD0.cast")).string();
    };
    const float H = std::sqrt(0.5f);
    const auto None = Quaternion::Identity();
    const std::string Body = Write("t_body", { { "tag_origin", Vector3(0, 0, 0), None }, { "j_elbow_ri", Vector3(10, 0, 50), Quaternion(0, 0, H, H) } }, Vector3(0, 0, 0));
    const std::string Arm = Write("t_arm", { { "j_elbow_ri", Vector3(0, 0, 0), None } }, Vector3(5, 0, 0));
    const Result R = WriteFromFiles({ Arm, Body });
    if (R.File.empty() || R.Body != "t_body" || R.Pieces != std::vector<std::string>{ "t_arm" }) return "WriteFromFiles: " + R.Error;
    Part Back;
    std::string Why;
    if (!ReadCast(R.File, Back, Why)) return "WriteFromFiles: " + Why;
    if (Back.Model->Bones.size() != 2 || Back.Model->Submeshes.size() != 2 || Back.Slots.size() != 2) return "WriteFromFiles: bones, meshes, materials";
    const WraithVertex& V = Back.Model->Submeshes[1].Verticies[0];
    // (5 along the arm's x, turned to the body's y, from the elbow)
    if ((V.Position - Vector3(10, 5, 50)).Length() > 1e-3f) return "WriteFromFiles: the piece is not on its bone";
    if (V.Color[0] != 10 || V.Color[3] != 13 || V.UVLayerCount() != 2 || V.WeightCount() != 5 || V.Weights[4].BoneIndex != 1) return "WriteFromFiles: colours, UVs, weights";
    if (Back.Model->Submeshes[1].Faces[0].Index1 != 0 || Back.Model->Submeshes[1].Faces[0].Index2 != 1) return "WriteFromFiles: a face turned over";
    if (!fs::exists(Scratch / "t_body" / "images" / "t_arm.dds")) return "WriteFromFiles: the piece's texture is not beside it";
    if (ModelWhole::Read(R.File).Pieces != std::vector<std::string>{ "t_arm" }) return "WriteFromFiles: .parts.json";
    if (WriteFromFiles({ Arm, Body }).File != R.File) return "WriteFromFiles: the same models again, another name";
    return {};
}
}
