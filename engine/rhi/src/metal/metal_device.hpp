#pragma once

#include "gsr/rhi/rhi_device.hpp"

namespace gsr::rhi {

[[nodiscard]] Result<std::unique_ptr<Device>> create_metal_device(const DeviceCreateDesc& desc);

} // namespace gsr::rhi
