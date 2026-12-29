#include "UI/Widgets/Properties/CompactItemSummarySections.h"

#include "Core/Config.h"
#include "Core/UiAnimationMode.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/ContainerEditSession.h"
#include "Services/Properties/PositionParser.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

namespace SC = SemanticColors;

template <std::invocable ControlFn>
void renderCompactLabeledRow(const char *label, float label_w,
                             ControlFn &&draw_fn) {
  const float start_x = ImGui::GetCursorPosX();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), start_x + label_w));
  draw_fn();
}

} // namespace

void renderCompactTeleportDestination(
    Services::Properties::ItemPropertyEdit &edit,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res) {
  ImGui::PushID("CompactTeleDest");
  ImGuiStorage *storage = ImGui::GetStateStorage();
  const ImGuiID focus_key = ImGui::GetID("##AnyCoordFocused");
  const ImGuiID gen_key = ImGui::GetID("##PasteGen");
  const bool was_focused = storage->GetBool(focus_key, false);
  int paste_gen = storage->GetInt(gen_key, 0);

  const uint32_t map_w =
      ctx.map ? static_cast<uint32_t>(ctx.map->getWidth()) : 0u;
  const uint32_t map_h =
      ctx.map ? static_cast<uint32_t>(ctx.map->getHeight()) : 0u;
  if (was_focused && ImGui::GetIO().KeyCtrl &&
      ImGui::IsKeyPressed(ImGuiKey_V, false)) {
    if (const char *clip = ImGui::GetClipboardText(); clip && clip[0] != '\0') {
      if (const auto parsed =
              MapEditor::Services::Properties::parsePositionString(
                  clip, {.max_width = map_w, .max_height = map_h})) {
        edit.teleport_dest = *parsed;
        storage->SetInt(gen_key, ++paste_gen);
        res.changed = true;
        res.committed = true;
      }
    }
  }

  const int32_t max_x =
      map_w > 0u ? static_cast<int32_t>(map_w - 1u) : Config::Map::MAX_SIZE;
  const int32_t max_y =
      map_h > 0u ? static_cast<int32_t>(map_h - 1u) : Config::Map::MAX_SIZE;
  int32_t x = edit.teleport_dest ? edit.teleport_dest->x : 0;
  int32_t y = edit.teleport_dest ? edit.teleport_dest->y : 0;
  int32_t z = edit.teleport_dest ? static_cast<int32_t>(edit.teleport_dest->z)
                                 : 0;
  bool any_focused = false;
  bool coord_changed = false;
  bool coord_committed = false;

  float input_col_x = ImGui::GetCursorPosX() + label_w;
  float input_total_w = 108.0f;

  renderCompactLabeledRow("Destination", label_w, [&]() {
    input_col_x = ImGui::GetCursorPosX();
    constexpr float kGap = 4.0f;
    const float avail = std::max(108.0f, ImGui::GetContentRegionAvail().x);
    const float cell_w =
        std::max(34.0f, std::floor((avail - kGap * 2.0f) / 3.0f));
    const float last_w = std::max(34.0f, avail - cell_w * 2.0f - kGap * 2.0f);
    input_total_w = cell_w * 2.0f + last_w + kGap * 2.0f;

    ImGui::PushID(paste_gen);
    auto drawCell = [&](const char *id, const char *tip, int32_t &v, int32_t lo,
                        int32_t hi, float w, bool same_line) {
      if (same_line) ImGui::SameLine(0.0f, kGap);
      const auto r = inputIntRange(
          id, v, lo, hi, commit_mode,
          {.step = 0, .step_fast = 0, .width = w, .tooltip = tip});
      any_focused |= ImGui::IsItemActive();
      coord_changed |= r.changed;
      coord_committed |= r.committed;
    };
    drawCell("##PosX", "Destination X (Ctrl+V to paste coordinates)", x, 0,
             max_x, cell_w, false);
    drawCell("##PosY", "Destination Y (Ctrl+V to paste coordinates)", y, 0,
             max_y, cell_w, true);
    drawCell("##PosZ", "Destination Z (floor 0-15)", z,
             static_cast<int32_t>(Config::Map::MIN_FLOOR),
             static_cast<int32_t>(Config::Map::MAX_FLOOR), last_w, true);
    ImGui::PopID();
  });
  storage->SetBool(focus_key, any_focused);

  if (coord_changed || coord_committed) {
    edit.teleport_dest = Domain::Position{
        x, y,
        static_cast<int16_t>(std::clamp<int32_t>(
            z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR))};
    res.changed = true;
    res.committed |= coord_committed;
  }

  constexpr float kBtnGap = 4.0f;
  const float btn1_w = std::floor((input_total_w - kBtnGap) * 0.5f);
  const float btn2_w = std::max(btn1_w, input_total_w - btn1_w - kBtnGap);
  const float btn_h = ImGui::GetFrameHeight();

  const TeleportDestStatus dest_status =
      evaluateTeleportDestination(ctx.map, edit.teleport_dest);
  const bool can_go_to =
      edit.teleport_dest.has_value() &&
      dest_status != TeleportDestStatus::Unset &&
      dest_status != TeleportDestStatus::OutOfBounds;
  const char *goto_tip =
      can_go_to ? "Center map camera on teleport destination"
                : (dest_status == TeleportDestStatus::OutOfBounds
                       ? "Destination is outside map bounds"
                       : "Set a destination to jump");
  const char *pick_tip = ctx.can_pick_teleport
                             ? "Pick destination on map"
                             : "Map destination picking unavailable";

  ImGui::SetCursorPosX(input_col_x);
  ImGui::PushStyleVar(
      ImGuiStyleVar_FramePadding,
      ImVec2(4.0f, ImGui::GetStyle().FramePadding.y));
  if (!ctx.can_pick_teleport) ImGui::BeginDisabled(true);
  if (ImGui::Button(ICON_FA_CROSSHAIRS " Pick##CompactTpPick",
                    ImVec2(btn1_w, btn_h))) {
    res.pick_teleport_on_map = true;
  }
  if (!ctx.can_pick_teleport) ImGui::EndDisabled();
  setPropertyTooltipOnHover(pick_tip, ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine(0.0f, kBtnGap);

  if (!can_go_to) ImGui::BeginDisabled(true);
  if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Go To##CompactTpGoTo",
                    ImVec2(btn2_w, btn_h))) {
    res.go_to_teleport = true;
  }
  if (!can_go_to) ImGui::EndDisabled();
  setPropertyTooltipOnHover(goto_tip, ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::PopStyleVar(1);

  ImGui::PopID();
}

void renderCompactPodiumSummary(
    const Services::Properties::ItemPropertyEdit &edit,
    const ItemSectionContext &ctx, float label_w) {
  const Domain::PodiumData data = edit.podium.value_or(Domain::PodiumData{});
  const bool has_outfit =
      edit.podium.has_value() &&
      (data.look_type > 0u || data.look_mount > 0u);

  renderCompactLabeledRow("Outfit", label_w, [&]() {
    constexpr float kBoxSz = 48.0f;
    const ImVec2 box_min = ImGui::GetCursorScreenPos();
    const ImVec2 box_max(box_min.x + kBoxSz, box_min.y + kBoxSz);
    ImGui::Dummy(ImVec2(kBoxSz, kBoxSz));

    ImDrawList *dl = ImGui::GetWindowDrawList();
    OutfitWidgets::drawCheckerBackdrop(dl, box_min, box_max, 8.0f);
    const Rendering::Texture *tex = nullptr;
    if (has_outfit && ctx.client_data && ctx.sprite_manager) {
      Domain::Outfit outfit{};
      outfit.lookType = data.show_outfit ? data.look_type : uint16_t{0};
      outfit.lookHead = data.look_head;
      outfit.lookBody = data.look_body;
      outfit.lookLegs = data.look_legs;
      outfit.lookFeet = data.look_feet;
      outfit.lookAddons = static_cast<uint16_t>(data.look_addon & 0x3u);
      outfit.lookMount = data.show_mount ? data.look_mount : uint16_t{0};
      outfit.lookMountHead = data.mount_head;
      outfit.lookMountBody = data.mount_body;
      outfit.lookMountLegs = data.mount_legs;
      outfit.lookMountFeet = data.mount_feet;
      const bool animate =
          !ctx.app_settings ||
          ctx.app_settings->uiAnimationMode == UiAnimationMode::Always;
      tex = OutfitWidgets::resolvePreviewTexture(
          outfit, static_cast<int>(data.direction & 3u), animate,
          animate ? OutfitWidgets::nowMs() : 0, ctx.client_data,
          ctx.sprite_manager, data.show_outfit, data.show_mount);
    }
    OutfitWidgets::drawFittedTexture(dl, tex, box_min, box_max, 3.0f,
                                     has_outfit ? "No Preview" : "Empty");

    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginGroup();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      if (has_outfit) {
        std::array<char, 48> line_buf{};
        const std::string_view line =
            data.look_mount > 0u
                ? MapEditor::Utils::formatToStack(line_buf, "Look {} | Mount {}",
                                                  data.look_type,
                                                  data.look_mount)
                : MapEditor::Utils::formatToStack(line_buf, "Look {}",
                                                  data.look_type);
        ImGui::PushStyleColor(ImGuiCol_Text, SC::HeaderText());
        ImGui::TextUnformatted(line.data(), line.data() + line.size());
        ImGui::PopStyleColor();
        ImGui::TextColored(SC::MutedText(), "%s",
                           OutfitWidgets::directionName(data.direction));
      } else {
        ImGui::TextColored(SC::MutedText(), "Unset");
      }
    }
    ImGui::EndGroup();
  });
}

void renderCompactContainerSummary(
    const Domain::Item &item,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, float label_w, ItemSectionResult &res) {
  const auto &children = item.getContainerItems();
  const Domain::ItemDefinitionStore *store =
      ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;
  const uint16_t cap =
      caps.container_volume > 0u
          ? caps.container_volume
          : Services::Properties::ContainerEditSession::resolveContainerCapacity(
                item, store);
  std::array<char, 32> count_buf{};
  const std::string_view count_txt =
      MapEditor::Utils::formatToStack(count_buf, "{}/{}", children.size(), cap);

  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  const TileStackRenderContext icon_ctx{
      .map = ctx.map,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .technical_items = ctx.technical_items,
  };

  renderCompactLabeledRow("Contents", label_w, [&]() {
    constexpr float kThumbSz = 28.0f;
    constexpr float kGap = 4.0f;
    constexpr size_t kMaxThumbs = 6u;

    float count_w = 0.0f;
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      count_w = ImGui::CalcTextSize(count_txt.data(),
                                    count_txt.data() + count_txt.size())
                    .x;
    }

    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float row_start_x = ImGui::GetCursorPosX();
    const float row_y = ImGui::GetCursorPosY();
    const float strip_budget = std::max(kThumbSz, avail_w - count_w - 8.0f);
    const float add_slot_reserve = kThumbSz + kGap;
    const float thumbs_budget =
        std::max(0.0f, strip_budget - add_slot_reserve);
    const size_t max_fit = children.empty()
        ? 0u
        : std::clamp<size_t>(
              static_cast<size_t>(
                  std::floor((thumbs_budget + kGap) / (kThumbSz + kGap))),
              1u, kMaxThumbs);
    size_t show_count = std::min(children.size(), max_fit);
    if (children.size() > show_count && show_count > 1u) {
      Typography::ScopedFont small_f(Typography::Role::Small);
      std::array<char, 24> probe_buf{};
      const std::string_view more_probe = MapEditor::Utils::formatToStack(
          probe_buf, "+{}", children.size() - show_count);
      const float more_w =
          ImGui::CalcTextSize(more_probe.data(),
                              more_probe.data() + more_probe.size())
              .x;
      const float used_w =
          static_cast<float>(show_count) * (kThumbSz + kGap) + kThumbSz +
          kGap + more_w;
      if (used_w > strip_budget) {
        --show_count;
      }
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();
    const SlotChromeColors slot_colors = resolveSlotChromeColors();
    const ImU32 info_u32 = ImGui::ColorConvertFloat4ToU32(SC::INFO);
    size_t rendered_thumbs = 0u;
    if (show_count > 0u) {
      ImGui::PushID("CompactContainerThumbs");
      for (size_t i = 0; i < show_count; ++i) {
        const Domain::Item *child = children[i].get();
        if (!child) continue;
        if (rendered_thumbs > 0u) ImGui::SameLine(0.0f, kGap);
        ++rendered_thumbs;
        ImGui::PushID(static_cast<int>(i));

        const ImVec2 t_min = ImGui::GetCursorScreenPos();
        const ImVec2 t_max(t_min.x + kThumbSz, t_min.y + kThumbSz);
        if (ImGui::InvisibleButton("##ContThumb", ImVec2(kThumbSz, kThumbSz))) {
          res.open_properties_instance_id = child->getInstanceId();
        }
        const bool hovered =
            ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
        const Domain::ItemType *ctype =
            TileStackVisuals::resolveItemType(*child, icon_ctx);

        const bool is_child_container =
            Services::Properties::ContainerEditSession::isItemContainer(*child,
                                                                        store);
        drawSpriteSlotChrome(
            dl, t_min, t_max,
            {.hovered = hovered,
             .accent_border = is_child_container ? info_u32 : 0u,
             .accent_thickness = 1.5f},
            &slot_colors);
        TileStackVisuals::drawItemRowIcon(
            dl, *child, ctype, ImVec2(t_min.x + 2.0f, t_min.y + 2.0f), icon_ctx,
            1.0f, kThumbSz - 4.0f, false);

        if (isLastItemHoveredByMouse()) {
          std::array<char, 48> name_buf{};
          const std::string_view cname =
              (ctype && !ctype->name.empty())
                  ? std::string_view(ctype->name)
                  : MapEditor::Utils::formatToStack(name_buf, "Item #{}",
                                                    child->getServerId());
          std::array<char, 192> tip_buf{};
          const std::string_view tip =
              (ctype && ctype->isStackable() && child->getCount() > 1u)
                  ? MapEditor::Utils::formatToStack(
                        tip_buf, "{} x{} (click to open in Properties)", cname,
                        child->getCount())
                  : MapEditor::Utils::formatToStack(
                        tip_buf, "{} (click to open in Properties)", cname);
          ImGui::BeginTooltip();
          ImGui::TextUnformatted(tip.data(), tip.data() + tip.size());
          ImGui::EndTooltip();
        }
        ImGui::PopID();
      }
      ImGui::PopID();
    }

    // Crisp 28x28 SlotStyle-aware [+] quick-add slot button
    const bool is_full =
        (cap == 0u || children.size() >= static_cast<size_t>(cap));
    const bool can_add = !is_full && ctx.can_add_container_item;
    if (rendered_thumbs > 0u) ImGui::SameLine(0.0f, kGap);
    if (!can_add) ImGui::BeginDisabled(true);
    const ImVec2 a_min = ImGui::GetCursorScreenPos();
    const ImVec2 a_max(a_min.x + kThumbSz, a_min.y + kThumbSz);
    if (ImGui::InvisibleButton("##ContAddSlot", ImVec2(kThumbSz, kThumbSz))) {
      res.add_container_item_requested = true;
    }
    const bool add_hovered =
        ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
    const bool add_active = ImGui::IsItemActive();
    if (!can_add) ImGui::EndDisabled();

    const ImU32 add_accent =
        (can_add && (add_hovered || add_active)) ? info_u32 : 0u;
    drawSpriteSlotChrome(dl, a_min, a_max,
                         {.hovered = can_add && add_hovered,
                          .disabled = !can_add,
                          .pressed = can_add && add_active,
                          .accent_border = add_accent,
                          .accent_thickness = 1.5f},
                         &slot_colors);

    const ImVec2 plus_sz = ImGui::CalcTextSize(ICON_FA_PLUS);
    const ImVec4 plus_col = !can_add
        ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
        : (add_hovered ? SC::InfoText() : SC::TextPrimary());
    dl->AddText(ImVec2(std::floor(a_min.x + (kThumbSz - plus_sz.x) * 0.5f),
                       std::floor(a_min.y + (kThumbSz - plus_sz.y) * 0.5f)),
                ImGui::ColorConvertFloat4ToU32(plus_col), ICON_FA_PLUS);

    const char *add_tip = is_full
        ? "Container is full"
        : (ctx.can_add_container_item ? "Add item to container"
                                      : "Container quick-add unavailable");
    setPropertyTooltipOnHover(add_tip, ImGuiHoveredFlags_AllowWhenDisabled);

    if (children.size() > show_count) {
      const size_t extra = children.size() - show_count;
      ImGui::SameLine(0.0f, kGap);
      Typography::ScopedFont small_f(Typography::Role::Small);
      std::array<char, 24> more_buf{};
      const std::string_view more =
          MapEditor::Utils::formatToStack(more_buf, "+{}", extra);
      const float more_w =
          ImGui::CalcTextSize(more.data(), more.data() + more.size()).x;
      const float cur_x = ImGui::GetCursorPosX();
      if (cur_x + more_w + 6.0f < row_start_x + avail_w - count_w) {
        ImGui::SetCursorPosY(
            row_y +
            std::floor((kThumbSz - ImGui::GetTextLineHeight()) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
        ImGui::TextUnformatted(more.data(), more.data() + more.size());
        ImGui::PopStyleColor();
      }
    }

    ImGui::SameLine();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const float right_x = row_start_x + std::max(0.0f, avail_w - count_w);
      if (right_x > ImGui::GetCursorPosX()) {
        ImGui::SetCursorPosX(right_x);
      }
      ImGui::SetCursorPosY(
          row_y +
          std::max(0.0f,
                   std::floor((kThumbSz - ImGui::GetTextLineHeight()) * 0.5f)));
      ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
      ImGui::TextUnformatted(count_txt.data(),
                             count_txt.data() + count_txt.size());
      ImGui::PopStyleColor();
    }
  });
}

} // namespace MapEditor::UI::Properties
