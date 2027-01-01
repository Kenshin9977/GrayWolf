#include "stdafx.h"

#include "ExportWriters.h"

// World at War (T4) on the disk template: an IW3-family zone (Games/IW3/IwdZone.h) with the t4
// profile (32-bit, CoD4's layout with 7 blocks), served to the live World at War readers
// (GameWorldAtWar.cpp's ReadXModel / ReadXAnim / ReadXMaterial). Without OpenAssetTools. What is
// World at War's own: its XFile is 0x24 bytes, its aliases 0xb8 with the SoundFile at +0x14, a
// streamed file's folder and name at +8 and +0xc of it; the sounds are .wav files of the .iwd
// archives' sound folder, or whole .wav files a zone holds (loaded sounds).

#include "DiskGame.h"
#include "GameWorldAtWar.h"
#include "MapLive.h"
#include "PackedZones.h"
#include "WawAnimOwners.h"
#include "WawLights.h"
#include "WawLook.h"
#include "Games/IW3/IwdZone.h"
#include "Games/IW3/LoadDefImage.h"
#include "MapSky.h"
#include "Image.h"
#include "Games/T5/LightGrid.h"
#include "Games/T5/PrimaryLights.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/Treyarch/TreyarchLook.h"
#include "Games/OAT/OatWeapons.h"

#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace
{
    using DiskGame::Context;
    using DiskGame::ExportOptions;
    using DiskGame::Kind;
    using DiskGame::Totals;

    // LoadedSound (0xc): name at 0, its data at +4 (read in place when non-null), its size at +8
    constexpr int64_t LoadedSize = 8;

    class WawZone final : public Iw3Family::IwdZone
    {
    public:
        WawZone(const std::string& Path, std::string InstallDir) : IwdZone(Path, std::move(InstallDir)), Weapons(Path)
        {
            // the weapon files and their stats table, through OpenAssetTools (Games/OAT/OatWeapons.h)
            Exports(Kind::Weapons, [this](const Context& C, Totals& T) { OatWeapons::ExportWeapons(Weapons, Name(), C, T); });
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { OatWeapons::ExportWeaponStats(Weapons, Name(), C, T, "Call of Duty: World at War"); });
            // Material: its techset, images and blend factors as JSON, its images by the image kind;
            // FxEffectDef (0x24, elements 0x100) as JSON, CoD4's with a wind influence
            ExportsEffects(GameWorldAtWar::ReadXMaterial, Treyarch::EffectLayout::T4);
        }

        // the character scripts' bodies and heads, this zone's then the zones loaded with it
        // (TreyarchGscOwners::BodyHeads)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return TreyarchGscOwners::BodyHeads(*this, FastFilePath(), Docs, WawAnimOwners::Setup(), [this](const std::string& P) { return OtherZone(P); });
        }

        // its string tables, then its rawfiles as text (the scripts, AI types, characters and
        // animtrees the anim owners are read from: WawAnimOwners.h)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
                const std::string Nm = AssetName(Kind::Rawfile, I.Pos);
                std::vector<uint8_t> Bytes;
                if (!IsReference(Kind::Rawfile, Nm, I.Pos) && RawBytes(I.Pos, { 4, 8 }, Bytes))
                    Out.emplace_back(Nm, std::string(Bytes.begin(), Bytes.end()));
            }
        }

    protected:
        const char* Profile() const override { return "t4"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        std::vector<const char*> SoundTypes() const override { return { "sound", "loaded_sound" }; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("T4"); }
        int64_t XFileSize() const override { return 0x24; }
        LoadXImageHandler ImageHandler() const override { return GameWorldAtWar::LoadXImage; }
        // snd_alias_t (0xb8): its SoundFile at +0x14; SoundFile (0x14): type u8 at 0, streamed:
        // StreamFileName {hash +4, folder +8, name +0xc}, a primed start at +0x10
        SoundLayout Sounds() const override { return { 0xb8, 0x14, 8, 0xc, LoadedSize }; }
        // snd_alias_t (0xb8, OAT's T4_Assets.h with codresearch.dev's names for its gaps): subtitle 8,
        // secondary 0xc, SoundFile 0x14, volumes 0x1c/0x20, pitches 0x24/0x28, distances 0x2c/0x30, the
        // reverb's 0x34, probability 0x3c, center 0x44, envelope 0x48/0x4c/0x50, priorities 0x54/0x58,
        // their thresholds 0x5c/0x60, reverb send 0x64, occlusion 0x70, start delay 0x7c, flags 0x84
        // (looping 0), limit type 0x9c, entity limit count 0xa0, randomize type 0xa8
        IWSoundAliases::Layout AliasLayout() const override
        {
            IWSoundAliases::Layout L;
            L.ListCount = 8, L.ListCountBytes = 4, L.Size = 0xb8;
            L.Subtitle = 8, L.Secondary = 0xc, L.SoundFile = 0x14, L.VolMin = 0x1c, L.VolMax = 0x20, L.PitchMin = 0x24, L.PitchMax = 0x28;
            L.DistMin = 0x2c, L.DistMax = 0x30, L.DistReverbMax = 0x34, L.Probability = 0x3c, L.CenterPercentage = 0x44;
            L.EnvelopMin = 0x48, L.EnvelopMax = 0x4c, L.EnvelopPercentage = 0x50, L.MinPriority = 0x54, L.MaxPriority = 0x58;
            L.MinPriorityThreshold = 0x5c, L.MaxPriorityThreshold = 0x60, L.ReverbSend = 0x64, L.OcclusionLevel = 0x70;
            L.StartDelay = 0x7c, L.Flags = 0x84, L.LimitType = 0x9c, L.EntityLimitCount = 0xa0, L.RandomizeType = 0xa8;
            return L;
        }
        // ExportLoadedSounds: the whole file under its folder, named for the sound format
        std::string LoadedSoundFile(const std::string& Name) const override
        {
            const std::string File = ExportWriters::SoundFileName(fs::path(Name).filename().string(), ExportWriters::SoundFormatSetting());
            return (ExportNaming::SafeSubPath(fs::path(Name).parent_path()) / ExportNaming::SafeFileName(File)).generic_string();
        }
        // The level (the t4 tables): GfxWorld (0x320) indices 0x10/0x14, surface count 0x18, sky
        // image 0x28, sky model name 0x30, vertices 0x34/0x38 (44 bytes), brush models
        // 0x168/0x16c (0x38: u32 surface count at 48, first surface at 52), GfxWorldDpvsStatic at
        // 0x25c (surfaces 0x2a8, 0x34 each, material at 0x14; static models 0x2b0, 0x5c each);
        // clipMap_t (0x14c) dynamic entities u16 0x106/0x108, lists 0x110/0x114, 0x54 each;
        // ComPrimaryLight 0x48, colour at 8; the layer block vertexLayerDataSize 0x40, vld.data 0x44
        // (nazi_zombie_prototype: its 95 composites' ranges end the 147 916 bytes exactly)
        MapLayout Map() const override
        {
            MapLayout M{ 0x10, 0x14, 0x18, 0x28, 0x30, 0x34, 0x38, 0x168, 0x16c, 0x38, 48, 52, 4,
                         0x25c, 0x2a8, 0x34, 0x14, 0x2b0, 0x5c, 0x106, 0x110, 0x54, 0x48, 8 };
            M.LayerDataSize = 0x40, M.LayerData = 0x44;
            M.GammaLights = true;   // its lit shaders use the colour maps as sampled (gamma-space lighting)
            M.SurfaceLightmap = 0x18;
            M.SurfaceProbe = 0x19, M.SModelProbe = 0x46;
            return M;
        }
        void ReadBakedLight(Maps::MapScene& Scene, int64_t World) override
        {
            float Sun[3] = {}, SunDir[3] = {};
            for (const Maps::Light& L : Scene.Lights)
                if (L.Kind == Maps::Light::Type::Sun)
                {
                    for (int K = 0; K < 3; K++) Sun[K] = L.Color[K], SunDir[K] = L.Dir[K];
                    break;
                }
            const auto& Z = Image();
            // lightmapCount 0x120, lightmaps 0x124: GfxLightmapArray {primary, secondary image}
            const int64_t Arrays = Off(PointerAt(World + 0x124));
            const int32_t Count = At<int32_t>(Z, World + 0x120);
            for (int32_t K = 0; Arrays >= 0 && K < Count && K < 31; K++)
            {
                Maps::Lightmap Lm;
                Lm.Index = K;
                if (ReadLightmap(Arrays + (int64_t)K * 8, Sun, Lm)) Scene.Lightmaps.push_back(std::move(Lm)), Counter("map_lightmaps")++;
                else Counter("map_lightmaps_unread")++;
            }
            if (Scene.Lightmaps.empty()) return;
            ReadProbes(Scene, World);
            const auto Lamps = std::make_shared<const std::vector<WawLights::Lamp>>(ReadLamps());
            BakeLamps(Scene, World, Arrays, *Lamps);
            ReadLook(Scene);
            Scene.ViewTransform = "Standard";   // lit in display space: the picture needs no tone curve
            // the light grid (0x128): Black Ops' rows; sets of 56 r, g, b bytes
            const int64_t Grid = World + 0x128;
            T5LightGrid::Raw R;
            R.Display = true;
            R.Lamp = [Lamps](uint32_t L, const float* P, const float* N, float* Out) { return L < Lamps->size() && WawLights::At((*Lamps)[L], P, N, Out); };
            for (int K = 0; K < 3; K++) R.Sun[K] = Sun[K], R.SunDir[K] = SunDir[K];
            const auto Target = [this](int64_t Field) { return Off(PointerAt(Field)); };
            if (T5LightGrid::ReadRows(Z, Grid, 8, Target, R) &&
                T5LightGrid::CopyArray(Z, Target(Grid + 0x34), (uint64_t)At<uint32_t>(Z, Grid + 0x30) * 168, R.Colors))
                Scene.Lighting = T5LightGrid::Make(std::move(R));
        }
        // The reflection probes (GfxWorld 0xf4 count, 0xf8 {origin, image} each): 64 x 64 A8R8G8B8 cubes with their
        // mips, a face's after the other, which the lit shaders read as rgb a
        void ReadProbes(Maps::MapScene& Scene, int64_t World)
        {
            const auto& Z = Image();
            const int64_t Probes = Off(PointerAt(World + 0xf8));
            const uint32_t Count = At<uint32_t>(Z, World + 0xf4);
            if (Probes < 0 || Count == 0 || Count > 255) return;
            Maps::ReflectionAtlas& A = Scene.Reflections;
            A.Formula = "waw";
            for (uint32_t K = 0; K < Count; K++)
            {
                const int64_t Img = Off(PointerAt(Probes + (int64_t)K * 0x10 + 0xc)), Def = Img < 0 ? -1 : Off(PointerAt(Img + 4));
                std::unique_ptr<XImageDDS> Px;
                if (Def >= 0 && Def + 0x10 < (int64_t)Z.size())
                {
                    const uint32_t W = At<uint16_t>(Z, Def + 2), H = At<uint16_t>(Z, Def + 4), Size = At<uint32_t>(Z, Def + 0xc);
                    ImageFormat Fmt = ImageFormat::DDS_BC1_UNORM;
                    uint64_t Level = 0, Chain = 0;
                    LoadDefImage::Convert How = LoadDefImage::Convert::None;
                    uint32_t Mips = 0;
                    for (uint32_t S = W; S > 0; S /= 2, Mips++) Chain += (uint64_t)S * S * 4;
                    if (W == H && Chain * 6 == Size && Def + 0x10 + (int64_t)Size <= (int64_t)Z.size() && LoadDefImage::D3dFormat(At<uint32_t>(Z, Def + 8), W, H, Fmt, Level, How) &&
                        Level == (uint64_t)W * H * 4)
                        Px = LoadDefImage::Dds(W, H, Fmt, Z.data() + Def + 0x10, Chain, How, 6, Chain, Mips);
                }
                for (int J = 0; J < 3; J++) A.Origins.push_back(At<float>(Z, Probes + (int64_t)K * 0x10 + J * 4));
                if (!A.Add(Px ? Px->DataBuffer : nullptr, Px ? Px->DataSize : 0, (int)Maps::SkyTexels::StoredTimesAlpha, 1)) Counter("map_reflection_probes_unread")++;
            }
        }
        // the primary lights (com_map's, 0x48 each), a lamp with the falloff row of its light definition
        std::vector<WawLights::Lamp> ReadLamps()
        {
            const int64_t Com = Root("com_map"), List = Com < 0 ? -1 : Off(PointerAt(Com + 0xc));
            if (List < 0) return {};
            const auto& Z = Image();
            // GfxLightDef (0x10): name, attenuation image 4
            std::map<std::string, std::string> Images;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "lightdef"))
                    if (const int64_t Img = Off(PointerAt(I.Pos + 4)); Img >= 0) Images[StringAt(PointerAt(I.Pos))] = AssetName(Kind::Image, Img);
            std::map<std::string, std::vector<float>> Rows;
            std::vector<WawLights::Lamp> Out((std::min)(At<uint32_t>(Z, Com + 8), 256u));
            for (size_t K = 0; K < Out.size(); K++)
            {
                const int64_t P = List + (int64_t)K * 0x48;
                WawLights::Lamp& L = Out[K];
                L.Type = At<uint8_t>(Z, P), L.Exponent = At<uint8_t>(Z, P + 2);
                if (L.Type != 2 && L.Type != 3) continue;
                for (int C = 0; C < 3; C++)
                    L.Color[C] = At<float>(Z, P + 8 + C * 4), L.Dir[C] = At<float>(Z, P + 0x14 + C * 4), L.Origin[C] = At<float>(Z, P + 0x20 + C * 4);
                L.Radius = At<float>(Z, P + 0x2c), L.CosOuter = At<float>(Z, P + 0x30), L.CosInner = At<float>(Z, P + 0x34);
                const std::string Def = StringAt(PointerAt(P + 0x44));
                auto Row = Rows.find(Def);
                if (Row == Rows.end())
                {
                    // a definition another zone holds: its image by the names the zones' own keep
                    // (light_point_linear falloff_linear, tungsten_lamp falloff_tungsten)
                    const auto Own = Images.find(Def);
                    std::string Name = Own != Images.end() ? Own->second : Def == "tungsten_lamp" ? "falloff_tungsten" : "falloff_" + Def.substr(Def.rfind("light_point_", 0) == 0 ? 12 : 0);
                    Name.erase(0, Name.find_first_not_of(','));
                    uint32_t Size = 0;
                    const auto Iwi = PackedImage(Name, Size);
                    Row = Rows.emplace(Def, WawLights::Row(Iwi.get(), Size)).first;
                    if (Row->second.empty()) Counter("map_light_falloffs_unread")++;
                    if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] light definition %s: %s%s, %zu texels\n", Def.c_str(), Name.c_str(), Own != Images.end() ? "" : " (by name)", Row->second.size() / 3);
                }
                L.Falloff = Row->second;
            }
            return Out;
        }
        // The lamps' light on the world surfaces that name one (GfxSurface 0x1a), a page beside each
        // lightmap's: through the lightmap's primary image, as its shader masks it
        void BakeLamps(Maps::MapScene& Scene, int64_t World, int64_t Arrays, const std::vector<WawLights::Lamp>& Lamps)
        {
            const auto& Z = Image();
            const int64_t Surfaces = Off(PointerAt(World + 0x2a8)), Vertices = Off(PointerAt(World + 0x38)), Indices = Off(PointerAt(World + 0x14));
            const uint32_t SurfaceCount = At<uint32_t>(Z, World + 0x18), VertexCount = At<uint32_t>(Z, World + 0x34), IndexCount = At<uint32_t>(Z, World + 0x10);
            if (Surfaces < 0 || Vertices < 0 || Indices < 0) return;
            std::map<int, std::vector<T5PrimaryLights::Triangle>> Tris;
            for (uint32_t S = 0; S < SurfaceCount; S++)
            {
                const int64_t Sf = Surfaces + (int64_t)S * 0x34;
                const uint8_t Map = At<uint8_t>(Z, Sf + 0x18), Light = At<uint8_t>(Z, Sf + 0x1a);
                if (Map == 31 || Light >= Lamps.size() || Lamps[Light].Falloff.empty()) continue;
                Counter("map_lamp_surfaces")++;
                const uint32_t First = At<uint32_t>(Z, Sf + 4), Base = At<uint32_t>(Z, Sf + 12);
                const uint16_t Count = At<uint16_t>(Z, Sf + 10);
                for (uint32_t T = 0; T < Count && (uint64_t)Base + T * 3 + 3 <= IndexCount; T++)
                {
                    T5PrimaryLights::Triangle Tr;
                    Tr.Light = Light;
                    bool Ok = true;
                    for (int K = 0; K < 3 && Ok; K++)
                    {
                        const uint32_t Vi = First + At<uint16_t>(Z, Indices + ((int64_t)Base + T * 3 + K) * 2);
                        Ok = Vi < VertexCount;
                        if (!Ok) break;
                        const int64_t V = Vertices + (int64_t)Vi * 44;
                        for (int C = 0; C < 3; C++) Tr.V[K].Pos[C] = At<float>(Z, V + C * 4), Tr.V[K].Normal[C] = (float)At<uint8_t>(Z, V + 36 + C) - 127.0f;
                        Tr.V[K].Uv[0] = At<float>(Z, V + 28), Tr.V[K].Uv[1] = At<float>(Z, V + 32);
                    }
                    if (Ok) Tris[Map].push_back(Tr);
                }
            }
            const auto Shade = [&](uint32_t L, const float* P, const float* N, float* Out) { return WawLights::At(Lamps[L], P, N, Out); };
            for (Maps::Lightmap& Lm : Scene.Lightmaps)
            {
                const auto It = Tris.find(Lm.Index);
                uint32_t W = 0, H = 0;
                const uint8_t* P = It == Tris.end() ? nullptr : ZoneTexels(Off(PointerAt(Arrays + (int64_t)Lm.Index * 8)), 50, 1, W, H);
                if (!P) continue;
                std::vector<float> Vis((size_t)W * H * 4);
                for (size_t K = 0; K < (size_t)W * H; K++) Vis[K * 4 + 1] = P[K] / 255.0f;
                size_t Lit = 0;
                Lm.Primary = T5PrimaryLights::BakeWith(Shade, It->second, Lm.Width, Lm.Height, Vis, W, H, Lit);
                Counter("map_lamp_texels") += Lit;
            }
        }
        // its fog and vision set (WawLook.h): a vision file the map zone lacks is in common_mp or common
        void ReadLook(Maps::MapScene& Scene) const
        {
            ZoneBytes Shared;
            bool SharedRead = false;
            WawLook::Read(Scene, [&](const std::string& Want) {
                for (const auto& I : Walk().Instances)
                {
                    if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
                    const std::string Nm = AssetName(Kind::Rawfile, I.Pos);
                    std::vector<uint8_t> Bytes;
                    if (Nm == Want && !IsReference(Kind::Rawfile, Nm, I.Pos) && RawBytes(I.Pos, { 4, 8 }, Bytes)) return std::string(Bytes.begin(), Bytes.end());
                }
                if (Want.rfind("vision/", 0) != 0) return std::string();
                if (!SharedRead)
                {
                    SharedRead = true;
                    const fs::path Zone = FastFilePath();
                    const char* Common = Zone.filename().string().rfind("mp_", 0) == 0 ? "common_mp.ff" : "common.ff";
                    std::string Error;
                    if (!PackedZones::Read((Zone.parent_path() / Common).string(), Shared, Error)) Shared = ZoneBytes();
                }
                return TreyarchLook::StreamedRawfile(Shared.data(), Shared.size(), Want);
            });
        }
        // An uncompressed image the zone holds: GfxImage's loadDef at 4, width 0x18, height 0x1a; GfxImageLoadDef's
        // format at 8 (21 A8R8G8B8, 50 L8), size 0xc, texels 0x10
        const uint8_t* ZoneTexels(int64_t Pos, uint32_t Format, uint32_t Texel, uint32_t& W, uint32_t& H) const
        {
            const auto& Z = Image();
            const int64_t Def = Pos < 0 ? -1 : Off(PointerAt(Pos + 4));
            if (Def < 0 || At<uint32_t>(Z, Def + 8) != Format) return nullptr;
            W = At<uint16_t>(Z, Pos + 0x18), H = At<uint16_t>(Z, Pos + 0x1a);
            const uint64_t Bytes = (uint64_t)W * H * Texel;
            return Bytes == 0 || Bytes > At<uint32_t>(Z, Def + 0xc) || Def + 0x10 + (int64_t)Bytes > (int64_t)Z.size() ? nullptr : Z.data() + Def + 0x10;
        }
        // A lightmap as the lit world shaders decode it (wc_l_sm_r0c0n0s0_sco's, mp_shrine, ps_3_0 at 0x9a974b): the
        // secondary image two pages stacked, rgb the light from every side and the highlight, their alphas a
        // slope d = (4.08 a - 2.08, 4.06451607 b - 2.06451607); Black Ops' sum over the normal map's slope n; the
        // sun's light x the primary image x sat(n . l); the colour map, as sampled, times all of it
        bool ReadLightmap(int64_t Array, const float Sun[3], Maps::Lightmap& Lm) const
        {
            uint32_t W = 0, H = 0;
            const int64_t Secondary = Off(PointerAt(Array + 4));
            const uint8_t* S = ZoneTexels(Secondary, 21, 4, W, H);
            if (!S || H % 2) return false;
            const size_t N = (size_t)W * (H / 2);
            Lm.Source = AssetName(Kind::Image, Secondary);
            Lm.Width = W, Lm.Height = H / 2;
            Lm.Display = Lm.TangentSlope = true;
            Lm.Ambient.resize(N * 3), Lm.Highlight.resize(N * 3), Lm.Slope.resize(N * 2);
            const auto Slope = [](uint8_t A, float Scale) { return (uint8_t)std::clamp(std::lround(((A / 255.0f - 1) * Scale + 4) / 4 * 255), 0L, 255L); };
            for (size_t K = 0; K < N; K++)
            {
                const uint8_t *T = S + K * 4, *B = T + N * 4;   // b, g, r, a
                for (int C = 0; C < 3; C++) Lm.Ambient[K * 3 + C] = T[2 - C] / 255.0f, Lm.Highlight[K * 3 + C] = B[2 - C] / 255.0f;
                Lm.Slope[K * 2] = Slope(T[3], 4.08f), Lm.Slope[K * 2 + 1] = Slope(B[3], 4.06451607f);
            }
            for (int K = 0; K < 3; K++) Lm.BasisSun[K] = Sun[K];
            if (const uint8_t* P = ZoneTexels(Off(PointerAt(Array)), 50, 1, W, H))
                Lm.SunWidth = W, Lm.SunHeight = H, Lm.SunVisibility.assign(P, P + (size_t)W * H);
            return true;
        }
        XMaterial_t Material(uint64_t Address) const override { return GameWorldAtWar::ReadXMaterial(Address); }
        // a placed model's shadow caster (camera region none) shows in no view
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw && IwdZone::MaterialDrawn(M); }
        // its model shaders take the vertices' colour (a canopy's: rgb its sway, the alpha its occlusion)
        bool MapModelColors() const override { return true; }
        // (the grass's too: vs ccb08f48d7f1d6d6 of the sha1 listings)
        bool VertexRgbTints(const Maps::Material& M) const override { return M.Techset.find("treecanopy") == std::string::npos && M.Techset.find("dfoliage") == std::string::npos; }
        // clipMap_t (OAT's T4 struct, the t4 tables' col_map): dmaterial_t 0x48 (char[64], surface,
        // contents); cbrush_t 0x50 (mins, contents 0xc, maxs 0x10, numsides 0x1c, sides 0x20, axial
        // material numbers 0x24); cbrushside_t 0xc (plane, material number); cmodel_t 0x48, its leaf's
        // leafBrushNode at 0x40; cLeafBrushNode_s 0x14
        Maps::ClipLayout ClipBrushes() const override
        {
            Maps::ClipLayout C;
            C.Info.MaterialCount = 0x18, C.Info.Materials = 0x1c, C.Info.BrushCount = 0x9c, C.Info.Brushes = 0xa0;
            C.Info.LeafBrushNodeCount = 0x40, C.Info.LeafBrushNodes = 0x44;
            C.MaterialSize = 0x48, C.MaterialNameInline = true, C.MaterialSurface = 0x40, C.MaterialContents = 0x44;
            C.BrushSize = 0x50, C.BrushMins = 0, C.BrushContents = 0xc, C.BrushMaxs = 0x10, C.BrushSideCount = 0x1c, C.BrushSides = 0x20;
            C.AxialMaterial = 0x24;
            C.SideSize = 0xc, C.SidePlane = 0, C.SideMaterial = 4;
            C.ModelCount = 0x94, C.Models = 0x98, C.ModelSize = 0x48, C.ModelLeafBrushNode = 0x40, C.ModelAabbs = 0x1c;
            C.VertexCount = 0x58, C.Vertices = 0x5c, C.TriangleCount = 0x70, C.Triangles = 0x74;   // u16 vertex numbers
            // the triangles' materials: CollisionPartition 0x14 (u8 triCount, firstTri 4), the AABB tree (0x20)
            C.PartitionCount = 0x84, C.Partitions = 0x88, C.PartitionSize = 0x14, C.AabbCount = 0x8c, C.Aabbs = 0x90;
            return C;
        }

        // Loaded sounds (an alias's SoundFile of type 1): a whole .wav file in the zone (RIFF, the
        // archives' own format, MS ADPCM or PCM), u32@8 bytes read right after the inline name
        // (Load_LoadedSound: `if (data) read(size)`, a test the layout does not link), written as
        // it is under the alias' path
        void ExportLoadedSounds(const Context& C, Totals& T) override
        {
            auto& Kt = T.Kinds[Kind::Sound];
            const fs::path Root = C.KindDir(Kind::Sound);
            const auto& Z = Image();
            std::vector<int64_t> Found;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "loaded_sound") && At<uint32_t>(Z, I.Pos + LoadedSize) != 0) Found.push_back(I.Pos);
            // decoded and written by the sink's pool, from the zone's bytes (there until it finishes)
            ExportWriters::SoundSink Sink;
            const std::shared_ptr<const void> InZone(Z.data(), [](const void*) {});
            for (size_t N = 0; N < Found.size(); N++)
            {
                const int64_t Pos = Found[N];
                const std::string Full = AssetName(Kind::Sound, Pos);
                if (!C.Advance(N, Found.size(), Full)) break;
                if (Full.empty() || !C.Wants(Kind::Sound, Full)) continue;
                Kt.Seen++;
                const uint32_t Size = At<uint32_t>(Z, Pos + LoadedSize);
                const int64_t NameAt = Off(PointerAt(Pos));
                const int64_t Data = NameAt < 0 ? -1 : NameAt + (int64_t)Full.size() + 1;
                if (Data < 0 || Data + (int64_t)Size > (int64_t)Z.size() || std::memcmp(Z.data() + Data, "RIFF", 4) != 0)
                {
                    Counter("sounds_loaded_unread")++;
                    Sink.Locked([&] { T.Fail(Name(), Kind::Sound, Full, "no RIFF data after its name"); });
                    continue;
                }
                const fs::path Out = Root / fs::path(LoadedSoundFile(Full)).make_preferred();
                WriteSoundTo(T, Sink, ExportWriters::SoundSource::OfFile(Z.data() + Data, Size, Full), Out.string(), Full, "sounds_loaded", InZone);
            }
            FinishSoundFiles(Sink);
        }

    private:
        OatWeapons::Source Weapons;
    };

    class WawGame final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "waw"; }
        const char* Title() const override { return "Call of Duty: World at War"; }
        const char* Engine() const override { return "T4"; }
        std::vector<std::string> Aliases() const override { return { "t4" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<WawZone>(std::string(), std::string()); }
        // multiplayer maps by MPUI_, else the patch's PATCH_ (mp_drum "Battery"), zombies by
        // PATCH_LEVEL_ZOMBIE_ (nazi_zombie_factory "Der Riese"), the campaign by MENU_LEVEL_
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{ { "localized_code_post_gfx_mp", "localized_common_mp", "code_post_gfx", "patch" },
                                             { { "mp_*", { "MPUI_{REST}", "PATCH_{REST}" } },
                                               { "nazi_zombie_*", { "PATCH_LEVEL_ZOMBIE_{REST}", "MENU_LEVEL_ZOMBIE_{REST}" } },
                                               { "*", { "MENU_LEVEL_{NAME}" } } } };
            return &Naming;
        }

        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads };
            return Own;
        }

        // the anims' AI types and characters, from the zones' scripts and animtrees (WawAnimOwners.h)
        std::vector<std::string> AnimOwnerDocuments() const override { return WawAnimOwners::Documents(); }
        void AnimOwners(const ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            WawAnimOwners::Fill(*this, Options, Zones, Out);
        }

        // its zones open on the index's workers: before its session a zone only decompresses its fast file
        // and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the loaded sounds in the
        // zone, the streamed ones in the .iwd archives, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const ExportOptions& Options, std::string& Error) const override
        {
            auto Zone = std::make_unique<WawZone>(Path, Iw3Family::InstallOf(Path, Options.Install));
            Zone->OpenedBy(this, Options);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }
    };

    const WawGame Game;
    const DiskGame::Registration Registered(Game);
}
