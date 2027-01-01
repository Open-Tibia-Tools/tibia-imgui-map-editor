#include "BrushPreviewResolver.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/CreatureBrush.h"
#include "PreviewUtils.h"
#include "Rendering/Animation/ItemAnimation.h"
#include <optional>

namespace MapEditor::UI::Utils {

namespace {

std::string fallbackLabelForBrush(const Brushes::IBrush &brush) {
  if (!brush.getName().empty()) {
    return brush.getName();
  }
  switch (brush.getType()) {
  case Brushes::BrushType::Spawn:
    return "Spawn";
  case Brushes::BrushType::House:
    return "House";
  case Brushes::BrushType::HouseExit:
    return "Exit";
  case Brushes::BrushType::Waypoint:
    return "WP";
  case Brushes::BrushType::TownTemple:
    return "Town";
  case Brushes::BrushType::Flag:
  case Brushes::BrushType::Zone:
    return "Zone";
  case Brushes::BrushType::OptionalBorder:
    return "Border";
  case Brushes::BrushType::Eraser:
    return "Erase";
  case Brushes::BrushType::Door:
    return "Door";
  case Brushes::BrushType::Placeholder:
    return "Missing";
  default:
    return "?";
  }
}

ResolvedBrushPreview resolveItemTypePreview(
    const Brushes::IBrush &brush, const Domain::ItemType *itemType,
    uint32_t previewId, Services::SpriteManager *spriteManager, bool animate,
    int64_t elapsed_ms) {
  if (!itemType || !spriteManager) {
    return {.fallbackLabel = fallbackLabelForBrush(brush)};
  }
  const int frame =
      (animate && itemType->frames > 1)
          ? Rendering::ItemAnimation::getPhase(*itemType, elapsed_ms, 0, 0, 0)
          : 0;
  if (const Core::UiTextureRegion region =
          GetItemPreview(*spriteManager, itemType, std::nullopt, frame)) {
    return {.region = region, .isItem = true, .previewId = previewId};
  }
  return {.fallbackLabel = fallbackLabelForBrush(brush)};
}

ResolvedBrushPreview resolveServerItemPreview(
    const Brushes::IBrush &brush, uint32_t itemId,
    const Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, bool animate, int64_t elapsed_ms) {
  if (!clientData || !spriteManager || itemId == 0) {
    return {.fallbackLabel = fallbackLabelForBrush(brush)};
  }
  auto res = resolveItemTypePreview(
      brush, clientData->getItemTypeByServerId(itemId), itemId, spriteManager,
      animate, elapsed_ms);
  if (res.region.isValid()) {
    res.resolvedServerId = itemId;
  }
  return res;
}

std::optional<uint32_t> resolveUnambiguousServerIdForClientId(
    uint32_t clientId, const Services::ClientDataService *clientData) {
  if (!clientData || clientId == 0) {
    return std::nullopt;
  }
  const auto &store = clientData->getItemDefinitionStore();
  const auto matches = store.findAllByClientId(clientId);
  if (matches.empty()) {
    return std::nullopt;
  }
  const auto *first = store.getItemTypeByServerId(matches.front());
  if (!first) {
    return std::nullopt;
  }
  for (uint32_t serverId : matches) {
    const auto *def = store.getItemTypeByServerId(serverId);
    if (!def || def->flags != first->flags || def->group != first->group ||
        def->item_type != first->item_type ||
        def->client_id != first->client_id) {
      return std::nullopt;
    }
  }
  return matches.front();
}

std::optional<uint32_t> fallbackServerItemId(const Brushes::IBrush &brush) {
  const uint16_t id = brush.getPreviewItemId();
  return id != 0 ? std::optional<uint32_t>{id} : std::nullopt;
}

} // namespace

std::optional<uint32_t>
ResolveBrushDisplayServerId(const Brushes::IBrush *brush,
                            const Services::ClientDataService *clientData) {
  if (!brush || !clientData) {
    return std::nullopt;
  }
  const auto preview = brush->getPreviewDescriptor();
  switch (preview.kind) {
  case Brushes::BrushPreviewKind::ServerItem:
    if (preview.numericId != 0 &&
        clientData->getItemTypeByServerId(preview.numericId)) {
      return preview.numericId;
    }
    break;
  case Brushes::BrushPreviewKind::ClientItem:
    if (preview.numericId != 0 &&
        clientData->getItemTypeByClientId(preview.numericId)) {
      return resolveUnambiguousServerIdForClientId(preview.numericId,
                                                   clientData);
    }
    break;
  case Brushes::BrushPreviewKind::Symbolic:
  case Brushes::BrushPreviewKind::ClientSprite:
  case Brushes::BrushPreviewKind::Creature:
    return std::nullopt;
  case Brushes::BrushPreviewKind::None:
    break;
  }
  if (const auto fallbackId = fallbackServerItemId(*brush);
      fallbackId.has_value() &&
      clientData->getItemTypeByServerId(*fallbackId)) {
    return *fallbackId;
  }
  return std::nullopt;
}

ResolvedBrushPreview ResolveBrushPreview(const Brushes::IBrush *brush,
                                         const Services::ClientDataService *clientData,
                                         Services::SpriteManager *spriteManager,
                                         bool animate, int64_t elapsed_ms) {
  if (!brush) {
    return {};
  }

  const auto preview = brush->getPreviewDescriptor();
  switch (preview.kind) {
  case Brushes::BrushPreviewKind::ServerItem: {
    if (preview.numericId != 0) {
      const auto resolved = resolveServerItemPreview(
          *brush, preview.numericId, clientData, spriteManager, animate,
          elapsed_ms);
      if (resolved.region.isValid()) {
        return resolved;
      }
    }
    break;
  }
  case Brushes::BrushPreviewKind::ClientItem: {
    if (clientData && spriteManager && preview.numericId != 0) {
      if (const Domain::ItemType *itemType =
              clientData->getItemTypeByClientId(preview.numericId)) {
        auto resolved = resolveItemTypePreview(
            *brush, itemType, preview.numericId, spriteManager, animate,
            elapsed_ms);
        if (resolved.region.isValid()) {
          resolved.resolvedServerId = resolveUnambiguousServerIdForClientId(
              preview.numericId, clientData);
          return resolved;
        }
      }
    }
    break;
  }
  case Brushes::BrushPreviewKind::ClientSprite: {
    if (!spriteManager) {
      return {.fallbackLabel = fallbackLabelForBrush(*brush)};
    }
    auto &texture =
        spriteManager->getOverlaySpriteCache().getTextureOrPlaceholder(
            preview.numericId);
    if (texture.isValid()) {
      return {.region = texture.fullRegion(), .previewId = preview.numericId};
    }
    return {.previewId = preview.numericId,
            .fallbackLabel = fallbackLabelForBrush(*brush)};
  }
  case Brushes::BrushPreviewKind::Creature: {
    if (clientData && spriteManager) {
      const auto *cb = Brushes::asBrush<Brushes::CreatureBrush>(brush);
      const bool isNpc = cb && cb->isNpc();
      const Domain::Outfit resolvedOutfit =
          clientData->resolveCreatureDisplayOutfit(preview.outfit,
                                                   brush->getName(), isNpc);
      auto creaturePreview = GetCreaturePreview(
          *clientData, *spriteManager, resolvedOutfit,
          {.animate = animate,
           .elapsed_ms = elapsed_ms,
           .outfit_already_resolved = true});
      if (creaturePreview.region.isValid()) {
        return {.region = creaturePreview.region,
                .isCreature = true,
                .previewId = static_cast<uint32_t>(resolvedOutfit.lookType)};
      }
    }
    return {.fallbackLabel = fallbackLabelForBrush(*brush)};
  }
  case Brushes::BrushPreviewKind::Symbolic:
    return {.fallbackLabel = preview.label.empty()
                                 ? fallbackLabelForBrush(*brush)
                                 : preview.label};
  case Brushes::BrushPreviewKind::None:
    break;
  }

  if (const auto itemId = fallbackServerItemId(*brush); itemId.has_value()) {
    const auto resolved = resolveServerItemPreview(
        *brush, *itemId, clientData, spriteManager, animate, elapsed_ms);
    if (resolved.region.isValid()) {
      return resolved;
    }
  }

  return {.fallbackLabel = fallbackLabelForBrush(*brush)};
}

} // namespace MapEditor::UI::Utils
