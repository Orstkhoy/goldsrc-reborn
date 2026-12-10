#pragma once

#include "gsr/rhi/rhi_types.hpp"

namespace gsr::rhi {

// Modern explicit command recorder mapping cleanly to Vulkan 1.3 dynamic rendering
// (and ready for future DX12 / Metal backends).
class CommandList {
public:
    virtual ~CommandList() = default;

    virtual void begin() = 0;
    virtual void begin_rendering(const RenderPassDesc& desc) = 0;
    virtual void draw(u32 vertex_count, u32 instance_count, u32 first_vertex, u32 first_instance) = 0;
    virtual void draw_indexed(u32 index_count, u32 instance_count, u32 first_index, i32 vertex_offset, u32 first_instance) = 0;
    virtual void end_rendering() = 0;
    virtual void end() = 0;
};

} // namespace gsr::rhi
