#pragma once
#include "ISelectionDataProvider.h"
#include "Services/Selection/SelectionService.h"

namespace MapEditor {
namespace Rendering {

/**
 * Zero-allocation adapter bridging Services::Selection::SelectionService to
 * Rendering::ISelectionDataProvider.
 */
class SelectionDataProviderAdapter : public ISelectionDataProvider {
public:
  explicit SelectionDataProviderAdapter(
      const Services::Selection::SelectionService *service = nullptr)
      : service_(service) {}

  void setService(const Services::Selection::SelectionService *service) {
    service_ = service;
  }

  bool hasSelection() const override {
    return service_ && service_->hasSelection();
  }

  bool hasSelectedSpawns() const noexcept override {
    return service_ && service_->hasSelectedSpawns();
  }

  uint64_t getSelectionRevision() const noexcept override {
    return (service_ && service_->hasSelection())
               ? (service_->getRevision() + 1u)
               : 0u;
  }

  size_t getSelectionCount() const override {
    return service_ ? service_->size() : 0u;
  }

  size_t getUniqueTileCount() const override {
    return service_ ? service_->getUniqueTileCount() : 0u;
  }

  bool hasSelectionAt(const Domain::Position &pos) const override {
    return service_ && service_->hasSelectionAt(pos);
  }

  bool isGroundSelected(const Domain::Position &pos) const override {
    return service_ && service_->isGroundSelected(pos);
  }

  bool isItemSelected(const Domain::Position &pos,
                      uint32_t stackIndex) const override {
    return service_ && service_->isItemSelected(pos, stackIndex);
  }

  bool isCreatureSelected(const Domain::Position &pos) const override {
    return service_ && service_->isCreatureSelected(pos);
  }

  bool isSpawnSelected(const Domain::Position &pos) const override {
    return service_ && service_->isSpawnSelected(pos);
  }

  bool isAreaTileSelected(const Domain::Position &pos) const noexcept override {
    return service_ && service_->isAreaTileSelected(pos);
  }

  bool hasSelectionInChunk(int32_t cx, int32_t cy,
                           int32_t z) const override {
    return service_ && service_->hasSelectionInChunk(cx, cy, z);
  }

  Domain::Position getMinBound() const override {
    return service_ ? service_->getMinBound() : Domain::Position{0, 0, 0};
  }

  Domain::Position getMaxBound() const override {
    return service_ ? service_->getMaxBound() : Domain::Position{0, 0, 0};
  }

  void forEachEntryOnFloor(int16_t floor,
                           const EntryCallback &callback) const override {
    if (!service_ || !callback) {
      return;
    }
    service_->forEachEntryOnFloor(
        floor, [&callback](const Domain::Selection::SelectionEntry &entry) {
          callback(entry.getPosition(), entry.getType());
        });
  }

  void forEachPositionOnFloor(int16_t floor,
                              const PositionCallback &callback) const override {
    if (!service_ || !callback) {
      return;
    }
    service_->forEachPositionOnFloor(floor, callback);
  }

private:
  const Services::Selection::SelectionService *service_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
