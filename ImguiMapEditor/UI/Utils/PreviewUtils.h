#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace MapEditor::Services {
class SpriteManager;
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
struct Outfit;
} // namespace MapEditor::Domain

namespace MapEditor::Rendering {
class Texture;
} // namespace MapEditor::Rendering

struct ImVec2;

namespace MapEditor::UI::Utils {

struct FittedRect {
  float min_x = 0.0f;
  float min_y = 0.0f;
  float max_x = 0.0f;
  float max_y = 0.0f;
};

// Uniform aspect-preserving fit centered inside [slot_min, slot_max].
[[nodiscard]] FittedRect FitSpriteInSlot(ImVec2 slot_min, ImVec2 slot_max,
                                         float tex_w, float tex_h) noexcept;

// Retrieves a preview texture for an item via UiSpriteFactory.
Rendering::Texture *
GetItemPreview(Services::SpriteManager &spriteManager,
               const Domain::ItemType *itemType,
               std::optional<uint16_t> subtype = std::nullopt, int frame = 0);

// Result struct for creature preview to include recommended size
struct CreaturePreviewResult {
  Rendering::Texture *texture = nullptr;
  float size = 32.0f; // Recommended max pixel dimension (default 32)
  float width = 32.0f;
  float height = 32.0f;

  operator bool() const { return texture != nullptr; }
};

// Retrieves a preview texture and size for a creature by name.
CreaturePreviewResult GetCreaturePreview(Services::ClientDataService &clientData,
                                         Services::SpriteManager &spriteManager,
                                         const std::string &name,
                                         bool animate = false,
                                         int64_t elapsed_ms = 0);

// Retrieves a preview texture and size for a creature by outfit.
CreaturePreviewResult GetCreaturePreview(Services::ClientDataService &clientData,
                                         Services::SpriteManager &spriteManager,
                                         const Domain::Outfit &outfit,
                                         bool animate = false,
                                         int64_t elapsed_ms = 0);

// Renders a preview texture inside a rounded card with aspect-ratio preservation.
bool RenderPreviewCard(Rendering::Texture *texture, float size,
                       bool is_selected, float rounding = 4.0f,
                       float padding = 2.0f);

} // namespace MapEditor::UI::Utils
