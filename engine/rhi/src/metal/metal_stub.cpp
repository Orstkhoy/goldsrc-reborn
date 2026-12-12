#include "metal/metal_device.hpp"

namespace gsr::rhi {

Result<std::unique_ptr<Device>> create_metal_device(const DeviceCreateDesc& desc) {
    (void)desc;
    return Error{"Metal backend is only available on Apple platforms."};
}

} // namespace gsr::rhi
