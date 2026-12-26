#pragma once

#include "Core/UiAnimationMode.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Services/AppSettings.h"
#include "Services/Replace/RuleModel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Domain {
class ItemDefinitionStore;
} // namespace MapEditor::Domain

namespace MapEditor::Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace MapEditor::Services

namespace MapEditor::UI::Dialogs {

// ============================================================================
// Drag-and-Drop Payload Contracts (trivially copyable for ImGui DnD)
// ============================================================================

inline constexpr const char *kReplaceItemDragPayloadType = "TME_ITEM_DRAG";
inline constexpr const char *kReplaceRuleCellDragPayloadType = "TME_RULE_CELL";
inline constexpr size_t kMaxReplaceDragItems = 512u;

struct ReplaceItemDragPayload {
  uint32_t count = 0u;
  std::array<uint16_t, kMaxReplaceDragItems> item_ids{};

  [[nodiscard]] std::span<const uint16_t> span() const noexcept {
    const size_t n = std::min<size_t>(count, kMaxReplaceDragItems);
    return {item_ids.data(), n};
  }
};

struct ReplaceRuleCellDragPayload {
  size_t from_row = 0u;
  Services::Replace::CellColumn from_column =
      Services::Replace::CellColumn::Source;
  size_t from_index = 0u;
  uint16_t item_id = 0u;
};

static_assert(std::is_trivially_copyable_v<ReplaceItemDragPayload>);
static_assert(std::is_trivially_copyable_v<ReplaceRuleCellDragPayload>);

[[nodiscard]] inline ReplaceItemDragPayload
makeReplaceItemDragPayload(std::span<const uint16_t> ids) noexcept {
  ReplaceItemDragPayload payload{};
  const size_t n = std::min(ids.size(), kMaxReplaceDragItems);
  payload.count = static_cast<uint32_t>(n);
  for (size_t i = 0; i < n; ++i) {
    payload.item_ids[i] = ids[i];
  }
  return payload;
}

// ============================================================================
// View Preferences (decoupled value view synced with AppSettings by Mediator)
// ============================================================================

enum class ReplaceLibraryTab : uint8_t {
  Items = 0,
  Brushes = 1,
  Viewport = 2,
  Selection = 3,
};

using ReplaceDialogViewSettings = Services::ReplaceToolSettings;

[[nodiscard]] constexpr int normalizeReplaceTileSize(int tile_size) noexcept {
  if (tile_size == 32 || tile_size == 48 || tile_size == 64 ||
      tile_size == 96 || tile_size == 128) {
    return tile_size;
  }
  return 32;
}

[[nodiscard]] constexpr int normalizeReplaceRuleIconSize(int size) noexcept {
  if (size == 24 || size == 32 || size == 48 || size == 64) {
    return size;
  }
  return 32;
}

// ============================================================================
// ReplaceDialogAction Variant (UI -> Mediator -> ReplaceController)
// ============================================================================

// Selection & navigation
struct SelectSuggestionSourceAction {
  uint16_t item_id = 0u;
};

struct RefreshViewportLibraryAction {};

struct AddAllLibraryItemsAsRulesAction {
  std::vector<uint16_t> item_ids;
};

// Rule mutations
struct AddRuleSourcesAction {
  std::vector<uint16_t> item_ids;
};

struct DropItemsOnRuleAction {
  Services::Replace::DropZone zone = Services::Replace::DropZone::NewRule;
  size_t row = 0u;
  std::optional<size_t> replace_target_index{};
  std::vector<uint16_t> item_ids;
};

struct MoveRuleCellAction {
  size_t from_row = 0u;
  Services::Replace::CellColumn from_column =
      Services::Replace::CellColumn::Source;
  size_t from_index = 0u;
  Services::Replace::DropZone to_zone = Services::Replace::DropZone::NewRule;
  size_t to_row = 0u;
  std::optional<size_t> replace_target_index{};
};

struct RemoveRuleCellAction {
  size_t row = 0u;
  Services::Replace::CellColumn column = Services::Replace::CellColumn::Source;
  size_t index = 0u;
};

struct DeleteRuleRowAction {
  size_t row = 0u;
};

struct DuplicateRuleRowAction {
  size_t row = 0u;
};

struct CycleRuleActionAction {
  size_t row = 0u;
};

struct SetRuleActionAction {
  size_t row = 0u;
  Domain::Replace::RuleAction action = Domain::Replace::RuleAction::Replace;
  bool remove = false;
};

struct ToggleRuleRemoveAction {
  size_t row = 0u;
};

struct OpenChanceDialogAction {
  size_t row = 0u;
};

struct BeginChanceScrubAction {
  size_t row = 0u;
};

struct LiveChanceScrubAction {
  size_t row = 0u;
  std::vector<int32_t> probs;
};

struct CommitChancePopoverAction {
  size_t row = 0u;
  std::vector<int32_t> probs;
};

struct ApplyBrushWeightsAction {
  size_t row = 0u;
};

struct DistributeEvenlyAction {
  size_t row = 0u;
};

struct RuleUndoAction {};
struct RuleRedoAction {};
struct ClearAllRulesRequestedAction {};

// Auto-Match (Base + P10)
struct AutoMatchBrushAction {
  const Brushes::IBrush *target_brush = nullptr;
  Domain::Replace::AutoMatchOptions options{};
};

// Suggestions (Base + P01 + P08)
struct ChangeOklabProfileAction {
  Domain::Replace::SimilarityProfile profile =
      Domain::Replace::SimilarityProfile::Balanced;
};

struct ChangeOklabFilterAction {
  Domain::Replace::SuggestionFilterMode filter_mode =
      Domain::Replace::SuggestionFilterMode::None;
};

struct ToggleOklabTuningDialogAction {};

// Saved Rules
struct SaveActiveRuleSetAction {};
struct OpenSaveAsDialogAction {};

struct LoadRuleSetAction {
  std::string name;
};

struct OpenRenameDialogAction {
  std::string name;
};

struct DeleteRuleSetRequestedAction {
  std::string name;
};

// Execution, Scope & Opt-Ins (P01, P04, P09, P10)
struct ChangeScopeAction {
  Domain::Replace::ReplaceScope scope = Domain::Replace::ReplaceScope::Viewport;
};

struct TriggerManualDryRunCountAction {};

struct ToggleLivePreviewAction {
  bool enabled = false;
};

struct RerollPreviewSeedAction {};

struct SetPreviewHoldBeforeAction {
  bool hold = false;
};

struct SetPostBorderizeAction {
  bool enabled = false;
};

struct CancelPlanningAction {};
struct ExecuteReplaceAction {};
struct RequestCloseAction {};

using ReplaceDialogAction = std::variant<
    SelectSuggestionSourceAction, RefreshViewportLibraryAction,
    AddAllLibraryItemsAsRulesAction, AddRuleSourcesAction,
    DropItemsOnRuleAction, MoveRuleCellAction, RemoveRuleCellAction,
    DeleteRuleRowAction, DuplicateRuleRowAction, CycleRuleActionAction,
    SetRuleActionAction, ToggleRuleRemoveAction, OpenChanceDialogAction,
    BeginChanceScrubAction, LiveChanceScrubAction, CommitChancePopoverAction,
    ApplyBrushWeightsAction, DistributeEvenlyAction, RuleUndoAction,
    RuleRedoAction, ClearAllRulesRequestedAction, AutoMatchBrushAction,
    ChangeOklabProfileAction, ChangeOklabFilterAction,
    ToggleOklabTuningDialogAction, SaveActiveRuleSetAction,
    OpenSaveAsDialogAction, LoadRuleSetAction, OpenRenameDialogAction,
    DeleteRuleSetRequestedAction, ChangeScopeAction,
    TriggerManualDryRunCountAction, ToggleLivePreviewAction,
    RerollPreviewSeedAction, SetPreviewHoldBeforeAction,
    SetPostBorderizeAction, CancelPlanningAction, ExecuteReplaceAction,
    RequestCloseAction>;

using ReplaceActionList = std::vector<ReplaceDialogAction>;

// ============================================================================
// Pure Non-Owning Per-Frame Render Context
// ============================================================================

struct ReplaceDialogRenderContext {
  const Services::Replace::RuleModel *rule_model = nullptr;
  const Domain::ItemDefinitionStore *item_store = nullptr;
  Services::ClientDataService *client_data = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Brushes::BrushRegistry *brush_registry = nullptr;
  uint64_t catalog_epoch = 0u;
  uint64_t brush_epoch = 0u;

  Domain::Replace::ReplaceScope scope = Domain::Replace::ReplaceScope::Viewport;
  bool has_selection = false;

  std::span<const uint16_t> all_items{};
  std::span<const uint16_t> viewport_items{};
  std::span<const uint16_t> selection_items{};

  // Classic 3 Redux tabs (ReduxClassic profile) + P08 4th tab (OKLab Hybrid)
  std::span<const Domain::Replace::SimilarItemMatch> suggestions_none{};
  std::span<const Domain::Replace::SimilarItemMatch> suggestions_similar{};
  std::span<const Domain::Replace::SimilarItemMatch> suggestions_exact{};
  std::span<const Domain::Replace::SimilarItemMatch> oklab_hybrid_results{};
  Domain::Replace::SimilarityProfile oklab_profile =
      Domain::Replace::SimilarityProfile::Balanced;
  Domain::Replace::SuggestionFilterMode oklab_filter_mode =
      Domain::Replace::SuggestionFilterMode::None;
  bool oklab_tuning_open = false;
  Domain::Replace::VisualIndexingProgress indexing_progress{};

  // P01 per-row live telemetry
  std::span<const Domain::Replace::RuleRowTelemetry> row_telemetry{};

  // Col 4 Saved Rules
  std::span<const std::string> saved_rule_names{};
  std::string_view active_rule_set_name{};
  bool rules_dirty = false;
  bool rules_just_saved = false;

  // P04 Live preview controls
  bool live_preview_enabled = false;
  bool preview_hold_before = false;
  size_t preview_affected_tiles = 0u;

  // P10 Opt-in post-borderize
  bool post_borderize = false;

  // P09 Planning progress + cancel
  bool is_planning = false;
  float planning_progress = 0.0f;
  size_t planning_done_units = 0u;
  size_t planning_total_units = 0u;

  uint16_t selected_suggestion_item_id = 0u;

  // Optional view prefs & palette tooltip configuration
  ReplaceDialogViewSettings *view_settings = nullptr;
  bool *settings_dirty_out = nullptr;
  UiAnimationMode ui_animation_mode = UiAnimationMode::OnHover;
  bool show_decay_markers = true;
  bool tooltips_enabled = true;
  int tooltip_delay_ms = Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_DELAY_MS;
  int tooltip_tile_size =
      Services::AppSettings::DEFAULT_PALETTE_TOOLTIP_TILE_SIZE;
};

} // namespace MapEditor::UI::Dialogs
