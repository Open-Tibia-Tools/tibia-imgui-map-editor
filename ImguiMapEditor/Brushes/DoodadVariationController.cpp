#include "DoodadVariationController.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/DoodadBrush.h"
#include "Services/BrushSettingsService.h"
#include "Services/Preview/DoodadBrushPreviewProvider.h"
#include "Services/Preview/PreviewService.h"
#include <algorithm>
#include <random>

namespace MapEditor::Brushes {

namespace {

uint32_t rollFreshNonce(std::mt19937 &rng, uint32_t previousNonce) {
  uint32_t next = rng();
  if (next == previousNonce) {
    next = previousNonce ^ 0x9E3779B9u;
    if (next == 0) {
      next = 1337u;
    }
  }
  return next;
}

bool isDoodadScatterMode(const DoodadBrush &brush,
                         const Services::BrushSettingsService *settings) {
  return !brush.isOneSize() && settings &&
         settings->getBrushOffsets().size() > 1;
}

void syncDoodadProviderSeed(Services::Preview::PreviewService *previewService,
                            const DoodadBrush *brush,
                            const DoodadSeedEntry &entry) {
  if (!previewService || !brush) {
    return;
  }
  if (auto *provider =
          dynamic_cast<Services::Preview::DoodadBrushPreviewProvider *>(
              previewService->getProvider())) {
    provider->setSeedState(entry.nonce, entry.variation);
  } else {
    previewService->invalidate();
  }
}

void invalidatePreview(Services::Preview::PreviewService *previewService) {
  if (previewService) {
    previewService->invalidate();
  }
}

} // namespace

DoodadSeedHistory &
DoodadVariationController::seedHistoryFor(const DoodadBrush *brush) {
  return seedHistories_[brush];
}

void DoodadVariationController::onBrushSelected(IBrush *brush) {
  if (!brush) {
    return;
  }
  variation_ = static_cast<int>(brush->getVariation());
  if (brush->supportsUnboundedVariation()) {
    variation_ = std::max(0, variation_);
  } else {
    const auto maxVar = static_cast<int>(brush->getMaxVariation());
    if (variation_ < 0 || variation_ >= maxVar) {
      variation_ = 0;
    }
  }
  brush->setVariation(static_cast<size_t>(variation_));
}

void DoodadVariationController::onBrushDestroyed(const IBrush *brush) {
  if (brush && brush->getType() == BrushType::Doodad) {
    seedHistories_.erase(static_cast<const DoodadBrush *>(brush));
  }
}

void DoodadVariationController::syncPreviewProvider(
    IBrush *selectedBrush, Services::Preview::IPreviewProvider *provider) {
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(selectedBrush);
  if (!doodadBrush) {
    return;
  }
  auto &hist = seedHistoryFor(doodadBrush);
  const size_t currentVar = static_cast<size_t>(std::max(0, variation_));
  hist.ensureInitialized(1337u, currentVar);
  if (hist.current().variation != currentVar) {
    hist.push({.nonce = hist.current().nonce, .variation = currentVar});
  }
  if (auto *doodadProvider =
          dynamic_cast<Services::Preview::DoodadBrushPreviewProvider *>(
              provider)) {
    doodadProvider->setSeedState(hist.current().nonce, currentVar);
  }
}

void DoodadVariationController::rerollDoodadPreview(
    IBrush *activeBrush, BrushRegistry *registry,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService) {
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(activeBrush);
  if (!doodadBrush) {
    return;
  }
  auto &hist = seedHistoryFor(doodadBrush);
  hist.ensureInitialized(1337u, static_cast<size_t>(std::max(0, variation_)));

  std::mt19937 fallbackRng{std::random_device{}()};
  std::mt19937 &rng = registry ? registry->getRng() : fallbackRng;

  size_t nextVar = hist.current().variation;
  if (!isDoodadScatterMode(*doodadBrush, settings)) {
    if (const auto weighted = doodadBrush->selectWeightedVariantIndex(rng)) {
      nextVar = *weighted;
    }
  }
  const DoodadSeedEntry entry{
      .nonce = rollFreshNonce(rng, hist.current().nonce), .variation = nextVar};
  hist.push(entry);
  variation_ = static_cast<int>(nextVar);
  doodadBrush->setVariation(nextVar);
  syncDoodadProviderSeed(previewService, doodadBrush, entry);
}

void DoodadVariationController::cycleDoodadBrushVariation(
    DoodadBrush *doodadBrush, int delta, BrushRegistry *registry,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService) {
  auto &hist = seedHistoryFor(doodadBrush);
  hist.ensureInitialized(1337u, static_cast<size_t>(std::max(0, variation_)));
  DoodadSeedEntry nextEntry = hist.current();

  if (isDoodadScatterMode(*doodadBrush, settings)) {
    if (delta < 0) {
      if (hist.canStepBack()) {
        nextEntry = hist.stepBack();
      }
    } else if (hist.canStepForward()) {
      nextEntry = hist.stepForward();
    } else {
      std::mt19937 fallbackRng{std::random_device{}()};
      std::mt19937 &rng = registry ? registry->getRng() : fallbackRng;
      nextEntry = {.nonce = rollFreshNonce(rng, hist.current().nonce),
                   .variation = hist.current().variation};
      hist.push(nextEntry);
    }
  } else {
    const size_t total = doodadBrush->getTotalVariants();
    if (delta < 0) {
      if (hist.canStepBack()) {
        nextEntry = hist.stepBack();
      } else if (total > 0) {
        const size_t nextVar =
            (hist.current().variation % total + total - 1) % total;
        nextEntry = {.nonce = hist.current().nonce, .variation = nextVar};
        hist.prepend(nextEntry);
      }
    } else if (hist.canStepForward()) {
      nextEntry = hist.stepForward();
    } else {
      const size_t nextVar = total > 0 ? ((hist.current().variation + 1) % total)
                                       : (hist.current().variation + 1);
      nextEntry = {.nonce = hist.current().nonce, .variation = nextVar};
      hist.push(nextEntry);
    }
  }

  variation_ = static_cast<int>(nextEntry.variation);
  doodadBrush->setVariation(nextEntry.variation);
  syncDoodadProviderSeed(previewService, doodadBrush, nextEntry);
}

void DoodadVariationController::cycleDoodadVariantInPlace(
    IBrush *activeBrush, int delta,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService) {
  auto *doodadBrush = dynamic_cast<DoodadBrush *>(activeBrush);
  if (!doodadBrush || delta == 0) {
    return;
  }
  auto &hist = seedHistoryFor(doodadBrush);
  hist.ensureInitialized(1337u, static_cast<size_t>(std::max(0, variation_)));
  const bool isScatter = isDoodadScatterMode(*doodadBrush, settings);
  const size_t count = isScatter ? doodadBrush->getScatterVariantCount()
                                 : doodadBrush->getTotalVariants();
  if (count <= 1) {
    return;
  }
  const size_t cur = hist.current().variation % count;
  const int step = delta % static_cast<int>(count);
  const size_t offset =
      static_cast<size_t>(step >= 0 ? step : static_cast<int>(count) + step);
  const size_t nextVar = (cur + offset) % count;
  hist.setCurrentVariation(nextVar);
  variation_ = static_cast<int>(nextVar);
  doodadBrush->setVariation(nextVar);
  syncDoodadProviderSeed(previewService, doodadBrush, hist.current());
}

void DoodadVariationController::cycleBrushVariation(
    IBrush *activeBrush, int delta, BrushRegistry *registry,
    const Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService) {
  if (!activeBrush || delta == 0) {
    return;
  }
  if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(activeBrush)) {
    cycleDoodadBrushVariation(doodadBrush, delta, registry, settings,
                              previewService);
    return;
  }
  if (activeBrush->supportsUnboundedVariation()) {
    variation_ = std::max(0, variation_ + delta);
    activeBrush->setVariation(static_cast<size_t>(variation_));
    invalidatePreview(previewService);
    return;
  }
  const auto maxVariation = static_cast<int>(activeBrush->getMaxVariation());
  if (maxVariation == 0) {
    variation_ = 0;
    return;
  }
  variation_ += delta;
  while (variation_ < 0) {
    variation_ += maxVariation;
  }
  while (variation_ >= maxVariation) {
    variation_ -= maxVariation;
  }
  activeBrush->setVariation(static_cast<size_t>(variation_));
  invalidatePreview(previewService);
}

void DoodadVariationController::setBrushVariation(
    IBrush *activeBrush, int variation,
    Services::Preview::PreviewService *previewService) {
  variation_ = std::max(0, variation);
  if (activeBrush) {
    activeBrush->setVariation(static_cast<size_t>(variation_));
    if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(activeBrush)) {
      auto &hist = seedHistoryFor(doodadBrush);
      const size_t currentVar = static_cast<size_t>(variation_);
      hist.ensureInitialized(1337u, currentVar);
      if (hist.current().variation != currentVar) {
        hist.push({.nonce = hist.current().nonce, .variation = currentVar});
      }
      if (previewService) {
        if (auto *doodadProvider =
                dynamic_cast<Services::Preview::DoodadBrushPreviewProvider *>(
                    previewService->getProvider())) {
          doodadProvider->setSeedState(hist.current().nonce, currentVar);
          return;
        }
      }
    }
  }
  invalidatePreview(previewService);
}

void DoodadVariationController::setBrushThickness(
    IBrush *activeBrush, float thickness,
    Services::BrushSettingsService *settings,
    Services::Preview::PreviewService *previewService) {
  const float clamped = std::clamp(thickness, 0.0f, 1.0f);
  if (settings) {
    settings->setUseCustomThickness(true);
    settings->setCustomThicknessMod(clamped);
    invalidatePreview(previewService);
    return;
  }
  if (auto *doodadBrush = dynamic_cast<DoodadBrush *>(activeBrush)) {
    doodadBrush->setThickness(clamped);
    invalidatePreview(previewService);
  }
}

float DoodadVariationController::getBrushThickness(
    const IBrush *activeBrush,
    const Services::BrushSettingsService *settings) const {
  if (settings && settings->getUseCustomThickness()) {
    return settings->getCustomThicknessMod();
  }
  if (const auto *doodadBrush =
          dynamic_cast<const DoodadBrush *>(activeBrush)) {
    return doodadBrush->getThickness();
  }
  return 1.0f;
}

void DoodadVariationController::adjustBrushSize(
    const IBrush *activeBrush, int delta,
    Services::BrushSettingsService *settings) const {
  if (delta == 0 || !settings) {
    return;
  }
  if (activeBrush && (activeBrush->getType() == BrushType::Creature ||
                      activeBrush->getType() == BrushType::Spawn)) {
    const int newSpawnSize = std::clamp(
        settings->getDefaultSpawnRadius() + delta,
        Services::BrushSettingsService::MIN_SPAWN_RADIUS,
        Services::BrushSettingsService::MAX_SPAWN_RADIUS);
    settings->setDefaultSpawnRadius(newSpawnSize);
    return;
  }
  settings->adjustSize(delta);
}

void DoodadVariationController::stepBrushSize(
    const IBrush *activeBrush, int delta,
    Services::BrushSettingsService *settings) const {
  if (delta == 0 || !settings) {
    return;
  }
  if (activeBrush && (activeBrush->getType() == BrushType::Creature ||
                      activeBrush->getType() == BrushType::Spawn)) {
    adjustBrushSize(activeBrush, delta, settings);
    return;
  }
  if (settings->isExactBrushSize()) {
    settings->adjustSize(delta);
  } else if (delta > 0) {
    settings->increaseSize();
  } else {
    settings->decreaseSize();
  }
}

void DoodadVariationController::toggleAutoBorder(
    Services::BrushSettingsService *settings) const {
  if (settings) {
    settings->toggleAutoBorder();
  }
}

} // namespace MapEditor::Brushes
