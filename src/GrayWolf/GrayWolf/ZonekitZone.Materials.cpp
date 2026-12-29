#include "stdafx.h"

// A model's name-only material headers (",name": no image slot), given the images of the material
// they stand for: this zone's own, or another zone's (Context::MaterialsElsewhere, the install
// index's), read by the game's live material reader (ZonekitZone::ReadsMaterials). The game swaps
// a header for that material once loaded; the readers, reading the header, see no image.
// The camo kind (ExportsCamos): each weapon camo's images, slot by slot, and the images written.

#include "ZonekitZone.h"

#include "CoDAssets.h"
#include "CoDAssetType.h"
#include "CoDXModelTranslator.h"
#include "LiveExport.h"
#include "MaterialDescription.h"
#include "ExportNaming.h"
#include "ExportWriters.h"

#include <nlohmann/json.hpp>

#include <exception>
#include <filesystem>
#include <format>
#include <unordered_map>

namespace
{
    // a material as the readers name it (",mc/mtl_x" and "mtl_x" alike): no ',', no folder, lower case
    std::string Key(std::string N)
    {
        if (!N.empty() && N[0] == ',') N.erase(0, 1);
        if (const auto Slash = N.find_last_of("/\\"); Slash != std::string::npos) N.erase(0, Slash + 1);
        if (!N.empty() && N[0] == ',') N.erase(0, 1);
        return ExportNaming::Lower(N);
    }
}

bool ZonekitZone::MaterialImages(DiskGame::MaterialBook& Out)
{
    using DiskGame::Kind;
    if (!MaterialOf || MaterialType == nullptr || !Session) return false;
    for (const auto& I : R.Instances)
    {
        if (!OwnerIs(I, MaterialType)) continue;
        const std::string N = AssetName(Kind::Material, I.Pos);
        if (N.empty() || IsReference(Kind::Material, N, I.Pos) || Out.count(N)) continue;
        XMaterial_t M(0);
        try
        {
            M = MaterialOf(Live().Addr((uint64_t)I.Pos));
        }
        catch (const std::exception&)
        {
            continue;
        }
        DiskGame::BookedMaterial& Booked = Out[N];
        Booked.NoDraw = M.NoDraw;
        if (BooksShading()) Booked.Techset = M.TechsetName, Booked.Constants = M.Constants;
        for (const XImage_t& Image : M.Images)
        {
            std::string Name = Image.ImageName;
            if (!Name.empty() && Name[0] == ',') Name.erase(0, 1);
            if (!Name.empty()) Booked.Images.push_back({ (uint8_t)Image.ImageUsage, Image.SemanticHash, std::move(Name) });
        }
    }
    return true;
}

std::function<void(XMaterial_t& Material)> ZonekitZone::HeaderFiller(const DiskGame::Context& C)
{
    using DiskGame::Kind;
    if (!MaterialOf || MaterialType == nullptr) return nullptr;
    std::set<std::string> Defined, Headers;
    for (const auto& I : R.Instances)
    {
        if (!OwnerIs(I, MaterialType)) continue;
        const std::string N = AssetName(Kind::Material, I.Pos);
        if (!IsReference(Kind::Material, N, I.Pos)) Defined.insert(ExportNaming::Lower(N));
        else if (std::string H = Referenced(Kind::Material, N); !H.empty()) Headers.insert(std::move(H));
    }
    std::set<std::string> Here, Elsewhere;
    for (const auto& H : Headers) (Defined.count(ExportNaming::Lower(H)) ? Here : Elsewhere).insert(H);
    if (Here.empty() && Elsewhere.empty()) return nullptr;
    DiskGame::MaterialBook Book;
    if (!Here.empty())
    {
        DiskGame::MaterialBook Own;
        MaterialImages(Own);
        for (auto& [N, M] : Own)
            if (Here.count(N)) Book[N] = std::move(M);
    }
    // (another zone may be opened meanwhile, this one parked and resumed)
    if (!Elsewhere.empty() && C.MaterialsElsewhere) C.MaterialsElsewhere(*this, Elsewhere, Book);
    auto ByKey = std::make_shared<std::unordered_map<std::string, DiskGame::BookedMaterial>>();
    // by its whole name, and by the name alone for a reader that keeps no more (an '@' is no part of a name)
    const auto Whole = [](const std::string& N) { return "@" + ExportNaming::Lower(!N.empty() && N[0] == ',' ? N.substr(1) : N); };
    for (auto& [N, M] : Book)
        if (M.NoDraw || !M.Images.empty())
        {
            ByKey->try_emplace(Whole(N), M);
            ByKey->try_emplace(Key(N), std::move(M));
        }
    Counter("material_headers") += Headers.size();
    if (ByKey->empty()) return nullptr;
    return [this, ByKey, Whole](XMaterial_t& M) {
        auto It = M.AssetName.empty() ? ByKey->end() : ByKey->find(Whole(M.AssetName));
        if (It == ByKey->end()) It = ByKey->find(Key(M.MaterialName));
        if (It == ByKey->end()) return;
        M.NoDraw = It->second.NoDraw;
        if (!It->second.Techset.empty()) M.TechsetName = It->second.Techset, M.Constants = It->second.Constants;
        for (const auto& I : It->second.Images) M.Images.emplace_back((ImageUsageType)I.Usage, I.Hash, ExportWriters::ImageElsewhere, I.Image);
        Counter("model_materials_from_headers")++;
    };
}

std::vector<Materials::Source> ZonekitZone::MaterialsOf(const std::string& Model)
{
    using DiskGame::Kind;
    std::vector<Materials::Source> Out;
    for (const auto& I : R.Instances)
    {
        if (!OwnerIs(I, ModelType())) continue;
        const std::string Name = AssetName(Kind::Model, I.Pos);
        if (Name != Model || IsReference(Kind::Model, Name, I.Pos)) continue;
        CoDModel_t M;
        M.AssetName = Name;
        M.AssetPointer = Live().Addr((uint64_t)I.Pos);
        const auto Read = LiveExport::ReadModel(&M);
        const int32_t Lod = Read ? CoDXModelTranslator::CalculateBiggestLodIndex(Read) : -1;
        if (Lod < 0) return Out;
        for (const auto& Mat : Read->ModelLods[(size_t)Lod].Materials)
            if (Materials::Source S = LiveExport::SourceOf(Mat);
                std::none_of(Out.begin(), Out.end(), [&](const auto& O) { return O.Name == S.Name; })) Out.push_back(std::move(S));
        break;
    }
    return Out;
}

void ZonekitZone::ExportsCamos(CamoLayout L)
{
    CamoType = L.Type;
    CamoItemAt = L.ItemAt;
    Exports(DiskGame::Kind::Camo, [this, L = std::move(L)](const DiskGame::Context& C, DiskGame::Totals& T) {
        using DiskGame::Kind;
        using Json = nlohmann::ordered_json;
        namespace fs = std::filesystem;
        auto& Kt = T.Kinds[Kind::Camo];
        constexpr uint64_t IdBits = 0x7FFFFFFFFFFFFFFFull;
        const auto& Img = Image();
        const auto Named = [&](const std::string& Type, uint64_t Hash) {
            return L.HashName ? L.HashName(Type, Hash & IdBits) : std::format("{}_{:x}", Type, Hash & IdBits);
        };
        std::vector<std::pair<int64_t, std::string>> Found;
        std::set<std::string> Seen;
        std::map<uint64_t, std::string> Ids;
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, L.Type)) continue;
            std::string Name = AssetName(Kind::Camo, I.Pos);
            if (Name.empty() || IsReference(Kind::Camo, Name, I.Pos) || !C.Wants(Kind::Camo, Name) || !Seen.insert(ExportNaming::Lower(Name)).second) continue;
            Ids.emplace(At<uint64_t>(Img, I.Pos) & IdBits, Name);
            Found.emplace_back(I.Pos, std::move(Name));
        }
        if (Found.empty()) return;
        std::map<uint64_t, Json> Facts;
        if (L.Describe) L.Describe(Ids, Facts);
        const fs::path Dir = C.OnTree ? fs::path() : fs::path(C.KindDir(Kind::Camo));
        std::set<std::string> Images;
        for (size_t N = 0; N < Found.size(); N++)
        {
            const auto& [Pos, Name] = Found[N];
            if (!C.Advance(N, Found.size(), Name)) break;
            Kt.Seen++;
            const uint64_t Id = At<uint64_t>(Img, Pos) & IdBits;
            Json J;
            J["name"] = Name;
            J["id"] = std::format("{:016x}", Id);
            J["zone"] = ZoneName;
            if (!L.Hashed) J.erase("id");
            // each slot holding an image: in this zone, in a zone served beside it, or (bit 63) its hash alone;
            // the fixed slots, or the list's records {semantic, image}
            struct SlotAt { int64_t Offset; int64_t Index; uint64_t Field; int64_t Semantic; };
            std::vector<SlotAt> Fields;
            if (L.ImageList >= 0)
            {
                const int64_t List = Off(PointerAt(Pos + L.ImageList));
                const uint32_t Count = List >= 0 ? At<uint32_t>(Img, Pos + L.ImageListCount) : 0;
                for (uint32_t K = 0; K < Count && K < 256; K++)
                {
                    const int64_t Rec = List + (int64_t)K * L.ImageStride;
                    Fields.push_back({ Rec - List, K, PointerAt(Rec + L.ImageRecordImage), (int64_t)At<uint32_t>(Img, Rec + L.ImageSemantic) });
                }
            }
            else
                for (int64_t At0 = L.ImagesFrom; At0 < L.ImagesTo; At0 += 8) Fields.push_back({ At0, (At0 - L.ImagesFrom) / 8, PointerAt(Pos + At0), -1 });
            Json Slots = Json::array();
            for (const auto& [At0, Index, Field, Semantic] : Fields)
            {
                if (Field == 0) continue;
                const int64_t Here = Off(Field);
                uint64_t Hash = 0;
                uint32_t Width = 0, Height = 0, Format = 0;
                const char* Where = "hash";
                std::string Image;
                if (Here >= 0)
                {
                    Hash = At<uint64_t>(Img, Here + L.ImageHash) & IdBits, Width = At<uint16_t>(Img, Here + L.ImageWidth),
                    Height = At<uint16_t>(Img, Here + L.ImageHeight), Format = At<uint8_t>(Img, Here + L.ImageFormat);
                    Where = Width != 0 ? "zone" : "named";
                    Image = AssetName(Kind::Image, Here);
                    if (!L.Hashed)
                    {
                        Where = IsReference(Kind::Image, Image, Here) ? "named" : "zone";
                        Image = Referenced(Kind::Image, Image);
                        Hash = Image.empty() ? 0 : 1;
                        if (L.FullSize)
                            if (const auto [W, H] = L.FullSize(Here); W != 0 && H != 0) Width = W, Height = H;
                    }
                }
                else if (Field >> 63) Hash = Field & IdBits;
                else
                {
                    auto& Game = *CoDAssets::GameInstance;
                    Hash = Game.Read<uint64_t>(Field + L.ImageHash) & IdBits, Width = Game.Read<uint16_t>(Field + L.ImageWidth),
                    Height = Game.Read<uint16_t>(Field + L.ImageHeight), Format = Game.Read<uint8_t>(Field + L.ImageFormat);
                    Where = "beside";
                    if (!L.Hashed)
                    {
                        Image = Referenced(Kind::Image, Game.ReadNullTerminatedString(Game.Read<uint64_t>(Field)));
                        Hash = Image.empty() ? 0 : 1;
                    }
                }
                if (Hash == 0) continue;
                if (Image.empty()) Image = Named("image", Hash);
                Json S;
                S["offset"] = std::format("0x{:04x}", At0);
                S["slot"] = Index;
                if (Semantic >= 0) S["semantic"] = std::format("{:08x}", (uint32_t)Semantic);
                S["image"] = Image;
                if (L.Hashed) S["image_id"] = std::format("{:016x}", Hash);
                S["width"] = Width;
                S["height"] = Height;
                S["format"] = Format;
                S["where"] = Where;
                Slots.push_back(std::move(S));
                Images.insert(Image);
            }
            J["images"] = std::move(Slots);
            for (const auto& [Type, At0] : L.Assets)
            {
                const uint64_t Field = PointerAt(Pos + At0);
                const int64_t Here = Off(Field);
                if (!L.Hashed)
                {
                    // by its name (a header's without the ","), in this zone or beside it
                    std::string Asset = Here >= 0 ? StringAt(PointerAt(Here))
                                      : Field != 0 && CoDAssets::GameInstance != nullptr
                                          ? CoDAssets::GameInstance->ReadNullTerminatedString(CoDAssets::GameInstance->Read<uint64_t>(Field))
                                          : std::string();
                    if (!Asset.empty() && Asset[0] == ',') Asset.erase(0, 1);
                    if (!Asset.empty()) J[Type] = std::move(Asset);
                    continue;
                }
                const uint64_t Hash = Here >= 0 ? At<uint64_t>(Img, Here) : (Field >> 63) ? Field : 0;
                if ((Hash & IdBits) != 0) J[Type] = Named(Type, Hash);
            }
            if (L.Extra) L.Extra(Pos, J);
            if (const auto It = Facts.find(Id); It != Facts.end())
                for (const auto& [K, V] : It->second.items()) J[K] = V;
            if (C.OnTree)
            {
                C.OnTree(Name, J);
                continue;
            }
            const std::string Text = J.dump(1, '\t', false, nlohmann::json::error_handler_t::replace) + "\n";
            if (ExportWriters::WriteBytes(Dir / (ExportNaming::SafeFileName(Name) + ".json"), reinterpret_cast<const uint8_t*>(Text.data()), Text.size()))
                Kt.Written++;
            else T.Fail(ZoneName, Kind::Camo, Name, "write failed");
        }
        C.Advance(Found.size(), Found.size());
        if (C.OnTree) return;
        Counter("camo_images") += Images.size();
        // their images, as a material's: this zone's, the others needed from where they are
        ExportMaterialImages(std::move(Images), C, T);
    });
}
