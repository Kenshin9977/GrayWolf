#include "stdafx.h"

#include "VfxLayout.h"

// Modern Warfare II's particle system, between Modern Warfare 2019's and MWIII's. Levels and sizes:
// the iw9 tables (vfx 0x80 its name at 8, emitters 0x10 (count i32 0x1c) of 0xb0, state f7d9cb10
// 0x20, group f7d9ab80 0x10, module 0x120 its type u16 at 0 and its data inline at 0x10, the data
// union f7d9bb40 of 72 types). The ids keep MW2019's order (Games/IW8/VfxLayout.cpp): 0-33 the same,
// four new inits at 34-37, then MW2019's 34-57 at 38-61, VectorFieldRMGraph 62, WaterAdvection 63,
// the tests at 64-71 with TestWater. Each type's data is MWIII's (Games/MWIII/VfxLayout.cpp: its
// sizes, and every curve and asset list offset the union's tables give agrees with MWIII's), so the
// fields are MWIII's. 34 and 37 hold no pointer and are not named (InitScreenSpace and MWIII's
// unnamed 10 are the candidates); 35 (a u32 list at 0x30) is taken as InitFXCompute, 36 (two curves
// and an asset list) as InitMayhem.
// The campaign's build (the iw9_sp tables) has the same system, emitter, state and group, the same
// 72 types in the same order with the same pointers, except InitMaterial (11): 0x100 instead of
// 0x110, so its module is 0x110 (the largest data + 0x10). Its material is 0x78 (the name at 8, the
// fields after it 8 bytes on): the atlas bytes 0x23, 0x24.
namespace IW9
{
namespace
{
    using Vfx::AssetKind;
    using Vfx::Field;
    using T = Vfx::FieldType;

    Vfx::Layout Make(bool Campaign)
    {
        Vfx::Layout L;
        L.Game = "iw9";
        L.SystemName = 8, L.SystemEmitters = 0x10, L.SystemEmitterCount = 0x1c;
        // ParticleSystemDef (0x80): MWIII's fields 8 bytes on, as its emitter list
        L.SystemFields = { { "flags", 0x20, T::Hex32 }, { "drawFrustumCullRadius", 0x2c, T::F32 }, { "sunDistance", 0x38, T::F32 } };
        // ParticleEmitterDef (0xb0): MWIII's and MW2019's at the same offsets up to 0x6c (the fade
        // curve at 0x50, the group ids at 0x98 in the tables as theirs); gravityOptions a byte (0 or 2
        // in 908 of 934 shipment emitters, the bytes above it other flags)
        L.EmitterSize = 0xb0;
        L.EmitterFields = { { "spawnRate", 0xc, T::Range }, { "particleLife", 0x14, T::Range }, { "particleDelay", 0x1c, T::Range },
                            { "particleCountMax", 0x24, T::U32 }, { "burstCount", 0x28, T::IntRange }, { "emitterLife", 0x30, T::Range },
                            { "emitterDelay", 0x38, T::Range }, { "randomSeed", 0x40, T::I32 }, { "spawnRangeSq", 0x44, T::Range },
                            { "fadeOutMaxDistance", 0x4c, T::F32 }, { "fadeCurve", 0x50, T::Curve }, { "spawnFrustumCullRadius", 0x60, T::F32 },
                            { "flags", 0x64, T::Hex32 }, { "gravityOptions", 0x68, T::U8 } };
        L.StateFields = { { "flags", 0x10, T::Hex64 } };
        L.ModuleSize = Campaign ? 0x110 : 0x120, L.ModuleType = 0, L.ModuleData = 0x10, L.ModuleFlags = 0;
        // Material (0x60): the atlas rows, columns u8 0x1b, 0x1c (MWIII's 0x1d, 0x1e: 3 and 4 bytes after
        // the image count, as there; 1 x 1 in 447 of shipment's 483 materials, else 2 to 32)
        L.MaterialAtlasRows = Campaign ? 0x23 : 0x1b, L.MaterialAtlasCols = Campaign ? 0x24 : 0x1c;
        // element types: MW2019's order (the init modules' ids are its own)
        L.ElementTypes = { "billboardSprite", "beam", "decal", "flare", "geoTrail", "lightOmni", "lightSpot", "model",
                           "orientedSprite", "runner", "tail", "vectorField", "volumetric", "dismember" };

        const auto C = [](const char* N, int64_t O, int Count = 1) { return Field{ N, O, T::Curve, Count }; };
        const std::vector<Field> Test = { { "moduleIndex", 4, T::U16 } };
        const std::vector<Field> Shape = { { "axisFlags", 4, T::U8 }, { "spawnFlags", 5, T::U8 } };
        using Vfx::With;
        L.Modules = {
            { 0, "InitAtlas", 0x30, { { "startFrame", 4, T::I32 }, { "loopCount", 8, T::I32 }, { "playRate", 0x1c, T::F32 }, C("curves", 0x10, 2) } },
            { 1, "InitAttributes", 0x90, { { "nonUniformColor", 4, T::Bool }, { "nonUniformSize", 5, T::Bool }, { "sizeMin", 0x10, T::Vec4 },
                                          { "sizeMax", 0x20, T::Vec4 }, { "colorMin", 0x30, T::Vec4 }, { "colorMax", 0x40, T::Vec4 },
                                          { "velocityMin", 0x50, T::Vec4 }, { "velocityMax", 0x60, T::Vec4 } } },
            { 2, "InitBeam", 0xa0, {}, AssetKind::Effect, 8 },
            { 3, "InitCameraOffset", 0x10, {} },
            { 4, "InitCloud", 0x10, {} },
            { 5, "InitDecal", 0x30, { { "lerpColor", 0x20, T::Vec4 } }, AssetKind::Decal, 0x10 },
            { 6, "InitFlare", 0x90, { C("curves", 0x50, 4) } },
            { 7, "InitGeoTrail", 0x60, { { "numPointsMax", 4, T::U32 }, { "splitDistance", 8, T::F32 }, { "numSheets", 0x14, T::U32 },
                                        { "tileDistance", 0x20, T::F32 } } },
            { 8, "InitKillWrapBox", 0x30, {} },
            { 9, "InitLightOmni", 0x60, {}, AssetKind::LightDef, 8 },
            { 10, "InitLightSpot", 0x60, {}, AssetKind::LightDef, 8 },
            { 11, "InitMaterial", Campaign ? 0x100 : 0x110, {}, AssetKind::Material, 0x10 },
            { 12, "InitMirrorTexture", 0x10, { { "mirrorHorizontal", 4, T::U32 }, { "mirrorVertical", 8, T::U32 } } },
            { 13, "InitModel", 0x20, { { "usePhysics", 4, T::Bool } }, AssetKind::Model, 0x10 },
            { 14, "InitOcclusionQuery", 0x30, {} },
            { 15, "InitOrientedSprite", 0x20, { { "orientationQuat", 0x10, T::Vec4 } } },
            { 16, "InitParticleSim", 0x20, {}, AssetKind::ParticleSim, 0x10 },
            { 17, "InitPivot", 0x30, {} },
            { 18, "InitPlayerFacing", 0x10, {} },
            { 19, "InitRelativeVelocity", 0x10, {} },
            { 20, "InitRotation", 0x20, { { "angle", 4, T::Range }, { "rate", 0xc, T::Range } } },
            { 21, "InitRotation3D", 0x70, { { "angleMin", 0x10, T::Vec4 }, { "angleMax", 0x20, T::Vec4 }, { "rateMin", 0x30, T::Vec4 },
                                           { "rateMax", 0x40, T::Vec4 } } },
            { 22, "InitRunner", 0x60, {}, AssetKind::Effect, 0x50 },
            { 23, "InitSound", 0x20, {}, AssetKind::Sound, 0x10 },
            { 24, "InitSpawn", 0x20, { C("curves", 0x10) } },
            { 25, "InitSpawnShapeBox", 0xc0, With(Shape, { { "dimensionsMin", 0x30, T::Vec4 }, { "dimensionsMax", 0x40, T::Vec4 },
                                                           C("curves", 0x50, 6) }) },
            { 26, "InitSpawnShapeCylinder", 0xa0, With(Shape, { { "offset", 0x20, T::Vec4 }, { "hasRotation", 0x30, T::Bool },
                                                                { "halfHeight", 0x34, T::F32 }, { "radius", 0x38, T::Range },
                                                                { "directionQuat", 0x40, T::Vec4 }, C("curves", 0x50, 5) }) },
            { 27, "InitSpawnShapeEllipsoid", 0xb0, With(Shape, { { "offset", 0x20, T::Vec4 }, { "radiusMin", 0x30, T::Vec4 },
                                                                 { "radiusMax", 0x40, T::Vec4 }, C("curves", 0x50, 6) }) },
            { 28, "InitSpawnShapeMesh", 0x80, With(Shape, { C("curves", 0x50, 3) }), AssetKind::Model, 0x30 },
            { 29, "InitSpawnShapeSphere", 0x80, With(Shape, { { "offset", 0x20, T::Vec4 }, { "radius", 0x30, T::Range }, C("curves", 0x40, 4) }) },
            { 30, "InitTail", 0x20, { { "tailLeading", 8, T::Bool } } },
            { 31, "InitVectorField", 0x30, {}, AssetKind::VectorField, 0x20 },
            { 32, "InitVolumetric", 0x10, {} },
            { 33, "InitDismember", 0x10, {} },
            { 35, "InitFXCompute", 0x40, {} },
            { 36, "InitMayhem", 0x40, { C("curves", 0x10, 2) } },
            { 38, "Attractor", 0x20, {} },
            { 39, "AttractorGraph", 0xb0, { C("curves", 0x10, 8) } },
            { 40, "ColorGraph", 0x90, { { "firstCurve", 4, T::Bool }, { "modulateColorByAlpha", 8, T::Bool }, C("curves", 0x10, 8) } },
            { 41, "ColorLerp", 0x30, { { "colorBegin", 0x10, T::Vec4 }, { "colorEnd", 0x20, T::Vec4 } } },
            { 42, "EmissionGraph", 0x30, { C("curves", 0x10, 2) } },
            { 43, "EmissiveGraph", 0xb0, { C("curves", 0x10, 10) } },
            { 44, "ShaderGraph", 0xd0, { C("curves", 0x10, 12) } },
            { 45, "Force", 0x30, { { "forceMin", 0x10, T::Vec4 }, { "forceMax", 0x20, T::Vec4 } } },
            { 46, "ForceGraph", 0x90, { C("curves", 0x30, 6) } },
            { 47, "ForceDragGraph", 0x30, { C("curves", 0x10, 2) } },
            // in MW2019's units (800 in/s2: its 0.2-0.3, 0.5 and 1 here too), not MWIII's g
            { 48, "Gravity", 0x10, { { "gravity", 4, T::Range } } },
            { 49, "IntensityGraph", 0x30, { { "firstCurve", 4, T::Bool }, C("curves", 0x10, 2) } },
            { 50, "TemperatureGraph", 0x30, { C("curves", 0x10, 2) } },
            { 51, "ParentVelocityGraph", 0x30, { C("curves", 0x10, 2) } },
            { 52, "PhysicsLight", 0x20, {}, AssetKind::Physics, 0x10 },
            { 53, "PhysicsRayCast", 0x30, { { "bounce", 4, T::Range }, { "boundsMidPoint", 0x10, T::Vec4 } } },
            { 54, "PositionGraph", 0x70, { C("curves", 0x10, 6) } },
            { 55, "RotationGraph", 0x30, { { "useRotationRate", 4, T::Bool }, C("curves", 0x10, 2) } },
            { 56, "RotationGraph3D", 0x70, { { "useRotationRate", 4, T::Bool }, C("curves", 0x10, 6) } },
            { 57, "ScaleByDistance", 0x30, { C("curves", 0x10, 2) } },
            { 58, "SizeGraph", 0x90, { { "firstCurve", 4, T::Bool }, C("curves", 0x10, 6), { "sizeBegin", 0x70, T::Vec4 },
                                      { "sizeEnd", 0x80, T::Vec4 } } },
            { 59, "SizeLerp", 0x30, { { "sizeBegin", 0x10, T::Vec4 }, { "sizeEnd", 0x20, T::Vec4 } } },
            { 60, "VelocityGraph", 0x90, { C("curves", 0x10, 6) } },
            { 61, "VectorFieldGraph", 0x30, { C("curves", 0x10, 2) } },
            { 62, "VectorFieldRMGraph", 0x30, { C("curves", 0x10, 2) } },
            { 63, "WaterAdvection", 0x50, { C("curves", 0x10, 4) } },
            { 64, "TestAge", 0x80, Test, AssetKind::Effect, 0x50 },
            { 65, "TestBirth", 0x70, Test, AssetKind::Effect, 0x50 },
            { 66, "TestDeath", 0x70, Test, AssetKind::Effect, 0x50 },
            { 67, "TestGravity", 0x80, Test, AssetKind::Effect, 0x50 },
            { 68, "TestImpact", 0x80, Test, AssetKind::Effect, 0x50 },
            { 69, "TestPos", 0x80, Test, AssetKind::Effect, 0x50 },
            { 70, "TestTimeInState", 0x80, Test, AssetKind::Effect, 0x50 },
            { 71, "TestWater", 0x80, Test, AssetKind::Effect, 0x50 },
        };
        return L;
    }
}

const Vfx::Layout& VfxLayout(bool Campaign)
{
    static const Vfx::Layout Multiplayer = Make(false), Solo = Make(true);
    return Campaign ? Solo : Multiplayer;
}
}
