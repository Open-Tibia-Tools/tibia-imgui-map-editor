#pragma once

#include "Core/FloorVisibilityMode.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"

#include <cstddef>
#include <glm/glm.hpp>
#include <imgui.h>

namespace MapEditor {

namespace Domain {
class ICoordinateTransformer;
} // namespace Domain

namespace Services {
class ClientDataService;
class SpriteManager;
struct ViewSettings;
} // namespace Services

namespace Presentation {

struct ReplacePreviewRenderRequest {
  ImDrawList *draw_list = nullptr;
  const Domain::ICoordinateTransformer *camera = nullptr;
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::ViewSettings *view_settings = nullptr;
  const Domain::Replace::ReplacePreviewSnapshot *snapshot = nullptr;
  bool hold_before = false;
  bool show_all_floors = true;
  Core::FloorVisibilityMode floor_visibility_mode =
      Core::FloorVisibilityMode::ClientVisible;
};

/**
 * P04 Non-Destructive Live Preview overlay for Advanced Replace Tool.
 *
 * Strictly read-only (never touches ChunkedMap or HistoryManager) and
 * zero-allocation per render frame. Renders translucent target ghost sprites +
 * semantic action outlines (Replace = InfoText, Add = SuccessText, Remove =
 * DangerText + diagonal X), degrading automatically to lightweight translucent
 * colored tile highlights at far zoom or when tile count exceeds 4096.
 */
class ReplacePreviewOverlay {
public:
  static constexpr float kFarZoomHighlightThresholdPx = 12.0f;
  static constexpr size_t kMaxGhostSpriteTiles = 4096u;
  static constexpr size_t kMaxGhostSpriteOps = 4096u;

  ReplacePreviewOverlay() = default;
  ~ReplacePreviewOverlay() = default;

  ReplacePreviewOverlay(const ReplacePreviewOverlay &) = delete;
  ReplacePreviewOverlay &operator=(const ReplacePreviewOverlay &) = delete;

  void setPreviewSnapshot(
      const Domain::Replace::ReplacePreviewSnapshot *snapshot,
      bool hold_before = false) noexcept;

  void clear() noexcept;

  [[nodiscard]] bool hasActivePreview() const noexcept;

  void render(const ReplacePreviewRenderRequest &req) const;

  void render(ImDrawList *draw_list,
              const Domain::ICoordinateTransformer &camera,
              const Services::ClientDataService *client_data,
              Services::SpriteManager *sprite_manager,
              const Services::ViewSettings *view_settings = nullptr,
              bool show_all_floors = true,
              Core::FloorVisibilityMode floor_visibility_mode =
                  Core::FloorVisibilityMode::ClientVisible) const;

  /**
   * Computes screen-space top-left pixel coordinates of a map tile using the
   * exact Core::FloorIterator::getFloorOffset parallax contract shared by
   * MapViewCamera and PreviewOverlay.
   */
  [[nodiscard]] static glm::vec2 computeTileScreenOrigin(
      const Domain::Position &pos, int current_floor,
      const glm::vec2 &camera_pos, const glm::vec2 &viewport_pos,
      const glm::vec2 &viewport_size, float zoom) noexcept;

private:
  const Domain::Replace::ReplacePreviewSnapshot *snapshot_ = nullptr;
  bool hold_before_ = false;
};

} // namespace Presentation
} // namespace MapEditor
