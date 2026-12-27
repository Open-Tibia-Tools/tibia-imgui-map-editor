#include "UI/Widgets/Properties/ItemPropertySections.h"

#include "Domain/ChunkedMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Properties/PropertyTypes.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Widgets/Outfit/OutfitPickerWidget.h"
#include "UI/Widgets/Properties/CompactItemSummarySections.h"
#include "UI/Widgets/Properties/PropertyHeaderWidget.h"
#include "UI/Widgets/Properties/TeleportPreviewWidget.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <concepts>
#include <imgui.h>
#include <optional>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

namespace SC = SemanticColors;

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

void renderCountChargesOrFluidSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res) {
  if (caps.isFluidOrSplash()) {
    renderLabeledRow("Fluid Type", label_w, [&]() {
      if (inputFluidType("##FluidType", edit.fluid_type,
                         caps.is_fluid_container, caps.fluid_mapping)) {
        res.changed = true;
        res.committed = true;
      }
    });
    return;
  }

  if (caps.has_charges) {
    std::array<char, 64> tip_buf{};
    const std::string_view tip = MapEditor::Utils::formatToStack(
        tip_buf, "Item charges (0 = none, 1-{})", caps.max_count_or_charges);
    renderLabeledRow("Charges", label_w, [&]() {
      mergeFieldResult(
          res, inputIntRange(
                   "##Charges", edit.charges, 0,
                   static_cast<int32_t>(caps.max_count_or_charges), commit_mode,
                   {.step = 1, .step_fast = 10, .tooltip = tip.data(),
                    .request_focus = (ctx.initial_focus == ItemInitialFocus::CountOrCharges)}));
    });
    return;
  }

  if (caps.is_stackable) {
    renderLabeledRow("Count", label_w, [&]() {
      mergeFieldResult(
          res, inputIntRange(
                   "##Count", edit.count,
                   static_cast<int32_t>(Services::Properties::kMinStackCount),
                   static_cast<int32_t>(Services::Properties::kMaxStackCount),
                   commit_mode,
                   {.step = 1, .step_fast = 10, .tooltip = "Stack count (1-100)",
                    .request_focus = (ctx.initial_focus == ItemInitialFocus::CountOrCharges)}));
    });
  }
}

void drawRotateVariantTiles(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, float tile_sz, ItemSectionResult &res) {
  const uint32_t active_sid =
      (edit.server_id != 0u) ? static_cast<uint32_t>(edit.server_id)
                             : item.getServerId();
  const SlotChromeColors slot_colors = resolveSlotChromeColors();
  const float tile_pad = (slot_colors.style == Core::SlotStyle::Sunken)
                             ? 2.0f
                             : (tile_sz >= 36.0f ? 4.0f : 3.0f);
  constexpr float kGap = 4.0f;
  const float start_x = ImGui::GetCursorPosX();
  const float avail_w = std::max(tile_sz, ImGui::GetContentRegionAvail().x);
  const int max_per_row = std::max(
      1, static_cast<int>(std::floor((avail_w + kGap) / (tile_sz + kGap))));
  ImDrawList *dl = ImGui::GetWindowDrawList();

  ImGui::PushID("RotateVariants");
  int col = 0;
  for (size_t i = 0u; i < caps.rotate_variants.size(); ++i) {
    const uint16_t variant_id = caps.rotate_variants[i];
    if (col > 0) {
      ImGui::SameLine(0.0f, kGap);
    } else if (i > 0u) {
      ImGui::SetCursorPosX(start_x);
    }

    ImGui::PushID(static_cast<int>(i));
    const ImVec2 t_min = ImGui::GetCursorScreenPos();
    const ImVec2 t_max(t_min.x + tile_sz, t_min.y + tile_sz);
    if (ImGui::InvisibleButton("##RotTile", ImVec2(tile_sz, tile_sz))) {
      if (edit.server_id != variant_id) {
        edit.server_id = variant_id;
        res.changed = true;
        res.committed = true;
      }
    }
    const bool selected = (active_sid == variant_id);
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

    drawSpriteSlotChrome(dl, t_min, t_max,
                         {.selected = selected, .hovered = hovered},
                         &slot_colors);

    const Domain::ItemType *var_type =
        ctx.client_data ? ctx.client_data->getItemTypeByServerId(variant_id)
                        : nullptr;
    const ImVec2 icon_min(std::floor(t_min.x + tile_pad),
                          std::floor(t_min.y + tile_pad));
    const ImVec2 icon_max(std::floor(t_max.x - tile_pad),
                          std::floor(t_max.y - tile_pad));
    renderItemSlotIcon(
        dl, var_type, std::nullopt, icon_min, icon_max,
        {.client_data = ctx.client_data,
         .sprite_manager = ctx.sprite_manager,
         .technical_items = ctx.technical_items});

    std::array<char, 24> tip_buf{};
    setPropertyTooltipOnHover(
        MapEditor::Utils::formatToStack(tip_buf, "ID: {}", variant_id));
    ImGui::PopID();

    if (++col >= max_per_row) {
      col = 0;
    }
  }
  ImGui::PopID();
}

void renderRotateVariantsSection(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx, float label_w, ItemSectionResult &res) {
  if (caps.rotate_variants.size() <= 1u) {
    return;
  }
  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  if (ctx.compact_layout) {
    renderLabeledRow("Rotate", label_w, [&]() {
      drawRotateVariantTiles(item, edit, caps, ctx, 32.0f, res);
    });
    return;
  }

  ImGui::TextColored(SC::HeaderText(), "Rotate to");
  drawRotateVariantTiles(item, edit, caps, ctx, 40.0f, res);
}

void renderTierSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, float label_w, ItemSectionResult &res) {
  if (caps.classification > 0u) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 48> cls_buf{};
    const std::string_view cls = MapEditor::Utils::formatToStack(
        cls_buf, "Forge Classification: {}", caps.classification);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
    ImGui::TextUnformatted(cls.data(), cls.data() + cls.size());
    ImGui::PopStyleColor();
  }
  renderLabeledRow("Tier", label_w, [&]() {
    mergeFieldResult(
        res, inputIntRange("##Tier", edit.tier, 0,
                           Services::Properties::kMaxItemTier, commit_mode,
                           {.step = 1,
                            .step_fast = 5,
                            .tooltip = "Forge upgrade tier (0-255)"}));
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
                           const ItemSectionContext &ctx, float label_w,
                           ItemSectionResult &res) {
  if (ctx.compact_layout) {
    renderCompactTeleportDestination(edit, commit_mode, ctx, label_w, res);
    return;
  }

  ImGui::TextColored(SC::HeaderText(), "Teleport Destination");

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
       .allow_eyedropper = false, .eyedropper_active = ctx.teleport_picking_active,
       .allow_clear = true, .allow_go_to = false, .can_go_to = can_go_to,
       .go_to_disabled_tooltip = disabled_tip, .commit_mode = commit_mode,
       .compact = false, .focus_x = (ctx.initial_focus == ItemInitialFocus::TeleportX),
       .id_scope = "TeleDest"});

  res.changed |= pos_res.changed;
  res.committed |= pos_res.committed;
  res.go_to_teleport |= pos_res.go_to_requested;
  res.pick_teleport_on_map |= pos_res.pick_on_map_requested;

  ImGui::Spacing();
  renderTeleportPreview(edit.teleport_dest,
                        {.map = ctx.map, .provider = ctx.teleport_preview_provider,
                         .state = ctx.teleport_preview_state,
                         .picking_active = ctx.teleport_picking_active,
                         .compact = false});

  ImGui::Spacing();
  const auto btns = renderTeleportActionButtons(ctx.teleport_picking_active,
                                                can_go_to, disabled_tip);
  res.pick_teleport_on_map |= btns.pick_on_map;
  res.go_to_teleport |= btns.go_to_destination;
}

void renderPodiumOmittedNotice(std::string_view reason, bool compact) {
  if (!compact) {
    ImGui::TextColored(SC::HeaderText(), "Podium Outfit");
    ImGui::Spacing();
  }
  const ImVec4 accent = SC::WARNING;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, SC::BadgeBg(accent));
  ImGui::PushStyleColor(ImGuiCol_Border,
                        ImVec4(accent.x, accent.y, accent.z, 0.55f));
  if (ImGui::BeginChild("##PodiumOmittedBanner", ImVec2(-FLT_MIN, 0.0f),
                        ImGuiChildFlags_Borders |
                            ImGuiChildFlags_AutoResizeY)) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::WarningText());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(ICON_FA_TRIANGLE_EXCLAMATION);
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextUnformatted(reason.data(), reason.data() + reason.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  }
  ImGui::EndChild();
  ImGui::PopStyleColor(2);
}

void renderPodiumLookTypeExRow(Domain::PodiumData &working,
                               PropertyCommitMode commit_mode,
                               const ItemSectionContext &ctx, float label_w,
                               bool &out_changed, bool &out_committed) {
  const float frame_h = ImGui::GetFrameHeight();
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const char *lbl = ctx.compact_layout ? "LookTypeEx" : "Item LookTypeEx";
  renderLabeledRow(lbl, label_w, [&]() {
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float input_w = std::max(72.0f, avail_w - frame_h - sp);
    int32_t ex_val = static_cast<int32_t>(working.look_type_ex);
    const auto field = inputIntRange(
        "##PodiumLookTypeEx", ex_val, 0, Services::Properties::kMaxOutfitLook,
        commit_mode,
        {.step = 1,
         .step_fast = 10,
         .width = input_w,
         .tooltip =
             "Item appearance ID displayed on the podium instead of LookType "
             "(0 = use outfit LookType; Canary AttributeMap 128)"});
    if (field.changed || field.committed) {
      working.look_type_ex = static_cast<uint16_t>(
          std::clamp<int32_t>(ex_val, 0, Services::Properties::kMaxOutfitLook));
      out_changed |= field.changed;
      out_committed |= field.committed;
    }
    ImGui::SameLine(0.0f, sp);
    if (Utils::RenderSquareIconButton(
            "ClearLookTypeEx", ICON_FA_XMARK,
            working.look_type_ex == 0u ? "Item LookTypeEx is already 0"
                                       : "Clear Item LookTypeEx (set to 0)",
            false, working.look_type_ex == 0u)) {
      working.look_type_ex = 0u;
      out_changed = true;
      out_committed = true;
    }
  });

  if (working.look_type_ex > 0u) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const Domain::ItemType *ex_type = nullptr;
    if (ctx.client_data) {
      ex_type = ctx.client_data->getItemTypeByClientId(working.look_type_ex);
      if (!ex_type) {
        ex_type = ctx.client_data->getItemTypeByServerId(working.look_type_ex);
      }
    }
    const float indent_x = ImGui::GetCursorPosX() + label_w;
    if (ex_type && !ex_type->name.empty()) {
      ImGui::SetCursorPosX(indent_x);
      ImGui::PushStyleColor(ImGuiCol_Text, SC::MutedText());
      ImGui::TextUnformatted(ex_type->name.data(),
                             ex_type->name.data() + ex_type->name.size());
      ImGui::PopStyleColor();
    }
    if (working.look_type_ex == 35105u) {
      ImGui::SetCursorPosX(indent_x);
      ImGui::TextColored(
          SC::InfoText(),
          ICON_FA_CIRCLE_INFO " Canary remaps Tantugly LookTypeEx 35105 -> 39003.");
    }
  }
}

void renderPodiumSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    float label_w, ItemSectionResult &res) {
  Domain::PodiumData working =
      edit.podium.value_or(defaultPodiumForCapabilities(caps));
  bool pod_changed = false;
  bool pod_committed = false;

  if (ctx.compact_layout) {
    renderCompactPodiumSummary(edit, ctx, label_w);
    renderLabeledRow("Platform", label_w, [&]() {
      if (ImGui::Checkbox("Show Platform##CompactPodPlatform",
                          &working.show_platform)) {
        pod_changed = true;
        pod_committed = true;
      }
    });
    if (caps.podium_supports_look_type_ex) {
      renderPodiumLookTypeExRow(working, commit_mode, ctx, label_w, pod_changed,
                                pod_committed);
    }
    if (pod_changed || pod_committed) {
      edit.podium = working;
      res.changed |= pod_changed;
      res.committed |= pod_committed;
    }
    return;
  }

  ImGui::TextColored(SC::HeaderText(), "Podium Outfit");
  ImGui::Spacing();

  if (caps.podium_supports_look_type_ex) {
    renderPodiumLookTypeExRow(working, commit_mode, ctx, label_w, pod_changed,
                              pod_committed);
    ImGui::Spacing();
  }

  if (ctx.outfit_picker_widget) {
    const OutfitPickerContext outfit_ctx{.client_data = ctx.client_data,
                                         .sprite_manager = ctx.sprite_manager,
                                         .app_settings = ctx.app_settings};
    const PodiumOutfitPickerOptions podium_opts{
        .layout = OutfitPickerLayout::Full, .preview_size = 0.0f,
        .show_platform_toggle = true, .allow_randomize = true,
        .warn_otbm5_omitted = false, .id_scope = "ItemPodiumPicker"};
    if (ctx.outfit_picker_widget->renderPodium(working, outfit_ctx, podium_opts)) {
      pod_changed = pod_committed = true;
    }
  } else {
    renderLabeledRow("LookType", label_w, [&]() {
      int32_t lt = static_cast<int32_t>(working.look_type);
      const auto field = inputIntRange("##PodiumLookTypeFallback", lt, 0,
                                       Services::Properties::kMaxOutfitLook,
                                       commit_mode, {.step = 1, .step_fast = 10});
      if (field.changed || field.committed) {
        working.look_type = static_cast<uint16_t>(
            std::clamp<int32_t>(lt, 0, Services::Properties::kMaxOutfitLook));
        pod_changed |= field.changed;
        pod_committed |= field.committed;
      }
    });
    renderLabeledRow("Direction", label_w, [&]() {
      int32_t dir_val = static_cast<int32_t>(working.direction & 3u);
      if (inputDirectionCombo("##PodiumDirFallback", dir_val)) {
        working.direction = static_cast<uint8_t>(std::clamp(dir_val, 0, 3));
        pod_changed = pod_committed = true;
      }
    });
    renderLabeledRow("Platform", label_w, [&]() {
      if (ImGui::Checkbox("Show Platform##PodiumPlatformFallback", &working.show_platform)) {
        pod_changed = pod_committed = true;
      }
    });
  }

  if (pod_changed || pod_committed) {
    edit.podium = working;
    res.changed |= pod_changed;
    res.committed |= pod_committed;
  }
}

[[nodiscard]] float computeItemSectionLabelWidth(
    const Services::Properties::ItemPropertyCapabilities &caps,
    const ItemSectionContext &ctx) {
  float max_w = std::max(ImGui::CalcTextSize("Action ID").x,
                         ImGui::CalcTextSize("Unique ID").x);
  auto consider = [&](const char *lbl) {
    max_w = std::max(max_w, ImGui::CalcTextSize(lbl).x);
  };
  if (caps.isFluidOrSplash()) consider("Fluid Type");
  else if (caps.has_charges) consider("Charges");
  else if (caps.is_stackable) consider("Count");
  if (caps.rotate_variants.size() > 1u && ctx.compact_layout) consider("Rotate");
  if (caps.supports_tier) consider("Tier");
  if (caps.is_door && caps.is_real_door) consider("Door ID");
  if (caps.is_teleport && ctx.compact_layout) consider("Destination");
  if (caps.is_depot) consider("Depot Town");
  if (caps.is_podium) {
    if (ctx.compact_layout) { consider("Outfit"); consider("Platform"); }
    if (caps.podium_supports_look_type_ex) {
      consider(ctx.compact_layout ? "LookTypeEx" : "Item LookTypeEx");
    }
  }
  if (caps.is_container && ctx.compact_layout) consider("Contents");
  return std::max(ctx.compact_layout ? 82.0f : 98.0f,
                  std::ceil(max_w + ImGui::GetStyle().ItemSpacing.x));
}

void renderActionAndUniqueIdRows(Services::Properties::ItemPropertyEdit &edit,
                                 PropertyCommitMode commit_mode,
                                 const ItemSectionContext &ctx, float label_w,
                                 ItemSectionResult &res) {
  renderLabeledRow("Action ID", label_w, [&]() {
    mergeFieldResult(
        res, inputIntRange("##ActionId", edit.action_id, 0,
                           static_cast<int32_t>(Services::Properties::kMaxActionId),
                           commit_mode,
                           {.step = 1, .step_fast = 100,
                            .tooltip = "Script identifier (0 = unset, 100-65535)",
                            .request_focus = (ctx.initial_focus == ItemInitialFocus::ActionId)}));
  });
  renderLabeledRow("Unique ID", label_w, [&]() {
    mergeFieldResult(
        res, inputIntRange("##UniqueId", edit.unique_id, 0,
                           static_cast<int32_t>(Services::Properties::kMaxUniqueId),
                           commit_mode,
                           {.step = 1, .step_fast = 100,
                            .tooltip = "Global map identifier (0 = unset, 1000-65535)",
                            .request_focus = (ctx.initial_focus == ItemInitialFocus::UniqueId)}));
  });
}

void renderWritableTextSection(
    Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx,
    bool is_last_section, ItemSectionResult &res) {
  const WritableTextResult txt_res = inputWritableText(
      edit.text,
      {.max_text_len = caps.max_text_len, .can_read_text = caps.can_read_text,
       .can_write_text = caps.can_write_text, .writable_once = caps.writable_once,
       .allow_dist_read = caps.allow_dist_read, .commit_mode = commit_mode,
       .default_height = ctx.compact_layout ? 160.0f : 220.0f,
       .fill_available_height = is_last_section,
       .request_focus = (ctx.initial_focus == ItemInitialFocus::Text),
       .id_scope = "ItemWritableText"});
  res.changed |= txt_res.changed;
  res.committed |= txt_res.committed;
  res.multiline_text_active |= txt_res.is_active;
}

} // namespace

Domain::PodiumData defaultPodiumForCapabilities(
    const Services::Properties::ItemPropertyCapabilities &caps) noexcept {
  Domain::PodiumData pod{};
  pod.direction = static_cast<uint8_t>(caps.default_podium_direction & 3u);
  pod.show_platform = true;
  return pod;
}

ItemSectionResult renderItemPropertySections(
    const Domain::Item &item, Services::Properties::ItemPropertyEdit &edit,
    const Services::Properties::ItemPropertyCapabilities &caps,
    PropertyCommitMode commit_mode, const ItemSectionContext &ctx) {
  Typography::ScopedFont body_font(Typography::Role::Body);
  ItemSectionResult res{};
  ImGui::PushID(ctx.id_scope ? ctx.id_scope : "ItemPropertySections");

  if (ctx.show_header) {
    renderItemPropertyHeader(
        item, {.client_data = ctx.client_data, .sprite_manager = ctx.sprite_manager,
               .technical_items = ctx.technical_items, .app_settings = ctx.app_settings},
        ctx.header_subtitle, buildHeaderPreviewOverride(item, edit, caps));
    ImGui::Separator();
  }
  if (ctx.validation && !ctx.validation->issues.empty()) {
    renderValidationBanner(*ctx.validation);
    ImGui::Spacing();
  }

  const float label_w = computeItemSectionLabelWidth(caps, ctx);
  renderActionAndUniqueIdRows(edit, commit_mode, ctx, label_w, res);

  if (caps.isFluidOrSplash() || caps.has_charges || caps.is_stackable) {
    ImGui::Separator();
    renderCountChargesOrFluidSection(edit, caps, commit_mode, ctx, label_w, res);
  }
  if (caps.rotate_variants.size() > 1u) {
    ImGui::Separator();
    renderRotateVariantsSection(item, edit, caps, ctx, label_w, res);
  }
  if (caps.supports_tier) {
    ImGui::Separator();
    renderTierSection(edit, caps, commit_mode, label_w, res);
  }
  if (caps.is_door && caps.is_real_door) {
    ImGui::Separator();
    renderDoorSection(edit, caps, commit_mode, ctx, label_w, res);
  }
  if (caps.is_teleport) {
    ImGui::Separator();
    renderTeleportSection(edit, commit_mode, ctx, label_w, res);
  }
  if (caps.is_depot) {
    ImGui::Separator();
    renderLabeledRow("Depot Town", label_w, [&]() {
      if (inputDepotTown("##DepotTown", edit.depot_id, ctx.map)) {
        res.changed = res.committed = true;
      }
    });
  }

  const bool has_podium_omitted = !caps.is_podium &&
                                  caps.podium_omitted_by_format &&
                                  !caps.podium_omitted_reason.empty();
  const bool has_compact_container = caps.is_container && ctx.compact_layout;

  if (caps.shows_text_section) {
    ImGui::Separator();
    const bool is_last_section =
        !caps.is_podium && !has_podium_omitted && !has_compact_container;
    renderWritableTextSection(edit, caps, commit_mode, ctx, is_last_section, res);
  }
  if (caps.is_podium) {
    ImGui::Separator();
    renderPodiumSection(edit, caps, commit_mode, ctx, label_w, res);
  } else if (has_podium_omitted) {
    ImGui::Separator();
    renderPodiumOmittedNotice(caps.podium_omitted_reason, ctx.compact_layout);
  }
  if (has_compact_container) {
    ImGui::Separator();
    renderCompactContainerSummary(item, caps, ctx, label_w, res);
  }

  ImGui::PopID();
  return res;
}

} // namespace MapEditor::UI::Properties
