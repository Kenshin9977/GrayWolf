#include "stdafx.h"

#include "VfxLayout.h"

#include "Games/IW8/VfxLayout.h"
#include "Games/MWIII/VfxLayout.h"

#include <cstring>
#include <iterator>

// Vanguard's particle system: MW2019's levels (the s4 tables: vfx 0x40, its emitter count 0x14; module
// 0xf0, its data inline at 0x10) holding Modern Warfare III's module data (no type word, flags at 0),
// so MWIII's modules by name at Vanguard's ids. No name table in the exe: ids by the module data
// switch's cases, groups and pointers. Proofs: graywolf-tools docs/vfx-format.md (Vanguard).
namespace S4
{
namespace
{
    using T = Vfx::FieldType;

    Vfx::Layout Make()
    {
        Vfx::Layout L;
        L.Game = "s4";
        L.SystemName = 0, L.SystemEmitters = 8, L.SystemEmitterCount = 0x14;
        L.EmitterSize = 0xa0;
        L.EmitterFields = IW8::VfxLayout().EmitterFields;
        L.StateFields = { { "flags", 0x10, T::Hex64 } };
        L.ModuleSize = 0xf0, L.ModuleType = 0, L.ModuleData = 0x10, L.ModuleFlags = 0;
        // Material (0x80): the atlas rows, columns u8 0x22, 0x23 (MW2019's)
        L.MaterialAtlasRows = 0x22, L.MaterialAtlasCols = 0x23;
        // MW2019's element types (each proven by its init module), 14 InitMayhem's
        L.ElementTypes = { "billboardSprite", "beam", "decal", "flare", "geoTrail", "lightOmni", "lightSpot", "model",
                           "orientedSprite", "runner", "tail", "vectorField", "volumetric", "dismember", "mayhem" };
        // the ids and the switch's data sizes (0: MWIII's); 34 is not named in the exe (no module names
        // there), named here InitFXCompute: a guess (see below)
        struct Id
        {
            const char* Name;
            int64_t Size;
        };
        static const Id Ids[] = {
            { "InitAtlas", 0 }, { "InitAttributes", 0 }, { "InitBeam", 0x80 }, { "InitCameraOffset", 0 }, { "InitCloud", 0 },
            { "InitDecal", 0x40 }, { "InitFlare", 0x90 }, { "InitGeoTrail", 0 }, { "InitKillWrapBox", 0 }, { "InitLightOmni", 0x50 },
            { "InitLightSpot", 0x60 }, { "InitMaterial", 0xe0 }, { "InitMirrorTexture", 0 }, { "InitModel", 0x20 },
            { "InitOcclusionQuery", 0 }, { "InitOrientedSprite", 0 }, { "InitParticleSim", 0x20 }, { "InitPivot", 0 },
            { "InitPlayerFacing", 0 }, { "InitRelativeVelocity", 0 }, { "InitRotation", 0 }, { "InitRotation3D", 0 },
            { "InitRunner", 0x60 }, { "InitSound", 0x20 }, { "InitSpawn", 0x20 }, { "InitSpawnShapeBox", 0xc0 },
            { "InitSpawnShapeCylinder", 0xa0 }, { "InitSpawnShapeEllipsoid", 0xb0 }, { "InitSpawnShapeMesh", 0x80 },
            { "InitSpawnShapeSphere", 0x80 }, { "InitTail", 0 }, { "InitVectorField", 0x30 }, { "InitVolumetric", 0 },
            { "InitDismember", 0 }, { "InitFXCompute", 0x20 }, { "InitMayhem", 0x40 }, { "Attractor", 0 }, { "AttractorGraph", 0xb0 },
            { "ColorGraph", 0x90 }, { "ColorLerp", 0 }, { "EmissionGraph", 0x30 }, { "EmissiveGraph", 0xb0 }, { "ShaderGraph", 0xd0 },
            { "Force", 0 }, { "ForceGraph", 0x90 }, { "ForceDragGraph", 0x30 }, { "Gravity", 0 }, { "IntensityGraph", 0x30 },
            { "TemperatureGraph", 0x30 }, { "ParentVelocityGraph", 0x30 }, { "PhysicsLight", 0x20 }, { "PhysicsRayCast", 0 },
            { "PositionGraph", 0x70 }, { "RotationGraph", 0x30 }, { "RotationGraph3D", 0x70 }, { "ScaleByDistance", 0x30 },
            { "SizeGraph", 0x90 }, { "SizeLerp", 0 }, { "VelocityGraph", 0x90 }, { "VectorFieldGraph", 0x30 },
            { "VectorFieldRMGraph", 0x30 }, { "TestAge", 0x80 }, { "TestBirth", 0x70 }, { "TestDeath", 0x70 }, { "TestGravity", 0x80 },
            { "TestImpact", 0x80 }, { "TestPos", 0x80 }, { "TestTimeInState", 0x80 },
        };
        const auto& From = MWIII::VfxLayout().Modules;
        for (int I = 0; I < (int)std::size(Ids); I++)
            for (const Vfx::Module& Mw : From)
            {
                if (!*Ids[I].Name || std::strcmp(Mw.Name, Ids[I].Name) != 0) continue;
                Vfx::Module M = Mw;
                M.Id = I;
                if (Ids[I].Size) M.Size = Ids[I].Size;
                // the light_def list at 0x10 (MWIII: 8); InitMayhem's list at 0x30, vfx by the switch
                if (std::strcmp(M.Name, "InitLightOmni") == 0 || std::strcmp(M.Name, "InitLightSpot") == 0)
                {
                    // the settings after it, MW2019's (pi/4 at 0x20 as its 0x18), flag bytes at 4
                    M.AssetList = 0x10;
                    M.Fields = { { "lightFlags", 4, T::Hex32 }, { "lightSettings", 0x20, T::F32, (int)(M.Size - 0x20) / 4 } };
                }
                if (std::strcmp(M.Name, "InitMayhem") == 0) M.Assets = Vfx::AssetKind::Effect, M.AssetList = 0x30;
                // 34: placed where MWIII and Black Ops 6, 7 keep InitFXCompute (after InitAttributes), its data
                // theirs: a u32 0 or 1 at 4 (computeType), small floats from 8 (0.1 to 0.6, a 1 at 0x14 or 0x1c),
                // nothing from 0x20 (no program: mp_shipment_s4, 31 modules)
                if (std::strcmp(M.Name, "InitFXCompute") == 0) M.Fields = { { "computeType", 4, T::U32 }, { "parameters", 8, T::F32, 6 } };
                // in MW2019's unit (800 in/s2), not MWIII's g: none of its values is one of MW2019's times 2.072
                // (mp_shipment_s4: 0 of 162, MWIII's mp_jup_shipment_iw9 and Black Ops 6, 7: many); not read in code
                if (std::strcmp(M.Name, "Gravity") == 0) M.Fields = { { "gravity", 4, T::Range } };
                L.Modules.push_back(std::move(M));
            }
        return L;
    }
}

const Vfx::Layout& VfxLayout()
{
    static const Vfx::Layout L = Make();
    return L;
}
}
