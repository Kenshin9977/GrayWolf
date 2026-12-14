#include "stdafx.h"

// Modern Warfare 4's techsets: Black Ops 7's (Games/BO7/TechsetFormat.cpp) with the records its
// loaders shrank (Wolff's profiles/mw4: techset f1d1d520, technique f1d1ca90, shader f1d1ca90_e1,
// bytecode f1cb0040; against bo7's f3870730, f38701c0, f38701c0_e1, f389e6e0)

#include "TechsetFormat.h"
#include "Games/BO7/TechsetFormat.h"

std::shared_ptr<const Techsets::Format> MW4::TechsetFormat()
{
    static const auto F = [] {
        BO7::TechsetOffsets O;
        // techset (0x48): four u64 masks 0x18 (256 slots), the techniques 0x38
        O.TechsetMaskWords = 4, O.TechsetTechniques = 0x38;
        O.TechsetRaw = { { 0x8, 0x10 }, { 0x40, 8 } };
        // technique (0xa8): stages 0x38..0x58 and arguments 0x80 as Black Ops 7's; the argument count
        // u8 0x9e, the 0x8 / 0x60 records' u8 0xa0 (Black Ops 7: 0xbe, 0xc0); the group counts
        // before the argument count as Black Ops 7's (0x99..0x9d: perPrim, perObject, stable, resources,
        // last); no base slot known
        O.ArgCount = 0x9e, O.ArgGroups = 0x9b, O.RecordCount = 0xa0, O.BaseSlot = -1;
        O.TechniqueRaw = { { 0x88, 0x20 } };
        // shader record (0x68): the bytecode record 0x18 (f1cb0040: {pointer, u32 size, u32 flags})
        // and the DXBC size 0x2c as Black Ops 7's
        O.ShaderRaw = { { 0x30, 0x38 } };
        // material (0x70): every field 8 bytes before Black Ops 7's (GameMW4::Material)
        O.MaterialShift = 8;
        return BO7::TechsetFormat(O);
    }();
    return F;
}
