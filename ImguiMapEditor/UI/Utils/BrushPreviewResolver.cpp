#include "BrushPreviewResolver.h"

#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/DoorBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Brushes/Types/RawBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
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
  if (auto *texture =
          GetItemPreview(*spriteManager, itemType, std::nullopt, frame)) {
    return {.texture = texture,
            .isItem = true,
            .previewId = previewId,
            .fallbackLabel = fallbackLabelForBrush(brush)};
  }
  return {.fallbackLabel = fallbackLabelForBrush(brush)};
}

ResolvedBrushPreview resolveServerItemPreview(
    const Brushes::IBrush &brush, uint16_t itemId,
    Services::ClientDataService *clientData,
    Services::SpriteManager *spriteManager, bool animate, int64_t elapsed_ms) {
  if (!clientData || !spriteManager || itemId == 0) {
    return {.fallbackLabel = fallbackLabelForBrush(brush)};
  }
  auto res = resolveItemTypePreview(
      brush, clientData->getItemTypeByServerId(itemId), itemId, spriteManager,
      animate, elapsed_ms);
  if (res.texture) {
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

std::optional<uint16_t> fallbackServerItemId(const Brushes::IBrush &brush) {
  if (auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(&brush)) {
    return rawBrush->getItemId();
  }
  if (auto *groundBrush = dynamic_cast<const Brushes::GroundBrush *>(&brush)) {
    return groundBrush->getPreviewItemId();
  }
  if (auto *wallBrush = dynamic_cast<const Brushes::WallBrush *>(&brush)) {
    return wallBrush->getPreviewItemId();
  }
  if (auto *carpetBrush = dynamic_cast<const Brushes::CarpetBrush *>(&brush)) {
    return carpetBrush->getPreviewItemId();
  }
  if (auto *tableBrush = dynamic_cast<const Brushes::TableBrush *>(&brush)) {
    return tableBrush->getPreviewItemId();
  }
  if (auto *doorBrush = dynamic_cast<const Brushes::DoorBrush *>(&brush)) {
    const auto lookId = static_cast<uint16_t>(doorBrush->getLookId());
    if (lookId != 0) {
      return lookId;
    }
    const auto fallbackId = doorBrush->getFallbackItemId();
    return fallbackId != 0 ? std::optional<uint16_t>{fallbackId} : std::nullopt;
  }
  if (const auto lookId = static_cast<uint16_t>(brush.getLookId());
      lookId != 0) {
    return lookId;
  }
  return std::nullopt;
}

} // namespace

std::optional<uint32_t>
ResolveBrushDisplayServerId(const Brushes::IBrush *brush,
                            const Services::ClientDataService *clientData) {
  if (!brush || !clientData) {
    return std::nullopt;
  }
  const auto preview = brush->getPreviewDescriptor();
  if (preview.kind == Brushes::BrushPreviewKind::ServerItem &&
      preview.numericId != 0) {
    if (clientData->getItemTypeByServerId(preview.numericId)) {
      return preview.numericId;
    }
    return std::nullopt;
  }
  if (preview.kind == Brushes::BrushPreviewKind::ClientItem &&
      preview.numericId != 0) {
    return resolveUnambiguousServerIdForClientId(preview.numericId, clientData);
  }
  if (const auto fallbackId = fallbackServerItemId(*brush);
      fallbackId.has_value() &&
      clientData->getItemTypeByServerId(*fallbackId)) {
    return *fallbackId;
  }
  return std::nullopt;
}

ResolvedBrushPreview ResolveBrushPreview(const Brushes::IBrush *brush,
                                         Services::ClientDataService *clientData,
                                         Services::SpriteManager *spriteManager,
                                         bool animate, int64_t elapsed_ms) {
  if (!brush) {
    return {};
  }

  const auto preview = brush->getPreviewDescriptor();
  switch (preview.kind) {
  case Brushes::BrushPreviewKind::ServerItem: {
    const auto resolved = resolveServerItemPreview(
        *brush, static_cast<uint16_t>(preview.numericId), clientData,
        spriteManager, animate, elapsed_ms);
    if (resolved.texture) {
      return resolved;
    }
    break; // Fall through to fallbackServerItemId if missing
  }
  case Brushes::BrushPreviewKind::ClientItem: {
    if (clientData && spriteManager && preview.numericId != 0) {
      const Domain::ItemType *itemType =
          clientData->getItemTypeByClientId(preview.numericId);
      const bool matchedByClientId = (itemType != nullptr);
      if (!itemType) {
        itemType = clientData->getItemTypeByServerId(
            static_cast<uint16_t>(preview.numericId));
      }
      auto resolved = resolveItemTypePreview(
          *brush, itemType, preview.numericId, spriteManager, animate,
          elapsed_ms);
      if (resolved.texture) {
        resolved.resolvedServerId =
            matchedByClientId
                ? resolveUnambiguousServerIdForClientId(preview.numericId,
                                                        clientData)
                : std::optional<uint32_t>{itemType->server_id};
        return resolved;
      }
    }
    break;
  }
  case Brushes::BrushPreviewKind::ClientSprite: {
    if (!spriteManager) {
      break;
    }
    auto &texture =
        spriteManager->getOverlaySpriteCache().getTextureOrPlaceholder(
            preview.numericId);
    return {.texture = &texture,
            .previewId = preview.numericId,
            .fallbackLabel = fallbackLabelForBrush(*brush)};
  }
  case Brushes::BrushPreviewKind::Creature: {
    if (!clientData || !spriteManager) {
      break;
    }
    auto creaturePreview = GetCreaturePreview(
        *clientData, *spriteManager, preview.outfit, animate, elapsed_ms);
    if (creaturePreview.texture) {
      return {.texture = creaturePreview.texture,
              .isCreature = true,
              .previewId = static_cast<uint32_t>(preview.outfit.lookType),
              .fallbackLabel = fallbackLabelForBrush(*brush)};
    }
    break;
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
    if (resolved.texture) {
      return resolved;
    }
  }

  return {.fallbackLabel = fallbackLabelForBrush(*brush)};
}

} // namespace MapEditor::UI::Utils
