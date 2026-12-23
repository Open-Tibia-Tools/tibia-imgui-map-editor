#include "BrushToolOptionsModel.h"

#include "Brushes/Core/IBrush.h"
#include "Brushes/Types/CarpetBrush.h"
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
         type == Brushes::BrushType::Carpet;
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
         type == Brushes::BrushType::Carpet;
}

bool BrushToolOptionsModel::hasExperimentalBorderArtControls(
    const Brushes::IBrush *brush) {
  if (!brush) {
    return false;
  }
  if (brush->getType() == Brushes::BrushType::Ground) {
    return true;
  }
  if (brush->getType() == Brushes::BrushType::Carpet) {
    const auto *carpet = dynamic_cast<const Brushes::CarpetBrush *>(brush);
    return carpet != nullptr &&
           Services::Autoborder::supportsDualGridCarpet(*carpet);
  }
  return false;
}

bool BrushToolOptionsModel::hasExperimentalAutoborderControls(
    const Brushes::IBrush *brush) {
  return hasExperimentalFeatheringControls(brush) ||
         hasExperimentalBorderArtControls(brush);
}

} // namespace MapEditor::UI
