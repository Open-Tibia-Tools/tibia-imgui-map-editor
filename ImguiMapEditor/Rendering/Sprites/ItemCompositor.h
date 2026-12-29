#pragma once
#include "Domain/ItemType.h"
#include "Rendering/Core/Texture.h"
#include <memory>

namespace MapEditor {

namespace IO {
class ISpriteSource;
class SprReader;
} // namespace IO

namespace Rendering {
class GpuDevice;
} // namespace Rendering

namespace Services {

class UiSpriteFactory;

/**
 * Thin facade over UiSpriteFactory for backward compatibility.
 * Shares the factory's 64 MiB CPU frame LRU and bounded GPU texture LRU.
 */
class ItemCompositor {
public:
  explicit ItemCompositor(std::shared_ptr<IO::ISpriteSource> sprite_source);
  explicit ItemCompositor(std::shared_ptr<IO::SprReader> spr_reader);
  ~ItemCompositor();

  ItemCompositor(const ItemCompositor &) = delete;
  ItemCompositor &operator=(const ItemCompositor &) = delete;

  void setUiSpriteFactory(UiSpriteFactory *factory) { factory_ = factory; }
  void setGpuDevice(Rendering::GpuDevice *device);

  Rendering::Texture *getCompositedItemTexture(const Domain::ItemType *type);
  void clearCache();
  size_t getCacheSize() const;

private:
  UiSpriteFactory *factory_ = nullptr;
  std::unique_ptr<UiSpriteFactory> owned_factory_;
};

} // namespace Services
} // namespace MapEditor
