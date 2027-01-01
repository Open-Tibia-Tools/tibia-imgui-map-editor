#include "Brushes/Helpers/BrushCatalogHelpers.h"

#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CreatureBrush.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Utils/AsciiStringUtils.h"

#include <limits>
#include <string_view>
#include <vector>

namespace MapEditor::Brushes::Helpers {

namespace {

[[nodiscard]] bool hasPreviewOrOwnedItems(const IBrush *brush) noexcept {
  if (brush->getPreviewItemId() != 0u || brush->getLookId() != 0u) {
    return true;
  }
  std::vector<uint16_t> owned;
  brush->collectOwnedItemIds(owned);
  return !owned.empty();
}

} // namespace

bool isXmlCatalogBrushType(BrushType type) noexcept {
  for (const auto &spec : kXmlCatalogBucketSpecs) {
    if (spec.type == type) {
      return true;
    }
  }
  return false;
}

bool isReplaceCatalogBrushType(BrushType type, bool include_doors) noexcept {
  return brushCatalogBucketIndex(type, include_doors) >= 0;
}

bool isUsableXmlBrush(const IBrush *brush) noexcept {
  if (!brush) {
    return false;
  }
  const BrushType type = brush->getType();
  if (!isXmlCatalogBrushType(type)) {
    return false;
  }

  switch (type) {
  case BrushType::Creature:
    return !brush->getName().empty();
  case BrushType::Ground: {
    const auto *gb = asBrush<GroundBrush>(brush);
    return gb != nullptr &&
           (!gb->getGroundItems().empty() || !gb->getBorderRules().empty() ||
            gb->hasOptionalBorderRule() || gb->getLookId() != 0u);
  }
  case BrushType::Doodad: {
    const auto *db = asBrush<DoodadBrush>(brush);
    return db != nullptr && db->getAlternativeCount() > 0u;
  }
  case BrushType::Wall:
  case BrushType::WallDecoration:
  case BrushType::Table:
  case BrushType::Carpet:
  case BrushType::Border:
    return hasPreviewOrOwnedItems(brush);
  default:
    return false;
  }
}

bool isUsableCatalogBrush(const IBrush *brush, bool include_doors) noexcept {
  if (!brush || !isReplaceCatalogBrushType(brush->getType(), include_doors)) {
    return false;
  }
  if (brush->getType() == BrushType::Door) {
    return !brush->getName().empty() &&
           (brush->getPreviewItemId() != 0u || brush->getLookId() != 0u);
  }
  return isUsableXmlBrush(brush);
}

std::span<const BrushCatalogBucketSpec>
xmlCatalogBucketSpecs(bool split_creatures) noexcept {
  if (split_creatures) {
    return kXmlCatalogBucketSpecsSplit;
  }
  return kXmlCatalogBucketSpecsUnified;
}

int xmlCatalogBucketIndex(const IBrush *brush, bool split_creatures) noexcept {
  if (!brush) {
    return -1;
  }
  const auto specs = xmlCatalogBucketSpecs(split_creatures);
  const BrushType type = brush->getType();
  if (type == BrushType::Creature) {
    const auto *cb = asBrush<CreatureBrush>(brush);
    const bool match_npc = split_creatures && cb != nullptr && cb->isNpc();
    for (size_t i = 0; i < specs.size(); ++i) {
      if (specs[i].type == BrushType::Creature &&
          specs[i].creature_npc_only == match_npc) {
        return static_cast<int>(i);
      }
    }
    return -1;
  }
  for (size_t i = 0; i < specs.size(); ++i) {
    if (specs[i].type == type) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int brushCatalogBucketIndex(BrushType type, bool include_doors) noexcept {
  if (type == BrushType::Door && !include_doors) {
    return -1;
  }
  for (size_t i = 0; i < kReplaceCatalogBucketSpecs.size(); ++i) {
    if (kReplaceCatalogBucketSpecs[i].type == type) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int brushCatalogBucketIndex(const IBrush *brush, bool include_doors) noexcept {
  return brush ? brushCatalogBucketIndex(brush->getType(), include_doors) : -1;
}

bool compareBrushNamesAsc(const IBrush *a, const IBrush *b) noexcept {
  if (!a || !b) {
    return a < b;
  }
  const std::string_view na = a->getName();
  const std::string_view nb = b->getName();
  const int cmp = Utils::compareIgnoreCaseAscii(na, nb);
  if (cmp != 0) {
    return cmp < 0;
  }
  return na < nb;
}

bool compareBorderBrushesByIdAsc(const IBrush *a, const IBrush *b) noexcept {
  const auto *ba = asBrush<BorderBrush>(a);
  const auto *bb = asBrush<BorderBrush>(b);
  if (ba && bb && ba->getBorderId() != bb->getBorderId()) {
    return ba->getBorderId() < bb->getBorderId();
  }
  return compareBrushNamesAsc(a, b);
}

bool compareCatalogBrushesWithinBucket(const IBrush *a,
                                       const IBrush *b) noexcept {
  if (a && b && a->getType() == BrushType::Border &&
      b->getType() == BrushType::Border) {
    return compareBorderBrushesByIdAsc(a, b);
  }
  return compareBrushNamesAsc(a, b);
}

bool compareCatalogBrushesCanonical(const IBrush *a,
                                    const IBrush *b) noexcept {
  if (a == b) {
    return false;
  }
  if (!a) {
    return false;
  }
  if (!b) {
    return true;
  }
  const int ia = brushCatalogBucketIndex(a, true);
  const int ib = brushCatalogBucketIndex(b, true);
  const int order_a = ia >= 0 ? ia : std::numeric_limits<int>::max();
  const int order_b = ib >= 0 ? ib : std::numeric_limits<int>::max();
  if (order_a != order_b) {
    return order_a < order_b;
  }
  return compareCatalogBrushesWithinBucket(a, b);
}

} // namespace MapEditor::Brushes::Helpers
