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
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "UI/Widgets/Properties/TileStackVisuals.h"
#include "Utils/PositionParser.h"
#include <algorithm>
#include <cmath>
#include <concepts>
#include <format>
#include <imgui.h>
#include <string>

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
      if (const auto parsed = MapEditor::Utils::parsePositionString(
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

  renderCompactLabeledRow("Destination", label_w, [&]() {
    constexpr float kGap = 4.0f;
    const float avail = std::max(108.0f, ImGui::GetContentRegionAvail().x);
    const float cell_w =
        std::max(34.0f, std::floor((avail - kGap * 2.0f) / 3.0f));
    const float last_w = std::max(34.0f, avail - cell_w * 2.0f - kGap * 2.0f);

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

  ImGui::Spacing();
  renderTeleportPreview(edit.teleport_dest,
                        {.map = ctx.map,
                         .provider = ctx.teleport_preview_provider,
                         .state = ctx.teleport_preview_state,
                         .picking_active = ctx.teleport_picking_active,
                         .compact = false,
                         .responsive_fit = true});

  ImGui::PopID();
}

void renderCompactPodiumSummary(
    const Services::Properties::ItemPropertyEdit &edit,
    const ItemSectionContext &ctx, float label_w) {
  ImGui::Separator();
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
    dl->AddRect(box_min, box_max, ImGui::GetColorU32(ImGuiCol_Border), 2.0f);

    ImGui::SameLine(0.0f, 8.0f);
    ImGui::BeginGroup();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      if (has_outfit) {
        const std::string line =
            data.look_mount > 0u
                ? std::format("Look {} | Mount {}", data.look_type,
                              data.look_mount)
                : std::format("Look {}", data.look_type);
        ImGui::TextColored(SC::HeaderText(), "%s", line.c_str());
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
  ImGui::Separator();
  const auto &children = item.getContainerItems();
  const Domain::ItemDefinitionStore *store =
      ctx.client_data ? &ctx.client_data->getItemDefinitionStore() : nullptr;
  const uint16_t cap =
      caps.container_volume > 0u
          ? caps.container_volume
          : Services::Properties::ContainerEditSession::resolveContainerCapacity(
                item, store);
  const std::string count_txt = std::format("{}/{}", children.size(), cap);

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
      count_w = ImGui::CalcTextSize(count_txt.c_str()).x;
    }

    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float row_start_x = ImGui::GetCursorPosX();
    const float row_y = ImGui::GetCursorPosY();
    const float strip_budget = std::max(kThumbSz, avail_w - count_w - 8.0f);
    const size_t max_fit = std::clamp<size_t>(
        static_cast<size_t>(
            std::floor((strip_budget + kGap) / (kThumbSz + kGap))),
        1u, kMaxThumbs);
    const size_t show_count = std::min(children.size(), max_fit);

    if (children.empty()) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextColored(SC::MutedText(), "Empty");
    } else {
      ImDrawList *dl = ImGui::GetWindowDrawList();
      ImGui::PushID("CompactContainerThumbs");
      for (size_t i = 0; i < show_count; ++i) {
        const Domain::Item *child = children[i].get();
        if (!child) continue;
        if (i > 0u) ImGui::SameLine(0.0f, kGap);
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

        const ImU32 bg_col = ImGui::GetColorU32(
            hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
        const ImU32 border_col = child->isContainer()
            ? ImGui::ColorConvertFloat4ToU32(SC::INFO)
            : ImGui::GetColorU32(hovered ? ImGuiCol_TextDisabled
                                         : ImGuiCol_Border);
        dl->AddRectFilled(t_min, t_max, bg_col, 3.0f);
        TileStackVisuals::drawItemRowIcon(
            dl, *child, ctype, ImVec2(t_min.x + 2.0f, t_min.y + 2.0f), icon_ctx,
            1.0f, kThumbSz - 4.0f, false);
        dl->AddRect(t_min, t_max, border_col, 3.0f, 0,
                    (hovered || child->isContainer()) ? 1.5f : 1.0f);

        const std::string cname =
            TileStackVisuals::formatItemName(*child, ctype);
        const std::string tip =
            (ctype && ctype->isStackable() && child->getCount() > 1u)
                ? std::format("{} x{} (click to open in Properties)", cname,
                              child->getCount())
                : std::format("{} (click to open in Properties)", cname);
        setPropertyTooltipOnHover(tip);
        ImGui::PopID();
      }
      ImGui::PopID();

      if (children.size() > show_count) {
        const size_t extra = children.size() - show_count;
        ImGui::SameLine(0.0f, kGap);
        Typography::ScopedFont small_f(Typography::Role::Small);
        const std::string more = std::format("+{}", extra);
        const float more_w = ImGui::CalcTextSize(more.c_str()).x;
        const float cur_x = ImGui::GetCursorPosX();
        if (cur_x + more_w + 6.0f < row_start_x + avail_w - count_w) {
          ImGui::SetCursorPosY(
              row_y +
              std::floor((kThumbSz - ImGui::GetTextLineHeight()) * 0.5f));
          ImGui::TextColored(SC::MutedText(), "%s", more.c_str());
        }
      }
    }

    ImGui::SameLine();
    {
      Typography::ScopedFont small_f(Typography::Role::Small);
      const float right_x = row_start_x + std::max(0.0f, avail_w - count_w);
      if (right_x > ImGui::GetCursorPosX()) {
        ImGui::SetCursorPosX(right_x);
      }
      const float row_h = children.empty() ? ImGui::GetFrameHeight() : kThumbSz;
      ImGui::SetCursorPosY(
          row_y +
          std::max(0.0f, std::floor((row_h - ImGui::GetTextLineHeight()) * 0.5f)));
      ImGui::TextColored(SC::MutedText(), "%s", count_txt.c_str());
    }
  });
}

} // namespace MapEditor::UI::Properties
