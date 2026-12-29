#include "UI/Widgets/Properties/PropertyFormWidgets.h"

#include "Domain/ChunkedMap.h"
#include "Domain/FluidColorMap.h"
#include "Services/Properties/PositionParser.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kMinTextHeight = 72.0f;
constexpr float kMaxTextHeight = 1200.0f;

constexpr std::array<ImVec4, 8> kFluidColors = {{
    {0.25f, 0.26f, 0.30f, 1.0f}, // Other / Ink
    {0.20f, 0.56f, 0.92f, 1.0f}, // Blue
    {0.84f, 0.18f, 0.20f, 1.0f}, // Red
    {0.56f, 0.36f, 0.18f, 1.0f}, // Brown
    {0.26f, 0.74f, 0.28f, 1.0f}, // Green
    {0.92f, 0.80f, 0.20f, 1.0f}, // Yellow
    {0.94f, 0.94f, 0.96f, 1.0f}, // White
    {0.64f, 0.32f, 0.86f, 1.0f}, // Purple
}};

[[nodiscard]] ImVec4 fluidSwatchColor(Domain::FluidColorGroup group) noexcept {
  const auto idx = static_cast<size_t>(group);
  return (idx < kFluidColors.size()) ? kFluidColors[idx] : kFluidColors[0];
}

void drawFluidSwatch(ImDrawList *dl, ImVec2 pos, float sz,
                     std::optional<Domain::FluidColorGroup> group) {
  const ImVec2 max_p(pos.x + sz, pos.y + sz);
  if (group.has_value()) {
    dl->AddRectFilled(pos, max_p, ImGui::ColorConvertFloat4ToU32(fluidSwatchColor(*group)), 2.0f);
  } else {
    dl->AddRectFilled(pos, max_p, ImGui::GetColorU32(ImGuiCol_FrameBg), 2.0f);
    dl->AddLine(pos, max_p, ImGui::GetColorU32(ImGuiCol_Border));
  }
  dl->AddRect(pos, max_p, ImGui::GetColorU32(ImGuiCol_Border), 2.0f);
}

[[nodiscard]] bool renderFluidRow(const char *row_id, std::string_view name,
                                  std::optional<Domain::FluidColorGroup> group,
                                  bool selected) {
  ImGui::PushID(row_id);
  const float line_h = ImGui::GetTextLineHeight();
  const float sz = std::max(10.0f, std::floor(line_h * 0.78f));
  const ImVec2 row_pos = ImGui::GetCursorScreenPos();
  const bool clicked = ImGui::Selectable("##FluidItem", selected);
  const ImVec2 sw_pos(row_pos.x + 2.0f, std::floor(row_pos.y + (line_h - sz) * 0.5f));
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawFluidSwatch(dl, sw_pos, sz, group);
  dl->AddText(ImVec2(sw_pos.x + sz + 6.0f, row_pos.y), ImGui::GetColorU32(ImGuiCol_Text),
              name.data(), name.data() + name.size());
  if (selected) ImGui::SetItemDefaultFocus();
  ImGui::PopID();
  return clicked;
}

[[nodiscard]] std::optional<Domain::Position>
tryParseClipboardPosition(uint32_t map_width, uint32_t map_height) {
  const char *clip = ImGui::GetClipboardText();
  if (!clip || clip[0] == '\0') return std::nullopt;
  return MapEditor::Services::Properties::parsePositionString(
      clip, MapEditor::Services::Properties::PositionParseOptions{
                .max_width = map_width, .max_height = map_height});
}

} // namespace

bool isLastItemHoveredByMouse(ImGuiHoveredFlags extra_flags) noexcept {
  if (ImGui::GetCurrentContext() == nullptr) {
    return false;
  }
  const ImGuiHoveredFlags flags =
      (extra_flags & ~ImGuiHoveredFlags_ForTooltip) |
      ImGuiHoveredFlags_NoNavOverride | ImGuiHoveredFlags_DelayNormal;
  if (!ImGui::IsItemHovered(flags)) {
    return false;
  }
  const ImVec2 mouse = ImGui::GetIO().MousePos;
  if (!ImGui::IsMousePosValid(&mouse)) {
    return false;
  }
  const ImVec2 rmin = ImGui::GetItemRectMin();
  const ImVec2 rmax = ImGui::GetItemRectMax();
  return mouse.x >= rmin.x && mouse.x <= rmax.x && mouse.y >= rmin.y &&
         mouse.y <= rmax.y;
}

void setPropertyTooltipOnHover(std::string_view text,
                               ImGuiHoveredFlags extra_flags) {
  if (text.empty() || !isLastItemHoveredByMouse(extra_flags)) {
    return;
  }
  ImGui::BeginTooltip();
  ImGui::TextUnformatted(text.data(), text.data() + text.size());
  ImGui::EndTooltip();
}

bool isMouseWheelGuardedOnLastItem() noexcept {
  if (ImGui::GetCurrentContext() == nullptr) return false;
  return ImGui::GetIO().MouseWheel != 0.0f &&
         ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride) &&
         !ImGui::IsItemActive();
}

FieldEditResult inputIntRange(const char *label, int32_t &value, int32_t min_val, int32_t max_val,
                              PropertyCommitMode mode, const NumericInputOptions &opts) {
  FieldEditResult res{};
  const int32_t hi = std::max(min_val, max_val);

  if (opts.disabled) ImGui::BeginDisabled(true);
  ImGui::SetNextItemWidth(opts.width > 0.0f ? opts.width : -FLT_MIN);
  if (opts.request_focus) ImGui::SetKeyboardFocusHere();

  ImGui::PushItemFlag(ImGuiItemFlags_LiveEditOnInputScalar, mode == PropertyCommitMode::Buffered);
  int temp = static_cast<int>(value);
  const bool edited = ImGui::InputInt(opts.id_override ? opts.id_override : label, &temp,
                                      opts.step, opts.step_fast, ImGuiInputTextFlags_None);
  ImGui::PopItemFlag();

  const bool wheel_guarded = isMouseWheelGuardedOnLastItem();
  const bool typing = ImGui::IsItemActive() && ImGui::GetIO().WantTextInput;
  const bool deactivated = ImGui::IsItemDeactivatedAfterEdit();

  if (opts.disabled) ImGui::EndDisabled();
  if (opts.tooltip && opts.tooltip[0] != '\0') {
    setPropertyTooltipOnHover(opts.tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
  }
  if (opts.disabled || wheel_guarded) return res;

  auto commit = [&]() {
    value = opts.clamp_on_commit ? std::clamp<int32_t>(temp, min_val, hi) : static_cast<int32_t>(temp);
    res.changed = true;
    res.committed = true;
  };
  if (mode == PropertyCommitMode::Buffered) {
    if (deactivated || (edited && !typing)) commit();
    else if (edited) {
      value = static_cast<int32_t>(temp);
      res.changed = true;
    }
  } else if (edited || deactivated) {
    commit();
  }
  return res;
}

PositionInputResult inputPositionWithPaste(std::optional<Domain::Position> &pos,
                                           const PositionInputOptions &opts) {
  PositionInputResult res{};
  ImGui::PushID(opts.id_scope ? opts.id_scope : "PosInput");

  ImGuiStorage *storage = ImGui::GetStateStorage();
  const ImGuiID focus_key = ImGui::GetID("##AnyCoordFocused");
  const ImGuiID gen_key = ImGui::GetID("##PasteGen");
  const bool was_focused = storage->GetBool(focus_key, false);
  int paste_gen = storage->GetInt(gen_key, 0);

  // Intercept Ctrl+V while any X/Y/Z input is focused before InputInt runs;
  // bumping paste_gen drops the stale InputText buffer cleanly without internals.
  if (was_focused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_V, false)) {
    if (const auto parsed = tryParseClipboardPosition(opts.map_width, opts.map_height)) {
      pos = *parsed;
      storage->SetInt(gen_key, ++paste_gen);
      res.changed = res.committed = res.pasted = true;
    }
  }

  const int32_t max_x = opts.map_width > 0 ? static_cast<int32_t>(opts.map_width - 1u) : Config::Map::MAX_SIZE;
  const int32_t max_y = opts.map_height > 0 ? static_cast<int32_t>(opts.map_height - 1u) : Config::Map::MAX_SIZE;
  int32_t x = pos.has_value() ? pos->x : 0;
  int32_t y = pos.has_value() ? pos->y : 0;
  int32_t z = pos.has_value() ? static_cast<int32_t>(pos->z) : 0;

  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float isp = ImGui::GetStyle().ItemInnerSpacing.x;
  const float fh = ImGui::GetFrameHeight();
  const int btns = 1 + (opts.allow_eyedropper ? 1 : 0) + (opts.allow_clear ? 1 : 0) + (opts.allow_go_to ? 1 : 0);
  const float btns_w = static_cast<float>(btns) * fh + static_cast<float>(std::max(0, btns - 1)) * sp;
  const float avail = ImGui::GetContentRegionAvail().x;
  const bool wrap = opts.compact || (avail < 320.0f);
  const float row_w = wrap ? avail : std::max(160.0f, avail - btns_w - sp);
  const float lbl_w = ImGui::CalcTextSize("X:").x + isp;
  const float z_w = std::clamp(row_w * 0.22f, 44.0f, 58.0f);
  const float xy_w = std::max(54.0f, (row_w - z_w - lbl_w * 3.0f - sp * 2.0f) * 0.5f);

  bool coord_changed = false;
  bool coord_committed = false;
  bool any_focused = false;

  ImGui::PushID(paste_gen);
  auto drawCoord = [&](const char *lbl, const char *id, int32_t &v, int32_t lo, int32_t hi,
                       float w, bool focus, bool same_line) {
    if (same_line) ImGui::SameLine(0.0f, sp);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(lbl);
    ImGui::SameLine(0.0f, isp);
    const auto r = inputIntRange(id, v, lo, hi, opts.commit_mode,
                                 {.step = 0, .step_fast = 0, .width = w, .request_focus = focus});
    any_focused |= ImGui::IsItemActive();
    coord_changed |= r.changed;
    coord_committed |= r.committed;
  };
  drawCoord("X:", "##PosX", x, 0, max_x, xy_w, opts.focus_x, false);
  drawCoord("Y:", "##PosY", y, 0, max_y, xy_w, false, true);
  drawCoord("Z:", "##PosZ", z, static_cast<int32_t>(Config::Map::MIN_FLOOR),
            static_cast<int32_t>(Config::Map::MAX_FLOOR), z_w, false, true);
  ImGui::PopID();
  storage->SetBool(focus_key, any_focused);

  if (coord_changed || coord_committed) {
    pos = Domain::Position{
        x, y, static_cast<int16_t>(std::clamp<int32_t>(z, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR))};
    res.changed = true;
    res.committed |= coord_committed;
  }

  if (!wrap) ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton("PastePos", ICON_FA_PASTE,
                                    "Paste coordinates from clipboard (X, Y, Z / Lua / JSON)")) {
    if (const auto parsed = tryParseClipboardPosition(opts.map_width, opts.map_height)) {
      pos = *parsed;
      storage->SetInt(gen_key, ++paste_gen);
      res.changed = res.committed = res.pasted = true;
    }
  }
  if (opts.allow_eyedropper) {
    ImGui::SameLine(0.0f, sp);
    if (Utils::RenderSquareIconButton("PickOnMap", ICON_FA_EYE_DROPPER,
                                      opts.eyedropper_active ? "Cancel map destination pick"
                                                             : "Pick destination on map",
                                      opts.eyedropper_active, false, SemanticColors::INFO)) {
      res.pick_on_map_requested = true;
    }
  }
  if (opts.allow_clear) {
    ImGui::SameLine(0.0f, sp);
    const bool dis = !pos.has_value();
    if (Utils::RenderSquareIconButton("ClearPos", ICON_FA_XMARK,
                                      dis ? "Destination is already unset" : "Clear destination",
                                      false, dis)) {
      pos.reset();
      storage->SetInt(gen_key, ++paste_gen);
      res.changed = res.committed = res.cleared = true;
    }
  }
  if (opts.allow_go_to) {
    ImGui::SameLine(0.0f, sp);
    const bool dis = !pos.has_value() || !opts.can_go_to;
    if (Utils::RenderSquareIconButton("GoToPos", ICON_FA_LOCATION_CROSSHAIRS,
                                      dis ? opts.go_to_disabled_tooltip : "Go To destination",
                                      false, dis)) {
      res.go_to_requested = true;
    }
  }

  ImGui::PopID();
  return res;
}

bool inputFluidType(const char *label, uint16_t &fluid_type,
                    bool is_fluid_container,
                    Domain::FluidMapping fluid_mapping, float width) {
  const auto valid_fluids = Domain::validFluidTypesForMapping(fluid_mapping);
  bool known = (is_fluid_container && fluid_type == Domain::LIQUID_NONE);
  std::array<char, 64> preview_buf{};
  std::string_view preview_name =
      known ? std::string_view("None")
            : MapEditor::Utils::formatToStack(preview_buf, "Unknown ({})",
                                              fluid_type);
  std::optional<Domain::FluidColorGroup> preview_group;
  for (const auto &entry : valid_fluids) {
    if (entry.id == fluid_type) {
      known = true;
      preview_name = entry.name;
      preview_group = entry.color_group;
      break;
    }
  }

  ImGui::PushID(label);
  const float fh = ImGui::GetFrameHeight();
  const float isp = ImGui::GetStyle().ItemInnerSpacing.x;
  const float avail_w = width > 0.0f ? width : ImGui::GetContentRegionAvail().x;
  const float combo_w = std::max(60.0f, avail_w - fh - isp);

  ImGui::SetNextItemWidth(combo_w);
  bool changed = false;
  const bool open = ImGui::BeginCombo("##FluidCombo", preview_name.data());
  const bool wheel_guarded = isMouseWheelGuardedOnLastItem();
  if (open) {
    if (is_fluid_container &&
        renderFluidRow("none", "None", std::nullopt, fluid_type == Domain::LIQUID_NONE) &&
        !wheel_guarded && fluid_type != Domain::LIQUID_NONE) {
      fluid_type = Domain::LIQUID_NONE;
      changed = true;
    }
    for (const auto &entry : valid_fluids) {
      ImGui::PushID(static_cast<int>(entry.id));
      if (renderFluidRow("fluid", entry.name, entry.color_group, fluid_type == entry.id) &&
          !wheel_guarded && fluid_type != entry.id) {
        fluid_type = entry.id;
        changed = true;
      }
      ImGui::PopID();
    }
    if (!known) {
      std::array<char, 48> fallback_buf{};
      const std::string_view fallback = MapEditor::Utils::formatToStack(
          fallback_buf, "Unknown ({})", fluid_type);
      (void)renderFluidRow("unknown", fallback, std::nullopt, true);
    }
    ImGui::EndCombo();
  }

  // Fluid color swatch on the right side of the dropdown so combo left-aligns with Action/Unique ID
  ImGui::SameLine(0.0f, isp);
  const ImVec2 sw_min = ImGui::GetCursorScreenPos();
  ImGui::Dummy(ImVec2(fh, fh));
  drawFluidSwatch(ImGui::GetWindowDrawList(), ImVec2(sw_min.x + 3.0f, sw_min.y + 3.0f),
                  std::max(8.0f, fh - 6.0f), preview_group);
  setPropertyTooltipOnHover(preview_name);
  ImGui::PopID();
  return changed;
}

bool inputDepotTown(const char *label, uint32_t &depot_id, const Domain::ChunkedMap *map, float width) {
  bool found = (depot_id == 0u);
  std::array<char, 128> preview_buf{};
  std::string_view preview =
      (depot_id == 0u)
          ? std::string_view("No Town")
          : MapEditor::Utils::formatToStack(
                preview_buf, "Undefined Town (id:{})", depot_id);
  if (map && depot_id > 0u) {
    for (const auto &town : map->getTowns()) {
      if (town.id == depot_id) {
        found = true;
        preview = MapEditor::Utils::formatToStack(
            preview_buf, "{} (ID: {})", town.name, town.id);
        break;
      }
    }
  }

  ImGui::SetNextItemWidth(width > 0.0f ? width : -FLT_MIN);
  bool changed = false;
  const bool open = ImGui::BeginCombo(label, preview.data());
  const bool wheel_guarded = isMouseWheelGuardedOnLastItem();
  if (open) {
    if (map) {
      for (const auto &town : map->getTowns()) {
        ImGui::PushID(static_cast<int>(town.id));
        const bool sel = (depot_id == town.id);
        std::array<char, 128> lbl_buf{};
        const std::string_view lbl = MapEditor::Utils::formatToStack(
            lbl_buf, "{} (ID: {})", town.name, town.id);
        if (ImGui::Selectable(lbl.data(), sel) && !wheel_guarded && !sel) {
          depot_id = town.id;
          changed = true;
        }
        if (sel) ImGui::SetItemDefaultFocus();
        ImGui::PopID();
      }
    }
    if (!found) {
      std::array<char, 64> undef_buf{};
      const std::string_view undef = MapEditor::Utils::formatToStack(
          undef_buf, "Undefined Town (id:{})", depot_id);
      (void)ImGui::Selectable(undef.data(), true);
      ImGui::SetItemDefaultFocus();
    }
    ImGui::Separator();
    const bool is_none = (depot_id == 0u);
    if (ImGui::Selectable("No Town", is_none) && !wheel_guarded && !is_none) {
      depot_id = 0u;
      changed = true;
    }
    if (is_none) ImGui::SetItemDefaultFocus();
    ImGui::EndCombo();
  }
  return changed;
}

WritableTextResult inputWritableText(std::string &text, const WritableTextOptions &opts) {
  WritableTextResult res{};
  ImGui::PushID(opts.id_scope ? opts.id_scope : "WritableText");

  const char *status_icon = ICON_FA_CIRCLE_INFO;
  const char *status_label = "Not readable in-game";
  const char *status_tooltip =
      "This item is not marked readable or writable in client/items data, but contains saved text.";
  if (opts.can_write_text) {
    status_icon = ICON_FA_PEN;
    status_label = "Editable in-game";
    status_tooltip = "Players can read and edit this item's text in-game (writeable=1).";
  } else if (opts.writable_once) {
    status_icon = ICON_FA_PEN_TO_SQUARE;
    status_label = "Write-once in-game";
    status_tooltip =
        "Players can write once in-game, then it becomes read-only (writeOnce).";
  } else if (opts.can_read_text || opts.allow_dist_read) {
    status_icon = ICON_FA_EYE;
    status_label = "Read-only in-game";
    status_tooltip =
        "Players can read this text in-game but cannot edit it (readable / allowDistRead). You can still edit the initial text here.";
  }

  const float title_w = ImGui::CalcTextSize("Text").x;
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SemanticColors::HeaderText(), "Text");
  {
    Typography::ScopedFont small_f(Typography::Role::Small);
    std::array<char, 64> status_buf{};
    const std::string_view status_txt = MapEditor::Utils::formatToStack(
        status_buf, "{} {}", status_icon, status_label);
    std::array<char, 48> cnt_buf{};
    const std::string_view cnt =
        (opts.max_text_len > 0u)
            ? MapEditor::Utils::formatToStack(cnt_buf, "{} / {}", text.size(),
                                              opts.max_text_len)
            : MapEditor::Utils::formatToStack(cnt_buf, "{} chars", text.size());
    const float status_w =
        ImGui::CalcTextSize(status_txt.data(), status_txt.data() + status_txt.size()).x;
    const float cnt_w = ImGui::CalcTextSize(cnt.data(), cnt.data() + cnt.size()).x;
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    const float avail_after_title =
        std::max(0.0f, ImGui::GetContentRegionAvail().x - title_w - sp);
    const bool status_fits_same_line =
        (avail_after_title >= status_w + cnt_w + sp * 2.0f);

    if (status_fits_same_line) {
      ImGui::SameLine(0.0f, sp);
      ImGui::AlignTextToFramePadding();
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(status_txt.data(),
                             status_txt.data() + status_txt.size());
      ImGui::PopStyleColor();
      setPropertyTooltipOnHover(status_tooltip);
    }

    ImGui::SameLine();
    const float avail_x = ImGui::GetContentRegionAvail().x;
    if (avail_x > cnt_w) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail_x - cnt_w);
    }
    ImGui::AlignTextToFramePadding();
    const ImVec4 col = (text.size() > Services::Properties::kMaxOtbmTextLength)
                           ? SemanticColors::DangerText()
                           : ((opts.max_text_len > 0u && text.size() > opts.max_text_len)
                                  ? SemanticColors::WarningText()
                                  : SemanticColors::MutedText());
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::TextUnformatted(cnt.data(), cnt.data() + cnt.size());
    ImGui::PopStyleColor();

    if (!status_fits_same_line) {
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(status_txt.data(),
                             status_txt.data() + status_txt.size());
      ImGui::PopStyleColor();
      setPropertyTooltipOnHover(status_tooltip);
    }
  }

  ImGuiStorage *storage = ImGui::GetStateStorage();
  const ImGuiID h_key = ImGui::GetID("##TextHeight");
  const float min_h = std::max(kMinTextHeight, opts.default_height);
  const float stored_h = storage->GetFloat(h_key, 0.0f);
  float height = min_h;
  if (stored_h > 0.0f) {
    height = std::clamp(stored_h, min_h, kMaxTextHeight);
  } else if (opts.fill_available_height) {
    const float fill_h = std::floor(
        ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ItemSpacing.y - 6.0f);
    height = std::clamp(std::max(min_h, fill_h), min_h, kMaxTextHeight);
  }

  if (opts.request_focus) ImGui::SetKeyboardFocusHere();
  const ImGuiInputTextFlags text_flags =
      ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_WordWrap;
  const bool edited = ImGui::InputTextMultiline("##TextBody", &text, ImVec2(-FLT_MIN, height),
                                                text_flags);
  res.is_active = ImGui::IsItemActive();
  const bool deactivated = ImGui::IsItemDeactivatedAfterEdit();
  res.changed = (opts.commit_mode == PropertyCommitMode::Buffered) ? (edited || deactivated) : deactivated;
  res.committed = deactivated;

  ImGui::InvisibleButton("##ResizeText", ImVec2(-FLT_MIN, 5.0f));
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride) || ImGui::IsItemActive()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  }
  if (ImGui::IsItemActive()) {
    storage->SetFloat(h_key, std::clamp(height + ImGui::GetIO().MouseDelta.y, min_h, kMaxTextHeight));
  }
  ImGui::PopID();
  return res;
}

bool inputDirectionCombo(const char *label, int32_t &direction, float width) {
  direction = std::clamp<int32_t>(direction, 0, 3);
  ImGui::SetNextItemWidth(width > 0.0f ? width : -FLT_MIN);
  const int cur = static_cast<int>(direction);
  const bool open = ImGui::BeginCombo(label, kDirectionLabels[cur]);
  const bool wheel_guarded = isMouseWheelGuardedOnLastItem();
  bool changed = false;
  if (open) {
    for (int i = 0; i < static_cast<int>(kDirectionLabels.size()); ++i) {
      ImGui::PushID(i);
      const bool sel = (i == cur);
      if (ImGui::Selectable(kDirectionLabels[i], sel) && !wheel_guarded && !sel) {
        direction = i;
        changed = true;
      }
      if (sel) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }
  return changed;
}

void renderValidationBanner(std::span<const Services::Properties::PropertyValidationIssue> issues) {
  if (issues.empty()) return;
  const bool has_error = std::ranges::any_of(issues, [](const auto &i) { return i.isError(); });
  const ImVec4 accent = has_error ? SemanticColors::DANGER : SemanticColors::WARNING;
  ImGui::PushStyleColor(ImGuiCol_ChildBg, SemanticColors::BadgeBg(accent));
  ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(accent.x, accent.y, accent.z, 0.55f));
  if (ImGui::BeginChild("##ValidationBanner", ImVec2(-FLT_MIN, 0.0f),
                        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY)) {
    Typography::ScopedFont small_f(Typography::Role::Small);
    for (size_t i = 0; i < issues.size(); ++i) {
      ImGui::PushID(static_cast<int>(i));
      const auto &issue = issues[i];
      ImGui::PushStyleColor(ImGuiCol_Text, issue.isError() ? SemanticColors::DangerText()
                                                           : SemanticColors::WarningText());
      ImGui::TextWrapped("%s %s", issue.isError() ? ICON_FA_CIRCLE_EXCLAMATION : ICON_FA_TRIANGLE_EXCLAMATION,
                         issue.message.c_str());
      ImGui::PopStyleColor();
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleColor(2);
}

void renderValidationBanner(const Services::Properties::ValidationResult &validation) {
  renderValidationBanner(std::span{validation.issues});
}

} // namespace MapEditor::UI::Properties
