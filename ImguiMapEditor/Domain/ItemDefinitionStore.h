#pragma once

#include "Core/FlatHashMap.h"
#include "Domain/ItemType.h"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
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

  [[nodiscard]] size_t getItemCount() const noexcept { return items_.size(); }
  [[nodiscard]] const std::vector<ItemType> &getItemTypes() const noexcept {
    return items_;
  }

  [[nodiscard]] inline const ItemType *
  getItemTypeByServerId(uint32_t server_id) const noexcept {
    return findByIndex(server_id_flat_, server_id_overflow_, server_id);
  }

  [[nodiscard]] inline const ItemType *
  getItemTypeByClientId(uint32_t client_id) const noexcept {
    return findByIndex(client_id_flat_, client_id_overflow_, client_id);
  }

  [[nodiscard]] std::vector<uint32_t>
  findAllByClientId(uint32_t client_id) const;

  void clear();
  void upsertItem(ItemType item);

  template <typename Fn>
  bool updateItemByServerId(uint32_t server_id, Fn &&fn) {
    requireUnsealed("updateItemByServerId");
    const uint32_t idx =
        findIndex(server_id_flat_, server_id_overflow_, server_id);
    if (idx == kInvalidIndex) {
      return false;
    }
    ItemType &item = items_[idx];
    const uint32_t old_sid = item.server_id;
    const uint32_t old_cid = item.client_id;
    bool client_id_dirty = false;
    ClientIdRebuildGuard batch_guard{*this, client_id_dirty};
    {
      EntryEditGuard entry_guard{item, old_sid, old_cid, client_id_dirty};
      fn(item);
      if (item.server_id != old_sid) {
        rejectServerIdMutation(old_sid, item.server_id);
      }
    }
    batch_guard.commit();
    return true;
  }

  template <typename Fn>
  void forEachItemMutable(Fn &&fn) {
    requireUnsealed("forEachItemMutable");
    bool client_id_dirty = false;
    ClientIdRebuildGuard batch_guard{*this, client_id_dirty};
    for (auto &item : items_) {
      const uint32_t old_sid = item.server_id;
      const uint32_t old_cid = item.client_id;
      EntryEditGuard entry_guard{item, old_sid, old_cid, client_id_dirty};
      fn(item);
      if (item.server_id != old_sid) {
        rejectServerIdMutation(old_sid, item.server_id);
      }
    }
    batch_guard.commit();
  }

  class BatchEditor {
  public:
    template <typename Fn>
    bool updateByServerId(uint32_t server_id, Fn &&editFn) {
      const uint32_t idx = findIndex(store_.server_id_flat_,
                                     store_.server_id_overflow_, server_id);
      if (idx == kInvalidIndex) {
        return false;
      }
      ItemType &item = store_.items_[idx];
      const uint32_t old_sid = item.server_id;
      const uint32_t old_cid = item.client_id;
      EntryEditGuard entry_guard{item, old_sid, old_cid, client_id_dirty_};
      editFn(item);
      if (item.server_id != old_sid) {
        store_.rejectServerIdMutation(old_sid, item.server_id);
      }
      return true;
    }

    template <typename Fn>
    void forEach(Fn &&editFn) {
      for (auto &item : store_.items_) {
        const uint32_t old_sid = item.server_id;
        const uint32_t old_cid = item.client_id;
        EntryEditGuard entry_guard{item, old_sid, old_cid, client_id_dirty_};
        editFn(item);
        if (item.server_id != old_sid) {
          store_.rejectServerIdMutation(old_sid, item.server_id);
        }
      }
    }

    [[nodiscard]] std::vector<uint32_t>
    findAllByClientId(uint32_t client_id) const {
      return store_.findAllByClientId(client_id);
    }

  private:
    friend class ItemDefinitionStore;
    BatchEditor(ItemDefinitionStore &store, bool &client_id_dirty) noexcept
        : store_(store), client_id_dirty_(client_id_dirty) {}

    ItemDefinitionStore &store_;
    bool &client_id_dirty_;
  };

  template <typename Fn>
  void mutateBatch(Fn &&fn) {
    requireUnsealed("mutateBatch");
    bool client_id_dirty = false;
    ClientIdRebuildGuard batch_guard{*this, client_id_dirty};
    BatchEditor editor{*this, client_id_dirty};
    fn(editor);
    batch_guard.commit();
  }

  void clearBorderBindings();
  void setRegisteredBorder(uint32_t server_id, bool registered);
  void setOptionalBorder(uint32_t server_id, bool optional);
  void setBorderBaseGroundId(uint32_t server_id, uint16_t base_ground_id);
  void markBorderBindingsApplied();
  [[nodiscard]] bool hasBorderBindings() const noexcept {
    return has_border_bindings_;
  }
  void ensureMetaItem(uint16_t server_id);

  /**
   * Seals the item catalog after materials/overrides/border bindings finish.
   * Shrinks internal storage to fit so live const ItemType* pointers acquired
   * post-seal remain valid. While sealed, every mutator throws std::logic_error.
   * Reset automatically only by setItems() and clear().
   */
  void sealCatalog();
  [[nodiscard]] bool isCatalogSealed() const noexcept {
    return catalog_sealed_;
  }

  [[nodiscard]] uint32_t getMaxServerId() const noexcept {
    return max_server_id_;
  }
  [[nodiscard]] uint32_t getMaxClientId() const noexcept {
    return max_client_id_;
  }

private:
  struct EntryEditGuard {
    ItemType &item;
    uint32_t old_sid;
    uint32_t old_cid;
    bool &client_id_dirty;
    ~EntryEditGuard() noexcept {
      if (item.server_id != old_sid) {
        item.server_id = old_sid;
      }
      if (item.client_id != old_cid) {
        client_id_dirty = true;
      }
    }
  };

  struct ClientIdRebuildGuard {
    ItemDefinitionStore &store;
    bool &dirty;
    void commit() {
      if (dirty) {
        dirty = false;
        store.rebuildClientIdIndex();
      }
    }
    ~ClientIdRebuildGuard() noexcept {
      if (dirty) {
        dirty = false;
        store.rebuildClientIdIndexOnUnwind();
      }
    }
  };

  void requireUnsealed(std::string_view op) const;
  [[noreturn]] void rejectServerIdMutation(uint32_t old_sid,
                                           uint32_t new_sid) const;
  void rebuildIndexes();
  void rebuildClientIdIndex();
  void rebuildClientIdIndexOnUnwind() noexcept;

  [[nodiscard]] static uint32_t
  findIndex(const std::vector<uint32_t> &flat,
            const Core::FlatHashMap<uint32_t, uint32_t> &overflow,
            uint32_t id) noexcept {
    if (id < flat.size()) {
      return flat[id];
    }
    if (!overflow.empty()) {
      if (const uint32_t *found = overflow.find(id)) {
        return *found;
      }
    }
    return kInvalidIndex;
  }

  [[nodiscard]] const ItemType *
  findByIndex(const std::vector<uint32_t> &flat,
              const Core::FlatHashMap<uint32_t, uint32_t> &overflow,
              uint32_t id) const noexcept {
    const uint32_t idx = findIndex(flat, overflow, id);
    return idx == kInvalidIndex ? nullptr : &items_[idx];
  }

  std::vector<ItemType> items_;
  std::vector<uint32_t> server_id_flat_;
  std::vector<uint32_t> client_id_flat_;
  Core::FlatHashMap<uint32_t, uint32_t> server_id_overflow_;
  Core::FlatHashMap<uint32_t, uint32_t> client_id_overflow_;
  uint32_t max_server_id_ = 0;
  uint32_t max_client_id_ = 0;
  bool catalog_sealed_ = false;
  bool has_border_bindings_ = false;
};

} // namespace MapEditor::Domain
