#include "UI/Panels/NewMapPanel.h"
#include "Core/Config.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

namespace MapEditor {
namespace UI {

namespace SC = SemanticColors;

void NewMapPanel::initialize(Services::ClientVersionRegistry *registry) {
  registry_ = registry;
  refreshCachedClients();
  refreshZoneSystemOptions();
}

void NewMapPanel::reset() {
  size_touched_ = false;
  refreshCachedClients();
  if (zone_system_options_.empty()) {
    refreshZoneSystemOptions();
  }
}

void NewMapPanel::refreshZoneSystemOptions() {
  zone_system_options_.clear();
  const auto reg = ZonePanelRegistry::createDefault();
  for (const auto &view : reg.all()) {
    if (view && !view->systemId().empty()) {
      zone_system_options_.emplace_back(std::string(view->systemId()),
                                        std::string(view->displayName()));
    }
  }
}

void NewMapPanel::refreshCachedClients() {
  cached_clients_.clear();
  if (!registry_) {
    return;
  }

  const auto data_root = Services::StoragePaths::getBundledDataDir();
  const uint32_t default_index = registry_->getDefaultVersion();

  for (const auto *cv : registry_->getAllVersions()) {
    if (!cv || !cv->isConfigured()) {
      continue;
    }
    ConfiguredClientOption opt;
    opt.index = cv->getIndex();
    opt.version = cv->getVersion();
    opt.name = cv->getName();
    opt.files_valid = cv->validateFiles(data_root);
    opt.is_default =
        cv->isDefault() || (default_index != 0 && cv->getIndex() == default_index);
    cached_clients_.push_back(std::move(opt));
  }

  std::stable_sort(cached_clients_.begin(), cached_clients_.end(),
                   [](const ConfiguredClientOption &a,
                      const ConfiguredClientOption &b) {
                     if (a.files_valid != b.files_valid) {
                       return a.files_valid > b.files_valid;
                     }
                     if (a.is_default != b.is_default) {
                       return a.is_default > b.is_default;
                     }
                     return a.index < b.index;
                   });
}

bool NewMapPanel::render(State &state) {
  bool changed = false;
  auto avail = ImGui::GetContentRegionAvail();

  // Column widths: 3/5 left, 2/5 right
  float right_w = avail.x * RIGHT_RATIO - ImGui::GetStyle().ItemSpacing.x * 0.5f;
  float left_w = avail.x - right_w - ImGui::GetStyle().ItemSpacing.x;

  // === GUIDED GLOW STATE ===
  const bool has_version =
      state.selected_client_index != 0 || state.selected_template_index >= 0;
  bool name_glow = state.map_name.empty();
  bool ver_glow = !state.map_name.empty() && !has_version;
  bool size_glow = !state.map_name.empty() && has_version && !size_touched_;
  float pulse = (sinf(static_cast<float>(ImGui::GetTime()) * 3.0f) + 1.0f) * 0.5f;

  const ImVec4 glow_base = SC::InfoText();
  auto applyGlow = [&](bool cond) {
    if (cond) {
      ImGui::PushStyleColor(
          ImGuiCol_Border,
          ImVec4(glow_base.x, glow_base.y, glow_base.z, 0.35f + pulse * 0.45f));
    }
  };
  auto popGlow = [](bool cond) {
    if (cond)
      ImGui::PopStyleColor(1);
  };

  const ImVec4 label = SC::MutedText();

  // =========================================================
  //  LEFT COLUMN
  // =========================================================
  float content_h = avail.y;
  ImGui::BeginChild("##left", ImVec2(left_w, content_h), ImGuiChildFlags_Borders);

  // ---- Map Name ----
  ImGui::TextColored(label, ICON_FA_FILE " Map Name");
  name_buffer_ = state.map_name;
  applyGlow(name_glow);
  ImGui::SetNextItemWidth(-1);
  if (ImGui::InputText("##mapname", &name_buffer_)) {
    state.map_name = name_buffer_;
    changed = true;
  }
  popGlow(name_glow);
  ImGui::Spacing();

  // ---- Client Version ----
  ImGui::TextColored(label, ICON_FA_CODE_BRANCH " Client Version");
  applyGlow(ver_glow);
  ImGui::BeginDisabled(state.map_name.empty());
  if (renderClientVersionCombo(state))
    changed = true;
  ImGui::EndDisabled();
  popGlow(ver_glow);
  ImGui::Spacing();

  // ---- Version Details (always visible) ----
  ImGui::Spacing();
  ImGui::BeginDisabled(!has_version);

  float fw = 60.0f;
  // Labels
  ImGui::TextColored(label, "OTBM");
  ImGui::SameLine(72);
  ImGui::TextColored(label, "Major");
  ImGui::SameLine(144);
  ImGui::TextColored(label, "Minor");
  // Inputs
  ImGui::SetNextItemWidth(fw);
  int ov = static_cast<int>(state.otbm_version);
  if (ImGui::InputInt("##otbm", &ov, 0, 0)) {
    state.otbm_version = clampOtbmVersion(ov);
    state.format_profile.otbm_version =
        Domain::otbmVersionFromRaw(state.otbm_version);
    changed = true;
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("OTBM %u (raw %u; valid range 0-4 = OTBM 1-5)",
                      state.otbm_version + 1, state.otbm_version);
  }
  ImGui::SameLine(0, 7);
  ImGui::SetNextItemWidth(fw);
  int ma = static_cast<int>(state.items_major);
  if (ImGui::InputInt("##major", &ma, 0, 0)) {
    state.items_major = static_cast<uint32_t>(std::max(0, ma));
    changed = true;
  }
  ImGui::SameLine(0, 7);
  ImGui::SetNextItemWidth(fw);
  int mi = static_cast<int>(state.items_minor);
  if (ImGui::InputInt("##minor", &mi, 0, 0)) {
    state.items_minor = static_cast<uint32_t>(std::max(0, mi));
    changed = true;
  }

  ImGui::EndDisabled();

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // ---- Mapping Format Profile (Spawn Format + Zone System) ----
  ImGui::BeginDisabled(!has_version || state.lock_format_to_workspace);
  const float format_w = std::max(120.0f, (ImGui::GetContentRegionAvail().x - 8.0f) * 0.5f);
  ImGui::TextColored(label, "Spawn Format");
  ImGui::SameLine(format_w + 16.0f);
  ImGui::TextColored(label, "Zone System");

  const char *spawn_preview =
      state.format_profile.usesSplitSpawns() ? "Split (-monster.xml + -npc.xml)"
                                             : "Unified (-spawn.xml)";
  ImGui::SetNextItemWidth(format_w);
  if (ImGui::BeginCombo("##spawnfmt", spawn_preview)) {
    if (ImGui::Selectable("Unified (-spawn.xml)",
                          !state.format_profile.usesSplitSpawns())) {
      state.format_profile.spawn_mode = Domain::SpawnStorageMode::Unified;
      changed = true;
    }
    if (ImGui::Selectable("Split (-monster.xml + -npc.xml)",
                          state.format_profile.usesSplitSpawns())) {
      state.format_profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      changed = true;
    }
    ImGui::EndCombo();
  }
  if (state.lock_format_to_workspace &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Inherited from active workspace. Close all maps to change mapping intent.");
  }

  ImGui::SameLine(0, 8);
  if (zone_system_options_.empty()) {
    refreshZoneSystemOptions();
  }
  const std::string &zid = state.format_profile.zone_system_id;
  const char *zone_preview = "None";
  if (!zid.empty()) {
    zone_preview = zid.c_str();
    for (const auto &[opt_id, opt_label] : zone_system_options_) {
      if (opt_id == zid) {
        zone_preview = opt_label.c_str();
        break;
      }
    }
  }
  ImGui::SetNextItemWidth(format_w);
  if (ImGui::BeginCombo("##zonesys", zone_preview)) {
    if (ImGui::Selectable("None", zid.empty())) {
      state.format_profile.zone_system_id.clear();
      changed = true;
    }
    for (size_t i = 0; i < zone_system_options_.size(); ++i) {
      const auto &[opt_id, opt_label] = zone_system_options_[i];
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(opt_label.c_str(), zid == opt_id)) {
        state.format_profile.zone_system_id = opt_id;
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  if (state.lock_format_to_workspace &&
      ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    ImGui::SetTooltip("Inherited from active workspace. Close all maps to change mapping intent.");
  }
  ImGui::EndDisabled();

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  // ---- Size (labels above, inputs in one row) ----
  applyGlow(size_glow);
  ImGui::BeginDisabled(!has_version);
  // Labels
  ImGui::TextColored(label, "Size");
  ImGui::SameLine(90);
  ImGui::TextColored(label, "X");
  ImGui::SameLine(175);
  ImGui::TextColored(label, "Y");

  // Inputs
  static const char *sz[] = {"256",  "512",   "1024",  "2048",  "4096",
                             "8192", "16384", "32768", "65000", "Custom"};
  static_assert(std::size(sz) == Config::UI::SIZE_PRESET_COUNT + 1,
                "sz[] must match SIZE_PRESET_COUNT + 1");
  constexpr int preset_count = Config::UI::SIZE_PRESET_COUNT + 1;
  const char *preview =
      (state.size_preset_index >= 0 && state.size_preset_index < preset_count)
          ? sz[state.size_preset_index]
          : "Custom";
  ImGui::SetNextItemWidth(80);
  if (ImGui::BeginCombo("##szpreset", preview)) {
    for (int i = 0; i < preset_count; ++i) {
      ImGui::PushID(i);
      if (ImGui::Selectable(sz[i], state.size_preset_index == i)) {
        state.size_preset_index = i;
        size_touched_ = true;
        if (i < Config::UI::SIZE_PRESET_COUNT) {
          state.map_width = Config::UI::SIZE_PRESETS[i];
          state.map_height = Config::UI::SIZE_PRESETS[i];
          changed = true;
        }
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  ImGui::SameLine(0, 8);
  ImGui::SetNextItemWidth(80);
  int w = state.map_width;
  if (ImGui::InputInt("##w", &w, 0, 0)) {
    state.map_width = static_cast<uint16_t>(
        std::clamp(w, Config::Map::MIN_SIZE, Config::Map::MAX_SIZE));
    state.size_preset_index = -1;
    size_touched_ = changed = true;
  }

  ImGui::SameLine(0, 8);
  ImGui::SetNextItemWidth(80);
  int h = state.map_height;
  if (ImGui::InputInt("##h", &h, 0, 0)) {
    state.map_height = static_cast<uint16_t>(
        std::clamp(h, Config::Map::MIN_SIZE, Config::Map::MAX_SIZE));
    state.size_preset_index = -1;
    size_touched_ = changed = true;
  }
  ImGui::EndDisabled();
  popGlow(size_glow);

  ImGui::EndChild();

  ImGui::SameLine();

  // =========================================================
  //  RIGHT COLUMN - Description (compact, ~3 lines)
  // =========================================================
  ImGui::BeginChild("##right", ImVec2(right_w, content_h), ImGuiChildFlags_Borders);
  ImGui::TextColored(label, ICON_FA_FILE_LINES " Description");
  ImGui::Spacing();
  if (ImGui::InputTextMultiline("##desc", &state.description,
                                ImVec2(-1, ImGui::GetContentRegionAvail().y - 1),
                                ImGuiInputTextFlags_None))
    changed = true;
  ImGui::EndChild();

  return changed;
}

bool NewMapPanel::renderClientVersionCombo(State &state) {
  if (!registry_)
    return false;

  bool changed = false;
  const auto &tpls = registry_->getTemplates();

  std::string preview_str = "Select version...";
  if (state.selected_client_index != 0) {
    auto it = std::find_if(cached_clients_.begin(), cached_clients_.end(),
                           [&](const ConfiguredClientOption &opt) {
                             return opt.index == state.selected_client_index;
                           });
    if (it != cached_clients_.end()) {
      const char *badge = it->files_valid ? "Ready" : "Missing files";
      preview_str = it->version > 0
                        ? std::format("{} ({}) [{}]", it->name, it->version, badge)
                        : std::format("{} [{}]", it->name, badge);
    } else if (const auto *cv = registry_->getVersion(state.selected_client_index)) {
      preview_str = cv->getVersion() > 0
                        ? std::format("{} ({})", cv->getName(), cv->getVersion())
                        : cv->getName();
    }
  } else if (state.selected_template_index >= 0 &&
             state.selected_template_index < static_cast<int>(tpls.size())) {
    const auto &tpl = tpls[state.selected_template_index];
    preview_str = std::format("{} ({}) [Requires setup]", tpl.name, tpl.version);
  }

  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##ver", preview_str.c_str())) {
    if (!cached_clients_.empty()) {
      ImGui::TextColored(SC::MutedText(), "Configured Clients");
      ImGui::PushID("ConfiguredClients");
      for (const auto &opt : cached_clients_) {
        ImGui::PushID(static_cast<int>(opt.index));
        const char *badge = opt.files_valid ? "Ready" : "Missing files";
        const std::string item_label =
            opt.version > 0
                ? std::format("{} ({}) [{}]", opt.name, opt.version, badge)
                : std::format("{} [{}]", opt.name, badge);
        const bool selected = (state.selected_client_index == opt.index);
        ImGui::PushStyleColor(
            ImGuiCol_Text,
            opt.files_valid ? SC::SuccessText() : SC::WarningText());
        if (ImGui::Selectable(item_label.c_str(), selected)) {
          if (const auto *cv = registry_->getVersion(opt.index)) {
            applyClientVersion(state, *cv);
            changed = true;
          }
        }
        ImGui::PopStyleColor();
        ImGui::PopID();
      }
      ImGui::PopID();
      ImGui::Separator();
    }

    ImGui::TextColored(SC::MutedText(), "Templates");
    ImGui::PushID("Templates");
    for (size_t i = 0; i < tpls.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const std::string item_label =
          std::format("{} ({}) [Requires setup]", tpls[i].name, tpls[i].version);
      const bool selected = (state.selected_client_index == 0) &&
                            (state.selected_template_index == static_cast<int>(i));
      if (ImGui::Selectable(item_label.c_str(), selected)) {
        applyTemplate(state, static_cast<int>(i), tpls[i]);
        changed = true;
      }
      ImGui::PopID();
    }
    ImGui::PopID();
    ImGui::EndCombo();
  }
  return changed;
}

uint32_t NewMapPanel::clampOtbmVersion(int raw) {
  return static_cast<uint32_t>(
      std::clamp(raw, static_cast<int>(Domain::kOtbmVersionMin),
                 static_cast<int>(Domain::kOtbmVersionMax)));
}

void NewMapPanel::applyTemplate(State &state, int template_index,
                                const Domain::ClientTemplate &tpl) {
  state.selected_client_index = 0;
  state.selected_template_index = template_index;
  const uint32_t raw_otbm =
      tpl.otbm_versions.empty()
          ? 2u
          : *std::max_element(tpl.otbm_versions.begin(), tpl.otbm_versions.end());
  state.otbm_version = clampOtbmVersion(static_cast<int>(raw_otbm));
  state.items_major = tpl.otb_major;
  state.items_minor = tpl.otb_id;
  if (!state.lock_format_to_workspace) {
    state.format_profile.otbm_version =
        Domain::otbmVersionFromRaw(state.otbm_version);
    if (tpl.data_source == Domain::ItemDataSource::Protobuf) {
      state.format_profile.server_family = Domain::ServerFamily::Canary;
      state.format_profile.use_attribute_map = true;
      state.format_profile.fluid_mapping = Domain::FluidMapping::Canary;
      state.format_profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      state.format_profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit);
      state.format_profile.zone_system_id = std::string(Domain::ZoneSystems::kCanary);
    } else {
      state.format_profile.server_family =
          (tpl.data_source == Domain::ItemDataSource::SRV)
              ? Domain::ServerFamily::Srv
              : Domain::ServerFamily::Tfs;
      state.format_profile.use_attribute_map = false;
      state.format_profile.fluid_mapping =
          (tpl.data_source == Domain::ItemDataSource::SRV)
              ? Domain::FluidMapping::Srv
              : Domain::FluidMapping::Tfs;
      state.format_profile.spawn_mode = Domain::SpawnStorageMode::Unified;
      state.format_profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
      state.format_profile.zone_system_id.clear();
    }
  }
}

void NewMapPanel::applyClientVersion(State &state,
                                     const Domain::ClientVersion &cv) {
  state.selected_client_index = cv.getIndex();
  // Set non-negative sentinel so NewMapDialog's can_create check stays valid
  state.selected_template_index = 0;
  const auto &supported = cv.getMapVersionsSupported();
  const uint32_t raw_otbm =
      supported.empty()
          ? cv.getOtbmVersion()
          : *std::max_element(supported.begin(), supported.end());
  state.otbm_version = clampOtbmVersion(static_cast<int>(raw_otbm));
  state.items_major = cv.getOtbMajor();
  state.items_minor = cv.getOtbVersion();
  if (!state.lock_format_to_workspace) {
    state.format_profile.otbm_version =
        Domain::otbmVersionFromRaw(state.otbm_version);
    if (cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
      state.format_profile.server_family = Domain::ServerFamily::Canary;
      state.format_profile.use_attribute_map = true;
      state.format_profile.fluid_mapping = Domain::FluidMapping::Canary;
      state.format_profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      state.format_profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit);
      state.format_profile.zone_system_id = std::string(Domain::ZoneSystems::kCanary);
    } else {
      state.format_profile.server_family =
          (cv.getDataSource() == Domain::ItemDataSource::SRV)
              ? Domain::ServerFamily::Srv
              : Domain::ServerFamily::Tfs;
      state.format_profile.use_attribute_map = false;
      state.format_profile.fluid_mapping =
          (cv.getDataSource() == Domain::ItemDataSource::SRV)
              ? Domain::FluidMapping::Srv
              : Domain::FluidMapping::Tfs;
      state.format_profile.spawn_mode = Domain::SpawnStorageMode::Unified;
      state.format_profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
      state.format_profile.zone_system_id.clear();
    }
  }
}

} // namespace UI
} // namespace MapEditor
