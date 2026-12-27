#pragma once
#include "Core/Config.h"
#include "Domain/FluidColorMap.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/OtbmVersion.h"
#include "Services/ClientVersionRegistry.h"
#include "UI/Widgets/MapFormatOptionsWidget.h"
#include <cstdint>
#include <optional>
#include <string>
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
    uint32_t otbm_version = Domain::toRawOtbmVersion(Domain::OtbmVersion::V3);
    uint32_t items_major = 3;
    uint32_t items_minor = 57;
    std::string description = "Made with Tibia Imgui Map Editor!";
    int size_preset_index = 6;
    Domain::MapFormatProfile format_profile;
    std::optional<Domain::FluidMapping> detected_fluid_mapping;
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
  static void applyServerFamily(State &state, Domain::ServerFamily family,
                                const Domain::ClientVersion *cv = nullptr,
                                const Domain::ClientTemplate *tpl = nullptr);

  [[nodiscard]] static std::string
  formatSummaryBar(const State &state,
                   const Services::ClientVersionRegistry *registry = nullptr);

private:
  void refreshCachedClients();
  [[nodiscard]] const Domain::ClientVersion *
  resolveSelectedClient(const State &state) const noexcept;
  [[nodiscard]] const Domain::ClientTemplate *
  resolveSelectedTemplate(const State &state) const noexcept;
  bool renderClientVersionCombo(State &state);
  bool renderServerFamilyCombo(State &state, const Domain::ClientVersion *cv,
                               const Domain::ClientTemplate *tpl);
  void renderSummaryBar(const State &state, const Domain::ClientVersion *cv,
                        const Domain::ClientTemplate *tpl,
                        bool has_version) const;
  bool renderSizeRow(State &state, bool has_version);

  Services::ClientVersionRegistry *registry_ = nullptr;
  std::vector<ConfiguredClientOption> cached_clients_;
  MapFormatOptionsWidget format_options_widget_;
  std::string name_buffer_{"Untitled"};
  bool size_touched_ = false;
};

} // namespace UI
} // namespace MapEditor
