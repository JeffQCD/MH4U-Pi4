// The game's depth clear, drawn so that it leaves the early depth test on (depth_clear.cpp).
#pragma once

#include <volk.h>

namespace rpi4 {

// For the driver hook's loader (gpu_driver.cpp): what the renderer gets for the driver's function `name`, `f` itself for
// all but the few this needs.
PFN_vkVoidFunction DepthClearProc(const char* name, PFN_vkVoidFunction f);

}  // namespace rpi4
