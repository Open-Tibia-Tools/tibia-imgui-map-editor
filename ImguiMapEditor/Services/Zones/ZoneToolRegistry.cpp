#include "ZoneToolRegistry.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Tile.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "Domain/Zones/TfsZoneStore.h"

namespace MapEditor::Services {

namespace {

class CanaryZoneToolBehavior final : public IZoneToolBehavior {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return Domain::ZoneSystems::kCanary;
  }
  void setActiveZoneId(uint16_t zone_id) override { active_zone_id_ = zone_id; }
  [[nodiscard]] uint16_t activeZoneId() const noexcept override {
    return active_zone_id_;
  }

  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override {
    const auto *store = map.getCanaryZoneStore();
    const auto *tile = map.getTile(pos);
    return store && tile && tile->hasGround() && active_zone_id_ != 0 &&
           store->getZones().contains(active_zone_id_);
  }

  bool draw(Domain::ChunkedMap &map, const Domain::Position &pos,
            Domain::History::HistoryManager *history) override {
    auto *store = map.getCanaryZoneStore();
    const auto *tile = map.getTile(pos);
    if (!store || !tile || !tile->hasGround() || active_zone_id_ == 0 ||
        !store->getZones().contains(active_zone_id_)) {
      return false;
    }
    if (history) {
      history->recordZonePositionBefore(&map, pos);
    }
    const bool changed = store->addZoneId(pos, active_zone_id_);
    if (changed) {
      map.markChanged();
    }
    return changed;
  }

  bool undraw(Domain::ChunkedMap &map, const Domain::Position &pos,
              Domain::History::HistoryManager *history) override {
    auto *store = map.getCanaryZoneStore();
    if (!store) {
      return false;
    }
    if (history) {
      history->recordZonePositionBefore(&map, pos);
    }
    const bool changed = (active_zone_id_ == 0)
                             ? store->clearTile(pos)
                             : store->removeZoneId(pos, active_zone_id_);
    if (changed) {
      map.markChanged();
    }
    return changed;
  }

private:
  uint16_t active_zone_id_ = 1;
};

class TfsZoneToolBehavior final : public IZoneToolBehavior {
public:
  [[nodiscard]] std::string_view systemId() const noexcept override {
    return Domain::ZoneSystems::kTfs;
  }
  void setActiveZoneId(uint16_t zone_id) override { active_zone_id_ = zone_id; }
  [[nodiscard]] uint16_t activeZoneId() const noexcept override {
    return active_zone_id_;
  }

  [[nodiscard]] bool canDraw(const Domain::ChunkedMap &map,
                             const Domain::Position &pos) const override {
    const auto *tile = map.getTile(pos);
    return tile && tile->hasGround() && map.getTfsZoneStore() != nullptr;
  }

  // Matches OTAcademy/RME FlagBrush(TILESTATE_ZONE_BRUSH) semantics:
  // zoneId == 0 clears all zones on draw and undraw; zoneId > 0 adds/removes.
  bool draw(Domain::ChunkedMap &map, const Domain::Position &pos,
            Domain::History::HistoryManager *history) override {
    auto *store = map.getTfsZoneStore();
    const auto *tile = map.getTile(pos);
    if (!store || !tile || !tile->hasGround()) {
      return false;
    }
    if (history) {
      history->recordZonePositionBefore(&map, pos);
    }
    const bool changed = (active_zone_id_ == 0)
                             ? store->clearTile(pos)
                             : store->addZoneId(pos, active_zone_id_);
    if (changed) {
      map.markChanged();
    }
    return changed;
  }

  bool undraw(Domain::ChunkedMap &map, const Domain::Position &pos,
              Domain::History::HistoryManager *history) override {
    auto *store = map.getTfsZoneStore();
    if (!store) {
      return false;
    }
    if (history) {
      history->recordZonePositionBefore(&map, pos);
    }
    const bool changed = (active_zone_id_ == 0)
                             ? store->clearTile(pos)
                             : store->removeZoneId(pos, active_zone_id_);
    if (changed) {
      map.markChanged();
    }
    return changed;
  }

private:
  uint16_t active_zone_id_ = 1;
};

} // namespace

void ZoneToolRegistry::registerBehavior(
    std::unique_ptr<IZoneToolBehavior> behavior) {
  if (!behavior) {
    return;
  }
  const std::string_view id = behavior->systemId();
  for (auto &existing : behaviors_) {
    if (existing && existing->systemId() == id) {
      existing = std::move(behavior);
      return;
    }
  }
  behaviors_.push_back(std::move(behavior));
}

IZoneToolBehavior *ZoneToolRegistry::find(std::string_view system_id) noexcept {
  for (auto &b : behaviors_) {
    if (b && b->systemId() == system_id) {
      return b.get();
    }
  }
  return nullptr;
}

const IZoneToolBehavior *
ZoneToolRegistry::find(std::string_view system_id) const noexcept {
  for (const auto &b : behaviors_) {
    if (b && b->systemId() == system_id) {
      return b.get();
    }
  }
  return nullptr;
}

ZoneToolRegistry ZoneToolRegistry::createDefault() {
  ZoneToolRegistry reg;
  reg.registerBehavior(std::make_unique<CanaryZoneToolBehavior>());
  reg.registerBehavior(std::make_unique<TfsZoneToolBehavior>());
  return reg;
}

} // namespace MapEditor::Services
