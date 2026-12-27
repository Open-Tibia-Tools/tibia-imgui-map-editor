#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>

namespace MapEditor {
namespace Domain {
class ClientVersion;
struct Position;
}
namespace Rendering {
class MapRenderer;
class RenderState;
class TeleportPreviewRenderer;
} // namespace Rendering
namespace Services {
class ClientDataService;
class SpriteManager;
class TechnicalItemRegistry;
} // namespace Services
} // namespace MapEditor

namespace MapEditor::Rendering {

/**
 * Manages the lifecycle of MapRenderer.
 * Provides clean ownership semantics and integrates with sprite loading.
 */
class RenderingManager {
public:
  RenderingManager();
  ~RenderingManager();

  RenderingManager(const RenderingManager &) = delete;
  RenderingManager &operator=(const RenderingManager &) = delete;

  /**
   * Factory method to create a MapRenderer.
   * Ensures rendering components are created in the rendering layer.
   * @param client_data Service providing item type and sprite data
   * @param sprite_manager Manages sprite loading and caching
   * @return Unique pointer to initialized MapRenderer
   */
  std::unique_ptr<MapRenderer>
  createRenderer(Services::ClientDataService *client_data,
                 Services::SpriteManager *sprite_manager);

  /**
   * Take ownership of a newly created renderer.
   * Optionally wire sprite-loaded callback to invalidate cache.
   */
  void setRenderer(std::unique_ptr<MapRenderer> renderer,
                   Services::SpriteManager *sprite_manager = nullptr);

  void setTechnicalItemRegistry(
      const Services::TechnicalItemRegistry *tech_items);
  void setClientVersion(const Domain::ClientVersion *client) noexcept;
  [[nodiscard]] const Domain::ClientVersion *getClientVersion() const noexcept {
    return client_version_;
  }
  void setCurrentHouseId(uint32_t house_id);
  void setShaderDirectory(std::filesystem::path shader_directory);

  /**
   * Get non-owning pointer to renderer. May be null.
   */
  MapRenderer *getRenderer() const { return renderer_.get(); }

  /**
   * Lazily create or retrieve the shared TeleportPreviewRenderer bound to the
   * current MapRenderer. Returns nullptr if MapRenderer or its services are unset.
   */
  [[nodiscard]] TeleportPreviewRenderer *getOrCreateTeleportPreview();

  /**
   * Check if renderer is available.
   */
  bool hasRenderer() const { return renderer_ != nullptr; }

  /**
   * Invalidate all cached chunks (e.g., on sprite reload).
   */
  void invalidateCache();

  /**
   * Release renderer and clear resources.
   * Called during version switch or shutdown.
   */
  void release();

  // === Session Render State Management ===
  using SessionID = uint64_t;

  RenderState *createRenderState(SessionID session_id,
                                 Services::ClientDataService *client_data);
  void destroyRenderState(SessionID session_id);
  RenderState *getRenderState(SessionID session_id) const;
  void invalidateTiles(SessionID session_id,
                       std::span<const Domain::Position> positions);

private:
  std::unique_ptr<MapRenderer> renderer_;
  std::unique_ptr<TeleportPreviewRenderer> teleport_preview_;
  const Services::TechnicalItemRegistry *technical_items_ = nullptr;
  const Domain::ClientVersion *client_version_ = nullptr;
  uint32_t current_house_id_ = 0;
  std::filesystem::path shader_directory_;

  // Render states for all active sessions, keyed by SessionID
  std::unordered_map<SessionID, std::unique_ptr<RenderState>> session_states_;
};

} // namespace MapEditor::Rendering
