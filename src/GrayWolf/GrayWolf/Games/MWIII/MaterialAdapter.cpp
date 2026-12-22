#include "stdafx.h"

#include "Games/MWIII/MWIIIMaterials.h"

// Modern Warfare III (2023) materials, the family's (Games/MWIII/MWIIIMaterials.h):
// a slot's semantic is a byte (the campaign's a u32). Measured 2026-11-12: nog red mean 114 std 36, blue
// 244 and not the normal's z.
namespace
{
    const MWIIIMaterials::Adapter Adapter("mwiii", MWIIIMaterials::Stack<IwLayerRow::ModernWarfare3>, IwLayerRow::ModernWarfare3);
    const Materials::AdapterRegistration Registered("MWIII", Adapter);
}
