#include "UI/Helpers/AllBrushesModel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Core/BrushCast.h"
#include "Brushes/Types/BorderBrush.h"
#include "Brushes/Types/CreatureBrush.h"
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
  bool creatureNpcOnly = false;
};

constexpr std::array<BucketSpec, 9> kXmlBucketSpecs{{
    {Brushes::BrushType::Ground, "Ground", false},
    {Brushes::BrushType::Wall, "Wall", false},
    {Brushes::BrushType::WallDecoration, "Wall Decoration", false},
    {Brushes::BrushType::Doodad, "Doodad", false},
    {Brushes::BrushType::Table, "Table", false},
    {Brushes::BrushType::Carpet, "Carpet", false},
    {Brushes::BrushType::Border, "Borders", false},
    {Brushes::BrushType::Creature, "Monsters", false},
    {Brushes::BrushType::Creature, "NPCs", true},
}};

int bucketIndexForType(Brushes::BrushType type) noexcept {
  for (size_t i = 0; i < kXmlBucketSpecs.size(); ++i) {
    if (kXmlBucketSpecs[i].type == type) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

int bucketIndexForBrush(const Brushes::IBrush *brush) noexcept {
  if (!brush) {
    return -1;
  }
  const Brushes::BrushType type = brush->getType();
  if (type == Brushes::BrushType::Creature) {
    const auto *cb = Brushes::asBrush<Brushes::CreatureBrush>(brush);
    const bool isNpc = (cb != nullptr && cb->isNpc());
    for (size_t i = 0; i < kXmlBucketSpecs.size(); ++i) {
      if (kXmlBucketSpecs[i].type == Brushes::BrushType::Creature &&
          kXmlBucketSpecs[i].creatureNpcOnly == isNpc) {
        return static_cast<int>(i);
      }
    }
    return -1;
  }
  return bucketIndexForType(type);
}

bool compareBrushNamesAsc(const Brushes::IBrush *a,
                          const Brushes::IBrush *b) noexcept {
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

bool compareBorderBrushesByIdAsc(const Brushes::IBrush *a,
                                 const Brushes::IBrush *b) noexcept {
  const auto *ba = Brushes::asBrush<Brushes::BorderBrush>(a);
  const auto *bb = Brushes::asBrush<Brushes::BorderBrush>(b);
  if (ba && bb && ba->getBorderId() != bb->getBorderId()) {
    return ba->getBorderId() < bb->getBorderId();
  }
  return compareBrushNamesAsc(a, b);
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
    const auto *gb = Brushes::asBrush<Brushes::GroundBrush>(brush);
    return gb != nullptr &&
           (!gb->getGroundItems().empty() || !gb->getBorderRules().empty() ||
            gb->hasOptionalBorderRule() || gb->getLookId() != 0);
  }
  case Brushes::BrushType::Doodad: {
    const auto *db = Brushes::asBrush<Brushes::DoodadBrush>(brush);
    return db != nullptr && db->getAlternativeCount() > 0;
  }
  case Brushes::BrushType::Wall:
  case Brushes::BrushType::WallDecoration:
  case Brushes::BrushType::Table:
  case Brushes::BrushType::Carpet:
  case Brushes::BrushType::Border: {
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
    const int idx = bucketIndexForBrush(brush);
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
    if (kXmlBucketSpecs[i].type == Brushes::BrushType::Border) {
      std::sort(brushes.begin(), brushes.end(), compareBorderBrushesByIdAsc);
    } else {
      std::sort(brushes.begin(), brushes.end(), compareBrushNamesAsc);
    }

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
        if (const Core::BrushId brushId = registry->getBrushId(brush);
            brushId != Core::InvalidBrushId) {
          bucket.tileset->addBrushId(brushId);
        }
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
