#pragma once

#include <d3d11.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include "PreviewShadows.h"   // PreviewShadowSettings

#include <memory>
#include <string>
#include <vector>

#include "PreviewPost/PreviewPost.h"   // PreviewQuality (ambient occlusion, SMAA, still accumulation)

struct PreviewGeometry;
struct PreviewMaterial;
struct PreviewGpuCamo;   // PreviewCamo.h
struct PreviewGpuCamoStack;   // PreviewCamoStack.h
namespace DirectX { class ScratchImage; }

// What one material draws with: its maps (null when absent) and the constants the pixel shader
// reads to know which channel means what (MaterialDescription.h).
struct PreviewGpuMaterial
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> Albedo, Normal, Roughness, Metalness, Specular, Occlusion, Emissive;
    // the tint gradient and its offset map; two layers' colour, detail normal, roughness, and the mask
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> Tint, TintOffset, ColorMask, LayerAlbedo[2], LayerNormal[2], LayerRoughness[2], LayerMask;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> Transmission, AlphaMap;
    struct Constants
    {
        float RoughMask[4] = { 1, 0, 0, 0 };  // the roughness value: dot(sample, mask)
        float MetalMask[4] = { 1, 0, 0, 0 };
        float OcclusionMask[4] = { 1, 0, 0, 0 };
        float RoughInvert = 0;                  // 1: the map is gloss
        float RoughValue = 0.6f, MetalValue = 0, Cutoff = 0.5f;
        uint32_t Flags = 0;                     // PreviewMaterialFlags
        uint32_t NormalEncoding = 0;            // Materials::NormalEncoding
        float Pad[2] = {};
        float TintColor[4] = { 1, 1, 1, 0.5f };  // rgb: colour times the gradient's channel; w: its u
        float TintParams[4] = {};               // x: offset scale, y: 1 = the gradient's rgb
        float TintChannel[4] = { 1, 0, 0, 0 }, OffsetChannel[4] = { 1, 0, 0, 0 }, MaskChannel[4] = { 1, 0, 0, 0 };
        float Layer[2][4] = { { 1, 1, 0, 1 }, { 1, 1, 0, 1 } };      // uv scale, rotation, normal scale
        float LayerTint[2][4] = { { 1, 1, 1, -1 }, { 1, 1, 1, -1 } }; // tint, roughness (< 0: none)
        float MaskScale[4] = { 1, 1, 0, 0 };
        float ColorTint[4] = { 1, 1, 1, 0 }, ColorMaskChannel[4] = { 1, 0, 0, 0 };
        float Specular[4] = { 1, 0, 0, 0 };      // x: the specular map's scale, y: 1 = pre-PBR (colour kept), z: its gamma (0: sRGB)
        float TransmissionColor[4] = { 1, 1, 1, 0 };   // rgb: linear colour, w: 1 = the map is a thickness
        float TransmissionMask[4] = { 1, 0, 0, 0 };
        float AlphaParams[4] = { 0, 1, 1, 1 };   // the alpha map's low, high, uv scale
        float AlphaMask[4] = { 1, 0, 0, 0 };
        float EmissiveColor[4] = { 1, 1, 1, 0 };   // rgb: the emission's colour (linear)
        float GlossParams[4] = { -1, -1, 0, 2 };   // the gloss range (x < 0: 1 - g); z: the metal encoding; w: the gloss bias (< 0: sqrt decode)
        float SlopeScaleBias[4] = { 2, 2, -1, -1 };   // a slope normal's (NormalEncoding 4) scale x, y, bias x, y
        float SlopeMaskX[4] = { 1, 0, 0, 0 }, SlopeMaskY[4] = { 0, 1, 0, 0 };   // its x and y channels
        float SpecularChannel[4] = {};             // a specular mask's channel (0: the map is an F0 colour)
        float SpecularTint[4] = { 1, 1, 1, 0 };     // the mask's tint (linear): F0 = tint * map[channel]^gamma
        float BaseColor[4] = { 0.62f, 0.62f, 0.66f, 1 };   // rgb: the colour without a colour map (linear)
        float RoughSpan[4] = { 0, 1, 1, 1 };       // xy: the roughness a map's 0..1 spans; zw: the emission's uv scale
        float LayerRoughSpan[4] = { 1, 0, 1, 0 };  // each layer's (a gloss: 1 to 0)
        float AlbedoPlace[4] = { 1, 1, 0, 0 };     // the colour map's uv scale and offset
    } C;
    int Blend = 0;                              // 0 opaque, 1 cutout, 2 blend
};

// S's maps and constants; MaxSize as UploadPreviewMesh's
PreviewGpuMaterial UploadPreviewMaterial(ID3D11Device* Dev, const PreviewMaterial& S, int MaxSize);

enum PreviewMaterialFlags : uint32_t
{
    PreviewHasAlbedo = 1, PreviewHasNormal = 2, PreviewHasRoughness = 4, PreviewHasMetalness = 8,
    PreviewHasSpecular = 16, PreviewHasOcclusion = 32, PreviewHasEmissive = 64, PreviewCutout = 128,
    PreviewNormalFlipY = 256, PreviewHasTint = 512, PreviewHasTintOffset = 1024, PreviewHasLayers = 2048,
    PreviewHasLayerMask = 4096, PreviewHasColorTint = 8192, PreviewHasTransmission = 16384,
    PreviewBlended = 32768,     // alpha blended: the alpha is written out
    PreviewHasAlphaMap = 65536,
    PreviewAdditive = 131072,   // its colour added to what is behind it, unlit (with PreviewBlended)
    PreviewAdditiveSolid = 262144,   // the alpha of an additive one unread
};

// A PreviewGeometry on the GPU: one interleaved vertex buffer (pos3, nrm3, uv2), the triangles
// grouped by material (one DrawIndexed per Range), a PreviewGpuMaterial per material.
struct PreviewGpuMesh
{
    Microsoft::WRL::ComPtr<ID3D11Buffer> VB, IB;
    // Layer > 0: triangles lying on a surface of an earlier material (a decal, a blend layer over the
    // base, CoD's way): drawn pulled toward the camera, one step per layer, so they do not z-fight.
    struct Range { int Mat; UINT Start, Count; int Layer = 0; };
    static constexpr int MaxLayer = 3;
    std::vector<Range> Ranges;
    std::vector<PreviewGpuMaterial> Mats;
    // The camo the model wears: one per material (null: that material wears none), the second UV set
    // laying them; empty without one. CamoMoves: something of it moves with the renderer's time
    std::vector<std::vector<std::shared_ptr<PreviewGpuCamo>>> Camos;
    // and its stacked layers, one set a material (null: none)
    std::vector<std::shared_ptr<PreviewGpuCamoStack>> CamoStacks;
    Microsoft::WRL::ComPtr<ID3D11Buffer> SecondUV;
    bool CamoMoves = false;

    // Framing for an orbit camera, and the counts a viewer shows.
    DirectX::XMVECTOR Center{};
    float Radius = 1.0f, FrameDist = 3.0f;
    // a sample of the vertices (at most 4096) a view is fitted to (FitPreviewCamera); none when the
    // framing above is the one to keep (FramePreviewForTurn: a map)
    std::vector<DirectX::XMFLOAT3> FitPoints;
    DirectX::XMFLOAT3 BoxMin{}, BoxMax{};   // the vertices' bounds (the ground's height, the shadow's fit)
    UINT VertexCount = 0, TriCount = 0, TexCount = 0;
    bool Valid = false;
};
// Only the device is used (it is free threaded): a loader thread may build the mesh.
// MaxTextureSize > 0 uploads each map from its first mip that fits (the asset grid's thumbnails).
PreviewGpuMesh UploadPreviewMesh(ID3D11Device* Dev, const PreviewGeometry& Geo, int MaxTextureSize = 0);
// Pos/Nrm (3 floats per vertex) and UV (2) as the vertex buffer's pos3, nrm3, uv2 records.
std::vector<float> InterleavePreviewVertices(const std::vector<float>& Pos, const std::vector<float>& Nrm,
                                             const std::vector<float>& UV);
// The bounding box's center and the largest vertex distance from it (at least 1e-4).
void PreviewBoundingSphere(const PreviewGeometry& Geo, DirectX::XMVECTOR& Center, float& Radius);
// The view a turning model needs: the box of the triangles drawn, without the outer 1% of their
// area on each axis (a few small stray pieces far off made the rest tiny), and the distance at
// which that box stays whole at every yaw of a turn at Pitch. ByCount (a map) weighs each triangle
// alike instead of by its area: the play area, not the vista planes around it, a thousand times
// larger and few triangles.
void FramePreviewForTurn(const PreviewGeometry& Geo, float Pitch, PreviewGpuMesh& M, bool ByCount = false);

struct PreviewCamera
{
    DirectX::XMFLOAT3 Eye{}, Target{}, Up{ 0, 0, 1 };
    float Fov = 0.61f, Near = 0.1f, Far = 1000.0f;
};
// The orbit viewers' camera: around Mesh's center moved by Pan (world units), CoD's Z up.
PreviewCamera OrbitPreviewCamera(const PreviewGpuMesh& Mesh, float Yaw, float Pitch, float DistScale,
                                 DirectX::XMFLOAT3 Pan = {});
// The orbit camera at Yaw, Pitch whose view of Aspect (width / height) Mesh's FitPoints fill, a small
// margin around them: Pan centers them, DistScale brings them to the edges. False: Mesh has none.
bool FitPreviewCamera(const PreviewGpuMesh& Mesh, float Yaw, float Pitch, float Aspect, float& DistScale, DirectX::XMFLOAT3& Pan);
// Moves Pan so the model follows a drag of Dx, Dy pixels across a ViewH-pixel-high view of Cam.
void PanPreviewCamera(const PreviewCamera& Cam, float Dx, float Dy, float ViewH, DirectX::XMFLOAT3& Pan);

// Where the renderer draws: MSAA HDR colour and depth, resolved, then tone mapped into Output
// (RGBA8, sRGB encoded, straight alpha) - what ImGui shows, the window copies, or the PNG capture
// reads. Straight holds the resolved image divided by its alpha when the background is transparent.
struct PreviewTarget
{
    int W = 0, H = 0;
    UINT Samples = 1;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> Hdr, HdrResolved, Straight, Output;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> HdrRTV, StraightRTV, OutputRTV;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> DSV;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> HdrSRV, StraightSRV, OutputSRV;
    // PreviewPost: the MSAA samples asked for (Samples: what the device gave), the textures' version
    // (one more each time Resize makes them), the post passes' own textures and still
    UINT WantSamples = 4;
    uint64_t Generation = 0;
    std::shared_ptr<struct PreviewPostTarget> Post;
    bool Resize(ID3D11Device* Dev, int NewW, int NewH);
};

// The viewport's background (display colour, opaque): a light neutral grey, seen where the backdrop
// is off (the ground's shadow reads on it, a dark model stands out)
inline constexpr float kPreviewBackground[4] = { 0.40f, 0.40f, 0.41f, 1.0f };

// The viewer's lighting controls; the defaults are the renderer's own look (the viewport's showcase:
// the procedural studio sky, the three lights at half so they shape the model without drowning the
// environment, a light bloom, the sky behind the model as a clean studio gradient).
struct PreviewLighting
{
    float Exposure = 0.0f;      // stops
    float Lights = 0.5f;        // the three lights' strength
    bool Specular = true;       // false: every surface a plain dielectric (F0 0.04, colour whole)
    // ---- environment and bloom (PreviewEnvironment.h, PreviewPost.h)
    std::string Environment = "studio";   // the image based light: "studio" (procedural) or a baked one's id
    float EnvRotation = 0.0f;   // degrees about the up axis
    float EnvIntensity = 1.0f;  // the image based light's strength
    bool Bloom = true;
    float BloomStrength = 0.15f;
    // The environment drawn behind the model, blurred (its radiance cube at roughness BackdropBlur),
    // turned and scaled as it lights: only over an opaque background (the viewport; not a transparent
    // capture), before the model and the ground (whose shadow darkens it).
    bool Backdrop = true;
    float BackdropBlur = 0.5f;
    // ---- end environment and bloom
    PreviewShadowSettings Shadow;   // the key light's shadow and the ground (PreviewShadows.h)
    bool operator==(const PreviewLighting&) const = default;

    // The defaults before the showcase look (the lights whole, no bloom, no backdrop): the asset
    // grid's stills cached under no lighting key were drawn that way.
    static PreviewLighting Legacy()
    {
        PreviewLighting L;
        L.Lights = 1.0f;
        L.Bloom = false;
        L.BloomStrength = 0.3f;
        L.Backdrop = false;
        return L;
    }
};

// The one model renderer every preview uses (offscreen PNG, the orbit window, the asset browser).
// DirectXTK's PBREffect supplies the vertex stage and the camera/light constants; the pixel shader
// is ours (see the .cpp for why), ToneMapPostProcess the display transform.
class PreviewRenderer
{
public:
    explicit PreviewRenderer(ID3D11Device* Dev);
    ~PreviewRenderer();
    PreviewRenderer(const PreviewRenderer&) = delete;
    PreviewRenderer& operator=(const PreviewRenderer&) = delete;
    bool Ok() const;
    void SetLighting(const PreviewLighting& L);
    // The time a mesh's camo is drawn at (PreviewGpuMesh::CamoMoves), in seconds. A still is made of
    // frames of one time: moving on starts it again
    void SetTime(float Seconds);
    // PreviewPost: ambient occlusion, anti-aliasing, still accumulation (PreviewQuality::Legacy() until set).
    // Invalidate: the mesh changed in a way the still cannot see (its vertex buffer rewritten in place).
    void SetQuality(const PreviewQuality& Q);
    const PreviewQuality& Quality() const;
    void Invalidate();
    // Render repeated until the still is whole (once without still accumulation): a capture's image.
    void RenderStill(ID3D11DeviceContext* Ctx, const PreviewGpuMesh* Mesh, const PreviewCamera& Cam, PreviewTarget& T,
                     const float Background[4]);

    // Draws Mesh (or only the background) into T. Background alpha 0 leaves it transparent.
    void Render(ID3D11DeviceContext* Ctx, const PreviewGpuMesh* Mesh, const PreviewCamera& Cam, PreviewTarget& T,
                const float Background[4]);

    // Mesh drawn as Cam sees it into a target of its own, W x H, on a transparent background, and
    // written to a PNG: the viewport's image without the viewport (W/H sets the framing's aspect).
    bool Screenshot(ID3D11Device* Dev, ID3D11DeviceContext* Ctx, const PreviewGpuMesh& Mesh, const PreviewCamera& Cam,
                    int W, int H, const std::string& OutPngPath);
    // The same image in memory: the caller writes it (SavePreviewPng), off the UI thread.
    bool Capture(ID3D11Device* Dev, ID3D11DeviceContext* Ctx, const PreviewGpuMesh& Mesh, const PreviewCamera& Cam,
                 int W, int H, DirectX::ScratchImage& Out);

private:
    struct Impl;
    std::unique_ptr<Impl> P;
};

// Writes T's Output as a PNG (straight alpha). Requires WraithX::InitializeAPI first (WIC).
bool SavePreviewTargetPng(ID3D11Device* Dev, ID3D11DeviceContext* Ctx, const PreviewTarget& T, const std::string& OutPngPath);

// Renders one or more .semodel parts to a PNG with the renderer above on an offscreen device
// (hardware, else WARP so it runs headless). False if the model can't be loaded or the render fails.
// Requires WraithX::InitializeAPI first (WIC, for the PNG encode). Turntable > 0: that many views around
// the model, Size each, on one sheet. Quality: the settings' (LoadPreviewQuality) when null.
// Times: the same view at each of these times (a camo's movement), on one sheet; not with Turntable.
bool RenderModelGPU(const std::vector<std::string>& SemodelPaths, const std::string& OutPngPath, int Size = 512,
                    const PreviewLighting& Lighting = {}, int Turntable = 0, const PreviewQuality* Quality = nullptr,
                    const std::vector<float>& Times = {});
