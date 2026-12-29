#include "ItemCompositor.h"
#include "IO/ISpriteSource.h"
#include "IO/SprReader.h"
#include "Rendering/Core/GpuDevice.h"
#include "Rendering/Sprites/UiSpriteFactory.h"

namespace MapEditor::Services {

ItemCompositor::ItemCompositor(std::shared_ptr<IO::ISpriteSource> sprite_source)
    : owned_factory_(
          std::make_unique<UiSpriteFactory>(std::move(sprite_source))) {}

ItemCompositor::ItemCompositor(std::shared_ptr<IO::SprReader> spr_reader)
    : ItemCompositor(
          std::static_pointer_cast<IO::ISpriteSource>(std::move(spr_reader))) {}

ItemCompositor::~ItemCompositor() = default;

void ItemCompositor::setGpuDevice(Rendering::GpuDevice *device) {
  if (owned_factory_) {
    owned_factory_->setGpuDevice(device);
  }
}

Rendering::Texture *
ItemCompositor::getCompositedItemTexture(const Domain::ItemType *type) {
  UiSpriteFactory *target = factory_ ? factory_ : owned_factory_.get();
  return target ? target->getItemTexture(type, std::nullopt, 0) : nullptr;
}

void ItemCompositor::clearCache() {
  if (factory_) {
    factory_->clearCache();
  }
  if (owned_factory_) {
    owned_factory_->clearCache();
  }
}

size_t ItemCompositor::getCacheSize() const {
  const UiSpriteFactory *target = factory_ ? factory_ : owned_factory_.get();
  return target ? target->textureCacheSize() : 0u;
}

} // namespace MapEditor::Services
