#pragma once

#include <cstdint>
#include <string_view>

namespace MapEditor::Domain {

class ItemDefinition;
using ItemType = ItemDefinition;
class ItemDefinitionStore;
struct Outfit;

/**
 * Narrow read-only view of item definitions and creature display outfits
 * implemented by Services::ClientDataService so Domain/Brushes/Services
 * helpers never need to depend on concrete ClientDataService.
 */
class IClientDataProvider {
public:
  virtual ~IClientDataProvider() = default;

  [[nodiscard]] virtual const ItemType *
  getItemTypeByServerId(uint32_t server_id) const = 0;

  [[nodiscard]] virtual const ItemDefinitionStore &
  getItemDefinitionStore() const = 0;

  [[nodiscard]] virtual const Outfit *resolveCreatureDisplayOutfitPtr(
      const Outfit *instanceOutfit, std::string_view name,
      bool isNpc) const = 0;
};

} // namespace MapEditor::Domain
