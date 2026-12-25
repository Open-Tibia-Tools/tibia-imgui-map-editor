#pragma once

#include "Brushes/Core/BrushBase.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Services/Preview/PreviewTypes.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace MapEditor::Brushes {

class BrushRegistry;

class WallBrush : public BrushBase {
public:
  static constexpr BrushType kStaticType = BrushType::Wall;
  static constexpr size_t kWallAlignCount = 17;

  struct DirectPlacementResult {
    bool changed = false;
    bool requiresRebuild = false;
  };

  WallBrush(std::string name, uint32_t lookId, BrushRegistry &registry);

  BrushType getType() const override { return kStaticType; }
  [[nodiscard]] BrushTraits getTraits() const override {
    return {.actionFamily = BrushActionFamily::WallLike,
            .singleTileHistory = false,
            .supportsGeometricDrag = true,
            .canSmear = true,
            .previewKind = CanvasPreviewKind::Autoborder};
  }
  bool needsBorderUpdate() const override { return true; }
  bool needBorders() const override { return true; }

  bool draw(Domain::ChunkedMap &map, Domain::Tile *tile,
            const DrawContext &ctx) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile) override;
  bool undraw(Domain::ChunkedMap &map, Domain::Tile *tile,
              const DrawContext &ctx) override;
  bool ownsItem(const Domain::Item *item) const override;
  void collectOwnedItemIds(std::vector<uint16_t> &out) const override;
  void collectDoorItemIds(DoorType type, std::vector<uint16_t> &out) const;

  void addWallItem(WallAlign align, uint16_t itemId, uint32_t chance);
  void addDoorItem(WallAlign align, DoorNode door);
  void addRedirectName(const std::string &name);
  void addFriendName(const std::string &name);
  void addWallHateMeItem(uint16_t itemId);

  uint16_t getPreviewItemId() const override;
  void rebuildAround(Domain::ChunkedMap &map, const Domain::Position &center) const;
  void rebuildTiles(Domain::ChunkedMap &map,
                    std::span<const Domain::Position> positions,
                    std::mt19937 *rng = nullptr) const;
  void rebuildTile(Domain::ChunkedMap &map, const Domain::Position &pos,
                   std::mt19937 *rng = nullptr) const;
  DirectPlacementResult placeWallTile(Domain::Tile &tile,
                                      const DrawContext &ctx) const;
  bool eraseFromTile(Domain::Tile &tile) const;

  [[nodiscard]] std::optional<uint16_t>
  previewDoorItem(const Domain::Tile &tile, DoorType type, bool open,
                  bool preferLocked,
                  const Domain::ChunkedMap *map = nullptr) const;
  bool canApplyDoor(const Domain::Tile &tile, DoorType type, bool open,
                    bool preferLocked) const;
  bool applyDoor(Domain::ChunkedMap &map, Domain::Tile &tile, DoorType type,
                 bool open, bool preferLocked,
                 BrushId ownerBrushId = InvalidBrushId,
                 bool autoAssignDoorId = false) const;
  bool removeDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                  const Domain::Item *preferredItem = nullptr) const;
  bool switchDoor(Domain::ChunkedMap &map, Domain::Tile &tile,
                  const Domain::Item *preferredItem,
                  bool preferLocked) const;
  std::optional<WallAlign> getAlignmentForItem(uint16_t itemId) const;
  uint16_t getWallItemForAlign(WallAlign align,
                               std::mt19937 *rng = nullptr) const;
  std::optional<uint16_t> findNextWallVariant(uint16_t currentItemId) const;
  std::optional<DoorNode> getDoorItemForAlign(WallAlign align, DoorType type,
                                              bool open,
                                              bool preferLocked) const;
  std::optional<DoorNode> findDoorForItem(uint16_t itemId) const;
  template <typename Fn>
  void forEachDoorTogglePair(Fn &&fn) const {
    auto emitPass = [&](bool lockedPass) {
      for (size_t align_idx = 0; align_idx < kWallAlignCount; ++align_idx) {
        const auto align = static_cast<WallAlign>(align_idx);
        for (const auto &door : doorNodes_[align_idx]) {
          if (door.isLocked != lockedPass) {
            continue;
          }
          const bool preferLocked = lockedPass;
          const auto target =
              selectDoorItem(align, door.type, !door.isOpen, preferLocked);
          if (!target || target->getItem() == 0 ||
              target->isOpen == door.isOpen) {
            continue;
          }
          const uint16_t target_id = static_cast<uint16_t>(target->getItem());
          for (const uint32_t item_id : door.items) {
            if (item_id > 0 && item_id <= 0xFFFFu && item_id != target_id) {
              std::invoke(fn, static_cast<uint16_t>(item_id), target_id);
            }
          }
        }
      }
    };
    // Pass 1: unlocked & open doors first so open -> unlocked closed wins.
    emitPass(false);
    // Pass 2: locked closed doors map one-way locked -> open.
    emitPass(true);
  }
  const std::vector<const WallBrush *> &getRedirectBrushes() const;
  BrushRegistry &getBrushRegistry() const { return registry_; }
  static const WallBrush *resolveWallBrushForItem(const Domain::Item &item,
                                                   const BrushRegistry &registry);
  static void updateWallItemVisualsKeepingOrder(Domain::Tile &tile,
                                                Domain::Item *wallItem,
                                                const BrushRegistry &registry,
                                                uint16_t newId,
                                                BrushId ownerBrushId);
  bool connectsTo(const IBrush *brush) const;
  [[nodiscard]] bool isWallHateMeItem(uint16_t itemId) const;
  const std::unordered_set<uint16_t> &getWallHateMeItems() const {
    return wallHateMeItems_;
  }
  [[nodiscard]] const std::array<WallNode, kWallAlignCount> &
  getWallNodes() const noexcept {
    return wallNodes_;
  }
  [[nodiscard]] const std::array<std::vector<DoorNode>, kWallAlignCount> &
  getDoorNodes() const noexcept {
    return doorNodes_;
  }

private:
  template <typename Fn>
  bool visitWallRedirectChain(Fn &&fn) const {
    std::vector<const WallBrush *> pending{this};
    std::unordered_set<const WallBrush *> visited;

    while (!pending.empty()) {
      const auto *brush = pending.back();
      pending.pop_back();
      if (!brush || !visited.insert(brush).second) {
        continue;
      }

      if (std::invoke(fn, *brush)) {
        return true;
      }

      for (const auto *redirectBrush : brush->getRedirectBrushes()) {
        if (redirectBrush && !visited.contains(redirectBrush)) {
          pending.push_back(redirectBrush);
        }
      }
    }

    return false;
  }

  bool updateConsecutiveDecorations(
      Domain::Tile &tile, Domain::Item *baseItem,
      const std::function<std::optional<uint16_t>(const WallBrush &,
                                                  const Domain::Item &)>
          &resolveItemId) const;

  bool isWallGroupItem(uint16_t itemId) const;
  bool isHateItemForGroup(uint16_t itemId) const;
  std::optional<WallAlign> findAlignmentForItem(uint16_t itemId) const;
  uint16_t selectWallItem(WallAlign align, std::mt19937 *rng = nullptr) const;
  std::optional<DoorNode> selectDoorItem(WallAlign align, DoorType type,
                                         bool open, bool preferLocked) const;
  std::optional<DoorNode> selectArchwayDoor(WallAlign align,
                                            const Domain::Position &pos,
                                            const Domain::ChunkedMap *map) const;
  bool tileHasWallGroup(const Domain::Tile *tile) const;

  BrushRegistry &registry_;
  std::array<WallNode, kWallAlignCount> wallNodes_{};
  std::array<std::vector<DoorNode>, kWallAlignCount> doorNodes_{};
  std::unordered_map<uint16_t, WallAlign> itemAlignments_;
  std::unordered_map<uint16_t, DoorNode> doorNodesByItemId_;
  std::unordered_set<uint16_t> ownedItemIds_;
  std::unordered_set<std::string> redirectNames_;
  std::unordered_set<std::string> friendNames_;   // non-redirect friends
  std::unordered_set<uint16_t> wallHateMeItems_;  // items that break wall connections
  std::string normalizedName_;
  mutable std::vector<const WallBrush *> redirectBrushesCache_;
  mutable uint64_t cachedRegistryEpoch_ = 0;
  mutable bool redirectBrushesCacheDirty_ = true;
};

} // namespace MapEditor::Brushes
