#include "UI/Widgets/Properties/ItemPropertySections.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

// Exact Tibia stackable count sprite breakpoints (Domain/SubtypePattern.h) + max 100.
constexpr std::array<int32_t, 9> kStackCountPresets = {1,  2,  3,  4,  5,
                                                       10, 25, 50, 100};

template <std::invocable ControlFn>
void renderLabeledRow(const char *label, float label_w, ControlFn &&draw_fn) {
  const float start_x = ImGui::GetCursorPosX();
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(label);
  ImGui::SameLine();
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), start_x + label_w));
  draw_fn();
}

void mergeFieldResult(ItemSectionResult &out, const FieldEditResult &field) {
  out.changed |= field.changed;
  out.committed |= field.committed;
}

[[nodiscard]] ItemHeaderPreviewOverride buildHeaderPreviewOverride(
    const Domain::Item &item,
    const Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps) noexcept {
  ItemHeaderPreviewOverride ov{};
  if (edit.server_id != 0u && edit.server_id != item.getServerId()) {
    ov.server_id = edit.server_id;
  }
  if (caps.isFluidOrSplash()) {
    ov.subtype = edit.fluid_type;
  } else if (caps.has_charges) {
    ov.subtype = static_cast<uint16_t>(
        std::clamp<int32_t>(edit.charges, 0, caps.max_count_or_charges));
  } else if (caps.is_stackable) {
    ov.subtype = static_cast<uint16_t>(std::clamp<int32_t>(
        edit.count, static_cast<int32_t>(Services::Properties::kMinStackCount),
        static_cast<int32_t>(Services::Properties::kMaxStackCount)));
  }
  return ov;
}

void renderStackCountPresets(Services::Properties::ItemPropertyEdit &edit,
                             float label_w, bool compact,
                             ItemSectionResult &res) {
  Typography::ScopedFont small_font(Typography::Role::Small);
  const float indent_x = compact ? 0.0f : label_w;
  const float base_x = ImGui::GetCursorPosX() + indent_x;
  const float avail_w = std::max(80.0f, ImGui::GetContentRegionAvail().x - indent_x);
  const float pad_x = ImGui::GetStyle().FramePadding.x;
  constexpr float kGap = 3.0f;
  const float btn_w = std::max(28.0f, ImGui::CalcTextSize("100").x + pad_x * 2.0f);
  const float btn_h = ImGui::GetTextLineHeight() + 6.0f;
  const int max_per_row = std::max(
      1, static_cast<int>(std::floor((avail_w + kGap) / (btn_w + kGap))));

  ImGui::PushID("CountPresets");
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 2.0f));
  int col = 0;
  for (const int32_t preset : kStackCountPresets) {
    if (col == 0) {
      ImGui::SetCursorPosX(base_x);
    } else {
      ImGui::SameLine(0.0f, kGap);
    }

    const bool active = (edit.count == preset);
    if (active) {
      ImGui::PushStyleColor(ImGuiCol_Button, SemanticColors::INFO);
      ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                            SemanticColors::Lighten(SemanticColors::INFO));
      ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                            SemanticColors::Darken(SemanticColors::INFO));
      ImGui::PushStyleColor(ImGuiCol_Text,
                            SemanticColors::AccentButtonText(SemanticColors::INFO));
    }

    ImGui::PushID(preset);
    const std::string lbl = std::format("{}", preset);
    if (ImGui::Button(lbl.c_str(), ImVec2(btn_w, btn_h))) {
      if (edit.count != preset) {
        edit.count = preset;
        res.changed = true;
        res.committed = true;
      }
    }
    ImGui::PopID();

    if (active) {
      ImGui::PopStyleColor(4);
    }

    if (++col >= max_per_row) {
      col = 0;
    }
  }
  ImGui::PopStyleVar(1);
  ImGui::PopID();
}

void renderCountChargesOrFluidSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res) {
  if (caps.isFluidOrSplash()) {
    renderLabeledRow("Fluid Type", label_w, [&]() {
      if (inputFluidType("##FluidType", edit.fluid_type,
                         caps.is_fluid_container)) {
        res.changed = true;
        res.committed = true;
      }
    });
    return;
  }

  if (caps.has_charges) {
    const std::string tip = std::format("Item charges (0 = none, 1-{})",
                                        caps.max_count_or_charges);
    renderLabeledRow("Charges", label_w, [&]() {
      mergeFieldResult(
          res,
          inputIntRange(
              "##Charges", edit.charges, 0,
              static_cast<int32_t>(caps.max_count_or_charges), commit_mode,
              {.step = 1,
               .step_fast = 10,
               .tooltip = tip.c_str(),
               .request_focus =
                   (ctx.initial_focus == ItemInitialFocus::CountOrCharges)}));
    });
    return;
  }

  if (caps.is_stackable) {
    renderLabeledRow("Count", label_w, [&]() {
      mergeFieldResult(
          res,
          inputIntRange(
              "##Count", edit.count,
              static_cast<int32_t>(Services::Properties::kMinStackCount),
              static_cast<int32_t>(Services::Properties::kMaxStackCount),
              commit_mode,
              {.step = 1,
               .step_fast = 10,
               .tooltip = "Stack count (1-100)",
               .request_focus =
                   (ctx.initial_focus == ItemInitialFocus::CountOrCharges)}));
    });
    renderStackCountPresets(edit, label_w, ctx.compact_layout, res);
  }
}

void renderRotateVariantsSection(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, ItemSectionResult &res) {
  if (caps.rotate_variants.size() <= 1u) {
    return;
  }
  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  ImGui::Separator();
  ImGui::TextColored(SemanticColors::HeaderText(), "Rotate to");

  const uint32_t active_sid =
      (edit.server_id != 0u) ? static_cast<uint32_t>(edit.server_id)
                             : item.getServerId();
  constexpr float kTileSz = 40.0f;
  constexpr float kTilePad = 4.0f;
  constexpr float kGap = 4.0f;
  const float avail_w = std::max(kTileSz, ImGui::GetContentRegionAvail().x);
  const int max_per_row = std::max(
      1, static_cast<int>(std::floor((avail_w + kGap) / (kTileSz + kGap))));
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushID("RotateVariants");
  int col = 0;
  for (size_t i = 0u; i < caps.rotate_variants.size(); ++i) {
    const uint16_t variant_id = caps.rotate_variants[i];
    if (col > 0) {
      ImGui::SameLine(0.0f, kGap);
    }

    ImGui::PushID(static_cast<int>(i));
    const ImVec2 t_min = ImGui::GetCursorScreenPos();
    const ImVec2 t_max(t_min.x + kTileSz, t_min.y + kTileSz);
    if (ImGui::InvisibleButton("##RotTile", ImVec2(kTileSz, kTileSz))) {
      if (edit.server_id != variant_id) {
        edit.server_id = variant_id;
        res.changed = true;
        res.committed = true;
      }
    }
    const bool selected = (active_sid == variant_id);
    const bool hovered =
        ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

    const ImU32 bg_col = selected
        ? ImGui::ColorConvertFloat4ToU32(
              SemanticColors::FieldTint(SemanticColors::INFO, 0.24f))
        : ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered
                                     : ImGuiCol_FrameBg);
    const ImU32 border_col = selected
        ? ImGui::ColorConvertFloat4ToU32(SemanticColors::INFO)
        : ImGui::GetColorU32(hovered ? ImGuiCol_TextDisabled : ImGuiCol_Border);
    dl->AddRectFilled(t_min, t_max, bg_col, 3.0f);
    dl->AddRect(t_min, t_max, border_col, 3.0f, 0, selected ? 2.0f : 1.0f);

    const Domain::ItemType *var_type =
        ctx.client_data ? ctx.client_data->getItemTypeByServerId(variant_id)
                        : nullptr;
    const ImVec2 icon_min(t_min.x + kTilePad, t_min.y + kTilePad);
    const ImVec2 icon_max(t_max.x - kTilePad, t_max.y - kTilePad);
    bool drew_sprite = false;
    const auto indicator =
        Utils::resolveItemIndicator(var_type, ctx.client_data, ctx.technical_items);
    if (indicator != Core::TileIndicatorType::None) {
      drawTileIndicator(dl, indicator, icon_min, icon_max);
      drew_sprite = true;
    } else if (ctx.sprite_manager && var_type) {
      if (const auto *tex =
              Utils::GetItemPreview(*ctx.sprite_manager, var_type, std::nullopt, 0);
          tex && tex->isValid()) {
        const Utils::FittedRect fit = Utils::FitSpriteInSlot(
            icon_min, icon_max,
            static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
            static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
        dl->AddImage(
            static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
            ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
        drew_sprite = true;
      }
    }
    if (!drew_sprite) {
      const ImVec2 gsz = ImGui::CalcTextSize(ICON_FA_CUBE);
      dl->AddText(
          ImVec2(std::floor(t_min.x + (kTileSz - gsz.x) * 0.5f),
                 std::floor(t_min.y + (kTileSz - gsz.y) * 0.5f)),
          ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText()),
          ICON_FA_CUBE);
    }

    const std::string tip = std::format("ID: {}", variant_id);
    setPropertyTooltipOnHover(tip);
    ImGui::PopID();

    if (++col >= max_per_row) {
      col = 0;
    }
  }
  ImGui::PopID();
}

void renderTierSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, float label_w, ItemSectionResult &res) {
  ImGui::Separator();
  if (caps.classification > 0u) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string cls =
        std::format("Forge Classification: {}", caps.classification);
    ImGui::TextColored(SemanticColors::MutedText(), "%s", cls.c_str());
  }
  renderLabeledRow("Tier", label_w, [&]() {
    mergeFieldResult(
        res, inputIntRange("##Tier", edit.tier, 0, 255, commit_mode,
                           {.step = 1,
                            .step_fast = 5,
                            .tooltip = "Forge upgrade tier (0-255, OTBM v4+)"}));
  });
}

void renderDoorSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res) {
  if (!caps.is_real_door) {
    return;
  }
  ImGui::Separator();
  int32_t door_val = static_cast<int32_t>(edit.door_id);
  const char *tip = caps.door_id_editable
                        ? "House door identifier (0 = unset, 1-255)"
                        : "Door ID can only be edited on house tiles";
  renderLabeledRow("Door ID", label_w, [&]() {
    const auto field = inputIntRange(
        "##DoorId", door_val, 0,
        static_cast<int32_t>(Services::Properties::kMaxDoorId), commit_mode,
        {.step = 1,
         .step_fast = 10,
         .tooltip = tip,
         .disabled = !caps.door_id_editable,
         .request_focus = (caps.door_id_editable &&
                           ctx.initial_focus == ItemInitialFocus::DoorId)});
    if (field.changed || field.committed) {
      edit.door_id = static_cast<uint32_t>(std::max<int32_t>(0, door_val));
      mergeFieldResult(res, field);
    }
  });
}

void renderTeleportSection(Services::Properties::ItemPropertyEdit &edit,
                           PropertyCommitMode commit_mode,
                           const ItemSectionContext &ctx,
                           ItemSectionResult &res) {
  ImGui::Separator();
  ImGui::TextColored(SemanticColors::HeaderText(), "Teleport Destination");

  const TeleportDestStatus dest_status =
      evaluateTeleportDestination(ctx.map, edit.teleport_dest);
  const bool can_go_to = (dest_status != TeleportDestStatus::Unset &&
                          dest_status != TeleportDestStatus::OutOfBounds);
  const char *disabled_tip =
      (dest_status == TeleportDestStatus::OutOfBounds)
          ? "Destination is outside map bounds"
          : "Set a destination to jump";

  const PositionInputResult pos_res = inputPositionWithPaste(
      edit.teleport_dest,
      {.map_width = ctx.map ? static_cast<uint32_t>(ctx.map->getWidth()) : 0u,
       .map_height = ctx.map ? static_cast<uint32_t>(ctx.map->getHeight()) : 0u,
       .allow_eyedropper = ctx.compact_layout,
       .eyedropper_active = ctx.teleport_picking_active,
       .allow_clear = true,
       .allow_go_to = ctx.compact_layout,
       .can_go_to = can_go_to,
       .go_to_disabled_tooltip = disabled_tip,
       .commit_mode = commit_mode,
       .compact = ctx.compact_layout,
       .focus_x = (ctx.initial_focus == ItemInitialFocus::TeleportX),
       .id_scope = "TeleDest"});

  res.changed |= pos_res.changed;
  res.committed |= pos_res.committed;
  res.go_to_teleport |= pos_res.go_to_requested;
  res.pick_teleport_on_map |= pos_res.pick_on_map_requested;

  ImGui::Spacing();
  if (const auto clicked_pos = renderTeleportPreview(
          edit.teleport_dest,
          {.map = ctx.map,
           .client_data = ctx.client_data,
           .sprite_manager = ctx.sprite_manager,
           .technical_items = ctx.technical_items,
           .state = ctx.teleport_preview_state,
           .picking_active = ctx.teleport_picking_active,
           .compact = ctx.compact_layout});
      clicked_pos.has_value()) {
    edit.teleport_dest = *clicked_pos;
    res.changed = true;
    res.committed = true;
  }

  if (!ctx.compact_layout) {
    ImGui::Spacing();
    const auto btns = renderTeleportActionButtons(ctx.teleport_picking_active,
                                                  can_go_to, disabled_tip);
    res.pick_teleport_on_map |= btns.pick_on_map;
    res.go_to_teleport |= btns.go_to_destination;
  }
}

void renderPodiumSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, ItemSectionResult &res) {
  ImGui::Separator();
  ImGui::TextColored(SemanticColors::HeaderText(), "Podium Outfit");
  ImGui::Spacing();

  if (!ctx.outfit_picker_widget) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    if (caps.podium_omitted_by_format) {
      ImGui::TextColored(
          SemanticColors::WarningText(),
          "Note: Podium outfit is omitted when saving as OTBM v5.");
    }
    ImGui::TextColored(SemanticColors::MutedText(), "Outfit picker unavailable");
    return;
  }

  Domain::PodiumData working = edit.podium.value_or(Domain::PodiumData{});
  const OutfitPickerContext outfit_ctx{
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .app_settings = ctx.app_settings,
  };
  const PodiumOutfitPickerOptions podium_opts{
      .layout = ctx.compact_layout ? OutfitPickerLayout::Compact
                                   : OutfitPickerLayout::Full,
      .preview_size = 0.0f,
      .show_platform_toggle = true,
      .allow_randomize = true,
      .warn_otbm5_omitted = caps.podium_omitted_by_format,
      .id_scope = "ItemPodiumPicker",
  };
  if (ctx.outfit_picker_widget->renderPodium(working, outfit_ctx, podium_opts)) {
    edit.podium = working;
    res.changed = true;
    res.committed = true;
  }
}

} // namespace

ItemSectionResult renderItemPropertySections(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  ItemSectionResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "ItemPropertySections");

  if (ctx.show_header) {
    const ItemHeaderPreviewOverride preview_override =
        buildHeaderPreviewOverride(item, edit, caps);
    renderItemPropertyHeader(item,
                             {.client_data = ctx.client_data,
                              .sprite_manager = ctx.sprite_manager,
                              .technical_items = ctx.technical_items,
                              .app_settings = ctx.app_settings},
                             ctx.header_subtitle, preview_override);
    ImGui::Separator();
  }

  if (ctx.validation && !ctx.validation->issues.empty()) {
    renderValidationBanner(*ctx.validation);
    ImGui::Spacing();
  }

  const float label_w = ctx.compact_layout ? 86.0f : 98.0f;

  // 1. Action ID & Unique ID (always shown)
  renderLabeledRow("Action ID", label_w, [&]() {
    mergeFieldResult(
        res, inputIntRange(
                 "##ActionId", edit.action_id, 0,
                 static_cast<int32_t>(Services::Properties::kMaxActionId),
                 commit_mode,
                 {.step = 1,
                  .step_fast = 100,
                  .tooltip = "Script identifier (0 = unset, 100-65535)",
                  .request_focus =
                      (ctx.initial_focus == ItemInitialFocus::ActionId)}));
  });

  renderLabeledRow("Unique ID", label_w, [&]() {
    mergeFieldResult(
        res, inputIntRange(
                 "##UniqueId", edit.unique_id, 0,
                 static_cast<int32_t>(Services::Properties::kMaxUniqueId),
                 commit_mode,
                 {.step = 1,
                  .step_fast = 100,
                  .tooltip = "Global map identifier (0 = unset, 1000-65535)",
                  .request_focus =
                      (ctx.initial_focus == ItemInitialFocus::UniqueId)}));
  });

  // 2. Count / Charges / Fluid (omitted when none apply)
  renderCountChargesOrFluidSection(edit, caps, commit_mode, ctx, label_w, res);

  // 2b. Rotate-to orientation visual picker
  if (caps.rotate_variants.size() > 1u) {
    renderRotateVariantsSection(item, edit, caps, ctx, res);
  }

  // 3. Forge Classification + Tier (or read-only OTBM v5 format note)
  if (caps.supports_tier) {
    renderTierSection(edit, caps, commit_mode, label_w, res);
  } else if (caps.tier_omitted_by_format && caps.classification > 0u) {
    ImGui::Separator();
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string note = std::format(
        "Forge Classification: {} (Tier omitted in OTBM v5)",
        caps.classification);
    ImGui::TextColored(SemanticColors::MutedText(), "%s", note.c_str());
  }

  // 4. Door ID
  if (caps.is_door) {
    renderDoorSection(edit, caps, commit_mode, ctx, label_w, res);
  }

  // 5. Teleport (inputPositionWithPaste + interactive 7x7 / 5x5 Preview)
  if (caps.is_teleport) {
    renderTeleportSection(edit, commit_mode, ctx, res);
  }

  // 6. Depot Town
  if (caps.is_depot) {
    ImGui::Separator();
    renderLabeledRow("Depot Town", label_w, [&]() {
      if (inputDepotTown("##DepotTown", edit.depot_id, ctx.map)) {
        res.changed = true;
        res.committed = true;
      }
    });
  }

  // 7. Writable / Readable Text
  if (caps.shows_text_section) {
    ImGui::Separator();
    const WritableTextResult txt_res = inputWritableText(
        edit.text,
        {.max_text_len = caps.max_text_len,
         .can_read_text = caps.can_read_text,
         .can_write_text = caps.can_write_text,
         .writable_once = caps.writable_once,
         .allow_dist_read = caps.allow_dist_read,
         .commit_mode = commit_mode,
         .default_height = ctx.compact_layout ? 88.0f : 112.0f,
         .request_focus = (ctx.initial_focus == ItemInitialFocus::Text),
         .id_scope = "ItemWritableText"});
    res.changed |= txt_res.changed;
    res.committed |= txt_res.committed;
    res.multiline_text_active |= txt_res.is_active;
  }

  // 8. Podium
  if (caps.is_podium) {
    renderPodiumSection(edit, caps, ctx, res);
  }

  // 9. Inline Container Grid (ONLY when show_inline_container == true for dockable inspector)
  if (caps.is_container && ctx.show_inline_container) {
    ImGui::Separator();
    res.container_action = renderContainerGrid(
        item,
        {.client_data = ctx.client_data,
         .sprite_manager = ctx.sprite_manager,
         .technical_items = ctx.technical_items},
        {.panel_index = 0u,
         .parent_slot_index = std::nullopt,
         .show_header = true,
         .is_container_active = false,
         .active_slot_index = std::nullopt,
         .use_large_icons = ctx.use_large_container_icons,
         .dockable_mode = true,
         .has_clipboard_contents = ctx.container_has_clipboard,
         .allow_copy_paste = true,
         .allow_drag_drop = true,
         .allow_add_remove = true,
         .capacity_override = caps.container_volume,
         .id_scope = "InlineContainerGrid"});
  }

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
