#include "UI/Dialogs/SetOutfitDialog.h"
#include "Core/OutfitColors.h"
#include "Core/UiAnimationMode.h"
#include "Domain/CreatureType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/SetOutfitDialogInternal.h"
#include "UI/Utils/UIUtils.h"
#include "Utils/StringCopy.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <random>
#include <string>
#include <unordered_map>

namespace MapEditor::UI {
namespace {

using namespace SetOutfitDetail;

constexpr const char *kModalId = "Player & Outfit###SetOutfitModal";
constexpr int kPaletteCount = 19 * 7; // 133
constexpr std::array<const char *, 4> kDirNames = {"North", "East", "South", "West"};

struct SpeedPreset { const char *label; int32_t speed; };
constexpr std::array<SpeedPreset, 6> kSpeedPresets = {{
    {"Lvl 1 (220)", 220}, {"Lvl 50 (318)", 318}, {"Lvl 100 (418)", 418},
    {"Lvl 200 (618)", 618}, {"Haste (650)", 650}, {"GM (1000)", 1000}
}};

} // namespace

void SetOutfitDialog::open(const Domain::PreviewPlayerProfile &current,
                           Services::ClientDataService *client_data,
                           Services::SpriteManager *sprite_manager,
                           ApplyCallback on_apply) {
  draft_profile_ = current;
  draft_profile_.outfit.lookItem = 0;
  draft_profile_.speed = std::clamp(draft_profile_.speed, 10, 1500);
  last_mount_id_ = draft_profile_.outfit.lookMount;
  ::MapEditor::Utils::copyTruncate(nickname_buf_, draft_profile_.nickname.c_str());
  client_data_ = client_data;
  sprite_manager_ = sprite_manager;
  on_apply_ = std::move(on_apply);
  is_open_ = true;
  should_open_ = true;
  dir_ = 2;
  selected_part_ = 0;
  search_buf_[0] = '\0';
  opened_time_ms_ = nowMs();
  last_hovered_card_key_ = -1;
  last_filter_kind_ = -1;
  last_filter_key_.clear();
  rebuildEntries();
}

void SetOutfitDialog::close() {
  is_open_ = false;
  should_open_ = false;
}

void SetOutfitDialog::rebuildEntries() {
  outfits_.clear();
  mounts_.clear();
  if (!client_data_) {
    return;
  }

  std::unordered_map<uint16_t, std::string> creature_names;
  for (const auto &ct : client_data_->getCreatures()) {
    if (ct && ct->outfit.lookType != 0 && !ct->name.empty()) {
      creature_names.try_emplace(ct->outfit.lookType, ct->name);
    }
  }

  const auto &outfit_map = client_data_->getOutfits();
  outfits_.reserve(outfit_map.size());
  for (const auto &[id, data] : outfit_map) {
    if (id == 0) continue;
    std::string label = data.name;
    if (label.empty()) {
      if (const auto *md = client_data_->getMountByClientId(id); md && !md->name.empty()) {
        label = md->name;
      } else if (auto it = creature_names.find(id); it != creature_names.end()) {
        label = it->second;
      }
    }
    outfits_.push_back(OutfitEntry{id, label, toLowerAscii(label)});
  }

  const auto &catalog = client_data_->getMounts();
  mounts_.reserve(catalog.size());
  for (const auto &m : catalog) {
    if (auto it = outfit_map.find(m.client_id);
        it != outfit_map.end() && it->second.pattern_z <= 1) {
      mounts_.push_back(OutfitEntry{m.client_id, m.name, toLowerAscii(m.name)});
    }
  }

  auto by_id = [](const OutfitEntry &a, const OutfitEntry &b) { return a.id < b.id; };
  std::sort(outfits_.begin(), outfits_.end(), by_id);
  std::sort(mounts_.begin(), mounts_.end(), by_id);
}

void SetOutfitDialog::render() {
  if (should_open_) {
    ImGui::OpenPopup(kModalId);
    should_open_ = false;
  }
  if (!is_open_) {
    return;
  }

  Typography::ScopedFont body_font(Typography::Role::Body);
  ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                          ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSize(ImVec2(1020.0f, 580.0f), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(860.0f, 480.0f),
                                      ImVec2(FLT_MAX, FLT_MAX));

  bool popup_open = is_open_;
  if (ImGui::BeginPopupModal(kModalId, &popup_open, ImGuiWindowFlags_NoCollapse)) {
    const bool esc = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                     !ImGui::GetIO().WantTextInput &&
                     ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (!popup_open || esc) {
      close();
      ImGui::CloseCurrentPopup();
      ImGui::EndPopup();
      return;
    }
    if (sprite_manager_) {
      sprite_manager_->getUiSpriteFactory().ensureGeneration(
          sprite_manager_->getGeneration());
    }
    const float body_h = std::max(
        260.0f,
        ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 14.0f);
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    const float mid_col_w = std::max(
        380.0f,
        calcOutfitPartRowMinWidth() + ImGui::GetStyle().WindowPadding.x * 2.0f + 8.0f);
    renderLeftColumn(206.0f, body_h);
    ImGui::SameLine(0.0f, sp);
    renderMiddleColumn(mid_col_w, body_h);
    ImGui::SameLine(0.0f, sp);
    renderRightColumn(body_h);
    renderFooter();
    ImGui::EndPopup();
  } else {
    is_open_ = popup_open;
  }
}

void SetOutfitDialog::renderLeftColumn(float col_w, float col_h) {
  ImGui::BeginChild("##OutfitLeftCol", ImVec2(col_w, col_h), ImGuiChildFlags_Borders);
  ImGui::TextColored(SemanticColors::HeaderText(), "Preview");
  ImGui::Spacing();

  constexpr float kPreviewSz = 128.0f;
  ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                       std::max(0.0f, (ImGui::GetContentRegionAvail().x - kPreviewSz) * 0.5f));
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kPreviewSz, box_min.y + kPreviewSz);
  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawCheckerBackdrop(dl, box_min, box_max, 16.0f);
  const int64_t elapsed_ms = std::max<int64_t>(0, nowMs() - opened_time_ms_);
  const bool animate_preview =
      !app_settings_ || app_settings_->uiAnimationMode != UiAnimationMode::Off;
  drawFittedTexture(
      dl,
      resolvePreviewTexture(draft_profile_.outfit, dir_, animate_preview,
                            elapsed_ms, client_data_, sprite_manager_),
      box_min, box_max, 6.0f);
  ImGui::Dummy(ImVec2(kPreviewSz, kPreviewSz));
  ImGui::Spacing();

  const float frame_h = ImGui::GetFrameHeight();
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  if (ImGui::Button(ICON_FA_CHEVRON_LEFT "##DirPrev", ImVec2(frame_h, frame_h))) {
    dir_ = (dir_ + 3) % 4;
  }
  Utils::SetTooltipOnHover("Rotate left", ImGuiHoveredFlags_AllowWhenDisabled);
  ImGui::SameLine();
  const float label_w = std::max(40.0f, ImGui::GetContentRegionAvail().x - frame_h - sp);
  const char *dir_lbl = kDirNames[static_cast<size_t>(dir_ & 3)];
  const float cur_x = ImGui::GetCursorPosX();
  ImGui::SetCursorPosX(cur_x + std::max(0.0f, (label_w - ImGui::CalcTextSize(dir_lbl).x) * 0.5f));
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(dir_lbl);
  ImGui::SameLine(cur_x + label_w + sp);
  if (ImGui::Button(ICON_FA_CHEVRON_RIGHT "##DirNext", ImVec2(frame_h, frame_h))) {
    dir_ = (dir_ + 1) % 4;
  }
  Utils::SetTooltipOnHover("Rotate right", ImGuiHoveredFlags_AllowWhenDisabled);

  ImGui::Separator();

  auto &outfit = draft_profile_.outfit;
  bool addon1 = (outfit.lookAddons & 1u) != 0;
  bool addon2 = (outfit.lookAddons & 2u) != 0;
  if (ImGui::Checkbox("Addon 1", &addon1)) {
    outfit.lookAddons = static_cast<uint16_t>(
        addon1 ? (outfit.lookAddons | 1u) : (outfit.lookAddons & ~1u));
  }
  if (ImGui::Checkbox("Addon 2", &addon2)) {
    outfit.lookAddons = static_cast<uint16_t>(
        addon2 ? (outfit.lookAddons | 2u) : (outfit.lookAddons & ~2u));
  }

  bool has_mount = (outfit.lookMount != 0);
  const bool can_mount = has_mount || last_mount_id_ != 0 || !mounts_.empty();
  ImGui::BeginDisabled(!can_mount);
  if (ImGui::Checkbox("Mount", &has_mount)) {
    if (has_mount) {
      outfit.lookMount = (last_mount_id_ != 0) ? last_mount_id_
                                               : (!mounts_.empty() ? mounts_.front().id : 0);
    } else {
      if (outfit.lookMount != 0) {
        last_mount_id_ = outfit.lookMount;
      }
      outfit.lookMount = 0;
    }
  }
  ImGui::EndDisabled();
  if (!can_mount) {
    Utils::SetTooltipOnHover("No mounts available for this client",
                             ImGuiHoveredFlags_AllowWhenDisabled);
  }

  ImGui::Separator();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SemanticColors::MutedText(), "%s",
                       std::format("LookType: {}", outfit.lookType).c_str());
    if (outfit.lookMount != 0) {
      const auto *md = client_data_ ? client_data_->getMountByClientId(outfit.lookMount) : nullptr;
      const std::string mount_lbl = (md && !md->name.empty())
          ? std::format("Mount: {} (#{})", md->name, outfit.lookMount)
          : std::format("Mount: #{}", outfit.lookMount);
      ImGui::TextWrapped("%s", mount_lbl.c_str());
    } else {
      ImGui::TextColored(SemanticColors::MutedText(), "Mount: None");
    }
  }
  ImGui::EndChild();
}

void SetOutfitDialog::renderMiddleColumn(float col_w, float col_h) {
  ImGui::BeginChild("##OutfitMidCol", ImVec2(col_w, col_h), ImGuiChildFlags_Borders);
  ImGui::TextColored(SemanticColors::HeaderText(), "Outfit Colors");
  ImGui::Spacing();
  drawOutfitPalette(draft_profile_.outfit, selected_part_);
  ImGui::Spacing();
  const uint16_t active_col = outfitPartRef(draft_profile_.outfit, selected_part_);
  const uint8_t cur_idx = static_cast<uint8_t>(std::min<uint16_t>(active_col, kPaletteCount - 1));
  ImGui::TextColored(SemanticColors::MutedText(), "%s",
                     std::format("Selected: #{} (#{:06X})", cur_idx,
                                 Rendering::getOutfitColorRGB(cur_idx)).c_str());
  ImGui::Spacing();
  if (ImGui::Button(ICON_FA_SHUFFLE " Randomize", ImVec2(-FLT_MIN, 0.0f))) {
    thread_local std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<int> dist(0, kPaletteCount - 1);
    draft_profile_.outfit.lookHead = static_cast<uint16_t>(dist(rng));
    draft_profile_.outfit.lookBody = static_cast<uint16_t>(dist(rng));
    draft_profile_.outfit.lookLegs = static_cast<uint16_t>(dist(rng));
    draft_profile_.outfit.lookFeet = static_cast<uint16_t>(dist(rng));
  }
  ImGui::Spacing();
  ImGui::Separator();
  ImGui::Spacing();
  renderPlayerSettingsSection();
  ImGui::EndChild();
}

void SetOutfitDialog::renderPlayerSettingsSection() {
  ImGui::TextColored(SemanticColors::HeaderText(), "Player Settings");
  ImGui::Spacing();

  const float input_w = std::max(140.0f, ImGui::GetContentRegionAvail().x - 132.0f);
  ImGui::SetNextItemWidth(input_w);
  if (ImGui::InputText("Nickname", nickname_buf_, sizeof(nickname_buf_))) {
    draft_profile_.nickname = nickname_buf_;
  }

  const char *cur_speed_label = "Custom";
  for (const auto &preset : kSpeedPresets) {
    if (draft_profile_.speed == preset.speed) {
      cur_speed_label = preset.label;
      break;
    }
  }
  ImGui::SetNextItemWidth(input_w);
  if (ImGui::BeginCombo("Speed Preset", cur_speed_label)) {
    for (size_t i = 0; i < kSpeedPresets.size(); ++i) {
      const bool selected = (draft_profile_.speed == kSpeedPresets[i].speed);
      ImGui::PushID(static_cast<int>(i));
      if (ImGui::Selectable(kSpeedPresets[i].label, selected)) {
        draft_profile_.speed = kSpeedPresets[i].speed;
      }
      if (selected) ImGui::SetItemDefaultFocus();
      ImGui::PopID();
    }
    ImGui::EndCombo();
  }

  int speed_val = draft_profile_.speed;
  ImGui::SetNextItemWidth(input_w);
  if (ImGui::InputInt("Speed (10-1500)", &speed_val, 10, 50)) {
    draft_profile_.speed = std::clamp(speed_val, 10, 1500);
  }
  ImGui::Spacing();
  ImGui::Checkbox("Show Nameplate", &draft_profile_.show_nameplate);
  ImGui::SameLine();
  ImGui::Checkbox("Show HP/Mana Bars", &draft_profile_.show_bars);
}

void SetOutfitDialog::renderRightColumn(float col_h) {
  ImGui::BeginChild("##OutfitRightCol", ImVec2(0.0f, col_h), ImGuiChildFlags_Borders);
  const float frame_h = ImGui::GetFrameHeight();
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  ImGui::SetNextItemWidth(std::max(60.0f, ImGui::GetContentRegionAvail().x - frame_h - sp));
  ImGui::InputTextWithHint("##BrowserSearch", "Search ID or name...",
                           search_buf_, sizeof(search_buf_));
  ImGui::SameLine();
  ImGui::BeginDisabled(search_buf_[0] == '\0');
  if (ImGui::Button(ICON_FA_XMARK "##ClearSearch", ImVec2(frame_h, frame_h))) {
    search_buf_[0] = '\0';
  }
  ImGui::EndDisabled();
  Utils::SetTooltipOnHover("Clear search filter", ImGuiHoveredFlags_AllowWhenDisabled);

  if (ImGui::BeginTabBar("##OutfitBrowserTabs")) {
    if (ImGui::BeginTabItem("Outfits")) { renderBrowserGrid(0); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("Mounts"))  { renderBrowserGrid(1); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
}

void SetOutfitDialog::renderBrowserGrid(int mode) {
  const bool is_mount = (mode == 1);
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const auto &source = is_mount ? mounts_ : outfits_;
  if (!client_data_ || source.empty()) {
    ImGui::TextWrapped("%s", is_mount ? "No mounts available for this client." : "No outfits loaded.");
    return;
  }

  const int filter_kind = is_mount ? 1 : 0;
  const std::string filter_lower = toLowerAscii(search_buf_);
  if (last_filter_kind_ != filter_kind || last_filter_key_ != filter_lower) {
    last_filter_kind_ = filter_kind;
    last_filter_key_ = filter_lower;
    filtered_indices_.clear();
    for (size_t i = 0; i < source.size(); ++i) {
      if (filter_lower.empty() ||
          std::to_string(source[i].id).find(filter_lower) != std::string::npos ||
          source[i].name_lower.find(filter_lower) != std::string::npos) {
        filtered_indices_.push_back(i);
      }
    }
  }

  ImGui::BeginChild(is_mount ? "##MountCardsScroll" : "##OutfitCardsScroll",
                    ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
  const UiAnimationMode anim_mode =
      app_settings_ ? app_settings_->uiAnimationMode : UiAnimationMode::OnHover;
  const int64_t elapsed_ms = nowMs();
  int hovered_this_frame = -1;
  constexpr float kCardW = 78.0f;
  constexpr float kThumb = 64.0f;
  const int cols = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + sp) / (kCardW + sp)));
  const int rows = static_cast<int>((filtered_indices_.size() + static_cast<size_t>(cols) - 1u) /
                                    static_cast<size_t>(cols));
  ImGuiListClipper clipper;
  clipper.Begin(rows);
  while (clipper.Step()) {
    for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
      for (int c = 0; c < cols; ++c) {
        const size_t fi = static_cast<size_t>(r * cols + c);
        if (fi >= filtered_indices_.size()) break;
        if (c > 0) ImGui::SameLine(0.0f, sp);
        ImGui::PushID(static_cast<int>(fi) + mode * 100000);
        const auto &entry = source[filtered_indices_[fi]];
        const int card_key = mode * 100000 + static_cast<int>(entry.id);
        const bool animate_card =
            (anim_mode == UiAnimationMode::Always) ||
            (anim_mode == UiAnimationMode::OnHover && card_key == last_hovered_card_key_);
        Rendering::Texture *tex = resolveBrowserCardTexture(
            entry.id, draft_profile_.outfit, animate_card, elapsed_ms,
            client_data_, sprite_manager_);
        const bool sel = is_mount ? (draft_profile_.outfit.lookMount == entry.id)
                                  : (draft_profile_.outfit.lookType == entry.id);
        const std::string caption = entry.name.empty() ? std::format("#{}", entry.id) : entry.name;
        const std::string tip = entry.name.empty() ? std::format("ID #{}", entry.id)
                                                   : std::format("#{} - {}", entry.id, entry.name);
        if (drawBrowserCard("##card", tex, caption, tip, kCardW, kThumb, sel)) {
          if (is_mount) {
            draft_profile_.outfit.lookMount = entry.id;
            last_mount_id_ = entry.id;
          } else {
            draft_profile_.outfit.lookType = entry.id;
            draft_profile_.outfit.lookItem = 0;
          }
        }
        if (ImGui::IsItemHovered()) {
          hovered_this_frame = card_key;
        }
        ImGui::PopID();
      }
    }
  }
  last_hovered_card_key_ = hovered_this_frame;
  ImGui::EndChild();
}

void SetOutfitDialog::renderFooter() {
  ImGui::Separator();
  ImGui::Spacing();
  const float fp = ImGui::GetStyle().FramePadding.x * 2.0f;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  const float frame_h = ImGui::GetFrameHeight();
  const char *apply_lbl = ICON_FA_FLOPPY_DISK " Apply";
  const char *ok_lbl = ICON_FA_CHECK " OK";
  const char *cancel_lbl = ICON_FA_XMARK " Cancel";
  auto calcW = [&](const char *txt) { return ImGui::CalcTextSize(txt).x + fp + 12.0f; };
  const float btn_w = std::max({calcW(apply_lbl), calcW(ok_lbl), calcW(cancel_lbl), 96.0f});
  ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                ImGui::GetWindowContentRegionMax().x - (btn_w * 3.0f + sp * 2.0f)));

  // Pattern A: [Apply] [OK] [Cancel] with identical sibling width and height.
  if (ImGui::Button(apply_lbl, ImVec2(btn_w, frame_h)) && on_apply_) on_apply_(draft_profile_);
  Utils::SetTooltipOnHover("Apply player and outfit changes without closing");
  ImGui::SameLine();
  {
    ScopedAccentBtn accent(SemanticColors::INFO);
    if (ImGui::Button(ok_lbl, ImVec2(btn_w, frame_h))) {
      if (on_apply_) on_apply_(draft_profile_);
      close();
      ImGui::CloseCurrentPopup();
    }
  }
  Utils::SetTooltipOnHover("Apply player and outfit changes and close");
  ImGui::SameLine();
  if (ImGui::Button(cancel_lbl, ImVec2(btn_w, frame_h))) {
    close();
    ImGui::CloseCurrentPopup();
  }
  Utils::SetTooltipOnHover("Close without applying");
}

} // namespace MapEditor::UI
