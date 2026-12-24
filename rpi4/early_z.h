// The early depth test for the shaders that read a light or fog table on these boards (early_z.cpp).
#pragma once

namespace rpi4 {

// Before the renderer is made, after SetUpShadowGather.
void SetUpEarlyZ();

}  // namespace rpi4
