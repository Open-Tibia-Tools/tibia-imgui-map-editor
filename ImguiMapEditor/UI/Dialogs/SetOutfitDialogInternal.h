#pragma once

#include "Core/OutfitColors.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>

namespace MapEditor::UI::SetOutfitDetail {

struct ScopedAccentBtn {
  explicit ScopedAccentBtn(const ImVec4 &accent) {
    ImGui::PushStyleColor(ImGuiCol_Button, accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(accent));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(accent));
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(accent));
  }
  ~ScopedAccentBtn() { ImGui::PopStyleColor(4); }
  ScopedAccentBtn(const ScopedAccentBtn &) = delete;
  ScopedAccentBtn &operator=(const ScopedAccentBtn &) = delete;
};

[[nodiscard]] inline std::string toLowerAscii(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char ch : s) {
    out.push_back(static_cast<char>(std::tolower(ch)));
  }
  return out;
}

[[nodiscard]] inline int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

[[nodiscard]] inline ImVec4 unpackRgb(uint32_t rgb) noexcept {
  return ImVec4(static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
                static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
                static_cast<float>(rgb & 0xFFu) / 255.0f, 1.0f);
}

[[nodiscard]] inline uint16_t &outfitPartRef(Domain::Outfit &o, int part) noexcept {
  switch (part) {
  case 0: return o.lookHead;
  case 1: return o.lookBody;
  case 2: return o.lookLegs;
  default: return o.lookFeet;
  }
}

inline void drawCheckerBackdrop(ImDrawList *dl, ImVec2 min_p, ImVec2 max_p, float cell) {
  dl->PushClipRect(min_p, max_p, true);
  int row = 0;
  for (float y = min_p.y; y < max_p.y; y += cell, ++row) {
    int col = 0;
    for (float x = min_p.x; x < max_p.x; x += cell, ++col) {
      dl->AddRectFilled(
          ImVec2(x, y),
          ImVec2(std::min(x + cell, max_p.x), std::min(y + cell, max_p.y)),
          ((row + col) & 1) ? IM_COL32(43, 50, 42, 255) : IM_COL32(52, 60, 50, 255));
    }
  }
  dl->PopClipRect();
  dl->AddRect(min_p, max_p, ImGui::GetColorU32(ImGuiCol_Border));
}

inline void drawFittedTexture(ImDrawList *dl, const Rendering::Texture *tex,
                              ImVec2 box_min, ImVec2 box_max, float pad) {
  if (!tex || !tex->isValid() || tex->getWidth() == 0 || tex->getHeight() == 0) {
    const char *msg = "No Preview";
    const ImVec2 ts = ImGui::CalcTextSize(msg);
    dl->AddText(ImVec2(box_min.x + ((box_max.x - box_min.x) - ts.x) * 0.5f,
                       box_min.y + ((box_max.y - box_min.y) - ts.y) * 0.5f),
                ImGui::GetColorU32(SemanticColors::MutedText()), msg);
    return;
  }
  const float aw = std::max(1.0f, (box_max.x - box_min.x) - pad * 2.0f);
  const float ah = std::max(1.0f, (box_max.y - box_min.y) - pad * 2.0f);
  const float tw = static_cast<float>(tex->getWidth());
  const float th = static_cast<float>(tex->getHeight());
  const float scale = std::min(aw / tw, ah / th);
  const float dw = tw * scale;
  const float dh = th * scale;
  const ImVec2 p0(box_min.x + ((box_max.x - box_min.x) - dw) * 0.5f,
                  box_min.y + ((box_max.y - box_min.y) - dh) * 0.5f);
  const auto tid = static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id()));
  dl->AddImage(tid, p0, ImVec2(p0.x + dw, p0.y + dh), ImVec2(0, 0), ImVec2(1, 1));
}

inline bool drawBrowserCard(const char *id, const Rendering::Texture *tex,
                            const std::string &caption, const std::string &tooltip,
                            float card_w, float thumb_sz, bool selected) {
  const float pad = 4.0f;
  const float card_h = thumb_sz + pad * 3.0f + ImGui::GetTextLineHeight();
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 max_p(pos.x + card_w, pos.y + card_h);
  const bool clicked = ImGui::InvisibleButton(id, ImVec2(card_w, card_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 bg_col = selected
      ? ImGui::GetColorU32(SemanticColors::BadgeBg(SemanticColors::INFO))
      : ImGui::GetColorU32(hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg);
  dl->AddRectFilled(pos, max_p, bg_col, 4.0f);
  const ImVec2 tmin(pos.x + (card_w - thumb_sz) * 0.5f, pos.y + pad);
  const ImVec2 tmax(tmin.x + thumb_sz, tmin.y + thumb_sz);
  drawFittedTexture(dl, tex, tmin, tmax, 2.0f);

  dl->PushClipRect(ImVec2(pos.x + pad, tmax.y), ImVec2(max_p.x - pad, max_p.y), true);
  dl->AddText(ImVec2(pos.x + pad, tmax.y + pad), ImGui::GetColorU32(ImGuiCol_Text),
              caption.c_str());
  dl->PopClipRect();

  const ImU32 border_col = selected
      ? ImGui::GetColorU32(SemanticColors::INFO)
      : ImGui::GetColorU32(hovered ? ImGuiCol_TextDisabled : ImGuiCol_Border);
  dl->AddRect(pos, max_p, border_col, 4.0f, 0, selected ? 2.0f : 1.0f);
  if (hovered) {
    ImGui::SetTooltip("%s", tooltip.c_str());
  }
  return clicked;
}

inline Rendering::Texture *resolvePreviewTexture(
    const Domain::Outfit &draft, int dir, bool animate, int64_t elapsed_ms,
    Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  if (!client_data || !sprite_manager || draft.lookType == 0) {
    return nullptr;
  }
  const auto *outfit_data = client_data->getOutfitData(draft.lookType);
  if (!outfit_data) {
    return nullptr;
  }
  const auto *mount_data = (draft.lookMount != 0)
      ? client_data->getOutfitData(draft.lookMount) : nullptr;
  const auto body_res = Rendering::CreatureAnimation::resolveStandingFrame(
      *outfit_data, animate, animate ? elapsed_ms : 0);
  Rendering::ResolvedCreatureFrame mount_res;
  if (mount_data) {
    mount_res = Rendering::CreatureAnimation::resolveStandingFrame(
        *mount_data, animate, animate ? elapsed_ms : 0);
  }
  return sprite_manager->getUiSpriteFactory().getOutfitTexture(
      outfit_data, draft, dir, body_res.frame, body_res.use_walking_group,
      mount_data, mount_res.frame, mount_res.use_walking_group);
}

inline Rendering::Texture *resolveBrowserCardTexture(
    uint16_t entry_id, const Domain::Outfit &colors_and_addons,
    bool animate, int64_t elapsed_ms,
    Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  if (!client_data || !sprite_manager || entry_id == 0) {
    return nullptr;
  }
  const auto *data = client_data->getOutfitData(entry_id);
  if (!data) {
    return nullptr;
  }
  const auto res = Rendering::CreatureAnimation::resolveStandingFrame(
      *data, animate, animate ? elapsed_ms : 0);
  return sprite_manager->getUiSpriteFactory().getOutfitTexture(
      data, colors_and_addons, 2, res.frame, res.use_walking_group);
}

[[nodiscard]] inline float calcOutfitPartRowMinWidth() noexcept {
  constexpr std::array<const char *, 4> kPartNames = {"Head", "Primary", "Secondary", "Detail"};
  constexpr float kPadX = 6.0f;
  constexpr float kSwatchSz = 10.0f;
  constexpr float kSwatchGap = 5.0f;
  constexpr float kBtnGap = 4.0f;
  float max_label_w = 0.0f;
  for (const char *lbl : kPartNames) {
    max_label_w = std::max(max_label_w, ImGui::CalcTextSize(lbl).x);
  }
  const float btn_w = std::ceil(kPadX + kSwatchSz + kSwatchGap + max_label_w + kPadX);
  return btn_w * 4.0f + kBtnGap * 3.0f;
}

inline void drawOutfitPalette(Domain::Outfit &draft, int &selected_part) {
  constexpr int kCols = 19;
  constexpr int kRows = 7;
  constexpr float kGap = 1.0f;
  constexpr float kPadX = 6.0f;
  constexpr float kSwatchSz = 10.0f;
  constexpr float kSwatchGap = 5.0f;
  constexpr float kBtnGap = 4.0f;
  constexpr std::array<const char *, 4> kPartNames = {"Head", "Primary", "Secondary", "Detail"};

  const float avail_w = ImGui::GetContentRegionAvail().x;
  const bool single_row = (avail_w >= calcOutfitPartRowMinWidth());
  const float tab_w = single_row
      ? std::floor((avail_w - kBtnGap * 3.0f) / 4.0f)
      : std::floor((avail_w - kBtnGap) / 2.0f);
  const float tab_h = ImGui::GetFrameHeight() + 6.0f;
  ImDrawList *dl = ImGui::GetWindowDrawList();

  for (int i = 0; i < 4; ++i) {
    ImGui::PushID(i);
    if (single_row ? (i > 0) : ((i % 2) == 1)) ImGui::SameLine(0.0f, kBtnGap);
    const bool active = (selected_part == i);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 max_p(pos.x + tab_w, pos.y + tab_h);
    if (ImGui::InvisibleButton("##PartBtn", ImVec2(tab_w, tab_h))) selected_part = i;
    const ImU32 fill_col = active
        ? ImGui::GetColorU32(SemanticColors::BadgeBg(SemanticColors::INFO))
        : ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
    dl->AddRectFilled(pos, max_p, fill_col, 4.0f);
    const ImVec2 s0(pos.x + kPadX, pos.y + (tab_h - kSwatchSz) * 0.5f);
    const ImVec4 sw = unpackRgb(Rendering::getOutfitColorRGB(static_cast<uint8_t>(outfitPartRef(draft, i))));
    dl->AddRectFilled(s0, ImVec2(s0.x + kSwatchSz, s0.y + kSwatchSz), ImGui::ColorConvertFloat4ToU32(sw));
    dl->AddRect(s0, ImVec2(s0.x + kSwatchSz, s0.y + kSwatchSz), IM_COL32(0, 0, 0, 200));
    dl->PushClipRect(ImVec2(pos.x + 2.0f, pos.y), ImVec2(max_p.x - 2.0f, max_p.y), true);
    dl->AddText(ImVec2(s0.x + kSwatchSz + kSwatchGap, pos.y + (tab_h - ImGui::GetTextLineHeight()) * 0.5f),
                ImGui::GetColorU32(ImGuiCol_Text), kPartNames[static_cast<size_t>(i)]);
    dl->PopClipRect();
    const ImU32 border_col = active
        ? ImGui::GetColorU32(SemanticColors::INFO) : ImGui::GetColorU32(ImGuiCol_Border);
    dl->AddRect(pos, max_p, border_col, 4.0f, 0, active ? 2.0f : 1.0f);
    ImGui::PopID();
  }

  ImGui::Spacing();
  const float cell = std::clamp(std::floor((avail_w - kGap * (kCols - 1)) / kCols), 12.0f, 18.0f);
  const float start_x = ImGui::GetCursorPosX() +
      std::max(0.0f, (avail_w - (cell * kCols + kGap * (kCols - 1))) * 0.5f);
  uint16_t &active_col = outfitPartRef(draft, selected_part);

  for (int r = 0; r < kRows; ++r) {
    ImGui::SetCursorPosX(start_x);
    for (int c = 0; c < kCols; ++c) {
      const int cid = r * kCols + c;
      ImGui::PushID(cid);
      if (c > 0) ImGui::SameLine(0.0f, kGap);
      const ImVec2 p0 = ImGui::GetCursorScreenPos();
      const ImVec2 p1(p0.x + cell, p0.y + cell);
      if (ImGui::InvisibleButton("##sw", ImVec2(cell, cell))) active_col = static_cast<uint16_t>(cid);
      const bool sel = (active_col == static_cast<uint16_t>(cid));
      const bool hov = ImGui::IsItemHovered();
      const uint32_t rgb = Rendering::getOutfitColorRGB(static_cast<uint8_t>(cid));
      dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(unpackRgb(rgb)));
      if (sel) {
        dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 255), 0.0f, 0, 2.0f);
        dl->AddRect(ImVec2(p0.x + 1.0f, p0.y + 1.0f), ImVec2(p1.x - 1.0f, p1.y - 1.0f),
                    IM_COL32(0, 0, 0, 255));
      } else if (hov) {
        dl->AddRect(p0, p1, IM_COL32(255, 220, 80, 255), 0.0f, 0, 1.5f);
      }
      if (hov) ImGui::SetTooltip("%s", std::format("Color #{} (#{:06X})", cid, rgb).c_str());
      ImGui::PopID();
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + kGap);
  }
}

} // namespace MapEditor::UI::SetOutfitDetail
