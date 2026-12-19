#pragma once
#include "UI/DTOs/ClientInfo.h"
#include "UI/DTOs/SelectedMapInfo.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"

namespace MapEditor {
namespace UI {

/**
 * Renders the Client Details panel for the StartupDialog.
 * Compares client version symmetrically with Map Details.
 */
class ClientInfoPanel {
public:
  void setClientInfo(const ClientInfo &info) { client_info_ = info; }
  const ClientInfo &getClientInfo() const { return client_info_; }

  void setMapInfo(const SelectedMapInfo &info) { map_info_ = info; }

  void setCompatibility(const StartupCompatibilityFlags &compat) {
    compat_ = compat;
    has_explicit_compat_ = true;
  }

  void setClientNotConfigured(bool not_configured) {
    client_not_configured_ = not_configured;
  }

  void render();

private:
  ClientInfo client_info_;
  SelectedMapInfo map_info_;
  StartupCompatibilityFlags compat_;
  bool has_explicit_compat_ = false;
  bool client_not_configured_ = false;
};

} // namespace UI
} // namespace MapEditor
