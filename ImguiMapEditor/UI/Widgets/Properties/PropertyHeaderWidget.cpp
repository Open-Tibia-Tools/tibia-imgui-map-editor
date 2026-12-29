#include "UI/Widgets/Properties/PropertyHeaderWidget.h"

#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/ImGuiTexture.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <imgui.h>
#include <optional>
#include <string_view>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kHeaderIconSize = 36.0f;
constexpr float kHeaderIconPad = 2.0f;

void drawHeaderBoxChrome(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max) {
  drawSpriteSlotChrome(dl, box_min, box_max);
}

void drawCenteredFallbackGlyph(ImDrawList *dl, ImVec2 box_min, ImVec2 box_max,
                               const char *glyph, float alpha_scale = 1.0f) {
  const ImVec2 sz = ImGui::CalcTextSize(glyph);
  const ImVec2 pos(
      std::floor(box_min.x + (box_max.x - box_min.x - sz.x) * 0.5f),
      std::floor(box_min.y + (box_max.y - box_min.y - sz.y) * 0.5f));
  ImVec4 col = SemanticColors::MutedText();
  col.w = std::clamp(col.w * alpha_scale, 0.0f, 1.0f);
  dl->AddText(pos, ImGui::ColorConvertFloat4ToU32(col), glyph);
}

void drawFittedHeaderTexture(ImDrawList *dl, const Rendering::Texture *tex,
                             ImVec2 box_min, ImVec2 box_max) {
  const Utils::FittedRect fit = Utils::FitSpriteInSlot(
      ImVec2(box_min.x + kHeaderIconPad, box_min.y + kHeaderIconPad),
      ImVec2(box_max.x - kHeaderIconPad, box_max.y - kHeaderIconPad),
      static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
      static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
  UI::addImageNearest(
      dl, Core::TextureHandle::fromUint(tex->id()),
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

void renderItemSlotIcon(ImDrawList *dl, const Domain::ItemType *type,
                        std::optional<uint16_t> subtype, ImVec2 icon_min,
                        ImVec2 icon_max, const ItemSlotIconContext &ctx,
                        float alpha_scale) {
  if (!dl) {
    return;
  }
  const float alpha = std::clamp(alpha_scale, 0.0f, 1.0f);
  const auto indicator =
      Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (indicator != Core::TileIndicatorType::None) {
    drawTileIndicator(dl, indicator, icon_min, icon_max, alpha);
    return;
  }
  if (ctx.sprite_manager && type) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
    if (const auto *tex =
            Utils::GetItemPreview(*ctx.sprite_manager, type, subtype, 0);
        tex && tex->isValid()) {
      const Utils::FittedRect fit = Utils::FitSpriteInSlot(
          icon_min, icon_max,
          static_cast<float>(std::max<uint32_t>(1u, tex->getWidth())),
          static_cast<float>(std::max<uint32_t>(1u, tex->getHeight())));
      const ImU32 tint =
          (alpha >= 0.999f)
              ? IM_COL32_WHITE
              : ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, alpha));
      UI::addImageNearest(
          dl, Core::TextureHandle::fromUint(tex->id()),
          ImVec2(fit.min_x, fit.min_y), ImVec2(fit.max_x, fit.max_y),
          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), tint);
      return;
    }
  }
  drawCenteredFallbackGlyph(dl, icon_min, icon_max, ICON_FA_CUBE, alpha);
}

void renderItemSlotIcon(ImDrawList *dl, const Domain::Item &item,
                        const Domain::ItemType *type, ImVec2 icon_min,
                        ImVec2 icon_max, const ItemSlotIconContext &ctx,
                        float alpha_scale) {
  const bool uses_subtype =
      type && (type->isFluidContainer() || type->isSplash() || type->isStackable());
  const std::optional<uint16_t> subtype =
      uses_subtype ? std::optional<uint16_t>(item.getSubtype()) : std::nullopt;
  renderItemSlotIcon(dl, type, subtype, icon_min, icon_max, ctx, alpha_scale);
}

Rendering::Texture *
resolveCreatureDirectionTexture(const Domain::Creature &creature,
                                const PropertyHeaderContext &ctx,
                                int direction) {
  return resolveCreatureHeaderTexture(creature, ctx, direction);
}

void renderItemPropertyHeader(
    const Domain::Item &item, const PropertyHeaderContext &ctx,
    std::string_view subtitle,
    const ItemHeaderPreviewOverride &preview_override) {
  const uint32_t sid = preview_override.server_id.value_or(item.getServerId());
  const bool overridden_sid = (sid != item.getServerId());
  const Domain::ItemType *type = overridden_sid ? nullptr : item.getType();
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(sid);
  }

  const uint32_t cid =
      (!overridden_sid && item.getClientId() != 0u)
          ? item.getClientId()
          : (type ? type->client_id : 0u);

  const ImVec2 box_min = ImGui::GetCursorScreenPos();
  const ImVec2 box_max(box_min.x + kHeaderIconSize, box_min.y + kHeaderIconSize);
  ImGui::Dummy(ImVec2(kHeaderIconSize, kHeaderIconSize));

  ImDrawList *dl = ImGui::GetWindowDrawList();
  drawHeaderBoxChrome(dl, box_min, box_max);

  const bool uses_subtype =
      type && (type->isFluidContainer() || type->isSplash() || type->isStackable());
  const std::optional<uint16_t> subtype =
      uses_subtype ? std::optional<uint16_t>(
                         preview_override.subtype.value_or(item.getSubtype()))
                   : std::nullopt;
  renderItemSlotIcon(
      dl, type, subtype,
      ImVec2(box_min.x + kHeaderIconPad, box_min.y + kHeaderIconPad),
      ImVec2(box_max.x - kHeaderIconPad, box_max.y - kHeaderIconPad),
      {.client_data = ctx.client_data,
       .sprite_manager = ctx.sprite_manager,
       .technical_items = ctx.technical_items});

  ImGui::SameLine();
  ImGui::BeginGroup();
  {
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    std::array<char, 48> fallback_buf{};
    const std::string_view display_name =
        (type && !type->name.empty())
            ? std::string_view(type->name)
            : MapEditor::Utils::formatToStack(fallback_buf, "Item #{}", sid);
    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::HeaderText());
    ImGui::TextUnformatted(display_name.data(),
                           display_name.data() + display_name.size());
    ImGui::PopStyleColor();
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    std::array<char, 64> id_buf{};
    const std::string_view id_line =
        (cid == 0u || cid == sid)
            ? MapEditor::Utils::formatToStack(id_buf, "ID: {}", sid)
            : MapEditor::Utils::formatToStack(id_buf, "SID: {}  CID: {}", sid,
                                              cid);
    if (subtitle.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(id_line.data(), id_line.data() + id_line.size());
      ImGui::PopStyleColor();
    } else {
      std::array<char, 160> full_buf{};
      const std::string_view full = MapEditor::Utils::formatToStack(
          full_buf, "{} - {}", id_line, subtitle);
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(full.data(), full.data() + full.size());
      ImGui::PopStyleColor();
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
    Typography::ScopedFont title_font(Typography::Role::Body,
                                      Typography::Weight::Bold);
    const char *name =
        creature.name.empty() ? "Unnamed Creature" : creature.name.c_str();
    ImGui::TextColored(SemanticColors::HeaderText(), "%s", name);
  }
  {
    Typography::ScopedFont small_font(Typography::Role::Small);
    const ImVec4 kind_col =
        creature.is_npc ? SemanticColors::InfoText() : SemanticColors::DangerText();
    const char *kind_label =
        creature.is_npc ? ICON_FA_USER " NPC" : ICON_FA_DRAGON " Monster";
    ImGui::TextColored(kind_col, "%s", kind_label);
    if (!subtitle.empty()) {
      ImGui::SameLine(0.0f, 0.0f);
      std::array<char, 128> sep_buf{};
      const std::string_view sep =
          MapEditor::Utils::formatToStack(sep_buf, " - {}", subtitle);
      ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::MutedText());
      ImGui::TextUnformatted(sep.data(), sep.data() + sep.size());
      ImGui::PopStyleColor();
    }
  }
  ImGui::EndGroup();
}

} // namespace MapEditor::UI::Properties
