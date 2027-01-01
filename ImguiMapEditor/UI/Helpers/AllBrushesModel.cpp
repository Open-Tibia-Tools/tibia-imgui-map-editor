#include "UI/Helpers/AllBrushesModel.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Helpers/BrushCatalogHelpers.h"

#include <algorithm>
#include <array>
#include <utility>

namespace MapEditor::UI {

bool isXmlCatalogBrushType(Brushes::BrushType type) noexcept {
  return Brushes::Helpers::isXmlCatalogBrushType(type);
}

bool isUsableXmlBrush(const Brushes::IBrush *brush) noexcept {
  return Brushes::Helpers::isUsableXmlBrush(brush);
}

AllBrushesCatalog buildAllBrushesCatalog(
    const Brushes::BrushRegistry *registry,
    const std::unordered_set<const Brushes::IBrush *> *assignedBrushes,
    bool unassignedOnly) {
  AllBrushesCatalog catalog;
  if (!registry) {
    return catalog;
  }

  constexpr auto &kSpecs = Brushes::Helpers::kXmlCatalogBucketSpecs;
  std::array<std::vector<const Brushes::IBrush *>, kSpecs.size()> grouped{};
  const auto named = registry->getNamedBrushes();
  for (const Brushes::IBrush *brush : named) {
    if (!isUsableXmlBrush(brush)) {
      continue;
    }
    const int idx = Brushes::Helpers::xmlCatalogBucketIndex(brush);
    if (idx >= 0) {
      grouped[static_cast<size_t>(idx)].push_back(brush);
    }
  }

  catalog.buckets.reserve(kSpecs.size());
  for (size_t i = 0; i < kSpecs.size(); ++i) {
    auto &brushes = grouped[i];
    if (brushes.empty()) {
      continue;
    }
    if (kSpecs[i].type == Brushes::BrushType::Border) {
      std::sort(brushes.begin(), brushes.end(),
                Brushes::Helpers::compareBorderBrushesByIdAsc);
    } else {
      std::sort(brushes.begin(), brushes.end(),
                Brushes::Helpers::compareBrushNamesAsc);
    }

    AllBrushesBucket bucket;
    bucket.type = kSpecs[i].type;
    bucket.displayName = kSpecs[i].display_name;
    bucket.tileset =
        std::make_unique<Domain::Tileset::Tileset>(bucket.displayName);
    bucket.totalCount = brushes.size();

    for (const Brushes::IBrush *brush : brushes) {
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
