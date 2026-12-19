#pragma once

#include "Domain/Outfit.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
} // namespace MapEditor::Services

namespace MapEditor::UI {

class SetOutfitDialog {
public:
  using ApplyCallback = std::function<void(const Domain::Outfit &)>;

  void open(const Domain::Outfit &current,
            Services::ClientDataService *client_data,
            Services::SpriteManager *sprite_manager,
            ApplyCallback on_apply);
  void close();
  void render();

  [[nodiscard]] bool isOpen() const noexcept { return is_open_; }

private:
  struct OutfitEntry {
    uint16_t id = 0;
    std::string name;
    std::string name_lower;
  };

  void rebuildEntries();
  void renderLeftColumn(float col_w, float col_h);
  void renderMiddleColumn(float col_w, float col_h);
  void renderRightColumn(float col_h);
  void renderBrowserGrid(int mode);
  void renderFooter();

  Domain::Outfit draft_{};
  Services::ClientDataService *client_data_ = nullptr;
  Services::SpriteManager *sprite_manager_ = nullptr;
  ApplyCallback on_apply_;

  bool is_open_ = false;
  bool should_open_ = false;
  bool show_all_mounts_ = false;
  int dir_ = 2; // South (N=0, E=1, S=2, W=3)
  bool animate_walk_ = false;
  int selected_part_ = 0; // 0=Head, 1=Primary, 2=Secondary, 3=Detail
  char search_buf_[128]{};
  int64_t opened_time_ms_ = 0;

  std::vector<OutfitEntry> outfits_;
  std::vector<OutfitEntry> mounts_;
  std::vector<OutfitEntry> all_mount_candidates_;
  std::vector<size_t> filtered_indices_;
  std::string last_filter_key_;
  int last_filter_kind_ = -1; // 0=outfits, 1=mounts.xml, 2=all mount candidates
};

} // namespace MapEditor::UI
