#pragma once
#include "Rendering/Utils/SpriteEmitter.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Tile/TileColor.h"
#include "Domain/Creature.h"
#include "Domain/Outfit.h"
#include "Services/ViewSettings.h"
#include "Services/ClientDataService.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Core/Config.h"
#include <vector>
#include <cstdint>

namespace MapEditor {

namespace Rendering {

class ItemRenderer;
class ISelectionDataProvider;

/**
 * Handles creature sprite rendering via GPU batch.
 * 
 * Renders creatures as part of the tile pipeline for proper Z-ordering
 * and lighting integration.
 */
class CreatureRenderer {
public:
    static constexpr float TILE_SIZE = 32.0f;
    
    CreatureRenderer(SpriteEmitter& emitter,
                     Services::SpriteManager& sprites,
                     const Services::ClientDataService* client_data,
                     ItemRenderer* item_renderer = nullptr);
    
    /**
     * Queue a creature for GPU batch rendering.
     */
    void queue(const Domain::Creature* creature,
               float screen_x, float screen_y, float size,
               int tile_x, int tile_y, int tile_z,
               const AnimationTicks& anim_ticks,
               const TileColor& ground_color,
               float alpha,
               uint8_t direction,
               bool animate_creatures,
               float elevation_offset,
               std::vector<uint32_t>& missing_sprites,
               const ISelectionDataProvider* selection_provider = nullptr);

    /**
     * Queue an arbitrary outfit using an already resolved animation frame.
     */
    void queueOutfit(const Domain::Outfit& outfit, uint8_t direction,
                     const ResolvedCreatureFrame& frame,
                     float screen_x, float screen_y, float size,
                     const TileColor& color, float alpha,
                     float elevation_offset,
                     const AnimationTicks& anim_ticks,
                     bool is_walking, int client_version,
                     int64_t step_duration_ms, int64_t walk_elapsed_ms,
                     std::vector<uint32_t>& missing_sprites,
                     bool snap_coords = true);

    /**
     * Queue a standing outfit (and optional mount) using CreatureAnimation::resolveStandingFrame.
     * Silently skips if outfit data is missing (no invalid-creature placeholder).
     */
    void queueStandingOutfit(const Domain::Outfit& outfit, uint8_t direction,
                             float screen_x, float screen_y, float size,
                             const TileColor& color, float alpha,
                             float elevation_offset,
                             const AnimationTicks& anim_ticks,
                             bool animate_outfit,
                             std::vector<uint32_t>& missing_sprites,
                             bool snap_coords = true);

private:
    void queueResolvedOutfit(const Domain::Outfit& outfit,
                             const IO::ClientItem* outfit_data,
                             const ResolvedCreatureFrame& frame,
                             uint8_t direction, float shifted_x,
                             float shifted_y, float size,
                             const TileColor& color, float alpha,
                             const AnimationTicks& anim_ticks,
                             bool animate_creatures, bool is_walking,
                             int client_version, int64_t step_duration_ms,
                             int64_t walk_elapsed_ms, bool is_ingame_player,
                             std::vector<uint32_t>& missing_sprites,
                             bool snap_coords = true);

    void emitOutfitGrid(const IO::ClientItem *outfit_data,
                        const std::vector<uint32_t> *sprites,
                        bool use_walking_group, int dir, int frame,
                        int anim_frame_count, int z_pattern,
                        int pattern_y_count, uint16_t addons, uint8_t head,
                        uint8_t body, uint8_t legs, uint8_t feet,
                        float screen_x, float screen_y, float size,
                        const TileColor &color, float alpha,
                        std::vector<uint32_t> &missing_sprites,
                        bool snap_coords = true);

    void drawMount(const Domain::Outfit &outfit,
                   const IO::ClientItem *mount_data, int dir,
                   bool animate_creatures, bool is_ingame_player,
                   float screen_x, float screen_y, float size,
                   const TileColor &color, float alpha,
                   const AnimationTicks &anim_ticks,
                   std::vector<uint32_t> &missing_sprites,
                   bool is_walking = false, int client_version = 0,
                   int64_t step_duration_ms = 0, int64_t walk_elapsed_ms = 0,
                   bool snap_coords = true);
    void emitPlaceholder(float screen_x, float screen_y, float size, float alpha);

    SpriteEmitter& emitter_;
    Services::SpriteManager& sprite_manager_;
    const Services::ClientDataService* client_data_;
    ItemRenderer* item_renderer_ = nullptr;
};

} // namespace Rendering
} // namespace MapEditor
