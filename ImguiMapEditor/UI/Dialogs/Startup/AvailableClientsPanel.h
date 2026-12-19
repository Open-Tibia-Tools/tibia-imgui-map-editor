#pragma once
#include "Services/ClientVersionRegistry.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace MapEditor {
namespace UI {

enum class ClientBadgeKind {
  None,
  Default,
  Match,
  DefaultAndMatch,
};

struct ClientRowCache {
  uint32_t index = 0;
  uint32_t version = 0;
  uint32_t otb_major = 0;
  uint32_t otb_minor = 0;
  Domain::ItemDataSource data_source = Domain::ItemDataSource::OTB;
  std::string name;
  std::string folder_label;
  std::string full_path_tooltip;
  bool configured = false;
  bool files_valid = false;
  bool is_default = false;
};

struct ClientRowPresentation {
  ClientBadgeKind badge_kind = ClientBadgeKind::None;
  std::string badge_text;
  std::string subtitle;
  bool files_valid = false;
  bool configured = false;
};

/**
 * Renders the Available Clients list panel for the StartupDialog.
 * Renders strictly from pre-computed ClientRowCache entries (zero per-frame FS I/O).
 */
class AvailableClientsPanel {
public:
  using SelectionCallback = std::function<void(uint32_t index)>;
  using RefreshCallback = std::function<void()>;

  void setRegistry(Services::ClientVersionRegistry *registry) {
    registry_ = registry;
  }

  void setCachedRows(std::vector<ClientRowCache> rows) {
    cached_rows_ = std::move(rows);
  }
  const std::vector<ClientRowCache> &getCachedRows() const {
    return cached_rows_;
  }

  void setSelectedIndex(uint32_t index) { selected_client_index_ = index; }
  uint32_t getSelectedIndex() const { return selected_client_index_; }

  void setSelectedMapInfo(const SelectedMapInfo &info) {
    selected_map_info_ = info;
  }

  void setSelectionCallback(SelectionCallback callback) {
    on_selection_ = std::move(callback);
  }

  void setRefreshCallback(RefreshCallback callback) {
    on_refresh_ = std::move(callback);
  }

  void render();

  [[nodiscard]] static const char *
  dataSourceBadge(Domain::ItemDataSource source) noexcept;
  [[nodiscard]] static bool
  doesClientMatchMap(const Domain::ClientVersion &client,
                     const SelectedMapInfo *map_info) noexcept;
  [[nodiscard]] static bool
  doesClientMatchMap(const ClientRowCache &row,
                     const SelectedMapInfo *map_info) noexcept;
  [[nodiscard]] static ClientRowCache
  buildRowCache(const Domain::ClientVersion &client, uint32_t default_index,
                const std::filesystem::path &data_root = {});
  [[nodiscard]] static ClientRowPresentation
  buildRowPresentation(const ClientRowCache &cache,
                       const SelectedMapInfo *map_info);
  [[nodiscard]] static ClientRowPresentation
  buildRowPresentation(const Domain::ClientVersion &client,
                       uint32_t default_index,
                       const SelectedMapInfo *map_info);

private:
  Services::ClientVersionRegistry *registry_ = nullptr;
  std::vector<ClientRowCache> cached_rows_;
  uint32_t selected_client_index_ = 0;
  std::optional<SelectedMapInfo> selected_map_info_;
  SelectionCallback on_selection_;
  RefreshCallback on_refresh_;
};

} // namespace UI
} // namespace MapEditor
