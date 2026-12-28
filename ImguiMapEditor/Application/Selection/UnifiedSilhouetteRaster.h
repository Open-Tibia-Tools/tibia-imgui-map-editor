#pragma once

#include "Application/Selection/SilhouetteTypes.h"
#include "Application/Selection/UnifiedSilhouetteMask.h"
#include "Rendering/Sprites/SpriteAlphaMaskCache.h"
#include "Rendering/Tile/SpriteGeometry.h"
#include <cstdint>
#include <span>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushRegistry;
}

namespace Domain {
class Item;
class ItemDefinition;
using ItemType = ItemDefinition;
class Tile;
namespace Selection {
struct EntityId;
}
} // namespace Domain

namespace Services {
class ClientDataService;
}

namespace AppLogic::SilhouetteRaster {

struct TargetBlockGrid {
  int block_w = 0;
  int block_h = 0;
  std::vector<uint8_t> blocks;

  void reset(int full_w, int full_h);
  void markRect(int cx0, int cy0, int cx1, int cy1);
  [[nodiscard]] bool hasAnyTargetInRect(int cx0, int cy0, int cx1,
                                        int cy1) const noexcept;
};

struct RasterViewCache {
  uint32_t last_sid = 0;
  Rendering::SpriteAlphaMaskCache::MaskView last_view{};

  [[nodiscard]] Rendering::SpriteAlphaMaskCache::MaskView
  get(const Rendering::SpriteAlphaMaskCache &cache, uint32_t sid) noexcept;
};

[[nodiscard]] bool isSimpleUnit32Ground(
    const Domain::ItemType *type,
    const Rendering::SpriteDimensionsResolver &dims) noexcept;

[[nodiscard]] bool tryResolveSimpleGroundSprite(
    const Domain::Tile &tile, const Services::ClientDataService *client_data,
    const Rendering::SpriteDimensionsResolver &dims,
    const Domain::ItemType *&out_type, uint32_t &out_sprite_id);

[[nodiscard]] SilhouetteMaskRole
classifyGroundRole(const Domain::Selection::EntityId &id,
                   const Domain::ItemType *type, const Domain::Item *item,
                   const Brushes::BrushRegistry *registry);

void rasterizeSolidRect(int ox, int oy, int pw, int ph, int min_x, int min_y,
                        int mask_w, int mask_h, int step,
                        std::vector<uint8_t> &mask, TargetBlockGrid &grid,
                        uint8_t value, int &t_min_x, int &t_min_y, int &t_max_x,
                        int &t_max_y, const RasterPixelMeta &meta = {});

void rasterizeOpaquePart(int pl, int pt, int vw, int vh, int min_x, int min_y,
                         int mask_w, int mask_h, int step, int sel_radius,
                         bool is_sel, uint8_t val, std::vector<uint8_t> &mask,
                         TargetBlockGrid &grid, int &t_min_x, int &t_min_y,
                         int &t_max_x, int &t_max_y,
                         const RasterPixelMeta &meta = {});

void rasterizePartsRole(std::span<const Rendering::SpritePartRect> parts,
                        const Rendering::SpriteAlphaMaskCache &cache,
                        RasterViewCache &view_cache, int min_x, int min_y,
                        int mask_w, int mask_h, int step,
                        std::vector<uint8_t> &mask, TargetBlockGrid &grid,
                        SilhouetteMaskRole role, int &t_min_x, int &t_min_y,
                        int &t_max_x, int &t_max_y, bool &had_missing_masks,
                        const RasterPixelMeta &meta = {});

void extractContourSegmentsFromPackedMask(
    const UnifiedMaskData &mask, std::vector<ContourSegment> &out_segments,
    UnifiedSilhouetteScratch *scratch = nullptr);

void buildPackedAndSegments(const std::vector<uint8_t> &mask, int full_w,
                            int full_h, int out_x0, int out_y0, int out_w,
                            int out_h, int out_min_x, int out_min_y, int step,
                            bool extract_cpu_segments, bool build_hatch,
                            int hatch_period_px, UnifiedSilhouetteResult &out,
                            UnifiedSilhouetteScratch *scratch = nullptr,
                            const uint8_t *group_ids = nullptr,
                            std::vector<uint8_t> *out_packed_groups = nullptr);

} // namespace AppLogic::SilhouetteRaster
} // namespace MapEditor
