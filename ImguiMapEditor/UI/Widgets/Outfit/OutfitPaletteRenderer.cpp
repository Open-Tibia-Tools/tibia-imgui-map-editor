#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "Core/OutfitColors.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Sprites/UiSpriteFactory.h"
#include "Services/ClientDataService.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <random>
#include <string_view>
#include <utility>

namespace MapEditor::UI::OutfitWidgets {
namespace {

constexpr std::array<const char *, 4> kPartNames = {"Head", "Primary", "Secondary", "Detail"};

uint8_t &partRef(uint8_t &head, uint8_t &body, uint8_t &legs, uint8_t &feet, int part) noexcept {
  switch (part) {
  case 0: return head;
  case 1: return body;
  case 2: return legs;
  default: return feet;
  }
}

std::pair<ImU32, ImU32> computeThemeCheckerColors() noexcept {
  if (SemanticColors::IsLightTheme()) {
    const ImVec4 frame = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    const ImVec4 c1 = SemanticColors::Darken(frame, 0.04f);
    const ImVec4 c2 = SemanticColors::Darken(frame, 0.11f);
    return {ImGui::ColorConvertFloat4ToU32(ImVec4(c1.x, c1.y, c1.z, 1.0f)),
            ImGui::ColorConvertFloat4ToU32(ImVec4(c2.x, c2.y, c2.z, 1.0f))};
  }
  const ImVec4 child = ImGui::GetStyleColorVec4(ImGuiCol_ChildBg);
  const ImVec4 win = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
  const ImVec4 base = (child.w > 0.5f) ? child : win;
  const ImVec4 c1 = SemanticColors::Lighten(base, 0.05f);
  const ImVec4 c2 = SemanticColors::Lighten(base, 0.11f);
  return {ImGui::ColorConvertFloat4ToU32(ImVec4(c1.x, c1.y, c1.z, 1.0f)),
          ImGui::ColorConvertFloat4ToU32(ImVec4(c2.x, c2.y, c2.z, 1.0f))};
}

} // namespace

int64_t nowMs() noexcept {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

const char *directionName(uint8_t dir) noexcept {
  return Properties::kDirectionLabels[static_cast<size_t>(dir & 3u)];
}

ImVec4 unpackOutfitRgb(uint32_t rgb) noexcept {
  return ImVec4(static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
                static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
                static_cast<float>(rgb & 0xFFu) / 255.0f, 1.0f);
}

void drawCheckerBackdrop(ImDrawList *dl, ImVec2 min_p, ImVec2 max_p, float cell) {
  if (!dl || cell <= 0.0f) return;
  const auto [col_a, col_b] = computeThemeCheckerColors();
  dl->PushClipRect(min_p, max_p, true);
  int row = 0;
  for (float y = min_p.y; y < max_p.y; y += cell, ++row) {
    int col = 0;
    for (float x = min_p.x; x < max_p.x; x += cell, ++col) {
      dl->AddRectFilled(
          ImVec2(x, y),
          ImVec2(std::min(x + cell, max_p.x), std::min(y + cell, max_p.y)),
          ((row + col) & 1) ? col_a : col_b);
    }
  }
  dl->PopClipRect();
  dl->AddRect(min_p, max_p, ImGui::GetColorU32(ImGuiCol_Border));
}

void drawFittedTexture(ImDrawList *dl, const Rendering::Texture *tex,
                       ImVec2 box_min, ImVec2 box_max, float pad,
                       const char *empty_label) {
  if (!dl) return;
  if (!tex || !tex->isValid() || tex->getWidth() == 0 || tex->getHeight() == 0) {
    const char *msg = (empty_label && empty_label[0] != '\0') ? empty_label : "No Preview";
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
  UI::addImageNearest(dl, Core::TextureHandle::fromUint(tex->id()), p0,
                      ImVec2(p0.x + dw, p0.y + dh), ImVec2(0, 0), ImVec2(1, 1));
}

bool drawBrowserCard(const char *id, const Rendering::Texture *tex,
                     std::string_view caption, std::string_view tooltip,
                     float card_w, float thumb_sz, bool selected,
                     const SlotChromeColors *pre_resolved) {
  const float pad = 4.0f;
  const float card_h = thumb_sz + pad * 3.0f + ImGui::GetTextLineHeight();
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  const ImVec2 max_p(pos.x + card_w, pos.y + card_h);
  const bool clicked = ImGui::InvisibleButton(id, ImVec2(card_w, card_h));
  const bool hovered = ImGui::IsItemHovered();

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec2 tmin(pos.x + (card_w - thumb_sz) * 0.5f, pos.y + pad);
  const ImVec2 tmax(tmin.x + thumb_sz, tmin.y + thumb_sz);
  drawSpriteSlotChrome(
      dl, pos, max_p,
      {.selected = selected, .hovered = hovered, .divider_y = tmax.y + 2.0f},
      pre_resolved);

  drawFittedTexture(dl, tex, tmin, tmax, 2.0f);

  dl->PushClipRect(ImVec2(pos.x + pad, tmax.y), ImVec2(max_p.x - pad, max_p.y), true);
  dl->AddText(ImVec2(pos.x + pad, tmax.y + pad),
              ImGui::GetColorU32(ImGuiCol_Text),
              caption.data(), caption.data() + caption.size());
  dl->PopClipRect();

  if (hovered && !tooltip.empty()) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(tooltip.data(), tooltip.data() + tooltip.size());
    ImGui::EndTooltip();
  }
  return clicked;
}

float calcOutfitPartRowMinWidth() noexcept {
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

bool drawColorPalette(uint8_t &head, uint8_t &body, uint8_t &legs, uint8_t &feet,
                      int &selected_part, const ColorPaletteOptions &opts) {
  constexpr int kCols = 19;
  constexpr int kRows = 7;
  constexpr float kGap = 1.0f;
  constexpr float kPadX = 6.0f;
  constexpr float kSwatchSz = 10.0f;
  constexpr float kSwatchGap = 5.0f;
  constexpr float kBtnGap = 4.0f;

  bool changed = false;
  ImGui::PushID(opts.id_scope ? opts.id_scope : "OutfitPalette");
  selected_part = std::clamp(selected_part, 0, 3);

  const float avail_w = std::max(120.0f, ImGui::GetContentRegionAvail().x);
  const bool single_row = (avail_w >= calcOutfitPartRowMinWidth());
  const float tab_w = single_row ? std::floor((avail_w - kBtnGap * 3.0f) / 4.0f)
                                 : std::floor((avail_w - kBtnGap) / 2.0f);
  const float tab_h = ImGui::GetFrameHeight() + (opts.compact ? 2.0f : 6.0f);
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
    const ImVec4 sw = unpackOutfitRgb(
        Rendering::getOutfitColorRGB(partRef(head, body, legs, feet, i)));
    dl->AddRectFilled(s0, ImVec2(s0.x + kSwatchSz, s0.y + kSwatchSz),
                      ImGui::ColorConvertFloat4ToU32(sw));
    dl->AddRect(s0, ImVec2(s0.x + kSwatchSz, s0.y + kSwatchSz),
                ImGui::GetColorU32(ImGuiCol_Border));
    dl->PushClipRect(ImVec2(pos.x + 2.0f, pos.y), ImVec2(max_p.x - 2.0f, max_p.y), true);
    dl->AddText(ImVec2(s0.x + kSwatchSz + kSwatchGap,
                       pos.y + (tab_h - ImGui::GetTextLineHeight()) * 0.5f),
                ImGui::GetColorU32(ImGuiCol_Text), kPartNames[static_cast<size_t>(i)]);
    dl->PopClipRect();
    const ImU32 border_col = active ? ImGui::GetColorU32(SemanticColors::INFO)
                                    : ImGui::GetColorU32(ImGuiCol_Border);
    dl->AddRect(pos, max_p, border_col, 4.0f, active ? 2.0f : 1.0f);
    ImGui::PopID();
  }

  ImGui::Spacing();
  const float min_cell = opts.compact ? 8.0f : 12.0f;
  const float max_cell = opts.compact ? 15.0f : 18.0f;
  const float cell = std::clamp(
      std::floor((avail_w - kGap * (kCols - 1)) / kCols), min_cell, max_cell);
  const float start_x = ImGui::GetCursorPosX() +
      std::max(0.0f, (avail_w - (cell * kCols + kGap * (kCols - 1))) * 0.5f);
  uint8_t &active_col = partRef(head, body, legs, feet, selected_part);
  const ImU32 hover_ring = ImGui::GetColorU32(SemanticColors::WARNING);

  for (int r = 0; r < kRows; ++r) {
    ImGui::SetCursorPosX(start_x);
    for (int c = 0; c < kCols; ++c) {
      const int cid = r * kCols + c;
      ImGui::PushID(cid);
      if (c > 0) ImGui::SameLine(0.0f, kGap);
      const ImVec2 p0 = ImGui::GetCursorScreenPos();
      const ImVec2 p1(p0.x + cell, p0.y + cell);
      if (ImGui::InvisibleButton("##sw", ImVec2(cell, cell))) {
        const auto next_val = static_cast<uint8_t>(cid);
        if (active_col != next_val) {
          active_col = next_val;
          changed = true;
        }
      }
      const bool sel = (active_col == static_cast<uint8_t>(cid));
      const bool hov = ImGui::IsItemHovered();
      const uint32_t rgb = Rendering::getOutfitColorRGB(static_cast<uint8_t>(cid));
      dl->AddRectFilled(p0, p1, ImGui::ColorConvertFloat4ToU32(unpackOutfitRgb(rgb)));
      if (sel) {
        dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 255), 0.0f, 2.0f);
        dl->AddRect(ImVec2(p0.x + 1.0f, p0.y + 1.0f),
                    ImVec2(p1.x - 1.0f, p1.y - 1.0f), IM_COL32(0, 0, 0, 255));
      } else if (hov) {
        dl->AddRect(p0, p1, hover_ring, 0.0f, 1.5f);
      }
      if (hov) {
        std::array<char, 48> tip_buf{};
        const std::string_view tip = MapEditor::Utils::formatToStack(
            tip_buf, "Color #{} (#{:06X})", cid, rgb);
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(tip.data(), tip.data() + tip.size());
        ImGui::EndTooltip();
      }
      ImGui::PopID();
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + kGap);
  }

  if (opts.show_summary) {
    ImGui::Spacing();
    const uint8_t cur_idx = static_cast<uint8_t>(std::min<int>(active_col, kPaletteColorCount - 1));
    std::array<char, 48> sum_buf{};
    const std::string_view summary = MapEditor::Utils::formatToStack(
        sum_buf, "Selected: #{} (#{:06X})", cur_idx,
        Rendering::getOutfitColorRGB(cur_idx));
    if (opts.compact) {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(summary.data(), summary.data() + summary.size());
      ImGui::PopStyleColor();
    } else {
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(summary.data(), summary.data() + summary.size());
      ImGui::PopStyleColor();
    }
  }

  if (opts.show_randomize) {
    ImGui::Spacing();
    if (ImGui::Button(ICON_FA_SHUFFLE " Randomize", ImVec2(-FLT_MIN, 0.0f))) {
      std::uniform_int_distribution<int> dist(0, kPaletteColorCount - 1);
      auto roll = [&](std::mt19937 &engine) {
        head = static_cast<uint8_t>(dist(engine));
        body = static_cast<uint8_t>(dist(engine));
        legs = static_cast<uint8_t>(dist(engine));
        feet = static_cast<uint8_t>(dist(engine));
      };
      if (opts.rng) {
        roll(*opts.rng);
      } else {
        std::mt19937 local_rng{std::random_device{}()};
        roll(local_rng);
      }
      changed = true;
    }
  }

  ImGui::PopID();
  return changed;
}

bool drawColorPalette(Domain::Outfit &outfit, int &selected_part,
                      const ColorPaletteOptions &opts) {
  uint8_t h = static_cast<uint8_t>(std::min<uint16_t>(outfit.lookHead, kPaletteColorCount - 1));
  uint8_t b = static_cast<uint8_t>(std::min<uint16_t>(outfit.lookBody, kPaletteColorCount - 1));
  uint8_t l = static_cast<uint8_t>(std::min<uint16_t>(outfit.lookLegs, kPaletteColorCount - 1));
  uint8_t f = static_cast<uint8_t>(std::min<uint16_t>(outfit.lookFeet, kPaletteColorCount - 1));
  if (!drawColorPalette(h, b, l, f, selected_part, opts)) return false;
  outfit.lookHead = h;
  outfit.lookBody = b;
  outfit.lookLegs = l;
  outfit.lookFeet = f;
  return true;
}

bool drawDirectionRotator(uint8_t &direction, float avail_width, const char *id_prefix) {
  bool changed = false;
  ImGui::PushID(id_prefix ? id_prefix : "Dir");
  const float frame_h = ImGui::GetFrameHeight();
  const float sp = std::min(ImGui::GetStyle().ItemSpacing.x, 4.0f);
  const float total_w = std::max(frame_h * 2.0f + sp * 2.0f + 44.0f, avail_width);
  const float label_w = std::max(44.0f, total_w - frame_h * 2.0f - sp * 2.0f);

  if (Utils::RenderSquareIconButton("Prev", ICON_FA_CHEVRON_LEFT, "Rotate left")) {
    direction = static_cast<uint8_t>((direction + 3u) & 3u);
    changed = true;
  }
  ImGui::SameLine(0.0f, sp);
  const char *lbl = directionName(direction);
  const float cur_x = ImGui::GetCursorPosX();
  ImGui::SetCursorPosX(cur_x + std::max(0.0f, (label_w - ImGui::CalcTextSize(lbl).x) * 0.5f));
  ImGui::AlignTextToFramePadding();
  ImGui::TextUnformatted(lbl);
  ImGui::SameLine();
  ImGui::SetCursorPosX(cur_x + label_w + sp);
  if (Utils::RenderSquareIconButton("Next", ICON_FA_CHEVRON_RIGHT, "Rotate right")) {
    direction = static_cast<uint8_t>((direction + 1u) & 3u);
    changed = true;
  }
  ImGui::PopID();
  return changed;
}

Rendering::Texture *resolvePreviewTexture(
    const Domain::Outfit &outfit, int dir, bool animate, int64_t elapsed_ms,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager, bool show_outfit, bool show_mount) {
  if (!client_data || !sprite_manager) return nullptr;

  const IO::ClientItem *outfit_data =
      (show_outfit && outfit.lookType != 0) ? client_data->getOutfitData(outfit.lookType) : nullptr;
  const IO::ClientItem *mount_data =
      (show_mount && outfit.lookMount != 0) ? client_data->getOutfitData(outfit.lookMount) : nullptr;
  if (!outfit_data && !mount_data) return nullptr;

  const int64_t anim_ms = animate ? elapsed_ms : 0;
  Rendering::ResolvedCreatureFrame body_res{};
  if (outfit_data) {
    body_res = Rendering::CreatureAnimation::resolveStandingFrame(*outfit_data, animate, anim_ms);
  }
  Rendering::ResolvedCreatureFrame mount_res{};
  if (mount_data) {
    mount_res = Rendering::CreatureAnimation::resolveStandingFrame(*mount_data, animate, anim_ms);
  }

  Domain::Outfit effective = outfit;
  if (!outfit_data) effective.lookType = 0;
  if (!mount_data) effective.lookMount = 0;
  return sprite_manager->getUiSpriteFactory().getOutfitTexture(
      outfit_data, effective, dir, body_res.frame, body_res.use_walking_group,
      mount_data, mount_res.frame, mount_res.use_walking_group);
}

Rendering::Texture *resolveBrowserCardTexture(
    uint16_t entry_id, bool is_mount, bool use_mount_colors,
    const Domain::Outfit &colors_and_addons, bool animate, int64_t elapsed_ms,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager) {
  if (!client_data || !sprite_manager || entry_id == 0) return nullptr;
  const IO::ClientItem *data = client_data->getOutfitData(entry_id);
  if (!data) return nullptr;
  const auto res = Rendering::CreatureAnimation::resolveStandingFrame(
      *data, animate, animate ? elapsed_ms : 0);

  if (is_mount && use_mount_colors) {
    Domain::Outfit mount_only = colors_and_addons;
    mount_only.lookType = 0;
    mount_only.lookAddons = 0;
    mount_only.lookMount = entry_id;
    return sprite_manager->getUiSpriteFactory().getOutfitTexture(
        nullptr, mount_only, 2, 0, false, data, res.frame, res.use_walking_group);
  }

  Domain::Outfit card_outfit = colors_and_addons;
  if (is_mount) card_outfit.lookAddons = 0;
  return sprite_manager->getUiSpriteFactory().getOutfitTexture(
      data, card_outfit, 2, res.frame, res.use_walking_group);
}

} // namespace MapEditor::UI::OutfitWidgets
