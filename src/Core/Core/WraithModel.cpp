#include "stdafx.h"

#include "WraithModel.h"

WraithBone::WraithBone()
{
    TagName = "";
    BoneParent = -1;
    LocalPosition = Vector3(0, 0, 0);
    LocalRotation = Quaternion::Identity();
    GlobalPosition = Vector3(0, 0, 0);
    GlobalRotation = Quaternion::Identity();
    BoneScale = Vector3(1, 1, 1);
    IsCosmetic = false;
}

WraithFace::WraithFace()
{
    Index1 = 0;
    Index2 = 0;
    Index3 = 0;
}

WraithFace::WraithFace(uint32_t Vert1, uint32_t Vert2, uint32_t Vert3)
{
    Index1 = Vert1;
    Index2 = Vert2;
    Index3 = Vert3;
}

WraithVertexWeight::WraithVertexWeight()
{
    BoneIndex = 0;
    Weight = 1.0f;
}

WraithVertexWeight::WraithVertexWeight(uint32_t Bone, float Value)
{
    BoneIndex = Bone;
    Weight = Value;
}

WraithVertex::WraithVertex()
{
    Position = Vector3(0, 0, 0);
    Normal = Vector3(0, 0, 0);
}

uint32_t WraithVertex::WeightCount() const
{
    return (uint32_t)Weights.size();
}

uint32_t WraithVertex::UVLayerCount() const
{
    return (uint32_t)UVLayers.size();
}

WraithSubmesh::WraithSubmesh()
{
}

uint32_t WraithSubmesh::VertexCount() const
{
    return (uint32_t)Verticies.size();
}

uint32_t WraithSubmesh::FacesCount() const
{
    return (uint32_t)Faces.size();
}

uint32_t WraithSubmesh::MaterialCount() const
{
    return (uint32_t)MaterialIndicies.size();
}

WraithVertex& WraithSubmesh::AddVertex()
{
    Verticies.emplace_back();
    return Verticies.back();
}

void WraithSubmesh::AddFace(uint32_t Index1, uint32_t Index2, uint32_t Index3)
{
    Faces.emplace_back(Index1, Index2, Index3);
}

WraithFace& WraithSubmesh::AddFace()
{
    Faces.emplace_back();
    return Faces.back();
}

void WraithSubmesh::AddMaterial(int32_t Index)
{
    MaterialIndicies.push_back(Index);
}

void WraithSubmesh::PrepareMesh(uint32_t VertexCount, uint32_t FaceCount)
{
    Verticies.reserve(VertexCount);
    Faces.reserve(FaceCount);
}

void WraithVertex::AddVertexWeight(uint32_t BoneIndex, float Weight)
{
    Weights.emplace_back(BoneIndex, Weight);
}

void WraithVertex::AddUVLayer(float UVU, float UVV)
{
    UVLayers.emplace_back(UVU, UVV);
}

void WraithSubmesh::ScaleSubmesh(float ScaleFactor)
{
    for (auto& Vertex : Verticies)
    {
        Vertex.Position *= ScaleFactor;
    }
}

WraithMaterial::WraithMaterial()
{
    MaterialName = "wraith_material";
    DiffuseMapName = "";
    NormalMapName = "";
    SpecularMapName = "";
}

WraithMaterial::WraithMaterial(const std::string& Name, const std::string& Diffuse, const std::string& Normal, const std::string& Specular)
{
    MaterialName = Name;
    DiffuseMapName = Diffuse;
    NormalMapName = Normal;
    SpecularMapName = Specular;
}

const WraithMaterial WraithMaterial::DefaultMaterial = WraithMaterial("wraith_no_material", "", "", "");

WraithModel::WraithModel()
{
    AssetType = WraithAssetType::Model;

    LodDistance = 100.0f;
    LodMaxDistance = 200.0f;
}

WraithModel::~WraithModel()
{
}

uint32_t WraithModel::BoneCount() const
{
    return (uint32_t)Bones.size();
}

uint32_t WraithModel::VertexCount() const
{
    uint32_t Buffer = 0;

    for (auto& Submesh : Submeshes)
    {
        Buffer += (uint32_t)Submesh.Verticies.size();
    }

    return Buffer;
}

uint32_t WraithModel::FaceCount() const
{
    uint32_t Buffer = 0;

    for (auto& Submesh : Submeshes)
    {
        Buffer += (uint32_t)Submesh.Faces.size();
    }

    return Buffer;
}

uint32_t WraithModel::SubmeshCount() const
{
    return (uint32_t)Submeshes.size();
}

uint32_t WraithModel::MaterialCount() const
{
    return (uint32_t)Materials.size();
}

WraithMaterial& WraithModel::AddMaterial()
{
    Materials.emplace_back();
    return Materials.back();
}

void WraithModel::AddMaterial(WraithMaterial& Material)
{
    Materials.push_back(std::move(Material));
}

WraithBone& WraithModel::AddBone()
{
    Bones.emplace_back();
    return Bones.back();
}

WraithSubmesh& WraithModel::AddSubmesh()
{
    Submeshes.emplace_back();
    return Submeshes.back();
}

void WraithModel::ScaleModel(float ScaleFactor)
{
    for (auto& Bone : Bones)
    {
        Bone.LocalPosition *= ScaleFactor;
        Bone.GlobalPosition *= ScaleFactor;
    }

    for (auto& Submesh : Submeshes)
    {
        Submesh.ScaleSubmesh(ScaleFactor);
    }
}

void WraithModel::PrepareSubmeshes(uint32_t SubmeshCount)
{
    Submeshes.reserve(SubmeshCount);
}

void WraithModel::PrepareBones(uint32_t BoneCount)
{
    Bones.reserve(BoneCount);
}

void WraithModel::GenerateLocalPositions(bool Translations, bool Rotations)
{
    auto BoneCount = (uint32_t)Bones.size();

    for (uint32_t i = 0; i < BoneCount; i++)
    {
        if (Bones[i].BoneParent != -1)
        {
            if (Translations)
            {
                Matrix ParentGlobalMatrix = Matrix::CreateFromQuaternion(~Bones[Bones[i].BoneParent].GlobalRotation);
                Bones[i].LocalPosition = Matrix::TransformVector(Bones[i].GlobalPosition - Bones[Bones[i].BoneParent].GlobalPosition, ParentGlobalMatrix);
            }

            // Local rotation is inverse parent global * our global
            if (Rotations) { Bones[i].LocalRotation = (~Bones[Bones[i].BoneParent].GlobalRotation * Bones[i].GlobalRotation); }
        }
        else
        {
            if (Translations) { Bones[i].LocalPosition = Bones[i].GlobalPosition; }
            if (Rotations) { Bones[i].LocalRotation = Bones[i].GlobalRotation; }
        }
    }
}

namespace
{
    Vector3 Rotate(const Quaternion& Q, const Vector3& V) { return Matrix::TransformVector(V, Matrix::CreateFromQuaternion(Q)); }

}

namespace SkeletonBind
{
    Vector3 Move::Turn(const Vector3& V) const { return Rotate(Rot, V); }
    Vector3 Move::Apply(const Vector3& P) const { return Rotate(Rot, P) + By; }

    std::vector<Move> Onto(const std::vector<Bone>& Into, const std::vector<Bone>& Part)
    {
        std::unordered_map<std::string, size_t> BoneOf;
        for (size_t B = 0; B < Into.size(); B++) BoneOf.try_emplace(Into[B].Name, B);
        std::vector<Move> Out(Part.size());
        std::vector<bool> Placed(Part.size());
        const Move* First = nullptr;
        for (size_t B = 0; B < Part.size(); B++)
        {
            const Bone& From = Part[B];
            if (const auto It = BoneOf.find(From.Name); It != BoneOf.end())
            {
                const Bone& To = Into[It->second];
                Out[B].Rot = To.Rotation * ~From.Rotation;
                Out[B].By = To.Position - Rotate(Out[B].Rot, From.Position);
                Placed[B] = true;
                if (First == nullptr) First = &Out[B];
            }
            else if (From.Parent >= 0 && (size_t)From.Parent < B && Placed[(size_t)From.Parent]) Out[B] = Out[(size_t)From.Parent], Placed[B] = true;
        }
        if (First != nullptr)
            for (size_t B = 0; B < Part.size(); B++)
                if (!Placed[B]) Out[B] = *First;
        return Out;
    }

    bool Fits(const std::vector<std::string>& Body, const std::vector<std::string>& Piece)
    {
        if (Body.empty() || Piece.empty()) return false;
        if (Piece.front() != Body.front()) return std::find(Body.begin(), Body.end(), Piece.front()) != Body.end();
        // the same root (a gun's sight): every bone it has the body's, far fewer of them, more than the scene's origin
        if (Piece.size() * 2 >= Body.size() || (Piece.size() == 1 && Piece.front() == "tag_origin")) return false;
        return std::all_of(Piece.begin(), Piece.end(), [&](const std::string& B) { return std::find(Body.begin(), Body.end(), B) != Body.end(); });
    }
}

namespace
{
    std::vector<SkeletonBind::Bone> BindOf(const WraithModel& Model)
    {
        std::vector<SkeletonBind::Bone> Out;
        Out.reserve(Model.Bones.size());
        for (const WraithBone& B : Model.Bones) Out.push_back({ B.TagName, B.BoneParent, B.GlobalPosition, B.GlobalRotation });
        return Out;
    }

    // Part's mesh and bones moved onto Into's bind pose (WraithModel::Join's Rebind)
    void RebindPart(const WraithModel& Into, WraithModel& Part)
    {
        const std::vector<SkeletonBind::Move> By = SkeletonBind::Onto(BindOf(Into), BindOf(Part));
        for (WraithSubmesh& Sub : Part.Submeshes)
            for (WraithVertex& V : Sub.Verticies)
            {
                Vector3 P{ 0, 0, 0 }, N{ 0, 0, 0 };
                float Total = 0;
                for (const WraithVertexWeight& W : V.Weights)
                {
                    if (W.BoneIndex >= By.size() || W.Weight <= 0) continue;
                    P = P + By[W.BoneIndex].Apply(V.Position) * W.Weight;
                    N = N + By[W.BoneIndex].Turn(V.Normal) * W.Weight;
                    Total += W.Weight;
                }
                if (Total <= 0) continue;
                // blend shape deltas turn with the vertex's first bone
                const SkeletonBind::Move& First = By[V.Weights[0].BoneIndex < By.size() ? V.Weights[0].BoneIndex : 0];
                for (auto& [Shape, Delta] : V.BlendShapeDeltas) Delta = First.Turn(Delta);
                V.Position = P * (1.0f / Total);
                if (N.Length() > 0) V.Normal = N.GetNormalized();
            }
        for (size_t B = 0; B < Part.Bones.size(); B++)
        {
            WraithBone& Bone = Part.Bones[B];
            Bone.GlobalPosition = By[B].Apply(Bone.GlobalPosition);
            Bone.GlobalRotation = By[B].Rot * Bone.GlobalRotation;
        }
    }
}

size_t WraithModel::Join(WraithModel& Part, std::vector<int32_t>* MaterialOf, std::vector<bool>* NewMaterial, bool Rebind)
{
    // this model's bones and materials by name, the first of a name kept
    std::unordered_map<std::string, uint32_t> BoneOf, MaterialAt;
    for (size_t B = 0; B < Bones.size(); B++) BoneOf.try_emplace(Bones[B].TagName, (uint32_t)B);
    for (size_t M = 0; M < Materials.size(); M++) MaterialAt.try_emplace(Materials[M].MaterialName, (uint32_t)M);
    if (Rebind && !Bones.empty() && !Part.Bones.empty()) RebindPart(*this, Part);
    const size_t BonesBefore = Bones.size();
    size_t Appended = 0;
    std::vector<uint32_t> BoneMap(Part.Bones.size());
    for (size_t B = 0; B < Part.Bones.size(); B++)
    {
        const WraithBone& Bone = Part.Bones[B];
        if (const auto It = BoneOf.find(Bone.TagName); It != BoneOf.end())
        {
            BoneMap[B] = It->second;
            continue;
        }
        BoneMap[B] = (uint32_t)Bones.size();
        BoneOf.emplace(Bone.TagName, BoneMap[B]);
        WraithBone Copy = Bone;
        Copy.BoneParent = Bone.BoneParent >= 0 && (size_t)Bone.BoneParent < B ? (int32_t)BoneMap[(size_t)Bone.BoneParent] : -1;
        Bones.push_back(Copy);
        Appended++;
    }
    std::vector<int32_t> MaterialMap(Part.Materials.size());
    if (NewMaterial != nullptr) NewMaterial->assign(Part.Materials.size(), false);
    for (size_t M = 0; M < Part.Materials.size(); M++)
    {
        const auto [It, New] = MaterialAt.try_emplace(Part.Materials[M].MaterialName, (uint32_t)Materials.size());
        MaterialMap[M] = (int32_t)It->second;
        if (!New) continue;
        Materials.push_back(Part.Materials[M]);
        if (NewMaterial != nullptr) (*NewMaterial)[M] = true;
    }
    for (WraithSubmesh& Sub : Part.Submeshes)
    {
        for (WraithVertex& V : Sub.Verticies)
            for (WraithVertexWeight& W : V.Weights)
                if (W.BoneIndex < BoneMap.size()) W.BoneIndex = BoneMap[W.BoneIndex];
        for (int32_t& M : Sub.MaterialIndicies)
            if (M >= 0 && (size_t)M < MaterialMap.size()) M = MaterialMap[(size_t)M];
        Submeshes.push_back(std::move(Sub));
    }
    Part.Submeshes.clear();
    // the appended bones' local transforms, from their (rebound) globals under their new parents
    if (Rebind)
        for (size_t B = BonesBefore; B < Bones.size(); B++)
        {
            WraithBone& Bone = Bones[B];
            if (Bone.BoneParent < 0)
            {
                Bone.LocalPosition = Bone.GlobalPosition, Bone.LocalRotation = Bone.GlobalRotation;
                continue;
            }
            const WraithBone& Parent = Bones[(size_t)Bone.BoneParent];
            Bone.LocalPosition = Rotate(~Parent.GlobalRotation, Bone.GlobalPosition - Parent.GlobalPosition);
            Bone.LocalRotation = ~Parent.GlobalRotation * Bone.GlobalRotation;
        }
    if (MaterialOf != nullptr) *MaterialOf = std::move(MaterialMap);
    return Appended;
}
