#include "stdafx.h"

#include "VfxLayout.h"

#include "Games/MWIII/VfxLayout.h"

#include <cstring>
#include <iterator>
#include <map>
#include <string>

// Modern Warfare II's particle system, between Modern Warfare 2019's and MWIII's. Levels and sizes:
// the iw9 tables (vfx 0x80 its name at 8, emitters 0x10 (count i32 0x1c) of 0xb0, state f7d9cb10
// 0x20, group f7d9ab80 0x10, module 0x120 its type u16 at 0 and its data inline at 0x10, the data
// union f7d9bb40 of 72 types). The ids keep MW2019's order (Games/IW8/VfxLayout.cpp): 0-33 the same,
// four new inits at 34-37, then MW2019's 34-57 at 38-61, VectorFieldRMGraph 62, WaterAdvection 63,
// the tests at 64-71 with TestWater. Each type's data is MWIII's (Games/MWIII/VfxLayout.cpp: its
// sizes, and every curve and asset list offset the union's tables give agrees with MWIII's), so the
// modules are MWIII's by name. The exe's module table has no names (0xa317250, the campaign's 0xa8a0890:
// 72 x 0x20 {update, init, size + 0x10, defaults}), but its init functions lie in the ASCII order of
// theirs, as Modern Warfare 2019's, MWIII's and Black Ops 6's: 34 between InitDecal's and 35's
// (InitFXCompute) is InitDismember, 36 between InitMaterial's and InitMirrorTexture's InitMayhem, 37
// between InitRunner's and InitSound's InitScreenSpace, each of MWIII's size. 33, last after
// InitVolumetric's (0xa0 bytes, MWIII's 39; the campaign's 0x90), is none of the names known.
// The campaign's build (the iw9_sp tables) has the same system, emitter, state and group, the same
// 72 types in the same order with the same pointers, except InitMaterial (11): 0x100 instead of
// 0x110, so its module is 0x110 (the largest data + 0x10). Its material is 0x78 (the name at 8, the
// fields after it 8 bytes on): the atlas bytes 0x23, 0x24.
namespace IW9
{
namespace
{
    using Vfx::Field;
    using T = Vfx::FieldType;

    Vfx::Layout Make(bool Campaign)
    {
        const Vfx::Layout& From = MWIII::VfxLayout();
        Vfx::Layout L;
        L.Game = "iw9";
        L.SystemName = 8, L.SystemEmitters = 0x10, L.SystemEmitterCount = 0x1c;
        // ParticleSystemDef (0x80): MWIII's fields 8 bytes on, as its emitter list
        L.SystemFields = { { "flags", 0x20, T::Hex32 }, { "drawFrustumCullRadius", 0x2c, T::F32 }, { "sunDistance", 0x38, T::F32 } };
        // ParticleEmitterDef (0xb0): MWIII's and MW2019's at the same offsets up to 0x6c (the fade
        // curve at 0x50, the group ids at 0x98 in the tables as theirs); gravityOptions a byte (0 or 2
        // in 908 of 934 shipment emitters, the bytes above it other flags)
        L.EmitterSize = 0xb0;
        L.EmitterFields = From.EmitterFields;
        for (Field& F : L.EmitterFields)
            if (std::strcmp(F.Name, "gravityOptions") == 0) F.Type = T::U8;
        L.StateFields = { { "flags", 0x10, T::Hex64 } };
        L.ModuleSize = Campaign ? 0x110 : 0x120, L.ModuleType = 0, L.ModuleData = 0x10, L.ModuleFlags = 0;
        // Material (0x60): the atlas rows, columns u8 0x1b, 0x1c (MWIII's 0x1d, 0x1e: 3 and 4 bytes after
        // the image count, as there; 1 x 1 in 447 of shipment's 483 materials, else 2 to 32)
        L.MaterialAtlasRows = Campaign ? 0x23 : 0x1b, L.MaterialAtlasCols = Campaign ? 0x24 : 0x1c;
        // element types: MW2019's order (the init modules' ids are its own)
        L.ElementTypes = { "billboardSprite", "beam", "decal", "flare", "geoTrail", "lightOmni", "lightSpot", "model",
                           "orientedSprite", "runner", "tail", "vectorField", "volumetric", "dismember" };

        // the types by id, "" the one not named
        static const char* const Ids[] = {
            "InitAtlas", "InitAttributes", "InitBeam", "InitCameraOffset", "InitCloud", "InitDecal", "InitFlare", "InitGeoTrail",
            "InitKillWrapBox", "InitLightOmni", "InitLightSpot", "InitMaterial", "InitMirrorTexture", "InitModel",
            "InitOcclusionQuery", "InitOrientedSprite", "InitParticleSim", "InitPivot", "InitPlayerFacing",
            "InitRelativeVelocity", "InitRotation", "InitRotation3D", "InitRunner", "InitSound", "InitSpawn", "InitSpawnShapeBox",
            "InitSpawnShapeCylinder", "InitSpawnShapeEllipsoid", "InitSpawnShapeMesh", "InitSpawnShapeSphere", "InitTail",
            "InitVectorField", "InitVolumetric", "", "InitDismember", "InitFXCompute", "InitMayhem", "InitScreenSpace", "Attractor",
            "AttractorGraph", "ColorGraph", "ColorLerp", "EmissionGraph", "EmissiveGraph", "ShaderGraph", "Force", "ForceGraph",
            "ForceDragGraph", "Gravity", "IntensityGraph", "TemperatureGraph", "ParentVelocityGraph", "PhysicsLight",
            "PhysicsRayCast", "PositionGraph", "RotationGraph", "RotationGraph3D", "ScaleByDistance", "SizeGraph", "SizeLerp",
            "VelocityGraph", "VectorFieldGraph", "VectorFieldRMGraph", "WaterAdvection", "TestAge", "TestBirth", "TestDeath",
            "TestGravity", "TestImpact", "TestPos", "TestTimeInState", "TestWater",
        };
        // what is not as MWIII's: the fields and sizes below. Those it proved since (the lights' settings,
        // the pivot, the occlusion query, the attractors', the compute program) were never checked here
        static const std::map<std::string, std::vector<Field>> Own = {
            { "InitLightOmni", {} }, { "InitLightSpot", {} }, { "InitOcclusionQuery", {} }, { "InitPivot", {} }, { "InitFXCompute", {} },
            { "Attractor", {} }, { "AttractorGraph", { { "curves", 0x10, T::Curve, 8 } } },
            // in MW2019's units (800 in/s2: its 0.2-0.3, 0.5 and 1 here too), not MWIII's g
            { "Gravity", { { "gravity", 4, T::Range } } },
        };
        const std::map<std::string, int64_t> Sizes = {
            { "InitBeam", 0xa0 }, { "InitMaterial", Campaign ? 0x100 : 0x110 }, { "ParentVelocityGraph", 0x30 }
        };
        for (int I = 0; I < (int)std::size(Ids); I++)
            for (const Vfx::Module& Mw : From.Modules)
            {
                if (std::strcmp(Mw.Name, Ids[I]) != 0) continue;
                Vfx::Module M = Mw;
                M.Id = I;
                if (const auto It = Own.find(M.Name); It != Own.end()) M.Fields = It->second;
                if (const auto It = Sizes.find(M.Name); It != Sizes.end()) M.Size = It->second;
                L.Modules.push_back(std::move(M));
            }
        return L;
    }
}

const Vfx::Layout& VfxLayout(bool Campaign)
{
    static const Vfx::Layout Multiplayer = Make(false), Solo = Make(true);
    return Campaign ? Solo : Multiplayer;
}
}
