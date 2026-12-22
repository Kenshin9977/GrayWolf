#include "stdafx.h"

#include "Games/MWIII/MWIIIMaterials.h"

// Modern Warfare II (2022) materials, the family's (Games/MWIII/MWIIIMaterials.h):
// a slot's semantic is a u32. Seen on mp_shipment_iw9's 416 models (2026-12-16): 0 and 4 in nearly every
// material, 1 / 5 / 2 / 6 the further layers.
namespace
{
    const MWIIIMaterials::Adapter Adapter("mwii", MWIIIMaterials::Stack<IwLayerRow::ModernWarfare2>, IwLayerRow::ModernWarfare2);
    const Materials::AdapterRegistration Registered("IW9", Adapter);
}
