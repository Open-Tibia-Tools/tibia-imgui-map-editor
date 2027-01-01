#pragma once

#include "Domain/Outfit.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Stateful searchable catalog & virtualized card browser for Tibia outfits and
 * mounts. Automatically refreshes when the client catalog epoch or counts change.
 */
class OutfitCatalogBrowser {
public:
  void reset() noexcept;
  void clearSearch() noexcept;
  void invalidate() noexcept;
  void ensureLoaded(const Services::ClientDataService *client_data);

  [[nodiscard]] bool hasOutfits() const noexcept { return !outfits_.empty(); }
  [[nodiscard]] bool hasMounts() const noexcept { return !mounts_.empty(); }
  [[nodiscard]] uint16_t firstMountId() const noexcept {
    return mounts_.empty() ? uint16_t{0} : mounts_.front().id;
  }
  [[nodiscard]] std::string_view lookupName(uint16_t id,
                                            bool is_mount) const noexcept;

  void renderSearchBar(const char *id_scope = "CatalogSearch");

  // Renders a virtualized card grid for outfits or mounts.
  // Returns true and writes out_picked_id when the user clicks a card.
  bool renderGrid(bool is_mount, bool use_mount_colors,
                  const Domain::Outfit &preview_colors, uint16_t selected_id,
                  uint16_t &out_picked_id,
                  const Services::ClientDataService *client_data,
                  Services::SpriteManager *sprite_manager,
                  const Services::AppSettings *app_settings);

private:
  struct Entry {
    uint16_t id = 0;
    std::string name;
    std::string name_lower;
  };

  void rebuildFilter(bool is_mount);

  const Services::ClientDataService *cached_client_data_ = nullptr;
  uint64_t cached_catalog_epoch_ = 0;
  size_t cached_outfit_count_ = 0;
  size_t cached_mount_count_ = 0;

  std::array<char, 128> search_buf_{};
  int last_hovered_card_key_ = -1;
  int last_filter_kind_ = -1;
  std::string last_filter_key_;

  std::vector<Entry> outfits_;
  std::vector<Entry> mounts_;
  std::vector<size_t> filtered_indices_;
};

} // namespace MapEditor::UI
