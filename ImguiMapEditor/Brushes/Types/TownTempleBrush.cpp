#include "TownTempleBrush.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"

namespace MapEditor::Brushes {

void TownTempleBrush::setTownId(uint32_t townId, std::string townName) {
  townId_ = townId;
  pickCallback_ = nullptr;
  cancelCallback_ = nullptr;
  pendingPickedPos_.reset();
  appliedDirect_ = false;
  name_ = townName.empty() ? "Town Temple" : ("Town Temple: " + townName);
}

void TownTempleBrush::beginPickMode(PickCallback onPick,
                                    CancelCallback onCancel) {
  townId_ = 0;
  pickCallback_ = std::move(onPick);
  cancelCallback_ = std::move(onCancel);
  pendingPickedPos_.reset();
  appliedDirect_ = false;
  name_ = "Pick Temple Position";
}

bool TownTempleBrush::canDraw(const Domain::ChunkedMap &map,
                              const Domain::Position &pos) const {
  if (pos.x < 1 || pos.y < 1 || pos.z < Config::Map::MIN_FLOOR ||
      pos.z > Config::Map::MAX_FLOOR) {
    return false;
  }
  if (map.getWidth() > 0 && pos.x > static_cast<int32_t>(map.getWidth())) {
    return false;
  }
  if (map.getHeight() > 0 && pos.y > static_cast<int32_t>(map.getHeight())) {
    return false;
  }
  const Domain::Tile *tile = map.getTile(pos);
  if (!tile || !tile->hasGround()) {
    return false;
  }
  if (pickCallback_) {
    return true;
  }
  return townId_ != 0 && map.getTown(townId_) != nullptr;
}

bool TownTempleBrush::draw(Domain::ChunkedMap &map, Domain::Tile *tile,
                           const DrawContext & /*ctx*/) {
  if (!tile || !tile->hasGround()) {
    return false;
  }
  const Domain::Position pos = tile->getPosition();
  if (pos.x < 1 || pos.y < 1 || pos.z < Config::Map::MIN_FLOOR ||
      pos.z > Config::Map::MAX_FLOOR) {
    return false;
  }
  if ((map.getWidth() > 0 && pos.x > static_cast<int32_t>(map.getWidth())) ||
      (map.getHeight() > 0 && pos.y > static_cast<int32_t>(map.getHeight()))) {
    return false;
  }
  if (pickCallback_) {
    pendingPickedPos_ = pos;
    return false;
  }
  if (townId_ == 0) {
    return false;
  }
  if (const auto *existing = map.getTown(townId_)) {
    appliedDirect_ = true;
    if (existing->temple_position != pos) {
      if (auto *town = map.getMutableTown(townId_)) {
        town->temple_position = pos;
        map.markChanged();
        return true;
      }
    }
  }
  return false;
}

bool TownTempleBrush::consumeCompletion(bool &outShouldRestore) {
  outShouldRestore = false;
  if (pendingPickedPos_.has_value()) {
    const Domain::Position picked = *pendingPickedPos_;
    pendingPickedPos_.reset();
    PickCallback cb = std::move(pickCallback_);
    pickCallback_ = nullptr;
    cancelCallback_ = nullptr;
    outShouldRestore = true;
    if (cb) {
      cb(picked);
    }
    return true;
  }
  if (appliedDirect_) {
    appliedDirect_ = false;
    outShouldRestore = true;
    return true;
  }
  return false;
}

void TownTempleBrush::cancelPendingPick() {
  pendingPickedPos_.reset();
  appliedDirect_ = false;
  if (pickCallback_ || cancelCallback_) {
    CancelCallback cancel = std::move(cancelCallback_);
    pickCallback_ = nullptr;
    cancelCallback_ = nullptr;
    if (cancel) {
      cancel();
    }
  }
}

} // namespace MapEditor::Brushes
