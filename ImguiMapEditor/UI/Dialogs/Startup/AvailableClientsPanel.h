#pragma once
#include "Services/ClientVersionRegistry.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace MapEditor {
namespace UI {

enum class ClientBadgeKind {
  None,
  Default,
  Match,
  DefaultAndMatch,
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
 * Shows all registered client profiles with Default/Match badges and status.
 */
class AvailableClientsPanel {
public:
  using SelectionCallback = std::function<void(uint32_t index)>;

  void setRegistry(Services::ClientVersionRegistry *registry) {
    registry_ = registry;
  }

  void setSelectedIndex(uint32_t index) { selected_client_index_ = index; }
  uint32_t getSelectedIndex() const { return selected_client_index_; }

  void setSelectedMapInfo(const SelectedMapInfo &info) {
    selected_map_info_ = info;
  }

  void setSelectionCallback(SelectionCallback callback) {
    on_selection_ = std::move(callback);
  }

  void render();

  [[nodiscard]] static const char *
  dataSourceBadge(Domain::ItemDataSource source) noexcept;
  [[nodiscard]] static bool
  doesClientMatchMap(const Domain::ClientVersion &client,
                     const SelectedMapInfo *map_info) noexcept;
  [[nodiscard]] static ClientRowPresentation
  buildRowPresentation(const Domain::ClientVersion &client,
                       uint32_t default_index,
                       const SelectedMapInfo *map_info);

private:
  Services::ClientVersionRegistry *registry_ = nullptr;
  uint32_t selected_client_index_ = 0;
  std::optional<SelectedMapInfo> selected_map_info_;
  SelectionCallback on_selection_;
};

} // namespace UI
} // namespace MapEditor
