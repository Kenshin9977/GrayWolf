#include "stdafx.h"

#include "PreviewCamoStack.h"
#include "ModelPreview.h"   // PreviewCamoMaps

#include <algorithm>
#include <cmath>

using Materials::StackCover;
using Materials::ValueTrack;

// What each step does is told in CamoDescription.h (CamoMaterial::Stacked, StackCover, UvMotion's Corner)
const char* PreviewCamoStackHlsl()
{
    return R"(
struct StackLayer { float4 Place, Shift, Bend, Cell, Through, Edge, View, Tint, Light, Has, Range, Next, Own; };
cbuffer CamoStack : register(b8)
{
    float4 StackHas, StackFlow;
    StackLayer StackLayers[7];
};
Texture2D<float4> StackCovers[3]  : register(t41);
Texture2D<float4> StackWorn       : register(t44);
Texture2D<float4> StackFlowMap    : register(t45);
Texture2D<float4> StackColour[7]  : register(t46);
Texture2D<float4> StackNog[7]     : register(t53);
Texture2D<float4> StackThrough[7] : register(t60);
Texture2D<float4> StackLight[7]   : register(t67);
Texture2D<float4> StackSpecular   : register(t74);
Texture2D<float4> StackOcclusion  : register(t75);

// a nog's normal (g and a), as DecodeNormal's third
float2 StackNormal(float4 t, float scale)
{
    float2 uv = (float2(t.g, t.a) * 2 - 1) * scale;
    float3 o = float3((uv.x + uv.y) * 0.5, (uv.x - uv.y) * 0.5, 0);
    o.z = max(1 - abs(o.x) - abs(o.y), 0);
    return normalize(o).xy;
}

// the gloss of two normals' slopes added (Vanguard's weapon shaders' fit)
float StackGloss(float a, float b)
{
    float s = a + b, p = a * b, q = a * a + b * b;
    return saturate((1.201167 * s - 0.537868 - 0.219712 * p - 0.658834 * q) / (1 - 0.103257 * s - 0.970829 * p + 0.254099 * q));
}

float StackWeight(StackLayer L, float map, float cover)
{
    if (L.Through.x < 0.5) return cover;
    if (L.Through.x < 1.5) return saturate(map * cover);
    float s = L.Through.w > 0.5 ? L.Edge.z : cover;
    float q = L.Through.y > 0.5 ? s : 1 - s, w;
    if (L.Through.x > 2.5) w = saturate(L.Edge.x * sin((q - map) * 2 * PI + PI * 0.5) + L.Edge.y);
    else
    {
        float h = min(L.Edge.x * 0.5, 0.5 - abs(0.5 - q));
        float r = h > 1e-5 ? saturate((map - q + h) / (2 * h)) : (map > q ? 1 : 0);
        if (L.Through.z > 0.5) r = 4 * r * (1 - r);
        w = L.Edge.y == 1 ? r : pow(max(r, 1e-6), L.Edge.y);
        w = r <= 0 ? 0 : saturate(w);
    }
    return L.Through.w > 0.5 ? w * cover : w;
}

float4 StackPS(CamoIn i) : SV_Target0
{
    float2 uv = i.TexCoord;
    float3 V = normalize(EyePosition - i.PositionWS.xyz);
    float3 Ng = normalize(i.NormalWS);
    if (dot(Ng, V) < 0) Ng = -Ng;
    KeyShadow = PreviewShadowAt(i.PositionWS.xyz, Ng, i.PositionPS.xy, true);
    float3x3 Frame = CamoFrame(i.PositionWS.xyz, Ng, uv);
    float3x3 Other = CamoFrame(i.PositionWS.xyz, Ng, i.Second);
    float3 Vt = mul(Frame, V);

    // the material's own surface
    float4 albedo = (Flags & 1) ? AlbedoMap.Sample(Surface, uv * AlbedoPlace.xy + AlbedoPlace.zw) : float4(BaseColor.rgb, 1);
    if (StackHas.w > 0.5) clip(albedo.a - Cutoff);
    if (Flags & 8192) albedo.rgb *= lerp(1, ColorTint.rgb, max(ColorTint.w, dot(ColorMask.Sample(Surface, uv), ColorMaskChannel)));
    float3 colour = albedo.rgb;
    float shine = (Flags & 8) ? dot(MetalnessMap.Sample(Surface, uv), MetalMask) : 0.1 + 0.9 * MetalValue;
    if ((Flags & 8) && GlossParams.z < 0.5) shine = 0.1 + 0.9 * shine;   // (a metalness as a reflectance)
    float3 N0 = (Flags & 2) ? DecodeNormal(NormalMap.Sample(Surface, uv)) : float3(0, 0, 1);
    float2 bent = N0.xy;
    const float bias = GlossParams.w != 0 ? abs(GlossParams.w) : 2;
    const bool ranged = GlossParams.x >= 0;
    float gloss;
    if (Flags & 4)
    {
        gloss = dot(RoughnessMap.Sample(Surface, uv), RoughMask);
        if (RoughInvert < 0.5) gloss = 1 - gloss;
    }
    else gloss = ranged ? saturate((log2(max(2 / pow(max(RoughValue, 0.03), 4) - bias, 1)) - GlossParams.x) / (GlossParams.y - GlossParams.x)) : 1 - RoughValue;
    float ao = (Flags & 32) ? dot(OcclusionMap.Sample(Surface, uv), OcclusionMask) : 1;
    float3 light = (Flags & 64) ? EmissiveMap.Sample(Surface, uv * RoughSpan.zw).rgb * EmissiveColor.rgb : 0;

    float4 covers[3] = { StackCovers[0].Sample(Surface, uv), StackCovers[1].Sample(Surface, uv), StackCovers[2].Sample(Surface, uv) };
    float worn = StackWorn.Sample(Surface, uv).r;
    float2 flow = 0;
    if (StackHas.y > 0.5) flow = StackFlowMap.Sample(Surface, (StackHas.z > 0.5 ? i.Second : uv) * StackFlow.xy + StackFlow.zw).rg * 2 - 1;
    float nv = saturate(dot(normalize(mul(float3(N0.xy, max(N0.z, 0.05)), Frame)), V));
    float2 slant = -Vt.xy / max(Vt.z, 0.05), soft = saturate((slant + 5) / 10);
    slant = 10 * soft * soft * (3 - 2 * soft) - 5;

    float shows = 0, own = 0;
    float3 ownColour = 0, ownShine = 0;
    [unroll] for (int k = 0; k < 7; k++)
    {
        if (k >= (int)StackHas.x) break;
        StackLayer L = StackLayers[k];
        float cover = (L.Cell.z < 0.5 ? covers[0] : L.Cell.z < 1.5 ? covers[1] : covers[2])[(int)L.Has.y];
        if (L.View.x != 0) cover = saturate(pow(max(L.View.z > 0.5 ? 1 - nv : nv, 1e-4), L.View.x) * L.View.y * cover);
        if (L.Cell.w > 0.5) cover *= worn;

        float2 p = (L.Own.x > 0.5 ? i.Second : uv) + flow * L.Bend.x + slant * L.Bend.y;
        p = ((p - 0.5) * L.Place.xy + 0.5) * L.Place.zw;
        p = float2(L.Shift.z * p.x - L.Shift.w * p.y, L.Shift.w * p.x + L.Shift.z * p.y) + L.Shift.xy;
        float2 dx = ddx(p), dy = ddy(p);
        // a flipbook: its cell (p), the one it fades into (q); a map that is no sheet (CamoMaterial::OneImage,
        // the bits of one) read where the layer lays it (p1), never faded
        const float2 p1 = p, dx1 = dx, dy1 = dy;
        const int one = L.Bend.z > 0 ? (int)L.Own.w : 0;
        float2 q = p;
        if (L.Bend.z > 0) q = (frac(p) + L.Next.xy) / L.Bend.zw, p = (frac(p) + L.Cell.xy) / L.Bend.zw, dx /= L.Bend.zw, dy /= L.Bend.zw;

        float through = 1;
        if (L.Through.x > 0.5)
        {
            through = StackThrough[k].SampleGrad(Surface, (one & 4) ? p1 : p, (one & 4) ? dx1 : dx, (one & 4) ? dy1 : dy)[(int)L.Next.w];
            if (L.Next.z > 0 && !(one & 4)) through = lerp(through, StackThrough[k].SampleGrad(Surface, q, dx, dy)[(int)L.Next.w], L.Next.z);
        }
        float w = StackWeight(L, through, cover);
        shows = max(shows, w);
        if (L.Tint.w > 0.5)
        {
            float4 c = StackColour[k].SampleGrad(Surface, (one & 1) ? p1 : p, (one & 1) ? dx1 : dx, (one & 1) ? dy1 : dy);
            if (L.Next.z > 0 && !(one & 1)) c = lerp(c, StackColour[k].SampleGrad(Surface, q, dx, dy), L.Next.z);
            if (L.Own.y > 0.5) own = w, ownColour = c.rgb * L.Tint.rgb;
            else colour = lerp(colour, c.rgb * L.Tint.rgb, w), shine = lerp(shine, c.a * L.Range.x + L.Range.y, w);
        }
        if (L.Own.y > 0.5)
        {
            float4 s = StackSpecular.SampleGrad(Surface, p, dx, dy);
            ownShine = s.rgb, gloss = lerp(gloss, s.a, w);
            if (L.Own.z > 0.5) ao *= lerp(1, StackOcclusion.SampleGrad(Surface, p, dx, dy).r, w);
            if (L.Has.x > 0.5)
            {
                // its slope, along the UVs it is laid by, along the first ones
                float2 d = StackNormal(StackNog[k].SampleGrad(Surface, p, dx, dy), L.Has.z);
                if (L.Own.x > 0.5)
                {
                    float3 world = d.x * Other[0] + d.y * Other[1];
                    d = float2(dot(world, Frame[0]), dot(world, Frame[1]));
                }
                bent += d * w;
            }
        }
        else if (L.Has.x > 0.5)
        {
            float4 n = StackNog[k].SampleGrad(Surface, (one & 2) ? p1 : p, (one & 2) ? dx1 : dx, (one & 2) ? dy1 : dy);
            float2 d = StackNormal(n, L.Has.z);
            if (L.Edge.w > 0.5) bent = lerp(bent, d, w), ao = lerp(ao, n.b, w);
            else bent += d * w, ao = lerp(ao, fmod(L.Has.w, 2) > 0.5 ? n.b : min(ao, n.b), w);
            float g = n.r * L.Range.z + L.Range.w;
            gloss = lerp(gloss, L.Has.w > 1.5 ? StackGloss(gloss, g) : g, w);
        }
        if (L.Light.w > 0.5)
        {
            float3 e = StackLight[k].SampleGrad(Surface, (one & 8) ? p1 : p, (one & 8) ? dx1 : dx, (one & 8) ? dy1 : dy).rgb;
            if (L.Next.z > 0 && !(one & 8)) e = lerp(e, StackLight[k].SampleGrad(Surface, q, dx, dy).rgb, L.Next.z);
            light = lerp(light, e * L.Light.rgb, w);
        }
    }
    clip(shows - 1.0 / 255);   // none of it here: the material as it was drawn

    float3 N = normalize(mul(normalize(float3(bent, max(N0.z, 0.05))), Frame));
    if (GlossParams.w < 0) gloss = 1 - sqrt(saturate(1 - gloss));   // (the sqrt decode)
    float rough = ranged ? pow(2 / (exp2(GlossParams.x + gloss * (GlossParams.y - GlossParams.x)) + bias), 0.25) : 1 - gloss;
    rough = clamp(rough, 0.03, 1);
    float metal = saturate((shine - 0.1) / 0.9);
    float3 cDiff = colour * (1 - metal), cSpec = min(shine, 0.1) * (1 - metal) + colour * metal;
    if (NoSpecular > 0.5) cDiff = colour, cSpec = 0.04;
    cDiff = lerp(cDiff, ownColour, own), cSpec = lerp(cSpec, ownShine, own);
    return float4(LightSurface(V, N, cDiff, cSpec, rough, ao * PreviewScreenAO(i.PositionPS.xy)) + light, 1);
}
)";
}

PreviewGpuCamoStack::Constants PreviewGpuCamoStack::At(float Seconds) const
{
    const auto Turn = [](double V) { return (float)(V - std::floor(V)); };
    Constants C{};
    C.Has[0] = (float)Layers.size(), C.Has[1] = Flow ? 1.0f : 0.0f;
    for (size_t K = 0; K < Layers.size(); K++)
    {
        const Layer& S = Layers[K];
        const Materials::CamoMaterial& L = S.Look;
        const Materials::UvMotion& M = L.Motion;
        LayerConstants& O = C.Layers[K];

        // its driven values, in place of its own
        float Offset[2] = { M.Offset[0], M.Offset[1] }, Push = L.Push[0], Weight = 1, Gain = 1, Tint[3], Light[3] = {};
        for (int c = 0; c < 3; c++)
        {
            Tint[c] = L.Surface.Color.Whole ? L.Surface.Color.Color[c] : 1.0f;
            if (!L.Glow.empty()) Light[c] = L.Glow[0].Color[c] * L.Glow[0].Brightness;
        }
        const int Cells = std::max(M.Columns, 1) * std::max(M.Rows, 1);
        int Cell = Cells > 1 && M.FrameTime > 0 ? (int)std::fmod(std::floor(Seconds / M.FrameTime), (double)Cells) : 0;
        float Past = Cells > 1 && M.FrameTime > 0 ? Turn((double)Seconds / M.FrameTime) : 0.0f;
        for (const ValueTrack& T : L.Tracks)
        {
            float V[4];
            T.At(Seconds, V);
            switch (T.On)
            {
            case ValueTrack::Target::Weight: Weight = V[0]; break;
            case ValueTrack::Target::Emission: Gain = V[0]; break;
            case ValueTrack::Target::Tint: std::copy_n(V, 3, Tint); break;
            case ValueTrack::Target::EmissionColor: std::copy_n(V, 3, Light); break;
            case ValueTrack::Target::UvOffset: Offset[0] = V[0], Offset[1] = V[1]; break;
            case ValueTrack::Target::Distortion: Push = V[0]; break;
            case ValueTrack::Target::Frame: Cell = std::max((int)V[0], 0) % Cells, Past = Turn(V[0]); break;
            }
        }

        const double A = (M.Rotate + 360.0 * Turn(M.TurnRate * (double)Seconds / 360.0)) * 0.017453292519943;
        for (int c = 0; c < 2; c++)
            O.Place[c] = M.Centred[c], O.Place[2 + c] = M.Tile[c], O.Shift[c] = Offset[c] + Turn(M.Scroll[c] * (double)Seconds);
        O.Shift[2] = (float)std::cos(A), O.Shift[3] = (float)std::sin(A);
        O.Bend[0] = Flow ? Push : 0.0f, O.Bend[1] = M.Parallax;
        if (Cells > 1) O.Bend[2] = (float)M.Columns, O.Bend[3] = (float)M.Rows, O.Cell[0] = (float)(Cell % M.Columns), O.Cell[1] = (float)(Cell / M.Columns);
        if (const int After = (Cell + 1) % Cells; Cells > 1 && M.CellsFade)
            O.Next[0] = (float)(After % M.Columns), O.Next[1] = (float)(After / M.Columns), O.Next[2] = Past;
        O.Next[3] = (float)std::clamp(L.Stack.Through.Channel, 0, 3);
        O.Own[0] = L.SecondUV ? 1.0f : 0.0f, O.Own[1] = L.OwnSpecular && Specular ? 1.0f : 0.0f, O.Own[2] = Occlusion ? 1.0f : 0.0f;
        O.Own[3] = (float)L.OneImage;
        O.Cell[2] = (float)S.Cover, O.Cell[3] = S.Worn && Worn ? 1.0f : 0.0f;
        const StackCover& W = L.Stack;
        O.Through[0] = !S.Through ? 0.0f : W.By == StackCover::Mode::Multiply ? 1.0f : W.By == StackCover::Mode::Edge ? 2.0f : 3.0f;
        O.Through[1] = W.Inverted ? 1.0f : 0.0f, O.Through[2] = W.Band ? 1.0f : 0.0f, O.Through[3] = W.Driven ? 1.0f : 0.0f;
        O.Edge[0] = W.Edge[0], O.Edge[1] = W.Edge[1], O.Edge[2] = Weight, O.Edge[3] = L.ReplacesNormal ? 1.0f : 0.0f;
        O.View[0] = W.ViewPower, O.View[1] = W.ViewScale, O.View[2] = W.ViewInverse ? 1.0f : 0.0f;
        for (int c = 0; c < 3; c++) O.Tint[c] = Tint[c], O.Light[c] = Light[c] * Gain;
        O.Tint[3] = S.Colour ? 1.0f : 0.0f, O.Light[3] = S.Light ? 1.0f : 0.0f, O.Has[0] = S.Nog ? 1.0f : 0.0f;
        O.Has[1] = (float)std::clamp(L.Mask.Channel, 0, 3), O.Has[2] = L.NormalScale, O.Has[3] = (L.MixesOcclusion ? 1.0f : 0.0f) + (L.CombinesGloss ? 2.0f : 0.0f);
        O.Range[0] = L.ReflectanceRange[0], O.Range[1] = L.ReflectanceRange[1], O.Range[2] = L.GlossRange[0], O.Range[3] = L.GlossRange[1];

        if (!L.Flow.Empty())
        {
            const Materials::UvMotion& F = L.Flow.Motion;
            C.Has[2] = L.Flow.BaseUV ? 0.0f : 1.0f;
            for (int c = 0; c < 2; c++) C.Flow[c] = F.Tile[c], C.Flow[2 + c] = F.Offset[c] + Turn(F.Scroll[c] * (double)Seconds);
        }
    }
    return C;
}

void PreviewGpuCamoStack::Bind(ID3D11DeviceContext* Ctx, const PreviewGpuMaterial& Base) const
{
    ID3D11ShaderResourceView* Own[] = { Base.Albedo.Get(), Base.Normal.Get(), Base.Roughness.Get(), Base.Emissive.Get() };
    Ctx->PSSetShaderResources(0, 4, Own);
    ID3D11ShaderResourceView* More[] = { Base.Occlusion.Get(), Base.Specular.Get(), Base.Metalness.Get() };
    Ctx->PSSetShaderResources(6, 3, More);
    ID3D11ShaderResourceView* Tint[] = { Base.ColorMask.Get() };
    Ctx->PSSetShaderResources(18, 1, Tint);
    ID3D11ShaderResourceView* Maps[MaxCovers + 4 + 4 * MaxLayers] = { Covers[0].Get(), Covers[1].Get(), Covers[2].Get(), Worn.Get(), Flow.Get() };
    for (size_t K = 0; K < Layers.size(); K++)
    {
        ID3D11ShaderResourceView** At = Maps + MaxCovers + 2 + K;
        At[0] = Layers[K].Colour.Get(), At[MaxLayers] = Layers[K].Nog.Get(), At[2 * MaxLayers] = Layers[K].Through.Get(), At[3 * MaxLayers] = Layers[K].Light.Get();
    }
    Maps[MaxCovers + 2 + 4 * MaxLayers] = Specular.Get(), Maps[MaxCovers + 3 + 4 * MaxLayers] = Occlusion.Get();
    Ctx->PSSetShaderResources(41, (UINT)std::size(Maps), Maps);
}

void PreviewGpuCamoStack::Unbind(ID3D11DeviceContext* Ctx)
{
    ID3D11ShaderResourceView* None[MaxCovers + 4 + 4 * MaxLayers] = {};
    Ctx->PSSetShaderResources(41, (UINT)std::size(None), None);
}

std::shared_ptr<PreviewGpuCamoStack> UploadPreviewCamoStack(ID3D11Device* Dev, const std::vector<std::shared_ptr<PreviewCamoMaps>>& Camo, int MaxSize,
                                                            PreviewSrvCache& Made)
{
    auto Out = std::make_shared<PreviewGpuCamoStack>();
    const auto Srv = [&](const PreviewImage& I, bool Srgb) -> PreviewGpuCamoStack::Srv {
        if (I.Empty()) return {};
        auto& At = Made[{ I.Dds ? (const void*)I.Dds.get() : (const void*)I.Image.get(), Srgb }];
        if (!At) At = CreatePreviewSRV(Dev, I, Srgb, MaxSize);
        return At;
    };
    std::vector<std::string> Covers;
    for (const auto& M : Camo)
    {
        if (!M->Look.Stacked || Out->Layers.size() >= PreviewGpuCamoStack::MaxLayers) continue;
        PreviewGpuCamoStack::Layer L;
        L.Look = M->Look;
        // the part of the material it covers: its map not read, it is left out
        const auto It = std::find(Covers.begin(), Covers.end(), L.Look.Mask.Path);
        L.Cover = (int)(It - Covers.begin());
        if (It == Covers.end())
        {
            if (Covers.size() >= PreviewGpuCamoStack::MaxCovers || !(Out->Covers[Covers.size()] = Srv(M->Mask, false))) continue;
            Covers.push_back(L.Look.Mask.Path);
        }
        // (and so for a mask of its own)
        if (!L.Look.Stack.Through.Empty() && !(L.Through = Srv(M->Through, false))) continue;
        L.Colour = Srv(M->Surface.Albedo, true), L.Nog = Srv(M->Surface.Roughness, false);
        if (!M->Glow.empty()) L.Light = Srv(M->Glow[0], true);
        if (!L.Look.Stack.Worn.Empty() && !Out->Worn) Out->Worn = Srv(M->Worn, false);
        L.Worn = !L.Look.Stack.Worn.Empty();
        if (!Out->Flow) Out->Flow = Srv(M->Flow, false);
        if (L.Look.OwnSpecular && !Out->Specular) Out->Specular = Srv(M->Surface.Specular, true), Out->Occlusion = Srv(M->Surface.Occlusion, false);
        Out->Moves = Out->Moves || L.Look.Moves();
        Out->Layers.push_back(std::move(L));
    }
    return Out->Layers.empty() ? nullptr : Out;
}
