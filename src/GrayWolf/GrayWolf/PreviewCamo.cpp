#include "stdafx.h"

#include "PreviewCamo.h"
#include "AppLog.h"
#include "CamoDescription.h"
#include "ModelPreview.h"   // PreviewMaterial, PreviewCamoMaps
#include "PreviewCamoStack.h"
#include "PreviewD3D.h"

#include <DirectXMath.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace
{
    // What both passes' pixel shaders start from, after the model renderer's shader (its constants)
    const char* kCamoCommon = R"(
struct CamoIn
{
    float2 TexCoord   : TEXCOORD0;
    float4 PositionWS : TEXCOORD1;
    float3 NormalWS   : TEXCOORD2;
    float2 Second     : TEXCOORD3;
    float4 PositionPS : SV_Position;
};
CamoIn CamoVS(float3 Position : POSITION, float3 Normal : NORMAL, float2 TexCoord : TEXCOORD0, float2 Second : TEXCOORD1)
{
    CamoIn o;
    o.TexCoord = TexCoord;
    o.PositionWS = float4(mul(float4(Position, 1), World).xyz, 1);
    o.NormalWS = normalize(mul(Normal, WorldInverseTranspose));
    o.Second = Second;
    o.PositionPS = mul(float4(Position, 1), WorldViewProj);
    return o;
}

// the tangent frame PerturbNormal makes, for the view direction too
float3x3 CamoFrame(float3 p, float3 n, float2 uv)
{
    float3 dp1 = ddx(p), dp2 = ddy(p);
    float2 duv1 = ddx(uv), duv2 = ddy(uv);
    float3x3 M = float3x3(dp1, dp2, cross(dp1, dp2));
    float2x3 inv = float2x3(cross(M[1], M[2]), cross(M[2], M[0]));
    float3 t = mul(float2(duv1.x, duv2.x), inv);
    float3 b = mul(float2(duv1.y, duv2.y), inv);
    float s = rsqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    return float3x3(t * s, b * s, n);
}
)";

    // After the model renderer's shader (its constants, maps, lighting). What each step does is told in
    // CamoDescription.h, where each game's reader puts what its own shaders do.
    const char* kCamoShader = R"(
struct CamoMotion { float4 Place, Turn, Pulse, More, Cells, Also; };
struct CamoLayer { CamoMotion Uv; float4 Push, Color, Flick, FlickTo, FlickChannel, View; };
cbuffer Camo : register(b8)
{
    float4 CamoUv, CamoMove, CamoMaskChannel, CamoBlend, CamoFlow, CamoLight, CamoCover, CamoHas, CamoCoverHas;
    float4 CamoShadeChannel, CamoRiseChannel, CamoFallChannel, CamoRevealChannel, CamoBaseGloss, CamoGloss, CamoTiles, CamoSpecularTile;
    CamoMotion CamoSurface, CamoFlowUv, CamoShadeUv, CamoRiseUv;
    CamoLayer CamoGlow[4];
};
Texture2D<float4> CamoBaseNormal : register(t41);
Texture2D<float4> CamoBaseRough  : register(t42);
Texture2D<float4> CamoBaseAlbedo : register(t43);
Texture2D<float4> CamoMask   : register(t44);
Texture2D<float4> CamoFlowMap: register(t45);
Texture2D<float4> CamoShade  : register(t46);
Texture2D<float4> CamoRise   : register(t47);
Texture2D<float4> CamoFall   : register(t48);
Texture2D<float4> CamoReveal : register(t49);
Texture2D<float4> CamoGlowMap[4] : register(t50);
Texture2D<float4> CamoFlicker: register(t54);

// a map read by its motion (Materials::UvMotion), pushed by Push; View: the view over its depth, reversed
float4 CamoSample(Texture2D<float4> Map, CamoMotion m, float2 uv, float2 View, float2 Push)
{
    float t = CamoMove.z;
    if (m.Cells.x > 0 && m.Cells.w < 0.5)
    {
        float n = m.Cells.x * m.Cells.y, cell = fmod(trunc(t / m.Cells.z), n);
        float2 at = float2(fmod(cell, m.Cells.x), m.Cells.y - 1 - floor(cell / m.Cells.x));
        return Map.SampleGrad(Surface, (2 * frac(uv * 0.5) + at) / m.Cells.xy + Push, ddx(uv) / m.Cells.xy, ddy(uv) / m.Cells.xy);
    }
    float2 p = (uv - 0.5 + View * m.Pulse.w + m.Place.zw) * m.Place.xy;
    float a = radians(m.Turn.x * (1 + m.Turn.y * t) + m.Also.x * t), c = cos(a), s = sin(a);
    p = float2(c * p.x + s * p.y, c * p.y - s * p.x);
    p += m.Turn.zw * t * (m.More.w > 0.5 ? 1 : m.Place.xy);
    p /= lerp(m.Pulse.x, m.Pulse.y, 0.5 - 0.5 * cos(m.Pulse.z * t));
    p += (m.More.xy > 0) * (0.5 * sin(m.More.xy * t) + 0.5) * m.Place.xy;
    p += 0.5;
    float2 dx = ddx(p), dy = ddy(p);
    if (m.More.z == 1 || m.More.z == 3) p.x = saturate(p.x);
    if (m.More.z >= 2) p.y = saturate(p.y);
    if (m.Cells.x > 0)
    {
        float cell = fmod(floor(t / m.Cells.z), m.Cells.x * m.Cells.y);
        p = (frac(p) + float2(fmod(cell, m.Cells.x), floor(cell / m.Cells.x))) / m.Cells.xy;
        dx /= m.Cells.xy, dy /= m.Cells.xy;
    }
    return Map.SampleGrad(Surface, p + Push, dx, dy);
}

// a map of the surface beside its colour: moved with it, or at its own scale
float4 CamoBeside(Texture2D<float4> Map, float2 Tile, float2 uv, float2 View, float2 Push)
{
    return CamoSpecularTile.z > 0.5 ? Map.Sample(Surface, uv * Tile) : CamoSample(Map, CamoSurface, uv, View, Push);
}

float CamoViewTerm(float nv, float power, float reversed)
{
    return power == 0 ? 1 : pow(max(reversed > 0.5 ? 1 - nv : nv, 1e-4), power);
}

// one layer of light over those before it; Plain: at a brightness of at most 1, for what it covers
void CamoAddLight(CamoLayer L, Texture2D<float4> Map, float2 uv, float2 View, float2 flow, float nv, inout float3 light, inout float3 plain)
{
    float4 map = L.FlickTo.w > 0.5 ? CamoSample(Map, L.Uv, uv, View, flow * L.Push.xy) : 1;
    float weight = L.Push.w;
    if (L.FlickTo.z > 0.5)
    {
        float f = abs(dot(CamoFlicker.SampleLevel(Surface, float2(L.Flick.x, L.Flick.y * CamoMove.z + L.Flick.z), 0), L.FlickChannel));
        weight *= lerp(L.FlickTo.x, L.FlickTo.y, pow(max(f, 1e-5), L.Flick.w));
    }
    float3 one = L.Color.rgb * map.rgb * map.a * weight * CamoViewTerm(nv, L.Color.w, L.View.x);
    float hides = 1 - saturate(map.a * L.Push.w);
    light = light * hides + one * L.Push.z;
    plain = plain * hides + one * min(L.Push.z, 1);
}

float4 CamoPS(CamoIn i) : SV_Target0
{
    const float3 Luma = float3(0.2126, 0.7152, 0.0722);
    float2 uv0 = i.TexCoord;
    if (CamoHas.w > 0.5) clip(CamoBaseAlbedo.Sample(Surface, uv0).a - CamoCoverHas.w);
    float2 own = CamoMove.w > 0.5 ? i.Second : uv0;
    float2 uv = float2(dot(CamoUv.xy, own), dot(CamoUv.zw, own)) + CamoMove.xy;

    float3 V = normalize(EyePosition - i.PositionWS.xyz);
    float3 Ng = normalize(i.NormalWS);
    if (dot(Ng, V) < 0) Ng = -Ng;
    KeyShadow = PreviewShadowAt(i.PositionWS.xyz, Ng, i.PositionPS.xy, true);
    float3x3 Frame = CamoFrame(i.PositionWS.xyz, Ng, uv0);
    float3 Vt = mul(Frame, V);
    float2 View = -Vt.xy / max(Vt.z, 0.05);

    float2 flow = 0;
    if (CamoFlow.z > 0.5) flow = CamoSample(CamoFlowMap, CamoFlowUv, CamoFlow.w > 0.5 ? uv0 : uv, View, 0).xy * 1.992 - 1;
    float2 push = flow * CamoFlow.xy;

    // the lit surface
    float4 albedo = (Flags & 1) ? CamoSample(AlbedoMap, CamoSurface, uv, View, push) : float4(BaseColor.rgb, 1);
    if (Flags & 8192) albedo.rgb *= lerp(1, ColorTint.rgb, max(ColorTint.w, dot(CamoSample(ColorMask, CamoSurface, uv, View, push), ColorMaskChannel)));
    float2 bent = (Flags & 2) ? DecodeNormal(CamoBeside(NormalMap, CamoTiles.xy, uv, View, push)).xy * CamoBlend.w : 0;
    float2 base = CamoBlend.z > 0.5 ? DecodeNormal(CamoBaseNormal.Sample(Surface, uv0)).xy : 0;
    float2 xy = CamoBlend.z > 0.5 ? bent * CamoBlend.x + base : bent;
    float3 N = normalize(mul(normalize(float3(xy, max(1 - 0.6 * dot(xy, xy), 0.05))), Frame));
    float nv = saturate(dot(N, V));

    float rough = RoughValue;
    if (CamoGloss.z > 0.5)
    {
        float r = (Flags & 4) ? dot(CamoBeside(RoughnessMap, CamoTiles.zw, uv, View, push), RoughMask) : 1 - CamoGloss.x;
        if (any(CamoBaseGloss != 0)) r = lerp(dot(CamoBaseRough.Sample(Surface, uv0), CamoBaseGloss), r, CamoBlend.y);
        rough = lerp(RoughSpan.x, RoughSpan.y, r);
    }
    else if ((Flags & 4) || CamoGloss.x >= 0)
    {
        float g = (Flags & 4) ? dot(CamoSample(RoughnessMap, CamoSurface, uv, View, push), RoughMask) : CamoGloss.x;
        if (any(CamoBaseGloss != 0)) g = lerp(dot(CamoBaseRough.Sample(Surface, uv0), CamoBaseGloss), g, CamoBlend.y);
        rough = GlossParams.x >= 0 ? pow(2 / (exp2(GlossParams.x + g * (GlossParams.y - GlossParams.x)) + 2), 0.25) : 1 - g;
    }
    rough = clamp(rough, 0.03, 1);
    float ao = (Flags & 32) ? dot(CamoSample(OcclusionMap, CamoSurface, uv, View, push), OcclusionMask) : 1;
    ao *= PreviewScreenAO(i.PositionPS.xy);
    float3 cSpec = (Flags & 16) ? CamoBeside(SpecularMap, CamoSpecularTile.xy, uv, View, push).rgb * SpecularParams.x : 0.04;
    float3 cDiff = albedo.rgb;
    if (NoSpecular > 0.5) cSpec = 0.04;
    float3 color = LightSurface(V, N, cDiff, cSpec, rough, ao);
    float lit = max(dot(color, Luma), 1e-4);
    if (CamoHas.z > 0.5) color *= dot(CamoSample(CamoShade, CamoShadeUv, uv, View, 0), CamoShadeChannel);

    // how much of it shows
    float shows = albedo.a;
    if (CamoHas.y > 0.5)
    {
        float rise = CamoCoverHas.x > 0.5 ? dot(CamoSample(CamoRise, CamoRiseUv, uv, View, push), CamoRiseChannel) : 0;
        float fall = CamoCoverHas.y > 0.5 ? dot(CamoSample(CamoFall, CamoSurface, uv, View, push), CamoFallChannel) : 0;
        float rim = CamoCover.y != 0 ? saturate(pow(max(nv, 1e-4), CamoCover.x) * CamoCover.y) : 0;
        shows *= saturate(rise + rim - fall + 1);
        if (CamoCoverHas.z > 0.5)
            shows *= saturate((dot(CamoSample(CamoReveal, CamoSurface, uv, View, push), CamoRevealChannel) - CamoCover.z) / max(CamoCover.w - CamoCover.z, 1e-4));
    }

    // its light, the layers one over the other
    float3 light = 0, plain = 0;
    if (CamoHas.x > 0.5) CamoAddLight(CamoGlow[0], CamoGlowMap[0], uv, View, flow, nv, light, plain);
    if (CamoHas.x > 1.5) CamoAddLight(CamoGlow[1], CamoGlowMap[1], uv, View, flow, nv, light, plain);
    if (CamoHas.x > 2.5) CamoAddLight(CamoGlow[2], CamoGlowMap[2], uv, View, flow, nv, light, plain);
    if (CamoHas.x > 3.5) CamoAddLight(CamoGlow[3], CamoGlowMap[3], uv, View, flow, nv, light, plain);
    float whole = CamoViewTerm(nv, CamoLight.x, CamoLight.y) * (CamoLight.z > 0.5 ? max(lit, CamoGloss.w) : 1) * (CamoLight.w > 0.5 ? shows : 1);
    color += light * whole;

    float covers = any(CamoMaskChannel != 0) ? saturate(dot(CamoMask.Sample(Surface, uv0), CamoMaskChannel)) : 1;
    if (CamoGloss.y > 0.5) return float4(color, 1);
    return float4(color, covers * saturate(shows + dot(plain * whole, Luma)));
}
)";

    void Channel(float (&To)[4], const Materials::Map& M) { for (int c = 0; c < 4; c++) To[c] = c == (M.Channel & 3) ? 1.0f : 0.0f; }

    PreviewGpuCamo::Motion MotionOf(const Materials::UvMotion& U)
    {
        PreviewGpuCamo::Motion M;
        for (int c = 0; c < 2; c++)
        {
            M.Place[c] = U.Tile[c], M.Place[2 + c] = U.Offset[c];
            M.Turn[2 + c] = U.Scroll[c], M.Pulse[c] = U.Pulse[c] != 0.0f ? U.Pulse[c] : 1.0f;
            M.More[c] = U.Wobble[c];
        }
        M.Turn[0] = U.Rotate, M.Turn[1] = U.Spin, M.Pulse[2] = U.PulseRate, M.Pulse[3] = U.Parallax;
        M.More[2] = (U.Clamp[0] ? 1.0f : 0.0f) + (U.Clamp[1] ? 2.0f : 0.0f), M.More[3] = U.ScrollUntiled ? 1.0f : 0.0f;
        M.Also[0] = U.TurnRate, M.Cells[3] = U.CellsLast ? 1.0f : 0.0f;
        if (U.Columns > 0) M.Cells[0] = (float)U.Columns, M.Cells[1] = (float)std::max(U.Rows, 1), M.Cells[2] = U.FrameTime != 0.0f ? U.FrameTime : 1.0f;
        return M;
    }
}

std::shared_ptr<PreviewGpuCamo> UploadPreviewCamo(ID3D11Device* Dev, const PreviewCamoMaps& S, const PreviewGpuMaterial& Base, int MaxSize)
{
    const Materials::CamoMaterial& D = S.Look;
    auto Out = std::make_shared<PreviewGpuCamo>();
    PreviewGpuCamo::Constants& C = Out->C;
    Out->Surface = UploadPreviewMaterial(Dev, S.Surface, MaxSize);
    const auto Srv = [&](const PreviewImage& I, bool Srgb) { return I.Empty() ? ComPtr<ID3D11ShaderResourceView>() : CreatePreviewSRV(Dev, I, Srgb, MaxSize); };
    Out->Mask = Srv(S.Mask, false), Out->Flow = Srv(S.Flow, false), Out->Shade = Srv(S.Shade, false);
    Out->Rise = Srv(S.Rise, false), Out->Fall = Srv(S.Fall, false), Out->Reveal = Srv(S.Reveal, false);

    const float A = DirectX::XMConvertToRadians(D.Rotation), Cs = std::cos(A), Sn = std::sin(A);
    C.Uv[0] = Cs * D.Scale[0], C.Uv[1] = -Sn * D.Scale[1], C.Uv[2] = Sn * D.Scale[0], C.Uv[3] = Cs * D.Scale[1];
    C.Move[0] = D.Translation[0], C.Move[1] = D.Translation[1], C.Move[3] = D.UVSet > 0 ? 1.0f : 0.0f;
    if (Out->Mask) Channel(C.MaskChannel, D.Mask);
    C.Blend[0] = D.NormalBlend, C.Blend[1] = D.GlossBlend, C.Blend[2] = D.KeepsBaseNormal && Base.Normal ? 1.0f : 0.0f, C.Blend[3] = D.Surface.NormalStrength;
    C.Flow[0] = D.Push[0], C.Flow[1] = D.Push[1], C.Flow[2] = Out->Flow ? 1.0f : 0.0f, C.Flow[3] = D.Flow.BaseUV ? 1.0f : 0.0f;
    C.Light[0] = D.GlowViewPower, C.Light[1] = D.GlowViewInverse ? 1.0f : 0.0f, C.Light[2] = D.GlowLit ? 1.0f : 0.0f, C.Light[3] = D.GlowCovered ? 1.0f : 0.0f;
    C.Cover[0] = D.Cover.ViewPower, C.Cover[1] = D.Cover.ViewScale, C.Cover[2] = D.Cover.Low, C.Cover[3] = D.Cover.High;
    C.Has[1] = Out->Rise || Out->Fall || Out->Reveal ? 1.0f : 0.0f, C.Has[2] = Out->Shade ? 1.0f : 0.0f;
    C.Has[3] = (Base.C.Flags & PreviewCutout) != 0 ? 1.0f : 0.0f;
    C.CoverHas[0] = Out->Rise ? 1.0f : 0.0f, C.CoverHas[1] = Out->Fall ? 1.0f : 0.0f, C.CoverHas[2] = Out->Reveal ? 1.0f : 0.0f, C.CoverHas[3] = Base.C.Cutoff;
    Channel(C.ShadeChannel, D.Shade), Channel(C.RiseChannel, D.Cover.Rise), Channel(C.FallChannel, D.Cover.Fall), Channel(C.RevealChannel, D.Cover.Reveal);
    const bool Rough = D.Surface.RoughnessRange[0] >= 0.0f;   // a linear roughness (Cold War), not a gloss
    if (Base.Roughness && (Base.C.RoughInvert > 0.5f) != Rough) std::memcpy(C.BaseGloss, Base.C.RoughMask, sizeof(C.BaseGloss));
    C.Gloss[0] = D.Gloss, C.Gloss[1] = D.Surface.Alpha == Materials::AlphaMode::Opaque ? 1.0f : 0.0f;
    C.Gloss[2] = Rough ? 1.0f : 0.0f, C.Gloss[3] = D.GlowLeast, C.SpecularTile[2] = D.OwnTiles ? 1.0f : 0.0f;
    for (int A = 0; A < 2; A++) C.Tiles[A] = D.NormalTile[A], C.Tiles[2 + A] = D.RoughTile[A], C.SpecularTile[A] = D.SpecularTile[A];
    C.Surface = MotionOf(D.Motion), C.FlowUv = MotionOf(D.Flow.Motion), C.ShadeUv = MotionOf(D.ShadeMotion), C.RiseUv = MotionOf(D.Cover.RiseMotion);

    int N = 0;
    for (size_t K = 0; K < D.Glow.size() && N < PreviewGpuCamo::MaxGlow; K++)
    {
        const Materials::GlowLayer& G = D.Glow[K];
        PreviewGpuCamo::Layer L;
        if (!G.Image.Empty() && !(Out->Glow[N] = K < S.Glow.size() ? Srv(S.Glow[K], true) : nullptr)) continue;
        L.Uv = MotionOf(G.Motion);
        L.Push[0] = G.Push[0], L.Push[1] = G.Push[1], L.Push[2] = G.Brightness, L.Push[3] = G.Weight;
        std::copy_n(G.Color, 3, L.Color);
        L.Color[3] = G.ViewPower, L.View[0] = G.ViewInverse ? 1.0f : 0.0f;
        if (!G.Flick.Empty() && !Out->Flicker && K < S.Flicker.size()) Out->Flicker = Srv(S.Flicker[K], false);
        if (!G.Flick.Empty() && Out->Flicker)
        {
            const float Flick[4] = { G.Flick.U, G.Flick.Speed, G.Flick.Phase, G.Flick.Power };
            std::memcpy(L.Flick, Flick, sizeof(Flick));
            L.FlickTo[0] = G.Flick.Low, L.FlickTo[1] = G.Flick.High, L.FlickTo[2] = 1.0f;
            Channel(L.FlickChannel, G.Flick.Image);
        }
        L.FlickTo[3] = Out->Glow[N] ? 1.0f : 0.0f;
        C.Glow[N++] = L;
    }
    C.Has[0] = (float)N;
    Out->Moves = D.Moves();
    return Out;
}

PreviewCamoPass::PreviewCamoPass(ID3D11Device* Dev, const std::string& Shader)
{
    AppLog::Timer T("camo shader");
    const std::string Common = Shader + kCamoCommon;
    const auto Compile = [&](const std::string& Source, const char* Entry, const char* Target, ComPtr<ID3DBlob>& Out) {
        ComPtr<ID3DBlob> Err;
        if (SUCCEEDED(D3DCompile(Source.data(), Source.size(), "PreviewCamo", nullptr, nullptr, Entry, Target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &Out, &Err)))
            return true;
        AppLog::Log().error("camo shader {}: {}", Entry, Err ? static_cast<const char*>(Err->GetBufferPointer()) : "not compiled");
        return false;
    };
    ComPtr<ID3DBlob> Vs, Ps, Stacked;
    if (!Compile(Common, "CamoVS", "vs_5_0", Vs) || !Compile(Common + kCamoShader, "CamoPS", "ps_5_0", Ps) ||
        !Compile(Common + PreviewCamoStackHlsl(), "StackPS", "ps_5_0", Stacked))
        return;
    const D3D11_INPUT_ELEMENT_DESC In[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    // over the base by its alpha, the target's own alpha (a transparent capture's) left as it is
    CD3D11_BLEND_DESC Bl{ CD3D11_DEFAULT() };
    auto& Rt = Bl.RenderTarget[0];
    Rt.BlendEnable = TRUE;
    Rt.SrcBlend = D3D11_BLEND_SRC_ALPHA, Rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA, Rt.BlendOp = D3D11_BLEND_OP_ADD;
    Rt.SrcBlendAlpha = D3D11_BLEND_ZERO, Rt.DestBlendAlpha = D3D11_BLEND_ONE, Rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    CD3D11_DEPTH_STENCIL_DESC Ds{ CD3D11_DEFAULT() };
    Ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO, Ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    if (FAILED(Dev->CreateVertexShader(Vs->GetBufferPointer(), Vs->GetBufferSize(), nullptr, &VS)) ||
        FAILED(Dev->CreatePixelShader(Ps->GetBufferPointer(), Ps->GetBufferSize(), nullptr, &PS)) ||
        FAILED(Dev->CreatePixelShader(Stacked->GetBufferPointer(), Stacked->GetBufferSize(), nullptr, &StackPS)) ||
        !PreviewD3D::ConstantBuffer(Dev, sizeof(PreviewGpuCamoStack::Constants), StackCB) ||
        FAILED(Dev->CreateInputLayout(In, (UINT)std::size(In), Vs->GetBufferPointer(), Vs->GetBufferSize(), &Layout)) ||
        FAILED(Dev->CreateBlendState(&Bl, &Over)) || FAILED(Dev->CreateDepthStencilState(&Ds, &DepthRead)) ||
        !PreviewD3D::ConstantBuffer(Dev, sizeof(PreviewGpuCamo::Constants), CB))
        return;
    for (int Layer = 0; Layer <= PreviewGpuMesh::MaxLayer; Layer++)
    {
        // (as the renderer's overlays, a layer's decals staying over the camo of the layer below)
        CD3D11_RASTERIZER_DESC R(D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, -64 * Layer - 32, 0.0f, -1.0f * Layer - 0.5f, TRUE, FALSE, TRUE, FALSE);
        if (FAILED(Dev->CreateRasterizerState(&R, &Above[Layer]))) return;
    }
    Ready = true;
}

void PreviewCamoPass::Draw(ID3D11DeviceContext* Ctx, const PreviewGpuMesh& Mesh, float Time, ID3D11Buffer* MaterialCB)
{
    if (!Ready || !Mesh.SecondUV) return;
    ComPtr<ID3D11VertexShader> OldVS;
    ComPtr<ID3D11PixelShader> OldPS;
    ComPtr<ID3D11InputLayout> OldLayout;
    ComPtr<ID3D11RasterizerState> OldRs;
    Ctx->VSGetShader(&OldVS, nullptr, nullptr);
    Ctx->PSGetShader(&OldPS, nullptr, nullptr);
    Ctx->IAGetInputLayout(&OldLayout);
    Ctx->RSGetState(&OldRs);

    Ctx->VSSetShader(VS.Get(), nullptr, 0);
    Ctx->PSSetShader(PS.Get(), nullptr, 0);
    Ctx->IASetInputLayout(Layout.Get());
    ID3D11Buffer* Uvs[] = { Mesh.SecondUV.Get() };
    const UINT Stride = 2 * sizeof(float), Offset = 0;
    Ctx->IASetVertexBuffers(1, 1, Uvs, &Stride, &Offset);
    Ctx->OMSetBlendState(Over.Get(), nullptr, 0xFFFFFFFF);
    Ctx->OMSetDepthStencilState(DepthRead.Get(), 0);
    ID3D11Buffer* Cbs[] = { CB.Get() };
    Ctx->PSSetConstantBuffers(8, 1, Cbs);
    for (const auto& R : Mesh.Ranges)
    {
        if (R.Mat < 0 || (size_t)R.Mat >= Mesh.Camos.size()) continue;
        for (const auto& Camo : Mesh.Camos[R.Mat])
        {
            const PreviewGpuMaterial &M = Camo->Surface, &Base = Mesh.Mats[R.Mat];
            PreviewGpuCamo::Constants C = Camo->C;
            C.Move[2] = Time;
            Ctx->UpdateSubresource(CB.Get(), 0, nullptr, &C, 0, 0);
            Ctx->UpdateSubresource(MaterialCB, 0, nullptr, &M.C, 0, 0);
            Ctx->RSSetState(Above[std::clamp(R.Layer, 0, PreviewGpuMesh::MaxLayer)].Get());
            ID3D11ShaderResourceView* Own[] = { M.Albedo.Get(), M.Normal.Get(), M.Roughness.Get() };
            Ctx->PSSetShaderResources(0, 3, Own);
            ID3D11ShaderResourceView* More[] = { M.Occlusion.Get(), M.Specular.Get() };
            Ctx->PSSetShaderResources(6, 2, More);
            ID3D11ShaderResourceView* Tint[] = { M.ColorMask.Get() };
            Ctx->PSSetShaderResources(18, 1, Tint);
            ID3D11ShaderResourceView* Maps[] = { Base.Normal.Get(), Base.Roughness.Get(), Base.Albedo.Get(), Camo->Mask.Get(), Camo->Flow.Get(),
                                                 Camo->Shade.Get(), Camo->Rise.Get(), Camo->Fall.Get(), Camo->Reveal.Get(), Camo->Glow[0].Get(),
                                                 Camo->Glow[1].Get(), Camo->Glow[2].Get(), Camo->Glow[3].Get(), Camo->Flicker.Get() };
            Ctx->PSSetShaderResources(41, (UINT)std::size(Maps), Maps);
            Ctx->DrawIndexed(R.Count, R.Start, 0);
        }
    }
    Ctx->PSSetShader(StackPS.Get(), nullptr, 0);
    Ctx->PSSetConstantBuffers(8, 1, StackCB.GetAddressOf());
    for (const auto& R : Mesh.Ranges)
    {
        const auto* Stack = R.Mat >= 0 && (size_t)R.Mat < Mesh.CamoStacks.size() ? Mesh.CamoStacks[R.Mat].get() : nullptr;
        if (Stack == nullptr) continue;
        const PreviewGpuMaterial& Base = Mesh.Mats[R.Mat];
        PreviewGpuCamoStack::Constants C = Stack->At(Time);
        C.Has[3] = (Base.C.Flags & PreviewCutout) != 0 ? 1.0f : 0.0f;
        Ctx->UpdateSubresource(StackCB.Get(), 0, nullptr, &C, 0, 0);
        Ctx->UpdateSubresource(MaterialCB, 0, nullptr, &Base.C, 0, 0);
        Ctx->RSSetState(Above[std::clamp(R.Layer, 0, PreviewGpuMesh::MaxLayer)].Get());
        Stack->Bind(Ctx, Base);
        Ctx->DrawIndexed(R.Count, R.Start, 0);
    }
    PreviewGpuCamoStack::Unbind(Ctx);
    Ctx->VSSetShader(OldVS.Get(), nullptr, 0);
    Ctx->PSSetShader(OldPS.Get(), nullptr, 0);
    Ctx->IASetInputLayout(OldLayout.Get());
    Ctx->RSSetState(OldRs.Get());
}
