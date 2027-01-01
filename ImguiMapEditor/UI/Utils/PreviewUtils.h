#pragma once

#include "Core/UiTextureRegion.h"
#include "Domain/FluidColorMap.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace MapEditor::Services {
class SpriteManager;
class ClientDataService;
} // namespace MapEditor::Services

namespace MapEditor::Domain {
class ItemDefinition;
using ItemType = ItemDefinition;
struct Outfit;
} // namespace MapEditor::Domain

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

// Retrieves a preview texture region for an item via UiSpriteFactory.
[[nodiscard]] Core::UiTextureRegion
GetItemPreview(Services::SpriteManager &spriteManager,
               const Domain::ItemType *itemType,
               std::optional<uint16_t> subtype = std::nullopt, int frame = 0,
               std::optional<Domain::FluidMapping> fluid_mapping = std::nullopt);

// Result struct for creature preview to include recommended size
struct CreaturePreviewResult {
  Core::UiTextureRegion region{};
  float size = 32.0f; // Recommended max pixel dimension (default 32)
  float width = 32.0f;
  float height = 32.0f;

  [[nodiscard]] explicit constexpr operator bool() const noexcept {
    return region.isValid();
  }
};

enum class CreaturePreviewKind : uint8_t {
  Monster = 0,
  Npc = 1,
  Any = 2,
};

struct CreaturePreviewOptions {
  CreaturePreviewKind kind = CreaturePreviewKind::Any;
  bool animate = false;
  int64_t elapsed_ms = 0;
  bool outfit_already_resolved = false;
};

// Retrieves a preview texture and size for a creature by name.
// Kind lookup is strict for Monster/Npc and kind-agnostic only for Any.
[[nodiscard]] CreaturePreviewResult
GetCreaturePreview(const Services::ClientDataService &clientData,
                   Services::SpriteManager &spriteManager,
                   std::string_view name,
                   CreaturePreviewOptions options = {});

// Retrieves a preview texture and size for a creature by outfit.
[[nodiscard]] CreaturePreviewResult
GetCreaturePreview(const Services::ClientDataService &clientData,
                   Services::SpriteManager &spriteManager,
                   const Domain::Outfit &outfit,
                   CreaturePreviewOptions options = {});

} // namespace MapEditor::UI::Utils
