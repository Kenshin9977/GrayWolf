#include "stdafx.h"

// Vanguard's techsets (Techsets.h): its layouts, from the walker's tables (wolff/profiles/s4, the
// loaders of the dumped Vanguard.exe). Its argument types are written as they are (type<N>): what
// each binds is not read yet.

#include "TechsetFormat.h"

#include <format>

namespace
{
    class S4Techsets final : public Techsets::Format
    {
    public:
        S4Techsets()
        {
            // techset (0x30, 0x6c649a0, tables.hand.txt): its name 0, two u64 masks 0x18 (a
            // technique per set bit), the techniques' 8-byte slots at 0x28 (0x6c648e0)
            L.TechsetMasks = 0x18, L.TechsetMaskWords = 2, L.TechsetTechniques = 0x28;
            L.TechsetRaw = { { 0x8, 8 }, { 0x10, 8 } };
            // technique (0xa8, 0x6c64630): its name 0, the shader assets 0x48 vs, 0x50 hs, 0x58 ds,
            // 0x60 ps, the 8-byte arguments 0xa0 (u8 0x6c of them)
            L.TechniqueStages = { { 0x48, "vs" }, { 0x50, "hs" }, { 0x58, "ds" }, { 0x60, "ps" } };
            L.TechniqueArgs = 0xa0, L.TechniqueArgCount = 0x6c;
            L.TechniqueRaw = { { 0x8, 8 }, { 0x10, 8 }, { 0x68, 8 }, { 0x70, 8 } };
            // vertexshader / pixelshader (0x40, 0x6c64cc0 / 0x6c64420): their name 0, a second
            // string 8, the bytecode 0x18 {bytes, u32 size 8} in the zone (0x6c63670 / 0x6c635c0)
            L.ShaderName = 8, L.ShaderDxbcSize = 0x20, L.ShaderCode = 0x18, L.ShaderInZone = true;
            L.ShaderRaw = { { 0x10, 8 }, { 0x24, 4 }, { 0x28, 0x18 } };
            // its materials keep 16-byte image slots {u32 semantic, image} and 20-byte constants: not
            // the slot tables Techsets reads
            L.Materials = false;
        }
        const Techsets::Layout& Layouts() const override { return L; }
        Techsets::Binding Bind(const Techsets::Argument& A) const override { return { std::format("type{}", A.Type), "", -1 }; }

    private:
        Techsets::Layout L;
    };
}

std::shared_ptr<const Techsets::Format> S4::TechsetFormat()
{
    static const auto F = std::make_shared<S4Techsets>();
    return F;
}
