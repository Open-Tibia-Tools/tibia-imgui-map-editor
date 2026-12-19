#pragma once

#include "Brushes/Core/IBrush.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include <cstdint>

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
struct Outfit;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {
class Texture;
} // namespace MapEditor::Rendering

namespace MapEditor::UI::Utils {

struct ResolvedBrushPreview {
  Rendering::Texture *texture = nullptr;
  bool isCreature = false;
  bool isItem = false;
  uint32_t previewId = 0;
  std::string fallbackLabel;
};

ResolvedBrushPreview
ResolveBrushPreview(const Brushes::IBrush *brush,
                    Services::ClientDataService *clientData,
                    Services::SpriteManager *spriteManager,
                    bool animate = false, int64_t elapsed_ms = 0);

} // namespace MapEditor::UI::Utils
