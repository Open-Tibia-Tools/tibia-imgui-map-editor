#include "UI/Widgets/Properties/PropertyHeaderWidget.h"

#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kHeaderIconSize = 36.0f;
constexpr float kHeaderIconPad = 2.0f;

void drawHeaderBoxChrome(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max) {
  dl->AddRectFilled(box_min, box_max, ImGui::GetColorU32(ImGuiCol_FrameBg),
                    3.0f);
  dl->AddRect(box_min, box_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
}

void drawCenteredFallbackGlyph(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max,
                               const char *glyph) {
  const ImVec2 sz = ImGui::CalcTextSize(glyph);
  const ImVec2 pos(
      std::floor(box_min.x + (box_max.x - box_min.x - sz.x) * 0.5f),
      std::floor(box_min.y + (box_max.y - box_min.y - sz.y) * 0.5f));
  dl->AddText(pos, ImGui::ColorConvertFloat4ToU32(SemanticColors::MutedText()),
              glyph);
}

void drawFittedHeaderTexture(ImDrawList *dl, const Rendering::Texture *tex,
                             ImVec2 box_min, ImVec2 box_max) {
  const Utils::FittedRect fit = Utils::FitSpriteInSlot(
      ImVec2(box_min.x + kHeaderIconPad, box_min.y + kHeaderIconPad),
      ImVec2(box_max.x - kHeaderIconPad, box_max.y - kHeaderIconPad),
      static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
  dl->AddImage(
      static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
      ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
      ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
}

[[nodiscard]] Rendering::Texture *
resolveCreatureHeaderTexture(const Domain::Creature &creature,
                             const PropertyHeaderContext &ctx,
                             int direction_override) {
  if (!ctx.client_data || !ctx.sprite_manager) {
    return nullptr;
  }
  ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
      ctx.sprite_manager->getGeneration());

  if (direction_override >= 0) {
    const Domain::Outfit effective =
        ctx.client_data->resolveCreatureDisplayOutfit(
            creature.outfit, creature.name, creature.is_npc);
    if (effective.lookType != 0) {
      if (auto *tex = OutfitWidgets::resolvePreviewTexture(
              effective, direction_override & 3, false, 0, ctx.client_data,
              ctx.sprite_manager)) {
        return tex;
      }
    }
  }

  const Utils::CreaturePreviewOptions opts{
      .kind = creature.is_npc ? Utils::CreaturePreviewKind::Npc
                              : Utils::CreaturePreviewKind::Monster,
      .animate = false,
      .elapsed_ms = 0,
  };
  if (Domain::hasAppearance(creature.outfit)) {
    return Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager,
                                     creature.outfit, opts)
        .texture;
  }
  return Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager,
                                   creature.name, opts)
      .texture;
}

} // namespace

void renderStatusPill(std::string_view label, const ImVec4 &accent_color,
                      const ImVec4 &text_color, std::string_view icon) {
  Typography::ScopedFont small_font(Typography::Role::Small);

  std::array<char, 128> buf{};
  size_t len = 0;
  if (!icon.empty() && !label.empty()) {
    const auto res =
        std::format_to_n(buf.data(), buf.size() - 1, "{} {}", icon, label);
    len = static_cast<size_t>(res.out - buf.data());
  } else if (!label.empty()) {
    const auto res = std::format_to_n(buf.data(), buf.size() - 1, "{}", label);
    len = static_cast<size_t>(res.out - buf.data());
  } else if (!icon.empty()) {
    const auto res = std::format_to_n(buf.data(), buf.size() - 1, "{}", icon);
    len = static_cast<size_t>(res.out - buf.data());
  }
  buf[len] = '\0';

  const ImVec2 text_sz = ImGui::CalcTextSize(buf.data(), buf.data() + len);
  constexpr float kPadX = 6.0f;
  constexpr float kPadY = 2.0f;
  const ImVec2 pill_sz(text_sz.x + kPadX * 2.0f, text_sz.y + kPadY * 2.0f);

  const ImVec2 min_p = ImGui::GetCursorScreenPos();
  const ImVec2 max_p(min_p.x + pill_sz.x, min_p.y + pill_sz.y);
  ImGui::Dummy(pill_sz);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 bg_col =
      ImGui::ColorConvertFloat4ToU32(SemanticColors::BadgeBg(accent_color));
  const ImU32 border_col = ImGui::ColorConvertFloat4ToU32(
      ImVec4(accent_color.x, accent_color.y, accent_color.z, 0.45f));
  const ImU32 fg_col = ImGui::ColorConvertFloat4ToU32(text_color);

  dl->AddRectFilled(min_p, max_p, bg_col, 3.0f);
  dl->AddRect(min_p, max_p, border_col, 3.0f);
  dl->AddText(ImVec2(std::floor(min_p.x + kPadX), std::floor(min_p.y + kPadY)),
              fg_col, buf.data(), buf.data() + len);
}

void renderItemPropertyHeader(const Domain::Item &item,
                              const PropertyHeaderContext &ctx,
                              std::string_view subtitle) {
  const Domain::ItemType *type = item.getType();
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(item.getServerId());
  }

  const uint32_t sid = item.getServerId();
  const uint32_t cid =
      (item.getClientId() != 0u) ? item.getClientId()
                                 : (type ? type->client_id : 0u);

  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kHeaderIconSize, box_min.y + kHeaderIconSize);
  ImGui::Dummy(ImVec2(kHeaderIconSize, kHeaderIconSize));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawHeaderBoxChrome(dl, box_min, box_max);

  bool drew_preview = false;
  const auto indicator =
      Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, indicator,
                      ImVec2(box_min.x + kHeaderIconPad, box_min.y + kHeaderIconPad),
                      ImVec2(box_max.x - kHeaderIconPad, box_max.y - kHeaderIconPad));
    drew_preview = true;
  } else if (ctx.sprite_manager && type) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
    const bool uses_subtype =
        type->isFluidContainer() || type->isSplash() || type->isStackable();
    const std::optional<uint16_t> subtype =
        uses_subtype ? std::optional<uint16_t>(item.getSubtype()) : std::nullopt;
    if (const auto *tex =
            Utils::GetItemPreview(*ctx.sprite_manager, type, subtype, 0);
        tex && tex->isValid()) {
      drawFittedHeaderTexture(dl, tex, box_min, box_max);
      drew_preview = true;
    }
  }
  if (!drew_preview) {
    drawCenteredFallbackGlyph(dl, box_min, box_max, ICON_FA_CUBE);
  }

  ImGui::SameLine();
  ImGui::BeginGroup();
  {
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    const std::string display_name =
        (type && !type->name.empty()) ? type->name : std::format("Item #{}", sid);
    ImGui::TextColored(SemanticColors::HeaderText(), "%s", display_name.c_str());
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const std::string id_line =
        (cid == 0u || cid == sid)
            ? std::format("ID: {}", sid)
            : std::format("SID: {}  CID: {}", sid, cid);
    if (subtitle.empty()) {
      ImGui::TextColored(SemanticColors::MutedText(), "%s", id_line.c_str());
    } else {
      const std::string full = std::format("{} - {}", id_line, subtitle);
      ImGui::TextColored(SemanticColors::MutedText(), "%s", full.c_str());
    }
  }
  ImGui::EndGroup();
}

void renderCreaturePropertyHeader(const Domain::Creature &creature,
                                  const PropertyHeaderContext &ctx,
                                  std::string_view subtitle,
                                  int direction_override) {
  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kHeaderIconSize, box_min.y + kHeaderIconSize);
  ImGui::Dummy(ImVec2(kHeaderIconSize, kHeaderIconSize));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawHeaderBoxChrome(dl, box_min, box_max);

  if (const auto *tex =
          resolveCreatureHeaderTexture(creature, ctx, direction_override);
      tex && tex->isValid()) {
    drawFittedHeaderTexture(dl, tex, box_min, box_max);
  } else {
    drawCenteredFallbackGlyph(dl, box_min, box_max,
                              creature.is_npc ? ICON_FA_USER : ICON_FA_DRAGON);
  }

  ImGui::SameLine();
  ImGui::BeginGroup();
  {
    {
      Typography::ScopedFont title_font(Typography::Role::Body,
                                        Typography::Weight::Bold);
      const char *name =
          creature.name.empty() ? "Unnamed Creature" : creature.name.c_str();
      ImGui::TextColored(SemanticColors::HeaderText(), "%s", name);
    }
    ImGui::SameLine();
    if (creature.is_npc) {
      renderStatusPill("NPC", SemanticColors::INFO, SemanticColors::InfoText(),
                       ICON_FA_USER);
    } else {
      renderStatusPill("Monster", SemanticColors::DANGER,
                       SemanticColors::DangerText(), ICON_FA_DRAGON);
    }
  }
  if (!subtitle.empty()) {
    Typography::ScopedFont small_font(Typography::Role::Small);
    ImGui::TextColored(SemanticColors::MutedText(), "%.*s",
                       static_cast<int>(subtitle.size()), subtitle.data());
  }
  ImGui::EndGroup();
}

} // namespace MapEditor::UI::Properties
