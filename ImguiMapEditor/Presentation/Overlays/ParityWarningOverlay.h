#pragma once

#include <cstddef>
#include <cstdint>
#include <imgui.h>
#include <vector>

namespace MapEditor::Domain {
class Chunk;
class ChunkedMap;
class ICoordinateTransformer;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class MapParityValidator;
struct TileParityMarker;
} // namespace MapEditor::Services

namespace MapEditor::Presentation {

/**
 * Renders Error (red) and Warning (amber) tile markers from MapParityValidator
 * on the active floor via ImDrawList.
 *
 * Strictly zero full-map scan and zero per-frame allocations: queries only
 * visible chunks' cached TileParityMarker entries from the bound validator.
 */
class ParityWarningOverlay {
public:
  static constexpr float kMinZoom = 0.1f;

  ParityWarningOverlay() = default;

  void setValidator(const Services::MapParityValidator *validator) noexcept {
    validator_ = validator;
  }

  [[nodiscard]] const Services::MapParityValidator *
  getValidator() const noexcept {
    return validator_;
  }

  void clearCache() noexcept;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map, int16_t floor,
              bool show_parity_warnings);

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Domain::ChunkedMap *map,
              const Services::MapParityValidator *validator, int16_t floor,
              bool show_parity_warnings);

  [[nodiscard]] size_t getLastRenderedMarkerCount() const noexcept {
    return last_rendered_marker_count_;
  }

private:
  void ensureScratchCapacity();
  void drawMarker(ImDrawList *draw_list,
                  const Domain::ICoordinateTransformer &camera,
                  const Services::TileParityMarker &marker, float tile_px,
                  ImFont *badge_font, float badge_font_size) const;

  const Services::MapParityValidator *validator_ = nullptr;
  std::vector<Domain::Chunk *> chunk_buffer_;
  bool scratch_reserved_ = false;
  size_t last_rendered_marker_count_ = 0;
};

} // namespace MapEditor::Presentation
