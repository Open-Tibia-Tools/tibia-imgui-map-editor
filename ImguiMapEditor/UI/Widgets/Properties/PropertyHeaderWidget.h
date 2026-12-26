#pragma once

#include <imgui.h>
#include <string_view>

namespace MapEditor {

namespace Domain {
struct Creature;
class Item;
} // namespace Domain

namespace Services {
struct AppSettings;
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services

namespace UI::Properties {

struct PropertyHeaderContext {
  Services::ClientDataService *client_data = nullptr;
  Services::SpriteManager *sprite_manager = nullptr;
  const Services::TechnicalItemRegistry *technical_items = nullptr;
  const Services::AppSettings *app_settings = nullptr;
};

// Renders a compact theme-aware rounded badge pill (WCAG AA across all themes).
void renderStatusPill(std::string_view label, const ImVec4 &accent_color,
                      const ImVec4 &text_color, std::string_view icon = {});

// Renders a 32x32 item sprite preview, bold item Name (Body), and
// "SID: X  CID: Y" (or "ID: X" when cid == 0 || cid == sid) in Small.
void renderItemPropertyHeader(const Domain::Item &item,
                              const PropertyHeaderContext &ctx,
                              std::string_view subtitle = {});

// Renders a 32x32 creature sprite preview, bold creature Name (Body),
// Monster/NPC badge pill, and optional subtitle in Small.
// direction_override >= 0 previews the creature facing that direction (0..3).
void renderCreaturePropertyHeader(const Domain::Creature &creature,
                                  const PropertyHeaderContext &ctx,
                                  std::string_view subtitle = {},
                                  int direction_override = -1);

} // namespace UI::Properties
} // namespace MapEditor
