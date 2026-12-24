#include "UI/Helpers/AllBrushesModel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Brushes/Types/GroundBrush.h"
#include "Utils/AsciiStringUtils.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace MapEditor::UI {
namespace {

struct BucketSpec {
  Brushes::BrushType type;
  const char *displayName;
};

constexpr std::array<BucketSpec, 7> kXmlBucketSpecs{{
    {Brushes::BrushType::Ground, "Ground"},
    {Brushes::BrushType::Wall, "Wall"},
    {Brushes::BrushType::WallDecoration, "Wall Decoration"},
    {Brushes::BrushType::Doodad, "Doodad"},
    {Brushes::BrushType::Table, "Table"},
    {Brushes::BrushType::Carpet, "Carpet"},
    {Brushes::BrushType::Creature, "Creature"},
}};

int bucketIndexForType(Brushes::BrushType type) noexcept {
  for (size_t i = 0; i < kXmlBucketSpecs.size(); ++i) {
    if (kXmlBucketSpecs[i].type == type) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

bool compareBrushNamesAsc(const Brushes::IBrush *a,
                          const Brushes::IBrush *b) noexcept {
  if (!a || !b) {
    return a < b;
  }
  const std::string_view na = a->getName();
  const std::string_view nb = b->getName();
  const size_t minLen = std::min(na.size(), nb.size());
  for (size_t i = 0; i < minLen; ++i) {
    const char ca = Utils::toLowerAsciiChar(na[i]);
    const char cb = Utils::toLowerAsciiChar(nb[i]);
    if (ca != cb) {
      return ca < cb;
    }
  }
  if (na.size() != nb.size()) {
    return na.size() < nb.size();
  }
  return na < nb;
}

} // namespace

bool isXmlCatalogBrushType(Brushes::BrushType type) noexcept {
  return bucketIndexForType(type) >= 0;
}

bool isUsableXmlBrush(const Brushes::IBrush *brush) noexcept {
  if (!brush) {
    return false;
  }
  const Brushes::BrushType type = brush->getType();
  if (!isXmlCatalogBrushType(type)) {
    return false;
  }

  switch (type) {
  case Brushes::BrushType::Creature:
    return !brush->getName().empty();
  case Brushes::BrushType::Ground: {
    const auto *gb = dynamic_cast<const Brushes::GroundBrush *>(brush);
    return gb != nullptr &&
           (!gb->getGroundItems().empty() || !gb->getBorderRules().empty() ||
            gb->hasOptionalBorderRule() || gb->getLookId() != 0);
  }
  case Brushes::BrushType::Doodad: {
    const auto *db = dynamic_cast<const Brushes::DoodadBrush *>(brush);
    return db != nullptr && db->getAlternativeCount() > 0;
  }
  case Brushes::BrushType::Wall:
  case Brushes::BrushType::WallDecoration:
  case Brushes::BrushType::Table:
  case Brushes::BrushType::Carpet: {
    if (brush->getPreviewItemId() != 0 || brush->getLookId() != 0) {
      return true;
    }
    std::vector<uint16_t> owned;
    brush->collectOwnedItemIds(owned);
    return !owned.empty();
  }
  default:
    return false;
  }
}

AllBrushesCatalog buildAllBrushesCatalog(
    const Brushes::BrushRegistry *registry,
    const std::unordered_set<const Brushes::IBrush *> *assignedBrushes,
    bool unassignedOnly) {
  AllBrushesCatalog catalog;
  if (!registry) {
    return catalog;
  }

  std::array<std::vector<Brushes::IBrush *>, kXmlBucketSpecs.size()> grouped{};
  const auto named = registry->getNamedBrushes();
  for (Brushes::IBrush *brush : named) {
    if (!isUsableXmlBrush(brush)) {
      continue;
    }
    const int idx = bucketIndexForType(brush->getType());
    if (idx >= 0) {
      grouped[static_cast<size_t>(idx)].push_back(brush);
    }
  }

  catalog.buckets.reserve(kXmlBucketSpecs.size());
  for (size_t i = 0; i < kXmlBucketSpecs.size(); ++i) {
    auto &brushes = grouped[i];
    if (brushes.empty()) {
      continue;
    }
    std::sort(brushes.begin(), brushes.end(), compareBrushNamesAsc);

    AllBrushesBucket bucket;
    bucket.type = kXmlBucketSpecs[i].type;
    bucket.displayName = kXmlBucketSpecs[i].displayName;
    bucket.tileset = std::make_unique<Domain::Tileset::Tileset>(bucket.displayName);
    bucket.totalCount = brushes.size();

    for (Brushes::IBrush *brush : brushes) {
      const bool isAssigned =
          assignedBrushes != nullptr && assignedBrushes->contains(brush);
      if (!isAssigned) {
        ++bucket.unassignedCount;
      }
      if (!unassignedOnly || !isAssigned) {
        bucket.tileset->addBrush(brush);
        catalog.crossEntries.push_back(PaletteCrossBrushEntry{
            .brush = brush,
            .paletteName = "All brushes",
            .tilesetName = bucket.displayName,
        });
      }
    }
    bucket.tileset->clearDirty();

    catalog.totalBrushes += bucket.totalCount;
    catalog.totalUnassigned += bucket.unassignedCount;
    catalog.buckets.push_back(std::move(bucket));
  }

  return catalog;
}

} // namespace MapEditor::UI
