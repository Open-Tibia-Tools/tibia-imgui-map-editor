#pragma once

#include <cstdint>

namespace MapEditor::Domain {

// Fluid ID dialect used by a server family for fluid containers and splashes.
enum class FluidMapping : uint8_t {
  Tfs = 0,    // TFS 8.0..10.98 (bit-packed 0..43, color = fluid & 7)
  Canary = 1, // Canary / Crystal 12.x..15.x (sequential 0..20, 21+ loops mod 21)
  Srv = 2,    // SRV / classic 7.x (sequential 0..12, >=13 -> 0)
};

} // namespace MapEditor::Domain
