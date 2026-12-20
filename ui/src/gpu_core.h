// The graphics device behind gpu.h, for the other files of this library that draw with Direct3D themselves.
#pragma once
#include <d2d1_1.h>
#include <d3d11.h>

namespace wincpp::ui::gpu::detail {

/// Null without a usable graphics card. Owned by gpu.cpp; void after forget().
ID3D11Device* device();
ID2D1DeviceContext* maker();
/// The shaders of glass.cpp belong to the device: they go with it.
void forget_glass();

} // namespace wincpp::ui::gpu::detail
