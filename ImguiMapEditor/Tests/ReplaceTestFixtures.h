#pragma once

/**
 * @file ReplaceTestFixtures.h
 * @brief Shared headless fixtures and helpers for ReplaceController and
 *        cross-client Replace Tool test suites.
 */

#include "Brushes/BrushRegistry.h"
#include "Controllers/ReplaceController.h"
#include "Core/INotificationSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/History/HistoryManager.h"
#include "Domain/Item.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Position.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Domain/Tile.h"
#include "IO/ISpriteSource.h"
#include "Services/Replace/ReplacePreviewTileMap.h"
#include "Services/Replace/RuleModel.h"
#include "Services/Selection/SelectionService.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace MapEditor::Tests::ReplaceFixtures {

inline void requireCheck(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

class RecordingNotificationSink final : public Core::INotificationSink {
public:
  struct Toast {
    Core::NotificationLevel level;
    std::string message;
  };

  void notify(Core::NotificationLevel level, std::string_view message,
              int) override {
    toasts.push_back({level, std::string(message)});
  }

  void clear() noexcept { toasts.clear(); }

  [[nodiscard]] bool has(Core::NotificationLevel level,
                         std::string_view sub) const {
    return std::any_of(toasts.begin(), toasts.end(), [&](const Toast &t) {
      return t.level == level && t.message.find(sub) != std::string::npos;
    });
  }

  std::vector<Toast> toasts;
};

[[nodiscard]] inline Domain::ItemType makeItemType(
    uint16_t id, Domain::ItemGroup group = Domain::ItemGroup::None,
    uint32_t spr = 0u, Domain::ItemFlag flags = Domain::ItemFlag::None,
    int8_t top_order = 0) {
  Domain::ItemType t;
  t.server_id = id;
  t.client_id = static_cast<uint32_t>(id) + 1000u;
  t.group = group;
  t.flags = flags;
  t.always_on_top_order = top_order;
  if (spr != 0u) {
    t.sprite_ids = {spr};
  }
  return t;
}

[[nodiscard]] inline Domain::ItemType makeClientItemDef(uint16_t sid,
                                                        uint32_t cid) {
  Domain::ItemType t;
  t.server_id = sid;
  t.client_id = cid;
  return t;
}

[[nodiscard]] inline Domain::ItemDefinitionStore makeBaseStore() {
  Domain::ItemDefinitionStore store;
  std::vector<Domain::ItemType> items = {
      makeItemType(100, Domain::ItemGroup::Ground, 1u),
      makeItemType(101, Domain::ItemGroup::Ground, 2u),
      makeItemType(102, Domain::ItemGroup::Ground, 3u),
      makeItemType(103, Domain::ItemGroup::Ground, 1u),
      makeItemType(200, Domain::ItemGroup::None, 4u),
      makeItemType(201, Domain::ItemGroup::None, 5u),
      makeItemType(202, Domain::ItemGroup::None, 6u),
      makeItemType(250, Domain::ItemGroup::None, 4u),
      makeItemType(251, Domain::ItemGroup::None, 4u),
      makeItemType(260, Domain::ItemGroup::None, 5u),
  };
  for (uint16_t bid = 500; bid <= 513; ++bid) {
    items.push_back(makeItemType(bid, Domain::ItemGroup::None, 2u,
                                 Domain::ItemFlag::AlwaysOnBottom, 1));
  }
  store.setItems(std::move(items));
  return store;
}

[[nodiscard]] inline std::unique_ptr<Domain::Item>
makeItem(const Domain::ItemDefinitionStore &store, uint16_t id,
         uint16_t count = 1u) {
  auto item = std::make_unique<Domain::Item>(id, count);
  if (const Domain::ItemType *t = store.getItemTypeByServerId(id)) {
    item->setType(t);
    item->setClientId(t->client_id);
  }
  return item;
}

struct FakeSession {
  Domain::ChunkedMap map;
  Domain::History::HistoryManager history;
  Services::Selection::SelectionService selection;
  uint64_t map_mutation_epoch = 1ULL;
  Domain::Replace::ViewportRegion viewport{};
  std::vector<Domain::Position> last_notified_positions;

  explicit FakeSession(uint16_t w = 256, uint16_t h = 256) {
    map.createNew(w, h, 1098);
  }

  [[nodiscard]] Controllers::ReplaceSessionBinding
  bind(const Domain::ItemDefinitionStore *store,
       std::shared_ptr<IO::ISpriteSource> sprites = nullptr,
       Brushes::BrushRegistry *registry = nullptr, bool has_otb = false) {
    return {
        .map = &map,
        .item_store = store,
        .sprite_source = std::move(sprites),
        .history = &history,
        .selection = &selection,
        .brush_registry = registry,
        .has_otb = has_otb,
        .catalog_epoch = 1ULL,
        .brush_epoch = 1ULL,
        .map_mutation_epoch = map_mutation_epoch,
        .build_viewport_region = [this]() { return viewport; },
        .notify_tiles_mutated =
            [this](std::span<const Domain::Position> positions) {
              last_notified_positions.assign(positions.begin(),
                                             positions.end());
            },
    };
  }
};

[[nodiscard]] inline Controllers::ReplaceController makeSingleCtrl(
    FakeSession &session, const Domain::ItemDefinitionStore &store,
    Core::INotificationSink &sink, const std::filesystem::path &dir,
    std::shared_ptr<IO::ISpriteSource> sprites = nullptr,
    Brushes::BrushRegistry *reg = nullptr, bool disk_cache = false) {
  return Controllers::ReplaceController(
      [&session, &store, sprites = std::move(sprites),
       reg](Controllers::SessionID id) -> Controllers::ReplaceSessionBinding {
        return id == 1u ? session.bind(&store, sprites, reg)
                        : Controllers::ReplaceSessionBinding{};
      },
      &sink, dir / "rules.toml", dir / "visual_cache", disk_cache);
}

inline void populate16Chunks(Domain::ChunkedMap &map,
                             const Domain::ItemDefinitionStore &store) {
  for (int32_t cx = 0; cx < 4; ++cx) {
    for (int32_t cy = 0; cy < 4; ++cy) {
      map.getOrCreateTile(Domain::Position{cx * 32 + 3, cy * 32 + 3, 7})
          ->setGround(makeItem(store, 100));
    }
  }
}

inline void waitUntilVisualReady(Controllers::ReplaceController &ctrl,
                                 Controllers::SessionID sid) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!ctrl.isVisualIndexReady(sid) &&
         std::chrono::steady_clock::now() < deadline) {
    ctrl.processFrame();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ctrl.processFrame();
  requireCheck(ctrl.isVisualIndexReady(sid),
               "visual index did not finish in time");
}

struct TileSnapshotIds {
  uint32_t ground_id = 0;
  std::vector<uint32_t> stack_ids;
  bool operator==(const TileSnapshotIds &) const = default;
};

[[nodiscard]] inline TileSnapshotIds captureTileIds(const Domain::Tile *t) {
  TileSnapshotIds ts;
  if (t != nullptr) {
    if (const Domain::Item *g = t->getGround()) {
      ts.ground_id = g->getServerId();
    }
    for (const auto &it : t->getItems()) {
      if (it) {
        ts.stack_ids.push_back(it->getServerId());
      }
    }
  }
  return ts;
}

[[nodiscard]] inline std::vector<TileSnapshotIds>
snapshotRegion(const Domain::ChunkedMap &map, int32_t x0, int32_t y0,
               int32_t x1, int32_t y1, int16_t z) {
  std::vector<TileSnapshotIds> out;
  for (int32_t y = y0; y <= y1; ++y) {
    for (int32_t x = x0; x <= x1; ++x) {
      out.push_back(captureTileIds(map.getTile(Domain::Position{x, y, z})));
    }
  }
  return out;
}

[[nodiscard]] inline std::vector<TileSnapshotIds> snapshotPreviewRegion(
    const Domain::ChunkedMap &map,
    const Domain::Replace::ReplacePreviewSnapshot &snap, int32_t x0, int32_t y0,
    int32_t x1, int32_t y1, int16_t z) {
  std::vector<TileSnapshotIds> out;
  for (int32_t y = y0; y <= y1; ++y) {
    for (int32_t x = x0; x <= x1; ++x) {
      const Domain::Tile *ov =
          snap.tile_overrides ? snap.tile_overrides->findOverrideTile(x, y, z)
                              : nullptr;
      out.push_back(
          captureTileIds(ov ? ov : map.getTile(Domain::Position{x, y, z})));
    }
  }
  return out;
}

inline void setControllerRules(
    Controllers::ReplaceController &ctrl, Controllers::SessionID sid,
    std::span<const Domain::Replace::RuleGroup> groups) {
  ctrl.clearAllRules(sid);
  for (const auto &g : groups) {
    if (g.sources.empty()) {
      continue;
    }
    const uint16_t primary_src = g.sources.front();
    size_t row = 0u;
    if (const auto *st = ctrl.findSessionState(sid);
        st && st->rule_model.findSourceRow(primary_src).has_value()) {
      const size_t existing_row = *st->rule_model.findSourceRow(primary_src);
      const auto dup = ctrl.duplicateRuleRow(sid, existing_row);
      requireCheck(dup.has_value(),
                   "duplicateRuleRow failed in setControllerRules");
      row = *dup;
      while (const auto *r =
                 ctrl.findSessionState(sid)->rule_model.getRule(row)) {
        if (r->targets.empty()) {
          break;
        }
        ctrl.removeRuleCell(sid, row, Services::Replace::CellColumn::Target,
                            0u);
      }
      while (const auto *r =
                 ctrl.findSessionState(sid)->rule_model.getRule(row)) {
        bool removed_extra = false;
        for (size_t i = r->sources.size(); i > 0u; --i) {
          if (r->sources[i - 1u] != primary_src) {
            ctrl.removeRuleCell(sid, row, Services::Replace::CellColumn::Source,
                                i - 1u);
            removed_extra = true;
            break;
          }
        }
        if (!removed_extra) {
          break;
        }
      }
    } else {
      const std::array<uint16_t, 1> first_src{primary_src};
      const auto res = ctrl.applyExternalDrop(
          sid, {.zone = Services::Replace::DropZone::NewRule,
                .item_ids = first_src});
      requireCheck(res.mutated && res.focus_row.has_value(),
                   "applyExternalDrop(NewRule) failed in setControllerRules");
      row = *res.focus_row;
    }

    if (g.sources.size() > 1u) {
      ctrl.applyExternalDrop(
          sid, {.zone = Services::Replace::DropZone::Source,
                .row = row,
                .item_ids = std::span<const uint16_t>(g.sources).subspan(1u)});
    }
    ctrl.setRuleAction(sid, row, g.action, g.remove);
    if (!g.remove && !g.targets.empty()) {
      std::vector<uint16_t> tids;
      std::vector<int32_t> probs;
      tids.reserve(g.targets.size());
      probs.reserve(g.targets.size());
      for (const auto &t : g.targets) {
        tids.push_back(t.id);
        probs.push_back(t.probability);
      }
      ctrl.addTargetsToRule(sid, row, tids);
      ctrl.setTargetProbabilities(sid, row, probs);
    }
  }
}

inline void setControllerRules(
    Controllers::ReplaceController &ctrl, Controllers::SessionID sid,
    std::initializer_list<Domain::Replace::RuleGroup> groups) {
  setControllerRules(
      ctrl, sid,
      std::span<const Domain::Replace::RuleGroup>(groups.begin(),
                                                  groups.size()));
}

} // namespace MapEditor::Tests::ReplaceFixtures
