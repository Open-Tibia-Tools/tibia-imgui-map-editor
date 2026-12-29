#include "Services/Preview/PreviewTileOverrideProvider.h"

#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/FluidColorMap.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <memory>
#include <utility>

namespace MapEditor::Services::Preview {

namespace {

[[nodiscard]] constexpr bool
isPlacementRole(PreviewItemRole role) noexcept {
  return role == PreviewItemRole::Primary ||
         role == PreviewItemRole::AutoBorderDelta;
}

[[nodiscard]] constexpr bool
isActivePlacementRole(PreviewItemRole role) noexcept {
  return isPlacementRole(role) || role == PreviewItemRole::Doomed;
}

[[nodiscard]] constexpr bool
hasSpriteOrErasePayload(const PreviewTileData &tile) noexcept {
  return !tile.items.empty() || !tile.removed_items.empty() ||
         tile.creature_name.has_value() || tile.is_erase_preview;
}

struct SmallFlags {
  std::array<uint8_t, 64> stack{};
  std::vector<uint8_t> heap;
  uint8_t *data = stack.data();

  explicit SmallFlags(size_t count) {
    if (count > stack.size()) {
      heap.assign(count, 0u);
      data = heap.data();
    }
  }
  uint8_t &operator[](size_t i) noexcept { return data[i]; }
};

[[nodiscard]] bool isDoomedEraseTile(const PreviewTileData &tile) noexcept {
  if (tile.replace_map_hooks || tile.is_erase_preview) return false;
  bool saw_doomed =
      !tile.removed_items.empty() ||
      (tile.creature_name.has_value() &&
       tile.creature_role == PreviewItemRole::Doomed);
  if (tile.creature_name.has_value() &&
      (tile.creature_role == PreviewItemRole::Primary ||
       tile.creature_role == PreviewItemRole::AutoBorderDelta)) {
    return false;
  }
  for (const auto &it : tile.items) {
    if (it.role == PreviewItemRole::Primary ||
        it.role == PreviewItemRole::AutoBorderDelta) {
      return false;
    }
    saw_doomed |= (it.role == PreviewItemRole::Doomed);
  }
  return saw_doomed;
}

[[nodiscard]] uint16_t resolvePreviewSubtype(
    const PreviewItemData &item, const Domain::ItemType *item_type) noexcept {
  if (item.explicit_subtype.has_value()) return *item.explicit_subtype;
  if (item_type && item_type->isFluidContainer()) return Domain::LIQUID_NONE;
  return item.subtype;
}

[[nodiscard]] bool matchesPreviewItem(const Domain::Item &item,
                                      const PreviewItemData &p_item,
                                      bool allow_default_subtype) noexcept {
  if (item.getServerId() != p_item.itemId) return false;
  if (item.getSubtype() == p_item.subtype) return true;
  return allow_default_subtype && !p_item.explicit_subtype.has_value() &&
         p_item.subtype == 0u;
}

[[nodiscard]] std::unique_ptr<Domain::Item>
makeFreshPreviewItem(const PreviewItemData &item,
                     const Domain::ItemType *item_type) {
  auto dom_item = std::make_unique<Domain::Item>(item.itemId);
  if (item_type) {
    dom_item->setType(item_type);
    dom_item->setClientId(item_type->client_id);
  }
  dom_item->setSubtype(resolvePreviewSubtype(item, item_type));
  return dom_item;
}

[[nodiscard]] std::unique_ptr<Domain::Creature>
makeVirtualCreature(const PreviewTileData &tile,
                    const Domain::Position &world_pos,
                    const ClientDataService *client_data) {
  if (!tile.creature_name.has_value()) {
    return nullptr;
  }
  auto creature = std::make_unique<Domain::Creature>(
      *tile.creature_name, Config::Spawn::DEFAULT_SPAWN_TIME,
      static_cast<int32_t>(tile.creature_direction), tile.creature_is_npc);
  creature->setPosition(world_pos);
  const Domain::Outfit *inst =
      tile.creature_outfit.has_value() ? &*tile.creature_outfit : nullptr;
  if (client_data) {
    if (const Domain::Outfit *resolved =
            client_data->resolveCreatureDisplayOutfitPtr(
                inst, *tile.creature_name, tile.creature_is_npc)) {
      creature->setOutfit(*resolved);
    } else if (inst) {
      creature->setOutfit(*inst);
    }
  } else if (inst) {
    creature->setOutfit(*inst);
  }
  return creature;
}

void cloneExistingCreatures(const Domain::Tile &src, Domain::Tile &dst) {
  if (const auto *monster = src.getMonster()) {
    dst.setCreature(std::make_unique<Domain::Creature>(*monster));
  }
  if (const auto *npc = src.getNpc()) {
    dst.setCreature(std::make_unique<Domain::Creature>(*npc));
  }
}

void cloneBaseTileInto(const Domain::Tile &src, const Domain::Position &pos,
                       Domain::Tile &dst, OverrideTileRoles &roles) {
  dst = Domain::Tile(pos);
  dst.setFlags(src.getFlags());
  dst.setHouseId(src.getHouseId());
  if (const auto *ground = src.getGround()) {
    dst.setGround(ground->clone());
  }
  roles.ground_role = PreviewItemRole::ContextExisting;
  roles.has_ground_override = false;

  const auto &src_items = src.getItems();
  roles.item_roles.clear();
  roles.item_roles.reserve(src_items.size());
  for (const auto &it : src_items) {
    if (it) {
      dst.addItemDirect(it->clone());
      roles.item_roles.push_back(PreviewItemRole::ContextExisting);
    }
  }

  cloneExistingCreatures(src, dst);
  roles.creature_role = PreviewItemRole::ContextExisting;
  roles.has_creature_override = false;
}

bool markExistingDoomedOnTile(const PreviewItemData &p_item, Domain::Tile &dst,
                              OverrideTileRoles &roles) noexcept {
  const auto &dst_items = dst.getItems();
  const auto canMark = [](PreviewItemRole role) noexcept {
    return role == PreviewItemRole::ContextExisting ||
           role == PreviewItemRole::Surviving;
  };
  for (bool allow_default : {false, true}) {
    if (allow_default &&
        (p_item.explicit_subtype.has_value() || p_item.subtype != 0u)) {
      break;
    }
    if (dst.hasGround() && canMark(roles.ground_role)) {
      if (const auto *g = dst.getGround();
          g && matchesPreviewItem(*g, p_item, allow_default)) {
        roles.ground_role = PreviewItemRole::Doomed;
        roles.has_ground_override = true;
        return true;
      }
    }
    for (size_t i = 0; i < dst_items.size(); ++i) {
      if (i < roles.item_roles.size() && canMark(roles.item_roles[i]) &&
          dst_items[i] &&
          matchesPreviewItem(*dst_items[i], p_item, allow_default)) {
        roles.item_roles[i] = PreviewItemRole::Doomed;
        return true;
      }
    }
  }
  return false;
}

void appendPreviewPayloadItems(const PreviewTileData &pt,
                               const Domain::Position &world_pos,
                               const ClientDataService *client_data,
                               Domain::Tile &dst, OverrideTileRoles &roles) {
  for (const auto &r_item : pt.removed_items) {
    if (r_item.itemId == 0u || markExistingDoomedOnTile(r_item, dst, roles)) {
      continue;
    }
    const Domain::ItemType *type =
        client_data ? client_data->getItemTypeByServerId(r_item.itemId)
                    : nullptr;
    auto dom_item = makeFreshPreviewItem(r_item, type);
    if (type && type->isGround()) {
      if (!dst.hasGround() ||
          roles.ground_role == PreviewItemRole::ContextExisting ||
          roles.ground_role == PreviewItemRole::Surviving) {
        dst.setGround(std::move(dom_item));
        roles.ground_role = PreviewItemRole::Doomed;
        roles.has_ground_override = true;
      }
    } else {
      dst.addItemDirect(std::move(dom_item));
      roles.item_roles.push_back(PreviewItemRole::Doomed);
    }
  }
  for (const auto &p_item : pt.items) {
    if (p_item.itemId == 0u) {
      continue;
    }
    const Domain::ItemType *type =
        client_data ? client_data->getItemTypeByServerId(p_item.itemId)
                    : nullptr;
    auto dom_item = makeFreshPreviewItem(p_item, type);
    if (type && type->isGround()) {
      dst.setGround(std::move(dom_item));
      roles.ground_role = p_item.role;
      roles.has_ground_override = true;
    } else {
      dst.addItemDirect(std::move(dom_item));
      roles.item_roles.push_back(p_item.role);
    }
  }
  if (pt.creature_name.has_value()) {
    if (auto cr = makeVirtualCreature(pt, world_pos, client_data)) {
      dst.setCreature(std::move(cr));
      roles.creature_role = pt.creature_role;
      roles.has_creature_override = true;
    }
  }
}

void buildSnapshotTile(const PreviewTileData &pt,
                       const Domain::Position &world_pos,
                       const Domain::Tile *before_tile,
                       const ClientDataService *client_data, Domain::Tile &dst,
                       OverrideTileRoles &roles) {
  dst = Domain::Tile(world_pos);
  roles.item_roles.clear();
  roles.item_roles.reserve(pt.removed_items.size() + pt.items.size());

  if (before_tile) {
    dst.setFlags(before_tile->getFlags());
    dst.setHouseId(before_tile->getHouseId());
  }

  bool used_before_ground = false;
  SmallFlags used_items(before_tile ? before_tile->getItemCount() : 0u);

  auto tryCloneMatchingExisting =
      [&](const PreviewItemData &p_item, PreviewItemRole role,
          bool is_ground) -> std::unique_ptr<Domain::Item> {
    if (!before_tile ||
        (role != PreviewItemRole::ContextExisting &&
         role != PreviewItemRole::Surviving &&
         role != PreviewItemRole::Doomed)) {
      return nullptr;
    }
    for (bool allow_default : {false, true}) {
      if (allow_default &&
          (p_item.explicit_subtype.has_value() || p_item.subtype != 0u)) {
        break;
      }
      if (is_ground && !used_before_ground) {
        if (const auto *bg = before_tile->getGround();
            bg && matchesPreviewItem(*bg, p_item, allow_default)) {
          used_before_ground = true;
          return bg->clone();
        }
      }
      const auto &b_items = before_tile->getItems();
      for (size_t i = 0; i < b_items.size(); ++i) {
        if (used_items[i] != 0u || !b_items[i]) {
          continue;
        }
        if (matchesPreviewItem(*b_items[i], p_item, allow_default)) {
          used_items[i] = 1u;
          return b_items[i]->clone();
        }
      }
    }
    return nullptr;
  };

  auto emitSnapshotItem = [&](const PreviewItemData &p_item,
                              PreviewItemRole role) {
    if (p_item.itemId == 0u) {
      return;
    }
    const Domain::ItemType *type =
        client_data ? client_data->getItemTypeByServerId(p_item.itemId)
                    : nullptr;
    const bool is_ground = (type && type->isGround());
    auto dom_item = tryCloneMatchingExisting(p_item, role, is_ground);
    if (!dom_item) {
      dom_item = makeFreshPreviewItem(p_item, type);
    }
    if (is_ground) {
      dst.setGround(std::move(dom_item));
      roles.ground_role = role;
      roles.has_ground_override = isActivePlacementRole(role);
    } else {
      dst.addItemDirect(std::move(dom_item));
      roles.item_roles.push_back(role);
    }
  };
  for (const auto &p_item : pt.removed_items) {
    emitSnapshotItem(p_item, PreviewItemRole::Doomed);
  }
  for (const auto &p_item : pt.items) {
    emitSnapshotItem(p_item, p_item.role);
  }

  if (pt.creature_name.has_value()) {
    if (before_tile) {
      if (pt.creature_is_npc) {
        if (const auto *monster = before_tile->getMonster()) {
          dst.setCreature(std::make_unique<Domain::Creature>(*monster));
        }
      } else {
        if (const auto *npc = before_tile->getNpc()) {
          dst.setCreature(std::make_unique<Domain::Creature>(*npc));
        }
      }
    }
    if (auto cr = makeVirtualCreature(pt, world_pos, client_data)) {
      dst.setCreature(std::move(cr));
      roles.creature_role = pt.creature_role;
      roles.has_creature_override = isActivePlacementRole(pt.creature_role);
    }
  } else if (before_tile && before_tile->hasCreature()) {
    cloneExistingCreatures(*before_tile, dst);
    roles.creature_role = pt.is_erase_preview
                              ? PreviewItemRole::Surviving
                              : PreviewItemRole::ContextExisting;
    roles.has_creature_override = false;
  }
}

bool buildDoomedEraseTile(const PreviewTileData &pt,
                          const Domain::Position &world_pos,
                          const Domain::Tile *before_tile, Domain::Tile &dst,
                          OverrideTileRoles &roles) {
  if (!before_tile) return false;
  cloneBaseTileInto(*before_tile, world_pos, dst, roles);

  for (const auto &p_item : pt.removed_items) {
    if (p_item.itemId != 0u) (void)markExistingDoomedOnTile(p_item, dst, roles);
  }
  for (const auto &p_item : pt.items) {
    if (p_item.role == PreviewItemRole::Doomed && p_item.itemId != 0u) {
      (void)markExistingDoomedOnTile(p_item, dst, roles);
    }
  }

  if (pt.creature_name.has_value() &&
      pt.creature_role == PreviewItemRole::Doomed && dst.hasCreature()) {
    roles.creature_role = PreviewItemRole::Doomed;
    roles.has_creature_override = true;
  }
  return true;
}

} // namespace

void PreviewTileOverrideProvider::clearEntriesOnly() noexcept {
  entries_.clear();
  positions_.clear();
  pos_to_index_.clear();
  chunk_keys_.clear();
  chunk_positions_.clear();
  creature_chunk_keys_.clear();
  for (auto &fc : floor_chunks_) fc.clear();
  active_ = has_any_primary_ = has_any_autoborder_ = has_any_alert_ = false;
}

void PreviewTileOverrideProvider::bumpRevision() noexcept {
  if (++revision_ == 0u) revision_ = 1u;
}

void PreviewTileOverrideProvider::clear() noexcept {
  const bool was_active = active_ || !entries_.empty();
  clearEntriesOnly();
  valid_ = cached_translucent_mode_ = false;
  cached_wysiwyg_zoom_ok_ = true;
  cached_map_ptr_ = nullptr;
  cached_preview_revision_ = cached_provider_id_ = cached_map_revision_ = 0u;
  cached_tile_count_ = 0u;
  cached_anchor_ = {};
  if (was_active) bumpRevision();
}

bool PreviewTileOverrideProvider::passesHybridCaps(
    const std::vector<PreviewTileData> &tiles, const Domain::Position &anchor,
    float zoom, size_t &out_payload_count) {
  out_payload_count = 0u;
  if (!Core::RenderLodPolicy::isSpriteSilhouetteAllowed(zoom)) {
    return false;
  }
  for (const auto &pt : tiles) {
    if (!hasSpriteOrErasePayload(pt)) continue;
    const int wz =
        static_cast<int>(anchor.z) + static_cast<int>(pt.relativePosition.z);
    if (wz < Config::Map::MIN_FLOOR || wz > Config::Map::MAX_FLOOR) continue;
    if (++out_payload_count > kMaxWysiwygTiles) return false;
    const uint64_t ckey = Domain::packChunkKey(
        (anchor.x + pt.relativePosition.x) >> 5,
        (anchor.y + pt.relativePosition.y) >> 5, static_cast<int16_t>(wz));
    if (chunk_keys_.insert(ckey) && chunk_keys_.size() > kMaxWysiwygChunks) {
      return false;
    }
  }
  return out_payload_count > 0u;
}

void PreviewTileOverrideProvider::buildVirtualEntries(
    const Domain::ChunkedMap &map, const ClientDataService *client_data,
    const std::vector<PreviewTileData> &tiles, const Domain::Position &anchor,
    size_t payload_tile_count) {
  chunk_keys_.clear();
  entries_.reserve(payload_tile_count);
  positions_.reserve(payload_tile_count);
  pos_to_index_.reserve(payload_tile_count);

  for (const auto &pt : tiles) {
    if (!hasSpriteOrErasePayload(pt)) continue;
    const int wz =
        static_cast<int>(anchor.z) + static_cast<int>(pt.relativePosition.z);
    if (wz < Config::Map::MIN_FLOOR || wz > Config::Map::MAX_FLOOR) continue;
    const Domain::Position world_pos{
        anchor.x + pt.relativePosition.x,
        anchor.y + pt.relativePosition.y,
        static_cast<int16_t>(wz),
    };
    const uint64_t packed = world_pos.pack();
    const Domain::Tile *before_tile = map.getTile(world_pos);

    if (const size_t *existing_idx = pos_to_index_.find(packed)) {
      Entry &entry = entries_[*existing_idx];
      appendPreviewPayloadItems(pt, world_pos, client_data, entry.tile,
                                entry.roles);
      entry.roles.is_primary_footprint |= pt.is_primary_footprint;
      entry.roles.is_invalid |= (pt.is_invalid && !pt.is_erase_footprint);
      entry.roles.is_erase_preview |= pt.is_erase_preview;
      entry.roles.use_closed_outer_silhouette |=
          pt.use_closed_outer_silhouette;
      continue;
    }

    Entry entry{};
    entry.pos = world_pos;
    entry.roles.is_primary_footprint = pt.is_primary_footprint;
    entry.roles.is_invalid = pt.is_invalid && !pt.is_erase_footprint;
    entry.roles.is_erase_preview = pt.is_erase_preview;
    entry.roles.use_closed_outer_silhouette = pt.use_closed_outer_silhouette;

    if (pt.replace_map_hooks || pt.is_erase_preview) {
      buildSnapshotTile(pt, world_pos, before_tile, client_data, entry.tile,
                        entry.roles);
    } else if (isDoomedEraseTile(pt)) {
      if (!buildDoomedEraseTile(pt, world_pos, before_tile, entry.tile,
                                entry.roles)) {
        continue;
      }
    } else {
      if (before_tile) {
        cloneBaseTileInto(*before_tile, world_pos, entry.tile, entry.roles);
      } else {
        entry.tile = Domain::Tile(world_pos);
      }
      appendPreviewPayloadItems(pt, world_pos, client_data, entry.tile,
                                entry.roles);
    }

    const size_t idx = entries_.size();
    entries_.push_back(std::move(entry));
    positions_.push_back(world_pos);
    pos_to_index_.tryEmplace(packed, idx);
  }
}

void PreviewTileOverrideProvider::finalizeViewsAndIndices(
    const Domain::ChunkedMap &map, bool translucent_mode) {
  for (Entry &entry : entries_) {
    const auto &t = entry.tile;
    auto &r = entry.roles;
    const bool tile_empty =
        !t.hasGround() && t.getItems().empty() && !t.hasCreature();
    r.is_deleted = r.is_erase_preview && tile_empty;

    bool has_primary_slot = false;
    bool has_autoborder_slot = false;
    bool has_doomed_slot = false;
    auto classifySlot = [&](PreviewItemRole role) noexcept {
      has_primary_slot |= (role == PreviewItemRole::Primary);
      has_autoborder_slot |= (role == PreviewItemRole::AutoBorderDelta);
      has_doomed_slot |= (role == PreviewItemRole::Doomed);
    };

    Domain::TileOverrideView view{};
    view.kind = r.is_deleted ? Domain::TileOverrideKind::Delete
                             : Domain::TileOverrideKind::Replace;
    view.tint_invalid = r.is_invalid;

    const Domain::Tile *before_tile = map.getTile(entry.pos);
    const bool same_ground =
        !r.is_deleted && t.hasGround() && before_tile != nullptr &&
        before_tile->hasGround() && before_tile->getGround() != nullptr &&
        t.getGround() != nullptr &&
        before_tile->getGround()->getServerId() ==
            t.getGround()->getServerId() &&
        before_tile->getGround()->getSubtype() == t.getGround()->getSubtype();

    if (!r.is_deleted) {
      if (t.hasGround()) {
        classifySlot(r.ground_role);
        view.ground_translucent =
            isPlacementRole(r.ground_role) && !same_ground;
        view.ground_doomed = (r.ground_role == PreviewItemRole::Doomed);
      }
      for (size_t i = 0; i < r.item_roles.size(); ++i) {
        const PreviewItemRole role = r.item_roles[i];
        classifySlot(role);
        if (isPlacementRole(role)) {
          if (i < 64u) {
            view.translucent_item_mask |= (uint64_t{1} << i);
          } else {
            view.tail_items_translucent = true;
          }
        } else if (role == PreviewItemRole::Doomed) {
          if (i < 64u) {
            view.doomed_item_mask |= (uint64_t{1} << i);
          } else {
            view.tail_items_doomed = true;
          }
        }
      }
      if (t.hasCreature()) {
        classifySlot(r.creature_role);
        view.creature_translucent = isPlacementRole(r.creature_role);
        view.creature_doomed = (r.creature_role == PreviewItemRole::Doomed);
      }

      view.translucent_alpha =
          translucent_mode ? kModernTranslucentAlpha : 1.0f;
      view.hide_doomed = true;
      if (translucent_mode && view.ground_translucent && before_tile &&
          before_tile->getGround() != nullptr) {
        entry.underlay_ground = before_tile->getGround()->clone();
      }
    }

    const bool has_any_active =
        has_primary_slot || has_autoborder_slot || has_doomed_slot;
    const bool primary_erase_alert =
        r.is_erase_preview && r.is_primary_footprint && !has_primary_slot &&
        !has_autoborder_slot;
    r.has_primary_target =
        r.is_primary_footprint && !r.is_invalid && has_primary_slot;
    r.has_autoborder_target = !r.is_invalid && has_autoborder_slot;
    r.has_alert_target = has_doomed_slot || (r.is_invalid && has_any_active) ||
                         primary_erase_alert;
    entry.view = view;

    has_any_primary_ |= r.has_primary_target;
    has_any_autoborder_ |= r.has_autoborder_target;
    has_any_alert_ |= r.has_alert_target;

    const int32_t cx = entry.pos.x >> 5;
    const int32_t cy = entry.pos.y >> 5;
    const int16_t cz = entry.pos.z;
    const uint64_t ckey = Domain::packChunkKey(cx, cy, cz);
    if (chunk_keys_.insert(ckey)) {
      floor_chunks_[static_cast<size_t>(cz)].emplace_back(cx, cy);
    }
    chunk_positions_[ckey].push_back(entry.pos);
    if (!r.is_deleted && t.hasCreature()) {
      creature_chunk_keys_.insert(ckey);
    }
  }
}

bool PreviewTileOverrideProvider::rebuild(
    const Domain::ChunkedMap &map, const ClientDataService *client_data,
    const std::vector<PreviewTileData> &tiles, const Domain::Position &anchor,
    bool translucent_mode, uint64_t preview_revision, uint64_t provider_id,
    uint64_t map_revision, float zoom) {
  const bool wysiwyg_zoom_ok =
      Core::RenderLodPolicy::isSpriteSilhouetteAllowed(zoom);
  const bool cache_hit =
      valid_ && preview_revision != 0u && cached_map_ptr_ == &map &&
      cached_preview_revision_ == preview_revision &&
      cached_provider_id_ == provider_id && cached_anchor_ == anchor &&
      cached_map_revision_ == map_revision &&
      cached_tile_count_ == tiles.size() &&
      cached_translucent_mode_ == translucent_mode &&
      cached_wysiwyg_zoom_ok_ == wysiwyg_zoom_ok;
  if (cache_hit) {
    return active_;
  }

  const bool was_active = active_;
  clearEntriesOnly();
  auto failInactive = [&]() noexcept {
    clearEntriesOnly();
    if (was_active) bumpRevision();
    return false;
  };

  valid_ = true;
  cached_map_ptr_ = &map;
  cached_preview_revision_ = preview_revision;
  cached_provider_id_ = provider_id;
  cached_anchor_ = anchor;
  cached_map_revision_ = map_revision;
  cached_tile_count_ = tiles.size();
  cached_translucent_mode_ = translucent_mode;
  cached_wysiwyg_zoom_ok_ = wysiwyg_zoom_ok;

  size_t payload_tile_count = 0u;
  if (!passesHybridCaps(tiles, anchor, zoom, payload_tile_count)) {
    return failInactive();
  }
  buildVirtualEntries(map, client_data, tiles, anchor, payload_tile_count);
  if (entries_.empty()) {
    return failInactive();
  }
  finalizeViewsAndIndices(map, translucent_mode);

  active_ = true;
  bumpRevision();
  return true;
}

bool PreviewTileOverrideProvider::hasOverridesInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z) const noexcept {
  return active_ &&
         chunk_keys_.contains(Domain::packChunkKey(chunk_x, chunk_y, floor_z));
}

const Domain::Tile *PreviewTileOverrideProvider::findOverrideTile(
    int32_t x, int32_t y, int16_t z) const noexcept {
  const Domain::TileOverrideView view = resolveOverride(x, y, z);
  return (view.kind == Domain::TileOverrideKind::Replace) ? view.tile : nullptr;
}

Domain::TileOverrideView PreviewTileOverrideProvider::resolveOverride(
    int32_t x, int32_t y, int16_t z) const noexcept {
  if (!active_) return {};
  const size_t *idx = pos_to_index_.find(Domain::Position{x, y, z}.pack());
  if (!idx) return {};
  const Entry &entry = entries_[*idx];
  Domain::TileOverrideView out = entry.view;
  out.tile = (out.kind == Domain::TileOverrideKind::Replace) ? &entry.tile
                                                             : nullptr;
  out.underlay_ground = entry.underlay_ground.get();
  return out;
}

void PreviewTileOverrideProvider::collectOverrideChunks(
    int32_t min_cx, int32_t min_cy, int32_t max_cx, int32_t max_cy,
    int16_t floor_z,
    std::vector<std::pair<int32_t, int32_t>> &out_chunks) const {
  if (!active_ || floor_z < Config::Map::MIN_FLOOR ||
      floor_z > Config::Map::MAX_FLOOR) {
    return;
  }
  for (const auto &[cx, cy] : floor_chunks_[static_cast<size_t>(floor_z)]) {
    if (cx >= min_cx && cx <= max_cx && cy >= min_cy && cy <= max_cy) {
      out_chunks.emplace_back(cx, cy);
    }
  }
}

void PreviewTileOverrideProvider::collectOverridePositionsInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z,
    std::vector<Domain::Position> &out_positions) const {
  if (!active_) return;
  if (const auto *list = chunk_positions_.find(
          Domain::packChunkKey(chunk_x, chunk_y, floor_z))) {
    out_positions.insert(out_positions.end(), list->begin(), list->end());
  }
}

bool PreviewTileOverrideProvider::hasCreatureOverridesInChunk(
    int32_t chunk_x, int32_t chunk_y, int16_t floor_z) const noexcept {
  return active_ &&
         creature_chunk_keys_.contains(
             Domain::packChunkKey(chunk_x, chunk_y, floor_z));
}

const OverrideTileRoles *PreviewTileOverrideProvider::findTileRoles(
    const Domain::Position &pos) const noexcept {
  if (!active_) return nullptr;
  const size_t *idx = pos_to_index_.find(pos.pack());
  return idx ? &entries_[*idx].roles : nullptr;
}

} // namespace MapEditor::Services::Preview
