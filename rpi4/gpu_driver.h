// What these boards change in the Vulkan driver the renderer sees (gpu_driver.cpp).
#pragma once

namespace rpi4 {

// Before the first rhi::CreateInstance.
void SetUpGpuDriver();

}  // namespace rpi4
