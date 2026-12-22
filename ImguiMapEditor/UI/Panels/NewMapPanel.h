#pragma once
#include "Core/Config.h"
#include "Domain/MapFormatProfile.h"
#include "Services/ClientVersionRegistry.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace MapEditor {
namespace UI {

class NewMapPanel {
public:
  static constexpr float LEFT_RATIO = 0.60f;
  static constexpr float RIGHT_RATIO = 0.40f;

  struct State {
    std::string map_name = "Untitled";
    uint16_t map_width = Config::Map::DEFAULT_MAP_SIZE;
    uint16_t map_height = Config::Map::DEFAULT_MAP_SIZE;
    int selected_template_index = -1;
    uint32_t selected_client_index = 0;
    uint32_t otbm_version = 2;
    uint32_t items_major = 1;
    uint32_t items_minor = 1;
    std::string description = "Made with Tibia Imgui Map Editor!";
    int size_preset_index = 6;
    Domain::MapFormatProfile format_profile;
    bool lock_format_to_workspace = false;
  };

  struct ConfiguredClientOption {
    uint32_t index = 0;
    uint32_t version = 0;
    std::string name;
    bool files_valid = false;
    bool is_default = false;
  };

  void initialize(Services::ClientVersionRegistry *registry);

  void reset();

  bool render(State &state);

  [[nodiscard]] static uint32_t clampOtbmVersion(int raw);
  static void applyTemplate(State &state, int template_index,
                            const Domain::ClientTemplate &tpl);
  static void applyClientVersion(State &state, const Domain::ClientVersion &cv);

private:
  void refreshCachedClients();
  void refreshZoneSystemOptions();
  bool renderClientVersionCombo(State &state);

  Services::ClientVersionRegistry *registry_ = nullptr;
  std::vector<ConfiguredClientOption> cached_clients_;
  std::vector<std::pair<std::string, std::string>> zone_system_options_;
  std::string name_buffer_{"Untitled"};
  bool size_touched_ = false;
};

} // namespace UI
} // namespace MapEditor
