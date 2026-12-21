#pragma once

#include "ModelPreviewGPU.h"   // PreviewGpuMaterial, PreviewGpuMesh

#include <memory>
#include <string>

struct PreviewCamoMaps;

// A weapon camo in the model renderer (CamoDescription.h): laid over the model's opaque surfaces in a
// pass of its own, by the mesh's second UV set, moving with the time it is given.

// One layer of a material's camo on the GPU: its lit surface as any material's, its other maps, and the constants
// of the camo's shader (PreviewCamo.cpp, b8)
struct PreviewGpuCamo
{
    static constexpr int MaxGlow = 4;
    PreviewGpuMaterial Surface;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> Mask, Flow, Shade, Rise, Fall, Reveal, Glow[MaxGlow], Flicker;

    struct Motion
    {
        float Place[4] = { 1, 1, 0, 0 };   // tile, offset
        float Turn[4] = {};                // degrees, spin, scroll
        float Pulse[4] = { 1, 1, 0, 0 };   // the pulse's two sizes, its rate; parallax
        float More[4] = {};                // wobble, clamp u + 2 v, 1: the scroll untiled
        float Cells[4] = {};               // a flipbook's columns (0: none), rows, frame time; 1: read last
        float Also[4] = {};                // degrees a second
    };
    struct Layer
    {
        Motion Uv;
        float Push[4] = {};                // how far the flow pushes it; brightness, weight
        float Color[4] = {};               // linear; the view power
        float Flick[4] = {};               // u, speed, phase, power
        float FlickTo[4] = { 1, 1, 0, 0 }; // low, high; 1: has a flicker; 1: has a map
        float FlickChannel[4] = { 1, 0, 0, 0 }, View[4] = {};   // x: 1 = the view term reversed
    };
    struct Constants
    {
        float Uv[4] = { 1, 0, 0, 1 };      // the 2x2 the UV set is laid by
        float Move[4] = {};                // its translation; the time; the UV set (0 or 1)
        float MaskChannel[4] = {};         // 0: no mask, everywhere
        float Blend[4] = { 0, 1, 1, 1 };   // normal, gloss, 1: the base's normal kept, the camo normal's strength
        float Flow[4] = {};                // the surface's push; 1: a flow; 1: at the base's UVs
        float Light[4] = {};               // the whole light's view power, reversed, lit, covered
        float Cover[4] = {};               // view power, scale, low, high
        float Has[4] = {};                 // layers of light, cover, shade, 1: the base is a cutout
        float CoverHas[4] = {};            // rise, fall, reveal; the cutout's threshold
        float ShadeChannel[4] = {}, RiseChannel[4] = {}, FallChannel[4] = {}, RevealChannel[4] = {};
        float BaseGloss[4] = {};           // the base's gloss channel (0: none)
        float Gloss[4] = { -1, 0, 0, 0 };  // x: the camo's own without a map (< 0: none); y: 1 = opaque; z: 1 = its map is a roughness;
                                           // w: the least luminance its light is lit by
        float Tiles[4] = { 1, 1, 1, 1 }, SpecularTile[4] = { 1, 1, 0, 0 };   // normal and roughness; specular, 1: they have their own
        Motion Surface, FlowUv, ShadeUv, RiseUv;
        Layer Glow[MaxGlow];
    } C;
    bool Moves = false;
};
// A camo's layer on the GPU, over the material Base
std::shared_ptr<PreviewGpuCamo> UploadPreviewCamo(ID3D11Device* Dev, const PreviewCamoMaps& S, const PreviewGpuMaterial& Base, int MaxSize);

// The camo pass: made for the first mesh that wears one
class PreviewCamoPass
{
public:
    // Shader: the model renderer's whole pixel shader source, which the camo's is compiled after
    PreviewCamoPass(ID3D11Device* Dev, const std::string& Shader);
    bool Ok() const { return Ready; }
    // Draws Mesh's camos over it (its stacked layers: PreviewCamoStack.h) as bound by the renderer for its opaque surfaces (b0 to b7, the
    // environment, the lights' shadow), at Time seconds; MaterialCB: the renderer's b1
    void Draw(ID3D11DeviceContext* Ctx, const PreviewGpuMesh& Mesh, float Time, ID3D11Buffer* MaterialCB);

private:
    Microsoft::WRL::ComPtr<ID3D11VertexShader> VS;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> PS, StackPS;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> Layout;
    Microsoft::WRL::ComPtr<ID3D11Buffer> CB, StackCB;
    Microsoft::WRL::ComPtr<ID3D11BlendState> Over;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> DepthRead;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> Above[PreviewGpuMesh::MaxLayer + 1];   // half a layer over each layer
    bool Ready = false;
};
