#include "UI/Panels/NewMapPanel.h"
#include "Core/Config.h"
#include "Domain/FormatRules.h"
#include "Services/StoragePaths.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;

constexpr std::array<Domain::ServerFamily, 3> kServerFamilies = {
    Domain::ServerFamily::Tfs, Domain::ServerFamily::Canary,
    Domain::ServerFamily::Srv,
};

void applyResolvedFormat(NewMapPanel::State &state,
                         const MapFormatDefaults &defaults) {
  const auto prev_spawn_mode = state.format_profile.spawn_mode;
  const auto prev_spawn_codec = state.format_profile.spawn_codec_id;
  const auto prev_zone_system = state.format_profile.zone_system_id;
  state.format_profile = defaults.profile;
  if (state.lock_format_to_workspace) {
    state.format_profile.spawn_mode = prev_spawn_mode;
    state.format_profile.spawn_codec_id = prev_spawn_codec;
    state.format_profile.zone_system_id = prev_zone_system;
  }
  state.otbm_version = Domain::toRawOtbmVersion(state.format_profile.otbm_version);
  state.items_major = defaults.items_major;
  state.items_minor = defaults.items_minor;
}

[[nodiscard]] std::optional<Domain::ServerFamily>
recommendedFamilyForSelection(const Domain::ClientVersion *cv,
                              const Domain::ClientTemplate *tpl) noexcept {
  if (cv != nullptr) return Domain::inferServerFamily(cv->getDataSource());
  if (tpl != nullptr) return Domain::inferServerFamily(tpl->data_source);
  return std::nullopt;
}

[[nodiscard]] uint32_t
selectedClientVersionNumber(const Domain::ClientVersion *cv,
                            const Domain::ClientTemplate *tpl) noexcept {
  if (cv != nullptr) return cv->getVersion();
  if (tpl != nullptr) return tpl->version;
  return 0u;
}

} // namespace

void NewMapPanel::initialize(Services::ClientVersionRegistry *registry) {
  registry_ = registry;
  refreshCachedClients();
}
void NewMapPanel::reset() {
  size_touched_ = false;
  refreshCachedClients();
}

void NewMapPanel::refreshCachedClients() {
  cached_clients_.clear();
  if (!registry_) return;
  const auto data_root = Services::StoragePaths::getBundledDataDir();
  const uint32_t default_index = registry_->getDefaultVersion();
  for (const auto *cv : registry_->getAllVersions()) {
    if (!cv || !cv->isConfigured()) continue;
    cached_clients_.push_back(ConfiguredClientOption{
        .index = cv->getIndex(),
        .version = cv->getVersion(),
        .name = cv->getName(),
        .files_valid = cv->validateFiles(data_root),
        .is_default = cv->isDefault() || (default_index != 0 && cv->getIndex() == default_index),
    });
  }
  std::stable_sort(
      cached_clients_.begin(), cached_clients_.end(),
      [](const ConfiguredClientOption &a, const ConfiguredClientOption &b) {
        if (a.files_valid != b.files_valid) return a.files_valid > b.files_valid;
        if (a.is_default != b.is_default) return a.is_default > b.is_default;
        return a.index < b.index;
      });
}

const Domain::ClientVersion *
NewMapPanel::resolveSelectedClient(const State &state) const noexcept {
  return (registry_ && state.selected_client_index != 0u)
             ? registry_->getVersion(state.selected_client_index)
             : nullptr;
}

const Domain::ClientTemplate *
NewMapPanel::resolveSelectedTemplate(const State &state) const noexcept {
  if (!registry_ || state.selected_client_index != 0u) return nullptr;
  const auto &tpls = registry_->getTemplates();
  if (state.selected_template_index < 0 ||
      state.selected_template_index >= static_cast<int>(tpls.size())) {
    return nullptr;
  }
  return &tpls[static_cast<size_t>(state.selected_template_index)];
}

bool NewMapPanel::render(State &state) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  bool changed = false;
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float right_w = std::max(180.0f, avail.x * RIGHT_RATIO - spacing * 0.5f);
  const float left_w = std::max(260.0f, avail.x - right_w - spacing);

  const bool has_version =
      state.selected_client_index != 0 || state.selected_template_index >= 0;
  const Domain::ClientVersion *active_cv = resolveSelectedClient(state);
  const Domain::ClientTemplate *active_tpl = resolveSelectedTemplate(state);

  const bool name_glow = state.map_name.empty();
  const bool ver_glow = !state.map_name.empty() && !has_version;
  const bool size_glow = !state.map_name.empty() && has_version && !size_touched_;
  const float pulse = (std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f) + 1.0f) * 0.5f;
  const ImVec4 glow_base = SC::InfoText();
  const auto applyGlow = [&](bool cond) {
    if (cond) {
      ImGui::PushStyleColor(
          ImGuiCol_Border,
          ImVec4(glow_base.x, glow_base.y, glow_base.z, 0.35f + pulse * 0.45f));
    }
  };
  const auto popGlow = [](bool cond) { if (cond) ImGui::PopStyleColor(1); };
  const ImVec4 label = SC::MutedText();

  if (ImGui::BeginChild("##left", ImVec2(left_w, avail.y), ImGuiChildFlags_Borders)) {
    ImGui::TextColored(label, ICON_FA_FILE " Map Name");
    name_buffer_ = state.map_name;
    applyGlow(name_glow);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText("##mapname", &name_buffer_)) {
      state.map_name = name_buffer_;
      changed = true;
    }
    popGlow(name_glow);
    ImGui::Spacing();

    ImGui::TextColored(label, ICON_FA_CODE_BRANCH " Client Version");
    applyGlow(ver_glow);
    ImGui::BeginDisabled(state.map_name.empty());
    if (renderClientVersionCombo(state)) {
      active_cv = resolveSelectedClient(state);
      active_tpl = resolveSelectedTemplate(state);
      changed = true;
    }
    ImGui::EndDisabled();
    popGlow(ver_glow);
    ImGui::Spacing();

    ImGui::TextColored(label, ICON_FA_SERVER " Server Family");
    ImGui::BeginDisabled(!has_version);
    if (renderServerFamilyCombo(state, active_cv, active_tpl)) changed = true;
    ImGui::EndDisabled();
    ImGui::Spacing();

    renderSummaryBar(state, active_cv, active_tpl, has_version);
    ImGui::Spacing();

    applyGlow(size_glow);
    if (renderSizeRow(state, has_version)) changed = true;
    popGlow(size_glow);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    const MapFormatOptionsContext opts_ctx{
        .client_version = active_cv, .client_template = active_tpl,
        .detected_fluid_mapping = state.detected_fluid_mapping,
        .disabled = !has_version,
        .lock_workspace_intent = state.lock_format_to_workspace,
        .id_scope = "NewMapFormatOptions",
    };
    const bool has_overrides = has_version &&
        MapFormatOptionsWidget::hasCustomOverrides(
            state.format_profile, state.items_major, state.items_minor, opts_ctx);
    const char *adv_header = has_overrides
        ? ICON_FA_TRIANGLE_EXCLAMATION " Advanced Format Options###AdvancedFormatOptions"
        : "Advanced Format Options###AdvancedFormatOptions";
    if (ImGui::CollapsingHeader(adv_header, ImGuiTreeNodeFlags_None)) {
      ImGui::Spacing();
      if (format_options_widget_.render(state.format_profile, state.items_major,
                                        state.items_minor, opts_ctx)) {
        state.otbm_version = Domain::toRawOtbmVersion(state.format_profile.otbm_version);
        changed = true;
      }
    }
  }
  ImGui::EndChild();
  ImGui::SameLine();

  if (ImGui::BeginChild("##right", ImVec2(right_w, avail.y), ImGuiChildFlags_Borders)) {
    ImGui::TextColored(label, ICON_FA_FILE_LINES " Description");
    ImGui::Spacing();
    const float desc_h = std::max(80.0f, ImGui::GetContentRegionAvail().y - 1.0f);
    if (ImGui::InputTextMultiline("##desc", &state.description, ImVec2(-FLT_MIN, desc_h))) changed = true;
  }
  ImGui::EndChild();
  return changed;
}

bool NewMapPanel::renderServerFamilyCombo(State &state, const Domain::ClientVersion *cv,
                                          const Domain::ClientTemplate *tpl) {
  bool changed = false;
  const auto recommended = recommendedFamilyForSelection(cv, tpl);
  auto familyLabel = [&](Domain::ServerFamily fam) {
    std::string lbl(Domain::serverFamilyDisplayName(fam));
    if (recommended.has_value() && *recommended == fam) lbl += " (Recommended)";
    return lbl;
  };
  const std::string preview = familyLabel(state.format_profile.server_family);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##ServerFamily", preview.c_str())) {
    for (size_t i = 0; i < kServerFamilies.size(); ++i) {
      const auto fam = kServerFamilies[i];
      const bool selected = (state.format_profile.server_family == fam);
      const std::string item_lbl = familyLabel(fam);
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(item_lbl.c_str(), selected) && !selected) {
        applyServerFamily(state, fam, cv, tpl);
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(
      "Server engine family (TFS, Canary, or SRV). Selecting a client version auto-selects its recommended family.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  return changed;
}

void NewMapPanel::renderSummaryBar(const State &state, const Domain::ClientVersion *cv,
                                   const Domain::ClientTemplate *tpl, bool has_version) const {
  const MapFormatOptionsContext opts_ctx{
      .client_version = cv, .client_template = tpl,
      .detected_fluid_mapping = state.detected_fluid_mapping,
      .lock_workspace_intent = state.lock_format_to_workspace,
  };
  const bool has_overrides = has_version &&
      MapFormatOptionsWidget::hasCustomOverrides(
          state.format_profile, state.items_major, state.items_minor, opts_ctx);
  const ImVec4 accent = has_version ? (has_overrides ? SC::WARNING : SC::INFO) : SC::MUTED;

  ImGui::PushStyleColor(ImGuiCol_ChildBg, SC::BadgeBg(accent));
  ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(accent.x, accent.y, accent.z, 0.45f));
  if (ImGui::BeginChild("##FormatSummaryBar", ImVec2(-FLT_MIN, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    if (!has_version) {
      ImGui::TextColored(SC::BadgeMutedText(),
                         ICON_FA_CIRCLE_INFO " Select a client version to resolve default map format.");
    } else {
      const std::string line = MapFormatOptionsWidget::formatSummaryLine(
          state.format_profile, selectedClientVersionNumber(cv, tpl),
          state.items_major, state.items_minor);
      ImGui::TextColored(has_overrides ? SC::WarningText() : SC::InfoText(),
                         "%s", has_overrides ? ICON_FA_TRIANGLE_EXCLAMATION : ICON_FA_CIRCLE_INFO);
      ImGui::SameLine(0.0f, 6.0f);
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextUnformatted(line.data(), line.data() + line.size());
      ImGui::PopTextWrapPos();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleColor(2);
}

bool NewMapPanel::renderSizeRow(State &state, bool has_version) {
  bool changed = false;
  ImGui::BeginDisabled(!has_version);
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const float row_x = ImGui::GetCursorPosX();
    ImGui::TextColored(SC::MutedText(), "Map Size");
    ImGui::SameLine();
    ImGui::SetCursorPosX(row_x + 88.0f);
    ImGui::TextColored(SC::MutedText(), "Width (X)");
    ImGui::SameLine();
    ImGui::SetCursorPosX(row_x + 176.0f);
    ImGui::TextColored(SC::MutedText(), "Height (Y)");
  }

  static constexpr std::array<const char *, Config::UI::SIZE_PRESET_COUNT + 1>
      kSizeLabels = {"256", "512", "1024", "2048", "4096",
                     "8192", "16384", "32768", "65000", "Custom"};
  constexpr int preset_count = static_cast<int>(kSizeLabels.size());
  const char *preview = (state.size_preset_index >= 0 && state.size_preset_index < preset_count)
                            ? kSizeLabels[static_cast<size_t>(state.size_preset_index)]
                            : "Custom";

  ImGui::SetNextItemWidth(80.0f);
  if (ImGui::BeginCombo("##szpreset", preview)) {
    for (int i = 0; i < preset_count; ++i) {
      ImGui::PushID(i);
      if (ImGui::Selectable(kSizeLabels[static_cast<size_t>(i)], state.size_preset_index == i)) {
        state.size_preset_index = i;
        size_touched_ = true;
        if (i < Config::UI::SIZE_PRESET_COUNT) {
          state.map_width = state.map_height = Config::UI::SIZE_PRESETS[i];
          changed = true;
        }
      }
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  auto drawDim = [&](const char *id, uint16_t &dim) {
    ImGui::SameLine(0.0f, 8.0f);
    ImGui::SetNextItemWidth(80.0f);
    int val = dim;
    if (ImGui::InputInt(id, &val, 0, 0)) {
      dim = static_cast<uint16_t>(std::clamp(val, Config::Map::MIN_SIZE, Config::Map::MAX_SIZE));
      state.size_preset_index = -1;
      size_touched_ = changed = true;
    }
  };
  drawDim("##w", state.map_width);
  drawDim("##h", state.map_height);
  ImGui::EndDisabled();
  return changed;
}

bool NewMapPanel::renderClientVersionCombo(State &state) {
  if (!registry_) return false;
  bool changed = false;
  const auto &tpls = registry_->getTemplates();
  auto formatOption = [](const ConfiguredClientOption &opt) {
    const char *badge = opt.files_valid ? "Ready" : "Missing files";
    return opt.version > 0 ? std::format("{} ({}) [{}]", opt.name, opt.version, badge)
                           : std::format("{} [{}]", opt.name, badge);
  };

  std::string preview_str = "Select version...";
  if (state.selected_client_index != 0) {
    auto it = std::ranges::find(cached_clients_, state.selected_client_index,
                                &ConfiguredClientOption::index);
    if (it != cached_clients_.end()) {
      preview_str = formatOption(*it);
    } else if (const auto *cv = registry_->getVersion(state.selected_client_index)) {
      preview_str = cv->getVersion() > 0
                        ? std::format("{} ({})", cv->getName(), cv->getVersion())
                        : cv->getName();
    }
  } else if (state.selected_template_index >= 0 &&
             state.selected_template_index < static_cast<int>(tpls.size())) {
    const auto &tpl = tpls[static_cast<size_t>(state.selected_template_index)];
    preview_str = std::format("{} ({}) [Requires setup]", tpl.name, tpl.version);
  }

  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##ver", preview_str.c_str())) {
    if (!cached_clients_.empty()) {
      ImGui::TextColored(SC::MutedText(), "Configured Clients");
      ImGui::PushID("ConfiguredClients");
      for (const auto &opt : cached_clients_) {
        ImGui::PushID(static_cast<int>(opt.index));
        const std::string item_label = formatOption(opt);
        ImGui::PushStyleColor(ImGuiCol_Text, opt.files_valid ? SC::SuccessText() : SC::WarningText());
        if (ImGui::Selectable(item_label.c_str(), state.selected_client_index == opt.index)) {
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
      const std::string item_label = std::format("{} ({}) [Requires setup]", tpls[i].name, tpls[i].version);
      if (ImGui::Selectable(item_label.c_str(), state.selected_client_index == 0 &&
                                                    state.selected_template_index == static_cast<int>(i))) {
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
  return static_cast<uint32_t>(std::clamp(
      raw, static_cast<int>(Domain::kOtbmVersionMin), static_cast<int>(Domain::kOtbmVersionMax)));
}

void NewMapPanel::applyTemplate(State &state, int template_index, const Domain::ClientTemplate &tpl) {
  state.selected_client_index = 0;
  state.selected_template_index = template_index;
  applyResolvedFormat(state, MapFormatOptionsWidget::resolveDefaultsForTemplate(tpl, state.detected_fluid_mapping));
}

void NewMapPanel::applyClientVersion(State &state, const Domain::ClientVersion &cv) {
  state.selected_client_index = cv.getIndex();
  state.selected_template_index = 0;
  applyResolvedFormat(state, MapFormatOptionsWidget::resolveDefaultsForClient(cv, state.detected_fluid_mapping));
}

void NewMapPanel::applyServerFamily(State &state, Domain::ServerFamily family,
                                    const Domain::ClientVersion *cv, const Domain::ClientTemplate *tpl) {
  auto defaults = MapFormatOptionsWidget::resolveDefaults(family, cv, tpl, state.detected_fluid_mapping);
  defaults.profile.source = Domain::FormatDetectionSource::ExplicitUser;
  applyResolvedFormat(state, defaults);
}

std::string NewMapPanel::formatSummaryBar(
    const State &state, const Services::ClientVersionRegistry *registry) {
  uint32_t ver_num = 0u;
  if (registry != nullptr) {
    if (state.selected_client_index != 0u) {
      if (const auto *cv = registry->getVersion(state.selected_client_index)) ver_num = cv->getVersion();
    } else if (state.selected_template_index >= 0 &&
               state.selected_template_index < static_cast<int>(registry->getTemplates().size())) {
      ver_num = registry->getTemplates()[static_cast<size_t>(state.selected_template_index)].version;
    }
  }
  return MapFormatOptionsWidget::formatSummaryLine(
      state.format_profile, ver_num, state.items_major, state.items_minor);
}

} // namespace MapEditor::UI
