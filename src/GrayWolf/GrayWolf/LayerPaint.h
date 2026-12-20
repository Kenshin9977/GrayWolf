#pragma once

#include <cstdint>

// The paint a material's pixel shader gives a layer's colour (Modern Warfare II and III: one grey
// container or tarpaulin texture, a colour per material): colour.rgb *= lerp(1, Color, m), m 1 (Whole)
// or the red of the layer's mask image (Masked). Other: the shader mixes the colour otherwise, in a way
// the material description does not hold; the layer is left unpainted.
struct LayerPaint
{
    enum class Mode : uint8_t { None, Whole, Masked, Other };
    Mode How = Mode::None;
    float Color[3] = { 1, 1, 1 };   // linear
    uint32_t MaskSemantic = 0;      // Masked: its mask's image slot
};
