#pragma once

// The level of a 32-bit Treyarch zone (Black Ops T5, Black Ops II T6): what the two titles share
// and where each keeps it. GfxWorld holds its name and baseName, the surface count, the sky (a
// model the world names, else an image), GfxWorldDraw (vertices, u16 indices) and the brush
// models (model 0 is the level) over GfxWorldDpvsStatic's surfaces (srfTriangles_t, then the
// material) and static model draw instances (a GfxPackedPlacement, then the model). ComWorld's
// primary lights: type u8 0 (1 sun, 2 spot, else omni), colour 8, direction 0x14, origin 0x20,
// radius 0x2c, cosHalfFovOuter 0x30. A title gives its places (Level32Layout).

#include "ZonekitZone.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

class TreyarchLevelZone : public ZonekitZone
{
public:
    using ZonekitZone::ZonekitZone;

    // How a title packs a world vertex
    enum class VertexFormat
    {
        // Black Ops: 44-byte GfxWorldVertex, xyz 0, colour 16, uv 20 (floats), normal 36 (bytes
        // (b - 127) x (scale + 192) / 32385, the scale in the fourth byte)
        Records44,
        // Black Ops II: a packed block (vd0) of vertexDataSize0 / vertexCount bytes each, xyz 0,
        // binormal sign 12, colour 16, uv 20 (two halves), normal 24, tangent 28 (10:10:10, the
        // game's "third based" decode), lightmap uv 32 (two UNORM16, u16 / 65535: one page of the
        // surface's lightmap, 0..1 on mp_nuketown_2020); a surface's first vertex is a byte offset
        // into the block. mp_hijacked: a deck's floor has 0x1ff00000 (+z) at 24, its x running
        // tangent 0x201 (-x) at 28; a wall at x = 177, 0x1ff (+x) at 24
        Packed
    };

    struct Level32Layout
    {
        int64_t BaseName = 4, SurfaceCount = 0x10;
        int64_t SkyImage = -1, SkyModel = -1;   // -1: the title has none
        // GfxWorldDraw, from GfxWorld
        int64_t VertexCount = 0, Vertices = 0, VertexBytes = -1, IndexCount = 0, Indices = 0;
        VertexFormat Format = VertexFormat::Records44;
        // The layers' own UVs of a layered material's vertices (Black Ops' vld, Black Ops II's vd1):
        // the block's size and pointer in GfxWorld, srfTriangles_t's byte offset into it (-1: not
        // read). Per vertex: the UV (two floats, Packed two halves) of each layer after the first (its technique set's token
        // "<op><K>...", K 1..3), then a tangent (4 bytes) for each such layer normal mapped ("n<K>")
        // while vd0's tangent is taken (by a normal mapped base, "n0", or an earlier layer).
        // mp_hijacked: the 150 composites' blocks are that size to the vertex (4, 8, 12, 16 bytes),
        // and their decals' UVs span the decal (0..1) where the base's tile the deck
        int64_t LayerDataSize = -1, LayerData = -1, SurfaceLayerData = -1;
        // brush models: count, array, record size, its surface count and first surface
        int64_t BrushCount = 0, Brushes = 0, BrushSize = 0, BrushSurfaceCount = 0, BrushFirstSurface = 0;
        // GfxWorldDpvsStatic, from GfxWorld: the static model count, the surfaces and the draw
        // instances (record size, the placement and the model in a record)
        int64_t SModelCount = 0, Surfaces = 0, SModels = 0, SModelSize = 0, SModelPlacement = 0, SModelModel = 0;
        // GfxSurface: size, srfTriangles_t's first vertex, triangle count (u16), first index; the material
        int64_t SurfaceSize = 0x50, SurfaceFirstVertex = 0, SurfaceTris = 0, SurfaceBaseIndex = 0, SurfaceMaterial = 0;
        // Material's technique entries (a u8 per technique type, 0xff: the technique set has none;
        // -1: not read) and the technique types the renderer draws the scene with [first, end): a
        // world surface whose material has none of them is left out (Black Ops' wc_shadowcaster,
        // drawn into the shadow maps only; wc_tools)
        int64_t MaterialTechniques = -1;
        int DrawnTechniqueFirst = 0, DrawnTechniqueEnd = 0;
        // Material's gameFlags (u32, bit 0 nodraw; -1: not read): such a world surface is left out
        // too (Black Ops II's shadowcaster has the techniques of an unlit one)
        int64_t MaterialGameFlags = -1;
        // the brush models (glass panes, doors, script pieces) are centred on their entity's origin:
        // moved to it
        bool PlaceBrushModels = false;
        bool PlaceDestructibles = false;   // the entity string's, whole (ZonekitZone::AddDestructibles)
        // ComWorld: the primary light count and array, a light's size
        int64_t LightCount = 8, Lights = 0xc, LightSize = 0;
        // a light's dAttenuation and falloff[4] (Black Ops II 0x48, 0x60; -1: not read)
        int64_t LightAttenuation = -1, LightFalloff = -1;
        // Baked lighting (-1: the title's is not read): GfxSurface's lightmap index (u8, NoLightmap:
        // none), a packed vertex's lightmap UV (two UNORM16), GfxWorldDraw's lightmap count and
        // GfxLightmapArray array (8 bytes: primary, secondary image) in GfxWorld, the secondary
        // image's pixels (LightmapPixels: W x H RGBA8 as stored, false when not read); the
        // reflection probes' count and array, a probe's size and its cube image (its origin at 0)
        int64_t SurfaceLightmap = -1, VertexLightmapUv = -1, LightmapCount = -1, Lightmaps = -1;
        uint8_t NoLightmap = 0xff;
        int64_t SurfacePrimaryLight = -1;   // GfxSurface's primary light (u8, 0: none; -1: not read)
        std::function<bool(int64_t Image, uint32_t& W, uint32_t& H, std::vector<uint8_t>& Rgba)> LightmapPixels;
        // A title that decodes its lightmaps itself (Black Ops: GfxLightmapArray of LightmapArraySize
        // bytes, primary, secondary, secondaryB): fills the lightmap's Ambient, Highlight and Slope (MapScene.h) from the
        // array entry; used instead of LightmapPixels. Records44's lightmap UV: two floats at
        // VertexLightmapUv.
        int64_t LightmapArraySize = 8;
        std::function<bool(int64_t Array, Maps::Lightmap& Lm)> LightmapRead;
        int64_t ProbeCount = -1, Probes = -1, ProbeSize = 0, ProbeImage = 0;
        int64_t SurfaceProbe = -1, SModelProbe = -1;   // the probe (u8) a GfxSurface and a static model's record name (-1: not read)
        // clipMap_t (col_map_mp, col_map_sp): its brushes (MapCollision.h), none when BrushSize is 0
        Maps::ClipLayout Clip;
    };

    // Where a title keeps a weapon's models and xanims: WeaponVariantDef (zone type "weapon"): its
    // WeaponDef at Def, the xanim names (Anims, AnimCount pointers); WeaponDef: gunXModel (GunCount
    // model pointers) at Guns, handXModel at Hands; WeaponAttachmentUnique ("attachmentunique",
    // Black Ops II): its xanim names at UniqueAnims (-1: the title has none)
    struct WeaponLayout
    {
        int64_t Def = 8, Anims = 0, AnimCount = 0, Guns = 4, GunCount = 16, Hands = 8, UniqueAnims = -1, UniqueAnimCount = 0;
    };

protected:
    // ReadMap for a title of the family, its materials read by the live reader
    bool ReadLevel(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const Level32Layout& L,
                   const std::function<XMaterial_t(uint64_t)>& Material);
    // The reflection probe most triangles of each world material name (GfxSurface + 0x35, u8 in
    // Black Ops and II), by the material's name without its folder
    std::map<std::string, uint32_t> MaterialProbes(const Level32Layout& L) const;
    // The anim owners' weapon documents (GscAnimOwners::WeaponDocument) of the weapons and
    // attachment uniques this zone defines
    void WeaponDocuments(std::vector<std::pair<std::string, std::string>>& Out, const WeaponLayout& L) const;
};
