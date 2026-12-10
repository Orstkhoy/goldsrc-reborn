#pragma once

#include "gsr/core/types.hpp"

#include <vector>

namespace gsr::formats {

// Generates a 100% original, spec-compliant GoldSrc BSP v30 test chamber map
// ("gsr_testchamber.bsp") complete with:
//   - Embedded 256-color paletted textures (concrete, hazard stripes, tiles, {grate, !water, sky)
//   - Baked RGB lightmaps
//   - Walkable 16-unit staircase, jumpable central pedestal, raised catwalk, and water basin
//   - Exact Hull 1 (standing) and Hull 3 (crouching) ClipNodes for GoldSrc player physics
[[nodiscard]] std::vector<u8> generate_testchamber_bsp30();

} // namespace gsr::formats
