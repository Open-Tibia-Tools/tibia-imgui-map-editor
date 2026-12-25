#include "ItemFactory.h"
#include "Domain/FluidColorMap.h"
#include <algorithm>

namespace MapEditor::Services {

std::unique_ptr<Domain::Item>
ItemFactory::create(uint16_t server_id, const Domain::ItemType *type,
                    ItemInitParams params) {
  uint16_t resolved_subtype = 1;
  std::optional<uint16_t> resolved_charges;

  const bool is_chargeable =
      type && (type->charges > 0 ||
               type->hasFlag(Domain::ItemFlag::ClientCharges) ||
               type->extra_chargeable);

  if (params.charges.has_value()) {
    if (!type || is_chargeable) {
      resolved_charges = *params.charges;
    }
  } else if (is_chargeable && params.subtype.has_value()) {
    resolved_charges = *params.subtype;
  } else if (type && type->charges > 0) {
    resolved_charges = static_cast<uint16_t>(
        std::min<uint32_t>(type->charges, uint32_t{65535u}));
  }

  if (params.subtype.has_value()) {
    if (is_chargeable) {
      resolved_subtype = 1;
    } else if (!type || type->isStackable() || type->isFluidContainer() ||
               type->isSplash()) {
      resolved_subtype = *params.subtype;
    }
  } else if (type) {
    if (type->isFluidContainer()) {
      resolved_subtype = Domain::LIQUID_NONE;
    } else if (type->isSplash()) {
      resolved_subtype = Domain::LIQUID_WATER;
    }
  }

  auto item = std::make_unique<Domain::Item>(server_id, resolved_subtype);
  if (type) {
    item->setType(type);
    item->setClientId(type->client_id);
  }
  if (resolved_charges.has_value()) {
    item->setCharges(*resolved_charges);
  }
  return item;
}

} // namespace MapEditor::Services
