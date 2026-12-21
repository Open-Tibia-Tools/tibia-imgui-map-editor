#pragma once

#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include <cstdint>

namespace MapEditor::Services {

[[nodiscard]] inline uint16_t resolveRotateTarget(
    const ClientDataService *clientData, const Domain::ItemType &type,
    uint16_t currentServerId, bool backwards) {
  if (type.rotateTo == 0 || type.rotateTo == currentServerId) {
    return 0;
  }
  if (!backwards || !clientData) {
    return type.rotateTo;
  }
  uint16_t current = type.rotateTo;
  uint16_t previous = currentServerId;
  for (int steps = 0; steps < 16; ++steps) {
    if (current == 0 || current == currentServerId) {
      break;
    }
    previous = current;
    const auto *nextType = clientData->getItemTypeByServerId(current);
    if (!nextType || nextType->rotateTo == 0) {
      break;
    }
    current = nextType->rotateTo;
  }
  return (current == currentServerId && previous != currentServerId)
             ? previous
             : type.rotateTo;
}

} // namespace MapEditor::Services
