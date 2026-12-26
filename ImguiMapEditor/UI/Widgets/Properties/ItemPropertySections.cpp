#include "UI/Widgets/Properties/ItemPropertySections.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include <algorithm>
#include <concepts>
#include <format>
#include <imgui.h>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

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
    return;
  }

  if (ctx.show_disabled_count_fallback) {
    int32_t dummy_count = 1;
    renderLabeledRow("Count", label_w, [&]() {
      (void)inputIntRange(
          "##DisabledCount", dummy_count, 1, 1, commit_mode,
          {.step = 1,
           .step_fast = 1,
           .tooltip = "Item is not stackable",
           .disabled = true});
    });
  }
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
       .allow_eyedropper = true,
       .eyedropper_active = ctx.teleport_picking_active,
       .allow_clear = true,
       .allow_go_to = true,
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
  renderTeleportPreview(
      edit.teleport_dest,
      {.map = ctx.map,
       .client_data = ctx.client_data,
       .sprite_manager = ctx.sprite_manager,
       .technical_items = ctx.technical_items,
       .picking_active = ctx.teleport_picking_active});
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
    renderItemPropertyHeader(item,
                             {.client_data = ctx.client_data,
                              .sprite_manager = ctx.sprite_manager,
                              .technical_items = ctx.technical_items,
                              .app_settings = ctx.app_settings},
                             ctx.header_subtitle);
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

  // 2. Count / Charges / Fluid
  renderCountChargesOrFluidSection(edit, caps, commit_mode, ctx, label_w, res);

  // 3. Forge Classification + Tier
  if (caps.supports_tier) {
    renderTierSection(edit, caps, commit_mode, label_w, res);
  }

  // 4. Door ID
  if (caps.is_door) {
    renderDoorSection(edit, caps, commit_mode, ctx, label_w, res);
  }

  // 5. Teleport (inputPositionWithPaste + FE-3 3x3 Preview)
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
