#include "UI/Panels/MapPropertiesPanel.h"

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
#include <span>
#include <string>
#include <string_view>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;

constexpr std::array<Domain::ServerFamily, 3> kServerFamilies = {
    Domain::ServerFamily::Tfs, Domain::ServerFamily::Canary,
    Domain::ServerFamily::Srv,
};

void renderSectionDivider() {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
}

void renderWrappedLine(std::string_view text) {
  ImGui::PushTextWrapPos(0.0f);
  ImGui::TextUnformatted(text.data(), text.data() + text.size());
  ImGui::PopTextWrapPos();
}

void renderInlineCaption(const char *icon, const ImVec4 &color,
                         std::string_view message) {
  if (message.empty()) return;
  Typography::ScopedFont small_font(Typography::Role::Small);
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  if (icon && icon[0] != '\0') {
    const std::string line = std::format("{} {}", icon, message);
    renderWrappedLine(line);
  } else {
    renderWrappedLine(message);
  }
  ImGui::PopStyleColor();
}

void renderColumnPairLabels(const char *left_lbl, const char *right_lbl,
                            float offset_x, const ImVec4 &col) {
  const float x0 = ImGui::GetCursorPosX();
  Typography::ScopedFont small_font(Typography::Role::Small);
  ImGui::TextColored(col, "%s", left_lbl);
  ImGui::SameLine();
  ImGui::SetCursorPosX(x0 + offset_x);
  ImGui::TextColored(col, "%s", right_lbl);
}

template <typename BodyFn>
void renderTintedCard(const char *id, const ImVec4 &accent, BodyFn &&body) {
  ImGui::PushStyleColor(ImGuiCol_ChildBg, SC::BadgeBg(accent));
  ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(accent.x, accent.y, accent.z, 0.48f));
  if (ImGui::BeginChild(id, ImVec2(-FLT_MIN, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    body();
  }
  ImGui::EndChild();
  ImGui::PopStyleColor(2);
}

void renderMetadataSection(const Services::Properties::MapMetadataSummary &meta,
                           const ImVec4 &label_col) {
  std::string map_name = meta.map_name;
  std::string client_ver = meta.client_version_name;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float half_w =
      std::max(100.0f, std::floor((ImGui::GetContentRegionAvail().x - sp) * 0.5f));
  constexpr float kDimW = 86.0f;

  ImGui::TextColored(label_col, ICON_FA_FILE " Map Metadata");
  ImGui::BeginDisabled();
  renderColumnPairLabels("Map Name", "Client Version", half_w + sp, label_col);
  ImGui::SetNextItemWidth(half_w);
  ImGui::InputText("##mapname", &map_name, ImGuiInputTextFlags_ReadOnly);
  ImGui::SameLine(0.0f, sp);
  ImGui::SetNextItemWidth(-FLT_MIN);
  ImGui::InputText("##clientver", &client_ver, ImGuiInputTextFlags_ReadOnly);

  renderColumnPairLabels("Width (X)", "Height (Y)", kDimW + sp, label_col);
  int map_w = static_cast<int>(meta.map_width), map_h = static_cast<int>(meta.map_height);
  ImGui::SetNextItemWidth(kDimW);
  ImGui::InputInt("##w", &map_w, 0, 0, ImGuiInputTextFlags_ReadOnly);
  ImGui::SameLine(0.0f, sp);
  ImGui::SetNextItemWidth(kDimW);
  ImGui::InputInt("##h", &map_h, 0, 0, ImGuiInputTextFlags_ReadOnly);
  ImGui::EndDisabled();
}

bool renderServerFamilyAndToggles(
    Services::Properties::MapPropertyEdit &edit,
    const Domain::EffectiveFormatRules &rules,
    const MapPropertiesPanel::RenderOptions &options,
    const MapFormatOptionsContext &opts_ctx, const ImVec4 &label_col) {
  bool changed = false;
  const std::optional<Domain::ServerFamily> recommended =
      options.client_version
          ? std::optional<Domain::ServerFamily>(
                Domain::inferServerFamily(options.client_version->getDataSource()))
          : std::nullopt;
  auto familyLabel = [&](Domain::ServerFamily fam) {
    std::string lbl(Domain::serverFamilyDisplayName(fam));
    if (recommended.has_value() && *recommended == fam) lbl += " (Recommended)";
    return lbl;
  };

  ImGui::TextColored(label_col, ICON_FA_SERVER " Server Family");
  const std::string preview = familyLabel(edit.server_family);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##ServerFamily", preview.c_str())) {
    for (size_t i = 0; i < kServerFamilies.size(); ++i) {
      const auto fam = kServerFamilies[i];
      const bool selected = (edit.server_family == fam);
      const std::string item_lbl = familyLabel(fam);
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(item_lbl.c_str(), selected) && !selected) {
        MapPropertiesPanel::applyServerFamilySelection(edit, fam, options);
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(
      "Target server engine family (TFS, Canary, or SRV). Switching ID space requires Save Converted Copy.",
      ImGuiHoveredFlags_AllowWhenDisabled);

  const auto cur_profile = MapPropertiesPanel::buildProfileFromEdit(edit);
  const bool has_overrides = MapFormatOptionsWidget::hasCustomOverrides(
      cur_profile, edit.items_major, edit.items_minor, opts_ctx);
  const uint32_t cv_num = options.client_version ? options.client_version->getVersion() : 0u;
  const std::string summary = MapFormatOptionsWidget::formatSummaryLine(
      cur_profile, cv_num, edit.items_major, edit.items_minor);

  ImGui::Spacing();
  renderTintedCard("##MapPropsSummaryBar", has_overrides ? SC::WARNING : SC::INFO, [&] {
    ImGui::TextColored(has_overrides ? SC::WarningText() : SC::InfoText(), "%s",
                       has_overrides ? ICON_FA_TRIANGLE_EXCLAMATION : ICON_FA_CIRCLE_INFO);
    ImGui::SameLine(0.0f, 6.0f);
    renderWrappedLine(summary);
  });
  ImGui::Spacing();

  if (ImGui::Checkbox("GZIP Compression##MapPropsGzip", &edit.compress_gzip)) changed = true;
  Utils::SetTooltipOnHover(
      edit.server_family == Domain::ServerFamily::Canary
          ? "Save OTBM with GZIP compression (requires server GZIP support, e.g. Crystal toggleCompressedMap = true)."
          : "TFS/SRV servers do not support GZIP-compressed OTBM maps.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  if (edit.compress_gzip) {
    if (rules.supports_gzip_warning_on_tfs) {
      renderInlineCaption(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                          std::format("{} does not support GZIP-compressed OTBM maps.",
                                      Domain::serverFamilyDisplayName(edit.server_family)));
    } else {
      renderInlineCaption(ICON_FA_CIRCLE_INFO, SC::InfoText(),
                          "Requires server GZIP support (e.g. Crystal toggleCompressedMap = true).");
    }
  }

  if (edit.server_family == Domain::ServerFamily::Canary) {
    if (ImGui::Checkbox("AttributeMap (128)##MapPropsAttrMap", &edit.use_attribute_map)) changed = true;
    Utils::SetTooltipOnHover(
        "Enabled: Full Canary mode (podiums, desc, tiers & custom attrs in attr 128). "
        "Disabled: Strict 9-attribute mode compatible with Crystal.",
        ImGuiHoveredFlags_AllowWhenDisabled);
    renderInlineCaption(
        nullptr, SC::MutedText(),
        edit.use_attribute_map
            ? "Full Canary mode (podiums, desc, tiers & custom attrs in attr 128)."
            : "Strict 9-attr mode (Crystal compatible; omits attr 128 data on save).");
  }
  return changed;
}

bool renderSidecarSection(Services::Properties::MapPropertyEdit &edit,
                          const MapPropertiesPanel::SidecarAvailability &avail,
                          const Domain::EffectiveFormatRules &rules,
                          const ImVec4 &label_col) {
  struct SidecarRow {
    const char *label, *id;
    std::string *value;
    bool enabled;
    const char *active_tip, *disabled_tip;
  };
  const std::array<SidecarRow, 6> rows{{
      {"House File:", "##housefile", &edit.house_file, avail.house_enabled,
       "External XML file for house data (e.g. map-house.xml).",
       "House sidecar unavailable for this format."},
      {"Spawn File:", "##spawnfile", &edit.spawn_file, avail.spawn_enabled,
       "External XML file for Unified spawns (e.g. map-spawn.xml).",
       "Inactive in Split spawn mode (uses Monster and NPC files)."},
      {"Monster File:", "##monsterfile", &edit.monster_file, avail.monster_enabled,
       "External XML file for Split monster spawns (e.g. map-monster.xml).",
       "Inactive in Unified spawn mode (uses Spawn File)."},
      {"NPC File:", "##npcfile", &edit.npc_file, avail.npc_enabled,
       "External XML file for Split NPC spawns (OTBM attr 23, e.g. map-npc.xml).",
       !rules.allow_ext_spawn_npc_23
           ? "Disabled: Target server family rejects OTBM attr 23 (-npc.xml)."
           : "Inactive in Unified spawn mode (uses Spawn File)."},
      {"Zone File:", "##zonefile", &edit.zone_file, avail.zone_enabled,
       "External XML file for Canary zones (OTBM attr 24, e.g. map-zones.xml).",
       edit.zone_system_id == Domain::ZoneSystems::kTfs
           ? "Disabled: TFS Zones are stored inline via tile flag 0x0040 (no -zones.xml)."
           : "Disabled: Requires Canary server family with Canary Zones enabled."},
      {"Waypoint File:", "##waypointfile", &edit.waypoint_file, avail.waypoint_enabled,
       "External XML file for waypoints (e.g. map-waypoint.xml).",
       "Waypoint sidecar unavailable for this format."},
  }};

  ImGui::TextColored(label_col, ICON_FA_LINK " External Files");
  float max_w = 0.0f;
  for (const auto &r : rows) max_w = std::max(max_w, ImGui::CalcTextSize(r.label).x);
  const float label_w =
      std::max(104.0f, std::ceil(max_w + ImGui::GetStyle().ItemSpacing.x));

  bool changed = false;
  for (const auto &r : rows) {
    ImGui::BeginDisabled(!r.enabled);
    const float row_x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(r.label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), row_x + label_w));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputText(r.id, r.value)) changed = true;
    ImGui::EndDisabled();
    Utils::SetTooltipOnHover(r.enabled ? r.active_tip : r.disabled_tip,
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }
  return changed;
}

void renderImpactBlock(const char *id, const char *icon, const char *title,
                       const ImVec4 &accent, const ImVec4 &text_col,
                       std::span<const Services::FormatChangeImpact> impacts,
                       const char *footer_note = nullptr) {
  if (impacts.empty()) return;
  renderTintedCard(id, accent, [&] {
    ImGui::TextColored(text_col, "%s %s (%zu)", icon, title, impacts.size());
    ImGui::Spacing();
    for (size_t i = 0; i < impacts.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      ImGui::TextColored(text_col, "-");
      ImGui::SameLine(0.0f, 5.0f);
      renderWrappedLine(impacts[i].message);
      ImGui::PopID();
    }
    if (footer_note && footer_note[0] != '\0') {
      ImGui::Spacing();
      ImGui::PushStyleColor(ImGuiCol_Text, text_col);
      renderWrappedLine(footer_note);
      ImGui::PopStyleColor();
    }
  });
  ImGui::Spacing();
}

bool renderPreflightSection(const Services::FormatChangeAnalysis *analysis,
                            bool *remap_fluid_subtypes, const ImVec4 &label_col) {
  bool changed = false;
  ImGui::TextColored(label_col, ICON_FA_SHIELD_HALVED " Compatibility Pre-flight");
  ImGui::Spacing();
  if (ImGui::BeginChild("##MapPropsPreflight", ImVec2(-FLT_MIN, -FLT_MIN), ImGuiChildFlags_Borders)) {
    if (!analysis) {
      renderInlineCaption(nullptr, SC::MutedText(), "Pre-flight compatibility analysis unavailable.");
    } else if (!analysis->hasAnyImpact()) {
      renderInlineCaption(ICON_FA_CIRCLE_CHECK, SC::SuccessText(),
                          "No format compatibility issues or pending transitions.");
    } else {
      renderImpactBlock("##PreflightAuto", ICON_FA_CIRCLE_INFO, "Auto-Adapted (Info)",
                        SC::INFO, SC::InfoText(), analysis->auto_adapted);
      if (analysis->fluid_mapping_changed && analysis->fluid_item_count > 0u &&
          remap_fluid_subtypes != nullptr) {
        const std::string lbl = std::format("Remap fluid subtypes on {} item(s)##RemapFluidSubtypes",
                                            analysis->fluid_item_count);
        if (ImGui::Checkbox(lbl.c_str(), remap_fluid_subtypes)) changed = true;
        Utils::SetTooltipOnHover("Translate placed fluid container and splash subtypes to the target fluid dialect (undoable).");
        ImGui::Spacing();
      }
      renderImpactBlock("##PreflightLossy", ICON_FA_TRIANGLE_EXCLAMATION, "Omitted / Lossy on Save (Warning)",
                        SC::WARNING, SC::WarningText(), analysis->lossy_on_save);
      renderImpactBlock("##PreflightBlocked", ICON_FA_CIRCLE_XMARK, "Requires Save Converted Copy (Error)",
                        SC::DANGER, SC::DangerText(), analysis->requires_converted_copy,
                        "In-place Apply/Save is blocked. Use Save Converted Copy... below.");
    }
  }
  ImGui::EndChild();
  return changed;
}

} // namespace

Domain::MapFormatProfile MapPropertiesPanel::buildProfileFromEdit(
    const Services::Properties::MapPropertyEdit &e) {
  return {.server_family = e.server_family,
          .source = Domain::FormatDetectionSource::ExplicitUser,
          .container_format = Domain::MapContainerFormat::Otbm,
          .otbm_version = e.otbm_version, .compress_gzip = e.compress_gzip,
          .use_attribute_map = e.use_attribute_map, .spawn_mode = e.spawn_mode,
          .spawn_codec_id = e.spawn_codec_id, .zone_system_id = e.zone_system_id,
          .fluid_mapping = e.fluid_mapping};
}

void MapPropertiesPanel::applyProfileToEdit(
    Services::Properties::MapPropertyEdit &e, const Domain::MapFormatProfile &p,
    uint32_t items_major, uint32_t items_minor) {
  e.server_family = p.server_family;
  e.otbm_version = p.otbm_version;
  e.compress_gzip = p.compress_gzip;
  e.use_attribute_map = p.use_attribute_map;
  e.spawn_mode = p.spawn_mode;
  e.spawn_codec_id = p.spawn_codec_id;
  e.zone_system_id = p.zone_system_id;
  e.fluid_mapping = p.fluid_mapping;
  e.items_major = items_major;
  e.items_minor = items_minor;
}

void MapPropertiesPanel::applyServerFamilySelection(
    Services::Properties::MapPropertyEdit &edit, Domain::ServerFamily family,
    const RenderOptions &options) {
  const auto defaults = MapFormatOptionsWidget::resolveDefaults(
      family, options.client_version, nullptr, options.detected_fluid_mapping);
  Domain::MapFormatProfile next = defaults.profile;
  next.source = Domain::FormatDetectionSource::ExplicitUser;
  if (options.lock_workspace_intent) {
    next.spawn_mode = edit.spawn_mode;
    next.spawn_codec_id = edit.spawn_codec_id;
    next.zone_system_id = edit.zone_system_id;
  }
  applyProfileToEdit(edit, next, defaults.items_major, defaults.items_minor);
}

[[nodiscard]] Domain::EffectiveFormatRules resolvePanelRules(
    const Domain::MapFormatProfile &p, const Domain::ClientVersion *cv,
    uint32_t major, uint32_t minor) noexcept {
  const Domain::ClientVersion *matched =
      (cv && Domain::inferServerFamily(cv->getDataSource()) == p.server_family)
          ? cv
          : nullptr;
  return Domain::resolveFormatRules(p, matched, major, minor);
}

MapPropertiesPanel::SidecarAvailability
MapPropertiesPanel::computeSidecarAvailability(
    const Services::Properties::MapPropertyEdit &edit,
    const Domain::ClientVersion *client_version) noexcept {
  const auto profile = buildProfileFromEdit(edit);
  const auto rules =
      resolvePanelRules(profile, client_version, edit.items_major, edit.items_minor);
  const bool split = profile.usesSplitSpawns();
  return {.house_enabled = true,
          .spawn_enabled = !split,
          .monster_enabled = split,
          .npc_enabled = split && rules.allow_ext_spawn_npc_23,
          .zone_enabled = (profile.zone_system_id == Domain::ZoneSystems::kCanary) &&
                          rules.allow_ext_zone_file_24,
          .waypoint_enabled = true};
}

MapPropertiesPanel::RenderResult MapPropertiesPanel::render(
    Services::Properties::MapPropertyEdit &edit,
    const Services::Properties::MapMetadataSummary &metadata,
    const RenderOptions &options) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  RenderResult res{};
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float right_w = std::max(220.0f, avail.x * RIGHT_RATIO - spacing * 0.5f);
  const float left_w = std::max(280.0f, avail.x - right_w - spacing);
  const ImVec4 label_col = SC::TextDim();

  if (ImGui::BeginChild("##MapPropsLeft", ImVec2(left_w, avail.y), ImGuiChildFlags_Borders)) {
    renderMetadataSection(metadata, label_col);
    renderSectionDivider();

    auto profile = buildProfileFromEdit(edit);
    auto rules = resolvePanelRules(profile, options.client_version,
                                   edit.items_major, edit.items_minor);
    const MapFormatOptionsContext opts_ctx{
        .client_version = options.client_version,
        .detected_fluid_mapping = options.detected_fluid_mapping,
        .lock_workspace_intent = options.lock_workspace_intent &&
            !(options.format_analysis && options.format_analysis->id_space_changed),
        .show_compression = false, .show_attribute_map = false,
        .show_reset_button = true, .id_scope = "MapPropsFormatOptions"};

    if (renderServerFamilyAndToggles(edit, rules, options, opts_ctx, label_col)) {
      res.changed = res.format_changed = true;
      profile = buildProfileFromEdit(edit);
    }

    ImGui::Spacing();
    const bool has_overrides = MapFormatOptionsWidget::hasCustomOverrides(
        profile, edit.items_major, edit.items_minor, opts_ctx);
    const char *hdr = has_overrides
                          ? ICON_FA_TRIANGLE_EXCLAMATION " Format Options###MapPropsFormatOpts"
                          : "Format Options###MapPropsFormatOpts";
    if (ImGui::CollapsingHeader(hdr, ImGuiTreeNodeFlags_None)) {
      ImGui::Spacing();
      if (format_options_widget_.render(profile, edit.items_major, edit.items_minor, opts_ctx)) {
        applyProfileToEdit(edit, profile, edit.items_major, edit.items_minor);
        res.changed = res.format_changed = true;
      }
    }

    renderSectionDivider();
    rules = resolvePanelRules(profile, options.client_version,
                              edit.items_major, edit.items_minor);
    if (renderSidecarSection(edit, computeSidecarAvailability(edit, options.client_version),
                             rules, label_col)) {
      res.changed = true;
    }
  }
  ImGui::EndChild();
  ImGui::SameLine();

  if (ImGui::BeginChild("##MapPropsRight", ImVec2(right_w, avail.y), ImGuiChildFlags_Borders)) {
    ImGui::TextColored(label_col, ICON_FA_FILE_LINES " Description");
    ImGui::Spacing();
    const float desc_h = std::clamp(avail.y * 0.28f, 88.0f, 170.0f);
    if (ImGui::InputTextMultiline("##desc", &edit.description, ImVec2(-FLT_MIN, desc_h))) res.changed = true;
    res.multiline_text_active = ImGui::IsItemActive();
    renderSectionDivider();
    if (renderPreflightSection(options.format_analysis, options.remap_fluid_subtypes, label_col)) res.changed = true;
  }
  ImGui::EndChild();
  return res;
}

} // namespace MapEditor::UI
