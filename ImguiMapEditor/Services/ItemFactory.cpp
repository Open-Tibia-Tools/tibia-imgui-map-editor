#include "ItemFactory.h"
#include "Domain/FluidColorMap.h"
#include <algorithm>

namespace MapEditor::Services {

std::unique_ptr<Domain::Item>
ItemFactory::create(uint16_t server_id, const Domain::ItemType *type,
                    std::optional<uint16_t> subtype) {
  uint16_t resolved_subtype = 1;
  uint16_t default_charges = 0;

  if (subtype.has_value()) {
    resolved_subtype = *subtype;
  } else if (type) {
    if (type->isFluidContainer()) {
      resolved_subtype = Domain::LIQUID_NONE;
    } else if (type->isSplash()) {
      resolved_subtype = Domain::LIQUID_WATER;
    } else if (type->charges > 0) {
      default_charges = static_cast<uint16_t>(
          std::min<uint32_t>(type->charges, uint32_t{65535u}));
      resolved_subtype = 1;
    }
  }

  auto item = std::make_unique<Domain::Item>(server_id, resolved_subtype);
  if (type) {
    item->setType(type);
    item->setClientId(type->client_id);
    if (default_charges > 0) {
      item->setCharges(default_charges);
    }
  }
  return item;
}

} // namespace MapEditor::Services
