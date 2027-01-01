#include "stdafx.h"

// What a zone names only and other zones of the install hold (IWZone.h, ZonesHolding): the zones
// the install index says hold it, and their material books.

#include "Games/IW/IWZone.h"

#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Games/Common/StringCipher.h"
#include "Games/IW/IwBesideZones.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;

bool IWZone::ZonesHolding(size_t Count, const std::function<std::vector<size_t>(const DiskGame::ZoneIndex& Index, size_t K)>& Find,
                          bool First, std::vector<std::string>& Paths, size_t& NotIndexed)
{
    if (Owner == nullptr || Install.empty()) return false;
    std::string Error;
    Park();
    const auto Index = DiskGame::ZoneIndex::For(*Owner, Options, Install, IndexKey(), nullptr, nullptr, Error);
    Resume();
    if (!Index) return false;
    const std::string Self = ExportNaming::Lower(Name());
    const auto Other = [&](size_t Z) { return ExportNaming::Lower(fs::path(Index->Zones()[Z]).stem().string()) != Self; };
    std::vector<size_t> Zones;
    if (First)
        for (size_t K = 0; K < Count; K++)
        {
            const auto In = Find(*Index, K);
            const auto It = std::find_if(In.begin(), In.end(), Other);
            if (It == In.end()) NotIndexed++;
            else if (std::find(Zones.begin(), Zones.end(), *It) == Zones.end()) Zones.push_back(*It);
        }
    else
    {
        std::map<size_t, std::set<size_t>> Gives;
        std::set<size_t> Left;
        for (size_t K = 0; K < Count; K++)
        {
            Left.insert(K);
            for (const size_t Z : Find(*Index, K))
                if (Other(Z)) Gives[Z].insert(K);
        }
        Zones = IwBeside::Cover(std::move(Gives), Left);
        NotIndexed += Left.size();
    }
    for (const size_t Z : Zones)
    {
        std::vector<std::string> Found;
        std::string Why;
        if (Owner->ResolveZones(Install, { Index->Zones()[Z] }, Options, Found, Why) && !Found.empty()) Paths.push_back(Found.front());
    }
    return true;
}

uint64_t IWZone::SurfsKey(const std::string& Name) { return ExportNaming::Fnv1a(ExportNaming::Lower(Name)); }

void IWZone::SurfsParts(const LodLayout& L, std::vector<std::pair<std::string, uint64_t>>& Out) const
{
    for (const auto& I : Walk().Instances)
        if (OwnerIs(I, "xmodelsurfs") && Off(PointerAt(I.Pos + L.ModelSurfsSurfs)) >= 0)
            if (const std::string N = StringAt(PointerAt(I.Pos)); !N.empty() && N[0] != ',') Out.emplace_back("xmodelsurfs", SurfsKey(N));
}

IWZone::LodList IWZone::LodsElsewhere(const LodLayout& L, const std::function<bool(int64_t Model)>& Wanted)
{
    LodList Lods;
    for (const auto& I : Walk().Instances)
    {
        if (!OwnerIs(I, L.Owner) || !Wanted(I.Pos)) continue;
        const int64_t N = std::min<int64_t>(At<uint8_t>(Image(), I.Pos + L.LodCount), L.MaxLods);
        for (int64_t Lod = 0; Lod < N; Lod++)
        {
            const int64_t Base = I.Pos + L.Lods + Lod * L.LodSize;
            const uint64_t ModelSurfs = PointerAt(Base + L.LodModelSurfs);
            if (!Live().Contains(ModelSurfs) || Live().Contains(PointerAt(Base + L.LodSurfs))) continue;
            if (const std::string Name = StringAt(PointerAt(Off(ModelSurfs))); Name.size() > 1 && Name[0] == ',')
                Lods.emplace_back(Base, SurfsKey(Name.substr(1)));
        }
    }
    return Lods;
}

size_t IWZone::LinkLods(const LodLayout& L, const IwBeside::Set& From, const LodList& Lods)
{
    // each xmodelsurfs with surfaces in From's zones, by key: its served address and its surfaces'
    const auto Text = [&From](uint64_t Address) {
        std::string S;
        for (const uint8_t* P; S.size() < 1024 && (P = From.Locate(Address + S.size(), 1)) != nullptr && *P != 0;) S.push_back((char)*P);
        return S;
    };
    std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> Meshes;
    for (const auto& Z : From.All())
        for (const auto& I : Z->R.Instances)
            if (I.Owner < Z->R.OwnerNames.size() && Z->R.OwnerNames[I.Owner] == "xmodelsurfs" &&
                (uint64_t)I.Pos + L.ModelSurfsSurfs + 8 <= Z->Bytes.size())
                if (const uint64_t Surfs = ExportNaming::At<uint64_t>(Z->Bytes, I.Pos + L.ModelSurfsSurfs); From.Locate(Surfs, 1) != nullptr)
                    if (const std::string Name = Text(ExportNaming::At<uint64_t>(Z->Bytes, I.Pos)); !Name.empty() && Name[0] != ',')
                        Meshes.try_emplace(SurfsKey(Name), Z->Base + (uint64_t)I.Pos, Surfs);
    size_t Linked = 0;
    for (const auto& [Base, Key] : Lods)
    {
        const auto It = Meshes.find(Key);
        if (It == Meshes.end()) continue;
        Live().Poke((uint64_t)(Base + L.LodModelSurfs), It->second.first);
        Live().Poke((uint64_t)(Base + L.LodSurfs), It->second.second);
        Linked++;
    }
    return Linked;
}

void IWZone::LoadMeshesBeside(const LodLayout& L, const std::function<bool(int64_t Model)>& Wanted, uint64_t Above)
{
    if (MeshZonesTried) return;
    MeshZonesTried = true;
    const LodList Lods = LodsElsewhere(L, Wanted);
    Counter("model_lods_elsewhere") += Lods.size();
    if (Lods.empty()) return;
    std::set<uint64_t> Named;
    for (const auto& Lod : Lods) Named.insert(Lod.second);
    const std::vector<uint64_t> Keys(Named.begin(), Named.end());
    std::vector<std::string> Paths;
    size_t NotIndexed = 0;
    if (!ZonesHolding(Keys.size(), [&](const DiskGame::ZoneIndex& Index, size_t K) { return Index.PartIn("xmodelsurfs", Keys[K]); }, false, Paths,
                      NotIndexed))
    {
        Counter("model_lods_no_index")++;
        return;
    }
    Counter("model_meshes_not_indexed") += NotIndexed;
    std::string ProfileError;
    const auto* Loaded = ExportWriters::ZoneProfile(Profile(), ProfileError);
    if (Loaded == nullptr || Paths.empty()) return;
    std::map<std::string, size_t> Counts;
    MeshZones.Load(Paths, *Loaded, std::max<uint64_t>(Live().Origin() + Image().size(), Above), Counts);
    for (const auto& [K, N] : Counts) Counter(K) += N;
    Counter("model_lods_beside") += LinkLods(L, MeshZones, Lods);
    MeshZones.Serve();
}

std::unique_ptr<IWMaterialBooks::Lookup> IWZone::MaterialBooks(const IWMaterialBooks::Layout& L, std::vector<std::string> Paths) const
{
    const fs::path Cache = !Options.Cache.empty() ? fs::path(Options.Cache) : fs::temp_directory_path() / "greyhound_books";
    std::vector<fs::path> Files(Paths.begin(), Paths.end());
    return std::make_unique<IWMaterialBooks::Lookup>(L, (Cache / (std::string(L.Profile) + "_materials")).string(), [Files] { return Files; });
}

std::vector<std::string> IWZone::MaterialHeaders() const
{
    std::set<std::string> Defined;
    std::map<std::string, std::string> Headers;   // lower-case -> as named
    for (const auto& I : Walk().Instances)
        if (OwnerIs(I, "material"))
        {
            const std::string N = AssetName(DiskGame::Kind::Material, I.Pos);
            if (!IsReference(DiskGame::Kind::Material, N, I.Pos)) Defined.insert(ExportNaming::Lower(N));
            else if (const std::string R = Referenced(DiskGame::Kind::Material, N); !R.empty()) Headers.emplace(ExportNaming::Lower(R), R);
        }
    std::vector<std::string> Out;
    for (const auto& [Lower, Name] : Headers)
        if (!Defined.count(Lower)) Out.push_back(Name);
    return Out;
}

void IWZone::BookMaterialsElsewhere(size_t Count, const std::function<std::vector<size_t>(const DiskGame::ZoneIndex& Index, size_t K)>& Find,
                                    bool First, const IWMaterialBooks::Layout& L)
{
    if (Count == 0) return;
    std::vector<std::string> Paths;
    if (!ZonesHolding(Count, Find, First, Paths, MaterialsNotIndexed))
    {
        Counter("materials_elsewhere_no_index") += Count;
        return;
    }
    MaterialsElsewhere = MaterialBooks(L, std::move(Paths));
}

void IWZone::Measures(DiskGame::Totals& T) const
{
    ZonekitZone::Measures(T);
    if (MaterialsElsewhere) MaterialsElsewhere->Measure(T, "materials_from_other_zones", "materials_in_no_other_zone");
    if (MaterialsNotIndexed) T.Counters["materials_not_indexed"] += MaterialsNotIndexed;
}

bool IWZone::HashedImagesElsewhere(const std::string& Hash, IWMaterialBooks::ImageList& Out, const std::function<std::string(uint64_t)>& Named) const
{
    if (MaterialsElsewhere == nullptr || !MaterialsElsewhere->Find(Hash, Out)) return false;
    for (auto& [Semantic, Name] : Out) Name = Named(std::stoull(Name, nullptr, 16));
    std::erase_if(Out, [](const auto& I) { return I.second.starts_with('$'); });
    return true;
}

bool IWZone::CipherDecrypt(const std::string& Raw, std::string& Text, bool* Sure) const
{
    std::string Error;
    const auto* Tables = ExportWriters::ZoneProfile(Profile(), Error);
    const auto* Cipher = Tables != nullptr ? StringCipher::Load(Tables->Profile.Dir, Error) : nullptr;
    return StringCipher::Decrypt(Cipher, Raw, Text, Sure);
}

bool IWZone::LocalizedText(const std::string& Raw, std::string& Text) const
{
    bool Sure = true;
    if (!CipherDecrypt(Raw, Text, &Sure))
    {
        Text.clear();
        return false;
    }
    if (!CipherRebuilt() || StringCipher::Trusted(Raw, Text, Sure)) return true;
    const_cast<IWZone*>(this)->Counter(Sure ? "localize_hash_failed" : "localize_guessed")++;
    Text.clear();
    return false;
}

bool IWZone::CipherRebuilt() const
{
    std::string Error;
    const auto* Tables = ExportWriters::ZoneProfile(Profile(), Error);
    return Tables != nullptr && !StringCipher::Exact(Tables->Profile.Dir);
}
