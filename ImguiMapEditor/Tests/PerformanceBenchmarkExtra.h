#pragma once

#include "Domain/Position.h"
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace MapEditor {

namespace Domain {
class ChunkedMap;
}

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace Rendering {
class MapRenderer;
class RenderState;
} // namespace Rendering

struct BenchScenarioResult {
  std::string id;
  std::string name;
  double avg_ms = 0.0;
  double p95_ms = 0.0;
  double max_ms = 0.0;
  double fps = 0.0;
  double avg_draws = 0.0;
  double total_ms = 0.0;
  int frames_over_33ms = 0;
  size_t atlas_layers = 0;
  size_t atlas_sprites = 0;
};

struct BenchMemoryReport {
  std::string adapter_name;
  double vram_local_mb = 0.0;
  double vram_budget_mb = 0.0;
  double working_set_mb = 0.0;
  double peak_working_set_mb = 0.0;
  size_t atlas_layers = 0;
  size_t atlas_allocated_layers = 0;
  size_t atlas_sprites = 0;
  size_t cached_chunks = 0;
  size_t cached_instances = 0;
};

struct BenchExtraReport {
  std::vector<BenchScenarioResult> scenarios;
  BenchMemoryReport memory;
  size_t parity_10_f7_diff = 0;
  size_t parity_10_f5_diff = 0;
  size_t parity_10_f8_diff = 0;
};

[[nodiscard]] BenchMemoryReport queryHostMemoryReport(
    const char *gl_renderer_str, const Services::SpriteManager *sprite_manager,
    const Rendering::RenderState *state);

BenchExtraReport runExtended10PercentBenchmarks(
    Domain::ChunkedMap &map, Services::ClientDataService &client_data,
    Services::SpriteManager &sprite_manager, Rendering::MapRenderer &renderer,
    Rendering::RenderState &state, Services::ViewSettings &settings,
    Domain::Position hotspot, int vw, int vh,
    const std::filesystem::path &golden_dir, bool save_light_golden,
    const char *gl_renderer_str);

} // namespace MapEditor
