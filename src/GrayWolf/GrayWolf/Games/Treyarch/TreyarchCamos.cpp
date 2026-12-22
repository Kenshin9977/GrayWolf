#include "stdafx.h"

#include "Games/Treyarch/TreyarchCamos.h"

#include "AppLog.h"
#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "GameReaders.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_set>

namespace Treyarch
{
namespace
{
    namespace fs = std::filesystem;
    using DiskGame::Kind;

    // what a part holds and how: another number has the kept ones read again, but those of Unlooked, the same without
    // Looks, which are worked out as they are loaded. To raise when what LookOf says of a material changes (a camo's
    // stage, a constant found to move it)
    constexpr int Reading = 2, Unlooked = 1;

    template<class T> std::vector<uint8_t> BytesOf(const T* At, size_t Count)
    {
        std::vector<uint8_t> Out(Count * sizeof(T));
        if (!Out.empty()) std::memcpy(Out.data(), At, Out.size());
        return Out;
    }
    template<class T> uint32_t Interned(std::map<std::vector<uint8_t>, uint32_t>& Ids, std::vector<T>& All, std::vector<uint8_t> Key, const T& Value)
    {
        const auto [It, New] = Ids.try_emplace(std::move(Key), (uint32_t)All.size());
        if (New) All.push_back(Value);
        return It->second;
    }

    // a part's file: Key and a line feed, then its lists, each a count and its entries
    struct Writer
    {
        std::string Out;
        template<class T> void Put(const T& V) { Out.append(reinterpret_cast<const char*>(&V), sizeof(T)); }
        void Text(const std::string& S) { Put((uint32_t)S.size()), Out += S; }
        template<class T> void Plain(const std::vector<T>& V)
        {
            Put((uint32_t)V.size());
            if (!V.empty()) Out.append(reinterpret_cast<const char*>(V.data()), V.size() * sizeof(T));
        }
    };
    struct Reader
    {
        const std::string& In;
        size_t At = 0;
        bool Good = true;
        bool Has(size_t N) { return Good = Good && N <= In.size() - At; }
        template<class T> T Get()
        {
            T V{};
            if (Has(sizeof(T))) std::memcpy(&V, In.data() + At, sizeof(T)), At += sizeof(T);
            return V;
        }
        std::string Text()
        {
            const uint32_t N = Get<uint32_t>();
            if (!Has(N)) return {};
            At += N;
            return In.substr(At - N, N);
        }
        template<class T> std::vector<T> Plain()
        {
            const uint32_t N = Get<uint32_t>();
            if (!Has((size_t)N * sizeof(T))) return {};
            std::vector<T> V(N);
            if (N) std::memcpy(V.data(), In.data() + At, N * sizeof(T)), At += N * sizeof(T);
            return V;
        }
        // Count entries by Each; a count past the file's bytes is a broken one
        template<class F> void List(F&& Each)
        {
            const uint32_t N = Get<uint32_t>();
            if (!Has(N)) return;
            for (uint32_t K = 0; K < N && Good; K++) Each();
        }
    };

    std::string Written(const CamoPart& P)
    {
        Writer W;
        W.Put((uint32_t)P.Camos.size());
        for (const auto& C : P.Camos) W.Put(C.Number), W.Text(C.Name), W.Put((uint8_t)C.Named);
        W.Put((uint32_t)P.Materials.size());
        for (const auto& M : P.Materials)
        {
            W.Text(M.Name), W.Text(M.Techset), W.Put((uint8_t)M.NoDraw);
            W.Put((uint32_t)M.Constants.size());
            for (const auto& B : M.Constants) W.Plain(B);
            W.Put((uint32_t)M.Images.size());
            for (const auto& I : M.Images) W.Text(I.Name), W.Put(I.Semantic), W.Put((uint8_t)I.Opaque);
        }
        W.Put((uint32_t)P.Names.size());
        for (const auto& N : P.Names) W.Text(N);
        W.Plain(P.Lays);
        W.Put((uint32_t)P.Grounds.size());
        for (const auto& G : P.Grounds) W.Plain(G);
        W.Put((uint32_t)P.Coats.size());
        for (const auto& C : P.Coats) W.Plain(C);
        W.Plain(P.Sets);
        W.Plain(P.Looks);
        return std::move(W.Out);
    }

    std::shared_ptr<CamoPart> Parsed(const std::string& Text, size_t At, bool Looked)
    {
        auto Out = std::make_shared<CamoPart>();
        Reader R{ Text, At };
        R.List([&] {
            auto& C = Out->Camos.emplace_back();
            C.Number = R.Get<uint32_t>(), C.Name = R.Text(), C.Named = R.Get<uint8_t>() != 0;
        });
        R.List([&] {
            auto& M = Out->Materials.emplace_back();
            M.Name = R.Text(), M.Techset = R.Text(), M.NoDraw = R.Get<uint8_t>() != 0;
            R.List([&] { M.Constants.push_back(R.Plain<uint8_t>()); });
            R.List([&] {
                auto& I = M.Images.emplace_back();
                I.Name = R.Text(), I.Semantic = R.Get<uint32_t>(), I.Opaque = R.Get<uint8_t>() != 0;
            });
        });
        Out->Names.clear();
        R.List([&] { Out->Names.push_back(R.Text()); });
        Out->Lays = R.Plain<CamoLay>();
        R.List([&] { Out->Grounds.push_back(R.Plain<CamoPart::Place>()); });
        R.List([&] { Out->Coats.push_back(R.Plain<uint32_t>()); });
        Out->Sets = R.Plain<CamoPart::Set>();
        if (Looked) Out->Looks = R.Plain<CamoPart::Seen>();
        // (every number in range: a file cut or changed is read again from its zone)
        for (const auto& G : Out->Grounds)
            for (const auto& P : G)
                R.Good = R.Good && std::max({ P.Base, P.Mask, P.Detail }) < Out->Names.size() && P.Lay < Out->Lays.size();
        for (const auto& C : Out->Coats)
            for (const uint32_t M : C) R.Good = R.Good && M < Out->Materials.size();
        for (const auto& S : Out->Sets)
            R.Good = R.Good && S.Ground < Out->Grounds.size() && S.Coat < Out->Coats.size() && Out->Grounds[S.Ground].size() == Out->Coats[S.Coat].size();
        return R.Good && R.At == Text.size() ? Out : nullptr;
    }

    // P's Looks
    void Look(CamoPart& P, const ICamoZone& By)
    {
        std::unordered_set<uint64_t> Coats, Done;
        for (const auto& S : P.Sets)
        {
            if (!Coats.insert((uint64_t)S.Camo << 32 | S.Coat).second) continue;
            for (const uint32_t M : P.Coats[S.Coat])
                if (!P.Materials[M].Images.empty() && Done.insert((uint64_t)S.Camo << 32 | M).second)
                {
                    const auto Is = By.LookOf(P.Materials[M], S.Camo);
                    P.Looks.push_back({ S.Camo, M, Is.Moves, Is.Whole });
                }
        }
    }

    std::string Stem(const std::string& Zone) { return ExportNaming::Lower(fs::path(Zone).stem().string()); }

    std::string PartFile(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Zone)
    {
        return DiskGame::KeptFile(Game, Options, Options.Install, ("." + Stem(Zone) + ".camos").c_str());
    }
    std::string PartKey(const DiskGame::ExportOptions& Options, const std::string& Zone, const std::string& ReaderKey, int Version = Reading)
    {
        return std::format("{} {} {}", Version, ReaderKey, DiskGame::ZoneFilesStamp(Options.Install, { Zone }));
    }
    void Save(const std::string& File, const std::string& Key, const CamoPart& P)
    {
        // (whole before it takes the file's name: another GrayWolf may read it)
        const std::string Part = std::format("{}.{}-{}", File, GetCurrentProcessId(), GetCurrentThreadId());
        std::error_code Ec;
        std::ofstream To(Part, std::ios::binary);
        const std::string Body = Written(P);
        To << Key << '\n';
        To.write(Body.data(), (std::streamsize)Body.size());
        To.close();
        if (To) fs::rename(Part, File, Ec);
        if (!To || Ec) fs::remove(Part, Ec);
    }
    // A zone's part as it is kept; null: not for the files as they are. By: a zone of the game, opened or not
    std::shared_ptr<CamoPart> Load(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Z, const std::string& ReaderKey,
                                   const ICamoZone& By)
    {
        const std::string File = PartFile(Game, Options, Z), Key = PartKey(Options, Z, ReaderKey);
        std::ifstream In(File, std::ios::binary | std::ios::ate);
        if (!In) return nullptr;
        std::string Text((size_t)std::max<std::streamoff>(In.tellg(), 0), '\0');
        In.seekg(0);
        if (!In.read(Text.data(), (std::streamsize)Text.size())) return nullptr;
        In.close();
        const auto Is = [&](const std::string& K) { return Text.size() > K.size() && Text.compare(0, K.size(), K) == 0 && Text[K.size()] == '\n'; };
        if (Is(Key)) return Parsed(Text, Key.size() + 1, true);
        const std::string Older = PartKey(Options, Z, ReaderKey, Unlooked);
        auto Out = Is(Older) ? Parsed(Text, Older.size() + 1, false) : nullptr;
        if (!Out) return nullptr;
        Look(*Out, By);
        Save(File, Key, *Out);
        return Out;
    }

    // the zones holding camos, core_common first: its names are the game's
    std::vector<std::string> ZonesOf(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options)
    {
        std::vector<std::string> Zones;
        std::string Why;
        if (Options.Install.empty() || !Game.IndexedZones(Options.Install, Options, Zones, Why)) return {};
        std::erase_if(Zones, [&](const std::string& Z) { return !Game.IndexRereads(Kind::Camo, Z); });
        std::stable_partition(Zones.begin(), Zones.end(), [](const std::string& Z) { return Stem(Z) == "core_common"; });
        return Zones;
    }
    CamoPart Whole(ICamoZone& Zone)
    {
        CamoPart Out = Zone.OwnCamos();
        Look(Out, Zone);
        return Out;
    }
    // A zone's part read from it, whole and alone, and kept; null when it does not read
    std::shared_ptr<CamoPart> ReadPart(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Z, const std::string& ReaderKey)
    {
        AppLog::Timer T("camos of " + Z);
        const DiskGame::PartialScope All(nullptr);
        DiskGame::ExportOptions Alone = Options;
        Alone.ZoneAlone = true;
        std::vector<std::string> Found;
        std::string Why;
        std::unique_ptr<DiskGame::IDiskZone> Zone;
        if (Game.ResolveZones(Options.Install, { Z }, Options, Found, Why) && !Found.empty()) Zone = Game.Open(Found.front(), Alone, Why);
        auto* From = dynamic_cast<ICamoZone*>(Zone.get());
        if (From == nullptr)
        {
            AppLog::Log().warn("camos: {}: {}", Z, Why);
            return nullptr;
        }
        auto Part = std::make_shared<CamoPart>(Whole(*From));
        Save(PartFile(Game, Options, Z), PartKey(Options, Z, ReaderKey), *Part);
        return Part;
    }

    // a name made of a hash when it was kept, by what the packages call it today
    void Renamed(std::string& Name, const CamoBook::Naming& Names)
    {
        for (const auto& [Prefix, Material] : { std::pair<const char*, bool>{ "xmaterial_", true }, { "ximage_", false } })
            if (Name.rfind(Prefix, 0) == 0)
                if (const std::string N = Names(std::strtoull(Name.c_str() + std::strlen(Prefix), nullptr, 16), Material); !N.empty())
                {
                    Name = N;
                    return;
                }
    }
}

bool CoveredWhole(const Materials::Source& Base, const char* Adapter)
{
    const bool Piece = Base.Name.find("wpn_t8_camo_") != std::string::npos || Base.Name.find("wpn_t9_camo_") != std::string::npos;
    return !Piece && Materials::AdapterFor(Adapter).Describe(Base).Alpha == Materials::AlphaMode::Opaque;
}

std::string MaskFile(const std::string& Record, const Materials::Source& Base, const char* Adapter)
{
    if (!Record.empty()) return Record;
    if (const auto* Own = Base.BySemantic(BaseMask); Own != nullptr) return Own->Path.substr(Own->Path.find_last_of("/\\") + 1);
    return CoveredWhole(Base, Adapter) ? WhiteMask : "$black";
}

CamoPart::Material PartMaterial(const XMaterial_t& M)
{
    CamoPart::Material Out;
    Out.Name = M.MaterialName, Out.Techset = M.TechsetName, Out.NoDraw = M.NoDraw, Out.Constants = M.Constants;
    for (const auto& I : M.Images) Out.Images.push_back({ I.ImageName, I.SemanticHash, false });
    return Out;
}

XMaterial_t ReaderMaterial(const CamoPart::Material& M, const std::function<uint64_t(const std::string&)>& Here)
{
    XMaterial_t Out(0);
    Out.MaterialName = M.Name, Out.TechsetName = M.Techset, Out.NoDraw = M.NoDraw, Out.Constants = M.Constants;
    for (const auto& I : M.Images) Out.Images.emplace_back(GameReaders::TreyarchSemanticUsage(I.Semantic), I.Semantic, Here(I.Name), I.Name);
    return Out;
}

uint32_t CamoPartMaker::NameOf(int64_t Pos, const std::function<std::string(int64_t)>& Of)
{
    if (Pos < 0) return 0;
    const auto [At, New] = NameAt.try_emplace(Pos, 0);
    if (!New) return At->second;
    std::string N = Of(Pos);
    if (N.empty()) return 0;
    const auto [Id, First] = NameIds.try_emplace(N, (uint32_t)Out.Names.size());
    if (First) Out.Names.push_back(std::move(N));
    return At->second = Id->second;
}

void CamoPartMaker::Add(uint32_t Camo, const std::vector<Raw>& Records)
{
    std::vector<CamoPart::Place> Ground;
    std::vector<uint32_t> Coat;
    for (const Raw& R : Records)
    {
        const uint32_t Base = R.Material < 0 ? 0 : NameOf(R.Base, BaseName);
        if (Base == 0) continue;
        const auto [It, New] = MaterialAt.try_emplace(R.Material, (uint32_t)Out.Materials.size());
        if (New) Out.Materials.push_back(Material(R.Material));
        const uint32_t Lay = Interned(LayIds, Out.Lays, BytesOf(&R.Lay, 1), R.Lay);
        Ground.push_back({ Base, NameOf(R.Mask, ImageName), NameOf(R.Detail, ImageName), Lay });
        Coat.push_back(It->second);
    }
    if (Ground.empty()) return;
    const uint32_t G = Interned(GroundIds, Out.Grounds, BytesOf(Ground.data(), Ground.size()), Ground);
    const uint32_t C = Interned(CoatIds, Out.Coats, BytesOf(Coat.data(), Coat.size()), Coat);
    Out.Sets.push_back({ Camo, G, C });
}

CamoBook::CamoBook(std::vector<std::shared_ptr<const CamoPart>> From)
{
    std::map<uint32_t, CamoPart::Camo> Known;
    for (auto& P : From)
    {
        Part& Q = Parts.emplace_back();
        Q.P = std::move(P);
        Q.SetsOn.resize(Q.P->Grounds.size());
        for (uint32_t S = 0; S < Q.P->Sets.size(); S++) Q.SetsOf[Q.P->Sets[S].Camo].push_back(S), Q.SetsOn[Q.P->Sets[S].Ground].push_back(S);
        for (uint32_t G = 0; G < Q.P->Grounds.size(); G++)
            for (const auto& Pl : Q.P->Grounds[G])
                if (auto& L = Q.Over[Q.P->Names[Pl.Base]]; L.empty() || L.back() != G) L.push_back(G);
        for (const auto& L : Q.P->Looks) Q.Looks.emplace((uint64_t)L.Camo << 32 | L.Material, CamoPart::Look{ L.Moves != 0, L.Whole != 0 });
        for (const auto& M : Q.P->Materials)
            if (!M.Images.empty()) Defined.try_emplace(M.Name, &M);
        for (const auto& C : Q.P->Camos)
            if (const auto [It, New] = Known.try_emplace(C.Number, C); !New && C.Named && !It->second.Named) It->second = C;
    }
    // (a number some zone names and none fills is no camo)
    for (auto& [Number, C] : Known)
        if (std::any_of(Parts.begin(), Parts.end(), [N = Number](const Part& Q) { return Q.SetsOf.count(N) != 0; })) All.push_back(std::move(C));
}

std::vector<std::vector<CamoRecord>> CamoBook::Sets(uint32_t Camo) const
{
    std::vector<std::vector<CamoRecord>> Out;
    for (size_t N = 0; N < Parts.size(); N++)
    {
        const Part& Q = Parts[N];
        const auto Of = Q.SetsOf.find(Camo);
        if (Of == Q.SetsOf.end()) continue;
        for (const uint32_t S : Of->second)
        {
            const CamoPart::Set& Set = Q.P->Sets[S];
            auto& Records = Out.emplace_back();
            const auto& Ground = Q.P->Grounds[Set.Ground];
            for (size_t K = 0; K < Ground.size(); K++)
                Records.push_back({ Q.P->Names[Ground[K].Base], Q.P->Names[Ground[K].Mask], Q.P->Names[Ground[K].Detail],
                                    ((uint64_t)(N + 1) << 32) | Q.P->Coats[Set.Coat][K], Q.P->Lays[Ground[K].Lay] });
        }
    }
    return Out;
}

const CamoPart::Camo* CamoBook::Named(const std::string& Name, const std::function<std::string(const std::string&)>& Display) const
{
    const std::string Want = ExportNaming::Lower(Name);
    for (const auto& C : All)
        if (ExportNaming::Lower(C.Name) == Want) return &C;
    for (const auto& C : All)
        if (const std::string D = Display(C.Name); !D.empty() && ExportNaming::Lower(D) == Want) return &C;
    return nullptr;
}

std::vector<DiskGame::IDiskZone::CamoChoice> CamoBook::Of(const std::vector<Materials::Source>& Model, const ICamoZone& By, const char* Adapter,
                                                          const std::function<std::string(const std::string&)>& Display) const
{
    // the set dressing the model, as Materials::ICamo picks it: the one over the most of its materials, the first of those
    struct Dress { size_t On = 0, Part = 0; uint32_t Set = 0; };
    std::unordered_map<uint32_t, Dress> Worn;   // by the camo's number
    const auto Record = [](const Part& Q, uint32_t Ground, const Materials::Source& Base) {
        const auto& G = Q.P->Grounds[Ground];
        return (size_t)(std::find_if(G.begin(), G.end(), [&](const CamoPart::Place& P) { return Q.P->Names[P.Base] == Base.Name; }) - G.begin());
    };
    for (size_t N = 0; N < Parts.size(); N++)
    {
        const Part& Q = Parts[N];
        std::unordered_map<uint32_t, size_t> Grounds;   // how many of the model's materials each holds
        for (const auto& S : Model)
            if (const auto It = Q.Over.find(S.Name); It != Q.Over.end())
                for (const uint32_t G : It->second) Grounds[G]++;
        for (const auto& [G, On] : Grounds)
            for (const uint32_t S : Q.SetsOn[G])
                if (Dress& D = Worn[Q.P->Sets[S].Camo]; On > D.On || (On == D.On && N == D.Part && S < D.Set)) D = { On, N, S };
    }
    // whether each material shows what is laid on it by a record without a mask
    std::vector<std::optional<bool>> Shows(Model.size());
    const auto Covers = [&](const std::string& Mask, size_t Base) {
        const auto Seen = [&] { return MaskFile(Mask, Model[Base], Adapter).rfind("$black", 0) != 0; };
        if (!Mask.empty()) return Seen();
        if (!Shows[Base]) Shows[Base] = Seen();
        return *Shows[Base];
    };
    const std::lock_guard<std::mutex> Hold(Lock);
    const auto LookAt = [&](size_t N, uint32_t Material, uint32_t Camo) {
        const auto [It, New] = Parts[N].Looks.try_emplace((uint64_t)Camo << 32 | Material);
        if (New) It->second = By.LookOf(*At(N, Material), Camo);
        return It->second;
    };
    std::vector<DiskGame::IDiskZone::CamoChoice> Out;
    for (const auto& C : All)
    {
        const auto It = Worn.find(C.Number);
        if (It == Worn.end()) continue;
        const Part& Q = Parts[It->second.Part];
        const CamoPart::Set& Set = Q.P->Sets[It->second.Set];
        bool Covered = false, Moves = false;
        for (size_t B = 0; B < Model.size() && !Moves; B++)
        {
            const size_t K = Record(Q, Set.Ground, Model[B]);
            if (K == Q.P->Grounds[Set.Ground].size()) continue;
            const CamoPart::Look M = LookAt(It->second.Part, Q.P->Coats[Set.Coat][K], C.Number);
            if (!M.Whole && !Covers(Q.P->Names[Q.P->Grounds[Set.Ground][K].Mask], B)) continue;
            Covered = true, Moves = M.Moves;
        }
        if (Covered) Out.push_back({ C.Name, Display(C.Name), Moves });
    }
    std::sort(Out.begin(), Out.end(), DiskGame::IDiskZone::CamoChoice::Before);
    return Out;
}

const CamoPart::Material* CamoBook::At(size_t Part, uint32_t Material) const
{
    if (Part >= Parts.size() || Material >= Parts[Part].P->Materials.size()) return nullptr;
    const CamoPart::Material& Said = Parts[Part].P->Materials[Material];
    if (!Said.Images.empty()) return &Said;
    const auto Whole = Defined.find(Said.Name);
    return Whole != Defined.end() ? Whole->second : &Said;
}

XMaterial_t CamoBook::Material(uint64_t Id, const std::function<uint64_t(const std::string&)>& Here) const
{
    const CamoPart::Material* M = At((size_t)(Id >> 32) - 1, (uint32_t)Id);   // (0: no part's)
    return M != nullptr ? ReaderMaterial(*M, Here) : XMaterial_t(0);
}

bool CamoBook::Opaque(uint64_t Id, uint32_t Semantic) const
{
    const CamoPart::Material* M = At((size_t)(Id >> 32) - 1, (uint32_t)Id);
    return M != nullptr && std::any_of(M->Images.begin(), M->Images.end(), [&](const auto& I) { return I.Semantic == Semantic && I.Opaque; });
}

void CamoBook::Keep(DiskGame::IDiskZone& Zone, const std::string& Name, const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options)
{
    auto* From = dynamic_cast<ICamoZone*>(&Zone);
    if (From == nullptr || Options.Install.empty() || Zone.OpenedPartially() || !Game.IndexRereads(Kind::Camo, Name)) return;
    Save(PartFile(Game, Options, Name), PartKey(Options, Name, Zone.IndexKey()), Whole(*From));
}

std::vector<std::string> CamoBook::Missing(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options)
{
    std::vector<std::string> Zones = ZonesOf(Game, Options);
    const std::string ReaderKey = Zones.empty() ? std::string() : Game.Unopened()->IndexKey();
    std::erase_if(Zones, [&](const std::string& Z) {
        std::ifstream In(PartFile(Game, Options, Z), std::ios::binary);
        std::string Line;
        return In && std::getline(In, Line) && Line == PartKey(Options, Z, ReaderKey);
    });
    return Zones;
}

void CamoBook::KeepAll(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step,
                       const std::atomic<bool>* Cancel)
{
    const std::vector<std::string> Zones = Missing(Game, Options);
    const auto Unopened = Zones.empty() ? nullptr : Game.Unopened();
    const auto* By = dynamic_cast<const ICamoZone*>(Unopened.get());
    if (By == nullptr) return;
    const std::string ReaderKey = Unopened->IndexKey();
    for (size_t K = 0; K < Zones.size() && !(Cancel && Cancel->load()); K++)
    {
        if (Step) Step(K, Zones.size());
        if (!Load(Game, Options, Zones[K], ReaderKey, *By)) ReadPart(Game, Options, Zones[K], ReaderKey);
    }
}

std::shared_ptr<const CamoBook> CamoBook::For(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const Naming& Names)
{
    // the books made, by their install: what they were made from, and when the install's zones were last listed for one
    struct Made
    {
        std::chrono::steady_clock::time_point When;
        std::vector<std::string> Zones;
        std::string Key;
        std::shared_ptr<const CamoBook> Book;
    };
    static std::mutex Lock;
    static std::map<std::string, Made> Open;
    const std::string ReaderKey = Asking.IndexKey();
    // (a part written again since, by the index)
    const auto KeyOf = [&](const std::vector<std::string>& Zones) {
        std::string Key = ReaderKey + " " + DiskGame::ZoneFilesStamp(Options.Install, Zones);
        for (const std::string& Z : Zones)
        {
            std::error_code Ec;
            const auto Time = fs::last_write_time(PartFile(*Game, Options, Z), Ec);
            Key += Ec ? " -" : " " + std::to_string(Time.time_since_epoch().count());
        }
        return Key;
    };
    const std::string Of = Game != nullptr && !Options.Install.empty() ? DiskGame::KeptFile(*Game, Options, Options.Install, "") : std::string();
    const auto Now = std::chrono::steady_clock::now();
    if (!Of.empty())
    {
        const std::lock_guard<std::mutex> Hold(Lock);
        if (const auto It = Open.find(Of); It != Open.end() && Now - It->second.When < std::chrono::minutes(5) && KeyOf(It->second.Zones) == It->second.Key)
            return It->second.Book;
    }
    const std::vector<std::string> Zones = Game != nullptr ? ZonesOf(*Game, Options) : std::vector<std::string>();
    auto* Own = dynamic_cast<ICamoZone*>(&Asking);
    if (Own == nullptr) return nullptr;
    if (Zones.empty())
    {
        if (Asking.OpenedPartially()) return nullptr;
        return std::make_shared<const CamoBook>(std::vector<std::shared_ptr<const CamoPart>>{ std::make_shared<const CamoPart>(Whole(*Own)) });
    }

    const std::lock_guard<std::mutex> Hold(Lock);
    Made& Known = Open[Of];
    if (Known.Book && Known.Key == KeyOf(Zones))
    {
        Known.When = Now;
        return Known.Book;
    }

    std::vector<std::shared_ptr<const CamoPart>> Parts;
    bool Parked = false, Every = true;
    for (const std::string& Z : Zones)
    {
        auto Part = Load(*Game, Options, Z, ReaderKey, *Own);
        if (!Part)
        {
            if (!Parked) Parked = Asking.Park();   // (set aside meanwhile)
            Part = ReadPart(*Game, Options, Z, ReaderKey);
        }
        if (!Part)
        {
            Every = false;
            continue;
        }
        for (auto& N : Part->Names) Renamed(N, Names);
        for (auto& M : Part->Materials)
        {
            Renamed(M.Name, Names);
            for (auto& I : M.Images) Renamed(I.Name, Names);
        }
        if (!Part->Sets.empty() || !Part->Camos.empty()) Parts.push_back(std::move(Part));
    }
    if (Parked) Asking.Resume();
    auto Out = std::make_shared<const CamoBook>(std::move(Parts));
    if (Every) Known = { Now, Zones, KeyOf(Zones), Out };   // (its parts' files as they are now: some just written)
    return Out;
}

std::function<std::string(const std::string&)> CamoDisplay(const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options)
{
    const auto Index = Game != nullptr && !Options.Install.empty() ? DiskGame::CamoIndex::Of(*Game, Options, Options.Install) : nullptr;
    return [Index](const std::string& N) { return Index ? Index->Label(N) : std::string(); };
}
}
