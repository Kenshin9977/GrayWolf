#pragma once

#include "CamoDescription.h"
#include "ModelPreviewGPU.h"   // PreviewGpuMaterial

#include <map>
#include <memory>
#include <string>
#include <vector>

struct PreviewCamoMaps;

// The stacked layers of a camo on one material (Materials::CamoMaterial::Stacked), on the GPU: composed in the
// material's own surface by one draw of the camo pass (PreviewCamo.h), their driven values worked out each frame.
struct PreviewGpuCamoStack
{
    using Srv = Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>;
    static constexpr int MaxLayers = 7, MaxCovers = 3;
    struct Layer
    {
        Materials::CamoMaterial Look;
        Srv Colour, Nog, Through, Light;   // Nog: gloss, normal and occlusion, the surface's one map
        int Cover = 0;                     // which of Covers
        bool Worn = false;
    };
    std::vector<Layer> Layers;             // the lowest first
    Srv Covers[MaxCovers], Worn, Flow;
    Srv Specular, Occlusion;               // the OwnSpecular layer's
    bool Moves = false;

    // b8 of its shader
    struct LayerConstants
    {
        float Place[4];    // centred scale, scale
        float Shift[4];    // offset (moved), the turn's cos and sin
        float Bend[4];     // the flow's push, the depth, the flipbook's columns (0: none) and rows
        float Cell[4];     // its cell's column and row; which cover; 1: through Worn
        float Through[4];  // 0 none, 1 multiply, 2 edge, 3 wave; inverted, band, driven
        float Edge[4];     // its two numbers, the driven weight; 1: the normal mixed, not added
        float View[4];     // the view term's power, scale, reversed
        float Tint[4];     // linear; 1: has a colour
        float Light[4];    // linear, whole; 1: has a light
        float Has[4];      // x: 1 = a nog; the channel of its cover; its normal's scale; 1: the occlusion mixed, + 2: the gloss combined
        float Range[4];    // its reflectance's and its gloss's scale and bias
        float Next[4];     // the cell it fades into, how far; the channel of its own mask
        float Own[4];      // 1: by the second UV set; 1: a reflectance of its own; 1: an occlusion map; the maps read
                           // without the flipbook's cell (CamoMaterial::OneImage)
    };
    struct Constants
    {
        float Has[4];      // layers; 1: a flow, 1: laid by the second UV set; 1: the base a cutout
        float Flow[4];     // its scale, its offset then
        LayerConstants Layers[MaxLayers];
    };
    Constants At(float Seconds) const;
    void Bind(ID3D11DeviceContext* Ctx, const PreviewGpuMaterial& Base) const;   // its maps and the base's
    static void Unbind(ID3D11DeviceContext* Ctx);
};

// Textures already made of this mesh's images (layers and materials share most of them)
using PreviewSrvCache = std::map<std::pair<const void*, bool>, PreviewGpuCamoStack::Srv>;

// The stacked ones of a material's camo; null for none
std::shared_ptr<PreviewGpuCamoStack> UploadPreviewCamoStack(ID3D11Device* Dev, const std::vector<std::shared_ptr<PreviewCamoMaps>>& Camo, int MaxSize,
                                                            PreviewSrvCache& Made);

// Its pixel shader (StackPS), compiled after the model renderer's and the camo pass's vertex shader
const char* PreviewCamoStackHlsl();
