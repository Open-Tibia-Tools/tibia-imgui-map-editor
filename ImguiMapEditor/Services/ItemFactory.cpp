#include "ItemFactory.h"
#include "Domain/FluidColorMap.h"
#include <algorithm>

namespace MapEditor::Services {

std::unique_ptr<Domain::Item>
ItemFactory::create(uint16_t server_id, const Domain::ItemType *type,
                    ItemInitParams params) {
  uint16_t resolved_subtype = 1;
  std::optional<uint16_t> resolved_charges;

  const bool is_stackable = type && type->isStackable();
  const bool is_chargeable = type && !is_stackable && type->hasCharges();

  if (params.charges.has_value()) {
    if (!is_stackable && (!type || is_chargeable)) {
      resolved_charges = *params.charges;
    } else if (is_stackable && !params.subtype.has_value() && *params.charges > 0u) {
      resolved_subtype = *params.charges;
    }
  } else if (is_chargeable && params.subtype.has_value()) {
    resolved_charges = *params.subtype;
  } else if (type && !is_stackable && type->charges > 0) {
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

  // Keep subtype synchronized with non-zero charges on non-stackable items
  // (matches PropertyPlanner and OTBM Charges attribute round-trip).
  if (resolved_charges.has_value() && *resolved_charges > 0u &&
      (!type || (!type->isStackable() && !type->isFluidContainer() &&
                 !type->isSplash()))) {
    resolved_subtype = *resolved_charges;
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
