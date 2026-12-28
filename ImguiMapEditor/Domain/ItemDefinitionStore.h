#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ItemType.h"
#include <cstdint>
#include <limits>
#include <type_traits>
#include <vector>

namespace MapEditor::Domain {

class ItemDefinitionStore {
public:
  static constexpr uint32_t kFlatLookupLimit = 262144u;
  static constexpr uint32_t kInvalidIndex = std::numeric_limits<uint32_t>::max();

  ItemDefinitionStore() = default;
  ~ItemDefinitionStore() = default;

  // Non-copyable
  ItemDefinitionStore(const ItemDefinitionStore &) = delete;
  ItemDefinitionStore &operator=(const ItemDefinitionStore &) = delete;

  // Moveable
  ItemDefinitionStore(ItemDefinitionStore &&) noexcept = default;
  ItemDefinitionStore &operator=(ItemDefinitionStore &&) noexcept = default;

  void setItems(std::vector<ItemType> items);

  const std::vector<ItemType> &getItemTypes() const { return items_; }
  std::vector<ItemType> &getItemTypes() { return items_; }

  inline const ItemType *getItemTypeByServerId(uint32_t server_id) const {
    return findByIndex(*this, server_id_flat_, server_id_overflow_, server_id);
  }

  inline ItemType *getItemTypeByServerId(uint32_t server_id) {
    return findByIndex(*this, server_id_flat_, server_id_overflow_, server_id);
  }

  inline const ItemType *getItemTypeByClientId(uint32_t client_id) const {
    return findByIndex(*this, client_id_flat_, client_id_overflow_, client_id);
  }

  inline ItemType *getItemTypeByClientId(uint32_t client_id) {
    return findByIndex(*this, client_id_flat_, client_id_overflow_, client_id);
  }

  [[nodiscard]] std::vector<uint32_t>
  findAllByClientId(uint32_t client_id) const;

  void clear();
  void clearBorderBindings();
  void setRegisteredBorder(uint32_t server_id, bool registered);
  void setBorderBaseGroundId(uint32_t server_id, uint16_t base_ground_id);
  void ensureMetaItem(uint16_t server_id);

  uint32_t getMaxServerId() const { return max_server_id_; }
  uint32_t getMaxClientId() const { return max_client_id_; }

  void rebuildIndexes();

private:
  template <typename Self>
  static auto findByIndex(Self &self, const std::vector<uint32_t> &flat,
                          const Core::FlatHashMap<uint32_t, uint32_t> &overflow,
                          uint32_t id)
      -> std::conditional_t<std::is_const_v<Self>, const ItemType *,
                            ItemType *> {
    if (id < flat.size()) {
      const uint32_t idx = flat[id];
      return (idx != kInvalidIndex) ? &self.items_[idx] : nullptr;
    }
    if (!overflow.empty()) {
      if (const uint32_t *idx = overflow.find(id)) {
        return &self.items_[*idx];
      }
    }
    return nullptr;
  }

  std::vector<ItemType> items_;
  std::vector<uint32_t> server_id_flat_;
  std::vector<uint32_t> client_id_flat_;
  Core::FlatHashMap<uint32_t, uint32_t> server_id_overflow_;
  Core::FlatHashMap<uint32_t, uint32_t> client_id_overflow_;
  uint32_t max_server_id_ = 0;
  uint32_t max_client_id_ = 0;
};

} // namespace MapEditor::Domain
