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
  return resolveItemTypePreview(
      brush, clientData->getItemTypeByServerId(itemId), itemId, spriteManager,
      animate, elapsed_ms);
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
    return lookId != 0 ? std::optional<uint16_t>{lookId} : std::nullopt;
  }
  if (const auto lookId = static_cast<uint16_t>(brush.getLookId());
      lookId != 0) {
    return lookId;
  }
  return std::nullopt;
}

} // namespace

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
      if (!itemType) {
        itemType = clientData->getItemTypeByServerId(
            static_cast<uint16_t>(preview.numericId));
      }
      const auto resolved = resolveItemTypePreview(
          *brush, itemType, preview.numericId, spriteManager, animate,
          elapsed_ms);
      if (resolved.texture) {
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
