#include "Presentation/Overlays/DoorIndicatorOverlay.h"

#include "Brushes/BrushRegistry.h"
#include "Brushes/Enums/BrushEnums.h"
#include "Brushes/Types/WallBrush.h"
#include "Core/BrushId.h"
#include "Core/Config.h"
#include "Domain/Chunk.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Tile.h"
#include "Services/ClientDataService.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cmath>

namespace MapEditor::Rendering {
namespace {

constexpr float kMinZoomForDoorIndicators = 0.35f;
constexpr size_t kMaxCachedDoorChunks = 512u;

[[nodiscard]] inline uint64_t packChunkKey(int32_t cx, int32_t cy,
                                           int16_t floor) noexcept {
  return (static_cast<uint64_t>(static_cast<uint16_t>(floor)) << 48) |
         (static_cast<uint64_t>(static_cast<uint32_t>(cx) & 0xFFFFFFu) << 24) |
         static_cast<uint64_t>(static_cast<uint32_t>(cy) & 0xFFFFFFu);
}

bool isRealDoorType(Brushes::DoorType type) noexcept {
  return type == Brushes::DoorType::Normal ||
         type == Brushes::DoorType::NormalAlt ||
         type == Brushes::DoorType::Locked ||
         type == Brushes::DoorType::Quest || type == Brushes::DoorType::Magic;
}

uint8_t anchorForAlignment(std::optional<Brushes::WallAlign> align) noexcept {
  if (!align.has_value()) {
    return 0u;
  }
  switch (*align) {
  case Brushes::WallAlign::Horizontal:
  case Brushes::WallAlign::SouthT:
  case Brushes::WallAlign::NorthT:
    return 1u;
  case Brushes::WallAlign::Vertical:
  case Brushes::WallAlign::WestT:
  case Brushes::WallAlign::EastT:
    return 2u;
  default:
    return 0u;
  }
}

void drawIconWithOutline(ImDrawList *draw_list, ImFont *font, float font_size,
                         ImVec2 center, ImU32 color, const char *glyph) {
  const ImVec2 sz = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, glyph);
  const ImVec2 pos(std::round(center.x - sz.x * 0.5f),
                   std::round(center.y - sz.y * 0.5f));
  const ImU32 outline = IM_COL32(0, 0, 0, 220);
  draw_list->AddText(font, font_size, ImVec2(pos.x - 1.0f, pos.y), outline, glyph);
  draw_list->AddText(font, font_size, ImVec2(pos.x + 1.0f, pos.y), outline, glyph);
  draw_list->AddText(font, font_size, ImVec2(pos.x, pos.y - 1.0f), outline, glyph);
  draw_list->AddText(font, font_size, ImVec2(pos.x, pos.y + 1.0f), outline, glyph);
  draw_list->AddText(font, font_size, pos, color, glyph);
}

} // namespace

void DoorIndicatorOverlay::clearCache() noexcept {
  cached_map_ = nullptr;
  cached_floor_ = -1;
  cached_client_data_ = nullptr;
  cached_brush_registry_ = nullptr;
  cached_registry_epoch_ = 0;
  chunk_buffer_.clear();
  chunk_doors_.clear();
}

void DoorIndicatorOverlay::rebuildChunkCache(
    const Domain::Chunk &chunk, CachedChunkDoors &entry,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brush_registry) {
  entry.doors.clear();
  entry.content_version = chunk.getContentVersion();

  chunk.forEachTileWithCoords([&](const Domain::Tile *tile, int lx, int ly) {
    if (!tile || tile->getItems().empty()) {
      return;
    }
    const int32_t wx = chunk.world_x + lx;
    const int32_t wy = chunk.world_y + ly;
    for (const auto &item : tile->getItems()) {
      if (!item) {
        continue;
      }
      const uint16_t sid = static_cast<uint16_t>(item->getServerId());
      const Domain::ItemType *type =
          item->getType()
              ? item->getType()
              : (client_data ? client_data->getItemTypeByServerId(sid)
                             : nullptr);

      bool is_door =
          type && (type->isDoor() || type->group == Domain::ItemGroup::Door);
      std::optional<Brushes::WallAlign> align;

      if (brush_registry &&
          (is_door || item->getOwnerBrushId() != Core::InvalidBrushId ||
           !brush_registry->getBrushesForItem(sid).empty())) {
        if (const auto *wb =
                Brushes::WallBrush::resolveWallBrushForItem(*item,
                                                            *brush_registry)) {
          if (wb->getType() == Brushes::BrushType::WallDecoration) {
            is_door = false;
          } else {
            align = wb->getAlignmentForItem(sid);
            if (const auto door = wb->findDoorForItem(sid)) {
              is_door = isRealDoorType(door->type);
            }
          }
        }
      }

      if (!is_door) {
        continue;
      }

      const bool locked = (type && type->isLocked()) ||
                          item->getActionId() != 0 ||
                          item->getUniqueId() != 0 || item->getDoorId() != 0;
      entry.doors.push_back({wx, wy, anchorForAlignment(align), locked});
    }
  });
}

void DoorIndicatorOverlay::render(
    ImDrawList *draw_list, const Domain::ICoordinateTransformer &camera,
    const Domain::ChunkedMap *map,
    const Services::ClientDataService *client_data,
    const Brushes::BrushRegistry *brush_registry, int16_t floor,
    bool highlight_locked_doors, bool show_as_minimap) {
  if (!draw_list || !map || !highlight_locked_doors || show_as_minimap) {
    return;
  }

  const float zoom = camera.getZoom();
  if (zoom < kMinZoomForDoorIndicators) {
    return;
  }

  ImFont *font = ImGui::GetFont();
  if (!font) {
    return;
  }

  const uint64_t registry_epoch =
      brush_registry ? brush_registry->getMutationEpoch() : 0u;
  if (cached_map_ != map || cached_floor_ != floor ||
      cached_client_data_ != client_data ||
      cached_brush_registry_ != brush_registry ||
      cached_registry_epoch_ != registry_epoch ||
      chunk_doors_.size() > kMaxCachedDoorChunks) {
    chunk_doors_.clear();
    cached_map_ = map;
    cached_floor_ = floor;
    cached_client_data_ = client_data;
    cached_brush_registry_ = brush_registry;
    cached_registry_epoch_ = registry_epoch;
  }

  const glm::vec2 vp_pos = camera.getViewportPos();
  const glm::vec2 vp_size = camera.getViewportSize();
  const Domain::Position tl_pos = camera.screenToTile(vp_pos);
  const Domain::Position br_pos = camera.screenToTile(vp_pos + vp_size);

  const int32_t start_x = std::max<int32_t>(0, std::min(tl_pos.x, br_pos.x) - 1);
  const int32_t end_x = std::min<int32_t>(65535, std::max(tl_pos.x, br_pos.x) + 1);
  const int32_t start_y = std::max<int32_t>(0, std::min(tl_pos.y, br_pos.y) - 1);
  const int32_t end_y = std::min<int32_t>(65535, std::max(tl_pos.y, br_pos.y) + 1);

  chunk_buffer_.clear();
  map->getVisibleChunks(start_x, start_y, end_x, end_y, floor, chunk_buffer_);
  if (chunk_buffer_.empty()) {
    return;
  }

  const float tile_px = Config::Rendering::TILE_SIZE * zoom;
  const float half_px = tile_px * 0.5f;
  const float icon_size = std::clamp(12.0f * zoom, 6.0f, 18.0f);
  const ImU32 color_locked = IM_COL32(255, 0, 0, 255);
  const ImU32 color_unlocked = IM_COL32(102, 255, 0, 255);

  for (const Domain::Chunk *chunk : chunk_buffer_) {
    if (!chunk) {
      continue;
    }
    const uint64_t key =
        packChunkKey(chunk->world_x >> 5, chunk->world_y >> 5, floor);
    CachedChunkDoors &chunk_entry = chunk_doors_[key];
    if (chunk_entry.content_version != chunk->getContentVersion()) {
      rebuildChunkCache(*chunk, chunk_entry, client_data, brush_registry);
    }
    for (const auto &entry : chunk_entry.doors) {
      if (entry.x < start_x || entry.x > end_x || entry.y < start_y ||
          entry.y > end_y) {
        continue;
      }
      const glm::vec2 s = camera.tileToScreen({entry.x, entry.y, floor});
      ImVec2 center(s.x + half_px, s.y + half_px);
      if (entry.anchor == 1u) {
        center = ImVec2(s.x, s.y + half_px);
      } else if (entry.anchor == 2u) {
        center = ImVec2(s.x + half_px, s.y);
      }
      drawIconWithOutline(draw_list, font, icon_size, center,
                          entry.locked ? color_locked : color_unlocked,
                          entry.locked ? ICON_FA_LOCK : ICON_FA_LOCK_OPEN);
    }
  }
}

} // namespace MapEditor::Rendering
