#pragma once

#include "UI/Helpers/BrushTooltipModel.h"

#include <cstdint>
#include <string_view>

namespace MapEditor::Brushes {
class BrushRegistry;
class IBrush;
} // namespace MapEditor::Brushes

namespace MapEditor::Services {
class ClientDataService;
class TechnicalItemRegistry;
class UiSpriteFactory;
} // namespace MapEditor::Services

namespace MapEditor::UI {

/**
 * Pure ImGui-free collector inputs for extracting TooltipBrushFacts from
 * runtime brush/item services.
 */
struct TooltipCollectContext {
  const Brushes::BrushRegistry *brushRegistry = nullptr;
  const Services::ClientDataService *clientData = nullptr;
  const Services::TechnicalItemRegistry *technicalItems = nullptr;
  const Services::UiSpriteFactory *spriteFactory = nullptr;
  // Optional search / Filter-all context (leave empty in normal mode).
  std::string_view sourcePalette{};
  std::string_view sourceTileset{};
  bool showJumpHint = false;
};

[[nodiscard]] TooltipBrushFacts
collectBrushTooltipFacts(const Brushes::IBrush &brush,
                         const TooltipCollectContext &ctx);

[[nodiscard]] Core::Tooltips::TooltipCardData
buildTooltipCardForBrush(const Brushes::IBrush &brush,
                         const TooltipCollectContext &ctx);

[[nodiscard]] Core::Tooltips::TooltipCardData
buildTooltipCardForRawItem(uint16_t serverItemId,
                           const TooltipCollectContext &ctx);

} // namespace MapEditor::UI
