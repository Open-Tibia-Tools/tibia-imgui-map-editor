#include "UI/Panels/MapPropertiesPanel.h"

#include "IO/SidecarPathUtils.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;

constexpr std::array<Domain::ServerFamily, 3> kMapPropertiesServerFamilies = {
    Domain::ServerFamily::Tfs,
    Domain::ServerFamily::Canary,
    Domain::ServerFamily::Srv,
};

void renderSectionDivider() {
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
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
  Utils::SetActionTooltip(
      false, {},
      "Map name is derived from the file name (use Save As to rename).");
  ImGui::SameLine(0.0f, sp);
  ImGui::SetNextItemWidth(-FLT_MIN);
  ImGui::InputText("##clientver", &client_ver, ImGuiInputTextFlags_ReadOnly);
  Utils::SetActionTooltip(
      false, {}, "Client version is determined by the active client profile.");

  renderColumnPairLabels("Width (X)", "Height (Y)", kDimW + sp, label_col);
  int map_w = static_cast<int>(meta.map_width);
  int map_h = static_cast<int>(meta.map_height);
  ImGui::SetNextItemWidth(kDimW);
  ImGui::InputInt("##w", &map_w, 0, 0, ImGuiInputTextFlags_ReadOnly);
  Utils::SetActionTooltip(false, {},
                          "Map dimensions are read-only after creation.");
  ImGui::SameLine(0.0f, sp);
  ImGui::SetNextItemWidth(kDimW);
  ImGui::InputInt("##h", &map_h, 0, 0, ImGuiInputTextFlags_ReadOnly);
  Utils::SetActionTooltip(false, {},
                          "Map dimensions are read-only after creation.");
  ImGui::EndDisabled();
}

bool renderPrimaryFormatControls(
    Services::Properties::MapPropertyEdit &edit,
    Domain::MapFormatProfile &profile,
    const MapPropertiesPanel::RenderOptions &options,
    bool effective_workspace_lock, const ImVec4 &label_col) {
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
    for (size_t i = 0; i < kMapPropertiesServerFamilies.size(); ++i) {
      const auto fam = kMapPropertiesServerFamilies[i];
      const bool selected = (edit.server_family == fam);
      const std::string item_lbl = familyLabel(fam);
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(item_lbl.c_str(), selected) && !selected) {
        MapPropertiesPanel::applyServerFamilySelection(edit, fam, options);
        profile = MapPropertiesPanel::buildProfileFromEdit(edit);
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(
      "Target server engine family (TFS, Canary/Crystal, or SRV). Switching ID space requires Save Converted Copy.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::Spacing();

  const auto rules = Domain::resolveFormatRules(
      profile, options.client_version, edit.items_major, edit.items_minor);

  ImGui::TextColored(label_col, ICON_FA_LAYER_GROUP " Zones");
  if (MapFormatOptionsWidget::renderZoneSystemCombo(
          profile, rules, nullptr, effective_workspace_lock, "##MapPropsZones")) {
    edit.zone_system_id = profile.zone_system_id;
    changed = true;
  }
  ImGui::Spacing();

  ImGui::TextColored(label_col, ICON_FA_FILE_ZIPPER " Compression");
  if (MapFormatOptionsWidget::renderCompressionCheckbox(
          profile, rules, "GZIP compressed OTBM##MapPropsGzip")) {
    edit.compress_gzip = profile.compress_gzip;
    changed = true;
  }
  return changed;
}

std::optional<MapPropertiesPanel::SidecarKind>
renderSidecarSection(Services::Properties::MapPropertyEdit &edit,
                     const MapPropertiesPanel::SidecarAvailability &avail,
                     const Domain::EffectiveFormatRules &rules,
                     const MapPropertiesPanel::RenderOptions &options,
                     const ImVec4 &label_col, bool &out_changed) {
  struct SidecarRow {
    MapPropertiesPanel::SidecarKind kind;
    const char *label;
    const char *id;
    const char *browse_id;
    std::string *value;
    bool enabled;
    const char *active_tip;
    const char *disabled_tip;
  };
  const std::array<SidecarRow, 6> rows{{
      {MapPropertiesPanel::SidecarKind::House, "House File:", "##housefile",
       "##browse_house", &edit.house_file, avail.house_enabled,
       "External XML file for house data (e.g. map-house.xml).",
       "House sidecar unavailable for this format."},
      {MapPropertiesPanel::SidecarKind::Spawn, "Spawn File:", "##spawnfile",
       "##browse_spawn", &edit.spawn_file, avail.spawn_enabled,
       "External XML file for Unified spawns (e.g. map-spawn.xml).",
       "Inactive in Split spawn mode (uses Monster and NPC files)."},
      {MapPropertiesPanel::SidecarKind::Monster,
       "Monster File:", "##monsterfile", "##browse_monster", &edit.monster_file,
       avail.monster_enabled,
       "External XML file for Split monster spawns (e.g. map-monster.xml).",
       "Inactive in Unified spawn mode (uses Spawn File)."},
      {MapPropertiesPanel::SidecarKind::Npc, "NPC File:", "##npcfile",
       "##browse_npc", &edit.npc_file, avail.npc_enabled,
       "External XML file for Split NPC spawns (OTBM attr 23, e.g. map-npc.xml).",
       !rules.allow_ext_spawn_npc_23
           ? "Disabled: Target server family rejects OTBM attr 23 (-npc.xml)."
           : "Inactive in Unified spawn mode (uses Spawn File)."},
      {MapPropertiesPanel::SidecarKind::Zone, "Zone File:", "##zonefile",
       "##browse_zone", &edit.zone_file, avail.zone_enabled,
       "External XML file for Canary zones (OTBM attr 24, e.g. map-zones.xml).",
       edit.zone_system_id == Domain::ZoneSystems::kTfs
           ? "Disabled: TFS Zones are stored inline via tile flag 0x0040 (no -zones.xml)."
           : "Disabled: Requires Canary or Crystal server family with Canary Zones enabled."},
      {MapPropertiesPanel::SidecarKind::Waypoint,
       "Waypoint File:", "##waypointfile", "##browse_waypoint",
       &edit.waypoint_file, avail.waypoint_enabled,
       "External XML file for waypoints (e.g. map-waypoint.xml).",
       "Disabled: Waypoints are embedded inside the OTBM file on OTBM v3+ maps."},
  }};

  ImGui::TextColored(label_col, ICON_FA_LINK " External Files");
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float frame_h = ImGui::GetFrameHeight();
  const float warn_w = ImGui::CalcTextSize(ICON_FA_TRIANGLE_EXCLAMATION).x;
  float max_w = 0.0f;
  for (const auto &r : rows) max_w = std::max(max_w, ImGui::CalcTextSize(r.label).x);
  const float label_w = std::max(104.0f, std::ceil(max_w + sp));

  std::optional<MapPropertiesPanel::SidecarKind> browse_requested;
  for (const auto &r : rows) {
    const bool show_unsafe_warn =
        r.enabled && !r.value->empty() && !IO::isSafeSidecarPath(*r.value);
    const float reserve_w =
        sp + frame_h + (show_unsafe_warn ? (sp + warn_w) : 0.0f);

    ImGui::BeginDisabled(!r.enabled);
    const float row_x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(r.label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), row_x + label_w));
    ImGui::SetNextItemWidth(
        std::max(60.0f, ImGui::GetContentRegionAvail().x - reserve_w));
    const ImGuiInputTextFlags input_flags =
        r.enabled ? ImGuiInputTextFlags_None : ImGuiInputTextFlags_ReadOnly;
    if (ImGui::InputText(r.id, r.value, input_flags)) {
      out_changed = true;
    }
    ImGui::EndDisabled();
    Utils::SetActionTooltip(r.enabled, r.active_tip, r.disabled_tip);

    if (show_unsafe_warn) {
      ImGui::SameLine(0.0f, sp);
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::WarningText(), "%s",
                         ICON_FA_TRIANGLE_EXCLAMATION);
      Utils::SetTooltipOnHover(
          "Sidecar path must be a safe relative path inside the map directory "
          "(no '..' or drive/root prefix); unsafe paths fall back to default "
          "on save.");
    }

    ImGui::SameLine(0.0f, sp);
    const char *browse_tip =
        !r.enabled ? r.disabled_tip
        : !options.browse_available ? "File browser is unavailable."
                                    : "Browse for XML sidecar file...";
    if (Utils::RenderSquareIconButton(
            r.browse_id, ICON_FA_FOLDER_OPEN, browse_tip, false,
            !r.enabled || !options.browse_available)) {
      browse_requested = r.kind;
    }
  }
  return browse_requested;
}

} // namespace

Domain::MapFormatProfile MapPropertiesPanel::buildProfileFromEdit(
    const Services::Properties::MapPropertyEdit &e) {
  return {.server_family = e.server_family,
          .source = Domain::FormatDetectionSource::ExplicitUser,
          .container_format = Domain::MapContainerFormat::Otbm,
          .otbm_version = e.otbm_version,
          .compress_gzip = e.compress_gzip,
          .spawn_mode = e.spawn_mode,
          .spawn_codec_id = e.spawn_codec_id,
          .zone_system_id = e.zone_system_id,
          .fluid_mapping = e.fluid_mapping};
}

void MapPropertiesPanel::applyProfileToEdit(
    Services::Properties::MapPropertyEdit &e, const Domain::MapFormatProfile &p,
    uint32_t items_major, uint32_t items_minor) {
  e.server_family = p.server_family;
  e.otbm_version = p.otbm_version;
  e.compress_gzip = p.compress_gzip;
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
  const bool crossing_id_space =
      Domain::familyUsesClientIds(edit.server_family) !=
      Domain::familyUsesClientIds(family);
  const auto defaults = MapFormatOptionsWidget::resolveDefaults(
      family, options.client_version, nullptr, options.detected_fluid_mapping);
  Domain::MapFormatProfile next = defaults.profile;
  next.source = Domain::FormatDetectionSource::ExplicitUser;
  if (options.lock_workspace_intent && !crossing_id_space) {
    next.spawn_mode = edit.spawn_mode;
    next.spawn_codec_id = edit.spawn_codec_id;
    next.zone_system_id = edit.zone_system_id;
  }
  applyProfileToEdit(edit, next, defaults.items_major, defaults.items_minor);
}

MapPropertiesPanel::SidecarAvailability
MapPropertiesPanel::computeSidecarAvailability(
    const Services::Properties::MapPropertyEdit &edit,
    const Domain::ClientVersion *client_version,
    bool has_existing_waypoint_sidecar) noexcept {
  const auto profile = buildProfileFromEdit(edit);
  const auto rules = Domain::resolveFormatRules(
      profile, client_version, edit.items_major, edit.items_minor);
  const bool split = profile.usesSplitSpawns();
  const bool inline_waypoints =
      Domain::otbmSupportsInlineWaypoints(profile.otbm_version);
  const bool waypoint_enabled =
      !inline_waypoints || has_existing_waypoint_sidecar ||
      !edit.waypoint_file.empty();
  return {.house_enabled = true,
          .spawn_enabled = !split,
          .monster_enabled = split,
          .npc_enabled = split && rules.allow_ext_spawn_npc_23,
          .zone_enabled = (profile.zone_system_id == Domain::ZoneSystems::kCanary) &&
                          rules.allow_ext_zone_file_24,
          .waypoint_enabled = waypoint_enabled};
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
    const bool effective_workspace_lock =
        options.lock_workspace_intent && !options.id_space_changed;

    if (renderPrimaryFormatControls(edit, profile, options,
                                    effective_workspace_lock, label_col)) {
      res.changed = res.format_changed = true;
    }

    const MapFormatOptionsContext opts_ctx{
        .client_version = options.client_version,
        .detected_fluid_mapping = options.detected_fluid_mapping,
        .lock_workspace_intent = effective_workspace_lock,
        .show_zones = false,
        .show_compression = false,
        .show_reset_button = true,
        .id_scope = "MapPropsFormatOptions",
    };

    ImGui::Spacing();
    const bool has_overrides = MapFormatOptionsWidget::hasCustomOverrides(
        profile, edit.items_major, edit.items_minor, opts_ctx);
    const char *hdr = has_overrides
                          ? ICON_FA_TRIANGLE_EXCLAMATION
                            " Advanced Format Options###MapPropsFormatOpts"
                          : "Advanced Format Options###MapPropsFormatOpts";
    if (ImGui::CollapsingHeader(hdr, ImGuiTreeNodeFlags_None)) {
      ImGui::Spacing();
      if (format_options_widget_.render(profile, edit.items_major,
                                        edit.items_minor, opts_ctx)) {
        applyProfileToEdit(edit, profile, edit.items_major, edit.items_minor);
        res.changed = res.format_changed = true;
      }
    }

    renderSectionDivider();
    const auto rules = Domain::resolveFormatRules(
        profile, options.client_version, edit.items_major, edit.items_minor);
    const auto avail_sidecars = computeSidecarAvailability(
        edit, options.client_version, options.has_existing_waypoint_sidecar);
    res.browse_requested = renderSidecarSection(edit, avail_sidecars, rules,
                                                options, label_col, res.changed);
  }
  ImGui::EndChild();
  ImGui::SameLine();

  if (ImGui::BeginChild("##MapPropsRight", ImVec2(right_w, avail.y), ImGuiChildFlags_Borders)) {
    ImGui::TextColored(label_col, ICON_FA_FILE_LINES " Description");
    ImGui::Spacing();
    const bool show_fluid_remap =
        options.fluid_mapping_changed && options.remap_fluid_subtypes != nullptr;
    const float remap_reserve =
        show_fluid_remap
            ? (ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f)
            : 1.0f;
    const float desc_h =
        std::max(100.0f, ImGui::GetContentRegionAvail().y - remap_reserve);
    if (ImGui::InputTextMultiline("##desc", &edit.description,
                                  ImVec2(-FLT_MIN, desc_h))) {
      res.changed = true;
    }
    res.multiline_text_active = ImGui::IsItemActive();

    if (show_fluid_remap) {
      ImGui::Spacing();
      if (ImGui::Checkbox("Remap fluid subtypes##RemapFluidSubtypes",
                          options.remap_fluid_subtypes)) {
        res.changed = true;
      }
      Utils::SetTooltipOnHover(
          "Translate placed fluid container and splash subtypes to the selected fluid dialect (undoable).");
    }
  }
  ImGui::EndChild();
  return res;
}

} // namespace MapEditor::UI
