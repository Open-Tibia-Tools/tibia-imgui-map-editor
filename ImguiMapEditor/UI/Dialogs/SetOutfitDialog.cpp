#include "UI/Dialogs/SetOutfitDialog.h"
#include "Core/OutfitColors.h"
#include "Domain/CreatureType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Dialogs/SetOutfitDialogInternal.h"
#include "UI/Utils/UIUtils.h"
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

constexpr const char *kModalId = "Set Outfit###SetOutfitModal";
constexpr int kPaletteCount = 19 * 7; // 133
constexpr std::array<const char *, 4> kDirNames = {"North", "East", "South", "West"};

} // namespace

void SetOutfitDialog::open(const Domain::Outfit &current,
                           Services::ClientDataService *client_data,
                           Services::SpriteManager *sprite_manager,
                           ApplyCallback on_apply) {
  draft_ = current;
  draft_.lookItem = 0;
  client_data_ = client_data;
  sprite_manager_ = sprite_manager;
  on_apply_ = std::move(on_apply);
  is_open_ = true;
  should_open_ = true;
  show_all_mounts_ = false;
  dir_ = 2;
  animate_walk_ = false;
  selected_part_ = 0;
  search_buf_[0] = '\0';
  opened_time_ms_ = nowMs();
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
  all_mount_candidates_.clear();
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
    OutfitEntry entry{id, label, toLowerAscii(label)};
    if (data.pattern_z <= 1) {
      all_mount_candidates_.push_back(entry);
    }
    outfits_.push_back(std::move(entry));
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
  std::sort(all_mount_candidates_.begin(), all_mount_candidates_.end(), by_id);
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
  ImGui::SetNextWindowSize(ImVec2(900.0f, 520.0f), ImGuiCond_Appearing);
  ImGui::SetNextWindowSizeConstraints(ImVec2(760.0f, 440.0f),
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
        220.0f,
        ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() - 14.0f);
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    renderLeftColumn(196.0f, body_h);
    ImGui::SameLine(0.0f, sp);
    renderMiddleColumn(326.0f, body_h);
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
  drawFittedTexture(
      dl,
      resolvePreviewTexture(draft_, dir_, animate_walk_, elapsed_ms, client_data_, sprite_manager_),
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

  ImGui::Checkbox("Animate Walk", &animate_walk_);
  ImGui::Separator();

  bool addon1 = (draft_.lookAddons & 1u) != 0;
  bool addon2 = (draft_.lookAddons & 2u) != 0;
  if (ImGui::Checkbox("Addon 1", &addon1)) {
    draft_.lookAddons = static_cast<uint16_t>(
        addon1 ? (draft_.lookAddons | 1u) : (draft_.lookAddons & ~1u));
  }
  if (ImGui::Checkbox("Addon 2", &addon2)) {
    draft_.lookAddons = static_cast<uint16_t>(
        addon2 ? (draft_.lookAddons | 2u) : (draft_.lookAddons & ~2u));
  }

  ImGui::Separator();
  if (draft_.lookMount != 0) {
    const auto *md = client_data_ ? client_data_->getMountByClientId(draft_.lookMount) : nullptr;
    const std::string mount_lbl = (md && !md->name.empty())
        ? std::format("Mount: {} (#{})", md->name, draft_.lookMount)
        : std::format("Mount: #{}", draft_.lookMount);
    ImGui::TextWrapped("%s", mount_lbl.c_str());
    if (ImGui::Button("Clear Mount", ImVec2(-FLT_MIN, 0.0f))) {
      draft_.lookMount = 0;
    }
  } else {
    ImGui::TextColored(SemanticColors::MutedText(), "Mount: None");
  }
  ImGui::Spacing();
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SemanticColors::MutedText(), "%s",
                       std::format("LookType: {}", draft_.lookType).c_str());
  }
  ImGui::EndChild();
}

void SetOutfitDialog::renderMiddleColumn(float col_w, float col_h) {
  ImGui::BeginChild("##OutfitMidCol", ImVec2(col_w, col_h), ImGuiChildFlags_Borders);
  ImGui::TextColored(SemanticColors::HeaderText(), "Outfit Colors");
  ImGui::Spacing();
  drawOutfitPalette(draft_, selected_part_);
  ImGui::Spacing();
  const uint16_t active_col = outfitPartRef(draft_, selected_part_);
  const uint8_t cur_idx = static_cast<uint8_t>(std::min<uint16_t>(active_col, kPaletteCount - 1));
  ImGui::TextColored(SemanticColors::MutedText(), "%s",
                     std::format("Selected: #{} (#{:06X})", cur_idx,
                                 Rendering::getOutfitColorRGB(cur_idx)).c_str());
  ImGui::Spacing();
  if (ImGui::Button(ICON_FA_SHUFFLE " Randomize", ImVec2(-FLT_MIN, 0.0f))) {
    thread_local std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<int> dist(0, kPaletteCount - 1);
    draft_.lookHead = static_cast<uint16_t>(dist(rng));
    draft_.lookBody = static_cast<uint16_t>(dist(rng));
    draft_.lookLegs = static_cast<uint16_t>(dist(rng));
    draft_.lookFeet = static_cast<uint16_t>(dist(rng));
  }
  ImGui::EndChild();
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
  if (is_mount) {
    ImGui::BeginDisabled(draft_.lookMount == 0);
    if (ImGui::Button("Clear Mount")) draft_.lookMount = 0;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("Show All", &show_all_mounts_);
    Utils::SetTooltipOnHover(
        "Include all non-outfit lookTypes (for custom or newer mounts not listed in mounts.xml)");
  }
  const auto &source = is_mount
      ? (show_all_mounts_ ? all_mount_candidates_ : mounts_)
      : outfits_;
  if (!client_data_ || source.empty()) {
    ImGui::TextWrapped("%s",
                       is_mount
                           ? "No mounts found for this client (enable Show All for custom lookTypes)."
                           : "No outfits loaded.");
    return;
  }

  const int filter_kind = is_mount ? (show_all_mounts_ ? 2 : 1) : 0;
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
        Rendering::Texture *tex = nullptr;
        if (sprite_manager_) {
          tex = sprite_manager_->getUiSpriteFactory().getOutfitTexture(
              client_data_->getOutfitData(entry.id), draft_, 2, 0, false);
        }
        const bool sel = is_mount ? (draft_.lookMount == entry.id)
                                  : (draft_.lookType == entry.id);
        const std::string caption = entry.name.empty() ? std::format("#{}", entry.id) : entry.name;
        const std::string tip = entry.name.empty() ? std::format("ID #{}", entry.id)
                                                   : std::format("#{} - {}", entry.id, entry.name);
        if (drawBrowserCard("##card", tex, caption, tip, kCardW, kThumb, sel)) {
          if (is_mount) {
            draft_.lookMount = entry.id;
          } else {
            draft_.lookType = entry.id;
            draft_.lookItem = 0;
          }
        }
        ImGui::PopID();
      }
    }
  }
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
  if (ImGui::Button(apply_lbl, ImVec2(btn_w, frame_h)) && on_apply_) on_apply_(draft_);
  Utils::SetTooltipOnHover("Apply outfit changes without closing");
  ImGui::SameLine();
  {
    ScopedAccentBtn accent(SemanticColors::INFO);
    if (ImGui::Button(ok_lbl, ImVec2(btn_w, frame_h))) {
      if (on_apply_) on_apply_(draft_);
      close();
      ImGui::CloseCurrentPopup();
    }
  }
  Utils::SetTooltipOnHover("Apply outfit changes and close");
  ImGui::SameLine();
  if (ImGui::Button(cancel_lbl, ImVec2(btn_w, frame_h))) {
    close();
    ImGui::CloseCurrentPopup();
  }
  Utils::SetTooltipOnHover("Close without applying");
}

} // namespace MapEditor::UI
