#include "UI/Widgets/MapFormatOptionsWidget.h"

#include "Domain/OtbmVersion.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string>
#include <string_view>

namespace MapEditor::UI {

namespace {

namespace SC = SemanticColors;

constexpr std::array<Domain::OtbmVersion, 6> kAllOtbmVersions = {
    Domain::OtbmVersion::V1, Domain::OtbmVersion::V2, Domain::OtbmVersion::V3,
    Domain::OtbmVersion::V4, Domain::OtbmVersion::V5, Domain::OtbmVersion::V6,
};

constexpr std::array<Domain::FluidMapping, 3> kAllFluidMappings = {
    Domain::FluidMapping::Tfs,
    Domain::FluidMapping::Canary,
    Domain::FluidMapping::Srv,
};

[[nodiscard]] bool matchesClientNaturalFamily(
    Domain::ServerFamily family, const Domain::ClientVersion *cv,
    const Domain::ClientTemplate *tpl) noexcept {
  if (cv != nullptr) return Domain::inferServerFamily(cv->getDataSource()) == family;
  if (tpl != nullptr) return Domain::inferServerFamily(tpl->data_source) == family;
  return true;
}

[[nodiscard]] bool matchesClientProtobufSpace(
    Domain::ServerFamily family, const Domain::ClientVersion *cv,
    const Domain::ClientTemplate *tpl) noexcept {
  if (!Domain::isProtobufServerFamily(family)) return false;
  if (cv != nullptr) return cv->getDataSource() == Domain::ItemDataSource::Protobuf;
  if (tpl != nullptr) return tpl->data_source == Domain::ItemDataSource::Protobuf;
  return false;
}

[[nodiscard]] std::string_view resolveCustomZoneDisplayName(
    std::string_view zone_system_id,
    const ZonePanelRegistry *zone_registry) noexcept {
  if (zone_registry != nullptr && !zone_system_id.empty()) {
    if (const auto *view = zone_registry->find(zone_system_id)) {
      return view->displayName();
    }
  }
  return {};
}

[[nodiscard]] std::vector<std::pair<std::string, std::string>>
buildOrderedZoneOptions(const ZonePanelRegistry *zone_registry) {
  std::vector<std::pair<std::string, std::string>> options;
  if (zone_registry != nullptr) {
    for (const auto &view : zone_registry->all()) {
      if (view && !view->systemId().empty()) {
        options.emplace_back(std::string(view->systemId()),
                             std::string(view->displayName()));
      }
    }
    std::stable_sort(options.begin(), options.end(),
                     [](const auto &a, const auto &b) {
                       auto rank = [](std::string_view id) {
                         if (id == Domain::ZoneSystems::kTfs) return 0;
                         if (id == Domain::ZoneSystems::kCanary) return 1;
                         return 2;
                       };
                       return rank(a.first) < rank(b.first);
                     });
    return options;
  }
  options.emplace_back(std::string(Domain::ZoneSystems::kTfs), "TFS Zones");
  options.emplace_back(std::string(Domain::ZoneSystems::kCanary),
                       "Canary Zones");
  return options;
}

void renderFieldLabel(const char *label, bool overridden, float label_w) {
  const float start_x = ImGui::GetCursorPosX();
  ImGui::AlignTextToFramePadding();
  if (overridden) {
    ImGui::TextColored(SC::WarningText(), ICON_FA_TRIANGLE_EXCLAMATION);
    Utils::SetTooltipOnHover("Overridden from server family default",
                             ImGuiHoveredFlags_AllowWhenDisabled);
    ImGui::SameLine(0.0f, 4.0f);
  }
  ImGui::TextUnformatted(label);
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), start_x + label_w));
}

void renderInlineNote(const char *icon, const ImVec4 &color,
                      std::string_view message, float indent_x) {
  if (message.empty()) return;
  Typography::ScopedFont small_font(Typography::Role::Small);
  if (indent_x > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent_x);
  ImGui::PushStyleColor(ImGuiCol_Text, color);
  ImGui::PushTextWrapPos(0.0f);
  if (icon && icon[0] != '\0') {
    const std::string line = std::format("{} {}", icon, message);
    ImGui::TextUnformatted(line.data(), line.data() + line.size());
  } else {
    ImGui::TextUnformatted(message.data(), message.data() + message.size());
  }
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

bool renderOtbmVersionRow(Domain::MapFormatProfile &profile,
                          const Domain::EffectiveFormatRules &rules,
                          const MapFormatDefaults &defaults, float label_w) {
  bool changed = false;
  renderFieldLabel("OTBM Version",
                   profile.otbm_version != defaults.profile.otbm_version, label_w);
  const uint32_t cur_disp = Domain::toDisplayOtbmVersion(profile.otbm_version);
  const std::string preview =
      rules.supportsOtbmVersion(profile.otbm_version)
          ? std::format("OTBM v{}", cur_disp)
          : std::format("OTBM v{} (Unsupported)", cur_disp);

  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##OtbmVersion", preview.c_str())) {
    for (size_t i = 0; i < kAllOtbmVersions.size(); ++i) {
      const auto v = kAllOtbmVersions[i];
      const uint32_t disp = Domain::toDisplayOtbmVersion(v);
      const bool supported = rules.supportsOtbmVersion(v);
      const bool selected = (v == profile.otbm_version);
      const std::string item_lbl =
          !supported ? std::format("OTBM v{} (Unsupported)", disp)
                     : (v == rules.default_otbm_version
                            ? std::format("OTBM v{} (Default)", disp)
                            : std::format("OTBM v{}", disp));
      ImGui::PushID(static_cast<int>(i));
      if (!supported) ImGui::PushStyleColor(ImGuiCol_Text, SC::WarningText());
      if (ImGui::Selectable(item_lbl.c_str(), selected) && !selected) {
        profile.otbm_version = v;
        profile.source = Domain::FormatDetectionSource::ExplicitUser;
        changed = true;
      }
      if (!supported) ImGui::PopStyleColor();
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(
      "OTBM binary container version (v1 - v6). Filtered and validated against the active server family.",
      ImGuiHoveredFlags_AllowWhenDisabled);

  if (profile.otbm_version == Domain::OtbmVersion::V1) {
    if (!rules.supportsOtbmVersion(Domain::OtbmVersion::V1)) {
      renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                       "Warning: OTBM v1 is legacy/unsupported by TFS and Canary servers and may fail to load or drop item counts.",
                       label_w);
    } else {
      renderInlineNote(ICON_FA_CIRCLE_INFO, SC::InfoText(),
                       "Note: OTBM v1 uses legacy inline count encoding.", label_w);
    }
  } else if (!rules.supportsOtbmVersion(profile.otbm_version)) {
    renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                     std::format("Warning: OTBM v{} is not supported by {} with current options.",
                                 cur_disp, Domain::serverFamilyDisplayName(profile.server_family)),
                     label_w);
  }
  return changed;
}

bool renderItemsVersionRow(Domain::MapFormatProfile &profile,
                           uint32_t &items_major, uint32_t &items_minor,
                           const Domain::EffectiveFormatRules &rules,
                           const MapFormatDefaults &defaults, float label_w) {
  bool changed = false;
  renderFieldLabel("Items Version",
                   items_major != defaults.items_major || items_minor != defaults.items_minor,
                   label_w);
  const float avail_w = ImGui::GetContentRegionAvail().x;
  const float field_w = std::max(54.0f, std::floor((avail_w - ImGui::CalcTextSize(".").x - 8.0f) * 0.5f));

  auto drawPart = [&](const char *id, uint32_t &val, float w, const char *tip) {
    int tmp = static_cast<int>(val);
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputInt(id, &tmp, 0, 0)) {
      const uint32_t clamped = static_cast<uint32_t>(std::max(0, tmp));
      if (clamped != val) {
        val = clamped;
        profile.source = Domain::FormatDetectionSource::ExplicitUser;
        changed = true;
      }
    }
    Utils::SetTooltipOnHover(tip, ImGuiHoveredFlags_AllowWhenDisabled);
  };

  drawPart("##ItemsMajor", items_major, field_w, "OTBM header items major version");
  ImGui::SameLine(0.0f, 4.0f);
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(".");
  ImGui::SameLine(0.0f, 4.0f);
  drawPart("##ItemsMinor", items_minor, std::max(54.0f, ImGui::GetContentRegionAvail().x),
           "OTBM header items minor version");

  std::string reason;
  const bool valid = rules.validateHeaderItems(items_major, items_minor,
                                               profile.otbm_version, &reason);
  if (rules.warn_items_major_below_3 && items_major < 3u) {
    renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                     "Warning: Canary/Crystal rejects items version < 3.0 (e.g. 0.0). Recommended: 4.4.",
                     label_w);
  } else if (!valid && !reason.empty()) {
    renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                     std::format("Warning: {}", reason), label_w);
  }
  return changed;
}

bool renderCompressionAndAttrMapRows(Domain::MapFormatProfile &profile,
                                     const Domain::EffectiveFormatRules &rules,
                                     const MapFormatDefaults &defaults,
                                     const MapFormatOptionsContext &ctx,
                                     float label_w) {
  bool changed = false;
  if (ctx.show_compression) {
    renderFieldLabel("Compression",
                     profile.compress_gzip != defaults.profile.compress_gzip,
                     label_w);
    changed |= MapFormatOptionsWidget::renderCompressionCheckbox(
        profile, rules, "GZIP compressed OTBM##CompressGzip", label_w);
  }

  if (ctx.show_attribute_map &&
      Domain::isProtobufServerFamily(profile.server_family)) {
    renderFieldLabel("AttributeMap",
                     profile.use_attribute_map != defaults.profile.use_attribute_map, label_w);
    if (ImGui::Checkbox("Use AttributeMap (128)##UseAttrMap", &profile.use_attribute_map)) {
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    Utils::SetTooltipOnHover(
        "Enabled: Full Canary mode (podiums, descriptions, tiers, custom attrs in attr 128). "
        "Disabled: Strict 9-attribute mode (Crystal default).",
        ImGuiHoveredFlags_AllowWhenDisabled);
    renderInlineNote(
        nullptr, SC::MutedText(),
        profile.use_attribute_map
            ? "Full Canary mode (podiums, desc, tiers & custom attrs in attr 128)."
            : "Strict 9-attr mode (Crystal default; omits attr 128 podiums & custom attrs).",
        label_w);
  }
  return changed;
}

bool renderZoneSystemRow(
    Domain::MapFormatProfile &profile, const Domain::EffectiveFormatRules &rules,
    const MapFormatDefaults &defaults, const MapFormatOptionsContext &ctx,
    float label_w) {
  renderFieldLabel("Zone System",
                   !ctx.lock_workspace_intent &&
                       profile.zone_system_id != defaults.profile.zone_system_id,
                   label_w);
  return MapFormatOptionsWidget::renderZoneSystemCombo(
      profile, rules, ctx.zone_registry, ctx.lock_workspace_intent,
      "##ZoneSystem", label_w);
}

bool renderSpawnAndFluidRows(Domain::MapFormatProfile &profile,
                             const MapFormatDefaults &defaults,
                             const MapFormatOptionsContext &ctx,
                             float label_w) {
  bool changed = false;

  renderFieldLabel("Spawn Format",
                   !ctx.lock_workspace_intent && profile.spawn_mode != defaults.profile.spawn_mode,
                   label_w);
  ImGui::BeginDisabled(ctx.lock_workspace_intent);
  const std::string_view spawn_preview = MapFormatOptionsWidget::spawnModeDisplayName(profile.spawn_mode);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##SpawnFormat", spawn_preview.data())) {
    const bool is_unified = !profile.usesSplitSpawns();
    if (ImGui::Selectable("Unified (-spawn.xml)", is_unified) && !is_unified) {
      profile.spawn_mode = Domain::SpawnStorageMode::Unified;
      profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kTfsUnified);
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    if (is_unified) ImGui::SetItemDefaultFocus();
    const bool is_split = profile.usesSplitSpawns();
    if (ImGui::Selectable("Split (-monster.xml / -npc.xml)", is_split) && !is_split) {
      profile.spawn_mode = Domain::SpawnStorageMode::SplitMonsterNpc;
      profile.spawn_codec_id = std::string(Domain::SpawnCodecs::kCanarySplit);
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    if (is_split) ImGui::SetItemDefaultFocus();
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (ctx.lock_workspace_intent) {
    Utils::SetTooltipOnHover("Inherited from active workspace. Close all maps to change spawn format.",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  renderFieldLabel("Fluid Mapping", profile.fluid_mapping != defaults.profile.fluid_mapping, label_w);
  const std::string_view fluid_preview = MapFormatOptionsWidget::fluidMappingDisplayName(profile.fluid_mapping);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##FluidMapping", fluid_preview.data())) {
    for (size_t i = 0; i < kAllFluidMappings.size(); ++i) {
      const auto m = kAllFluidMappings[i];
      const bool selected = (profile.fluid_mapping == m);
      std::string item_lbl(MapFormatOptionsWidget::fluidMappingDisplayName(m));
      if (ctx.detected_fluid_mapping.has_value() && *ctx.detected_fluid_mapping == m) {
        item_lbl += " (Auto)";
      } else if (!ctx.detected_fluid_mapping.has_value() && m == defaults.profile.fluid_mapping) {
        item_lbl += " (Default)";
      }
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(item_lbl.c_str(), selected) && !selected) {
        profile.fluid_mapping = m;
        profile.source = Domain::FormatDetectionSource::ExplicitUser;
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  Utils::SetTooltipOnHover(
      "Fluid subtype ID dialect used for containers, splashes, and rendering. "
      "Auto-selected from server family and items.xml; can be overridden.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  return changed;
}

} // namespace

MapFormatDefaults MapFormatOptionsWidget::resolveDefaults(
    Domain::ServerFamily family, const Domain::ClientVersion *client_version,
    const Domain::ClientTemplate *client_template,
    std::optional<Domain::FluidMapping> detected_fluid) noexcept {
  MapFormatDefaults defaults{};
  const bool matches_family =
      matchesClientNaturalFamily(family, client_version, client_template);
  const bool matches_proto =
      matchesClientProtobufSpace(family, client_version, client_template);
  if (client_version != nullptr && matches_family) {
    defaults.profile = Domain::resolveDefaultMapFormatProfile(*client_version);
  } else if (client_template != nullptr && matches_family) {
    defaults.profile = Domain::resolveDefaultMapFormatProfile(*client_template);
  } else {
    defaults.profile = Domain::resolveDefaultProfileForFamily(family);
  }

  defaults.profile.server_family = family;
  if (detected_fluid.has_value() && (matches_family || matches_proto)) {
    defaults.profile.fluid_mapping = *detected_fluid;
  }

  const Domain::EffectiveFormatRules rules = Domain::resolveFormatRules(
      defaults.profile,
      (matches_family || matches_proto) ? client_version : nullptr);
  defaults.items_major = rules.default_items_major;
  defaults.items_minor = rules.default_items_minor;
  if (matches_family && client_version == nullptr &&
      client_template != nullptr && !Domain::isProtobufServerFamily(family)) {
    if (client_template->otb_major > 0u) {
      defaults.items_major = client_template->otb_major;
    }
    if (client_template->otb_id > 0u) {
      defaults.items_minor = client_template->otb_id;
    }
  }
  return defaults;
}

MapFormatDefaults MapFormatOptionsWidget::resolveDefaultsForClient(
    const Domain::ClientVersion &client_version,
    std::optional<Domain::FluidMapping> detected_fluid) noexcept {
  return resolveDefaults(Domain::inferServerFamily(client_version.getDataSource()),
                         &client_version, nullptr, detected_fluid);
}

MapFormatDefaults MapFormatOptionsWidget::resolveDefaultsForTemplate(
    const Domain::ClientTemplate &client_template,
    std::optional<Domain::FluidMapping> detected_fluid) noexcept {
  return resolveDefaults(Domain::inferServerFamily(client_template.data_source),
                         nullptr, &client_template, detected_fluid);
}

bool MapFormatOptionsWidget::hasCustomOverrides(
    const Domain::MapFormatProfile &profile, uint32_t items_major,
    uint32_t items_minor, const MapFormatOptionsContext &ctx) noexcept {
  const auto defaults = resolveDefaults(profile.server_family, ctx.client_version,
                                        ctx.client_template, ctx.detected_fluid_mapping);
  if (profile.otbm_version != defaults.profile.otbm_version ||
      items_major != defaults.items_major || items_minor != defaults.items_minor ||
      profile.compress_gzip != defaults.profile.compress_gzip ||
      profile.fluid_mapping != defaults.profile.fluid_mapping) {
    return true;
  }
  if (Domain::isProtobufServerFamily(profile.server_family) &&
      profile.use_attribute_map != defaults.profile.use_attribute_map) {
    return true;
  }
  return !ctx.lock_workspace_intent &&
         (profile.spawn_mode != defaults.profile.spawn_mode ||
          profile.zone_system_id != defaults.profile.zone_system_id);
}

bool MapFormatOptionsWidget::resetToDefaults(
    Domain::MapFormatProfile &profile, uint32_t &items_major,
    uint32_t &items_minor, const MapFormatOptionsContext &ctx) {
  const auto defaults = resolveDefaults(profile.server_family, ctx.client_version,
                                        ctx.client_template, ctx.detected_fluid_mapping);
  Domain::MapFormatProfile next = defaults.profile;
  next.container_format = profile.container_format;
  next.source = profile.source;
  if (ctx.lock_workspace_intent) {
    next.spawn_mode = profile.spawn_mode;
    next.spawn_codec_id = profile.spawn_codec_id;
    next.zone_system_id = profile.zone_system_id;
  }
  const bool changed = (next != profile) || (items_major != defaults.items_major) ||
                       (items_minor != defaults.items_minor);
  profile = std::move(next);
  items_major = defaults.items_major;
  items_minor = defaults.items_minor;
  return changed;
}

std::string_view MapFormatOptionsWidget::fluidMappingDisplayName(
    Domain::FluidMapping mapping) noexcept {
  return Domain::fluidMappingDisplayName(mapping);
}

std::string_view MapFormatOptionsWidget::spawnModeDisplayName(
    Domain::SpawnStorageMode mode) noexcept {
  return Domain::spawnModeDisplayName(mode);
}

std::string MapFormatOptionsWidget::zoneSystemDisplayName(
    std::string_view zone_system_id, const ZonePanelRegistry *zone_registry) {
  return Domain::zoneSystemDisplayName(
      zone_system_id,
      resolveCustomZoneDisplayName(zone_system_id, zone_registry));
}

std::string
MapFormatOptionsWidget::formatClientVersionShort(uint32_t version_number) {
  return Domain::formatClientVersionShort(version_number);
}

std::string MapFormatOptionsWidget::formatSummaryLine(
    const Domain::MapFormatProfile &profile, uint32_t client_version_number,
    uint32_t items_major, uint32_t items_minor,
    const ZonePanelRegistry *zone_registry) {
  return Domain::formatMapSummaryLine(
      profile, client_version_number, items_major, items_minor,
      resolveCustomZoneDisplayName(profile.zone_system_id, zone_registry));
}

std::string MapFormatOptionsWidget::formatSummaryLine(
    const Domain::MapFormatProfile &profile,
    const MapFormatSummaryContext &summary_ctx,
    const ZonePanelRegistry *zone_registry) {
  const Domain::MapSummaryOptions opts{
      .client_version_number = summary_ctx.client_version_number,
      .client_label = summary_ctx.client_label,
      .items_major = summary_ctx.items_major,
      .items_minor = summary_ctx.items_minor,
      .zone_display_name =
          resolveCustomZoneDisplayName(profile.zone_system_id, zone_registry),
      .include_items_version = summary_ctx.include_items_version,
      .include_spawns = true,
      .include_attr_map = summary_ctx.include_attr_map,
      .include_strict_attr_label = true,
      .include_zones = summary_ctx.include_zones,
      .include_compression = summary_ctx.include_compression,
      .include_uncompressed_label = true,
  };
  return Domain::formatMapSummaryLine(profile, opts);
}

bool MapFormatOptionsWidget::renderZoneSystemCombo(
    Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules,
    const ZonePanelRegistry *zone_registry, bool lock_workspace_intent,
    const char *combo_id, float warning_indent_x) {
  bool changed = false;
  ImGui::BeginDisabled(lock_workspace_intent);

  const std::string preview =
      profile.zone_system_id.empty()
          ? std::string("None")
          : zoneSystemDisplayName(profile.zone_system_id, zone_registry);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo(combo_id, preview.c_str())) {
    if (ImGui::Selectable("None", profile.zone_system_id.empty()) &&
        !profile.zone_system_id.empty()) {
      profile.zone_system_id.clear();
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    if (profile.zone_system_id.empty()) ImGui::SetItemDefaultFocus();
    const auto options = buildOrderedZoneOptions(zone_registry);
    for (size_t i = 0; i < options.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const bool selected = (profile.zone_system_id == options[i].first);
      if (ImGui::Selectable(options[i].second.c_str(), selected) && !selected) {
        profile.zone_system_id = options[i].first;
        profile.source = Domain::FormatDetectionSource::ExplicitUser;
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (lock_workspace_intent) {
    Utils::SetTooltipOnHover(
        "Inherited from active workspace. Close all maps to change zone system.",
        ImGuiHoveredFlags_AllowWhenDisabled);
  } else {
    Utils::SetTooltipOnHover(
        "Zone storage format: None, TFS Zones (flag 0x0040), or Canary Zones (-zones.xml).",
        ImGuiHoveredFlags_AllowWhenDisabled);
  }

  if (profile.zone_system_id == Domain::ZoneSystems::kCanary &&
      !rules.allow_canary_tile_zone_19) {
    renderInlineNote(
        ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
        "Warning: Canary Zones require Canary or Crystal server family (omitted on TFS/SRV).",
        warning_indent_x);
  } else if (profile.zone_system_id == Domain::ZoneSystems::kTfs &&
             !rules.allow_tfs_zone_flag_0x0040) {
    renderInlineNote(
        ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
        "Warning: TFS Zones (flag 0x0040) are only supported by TFS.",
        warning_indent_x);
  }
  return changed;
}

bool MapFormatOptionsWidget::renderCompressionCheckbox(
    Domain::MapFormatProfile &profile,
    const Domain::EffectiveFormatRules &rules, const char *checkbox_id,
    float warning_indent_x) {
  bool changed = false;
  if (ImGui::Checkbox(checkbox_id, &profile.compress_gzip)) {
    profile.source = Domain::FormatDetectionSource::ExplicitUser;
    changed = true;
  }
  Utils::SetTooltipOnHover(
      Domain::isProtobufServerFamily(profile.server_family)
          ? "Save OTBM with GZIP compression (enabled by default for Crystal toggleCompressedMap = true)."
          : "TFS/SRV servers do not support GZIP-compressed OTBM maps.",
      ImGuiHoveredFlags_AllowWhenDisabled);
  if (profile.compress_gzip) {
    if (rules.warns_on_gzip_compression) {
      renderInlineNote(
          ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
          std::format("Warning: {} does not support GZIP-compressed OTBM maps.",
                      Domain::serverFamilyDisplayName(profile.server_family)),
          warning_indent_x);
    } else if (profile.server_family == Domain::ServerFamily::Canary) {
      renderInlineNote(
          ICON_FA_CIRCLE_INFO, SC::InfoText(),
          "Requires server GZIP support (enabled by default on Crystal).",
          warning_indent_x);
    }
  }
  return changed;
}

bool MapFormatOptionsWidget::render(Domain::MapFormatProfile &profile,
                                    uint32_t &items_major,
                                    uint32_t &items_minor,
                                    const MapFormatOptionsContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  bool changed = false;
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "MapFormatOptions");

  const auto rules = Domain::resolveFormatRules(profile, ctx.client_version,
                                                items_major, items_minor);
  const auto defaults = resolveDefaults(profile.server_family, ctx.client_version,
                                        ctx.client_template, ctx.detected_fluid_mapping);
  const bool has_overrides = hasCustomOverrides(profile, items_major, items_minor, ctx);
  const float frame_h = ImGui::GetFrameHeight();
  const float sp_x = ImGui::GetStyle().ItemSpacing.x;

  if (ctx.show_reset_button) {
    const float row_start_x = ImGui::GetCursorPosX();
    const float avail_w = ImGui::GetContentRegionAvail().x;
    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::AlignTextToFramePadding();
      if (has_overrides) {
        ImGui::TextColored(SC::WarningText(),
                           ICON_FA_TRIANGLE_EXCLAMATION " Custom format overrides active");
        Utils::SetTooltipOnHover("One or more options differ from the selected server family defaults.",
                                 ImGuiHoveredFlags_AllowWhenDisabled);
      } else {
        ImGui::TextColored(SC::MutedText(), "Using default format settings");
      }
    }
    const float reset_x = row_start_x + std::max(0.0f, avail_w - frame_h);
    ImGui::SameLine();
    if (reset_x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(reset_x);
    if (Utils::RenderSquareIconButton(
            "ResetFormat", ICON_FA_ROTATE_LEFT,
            has_overrides ? "Reset format options to server family defaults"
                          : "Format options already match server family defaults",
            false, ctx.disabled || !has_overrides, SC::INFO, frame_h) &&
        resetToDefaults(profile, items_major, items_minor, ctx)) {
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    ImGui::Spacing();
  }

  constexpr std::array<const char *, 7> kRowLabels = {
      "OTBM Version", "Items Version", "Compression", "AttributeMap",
      "Zone System",  "Spawn Format",  "Fluid Mapping",
  };
  float max_lbl = 0.0f;
  for (const char *lbl : kRowLabels) max_lbl = std::max(max_lbl, ImGui::CalcTextSize(lbl).x);
  const float label_w =
      std::ceil(max_lbl + ImGui::CalcTextSize(ICON_FA_TRIANGLE_EXCLAMATION).x + 6.0f + sp_x);

  ImGui::BeginDisabled(ctx.disabled);
  changed |= renderOtbmVersionRow(profile, rules, defaults, label_w);
  changed |= renderItemsVersionRow(profile, items_major, items_minor, rules, defaults, label_w);
  changed |= renderCompressionAndAttrMapRows(profile, rules, defaults, ctx, label_w);
  if (ctx.show_zones) {
    changed |= renderZoneSystemRow(profile, rules, defaults, ctx, label_w);
  }
  changed |= renderSpawnAndFluidRows(profile, defaults, ctx, label_w);
  ImGui::EndDisabled();

  ImGui::PopID();
  return changed;
}

} // namespace MapEditor::UI
