#include "stdafx.h"

#include "Games/IW/IwBaked.h"

#include "ExportNaming.h"
#include "Games/T5/PrimaryLights.h"

#include <dxgiformat.h>

#include <algorithm>
#include <cmath>
#include <map>

namespace IwBaked
{
namespace
{
    using ExportNaming::At;
    constexpr uint8_t NoPage = 31;
    constexpr int64_t EnvSize = 10, EnvLights = 4;
    constexpr uint32_t MostPages = 31;

    // the lights a surface names: its environment's, or its own
    std::vector<uint32_t> LightsOf(const Source& S, const Layout& L, int64_t Surface)
    {
        const uint32_t Named = L.LightBytes == 1 ? At<uint8_t>(S.Zone, Surface + L.Light) : At<uint16_t>(S.Zone, Surface + L.Light);
        if (L.EnvCount < 0) return Named ? std::vector<uint32_t>{ Named } : std::vector<uint32_t>();
        const int64_t Envs = S.Com < 0 ? -1 : S.Target(S.Com + L.Envs);
        if (Envs < 0 || Named >= At<uint32_t>(S.Zone, S.Com + L.EnvCount)) return {};
        const int64_t Env = Envs + (int64_t)Named * EnvSize;
        std::vector<uint32_t> Out;
        for (int64_t K = 0; K < (std::min)((int64_t)At<uint8_t>(S.Zone, Env + EnvLights * 2), EnvLights); K++) Out.push_back(At<uint16_t>(S.Zone, Env + K * 2));
        return Out;
    }

    bool NamesSun(const Source& S, const Layout& L, int64_t Surface)
    {
        const auto Lights = LightsOf(S, L, Surface);
        return std::any_of(Lights.begin(), Lights.end(), [&](uint32_t K) { return K < S.Lamps.size() && S.Lamps[K].Type == 1; });
    }

    BakedPages::Image ImageAt(const Source& S, const Layout& L, int64_t P)
    {
        BakedPages::Image Out;
        if (P < 0) return Out;
        Out.Width = At<uint16_t>(S.Zone, P + L.Width), Out.Height = At<uint16_t>(S.Zone, P + L.Height);
        int64_t Pixels = S.Target(P + L.Pixels);
        if (L.Slopes && Pixels >= 0)   // GfxImageLoadDef: 21 A8R8G8B8, 50 L8
        {
            const uint32_t Format = At<uint32_t>(S.Zone, Pixels + 8);
            Out.Format = Format == 21 ? DXGI_FORMAT_B8G8R8A8_UNORM : Format == 50 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_UNKNOWN;
            Out.Size = At<uint32_t>(S.Zone, Pixels + 0xc), Pixels += 0x10;
        }
        else if (!L.Slopes)
        {
            const uint8_t Format = At<uint8_t>(S.Zone, P + L.Format);
            Out.Format = Format == L.HalfFormat ? DXGI_FORMAT_R16G16B16A16_FLOAT : Format == L.MaskFormat ? DXGI_FORMAT_BC4_UNORM : L.Three ? Format : DXGI_FORMAT_UNKNOWN;
            Out.Size = At<uint32_t>(S.Zone, P + L.Size);
        }
        if (Pixels >= 0 && (uint64_t)Pixels + Out.Size <= S.Zone.size()) Out.Pixels = S.Zone.data() + Pixels;
        return Out;
    }

    // The secondary image (A over B) as the lightmap's pages
    bool ReadPages(const BakedPages::Image& In, const BakedPages::Image& Direction, const Layout& L, Maps::Lightmap& Lm, std::string& Why)
    {
        std::vector<float> Px;
        if (In.Height % 2 || !BakedPages::Texels(In, Px, Why)) return false;
        const size_t N = (size_t)In.Width * (In.Height / 2);
        Lm.Width = In.Width, Lm.Height = In.Height / 2;
        Lm.Unit = true, Lm.AmbientFacing = L.AmbientFacing || L.Slopes, Lm.Squared = L.Slopes;
        Lm.Ambient.resize(N * 3), Lm.Highlight.resize(N * 3), Lm.Slope.resize(N * 2);
        std::vector<float> Toward;
        if (L.Three && (!BakedPages::Texels(Direction, Toward, Why) || Toward.size() != N * 4))
        {
            if (Why.empty()) Why = "its direction image has another size";
            return false;
        }
        for (size_t K = 0; K < N; K++)
        {
            const float *A = &Px[K * 4], *B = &Px[(N + K) * 4];
            for (size_t C = 0; C < 3; C++)
                Lm.Ambient[K * 3 + C] = A[C] > 0 ? A[C] : 0.0f, Lm.Highlight[K * 3 + C] = B[C] > 0 ? B[C] : 0.0f;   // (a NaN: 0)
            float X = A[3], Y = B[3];
            if (L.Slopes)   // lm_sun_fog_r0c0n0s0_sm3 (MW2 and MW3): mad d, alpha, (4.08, 4.06451607), (-2.08, -2.06451607)
            {
                X = X * 4.08f - 2.08f, Y = Y * 4.06451607f - 2.06451607f;
                const float R = 1.0f / std::sqrt(X * X + Y * Y + 1.0f);
                X *= R, Y *= R;
            }
            if (L.Three)   // lmap_specenv_*: d = 2 rg - 1, (x, y) = (d.x + d.y, d.x - d.y) / 2, z = 1 - |x| - |y|
            {
                const float *D = &Toward[K * 4];
                X = D[0] + D[1] - 1, Y = D[0] - D[1];
                const float Up = 1 - std::fabs(X) - std::fabs(Y), Size = std::sqrt(X * X + Y * Y + Up * Up);
                if (Size > 0) X /= Size, Y /= Size;
            }
            Lm.Slope[K * 2] = (uint8_t)std::clamp(std::lround((X + 1) * 127.5f), 0L, 255L);
            Lm.Slope[K * 2 + 1] = (uint8_t)std::clamp(std::lround((Y + 1) * 127.5f), 0L, 255L);
        }
        return true;
    }

    // falloff_linear, the image of the light definition light_point_linear, from the lamp out to its radius (Ghosts'
    // code_post_gfx_mp; its first row, grey). The other definitions are not read
    constexpr uint8_t LinearFalloff[32] = { 255, 255, 255, 254, 250, 243, 233, 222, 211, 200, 189, 179, 167, 159, 146, 137,
                                            127, 116, 107, 99,  89,  79,  70,  59,  52,  44,  36,  27,  20,  14,  8,   0 };
    constexpr const char* LinearDef = "light_point_linear";

    // A lamp's light on a face of normal N at P, before the texel's visibility
    bool Lit(const Lamp& L, bool InverseSquare, const float P[3], const float N[3], float Out[3])
    {
        if (L.Type != 2 && L.Type != 3) return false;
        const float D[3] = { L.Origin[0] - P[0], L.Origin[1] - P[1], L.Origin[2] - P[2] };
        const float Square = D[0] * D[0] + D[1] * D[1] + D[2] * D[2], Distance = std::sqrt(Square);
        if (Distance <= 0 || L.Radius <= 0 || Distance >= L.Radius) return false;
        float Light = (std::max)(0.0f, (N[0] * D[0] + N[1] * D[1] + N[2] * D[2]) / Distance);
        if (L.Type == 2)
        {
            const float Along = (L.Dir[0] * D[0] + L.Dir[1] * D[1] + L.Dir[2] * D[2]) / Distance, Width = L.CosInner - L.CosOuter;
            const float Cone = Width > 0 ? std::clamp((Along - L.CosOuter) / Width, 0.0f, 1.0f) : Along >= L.CosOuter ? 1.0f : 0.0f;
            Light *= Cone > 0 ? std::pow(Cone, (float)L.Exponent) : 0.0f;
        }
        if (Light <= 0) return false;
        float Falloff = (1 - Square / (L.Radius * L.Radius)) / (1 + Square);
        if (!InverseSquare)   // the row squared, as the shaders read it
        {
            if (L.Def != LinearDef) return false;
            constexpr size_t Last = std::size(LinearFalloff) - 1;
            const float X = Distance / L.Radius * (float)Last;
            const size_t A = (std::min)((size_t)X, Last), B = (std::min)(A + 1, Last);
            Falloff = ((float)LinearFalloff[A] + ((float)LinearFalloff[B] - (float)LinearFalloff[A]) * (X - (float)A)) / 255;
            Falloff *= Falloff;
        }
        for (size_t K = 0; K < 3; K++) Out[K] += L.Color[K] * Light * Falloff;
        return true;
    }
}

void Surfaces(const Source& S, const Layout& L, Maps::WorldLayout& W, Maps::WorldBuilder::FetchLightmapUv UvOf)
{
    if (L.Count < 0 || S.World < 0 || At<uint32_t>(S.Zone, S.World + L.Count) == 0) return;
    W.Lightmap = L.Surface, W.NoLightmap = NoPage, W.LightmapUv = std::move(UvOf);
    W.SunLit = [&S, &L](int64_t Surface) { return L.SunEverywhere || NamesSun(S, L, Surface); };
}

void Read(const Source& S, const Layout& L, const Maps::WorldLayout& W, const Maps::WorldBuilder::Fetch& Read, Maps::MapScene& Scene)
{
    const auto Count = [&S](const char* Name, size_t N) {
        if (S.Count && N) S.Count(Name, N);
    };
    const auto& Z = S.Zone;
    if (L.Count < 0 || S.World < 0) return;
    const uint32_t Pages = (std::min)(At<uint32_t>(Z, S.World + L.Count), MostPages);
    const int64_t Array = S.Target(S.World + L.Pages);
    if (Array < 0 || W.Surfaces < 0 || W.Indices < 0) return;

    // each page's surfaces: which name the sun, and those naming lamps, their triangles by their set of lights
    std::vector<bool> Sunlit(Pages, false);
    std::map<uint32_t, std::vector<T5PrimaryLights::Triangle>> Tris;
    std::map<std::vector<uint32_t>, uint32_t> Sets;
    std::vector<std::vector<uint32_t>> SetLights;
    for (uint32_t K = 0; K < W.SurfaceCount; K++)
    {
        const int64_t Sf = W.Surfaces + (int64_t)K * W.SurfaceSize;
        const uint8_t Page = At<uint8_t>(Z, Sf + L.Surface);
        if (Page >= Pages || (W.Skip && W.Skip->count(K))) continue;
        if (L.SunEverywhere)
        {
            Sunlit[Page] = true;
            continue;
        }
        std::vector<uint32_t> Lamps;
        for (const uint32_t Li : LightsOf(S, L, Sf))
        {
            if (Li >= S.Lamps.size()) continue;
            if (S.Lamps[Li].Type == 1) Sunlit[Page] = true;
            else if (S.Lamps[Li].Type == 2 || S.Lamps[Li].Type == 3) Lamps.push_back(Li);
        }
        if (Lamps.empty()) continue;
        Count("map_lamp_surfaces", 1);
        if (!L.InverseSquare && std::any_of(Lamps.begin(), Lamps.end(), [&](uint32_t Li) { return S.Lamps[Li].Def != LinearDef; })) Count("map_light_falloffs_unread", 1);
        const auto [Set, New] = Sets.try_emplace(Lamps, (uint32_t)SetLights.size());
        if (New) SetLights.push_back(Lamps);
        const uint32_t First = At<uint32_t>(Z, Sf + W.FirstVertex) + (W.VertexBase ? W.VertexBase(Sf) : 0u), Base = At<uint32_t>(Z, Sf + W.BaseIndex);
        const uint32_t N = At<uint16_t>(Z, Sf + W.TriCount);
        for (uint32_t T = 0; T < N && (uint64_t)Base + T * 3 + 3 <= W.IndexCount; T++)
        {
            T5PrimaryLights::Triangle Tr;
            Tr.Light = Set->second;
            bool Ok = true;
            for (uint32_t C = 0; C < 3 && Ok; C++)
            {
                const uint32_t Vi = First + At<uint16_t>(Z, W.Indices + ((int64_t)Base + T * 3 + C) * 2);
                Maps::Vertex V;
                Ok = Read(Vi, V) && W.LightmapUv && W.LightmapUv(Vi, Tr.V[C].Uv);
                if (Ok) std::copy(V.Pos, V.Pos + 3, Tr.V[C].Pos), std::copy(V.Normal, V.Normal + 3, Tr.V[C].Normal);
            }
            if (Ok) Tris[Page].push_back(Tr);
        }
    }

    const Maps::Sky& Sky = Scene.Sky;
    for (uint32_t K = 0; K < Pages; K++)
    {
        const int64_t Pair = L.Three ? S.Target(Array + (int64_t)K * S.PointerSize) + S.PointerSize : Array + (int64_t)K * 2 * S.PointerSize;
        if (L.Three && Pair < S.PointerSize) continue;
        const int64_t Secondary = S.Target(Pair + S.PointerSize), Primary = S.Target(Pair), Direction = L.Three ? S.Target(Pair + 2 * (int64_t)S.PointerSize) : -1;
        Maps::Lightmap Lm;
        std::string Why;
        if (Secondary < 0 || !ReadPages(ImageAt(S, L, Secondary), ImageAt(S, L, Direction), L, Lm, Why))
        {
            Count("map_lightmaps_unread", 1);
            if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] lightmap %u not read: %s\n", K, Why.c_str());
            continue;
        }
        Lm.Index = (int)K;
        Lm.Source = S.Text(Secondary + L.Name);
        const auto Lamps = Tris.find(K);
        std::vector<float> Seen;
        const BakedPages::Image Mask = ImageAt(S, L, Primary);
        if ((Sunlit[K] || Lamps != Tris.end()) && !BakedPages::Texels(Mask, Seen, Why)) Count("map_lightmap_primaries_unread", 1);
        const size_t Texels = Seen.size() / 4;
        if (Texels && Sunlit[K] && Sky.SunBrightness > 0)
        {
            Lm.SunWidth = Mask.Width, Lm.SunHeight = Mask.Height;
            Lm.SunVisibility.resize(Texels);
            for (size_t T = 0; T < Texels; T++)
            {
                float V = Seen[T * 4];
                if (L.Three)   // the shader's smoothstep about the edge, its width r_sdfShadowPenumbra: 0 by default, here narrow
                {
                    constexpr float Width = 0.04f;
                    V = std::clamp((V * 2 - 1 + Width) / (2 * Width), 0.0f, 1.0f);
                    V = V * V * (3 - 2 * V);
                }
                Lm.SunVisibility[T] = (uint8_t)std::clamp(std::lround(V * 255), 0L, 255L);
            }
            for (int C = 0; C < 3; C++) Lm.BasisSun[C] = Sky.SunColor[C] * Sky.SunBrightness;
        }
        if (Texels && Lamps != Tris.end())
        {
            for (size_t T = 0; T < Texels; T++) Seen[T * 4 + 1] = Seen[T * 4];   // (BakeWith reads green)
            size_t Texel = 0;
            const auto Shade = [&](uint32_t Set, const float* P, const float* N, float* Out) {
                Out[0] = Out[1] = Out[2] = 0;
                bool Any = false;
                for (const uint32_t Li : SetLights[Set]) Any = Lit(S.Lamps[Li], L.InverseSquare, P, N, Out) || Any;
                return Any;
            };
            Lm.Primary = T5PrimaryLights::BakeWith(Shade, Lamps->second, Lm.Width, Lm.Height, Seen, Mask.Width, Mask.Height, Texel);
            Count("map_lamp_texels", Texel);
            if (!Texel) Lm.Primary.clear();
        }
        Scene.Lightmaps.push_back(std::move(Lm));
        Count("map_lightmaps", 1);
    }
    if (!Scene.Lightmaps.empty() && L.SunEverywhere) Scene.LampsLive = true;   // no page holds more than their bounce
    if (!Scene.Lightmaps.empty() && (Sky.Sun[0] || Sky.Sun[1] || Sky.Sun[2]))
        Scene.Sky.HasLight = Scene.Sky.ExposureUnread = true, Scene.Sky.SunLight = Sky.SunBrightness;
}
}
