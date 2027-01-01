#pragma once

#include <cstdint>
#include <imgui.h>
#include <optional>
#include <string_view>

namespace MapEditor {

namespace Domain {
struct Creature;
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
} // namespace Domain

namespace Rendering {
class Texture;
} // namespace Rendering

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::Properties {

struct PropertyHeaderContext {
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  const Services::AppSettings *app_settings = nullptr;
};

struct ItemSlotIconContext {
  const Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
};

// Draws an item's technical indicator, fitted sprite texture, or fallback
// cube glyph inside [icon_min, icon_max].
void renderItemSlotIcon(ImDrawList *dl, const Domain::ItemType *type,
                        std::optional<uint16_t> subtype, ImVec2 icon_min,
                        ImVec2 icon_max, const ItemSlotIconContext &ctx,
                        float alpha_scale = 1.0f);

// Overload deriving fluid/splash/stackable subtype automatically from `item`.
void renderItemSlotIcon(ImDrawList *dl, const Domain::Item &item,
                        const Domain::ItemType *type, ImVec2 icon_min,
                        ImVec2 icon_max, const ItemSlotIconContext &ctx,
                        float alpha_scale = 1.0f);

// Optional live preview overrides driven by the user's current edit buffer
// (Rotate-to variant server_id and Stackable/Charges/Fluid subtype).
struct ItemHeaderPreviewOverride {
  std::optional<uint32_t> server_id;
  std::optional<uint16_t> subtype;
};

// Resolves a creature's preview texture facing `direction` (0=N, 1=E, 2=S, 3=W).
[[nodiscard]] Rendering::Texture *
resolveCreatureDirectionTexture(const Domain::Creature &creature,
                                const PropertyHeaderContext &ctx,
                                int direction);

// Renders a 32x32 item sprite preview, bold item Name (Body), and
// "SID: X  CID: Y" (or "ID: X" when cid == 0 || cid == sid) in Small.
void renderItemPropertyHeader(
    const Domain::Item &item, const PropertyHeaderContext &ctx,
    std::string_view subtitle = {},
    const ItemHeaderPreviewOverride &preview_override = {});

// Renders a 32x32 creature sprite preview, bold creature Name (Body),
// native Monster/NPC subtitle with optional position in Small.
// direction_override >= 0 previews the creature facing that direction (0..3).
void renderCreaturePropertyHeader(const Domain::Creature &creature,
                                  const PropertyHeaderContext &ctx,
                                  std::string_view subtitle = {},
                                  int direction_override = -1);

} // namespace UI::Properties
} // namespace MapEditor
