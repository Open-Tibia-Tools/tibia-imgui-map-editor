#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include "Core/UiAnimationMode.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <limits>
#include <string_view>

namespace MapEditor::UI {
namespace {

constexpr const char *kPodiumPickerPopupId = "##PodiumOutfitPickerPopup";

[[nodiscard]] Domain::Outfit makePodiumOutfit(const Domain::PodiumData &podium,
                                              bool honor_flags) noexcept {
  Domain::Outfit o{};
  o.lookType = (!honor_flags || podium.show_outfit) ? podium.look_type : uint16_t{0};
  o.lookHead = podium.look_head;
  o.lookBody = podium.look_body;
  o.lookLegs = podium.look_legs;
  o.lookFeet = podium.look_feet;
  o.lookAddons = static_cast<uint16_t>(podium.look_addon & 0x3u);
  o.lookMount = (!honor_flags || podium.show_mount) ? podium.look_mount : uint16_t{0};
  o.lookMountHead = podium.mount_head;
  o.lookMountBody = podium.mount_body;
  o.lookMountLegs = podium.mount_legs;
  o.lookMountFeet = podium.mount_feet;
  return o;
}

template <typename IntT>
bool drawAddonCheckboxes(IntT &addons, bool same_line) {
  bool changed = false;
  bool addon1 = (addons & 1u) != 0;
  bool addon2 = (addons & 2u) != 0;
  if (ImGui::Checkbox("Addon 1", &addon1)) {
    addons = static_cast<IntT>(addon1 ? (addons | 1u) : (addons & ~1u));
    changed = true;
  }
  if (same_line) ImGui::SameLine();
  if (ImGui::Checkbox("Addon 2", &addon2)) {
    addons = static_cast<IntT>(addon2 ? (addons | 2u) : (addons & ~2u));
    changed = true;
  }
  return changed;
}

void drawPreviewBox(const Domain::Outfit &outfit, uint8_t dir, bool show_outfit,
                    bool show_mount, float box_size, int64_t opened_time_ms,
                    const OutfitPickerContext &ctx, const char *empty_label) {
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + box_size, box_min.y + box_size);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  OutfitWidgets::drawCheckerBackdrop(dl, box_min, box_max,
                                     box_size >= 100.0f ? 16.0f : 12.0f);
  const int64_t elapsed_ms = std::max<int64_t>(0, OutfitWidgets::nowMs() - opened_time_ms);
  const bool animate =
      !ctx.app_settings || ctx.app_settings->uiAnimationMode != UiAnimationMode::Off;
  const Core::UiTextureRegion tex = OutfitWidgets::resolvePreviewTexture(
      outfit, static_cast<int>(dir & 3u), animate, elapsed_ms, ctx.client_data,
      ctx.sprite_manager, show_outfit, show_mount);
  OutfitWidgets::drawFittedTexture(dl, tex, box_min, box_max, 6.0f, empty_label);
  ImGui::Dummy(ImVec2(box_size, box_size));
}

} // namespace

void OutfitPickerWidget::reset(uint16_t initial_mount_id, uint8_t initial_direction) {
  dir_ = static_cast<uint8_t>(initial_direction & 3u);
  last_mount_id_ = initial_mount_id;
  selected_part_ = 0;
  selected_mount_part_ = 0;
  opened_time_ms_ = OutfitWidgets::nowMs();
  browser_.reset();
}

void OutfitPickerWidget::invalidateCatalog() noexcept { browser_.invalidate(); }

void OutfitPickerWidget::prepareFrame(const OutfitPickerContext &ctx) {
  if (opened_time_ms_ == 0) opened_time_ms_ = OutfitWidgets::nowMs();
  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }
  browser_.ensureLoaded(ctx.client_data);
}

bool OutfitPickerWidget::renderStandard(Domain::Outfit &outfit,
                                        const OutfitPickerContext &ctx,
                                        const StandardOutfitPickerOptions &opts) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  prepareFrame(ctx);
  bool changed = false;
  ImGui::PushID(opts.id_scope ? opts.id_scope : "StandardOutfitPicker");
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float mid_col_w = std::max(
      opts.min_middle_column_width,
      OutfitWidgets::calcOutfitPartRowMinWidth() + ImGui::GetStyle().WindowPadding.x * 2.0f + 8.0f);
  changed |= renderStandardLeftColumn(outfit, ctx, opts, opts.preview_column_width, opts.body_height);
  ImGui::SameLine(0.0f, sp);
  changed |= renderStandardMiddleColumn(outfit, opts, mid_col_w, opts.body_height);
  if (opts.show_browser) {
    ImGui::SameLine(0.0f, sp);
    changed |= renderStandardRightColumn(outfit, ctx, opts, opts.body_height);
  }
  ImGui::PopID();
  return changed;
}

bool OutfitPickerWidget::renderStandardLeftColumn(
    Domain::Outfit &outfit, const OutfitPickerContext &ctx,
    const StandardOutfitPickerOptions &opts, float col_w, float col_h) {
  bool changed = false;
  ImGui::BeginChild("##OutfitLeftCol", ImVec2(col_w, col_h), ImGuiChildFlags_Borders);
  ImGui::TextColored(SemanticColors::HeaderText(), "Preview");
  ImGui::Spacing();

  constexpr float kPreviewSz = 128.0f;
  ImGui::SetCursorPosX(
      ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - kPreviewSz) * 0.5f));
  drawPreviewBox(outfit, dir_, true, true, kPreviewSz, opened_time_ms_, ctx, "No Preview");
  ImGui::Spacing();
  (void)OutfitWidgets::drawDirectionRotator(dir_, ImGui::GetContentRegionAvail().x);
  ImGui::Separator();

  if (opts.show_addons) changed |= drawAddonCheckboxes(outfit.lookAddons, false);

  if (opts.show_mount_controls) {
    bool has_mount = (outfit.lookMount != 0);
    const bool can_mount = has_mount || last_mount_id_ != 0 || browser_.hasMounts();
    ImGui::BeginDisabled(!can_mount);
    if (ImGui::Checkbox("Mount", &has_mount)) {
      if (has_mount) {
        outfit.lookMount = (last_mount_id_ != 0) ? last_mount_id_ : browser_.firstMountId();
      } else {
        if (outfit.lookMount != 0) last_mount_id_ = outfit.lookMount;
        outfit.lookMount = 0;
      }
      changed = true;
    }
    ImGui::EndDisabled();
    if (!can_mount) {
      Utils::SetTooltipOnHover("No mounts available for this client", ImGuiHoveredFlags_AllowWhenDisabled);
    }
  }

  ImGui::Separator();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 40> look_buf{};
    const std::string_view look_lbl = MapEditor::Utils::formatToStack(
        look_buf, "LookType: {}", outfit.lookType);
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
    ImGui::TextUnformatted(look_lbl.data(), look_lbl.data() + look_lbl.size());
    ImGui::PopStyleColor();
    if (outfit.lookMount != 0) {
      const auto *md = ctx.client_data ? ctx.client_data->getMountByClientId(outfit.lookMount) : nullptr;
      std::array<char, 128> mount_buf{};
      const std::string_view mount_lbl = (md && !md->name.empty())
          ? MapEditor::Utils::formatToStack(mount_buf, "Mount: {} (#{})",
                                            md->name, outfit.lookMount)
          : MapEditor::Utils::formatToStack(mount_buf, "Mount: #{}",
                                            outfit.lookMount);
      ImGui::TextWrapped("%s", mount_lbl.data());
    } else {
      ImGui::TextColored(SemanticColors::MutedText(), "Mount: None");
    }
  }
  ImGui::EndChild();
  return changed;
}

bool OutfitPickerWidget::renderStandardMiddleColumn(
    Domain::Outfit &outfit, const StandardOutfitPickerOptions &opts, float col_w, float col_h) {
  bool changed = false;
  ImGui::BeginChild("##OutfitMidCol", ImVec2(col_w, col_h), ImGuiChildFlags_Borders);
  ImGui::TextColored(SemanticColors::HeaderText(), "Outfit Colors");
  ImGui::Spacing();
  changed |= OutfitWidgets::drawColorPalette(
      outfit, selected_part_,
      {.show_summary = true,
       .show_randomize = opts.allow_randomize,
       .compact = false,
       .id_scope = "StdColors",
       .rng = &color_rng_});
  if (opts.extra_middle_content) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    opts.extra_middle_content();
  }
  ImGui::EndChild();
  return changed;
}

bool OutfitPickerWidget::renderStandardRightColumn(
    Domain::Outfit &outfit, const OutfitPickerContext &ctx,
    const StandardOutfitPickerOptions &opts, float col_h) {
  bool changed = false;
  ImGui::BeginChild("##OutfitRightCol", ImVec2(0.0f, col_h), ImGuiChildFlags_Borders);
  browser_.renderSearchBar("StdBrowserSearch");
  if (ImGui::BeginTabBar("##OutfitBrowserTabs")) {
    if (ImGui::BeginTabItem("Outfits")) {
      uint16_t picked = 0;
      if (browser_.renderGrid(false, false, outfit, outfit.lookType, picked,
                              ctx.client_data, ctx.sprite_manager, ctx.app_settings)) {
        outfit.lookType = picked;
        outfit.lookItem = 0;
        changed = true;
      }
      ImGui::EndTabItem();
    }
    if (opts.show_mount_controls && ImGui::BeginTabItem("Mounts")) {
      uint16_t picked = 0;
      if (browser_.renderGrid(true, false, outfit, outfit.lookMount, picked,
                              ctx.client_data, ctx.sprite_manager, ctx.app_settings)) {
        outfit.lookMount = picked;
        last_mount_id_ = picked;
        changed = true;
      }
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
  return changed;
}

bool OutfitPickerWidget::renderPodium(Domain::PodiumData &podium,
                                      const OutfitPickerContext &ctx,
                                      const PodiumOutfitPickerOptions &opts) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  prepareFrame(ctx);

  bool changed = false;
  ImGui::PushID(opts.id_scope ? opts.id_scope : "PodiumOutfitPicker");

  if (opts.warn_otbm5_omitted) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SemanticColors::WarningText(),
                       "Note: Podium outfit is omitted when saving as OTBM v5.");
    ImGui::Spacing();
  }

  const bool use_three_col = (opts.layout == OutfitPickerLayout::Full) &&
                             (ImGui::GetContentRegionAvail().x >= 640.0f);
  if (use_three_col) {
    changed |= renderPodiumFullThreeColumn(podium, ctx, opts);
  } else {
    changed |= renderPodiumCompactLayout(podium, ctx, opts);
  }

  ImGui::PopID();
  return changed;
}

bool OutfitPickerWidget::renderPodiumFullThreeColumn(
    Domain::PodiumData &podium, const OutfitPickerContext &ctx,
    const PodiumOutfitPickerOptions &opts) {
  bool changed = false;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float avail_w = ImGui::GetContentRegionAvail().x;
  const float col1_w = 200.0f;
  const float min_mid_w =
      std::max(316.0f, OutfitWidgets::calcOutfitPartRowMinWidth() +
                           ImGui::GetStyle().WindowPadding.x * 2.0f + 8.0f);
  const float max_mid_w = std::max(272.0f, avail_w - col1_w - 220.0f - sp * 2.0f);
  const float col2_w = std::min(min_mid_w, max_mid_w);
  const float col_h = std::max(372.0f, ImGui::GetContentRegionAvail().y);
  const float preview_sz = (opts.preview_size > 0.0f) ? opts.preview_size : 112.0f;

  const Domain::Outfit preview_outfit = makePodiumOutfit(podium, true);
  const char *empty_lbl =
      (!podium.show_outfit && !podium.show_mount) ? "Hidden" : "No Preview";

  // Col 1 (Left): Preview + < Dir > + Visibility + Addons + LookType/LookMount
  if (ImGui::BeginChild("##PodiumLeftCol", ImVec2(col1_w, col_h),
                        ImGuiChildFlags_Borders)) {
    ImGui::TextColored(SemanticColors::HeaderText(), "Preview");
    ImGui::Spacing();
    ImGui::SetCursorPosX(
        ImGui::GetCursorPosX() +
        std::max(0.0f, (ImGui::GetContentRegionAvail().x - preview_sz) * 0.5f));
    drawPreviewBox(preview_outfit, podium.direction, podium.show_outfit,
                   podium.show_mount, preview_sz, opened_time_ms_, ctx,
                   empty_lbl);
    ImGui::Spacing();
    changed |= OutfitWidgets::drawDirectionRotator(
        podium.direction, ImGui::GetContentRegionAvail().x, "PodDir3");
    ImGui::Separator();

    changed |= ImGui::Checkbox("Show Outfit", &podium.show_outfit);
    changed |= ImGui::Checkbox("Show Mount", &podium.show_mount);
    if (opts.show_platform_toggle) {
      changed |= ImGui::Checkbox("Show Platform", &podium.show_platform);
    }
    changed |= drawAddonCheckboxes(podium.look_addon, true);
    ImGui::Separator();

    changed |= renderPodiumIdRow(
        "LookType", podium.look_type, ctx,
        {.is_mount = false, .compact = true, .show_browse_btn = false});
    changed |= renderPodiumIdRow(
        "LookMount", podium.look_mount, ctx,
        {.is_mount = true, .compact = true, .show_browse_btn = false});
  }
  ImGui::EndChild();

  ImGui::SameLine(0.0f, sp);

  // Col 2 (Center): Outfit Colors | Mount Colors tabs + 19x7 palette + Randomize
  if (ImGui::BeginChild("##PodiumMidCol", ImVec2(col2_w, col_h),
                        ImGuiChildFlags_Borders)) {
    if (ImGui::BeginTabBar("##PodiumColorTabs")) {
      if (ImGui::BeginTabItem("Outfit Colors")) {
        changed |= OutfitWidgets::drawColorPalette(
            podium.look_head, podium.look_body, podium.look_legs,
            podium.look_feet, selected_part_,
            {.show_summary = true,
             .show_randomize = opts.allow_randomize,
             .compact = false,
             .id_scope = "PodiumOutfitColors",
             .rng = &color_rng_});
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Mount Colors")) {
        changed |= OutfitWidgets::drawColorPalette(
            podium.mount_head, podium.mount_body, podium.mount_legs,
            podium.mount_feet, selected_mount_part_,
            {.show_summary = true,
             .show_randomize = opts.allow_randomize,
             .compact = false,
             .id_scope = "PodiumMountColors",
             .rng = &color_rng_});
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
  }
  ImGui::EndChild();

  ImGui::SameLine(0.0f, sp);

  // Col 3 (Right): Inline searchable Outfits | Mounts visual catalog grid
  if (ImGui::BeginChild("##PodiumRightCol", ImVec2(0.0f, col_h),
                        ImGuiChildFlags_Borders)) {
    browser_.renderSearchBar("PodiumBrowserSearch");
    const Domain::Outfit card_colors = makePodiumOutfit(podium, false);
    if (ImGui::BeginTabBar("##PodiumBrowserTabs")) {
      if (ImGui::BeginTabItem("Outfits")) {
        uint16_t picked = 0;
        if (browser_.renderGrid(false, false, card_colors, podium.look_type,
                                picked, ctx.client_data, ctx.sprite_manager,
                                ctx.app_settings)) {
          podium.look_type = picked;
          changed = true;
        }
        ImGui::EndTabItem();
      }
      if (ImGui::BeginTabItem("Mounts")) {
        uint16_t picked = 0;
        if (browser_.renderGrid(true, true, card_colors, podium.look_mount,
                                picked, ctx.client_data, ctx.sprite_manager,
                                ctx.app_settings)) {
          podium.look_mount = picked;
          changed = true;
        }
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
  }
  ImGui::EndChild();
  return changed;
}

bool OutfitPickerWidget::renderPodiumCompactLayout(
    Domain::PodiumData &podium, const OutfitPickerContext &ctx,
    const PodiumOutfitPickerOptions &opts) {
  bool changed = false;
  const bool compact = (opts.layout == OutfitPickerLayout::Compact);
  const float preview_sz =
      (opts.preview_size > 0.0f) ? opts.preview_size : (compact ? 84.0f : 104.0f);
  const Domain::Outfit preview_outfit = makePodiumOutfit(podium, true);
  const char *empty_lbl =
      (!podium.show_outfit && !podium.show_mount) ? "Hidden" : "No Preview";

  PodiumPopupRequests popup_requests{};

  if (ImGui::BeginTable("##PodiumHeaderTbl", 2, ImGuiTableFlags_SizingFixedFit)) {
    ImGui::TableSetupColumn("Preview", ImGuiTableColumnFlags_WidthFixed,
                            preview_sz + 8.0f);
    ImGui::TableSetupColumn("Controls", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    drawPreviewBox(preview_outfit, podium.direction, podium.show_outfit,
                   podium.show_mount, preview_sz, opened_time_ms_, ctx,
                   empty_lbl);
    if (!compact) {
      ImGui::Spacing();
      changed |= OutfitWidgets::drawDirectionRotator(podium.direction,
                                                     preview_sz, "PodDir");
    }

    ImGui::TableSetColumnIndex(1);
    if (compact) {
      changed |= ImGui::Checkbox("Show Outfit", &podium.show_outfit);
      changed |= ImGui::Checkbox("Show Mount", &podium.show_mount);
      if (opts.show_platform_toggle) {
        changed |= ImGui::Checkbox("Show Platform", &podium.show_platform);
      }
      changed |= OutfitWidgets::drawDirectionRotator(
          podium.direction, ImGui::GetContentRegionAvail().x, "PodDirCmp");
    } else {
      changed |= renderPodiumControls(podium, ctx, opts, false, popup_requests);
    }
    ImGui::EndTable();
  }

  if (compact) {
    ImGui::Spacing();
    changed |= renderPodiumControls(podium, ctx, opts, true, popup_requests);
  }

  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();

  if (ImGui::BeginTabBar("##PodiumColorTabs")) {
    if (ImGui::BeginTabItem("Outfit Colors")) {
      changed |= OutfitWidgets::drawColorPalette(
          podium.look_head, podium.look_body, podium.look_legs,
          podium.look_feet, selected_part_,
          {.show_summary = true,
           .show_randomize = opts.allow_randomize,
           .compact = compact,
           .id_scope = "PodiumOutfitColors",
           .rng = &color_rng_});
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Mount Colors")) {
      changed |= OutfitWidgets::drawColorPalette(
          podium.mount_head, podium.mount_body, podium.mount_legs,
          podium.mount_feet, selected_mount_part_,
          {.show_summary = true,
           .show_randomize = opts.allow_randomize,
           .compact = compact,
           .id_scope = "PodiumMountColors",
           .rng = &color_rng_});
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }

  if (popup_requests.open_outfit || popup_requests.open_mount) {
    picker_popup_is_mount_ = popup_requests.open_mount;
    browser_.clearSearch();
    ImGui::OpenPopup(kPodiumPickerPopupId);
  }
  changed |= renderPodiumPickerPopup(podium, ctx);
  return changed;
}

bool OutfitPickerWidget::renderPodiumIdRow(const char *label,
                                           uint16_t &id_value,
                                           const OutfitPickerContext &ctx,
                                           const PodiumIdRowOptions &row_opts,
                                           bool *open_popup_out) {
  bool changed = false;
  ImGui::PushID(row_opts.is_mount ? "MountRow" : "OutfitRow");
  const float frame_h = ImGui::GetFrameHeight();
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float label_w = row_opts.compact ? 66.0f : 78.0f;
  const float row_start_x = ImGui::GetCursorPosX();

  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), row_start_x + label_w));

  const float btns_w = row_opts.show_browse_btn ? (frame_h * 2.0f + sp * 2.0f)
                                                : (frame_h + sp);
  const float input_w = std::max(58.0f, ImGui::GetContentRegionAvail().x - btns_w);
  int val = static_cast<int>(id_value);
  ImGui::SetNextItemWidth(input_w);
  const int step = row_opts.show_browse_btn ? 1 : 0;
  const bool edited = ImGui::InputInt("##IdInput", &val, step, step * 10);
  if (edited && !Properties::isMouseWheelGuardedOnLastItem()) {
    const auto clamped = static_cast<uint16_t>(
        std::clamp(val, 0, static_cast<int>(std::numeric_limits<uint16_t>::max())));
    if (clamped != id_value) {
      id_value = clamped;
      changed = true;
    }
  }
  if (row_opts.show_browse_btn) {
    ImGui::SameLine(0.0f, sp);
    const bool can_browse =
        ctx.client_data != nullptr &&
        (row_opts.is_mount ? browser_.hasMounts() : browser_.hasOutfits());
    if (Utils::RenderSquareIconButton(
            "Browse", ICON_FA_MAGNIFYING_GLASS,
            row_opts.is_mount ? "Browse mounts..." : "Browse outfits...", false,
            !can_browse)) {
      if (open_popup_out) {
        *open_popup_out = true;
      }
    }
  }
  ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton(
          "Clear", ICON_FA_XMARK,
          row_opts.is_mount ? "Clear mount (set to 0)"
                            : "Clear outfit (set to 0)",
          false, id_value == 0)) {
    id_value = 0;
    changed = true;
  }

  const std::string_view entry_name =
      browser_.lookupName(id_value, row_opts.is_mount);
  if (!entry_name.empty()) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::SetCursorPosX(row_start_x + label_w);
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
    ImGui::TextUnformatted(entry_name.data(),
                           entry_name.data() + entry_name.size());
    ImGui::PopStyleColor();
  }
  ImGui::PopID();
  return changed;
}

bool OutfitPickerWidget::renderPodiumControls(
    Domain::PodiumData &podium, const OutfitPickerContext &ctx,
    const PodiumOutfitPickerOptions &opts, bool compact,
    PodiumPopupRequests &popup_requests_out) {
  bool changed = false;
  const float label_w = compact ? 66.0f : 78.0f;
  const float row_start_x = ImGui::GetCursorPosX();

  if (!compact) {
    const float cb_pad = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
                         ImGui::GetStyle().ItemSpacing.x;
    const float three_w = cb_pad * 3.0f + ImGui::CalcTextSize("Show Outfit").x +
                          ImGui::CalcTextSize("Show Mount").x +
                          ImGui::CalcTextSize("Show Platform").x;
    const bool fit_three = ImGui::GetContentRegionAvail().x >= three_w;

    changed |= ImGui::Checkbox("Show Outfit", &podium.show_outfit);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Show Mount", &podium.show_mount);
    if (opts.show_platform_toggle) {
      if (fit_three) ImGui::SameLine();
      changed |= ImGui::Checkbox("Show Platform", &podium.show_platform);
    }

    int32_t dir_val = static_cast<int32_t>(podium.direction & 3u);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Direction");
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), row_start_x + label_w));
    const float dir_w = std::max(100.0f, ImGui::GetContentRegionAvail().x);
    if (Properties::inputDirectionCombo("##PodDirCombo", dir_val, dir_w)) {
      podium.direction = static_cast<uint8_t>(std::clamp<int32_t>(dir_val, 0, 3));
      changed = true;
    }
  }

  changed |= renderPodiumIdRow(
      "LookType", podium.look_type, ctx,
      {.is_mount = false, .compact = compact, .show_browse_btn = true},
      &popup_requests_out.open_outfit);

  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted("Addons");
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), row_start_x + label_w));
  changed |= drawAddonCheckboxes(podium.look_addon, true);

  changed |= renderPodiumIdRow(
      "LookMount", podium.look_mount, ctx,
      {.is_mount = true, .compact = compact, .show_browse_btn = true},
      &popup_requests_out.open_mount);
  return changed;
}

bool OutfitPickerWidget::renderPodiumPickerPopup(Domain::PodiumData &podium,
                                                 const OutfitPickerContext &ctx) {
  bool changed = false;
  const ImVec2 vp = ImGui::GetMainViewport()->WorkSize;
  ImGui::SetNextWindowSize(
      ImVec2(std::min(440.0f, vp.x * 0.85f), std::min(380.0f, vp.y * 0.75f)),
      ImGuiCond_Appearing);
  if (!ImGui::BeginPopup(kPodiumPickerPopupId)) return false;

  ImGui::TextColored(SemanticColors::HeaderText(), "%s",
                     picker_popup_is_mount_ ? "Select Mount" : "Select Outfit");
  ImGui::Spacing();
  browser_.renderSearchBar("PopupSearch");
  ImGui::Spacing();

  const Domain::Outfit card_colors = makePodiumOutfit(podium, false);
  const uint16_t current_id = picker_popup_is_mount_ ? podium.look_mount : podium.look_type;
  uint16_t picked_id = 0;
  if (browser_.renderGrid(picker_popup_is_mount_, picker_popup_is_mount_, card_colors,
                          current_id, picked_id, ctx.client_data, ctx.sprite_manager,
                          ctx.app_settings)) {
    if (picker_popup_is_mount_) podium.look_mount = picked_id;
    else podium.look_type = picked_id;
    changed = true;
    ImGui::CloseCurrentPopup();
  }
  ImGui::EndPopup();
  return changed;
}

} // namespace MapEditor::UI
