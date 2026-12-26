#include "Services/GamePreview/PreviewInteractionCatalog.h"

#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <vector>

namespace MapEditor::Services::GamePreview {
namespace {

constexpr uint32_t kMaxU16Id = std::numeric_limits<uint16_t>::max();

[[nodiscard]] bool toValidU16(uint32_t id, uint16_t& out) noexcept {
    if (id == 0 || id > kMaxU16Id) return false;
    out = static_cast<uint16_t>(id);
    return true;
}

void addBidirectionalPair(std::unordered_map<uint16_t, uint16_t>& out,
                          uint16_t a, uint16_t b) {
    if (a != 0 && b != 0 && a != b) {
        out.try_emplace(a, b);
        out.try_emplace(b, a);
    }
}

void addDirectionalPair(std::unordered_map<uint16_t, uint16_t>& out,
                        uint16_t from_id, uint16_t to_id) {
    if (from_id != 0 && to_id != 0 && from_id != to_id) {
        out.try_emplace(from_id, to_id);
    }
}

[[nodiscard]] bool hasFloorChangeDown(const Domain::ItemType& type) noexcept {
    return type.floor_change_down || type.hasFlag(Domain::ItemFlag::FloorChangeDown);
}

[[nodiscard]] bool hasAnyFloorChange(const Domain::ItemType& type) noexcept {
    return type.floor_change || type.hasFlag(Domain::ItemFlag::FloorChange) ||
           hasFloorChangeDown(type) || type.floor_change_north || type.floor_change_south ||
           type.floor_change_east || type.floor_change_west || type.floor_change_north_ex ||
           type.floor_change_south_ex || type.floor_change_east_ex || type.floor_change_west_ex;
}

[[nodiscard]] bool isDoorTyped(const Domain::ItemType& type) noexcept {
    return type.isDoor() || type.group == Domain::ItemGroup::Door;
}

[[nodiscard]] int64_t resolveSnowDurationMs(const Domain::ItemDefinitionStore& store,
                                            uint16_t target_sid,
                                            int64_t default_duration_ms) noexcept {
    const auto* target = store.getItemTypeByServerId(target_sid);
    if (target && target->decayDuration > 0) {
        return static_cast<int64_t>(target->decayDuration) * 1000;
    }
    return default_duration_ms;
}

template <typename Fn>
void forEachResolvedId(const Domain::ItemDefinitionStore& store,
                       uint16_t raw_id, bool is_client_id, Fn&& fn) {
    if (!is_client_id) {
        if (raw_id != 0) fn(raw_id);
        return;
    }
    for (const uint32_t sid32 : store.findAllByClientId(raw_id)) {
        uint16_t sid = 0;
        if (toValidU16(sid32, sid)) fn(sid);
    }
}

template <typename Fn>
void forEachResolvedPair(const Domain::ItemDefinitionStore& store,
                         const Domain::PreviewIdPair& pair, bool is_client_id, Fn&& fn) {
    if (!is_client_id) {
        if (pair.from_id != 0 && pair.to_id != 0 && pair.from_id != pair.to_id) {
            fn(pair.from_id, pair.to_id);
        }
        return;
    }
    const auto from_sids = store.findAllByClientId(pair.from_id);
    const auto to_sids = store.findAllByClientId(pair.to_id);
    if (from_sids.empty() || to_sids.empty()) return;

    const bool zip_one_to_one = (from_sids.size() == to_sids.size());
    for (size_t i = 0; i < from_sids.size(); ++i) {
        uint16_t a = 0;
        if (!toValidU16(from_sids[i], a)) continue;
        uint32_t b32 = zip_one_to_one ? to_sids[i] : to_sids.front();
        if (!zip_one_to_one && to_sids.size() > 1) {
            int best_dist = std::numeric_limits<int>::max();
            for (const uint32_t cand : to_sids) {
                const int dist = std::abs(static_cast<int>(cand) - static_cast<int>(a));
                if (dist < best_dist) {
                    best_dist = dist;
                    b32 = cand;
                }
            }
        }
        uint16_t b = 0;
        if (toValidU16(b32, b) && a != b) {
            fn(a, b);
        }
    }
}

struct CatalogTables {
    std::unordered_map<uint16_t, uint16_t>& door_window_toggles;
    std::unordered_map<uint16_t, uint16_t>& light_toggles;
    std::unordered_map<uint16_t, uint16_t>& lever_toggles;
    std::unordered_map<uint16_t, uint16_t>& hole_open_map;
    std::unordered_map<uint16_t, uint16_t>& pressure_switch_toggles;
    std::unordered_map<uint16_t, SnowFootprintTransform>& snow_footprints;
    std::unordered_set<uint16_t>& up_ladders;
    std::unordered_set<uint16_t>& down_uses;
    std::unordered_set<uint16_t>& rope_spots;
    std::unordered_set<uint16_t>& static_doors;
    std::unordered_set<uint16_t>& swim_grounds;
};

void applyIdRuleSet(const Domain::ItemDefinitionStore& store,
                    const Domain::PreviewIdRuleSet& rules,
                    bool is_client_id,
                    bool snow_enabled,
                    int64_t default_snow_ms,
                    bool swimming_enabled,
                    CatalogTables& out) {
    for (uint16_t id : rules.up_ladders) {
        forEachResolvedId(store, id, is_client_id, [&](uint16_t sid) {
            const auto* t = store.getItemTypeByServerId(sid);
            if (!t || !hasAnyFloorChange(*t)) out.up_ladders.insert(sid);
        });
    }
    for (uint16_t id : rules.down_uses) {
        forEachResolvedId(store, id, is_client_id, [&](uint16_t sid) {
            const auto* t = store.getItemTypeByServerId(sid);
            if (!t || !hasAnyFloorChange(*t)) out.down_uses.insert(sid);
        });
    }
    for (uint16_t id : rules.rope_spots) {
        forEachResolvedId(store, id, is_client_id, [&](uint16_t sid) {
            out.rope_spots.insert(sid);
        });
    }
    for (uint16_t id : rules.static_door_ids) {
        forEachResolvedId(store, id, is_client_id, [&](uint16_t sid) {
            out.static_doors.insert(sid);
        });
    }
    if (swimming_enabled) {
        for (uint16_t id : rules.swim_grounds) {
            forEachResolvedId(store, id, is_client_id, [&](uint16_t sid) {
                out.swim_grounds.insert(sid);
            });
        }
    }
    for (const auto& p : rules.hole_pairs) {
        forEachResolvedPair(store, p, is_client_id, [&](uint16_t a, uint16_t b) {
            addDirectionalPair(out.hole_open_map, a, b);
        });
    }
    for (const auto& p : rules.window_pairs) {
        forEachResolvedPair(store, p, is_client_id, [&](uint16_t a, uint16_t b) {
            addBidirectionalPair(out.door_window_toggles, a, b);
        });
    }
    for (const auto& p : rules.light_pairs) {
        forEachResolvedPair(store, p, is_client_id, [&](uint16_t a, uint16_t b) {
            addBidirectionalPair(out.light_toggles, a, b);
        });
    }
    for (const auto& p : rules.lever_pairs) {
        forEachResolvedPair(store, p, is_client_id, [&](uint16_t a, uint16_t b) {
            addBidirectionalPair(out.lever_toggles, a, b);
        });
    }
    for (const auto& p : rules.pressure_switch_pairs) {
        forEachResolvedPair(store, p, is_client_id, [&](uint16_t a, uint16_t b) {
            addBidirectionalPair(out.pressure_switch_toggles, a, b);
        });
    }
    if (snow_enabled) {
        for (const auto& p : rules.snow_footprint_pairs) {
            forEachResolvedPair(store, p, is_client_id, [&](uint16_t a, uint16_t b) {
                const int64_t dur_ms = resolveSnowDurationMs(store, b, default_snow_ms);
                out.snow_footprints.try_emplace(a, SnowFootprintTransform{b, dur_ms});
            });
        }
    }
}

void buildAttributeDoors(
    const Domain::ItemDefinitionStore& store,
    const std::vector<const Domain::ItemType*>& sorted_items,
    const std::unordered_set<uint16_t>& static_doors,
    std::unordered_map<uint16_t, uint16_t>& out) {
    for (const Domain::ItemType* cur : sorted_items) {
        uint16_t sid = 0;
        if (!cur || !toValidU16(cur->server_id, sid) ||
            out.contains(sid) || static_doors.contains(sid) || !isDoorTyped(*cur)) {
            continue;
        }
        if (cur->isBlocking()) {
            for (uint16_t delta : std::array<uint16_t, 2>{1u, 2u}) {
                uint16_t cid = 0;
                if (!toValidU16(static_cast<uint32_t>(sid) + delta, cid) ||
                    static_doors.contains(cid)) {
                    continue;
                }
                if (const auto* cand = store.getItemTypeByServerId(cid);
                    cand && isDoorTyped(*cand) && !cand->isBlocking() && !cand->blocksProjectile()) {
                    out.try_emplace(sid, cid);
                    break;
                }
            }
        } else {
            for (uint16_t delta : std::array<uint16_t, 2>{1u, 2u}) {
                if (sid <= delta) continue;
                const uint16_t cid = static_cast<uint16_t>(sid - delta);
                if (static_doors.contains(cid)) continue;
                if (const auto* cand = store.getItemTypeByServerId(cid);
                    cand && isDoorTyped(*cand) && cand->isBlocking()) {
                    out.try_emplace(sid, cid);
                    break;
                }
            }
        }
    }
}

void buildAttributeDecayHoles(
    const Domain::ItemDefinitionStore& store,
    const std::vector<const Domain::ItemType*>& sorted_items,
    std::unordered_map<uint16_t, uint16_t>& out) {
    for (const Domain::ItemType* cur : sorted_items) {
        uint16_t sid = 0;
        if (!cur || !toValidU16(cur->server_id, sid)) continue;
        if (!hasFloorChangeDown(*cur) || !cur->decay_target_known ||
            cur->decayTo == 0 || cur->decayTo == sid) {
            continue;
        }
        const auto* closed_target = store.getItemTypeByServerId(cur->decayTo);
        if (closed_target && !hasFloorChangeDown(*closed_target)) {
            out.try_emplace(cur->decayTo, sid);
        }
    }
}

} // namespace

void PreviewInteractionCatalog::clear() noexcept {
    door_window_toggles_.clear();
    light_toggles_.clear();
    lever_toggles_.clear();
    hole_open_map_.clear();
    pressure_switch_toggles_.clear();
    snow_footprints_.clear();
    up_ladders_.clear();
    down_uses_.clear();
    rope_spots_.clear();
    static_doors_.clear();
    swim_grounds_.clear();
    swimming_enabled_ = true;
    swim_look_type_ = Domain::PreviewSwimmingRules::kDefaultSwimLookType;
    snow_footprints_enabled_ = true;
}

void PreviewInteractionCatalog::registerDoorOrWindowToggle(uint16_t from_id, uint16_t to_id) {
    addDirectionalPair(door_window_toggles_, from_id, to_id);
}

void PreviewInteractionCatalog::rebuild(
    const Domain::ItemDefinitionStore& store,
    const Domain::PreviewInteractionConfig& config,
    const std::unordered_map<uint16_t, uint16_t>& wall_door_toggles) {
    clear();
    swimming_enabled_ = config.swimming.enabled;
    swim_look_type_ = config.swimming.swim_look_type;
    snow_footprints_enabled_ = config.snow_footprints.enabled;

    for (const auto& [from_id, to_id] : wall_door_toggles) {
        addDirectionalPair(door_window_toggles_, from_id, to_id);
    }

    const int64_t default_snow_ms =
        std::max<int64_t>(Domain::PreviewSnowFootprintRules::kMinDurationMs,
                          config.snow_footprints.default_duration_ms);
    CatalogTables tables{
        door_window_toggles_, light_toggles_, lever_toggles_, hole_open_map_,
        pressure_switch_toggles_, snow_footprints_, up_ladders_, down_uses_,
        rope_spots_, static_doors_, swim_grounds_
    };

    // Priority:
    //   1. walls.xml door toggles + explicit [server_ids] (custom OT overrides)
    //   2. pure XML decayTo + floorchange="down" attribute (server's own hole mapping)
    //   3. canonical [client_ids] (universal across OTB and Protobuf versions)
    //   4. type="door" +-1/+-2 attribute fallback (respecting static_door_ids)
    applyIdRuleSet(store, config.server_ids, /*is_client_id=*/false,
                   snow_footprints_enabled_, default_snow_ms, swimming_enabled_, tables);

    std::vector<const Domain::ItemType*> sorted_items;
    if (config.attributes.auto_detect_doors || config.attributes.auto_detect_decay_holes) {
        const auto& raw_items = store.getItemTypes();
        sorted_items.reserve(raw_items.size());
        for (const auto& item : raw_items) {
            if (item.server_id > 0 && item.server_id <= kMaxU16Id) {
                sorted_items.push_back(&item);
            }
        }
        std::sort(sorted_items.begin(), sorted_items.end(),
                  [](const Domain::ItemType* a, const Domain::ItemType* b) {
                      return a->server_id < b->server_id;
                  });
    }

    if (config.attributes.auto_detect_decay_holes) {
        buildAttributeDecayHoles(store, sorted_items, hole_open_map_);
    }

    applyIdRuleSet(store, config.client_ids, /*is_client_id=*/true,
                   snow_footprints_enabled_, default_snow_ms, swimming_enabled_, tables);

    if (config.attributes.auto_detect_doors) {
        buildAttributeDoors(store, sorted_items, static_doors_, door_window_toggles_);
    }
}

uint16_t PreviewInteractionCatalog::resolveDoorOrWindowToggle(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    if (!toValidU16(server_id, sid)) return 0;
    const auto it = door_window_toggles_.find(sid);
    return (it != door_window_toggles_.end()) ? it->second : 0;
}

uint16_t PreviewInteractionCatalog::resolveLightToggle(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    if (!toValidU16(server_id, sid)) return 0;
    const auto it = light_toggles_.find(sid);
    return (it != light_toggles_.end()) ? it->second : 0;
}

uint16_t PreviewInteractionCatalog::resolveLeverToggle(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    if (!toValidU16(server_id, sid)) return 0;
    const auto it = lever_toggles_.find(sid);
    return (it != lever_toggles_.end()) ? it->second : 0;
}

uint16_t PreviewInteractionCatalog::resolveOpenedHole(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    if (!toValidU16(server_id, sid)) return 0;
    const auto it = hole_open_map_.find(sid);
    return (it != hole_open_map_.end()) ? it->second : 0;
}

uint16_t PreviewInteractionCatalog::resolvePressureSwitchToggle(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    if (!toValidU16(server_id, sid)) return 0;
    const auto it = pressure_switch_toggles_.find(sid);
    return (it != pressure_switch_toggles_.end()) ? it->second : 0;
}

std::optional<SnowFootprintTransform> PreviewInteractionCatalog::resolveSnowFootprint(
    uint32_t server_id) const noexcept {
    if (!snow_footprints_enabled_) return std::nullopt;
    uint16_t sid = 0;
    if (!toValidU16(server_id, sid)) return std::nullopt;
    const auto it = snow_footprints_.find(sid);
    if (it == snow_footprints_.end()) return std::nullopt;
    return it->second;
}

bool PreviewInteractionCatalog::isDoorOrWindow(uint32_t server_id) const noexcept {
    return resolveDoorOrWindowToggle(server_id) != 0;
}

bool PreviewInteractionCatalog::isStaticDoor(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    return toValidU16(server_id, sid) && static_doors_.contains(sid);
}

bool PreviewInteractionCatalog::isOpenableHole(uint32_t server_id) const noexcept {
    return resolveOpenedHole(server_id) != 0;
}

bool PreviewInteractionCatalog::isUpLadder(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    return toValidU16(server_id, sid) && up_ladders_.contains(sid);
}

bool PreviewInteractionCatalog::isDownUse(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    return toValidU16(server_id, sid) && down_uses_.contains(sid);
}

bool PreviewInteractionCatalog::isRopeSpot(uint32_t server_id) const noexcept {
    uint16_t sid = 0;
    return toValidU16(server_id, sid) && rope_spots_.contains(sid);
}

bool PreviewInteractionCatalog::isSwimGround(uint32_t server_id) const noexcept {
    if (!swimming_enabled_) return false;
    uint16_t sid = 0;
    return toValidU16(server_id, sid) && swim_grounds_.contains(sid);
}

} // namespace MapEditor::Services::GamePreview
