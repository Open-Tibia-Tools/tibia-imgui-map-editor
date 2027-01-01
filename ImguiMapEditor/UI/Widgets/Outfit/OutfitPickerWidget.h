#pragma once

#include "Domain/Item.h"
#include "Domain/Outfit.h"
#include "UI/Widgets/Outfit/OutfitCatalogBrowser.h"
#include <cstdint>
#include <functional>
#include <random>

namespace MapEditor::Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI {

enum class OutfitPickerLayout : uint8_t {
  Full,    // Side-by-side preview + controls/palette (e.g. EntityPropertiesWindow)
  Compact, // Dense narrow layout (e.g. dockable BrowseTileWindow)
};

struct OutfitPickerContext {
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::AppSettings *app_settings = nullptr;
};

struct StandardOutfitPickerOptions {
  float body_height = 420.0f;
  float preview_column_width = 206.0f;
  float min_middle_column_width = 380.0f;
  bool show_mount_controls = true;
  bool show_addons = true;
  bool show_browser = true;
  bool allow_randomize = true;
  std::function<void()> extra_middle_content;
  const char *id_scope = "StandardOutfitPicker";
};

struct PodiumOutfitPickerOptions {
  OutfitPickerLayout layout = OutfitPickerLayout::Full;
  float preview_size = 0.0f; // 0 = auto (112px Full, 84px Compact)
  bool show_platform_toggle = true;
  bool allow_randomize = true;
  bool warn_otbm5_omitted = false;
  const char *id_scope = "PodiumOutfitPicker";
};

/**
 * Reusable Tibia outfit & mount picker widget supporting:
 * - Standard Outfit mode (lookType, 4 colors, addons, lookMount + searchable browser)
 * - Podium mode (full Domain::PodiumData editing with show flags, direction,
 *   Outfit/Mount 8-channel color palette tabs, numeric inputs + searchable picker
 *   popup, mount-only live preview, and Full/Compact layouts).
 */
class OutfitPickerWidget {
public:
  void reset(uint16_t initial_mount_id = 0, uint8_t initial_direction = 2);
  void invalidateCatalog() noexcept;

  bool renderStandard(Domain::Outfit &outfit, const OutfitPickerContext &ctx,
                      const StandardOutfitPickerOptions &opts = {});

  bool renderPodium(Domain::PodiumData &podium, const OutfitPickerContext &ctx,
                    const PodiumOutfitPickerOptions &opts = {});

  [[nodiscard]] uint8_t getDirection() const noexcept { return dir_; }
  void setDirection(uint8_t dir) noexcept {
    dir_ = static_cast<uint8_t>(dir & 3u);
  }
  [[nodiscard]] bool hasMounts() const noexcept { return browser_.hasMounts(); }

private:
  void prepareFrame(const OutfitPickerContext &ctx);
  bool renderStandardLeftColumn(Domain::Outfit &outfit,
                                const OutfitPickerContext &ctx,
                                const StandardOutfitPickerOptions &opts,
                                float col_w, float col_h);
  bool renderStandardMiddleColumn(Domain::Outfit &outfit,
                                  const StandardOutfitPickerOptions &opts,
                                  float col_w, float col_h);
  bool renderStandardRightColumn(Domain::Outfit &outfit,
                                 const OutfitPickerContext &ctx,
                                 const StandardOutfitPickerOptions &opts,
                                 float col_h);
  bool renderPodiumFullThreeColumn(Domain::PodiumData &podium,
                                   const OutfitPickerContext &ctx,
                                   const PodiumOutfitPickerOptions &opts);
  bool renderPodiumCompactLayout(Domain::PodiumData &podium,
                                 const OutfitPickerContext &ctx,
                                 const PodiumOutfitPickerOptions &opts);
  struct PodiumIdRowOptions {
    bool is_mount = false;
    bool compact = false;
    bool show_browse_btn = false;
  };

  struct PodiumPopupRequests {
    bool open_outfit = false;
    bool open_mount = false;
  };

  bool renderPodiumIdRow(const char *label, uint16_t &id_value,
                         const OutfitPickerContext &ctx,
                         const PodiumIdRowOptions &row_opts,
                         bool *open_popup_out = nullptr);
  bool renderPodiumControls(Domain::PodiumData &podium,
                            const OutfitPickerContext &ctx,
                            const PodiumOutfitPickerOptions &opts,
                            bool compact,
                            PodiumPopupRequests &popup_requests_out);
  bool renderPodiumPickerPopup(Domain::PodiumData &podium,
                               const OutfitPickerContext &ctx);

  OutfitCatalogBrowser browser_;
  uint8_t dir_ = 2; // 0=North, 1=East, 2=South, 3=West
  uint16_t last_mount_id_ = 0;
  int selected_part_ = 0;
  int selected_mount_part_ = 0;
  int64_t opened_time_ms_ = 0;
  bool picker_popup_is_mount_ = false;
  std::mt19937 color_rng_{std::random_device{}()};
};

} // namespace MapEditor::UI
