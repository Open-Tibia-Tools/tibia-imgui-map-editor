#include "UI/Widgets/HotkeyEditorModal.h"

#include "Core/INotificationSink.h"
#include "Services/HotkeyRegistry.h"
#include "UI/Core/ImGuiKeyMap.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>

namespace MapEditor::UI {

namespace SC = SemanticColors;

namespace {

struct VisualKey {
  const char *label = nullptr;
  Core::KeyCode code = Core::KeyCode::None;
  bool is_mod = false;
  Core::KeyMod mod_flag = Core::KeyMod::None;
  float offset = 0.0f;
  float width = 38.0f;
};

struct VisualMouseButton {
  const char *label;
  Core::MouseButton button;
};

constexpr std::array<VisualMouseButton, 5> kMouseButtons = {{
    {"LMB", Core::MouseButton::Left},
    {"RMB", Core::MouseButton::Right},
    {"MMB", Core::MouseButton::Middle},
    {"Mouse4", Core::MouseButton::Button4},
    {"Mouse5", Core::MouseButton::Button5},
}};

constexpr std::array<std::array<VisualKey, 18>, 6> kKeyboardRows = {{
    // Row 0: Function keys
    {{{"Esc", Core::KeyCode::Escape, false, Core::KeyMod::None, 0, 42},
      {"F1", Core::KeyCode::F1, false, Core::KeyMod::None, 20, 38},
      {"F2", Core::KeyCode::F2, false, Core::KeyMod::None, 0, 38},
      {"F3", Core::KeyCode::F3, false, Core::KeyMod::None, 0, 38},
      {"F4", Core::KeyCode::F4, false, Core::KeyMod::None, 0, 38},
      {"F5", Core::KeyCode::F5, false, Core::KeyMod::None, 15, 38},
      {"F6", Core::KeyCode::F6, false, Core::KeyMod::None, 0, 38},
      {"F7", Core::KeyCode::F7, false, Core::KeyMod::None, 0, 38},
      {"F8", Core::KeyCode::F8, false, Core::KeyMod::None, 0, 38},
      {"F9", Core::KeyCode::F9, false, Core::KeyMod::None, 15, 38},
      {"F10", Core::KeyCode::F10, false, Core::KeyMod::None, 0, 38},
      {"F11", Core::KeyCode::F11, false, Core::KeyMod::None, 0, 38},
      {"F12", Core::KeyCode::F12, false, Core::KeyMod::None, 0, 38}}},
    // Row 1: Numbers
    {{{"`", Core::KeyCode::GraveAccent, false, Core::KeyMod::None, 0, 38},
      {"1", Core::KeyCode::Num1, false, Core::KeyMod::None, 0, 38},
      {"2", Core::KeyCode::Num2, false, Core::KeyMod::None, 0, 38},
      {"3", Core::KeyCode::Num3, false, Core::KeyMod::None, 0, 38},
      {"4", Core::KeyCode::Num4, false, Core::KeyMod::None, 0, 38},
      {"5", Core::KeyCode::Num5, false, Core::KeyMod::None, 0, 38},
      {"6", Core::KeyCode::Num6, false, Core::KeyMod::None, 0, 38},
      {"7", Core::KeyCode::Num7, false, Core::KeyMod::None, 0, 38},
      {"8", Core::KeyCode::Num8, false, Core::KeyMod::None, 0, 38},
      {"9", Core::KeyCode::Num9, false, Core::KeyMod::None, 0, 38},
      {"0", Core::KeyCode::Num0, false, Core::KeyMod::None, 0, 38},
      {"-", Core::KeyCode::Minus, false, Core::KeyMod::None, 0, 38},
      {"=", Core::KeyCode::Equal, false, Core::KeyMod::None, 0, 38},
      {"Bksp", Core::KeyCode::Backspace, false, Core::KeyMod::None, 9, 66},
      {"Ins", Core::KeyCode::Insert, false, Core::KeyMod::None, 14, 38},
      {"Hm", Core::KeyCode::Home, false, Core::KeyMod::None, 0, 38},
      {"PU", Core::KeyCode::PageUp, false, Core::KeyMod::None, 0, 38}}},
    // Row 2: QWERTY
    {{{"Tab", Core::KeyCode::Tab, false, Core::KeyMod::None, 0, 56},
      {"Q", Core::KeyCode::Q, false, Core::KeyMod::None, 0, 38},
      {"W", Core::KeyCode::W, false, Core::KeyMod::None, 0, 38},
      {"E", Core::KeyCode::E, false, Core::KeyMod::None, 0, 38},
      {"R", Core::KeyCode::R, false, Core::KeyMod::None, 0, 38},
      {"T", Core::KeyCode::T, false, Core::KeyMod::None, 0, 38},
      {"Y", Core::KeyCode::Y, false, Core::KeyMod::None, 0, 38},
      {"U", Core::KeyCode::U, false, Core::KeyMod::None, 0, 38},
      {"I", Core::KeyCode::I, false, Core::KeyMod::None, 0, 38},
      {"O", Core::KeyCode::O, false, Core::KeyMod::None, 0, 38},
      {"P", Core::KeyCode::P, false, Core::KeyMod::None, 0, 38},
      {"[", Core::KeyCode::LeftBracket, false, Core::KeyMod::None, 0, 38},
      {"]", Core::KeyCode::RightBracket, false, Core::KeyMod::None, 0, 38},
      {"\\", Core::KeyCode::Backslash, false, Core::KeyMod::None, 0, 56},
      {"Del", Core::KeyCode::Delete, false, Core::KeyMod::None, 15, 38},
      {"End", Core::KeyCode::End, false, Core::KeyMod::None, 0, 38},
      {"PD", Core::KeyCode::PageDown, false, Core::KeyMod::None, 0, 38}}},
    // Row 3: ASDF
    {{{"Caps", Core::KeyCode::CapsLock, false, Core::KeyMod::None, 0, 66},
      {"A", Core::KeyCode::A, false, Core::KeyMod::None, 0, 38},
      {"S", Core::KeyCode::S, false, Core::KeyMod::None, 0, 38},
      {"D", Core::KeyCode::D, false, Core::KeyMod::None, 0, 38},
      {"F", Core::KeyCode::F, false, Core::KeyMod::None, 0, 38},
      {"G", Core::KeyCode::G, false, Core::KeyMod::None, 0, 38},
      {"H", Core::KeyCode::H, false, Core::KeyMod::None, 0, 38},
      {"J", Core::KeyCode::J, false, Core::KeyMod::None, 0, 38},
      {"K", Core::KeyCode::K, false, Core::KeyMod::None, 0, 38},
      {"L", Core::KeyCode::L, false, Core::KeyMod::None, 0, 38},
      {";", Core::KeyCode::Semicolon, false, Core::KeyMod::None, 0, 38},
      {"'", Core::KeyCode::Apostrophe, false, Core::KeyMod::None, 0, 38},
      {"Enter", Core::KeyCode::Enter, false, Core::KeyMod::None, 0, 86}}},
    // Row 4: ZXCV + Up arrow
    {{{"Shift", Core::KeyCode::LeftShift, true, Core::KeyMod::Shift, 0, 86},
      {"Z", Core::KeyCode::Z, false, Core::KeyMod::None, 0, 38},
      {"X", Core::KeyCode::X, false, Core::KeyMod::None, 0, 38},
      {"C", Core::KeyCode::C, false, Core::KeyMod::None, 0, 38},
      {"V", Core::KeyCode::V, false, Core::KeyMod::None, 0, 38},
      {"B", Core::KeyCode::B, false, Core::KeyMod::None, 0, 38},
      {"N", Core::KeyCode::N, false, Core::KeyMod::None, 0, 38},
      {"M", Core::KeyCode::M, false, Core::KeyMod::None, 0, 38},
      {",", Core::KeyCode::Comma, false, Core::KeyMod::None, 0, 38},
      {".", Core::KeyCode::Period, false, Core::KeyMod::None, 0, 38},
      {"/", Core::KeyCode::Slash, false, Core::KeyMod::None, 0, 38},
      {"Shift", Core::KeyCode::RightShift, true, Core::KeyMod::Shift, 0, 106},
      {"Up", Core::KeyCode::Up, false, Core::KeyMod::None, 55, 38}}},
    // Row 5: Bottom row + Left/Down/Right arrows
    {{{"Ctrl", Core::KeyCode::LeftControl, true, Core::KeyMod::Control, 0, 56},
      {"Alt", Core::KeyCode::LeftAlt, true, Core::KeyMod::Alt, 0, 56},
      {"Space", Core::KeyCode::Space, false, Core::KeyMod::None, 0, 242},
      {"Alt", Core::KeyCode::RightAlt, true, Core::KeyMod::Alt, 0, 56},
      {"Ctrl", Core::KeyCode::RightControl, true, Core::KeyMod::Control, 0, 56},
      {"<", Core::KeyCode::Left, false, Core::KeyMod::None, 141, 38},
      {"Dn", Core::KeyCode::Down, false, Core::KeyMod::None, 0, 38},
      {">", Core::KeyCode::Right, false, Core::KeyMod::None, 0, 38}}},
}};

constexpr ImVec4 kModBg{0.31f, 0.24f, 0.47f, 0.85f};
constexpr ImVec4 kKeyBg{0.24f, 0.25f, 0.30f, 0.85f};
constexpr ImVec4 kMouseBg{0.18f, 0.38f, 0.42f, 0.85f};

ImVec4 selectedPulseColor(double time_sec) {
  const float pulse =
      0.72f + 0.28f * static_cast<float>(std::sin(time_sec * 5.0));
  return ImVec4(0.16f * pulse, 0.72f * pulse, 0.32f * pulse, 1.0f);
}

} // namespace

void HotkeyEditorModal::open(const Services::HotkeyRegistry &registry) {
  syncFromRegistry(registry);
  should_open_ = true;
}

void HotkeyEditorModal::syncFromRegistry(
    const Services::HotkeyRegistry &registry) {
  const std::string prev_action =
      (selected_index_ >= 0 &&
       static_cast<size_t>(selected_index_) < bindings_.size())
          ? bindings_[static_cast<size_t>(selected_index_)].action_id
          : std::string{};

  bindings_.clear();
  const auto &all = registry.getAllBindings();
  bindings_.reserve(all.size());
  for (const auto &[id, binding] : all) {
    (void)id;
    bindings_.push_back(binding);
  }
  std::sort(bindings_.begin(), bindings_.end(),
            [](const Domain::HotkeyBinding &a, const Domain::HotkeyBinding &b) {
              if (a.category != b.category) {
                return a.category < b.category;
              }
              return a.action_id < b.action_id;
            });

  if (bindings_.empty()) {
    selected_index_ = -1;
    clearPending();
    return;
  }

  int next_index = 0;
  if (!prev_action.empty()) {
    for (size_t i = 0; i < bindings_.size(); ++i) {
      if (bindings_[i].action_id == prev_action) {
        next_index = static_cast<int>(i);
        break;
      }
    }
  }
  selectIndex(next_index);
}

void HotkeyEditorModal::selectIndex(int index) noexcept {
  if (index < 0 || static_cast<size_t>(index) >= bindings_.size()) {
    selected_index_ = -1;
    clearPending();
    return;
  }
  selected_index_ = index;
  const auto &b = bindings_[static_cast<size_t>(index)];
  pending_key_ = b.key;
  pending_mouse_button_ = b.mouse_button;
  pending_mods_ = b.mods;
  pending_is_mouse_ = b.is_mouse;
}

void HotkeyEditorModal::clearPending() noexcept {
  pending_key_ = Core::KeyCode::None;
  pending_mouse_button_ = Core::MouseButton::Left;
  pending_mods_ = Core::KeyMod::None;
  pending_is_mouse_ = false;
}

void HotkeyEditorModal::setPendingKey(Core::KeyCode key,
                                      Core::KeyMod mods) noexcept {
  pending_key_ = key;
  pending_mods_ = mods & Core::kPrimaryMods;
  pending_is_mouse_ = false;
}

void HotkeyEditorModal::setPendingMouse(Core::MouseButton button,
                                        Core::KeyMod mods) noexcept {
  pending_mouse_button_ = button;
  pending_mods_ = mods & Core::kPrimaryMods;
  pending_key_ = Core::KeyCode::None;
  pending_is_mouse_ = true;
}

void HotkeyEditorModal::togglePendingMod(Core::KeyMod mod) noexcept {
  pending_mods_ ^= (mod & Core::kPrimaryMods);
}

std::string HotkeyEditorModal::formatPendingShortcut() const {
  return Core::formatShortcut(pending_key_, pending_mouse_button_,
                              pending_mods_, pending_is_mouse_);
}

Domain::HotkeyBinding HotkeyEditorModal::buildPendingBinding() const {
  Domain::HotkeyBinding binding;
  if (selected_index_ >= 0 &&
      static_cast<size_t>(selected_index_) < bindings_.size()) {
    binding = bindings_[static_cast<size_t>(selected_index_)];
  }
  binding.key = pending_is_mouse_ ? Core::KeyCode::None : pending_key_;
  binding.mouse_button = pending_mouse_button_;
  binding.mods = pending_mods_ & Core::kPrimaryMods;
  binding.is_mouse = pending_is_mouse_;
  return binding;
}

bool HotkeyEditorModal::applyPending(Services::HotkeyRegistry &registry,
                                     Core::INotificationSink *notification_sink) {
  if (selected_index_ < 0 ||
      static_cast<size_t>(selected_index_) >= bindings_.size()) {
    return false;
  }
  if (!pending_is_mouse_ && pending_key_ == Core::KeyCode::None) {
    return false;
  }

  Domain::HotkeyBinding updated = buildPendingBinding();
  bindings_[static_cast<size_t>(selected_index_)] = updated;
  registry.registerBinding(updated);

  if (Services::HotkeyRegistry::saveToUserConfig(registry.getAllBindings())) {
    const std::string shortcut = Services::HotkeyRegistry::formatShortcut(updated);
    Core::notifySuccess(
        notification_sink,
        std::format("Set {} to {}", updated.action_id, shortcut), 2000);
  } else {
    Core::notifyError(notification_sink, "Failed to save hotkeys to file",
                      3000);
  }
  return true;
}

void HotkeyEditorModal::capturePhysicalKeyInput() {
  const ImGuiIO &io = ImGui::GetIO();
  const bool block_nav_capture = ImGui::IsAnyItemActive() || ImGui::IsAnyItemFocused();

  for (int raw = static_cast<int>(ImGuiKey_NamedKey_BEGIN);
       raw < static_cast<int>(ImGuiKey_NamedKey_END); ++raw) {
    const auto im_key = static_cast<ImGuiKey>(raw);
    if (im_key == ImGuiKey_Escape || !ImGui::IsKeyPressed(im_key, false)) {
      continue;
    }
    const Core::KeyCode mapped = fromImGuiKey(im_key);
    if (mapped == Core::KeyCode::None) {
      continue;
    }
    switch (mapped) {
    case Core::KeyCode::LeftControl:
    case Core::KeyCode::RightControl:
      pending_mods_ |= Core::KeyMod::Control;
      break;
    case Core::KeyCode::LeftShift:
    case Core::KeyCode::RightShift:
      pending_mods_ |= Core::KeyMod::Shift;
      break;
    case Core::KeyCode::LeftAlt:
    case Core::KeyCode::RightAlt:
      pending_mods_ |= Core::KeyMod::Alt;
      break;
    case Core::KeyCode::LeftSuper:
    case Core::KeyCode::RightSuper:
      pending_mods_ |= Core::KeyMod::Super;
      break;
    default: {
      if (block_nav_capture &&
          (mapped == Core::KeyCode::Tab || mapped == Core::KeyCode::Enter ||
           mapped == Core::KeyCode::Space)) {
        break;
      }
      Core::KeyMod held = Core::KeyMod::None;
      if (io.KeyCtrl) held |= Core::KeyMod::Control;
      if (io.KeyShift) held |= Core::KeyMod::Shift;
      if (io.KeyAlt) held |= Core::KeyMod::Alt;
      if (io.KeySuper) held |= Core::KeyMod::Super;
      if (held != Core::KeyMod::None) {
        pending_mods_ = held;
      }
      pending_key_ = mapped;
      pending_is_mouse_ = false;
      break;
    }
    }
  }
}

void HotkeyEditorModal::renderActionList(float height) {
  ImGui::BeginChild("##HotkeyList", ImVec2(list_width_, height), true);
  for (size_t i = 0; i < bindings_.size(); ++i) {
    const auto &b = bindings_[i];
    const std::string shortcut = Services::HotkeyRegistry::formatShortcut(b);
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::Selectable("##sel", selected_index_ == static_cast<int>(i), 0,
                          ImVec2(0.0f, 34.0f))) {
      selectIndex(static_cast<int>(i));
    }
    ImGui::SameLine(6.0f);
    ImGui::BeginGroup();
    ImGui::TextUnformatted(b.action_id.c_str());
    const std::string sub = std::format(
        "{} | {}", shortcut.empty() ? "(none)" : shortcut, b.category);
    ImGui::TextColored(SC::InfoText(), "%s", sub.c_str());
    ImGui::EndGroup();
    ImGui::PopID();
  }
  ImGui::EndChild();
}

void HotkeyEditorModal::renderKeyboardPanel(
    float height, const Services::HotkeyRegistry *registry) {
  ImGui::BeginChild("##KeyboardArea", ImVec2(0.0f, height), false);
  ImGui::Indent(10.0f);

  // Legend bar
  ImGui::BeginChild("##LegendBox", ImVec2(-10.0f, 36.0f), true);
  ImGui::TextColored(SC::InfoText(),
                     "Press a physical key or click a button below:");
  ImGui::SameLine(0.0f, 16.0f);
  ImGui::TextColored(SC::SuccessText(), "Green = Selected");
  ImGui::EndChild();

  ImGui::Spacing();

  // Keyboard & mouse grid
  ImGui::BeginChild("##KeyboardGrid", ImVec2(-10.0f, 290.0f), true);
  capturePhysicalKeyInput();

  const double now = ImGui::GetTime();
  const ImVec4 active_col = selectedPulseColor(now);
  int button_id = 0;
  for (const auto &row : kKeyboardRows) {
    ImGui::BeginGroup();
    for (size_t col = 0; col < row.size() && row[col].label != nullptr; ++col) {
      const VisualKey &key = row[col];
      const float ofs = key.offset + (col > 0 ? 3.0f : 0.0f);
      if (col > 0) {
        ImGui::SameLine(0.0f, ofs);
      } else if (ofs >= 1.0f) {
        ImGui::Indent(ofs);
      }

      const bool is_selected =
          key.is_mod ? Core::hasMod(pending_mods_, key.mod_flag)
                     : (!pending_is_mouse_ && pending_key_ == key.code);
      const ImVec4 bg =
          is_selected ? active_col : (key.is_mod ? kModBg : kKeyBg);

      ImGui::PushID(button_id++);
      ImGui::PushStyleColor(ImGuiCol_Button, bg);
      ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(bg));
      if (ImGui::Button(key.label, ImVec2(key.width, 32.0f))) {
        if (key.is_mod) {
          togglePendingMod(key.mod_flag);
        } else {
          pending_key_ = key.code;
          pending_is_mouse_ = false;
        }
      }
      ImGui::PopStyleColor(2);
      ImGui::PopID();
    }
    ImGui::EndGroup();
  }

  ImGui::Spacing();
  ImGui::AlignTextToFramePadding();
  ImGui::TextColored(SC::InfoText(), "Mouse:");
  ImGui::SameLine();
  for (size_t i = 0; i < kMouseButtons.size(); ++i) {
    if (i > 0) {
      ImGui::SameLine();
    }
    const auto &mb = kMouseButtons[i];
    const bool is_selected =
        pending_is_mouse_ && pending_mouse_button_ == mb.button;
    const ImVec4 bg = is_selected ? active_col : kMouseBg;
    ImGui::PushID(1000 + static_cast<int>(i));
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(bg));
    if (ImGui::Button(mb.label, ImVec2(68.0f, 28.0f))) {
      pending_mouse_button_ = mb.button;
      pending_is_mouse_ = true;
    }
    ImGui::PopStyleColor(2);
    ImGui::PopID();
  }

  ImGui::EndChild();

  if (registry && selected_index_ >= 0 &&
      static_cast<size_t>(selected_index_) < bindings_.size()) {
    const auto candidate = buildPendingBinding();
    const std::string conflict = registry->findConflictAction(
        candidate, bindings_[static_cast<size_t>(selected_index_)].action_id);
    if (!conflict.empty()) {
      ImGui::Spacing();
      const std::string warn =
          std::format(ICON_FA_TRIANGLE_EXCLAMATION
                      " Conflicts with action '{}'",
                      conflict);
      ImGui::TextColored(SC::WarningText(), "%s", warn.c_str());
    }
  }

  ImGui::Unindent(10.0f);
  ImGui::EndChild();
}

HotkeyEditorModal::EditResult
HotkeyEditorModal::render(Services::HotkeyRegistry *registry,
                          Core::INotificationSink *notification_sink) {
  EditResult result = EditResult::None;

  if (should_open_) {
    ImGui::OpenPopup(kPopupTitle);
    should_open_ = false;
    is_open_ = true;
  }

  ImVec2 center = ImGui::GetMainViewport()->GetCenter();
  ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(960.0f, 500.0f), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(860.0f, 460.0f),
                                      ImVec2(1400.0f, 820.0f));

  if (!ImGui::BeginPopupModal(kPopupTitle, &is_open_,
                              ImGuiWindowFlags_NoSavedSettings)) {
    if (is_open_) {
      is_open_ = false;
      result = EditResult::Closed;
    }
    return result;
  }

  if (bindings_.empty()) {
    ImGui::TextUnformatted("No hotkeys available.");
    ImGui::Separator();
    const float btn_w = Utils::computeClusterButtonWidth({"Close"}, 96.0f);
    Utils::alignRightCluster(1, btn_w);
    if (Utils::renderSubtleDismissButton("Close", ImVec2(btn_w, 0.0f))) {
      ImGui::CloseCurrentPopup();
      is_open_ = false;
      result = EditResult::Closed;
    }
    ImGui::EndPopup();
    return result;
  }

  const ImGuiStyle &style = ImGui::GetStyle();
  const float footer_h =
      ImGui::GetFrameHeightWithSpacing() + style.ItemSpacing.y * 2.0f;
  const float body_h =
      std::max(180.0f, ImGui::GetContentRegionAvail().y - footer_h);

  renderActionList(body_h);

  // Splitter
  ImGui::SameLine();
  ImGui::Button("##HotkeySplitter", ImVec2(6.0f, body_h));
  if (ImGui::IsItemActive()) {
    list_width_ =
        std::clamp(list_width_ + ImGui::GetIO().MouseDelta.x, 160.0f, 360.0f);
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
  }
  ImGui::SameLine();

  renderKeyboardPanel(body_h, registry);

  // Footer: Pattern A CTA cluster [Apply] [Clear] [Close]
  ImGui::Separator();
  ImGui::Spacing();

  if (selected_index_ >= 0 &&
      static_cast<size_t>(selected_index_) < bindings_.size()) {
    const std::string pending_str = formatPendingShortcut();
    const std::string preview_text = std::format(
        "Editing: {} -> {}",
        bindings_[static_cast<size_t>(selected_index_)].action_id,
        pending_str.empty() ? "(none)" : pending_str);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(preview_text.c_str());
    ImGui::SameLine();
  }

  constexpr const char *kApplyLabel = ICON_FA_CHECK " Apply";
  constexpr const char *kClearLabel = ICON_FA_ERASER " Clear";
  constexpr const char *kCloseLabel = "Close";

  const float btn_w = Utils::computeClusterButtonWidth(
      {kApplyLabel, kClearLabel, kCloseLabel}, 96.0f, 16.0f);
  const float btn_h = ImGui::GetFrameHeight();
  const ImVec2 btn_size(btn_w, btn_h);
  Utils::alignRightCluster(3, btn_w);

  const bool can_apply =
      registry != nullptr && selected_index_ >= 0 &&
      static_cast<size_t>(selected_index_) < bindings_.size() &&
      (pending_is_mouse_ || pending_key_ != Core::KeyCode::None);

  if (Utils::renderAccentButton(kApplyLabel, SC::INFO, btn_size, !can_apply)) {
    if (registry && applyPending(*registry, notification_sink)) {
      result = EditResult::Applied;
    }
  }
  Utils::SetTooltipOnHover("Save this shortcut to the selected action",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  const bool can_clear =
      pending_is_mouse_ || pending_key_ != Core::KeyCode::None ||
      pending_mods_ != Core::KeyMod::None;
  if (Utils::renderNeutralButton(kClearLabel, btn_size, !can_clear)) {
    clearPending();
    result = EditResult::Cleared;
  }
  Utils::SetTooltipOnHover("Clear the pending shortcut",
                           ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::SameLine();
  const bool escape_close =
      ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
      !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  if (Utils::renderSubtleDismissButton(kCloseLabel, btn_size) || escape_close) {
    ImGui::CloseCurrentPopup();
    is_open_ = false;
    result = EditResult::Closed;
  }
  Utils::SetTooltipOnHover("Close keyboard editor (Esc)");

  ImGui::EndPopup();
  return result;
}

} // namespace MapEditor::UI
