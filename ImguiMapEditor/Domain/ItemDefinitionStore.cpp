#include "ItemDefinitionStore.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <stdexcept>

namespace MapEditor::Domain {

void ItemDefinitionStore::requireUnsealed(std::string_view op) const {
  if (catalog_sealed_) {
    spdlog::error(
        "ItemDefinitionStore::{}() mutable access refused: catalog is sealed "
        "to preserve live ItemType* pointers.",
        op);
    throw std::logic_error(
        "Mutable access to sealed ItemDefinitionStore is forbidden");
  }
}

void ItemDefinitionStore::rejectServerIdMutation(uint32_t old_sid,
                                                 uint32_t new_sid) const {
  spdlog::error(
      "ItemDefinitionStore: mutating item.server_id from {} to {} is forbidden.",
      old_sid, new_sid);
  throw std::logic_error(
      "ItemDefinitionStore: mutating item.server_id is forbidden");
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

void ItemDefinitionStore::sealCatalog() {
  items_.shrink_to_fit();
  server_id_flat_.shrink_to_fit();
  client_id_flat_.shrink_to_fit();
  catalog_sealed_ = true;
}

void ItemDefinitionStore::upsertItem(ItemType item) {
  requireUnsealed("upsertItem");
  const uint32_t sid = item.server_id;
  if (sid > 0) {
    const uint32_t existing_idx =
        findIndex(server_id_flat_, server_id_overflow_, sid);
    if (existing_idx != kInvalidIndex) {
      ItemType &slot = items_[existing_idx];
      const uint32_t old_cid = slot.client_id;
      const uint32_t new_cid = item.client_id;
      slot = std::move(item);
      if (new_cid > max_client_id_) {
        max_client_id_ = new_cid;
      }
      if (old_cid != new_cid) {
        rebuildClientIdIndex();
      }
      return;
    }
  }

  const uint32_t idx = static_cast<uint32_t>(items_.size());
  const uint32_t cid = item.client_id;
  items_.push_back(std::move(item));

  if (sid > 0) {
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

  if (cid > 0) {
    max_client_id_ = std::max(max_client_id_, cid);
    if (cid < kFlatLookupLimit) {
      if (cid >= client_id_flat_.size()) {
        client_id_flat_.resize(static_cast<size_t>(cid) + 1u, kInvalidIndex);
      }
      if (client_id_flat_[cid] == kInvalidIndex) {
        client_id_flat_[cid] = idx;
      }
    } else {
      client_id_overflow_.tryEmplace(cid, idx);
    }
  }
}

void ItemDefinitionStore::clearBorderBindings() {
  requireUnsealed("clearBorderBindings");
  has_border_bindings_ = false;
  for (auto &item : items_) {
    item.border_base_ground_id = 0;
    item.is_registered_border = false;
    item.is_optional_border = false;
  }
}

void ItemDefinitionStore::setRegisteredBorder(uint32_t server_id,
                                              bool registered) {
  requireUnsealed("setRegisteredBorder");
  const uint32_t idx =
      findIndex(server_id_flat_, server_id_overflow_, server_id);
  if (idx != kInvalidIndex) {
    items_[idx].is_registered_border = registered;
  }
}

void ItemDefinitionStore::setOptionalBorder(uint32_t server_id,
                                            bool optional) {
  requireUnsealed("setOptionalBorder");
  const uint32_t idx =
      findIndex(server_id_flat_, server_id_overflow_, server_id);
  if (idx != kInvalidIndex) {
    items_[idx].is_optional_border = optional;
  }
}

void ItemDefinitionStore::setBorderBaseGroundId(uint32_t server_id,
                                                uint16_t base_ground_id) {
  requireUnsealed("setBorderBaseGroundId");
  const uint32_t idx =
      findIndex(server_id_flat_, server_id_overflow_, server_id);
  if (idx != kInvalidIndex && items_[idx].isGround()) {
    items_[idx].border_base_ground_id = base_ground_id;
  }
}

void ItemDefinitionStore::markBorderBindingsApplied() {
  requireUnsealed("markBorderBindingsApplied");
  has_border_bindings_ = true;
}

void ItemDefinitionStore::ensureMetaItem(uint16_t server_id) {
  requireUnsealed("ensureMetaItem");
  if (server_id == 0 || getItemTypeByServerId(server_id) != nullptr) {
    return;
  }
  ItemType meta;
  meta.server_id = server_id;
  meta.client_id = 0;
  meta.name = "MetaItem " + std::to_string(server_id);
  upsertItem(std::move(meta));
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

void ItemDefinitionStore::rebuildClientIdIndex() {
  client_id_flat_.clear();
  client_id_overflow_.clear();
  max_client_id_ = 0;

  uint32_t max_flat_client = 0;
  for (const auto &item : items_) {
    if (item.client_id > 0) {
      max_client_id_ = std::max(max_client_id_, item.client_id);
      if (item.client_id < kFlatLookupLimit) {
        max_flat_client = std::max(max_flat_client, item.client_id);
      }
    }
  }

  if (max_flat_client > 0) {
    client_id_flat_.assign(static_cast<size_t>(max_flat_client) + 1u,
                           kInvalidIndex);
  }

  for (size_t index = 0; index < items_.size(); ++index) {
    const uint32_t cid = items_[index].client_id;
    if (cid == 0) {
      continue;
    }
    const uint32_t idx = static_cast<uint32_t>(index);
    if (cid < client_id_flat_.size()) {
      if (client_id_flat_[cid] == kInvalidIndex) {
        client_id_flat_[cid] = idx;
      }
    } else {
      client_id_overflow_.tryEmplace(cid, idx);
    }
  }
}

void ItemDefinitionStore::rebuildClientIdIndexOnUnwind() noexcept {
  try {
    rebuildClientIdIndex();
  } catch (const std::exception &) {
    client_id_flat_.clear();
    client_id_overflow_.clear();
    max_client_id_ = 0;
    for (const auto &item : items_) {
      max_client_id_ = std::max(max_client_id_, item.client_id);
    }
  }
}

void ItemDefinitionStore::rebuildIndexes() {
  server_id_flat_.clear();
  server_id_overflow_.clear();
  max_server_id_ = 0;

  uint32_t max_flat_server = 0;
  for (const auto &item : items_) {
    if (item.server_id > 0) {
      max_server_id_ = std::max(max_server_id_, item.server_id);
      if (item.server_id < kFlatLookupLimit) {
        max_flat_server = std::max(max_flat_server, item.server_id);
      }
    }
  }

  if (max_flat_server > 0) {
    server_id_flat_.assign(static_cast<size_t>(max_flat_server) + 1u,
                           kInvalidIndex);
  }

  for (size_t index = 0; index < items_.size(); ++index) {
    const uint32_t sid = items_[index].server_id;
    if (sid == 0) {
      continue;
    }
    const uint32_t idx = static_cast<uint32_t>(index);
    if (sid < server_id_flat_.size()) {
      server_id_flat_[sid] = idx;
    } else {
      server_id_overflow_[sid] = idx;
    }
  }

  rebuildClientIdIndex();
}

} // namespace MapEditor::Domain
