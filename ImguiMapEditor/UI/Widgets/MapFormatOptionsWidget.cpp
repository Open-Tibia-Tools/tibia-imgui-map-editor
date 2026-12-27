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

[[nodiscard]] Domain::ItemDataSource
defaultDataSourceForFamily(Domain::ServerFamily family) noexcept {
  switch (family) {
  case Domain::ServerFamily::Canary: return Domain::ItemDataSource::Protobuf;
  case Domain::ServerFamily::Srv:    return Domain::ItemDataSource::SRV;
  case Domain::ServerFamily::Tfs:    return Domain::ItemDataSource::OTB;
  }
  return Domain::ItemDataSource::OTB;
}

[[nodiscard]] Domain::ClientVersion
makeSyntheticClientFromTemplate(const Domain::ClientTemplate &tpl) noexcept {
  Domain::ClientVersion cv(0u, tpl.version, tpl.name, tpl.otb_id);
  cv.setDataSource(tpl.data_source);
  cv.setOtbMajor(tpl.otb_major);
  cv.setMapVersionsSupported(tpl.otbm_versions);
  return cv;
}

[[nodiscard]] bool matchesClientNaturalFamily(
    Domain::ServerFamily family, const Domain::ClientVersion *cv,
    const Domain::ClientTemplate *tpl) noexcept {
  if (cv != nullptr) return Domain::inferServerFamily(cv->getDataSource()) == family;
  if (tpl != nullptr) return Domain::inferServerFamily(tpl->data_source) == family;
  return true;
}

[[nodiscard]] Domain::EffectiveFormatRules resolveRulesForContext(
    const Domain::MapFormatProfile &profile, uint32_t items_major,
    uint32_t items_minor, const MapFormatOptionsContext &ctx) noexcept {
  if (!matchesClientNaturalFamily(profile.server_family, ctx.client_version,
                                  ctx.client_template)) {
    return Domain::resolveFormatRules(profile, nullptr, items_major, items_minor);
  }
  if (ctx.client_version != nullptr) {
    return Domain::resolveFormatRules(profile, ctx.client_version, items_major, items_minor);
  }
  if (ctx.client_template != nullptr) {
    const auto synthetic = makeSyntheticClientFromTemplate(*ctx.client_template);
    return Domain::resolveFormatRules(profile, &synthetic, items_major, items_minor);
  }
  return Domain::resolveFormatRules(profile, nullptr, items_major, items_minor);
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
                                               rules.default_otbm_version, &reason);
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
    renderFieldLabel("Compression", profile.compress_gzip != defaults.profile.compress_gzip, label_w);
    if (ImGui::Checkbox("GZIP compressed OTBM##CompressGzip", &profile.compress_gzip)) {
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    Utils::SetTooltipOnHover(
        profile.server_family == Domain::ServerFamily::Canary
            ? "Requires server GZIP support, e.g. Crystal toggleCompressedMap = true"
            : "TFS/SRV servers do not support GZIP-compressed OTBM maps.",
        ImGuiHoveredFlags_AllowWhenDisabled);
    if (profile.compress_gzip) {
      if (rules.supports_gzip_warning_on_tfs) {
        renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                         std::format("Warning: {} does not support GZIP-compressed OTBM maps.",
                                     Domain::serverFamilyDisplayName(profile.server_family)),
                         label_w);
      } else {
        renderInlineNote(ICON_FA_CIRCLE_INFO, SC::InfoText(),
                         "Requires server GZIP support, e.g. Crystal toggleCompressedMap = true.",
                         label_w);
      }
    }
  }

  if (ctx.show_attribute_map && profile.server_family == Domain::ServerFamily::Canary) {
    renderFieldLabel("AttributeMap",
                     profile.use_attribute_map != defaults.profile.use_attribute_map, label_w);
    if (ImGui::Checkbox("Use AttributeMap (128)##UseAttrMap", &profile.use_attribute_map)) {
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    Utils::SetTooltipOnHover(
        "Enabled: Full Canary mode (podiums, descriptions, tiers, custom attrs in attr 128). "
        "Disabled: Strict 9-attribute mode compatible with Crystal.",
        ImGuiHoveredFlags_AllowWhenDisabled);
    renderInlineNote(
        nullptr, SC::MutedText(),
        profile.use_attribute_map
            ? "Full Canary mode (podiums, desc, tiers & custom attrs in attr 128)."
            : "Strict 9-attr mode (Crystal compatible; omits attr 128 podiums & custom attrs).",
        label_w);
  }
  return changed;
}

bool renderZoneSystemRow(
    Domain::MapFormatProfile &profile, const Domain::EffectiveFormatRules &rules,
    const MapFormatDefaults &defaults, const MapFormatOptionsContext &ctx,
    const std::vector<std::pair<std::string, std::string>> &fallback_options,
    float label_w) {
  bool changed = false;
  renderFieldLabel("Zone System",
                   !ctx.lock_workspace_intent &&
                       profile.zone_system_id != defaults.profile.zone_system_id,
                   label_w);
  ImGui::BeginDisabled(ctx.lock_workspace_intent);

  const std::string preview =
      profile.zone_system_id.empty()
          ? std::string("None")
          : MapFormatOptionsWidget::zoneSystemDisplayName(profile.zone_system_id, ctx.zone_registry);
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::BeginCombo("##ZoneSystem", preview.c_str())) {
    if (ImGui::Selectable("None", profile.zone_system_id.empty()) && !profile.zone_system_id.empty()) {
      profile.zone_system_id.clear();
      profile.source = Domain::FormatDetectionSource::ExplicitUser;
      changed = true;
    }
    auto renderOpt = [&](size_t idx, std::string_view opt_id, std::string_view opt_lbl) {
      ImGui::PushID(static_cast<int>(idx));
      const bool selected = (profile.zone_system_id == opt_id);
      const std::string lbl(opt_lbl);
      if (ImGui::Selectable(lbl.c_str(), selected) && !selected) {
        profile.zone_system_id = std::string(opt_id);
        profile.source = Domain::FormatDetectionSource::ExplicitUser;
        changed = true;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    };
    if (ctx.zone_registry != nullptr) {
      const auto &views = ctx.zone_registry->all();
      for (size_t i = 0; i < views.size(); ++i) {
        if (views[i] && !views[i]->systemId().empty()) {
          renderOpt(i, views[i]->systemId(), views[i]->displayName());
        }
      }
    } else {
      for (size_t i = 0; i < fallback_options.size(); ++i) {
        renderOpt(i, fallback_options[i].first, fallback_options[i].second);
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  if (ctx.lock_workspace_intent) {
    Utils::SetTooltipOnHover("Inherited from active workspace. Close all maps to change zone system.",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  if (profile.zone_system_id == Domain::ZoneSystems::kCanary && !rules.allow_canary_tile_zone_19) {
    renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                     "Warning: Canary Zones require Canary server family (omitted on TFS/SRV).",
                     label_w);
  } else if (profile.zone_system_id == Domain::ZoneSystems::kTfs && !rules.allow_tfs_zone_flag_0x0040) {
    renderInlineNote(ICON_FA_TRIANGLE_EXCLAMATION, SC::WarningText(),
                     "Warning: TFS Zones (flag 0x0040) are only supported by TFS.", label_w);
  }
  return changed;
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
  const bool matches_family = matchesClientNaturalFamily(family, client_version, client_template);
  if (client_version != nullptr && matches_family) {
    defaults.profile = Domain::resolveDefaultMapFormatProfile(*client_version);
  } else if (client_template != nullptr && matches_family) {
    defaults.profile = Domain::resolveDefaultMapFormatProfile(*client_template);
  } else {
    Domain::ClientTemplate synthetic_tpl{};
    synthetic_tpl.data_source = defaultDataSourceForFamily(family);
    defaults.profile = Domain::resolveDefaultMapFormatProfile(synthetic_tpl);
  }

  defaults.profile.server_family = family;
  if (detected_fluid.has_value() && matches_family) {
    defaults.profile.fluid_mapping = *detected_fluid;
  }

  Domain::EffectiveFormatRules rules{};
  if (matches_family && client_version != nullptr) {
    rules = Domain::resolveFormatRules(defaults.profile, client_version);
  } else if (matches_family && client_template != nullptr) {
    const auto synthetic_cv = makeSyntheticClientFromTemplate(*client_template);
    rules = Domain::resolveFormatRules(defaults.profile, &synthetic_cv);
  } else {
    rules = Domain::resolveFormatRules(defaults.profile, nullptr);
  }
  defaults.items_major = rules.default_items_major;
  defaults.items_minor = rules.default_items_minor;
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
  if (profile.server_family == Domain::ServerFamily::Canary &&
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
  switch (mapping) {
  case Domain::FluidMapping::Tfs:    return "TFS";
  case Domain::FluidMapping::Canary: return "Canary";
  case Domain::FluidMapping::Srv:    return "SRV";
  }
  return "TFS";
}

std::string_view MapFormatOptionsWidget::spawnModeDisplayName(
    Domain::SpawnStorageMode mode) noexcept {
  return (mode == Domain::SpawnStorageMode::SplitMonsterNpc)
             ? "Split (-monster.xml / -npc.xml)"
             : "Unified (-spawn.xml)";
}

std::string MapFormatOptionsWidget::zoneSystemDisplayName(
    std::string_view zone_system_id, const ZonePanelRegistry *zone_registry) {
  if (zone_system_id.empty()) return "No Zones";
  if (zone_registry != nullptr) {
    if (const auto *view = zone_registry->find(zone_system_id)) {
      return std::string(view->displayName());
    }
  }
  if (zone_system_id == Domain::ZoneSystems::kCanary) return "Canary Zones";
  if (zone_system_id == Domain::ZoneSystems::kTfs) return "TFS Zones";
  return std::string(zone_system_id);
}

std::string
MapFormatOptionsWidget::formatClientVersionShort(uint32_t version_number) {
  if (version_number == 0u) return {};
  return version_number >= 100u
             ? std::format("{}.{:02}", version_number / 100u, version_number % 100u)
             : std::to_string(version_number);
}

std::string MapFormatOptionsWidget::formatSummaryLine(
    const Domain::MapFormatProfile &profile, uint32_t client_version_number,
    uint32_t items_major, uint32_t items_minor,
    const ZonePanelRegistry *zone_registry) {
  return formatSummaryLine(
      profile,
      MapFormatSummaryContext{.client_version_number = client_version_number,
                              .items_major = items_major,
                              .items_minor = items_minor},
      zone_registry);
}

std::string MapFormatOptionsWidget::formatSummaryLine(
    const Domain::MapFormatProfile &profile,
    const MapFormatSummaryContext &summary_ctx,
    const ZonePanelRegistry *zone_registry) {
  const std::string_view family = Domain::serverFamilyDisplayName(profile.server_family);
  std::string out;
  out.reserve(112);
  if (!summary_ctx.client_label.empty()) {
    out += std::format("{} ({})", family, summary_ctx.client_label);
  } else if (summary_ctx.client_version_number > 0u) {
    out += std::format("{} ({})", family, formatClientVersionShort(summary_ctx.client_version_number));
  } else {
    out += family;
  }

  const bool is_sec = (profile.container_format == Domain::MapContainerFormat::Sec);
  if (is_sec) {
    out += " | SEC";
  } else {
    out += std::format(" | OTBM v{}", Domain::toDisplayOtbmVersion(profile.otbm_version));
    if (summary_ctx.include_items_version) {
      out += std::format(" | Items {}.{}", summary_ctx.items_major, summary_ctx.items_minor);
    }
  }
  out += profile.usesSplitSpawns() ? " | Split Spawns" : " | Unified Spawns";
  if (summary_ctx.include_zones) {
    out += " | ";
    out += zoneSystemDisplayName(profile.zone_system_id, zone_registry);
  }
  if (!is_sec && summary_ctx.include_attr_map &&
      profile.server_family == Domain::ServerFamily::Canary) {
    out += profile.use_attribute_map ? " | AttrMap 128" : " | Strict 9-Attr";
  }
  if (!is_sec && summary_ctx.include_compression) {
    out += profile.compress_gzip ? " | GZIP" : " | Uncompressed";
  }
  return out;
}

std::string MapFormatOptionsWidget::formatConciseSummary(
    const Domain::MapFormatProfile &profile, bool is_sec,
    const ZonePanelRegistry *zone_registry) {
  const std::string_view family = Domain::serverFamilyDisplayName(profile.server_family);
  if (is_sec || profile.container_format == Domain::MapContainerFormat::Sec) {
    return std::format("{} | SEC", family);
  }
  std::string out = std::format("{} | OTBM v{}", family,
                                Domain::toDisplayOtbmVersion(profile.otbm_version));
  if (profile.compress_gzip) out += " | GZIP";
  out += profile.usesSplitSpawns() ? " | Split Spawns" : " | Unified Spawns";
  if (!profile.zone_system_id.empty() &&
      profile.zone_system_id != Domain::ZoneSystems::kCanary) {
    out += " | ";
    out += zoneSystemDisplayName(profile.zone_system_id, zone_registry);
  }
  return out;
}

void MapFormatOptionsWidget::ensureDefaultZoneOptions() {
  if (!cached_zone_options_.empty()) return;
  const auto reg = ZonePanelRegistry::createDefault();
  for (const auto &view : reg.all()) {
    if (view && !view->systemId().empty()) {
      cached_zone_options_.emplace_back(std::string(view->systemId()),
                                        std::string(view->displayName()));
    }
  }
}

bool MapFormatOptionsWidget::render(Domain::MapFormatProfile &profile,
                                    uint32_t &items_major,
                                    uint32_t &items_minor,
                                    const MapFormatOptionsContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  bool changed = false;
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "MapFormatOptions");

  const auto rules = resolveRulesForContext(profile, items_major, items_minor, ctx);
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

  if (ctx.zone_registry == nullptr) ensureDefaultZoneOptions();

  ImGui::BeginDisabled(ctx.disabled);
  changed |= renderOtbmVersionRow(profile, rules, defaults, label_w);
  changed |= renderItemsVersionRow(profile, items_major, items_minor, rules, defaults, label_w);
  changed |= renderCompressionAndAttrMapRows(profile, rules, defaults, ctx, label_w);
  changed |= renderZoneSystemRow(profile, rules, defaults, ctx, cached_zone_options_, label_w);
  changed |= renderSpawnAndFluidRows(profile, defaults, ctx, label_w);
  ImGui::EndDisabled();

  ImGui::PopID();
  return changed;
}

} // namespace MapEditor::UI
