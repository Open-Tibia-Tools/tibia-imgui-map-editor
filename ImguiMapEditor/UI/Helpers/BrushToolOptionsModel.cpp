#include "BrushToolOptionsModel.h"

#include "Brushes/Core/IBrush.h"
#include "Services/Autoborder/DualGridBorderPlanner.h"

namespace MapEditor::UI {

bool BrushToolOptionsModel::isCreatureToolMode(const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  return brush->getType() == Brushes::BrushType::Creature ||
         brush->getType() == Brushes::BrushType::Spawn;
}

bool BrushToolOptionsModel::hasBrushSizeControls(const Brushes::IBrush *brush) {
  if (!brush || hasSpawnControls(brush) || brush->oneSizeFitsAll()) {
    return false;
  }
  return brush->getType() != Brushes::BrushType::Waypoint &&
         brush->getType() != Brushes::BrushType::HouseExit;
}

bool BrushToolOptionsModel::hasThicknessControl(const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  return brush->getType() == Brushes::BrushType::Doodad;
}

bool BrushToolOptionsModel::hasRandomizeDoodadsControl(
    const Brushes::IBrush *brush) {
  return brush && brush->getType() == Brushes::BrushType::Doodad;
}

bool BrushToolOptionsModel::hasRawLikeSimoneControl(
    const Brushes::IBrush *brush) {
  return brush && brush->getType() == Brushes::BrushType::Raw;
}

bool BrushToolOptionsModel::hasPreviewBorderControl(const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  return brush->needBorders();
}

bool BrushToolOptionsModel::hasAutoBorderControl(const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  return brush->needBorders() || brush->needsBorderUpdate();
}

bool BrushToolOptionsModel::hasAlwaysApplyOptionalBorderControl(
    const Brushes::IBrush *brush) {
  return brush && brush->getType() == Brushes::BrushType::Ground;
}

bool BrushToolOptionsModel::hasStructureProtectionControls(
    const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  const auto type = brush->getType();
  return type == Brushes::BrushType::Ground ||
         type == Brushes::BrushType::Carpet ||
         type == Brushes::BrushType::Border;
}

bool BrushToolOptionsModel::hasBorderInvertControl(
    const Brushes::IBrush *brush) {
  return brush && brush->getType() == Brushes::BrushType::Border;
}

bool BrushToolOptionsModel::hasBorderGroundMergeControl(
    const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  const auto type = brush->getType();
  return type == Brushes::BrushType::Border ||
         type == Brushes::BrushType::Ground;
}

bool BrushToolOptionsModel::hasLockDoorsControl(const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  return brush->getType() == Brushes::BrushType::Door;
}

bool BrushToolOptionsModel::hasSpawnControls(const Brushes::IBrush *brush) {
  return isCreatureToolMode(brush);
}

bool BrushToolOptionsModel::hasDrawOnFloorBelowControl(
    const Brushes::IBrush *brush) {
  return brush && brush->getType() == Brushes::BrushType::Ground;
}

bool BrushToolOptionsModel::hasExperimentalGroundOnlyControls(
    const Brushes::IBrush *brush) {
  return brush && brush->getType() == Brushes::BrushType::Ground;
}

bool BrushToolOptionsModel::hasExperimentalFeatheringControls(
    const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  const auto type = brush->getType();
  return type == Brushes::BrushType::Ground ||
         type == Brushes::BrushType::Carpet ||
         type == Brushes::BrushType::Border;
}

bool BrushToolOptionsModel::hasExperimentalBorderArtControls(
    const Brushes::IBrush *brush) {
  return Services::Autoborder::supportsDualGridBrush(brush);
}

bool BrushToolOptionsModel::hasExperimentalAutoborderControls(
    const Brushes::IBrush *brush) {
  return hasExperimentalFeatheringControls(brush) ||
         hasExperimentalBorderArtControls(brush);
}

} // namespace MapEditor::UI
