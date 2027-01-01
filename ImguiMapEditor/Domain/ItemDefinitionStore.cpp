#include "ItemDefinitionStore.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <stdexcept>

namespace MapEditor::Domain {

std::vector<ItemType> &ItemDefinitionStore::getItemTypes() {
  if (catalog_sealed_) {
    spdlog::error(
        "ItemDefinitionStore::getItemTypes() mutable access refused: catalog "
        "is sealed to preserve live ItemType* pointers.");
    throw std::logic_error(
        "Mutable access to sealed ItemDefinitionStore is forbidden");
  }
  return items_;
}

void ItemDefinitionStore::setItems(std::vector<ItemType> items) {
  catalog_sealed_ = false;
  has_border_bindings_ = false;
  items_ = std::move(items);
  rebuildIndexes();
}

void ItemDefinitionStore::clear() {
  catalog_sealed_ = false;
  has_border_bindings_ = false;
  items_.clear();
  server_id_flat_.clear();
  client_id_flat_.clear();
  server_id_overflow_.clear();
  client_id_overflow_.clear();
  max_server_id_ = 0;
  max_client_id_ = 0;
}

void ItemDefinitionStore::clearBorderBindings() {
  has_border_bindings_ = false;
  for (auto &item : items_) {
    item.border_base_ground_id = 0;
    item.is_registered_border = false;
    item.is_optional_border = false;
  }
}

void ItemDefinitionStore::setRegisteredBorder(uint32_t server_id,
                                              bool registered) {
  if (ItemType *type = getItemTypeByServerId(server_id)) {
    type->is_registered_border = registered;
  }
}

void ItemDefinitionStore::setOptionalBorder(uint32_t server_id,
                                            bool optional) {
  if (ItemType *type = getItemTypeByServerId(server_id)) {
    type->is_optional_border = optional;
  }
}

void ItemDefinitionStore::setBorderBaseGroundId(uint32_t server_id,
                                                uint16_t base_ground_id) {
  ItemType *type = getItemTypeByServerId(server_id);
  if (type != nullptr && type->isGround()) {
    type->border_base_ground_id = base_ground_id;
  }
}

void ItemDefinitionStore::ensureMetaItem(uint16_t server_id) {
  if (server_id == 0 || getItemTypeByServerId(server_id) != nullptr) {
    return;
  }
  if (catalog_sealed_) {
    spdlog::error(
        "ItemDefinitionStore::ensureMetaItem({}) refused: catalog is sealed "
        "to preserve live ItemType* pointers.",
        server_id);
    return;
  }
  ItemType meta;
  meta.server_id = server_id;
  meta.client_id = 0;
  meta.name = "MetaItem " + std::to_string(server_id);
  const uint32_t idx = static_cast<uint32_t>(items_.size());
  items_.push_back(std::move(meta));

  const uint32_t sid = static_cast<uint32_t>(server_id);
  max_server_id_ = std::max(max_server_id_, sid);
  if (sid < kFlatLookupLimit) {
    if (sid >= server_id_flat_.size()) {
      server_id_flat_.resize(static_cast<size_t>(sid) + 1u, kInvalidIndex);
    }
    server_id_flat_[sid] = idx;
  } else {
    server_id_overflow_[sid] = idx;
  }
}

std::vector<uint32_t>
ItemDefinitionStore::findAllByClientId(uint32_t client_id) const {
  std::vector<uint32_t> matches;
  if (client_id == 0) {
    return matches;
  }
  for (const auto &item : items_) {
    if (item.client_id == client_id && item.server_id > 0) {
      matches.push_back(item.server_id);
    }
  }
  return matches;
}

void ItemDefinitionStore::rebuildIndexes() {
  if (catalog_sealed_) {
    spdlog::error(
        "ItemDefinitionStore::rebuildIndexes() refused: catalog is sealed to "
        "preserve live ItemType* pointers.");
    return;
  }
  server_id_flat_.clear();
  client_id_flat_.clear();
  server_id_overflow_.clear();
  client_id_overflow_.clear();
  max_server_id_ = 0;
  max_client_id_ = 0;

  uint32_t max_flat_server = 0;
  uint32_t max_flat_client = 0;
  for (const auto &item : items_) {
    if (item.server_id > 0) {
      max_server_id_ = std::max(max_server_id_, item.server_id);
      if (item.server_id < kFlatLookupLimit) {
        max_flat_server = std::max(max_flat_server, item.server_id);
      }
    }
    if (item.client_id > 0) {
      max_client_id_ = std::max(max_client_id_, item.client_id);
      if (item.client_id < kFlatLookupLimit) {
        max_flat_client = std::max(max_flat_client, item.client_id);
      }
    }
  }

  if (max_flat_server > 0) {
    server_id_flat_.assign(static_cast<size_t>(max_flat_server) + 1u,
                           kInvalidIndex);
  }
  if (max_flat_client > 0) {
    client_id_flat_.assign(static_cast<size_t>(max_flat_client) + 1u,
                           kInvalidIndex);
  }

  for (size_t index = 0; index < items_.size(); ++index) {
    const auto &item = items_[index];
    const uint32_t idx = static_cast<uint32_t>(index);
    if (item.server_id > 0) {
      if (item.server_id < server_id_flat_.size()) {
        server_id_flat_[item.server_id] = idx;
      } else {
        server_id_overflow_[item.server_id] = idx;
      }
    }
    if (item.client_id > 0) {
      if (item.client_id < client_id_flat_.size()) {
        if (client_id_flat_[item.client_id] == kInvalidIndex) {
          client_id_flat_[item.client_id] = idx;
        }
      } else {
        client_id_overflow_.tryEmplace(item.client_id, idx);
      }
    }
  }
}

} // namespace MapEditor::Domain
