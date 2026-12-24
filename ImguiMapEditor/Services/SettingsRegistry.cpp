#include "Services/SettingsRegistry.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>

namespace {

// Config keys for SelectionSettings persistence
constexpr const char *kSelectionFloorScopeKey = "selection.floor_scope";
constexpr const char *kSelectionUsePixelPerfectKey =
    "selection.use_pixel_perfect";
constexpr const char *kSelectionCompensatedKey = "selection.compensated";
constexpr const char *kSelectionBorderIsGroundKey =
    "selection.border_is_ground";
constexpr const char *kSelectionMergeMoveKey = "selection.merge_move";
constexpr const char *kSelectionMergePasteKey = "selection.merge_paste";
constexpr const char *kSelectionBorderizeDragKey = "selection.borderize_drag";
constexpr const char *kSelectionBorderizeDragThresholdKey =
    "selection.borderize_drag_threshold";
constexpr const char *kSelectionBorderizePasteKey =
    "selection.borderize_paste";
constexpr const char *kSelectionHoverHighlightKey =
    "selection.hover_highlight";
constexpr const char *kSelectionHoverHighlightColorKey =
    "selection.hover_highlight_color";
constexpr const char *kSelectionHoverHighlightHatchKey =
    "selection.hover_highlight_hatch";
constexpr const char *kSelectionHoverHighlightHatchOpacityKey =
    "selection.hover_highlight_hatch_opacity";
constexpr const char *kSelectionHoverHighlightHatchSyncKey =
    "selection.hover_highlight_hatch_sync_color";
constexpr const char *kSelectionHoverHighlightHatchColorKey =
    "selection.hover_highlight_hatch_color";
constexpr const char *kSelectionMagicWandModeKey = "selection.magic_wand_mode";
constexpr const char *kSelectionMagicWandConstrainToRoomKey =
    "selection.magic_wand_constrain_to_room";
constexpr const char *kSelectionMagicWandVisualSimilarityKey =
    "selection.magic_wand_visual_similarity";
constexpr const char *kSelectionMagicWandVisualSimilarityThresholdKey =
    "selection.magic_wand_visual_similarity_threshold";
constexpr const char *kSelectionToolShortcutsPressToHoldKey =
    "selection.tool_shortcuts_press_to_hold";
constexpr const char *kSelectionBucketPreviewOutlineKey =
    "selection.bucket_preview_outline";
constexpr const char *kSelectionBucketPreviewColorKey =
    "selection.bucket_preview_color";
constexpr const char *kSelectionBucketPreviewHatchKey =
    "selection.bucket_preview_hatch";
constexpr const char *kSelectionBucketPreviewHatchOpacityKey =
    "selection.bucket_preview_hatch_opacity";
constexpr const char *kSelectionBucketPreviewWashKey =
    "selection.bucket_preview_wash";
constexpr const char *kSelectionBucketPreviewWashOpacityKey =
    "selection.bucket_preview_wash_opacity";

std::string formatHexRgba(const std::array<float, 4> &rgba) {
  auto toByte = [](float v) -> unsigned {
    return static_cast<unsigned>(
        std::clamp(static_cast<int>(v * 255.0f + 0.5f), 0, 255));
  };
  char buf[16];
  std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", toByte(rgba[0]),
                toByte(rgba[1]), toByte(rgba[2]), toByte(rgba[3]));
  return std::string(buf);
}

bool parseHexRgba(std::string_view text, std::array<float, 4> &out) {
  if (text.size() != 9 || text[0] != '#') {
    return false;
  }
  std::array<float, 4> parsed{};
  for (size_t i = 0; i < 4; ++i) {
    unsigned int byte = 0;
    const char *begin = text.data() + 1 + i * 2;
    const auto res = std::from_chars(begin, begin + 2, byte, 16);
    if (res.ec != std::errc{} || res.ptr != begin + 2) {
      return false;
    }
    parsed[i] = static_cast<float>(byte) / 255.0f;
  }
  out = parsed;
  return true;
}

} // namespace

namespace MapEditor::Services {

SettingsRegistry::SettingsRegistry() = default;
SettingsRegistry::~SettingsRegistry() = default;

bool SettingsRegistry::load() {
  config_service_ = std::make_unique<ConfigService>();
  config_service_->load();

  version_registry_ = std::make_unique<ClientVersionRegistry>();
  if (!version_registry_->loadDefaults(*config_service_)) {
    return false;
  }

  recent_locations_ = std::make_unique<RecentLocationsService>();
  recent_locations_->loadFromConfig(*config_service_);

  view_settings_.loadFromConfig(*config_service_);

  // SelectionSettings serialization (handled here to avoid Domain -> Services)
  loadSelectionSettings(*config_service_, selection_settings_);

  app_settings_.loadFromConfig(*config_service_);

  otbm_settings_.loadFromConfig(*config_service_);

  technical_items_.loadFromConfig(*config_service_);

  bookmark_slots_.loadFromConfig(*config_service_);

  hotkey_registry_ = HotkeyRegistry::loadOrCreateDefaults();

  spdlog::info("Configuration and settings loaded");
  return true;
}

void SettingsRegistry::save() {
  if (!config_service_)
    return;

  if (recent_locations_)
    recent_locations_->saveToConfig(*config_service_);

  view_settings_.saveToConfig(*config_service_);

  // SelectionSettings serialization (handled here to avoid Domain -> Services)
  saveSelectionSettings(*config_service_, selection_settings_);

  app_settings_.saveToConfig(*config_service_);

  otbm_settings_.saveToConfig(*config_service_);

  technical_items_.saveToConfig(*config_service_);

  bookmark_slots_.saveToConfig(*config_service_);

  config_service_->save();
}

ConfigService &SettingsRegistry::getConfig() { return *config_service_; }
const ConfigService &SettingsRegistry::getConfig() const {
  return *config_service_;
}

ClientVersionRegistry &SettingsRegistry::getVersionRegistry() {
  return *version_registry_;
}
const ClientVersionRegistry &SettingsRegistry::getVersionRegistry() const {
  return *version_registry_;
}

RecentLocationsService &SettingsRegistry::getRecentLocations() {
  return *recent_locations_;
}
const RecentLocationsService &SettingsRegistry::getRecentLocations() const {
  return *recent_locations_;
}

ViewSettings &SettingsRegistry::getViewSettings() { return view_settings_; }
const ViewSettings &SettingsRegistry::getViewSettings() const {
  return view_settings_;
}

AppSettings &SettingsRegistry::getAppSettings() { return app_settings_; }
const AppSettings &SettingsRegistry::getAppSettings() const {
  return app_settings_;
}

OtbmSettings &SettingsRegistry::getOtbmSettings() { return otbm_settings_; }
const OtbmSettings &SettingsRegistry::getOtbmSettings() const {
  return otbm_settings_;
}

Domain::SelectionSettings &SettingsRegistry::getSelectionSettings() {
  return selection_settings_;
}
const Domain::SelectionSettings &
SettingsRegistry::getSelectionSettings() const {
  return selection_settings_;
}

void SettingsRegistry::loadSelectionSettings(
    const ConfigService &config, Domain::SelectionSettings &settings) {
  const int raw_scope = config.get<int>(
      kSelectionFloorScopeKey,
      static_cast<int>(Domain::SelectionFloorScope::CurrentFloor));
  if (raw_scope >= 0 &&
      raw_scope <= static_cast<int>(Domain::SelectionFloorScope::AllFloors)) {
    settings.floor_scope = static_cast<Domain::SelectionFloorScope>(raw_scope);
  } else {
    settings.floor_scope = Domain::SelectionFloorScope::CurrentFloor;
  }

  settings.use_pixel_perfect =
      config.get<bool>(kSelectionUsePixelPerfectKey, false);
  settings.compensated = config.get<bool>(kSelectionCompensatedKey, true);
  settings.border_is_ground =
      config.get<bool>(kSelectionBorderIsGroundKey, true);
  settings.merge_move = config.get<bool>(kSelectionMergeMoveKey, false);
  settings.merge_paste = config.get<bool>(kSelectionMergePasteKey, false);
  settings.borderize_drag = config.get<bool>(kSelectionBorderizeDragKey, true);
  settings.borderize_drag_threshold = std::clamp(
      config.get<int>(kSelectionBorderizeDragThresholdKey, 6000), 1, 10000);
  settings.borderize_paste =
      config.get<bool>(kSelectionBorderizePasteKey, true);
  settings.hover_highlight =
      config.get<bool>(kSelectionHoverHighlightKey, false);
  const std::string raw_hover_color =
      config.get<std::string>(kSelectionHoverHighlightColorKey, "");
  if (!parseHexRgba(raw_hover_color, settings.hover_highlight_color)) {
    settings.hover_highlight_color =
        Domain::SelectionSettings::kDefaultHoverHighlightColor;
  }
  settings.hover_highlight_hatch =
      config.get<bool>(kSelectionHoverHighlightHatchKey, false);
  settings.hover_highlight_hatch_opacity = std::clamp(
      config.get<int>(kSelectionHoverHighlightHatchOpacityKey, 25), 5, 60);
  settings.hover_highlight_hatch_sync_color =
      config.get<bool>(kSelectionHoverHighlightHatchSyncKey, true);
  const std::string raw_hatch_color =
      config.get<std::string>(kSelectionHoverHighlightHatchColorKey, "");
  if (!parseHexRgba(raw_hatch_color, settings.hover_highlight_hatch_color)) {
    settings.hover_highlight_hatch_color =
        Domain::SelectionSettings::kDefaultHoverHighlightColor;
  }
  settings.magic_wand_mode =
      std::clamp(config.get<int>(kSelectionMagicWandModeKey, 0), 0, 1);
  settings.magic_wand_constrain_to_room =
      config.get<bool>(kSelectionMagicWandConstrainToRoomKey, false);
  settings.magic_wand_visual_similarity =
      config.get<bool>(kSelectionMagicWandVisualSimilarityKey, false);
  settings.magic_wand_visual_similarity_threshold = std::clamp(
      config.get<int>(kSelectionMagicWandVisualSimilarityThresholdKey, 75), 50,
      95);
  settings.tool_shortcuts_press_to_hold =
      config.get<bool>(kSelectionToolShortcutsPressToHoldKey, false);
  settings.bucket_preview_outline =
      config.get<bool>(kSelectionBucketPreviewOutlineKey, true);
  const std::string raw_bucket_color =
      config.get<std::string>(kSelectionBucketPreviewColorKey, "");
  if (!parseHexRgba(raw_bucket_color, settings.bucket_preview_color)) {
    settings.bucket_preview_color =
        Domain::SelectionSettings::kDefaultBucketPreviewColor;
  }
  settings.bucket_preview_hatch =
      config.get<bool>(kSelectionBucketPreviewHatchKey, true);
  settings.bucket_preview_hatch_opacity = std::clamp(
      config.get<int>(kSelectionBucketPreviewHatchOpacityKey, 25), 5, 60);
  settings.bucket_preview_wash =
      config.get<bool>(kSelectionBucketPreviewWashKey, false);
  settings.bucket_preview_wash_opacity = std::clamp(
      config.get<int>(kSelectionBucketPreviewWashOpacityKey, 12), 5, 50);
}

void SettingsRegistry::saveSelectionSettings(
    ConfigService &config, const Domain::SelectionSettings &settings) {
  config.set(kSelectionFloorScopeKey, static_cast<int>(settings.floor_scope));
  config.set(kSelectionUsePixelPerfectKey, settings.use_pixel_perfect);
  config.set(kSelectionCompensatedKey, settings.compensated);
  config.set(kSelectionBorderIsGroundKey, settings.border_is_ground);
  config.set(kSelectionMergeMoveKey, settings.merge_move);
  config.set(kSelectionMergePasteKey, settings.merge_paste);
  config.set(kSelectionBorderizeDragKey, settings.borderize_drag);
  config.set(kSelectionBorderizeDragThresholdKey,
             std::clamp(settings.borderize_drag_threshold, 1, 10000));
  config.set(kSelectionBorderizePasteKey, settings.borderize_paste);
  config.set(kSelectionHoverHighlightKey, settings.hover_highlight);
  config.set(kSelectionHoverHighlightColorKey,
             formatHexRgba(settings.hover_highlight_color));
  config.set(kSelectionHoverHighlightHatchKey, settings.hover_highlight_hatch);
  config.set(kSelectionHoverHighlightHatchOpacityKey,
             std::clamp(settings.hover_highlight_hatch_opacity, 5, 60));
  config.set(kSelectionHoverHighlightHatchSyncKey,
             settings.hover_highlight_hatch_sync_color);
  config.set(kSelectionHoverHighlightHatchColorKey,
             formatHexRgba(settings.hover_highlight_hatch_color));
  config.set(kSelectionMagicWandModeKey,
             std::clamp(settings.magic_wand_mode, 0, 1));
  config.set(kSelectionMagicWandConstrainToRoomKey,
             settings.magic_wand_constrain_to_room);
  config.set(kSelectionMagicWandVisualSimilarityKey,
             settings.magic_wand_visual_similarity);
  config.set(kSelectionMagicWandVisualSimilarityThresholdKey,
             std::clamp(settings.magic_wand_visual_similarity_threshold, 50,
                        95));
  config.set(kSelectionToolShortcutsPressToHoldKey,
             settings.tool_shortcuts_press_to_hold);
  config.set(kSelectionBucketPreviewOutlineKey,
             settings.bucket_preview_outline);
  config.set(kSelectionBucketPreviewColorKey,
             formatHexRgba(settings.bucket_preview_color));
  config.set(kSelectionBucketPreviewHatchKey, settings.bucket_preview_hatch);
  config.set(kSelectionBucketPreviewHatchOpacityKey,
             std::clamp(settings.bucket_preview_hatch_opacity, 5, 60));
  config.set(kSelectionBucketPreviewWashKey, settings.bucket_preview_wash);
  config.set(kSelectionBucketPreviewWashOpacityKey,
             std::clamp(settings.bucket_preview_wash_opacity, 5, 50));
}

HotkeyRegistry &SettingsRegistry::getHotkeyRegistry() {
  return hotkey_registry_;
}
const HotkeyRegistry &SettingsRegistry::getHotkeyRegistry() const {
  return hotkey_registry_;
}

TechnicalItemRegistry &SettingsRegistry::getTechnicalItems() {
  return technical_items_;
}
const TechnicalItemRegistry &SettingsRegistry::getTechnicalItems() const {
  return technical_items_;
}

} // namespace MapEditor::Services
