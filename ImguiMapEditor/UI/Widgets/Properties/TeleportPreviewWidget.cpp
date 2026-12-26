#include "UI/Widgets/Properties/TeleportPreviewWidget.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/MinimapColorTable.h"
#include "Domain/Tile.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include "Services/Map/MinimapTileColor.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/Properties/PropertyFormWidgets.h"
#include "UI/Widgets/TileIndicatorPainter.h"
#include "Utils/PositionUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <glad/glad.h>
#include <imgui.h>
#include <optional>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

constexpr float kTilePx = Config::Rendering::TILE_SIZE;
constexpr int kFullCols = Config::Preview::WIDTH_TILES;  // 15
constexpr int kFullRows = Config::Preview::HEIGHT_TILES; // 11
constexpr float kFullPreviewMaxW = kTilePx * static_cast<float>(kFullCols); // 480
constexpr int kCompactGridTiles = 5;

struct MinimapZoomSpec {
  int span_w;
  int span_h;
};

// Exact 15:11 multiples matching 480x352 cleanly (2px, 4px, 8px per tile).
constexpr std::array<MinimapZoomSpec, 3> kMinimapZoomSpecs = {{
    {240, 176},
    {120, 88},
    {60, 44},
}};

[[nodiscard]] bool isOpenGlTextureApiLoaded() noexcept {
  return glad_glGenTextures != nullptr && glad_glBindTexture != nullptr &&
         glad_glTexParameteri != nullptr && glad_glTexImage2D != nullptr &&
         glad_glTexSubImage2D != nullptr && glad_glDeleteTextures != nullptr;
}

void drawMiniTileItem(ImDrawList *dl, const Domain::Item &item,
                      ImVec2 cell_min, ImVec2 cell_max, int elevation_px,
                      float scale, const TeleportPreviewContext &ctx) {
  const Domain::ItemType *type = item.getType();
  if (!type && ctx.client_data) {
    type = ctx.client_data->getItemTypeByServerId(item.getServerId());
  }
  if (!type) return;

  const float elev = static_cast<float>(elevation_px) * scale;
  const ImVec2 s_min(cell_min.x - elev, cell_min.y - elev);
  const ImVec2 s_max(cell_max.x - elev, cell_max.y - elev);

  const auto indicator =
      Utils::resolveItemIndicator(type, ctx.client_data, ctx.technical_items);
  if (indicator != Core::TileIndicatorType::None) {
    drawMapTileIndicator(dl, indicator, s_min, s_max, 0.85f);
    return;
  }
  if (!ctx.sprite_manager) return;

  const bool uses_sub =
      type->isFluidContainer() || type->isSplash() || type->isStackable();
  const std::optional<uint16_t> sub =
      uses_sub ? std::optional<uint16_t>(item.getSubtype()) : std::nullopt;
  const Rendering::Texture *tex =
      Utils::GetItemPreview(*ctx.sprite_manager, type, sub, 0);
  if (!tex || !tex->isValid()) return;

  const float tw =
      static_cast<float>(std::clamp<uint32_t>(tex->getWidth(), 1u, 64u)) * scale;
  const float th =
      static_cast<float>(std::clamp<uint32_t>(tex->getHeight(), 1u, 64u)) * scale;
  dl->AddImage(static_cast<ImTextureID>(static_cast<uintptr_t>(tex->id())),
               ImVec2(s_max.x - tw, s_max.y - th), s_max, ImVec2(0.0f, 0.0f),
               ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
}

void drawMiniTileCreature(ImDrawList *dl, const Domain::Creature &creature,
                          ImVec2 cell_max, int elevation_px, float scale,
                          const TeleportPreviewContext &ctx) {
  if (!ctx.client_data || !ctx.sprite_manager) return;
  const Utils::CreaturePreviewOptions opts{
      .kind = creature.is_npc ? Utils::CreaturePreviewKind::Npc
                              : Utils::CreaturePreviewKind::Monster,
      .animate = false,
      .elapsed_ms = 0,
  };
  const Utils::CreaturePreviewResult res =
      Domain::hasAppearance(creature.outfit)
          ? Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager,
                                      creature.outfit, opts)
          : Utils::GetCreaturePreview(*ctx.client_data, *ctx.sprite_manager,
                                      creature.name, opts);
  if (!res.texture || !res.texture->isValid()) return;

  const float elev = static_cast<float>(elevation_px) * scale;
  const float tw = std::clamp(res.width, 1.0f, 64.0f) * scale;
  const float th = std::clamp(res.height, 1.0f, 64.0f) * scale;
  const ImVec2 d_max(cell_max.x - elev, cell_max.y - elev);
  dl->AddImage(
      static_cast<ImTextureID>(static_cast<uintptr_t>(res.texture->id())),
      ImVec2(d_max.x - tw, d_max.y - th), d_max, ImVec2(0.0f, 0.0f),
      ImVec2(1.0f, 1.0f), IM_COL32_WHITE);
}

void drawMiniTile(ImDrawList *dl, const Domain::Tile &tile, ImVec2 cell_min,
                  ImVec2 cell_max, float scale,
                  const TeleportPreviewContext &ctx) {
  if (const Domain::Item *ground = tile.getGround()) {
    drawMiniTileItem(dl, *ground, cell_min, cell_max, 0, scale, ctx);
  }
  int elevation = 0;
  for (const auto &stacked : tile.getItems()) {
    if (!stacked) continue;
    drawMiniTileItem(dl, *stacked, cell_min, cell_max, elevation, scale, ctx);
    if (const Domain::ItemType *type = stacked->getType();
        type && type->hasElevation()) {
      elevation = std::min(elevation + static_cast<int>(type->elevation),
                           static_cast<int>(Config::Rendering::MAX_TILE_ELEVATION));
    }
  }
  if (const Domain::Creature *creature = tile.getCreature()) {
    drawMiniTileCreature(dl, *creature, cell_max, elevation, scale, ctx);
  }
}

[[nodiscard]] ImVec4 centerAccentForStatus(TeleportDestStatus status) {
  switch (status) {
  case TeleportDestStatus::Walkable:
    return SemanticColors::SuccessText();
  case TeleportDestStatus::Blocking:
    return SemanticColors::WarningText();
  case TeleportDestStatus::VoidTile:
  case TeleportDestStatus::OutOfBounds:
    return SemanticColors::DangerText();
  case TeleportDestStatus::Unset:
  default:
    return ImGui::GetStyleColorVec4(ImGuiCol_Border);
  }
}

void drawPreviewTooltip(const std::optional<Domain::Position> &hovered_pos,
                        bool hovered_in_bounds) {
  if (!hovered_pos.has_value()) return;
  const std::string tip =
      hovered_in_bounds
          ? std::format("Click to set destination: ({}, {}, {})",
                        hovered_pos->x, hovered_pos->y, hovered_pos->z)
          : std::format("Out of bounds ({}, {}, {})", hovered_pos->x,
                        hovered_pos->y, hovered_pos->z);
  ImGui::BeginTooltip();
  ImGui::TextUnformatted(tip.c_str());
  ImGui::EndTooltip();
}

void syncMinimapCache(TeleportPreviewState &state,
                      const std::optional<Domain::Position> &dest,
                      int span_w, int span_h,
                      const TeleportPreviewContext &ctx) {
  const uint32_t map_rev = ctx.map ? ctx.map->getRevision() : 0u;
  if (state.cache_valid && state.cached_map == ctx.map &&
      state.cached_client_data == ctx.client_data &&
      state.cached_map_revision == map_rev && state.cached_dest == dest &&
      state.cached_span_w == span_w && state.cached_span_h == span_h) {
    return;
  }

  state.cached_map = ctx.map;
  state.cached_client_data = ctx.client_data;
  state.cached_map_revision = map_rev;
  state.cached_dest = dest;
  state.cached_span_w = span_w;
  state.cached_span_h = span_h;
  state.cache_valid = true;

  state.rgba_pixels.resize(static_cast<size_t>(span_w) *
                           static_cast<size_t>(span_h) * 4u);
  const int half_w = span_w / 2;
  const int half_h = span_h / 2;

  for (int py = 0; py < span_h; ++py) {
    const int64_t ty = dest.has_value()
                           ? static_cast<int64_t>(dest->y) + (py - half_h)
                           : 0;
    for (int px = 0; px < span_w; ++px) {
      uint8_t r = 10u, g = 12u, b = 16u;
      if (dest.has_value() && ctx.map != nullptr) {
        const int64_t tx = static_cast<int64_t>(dest->x) + (px - half_w);
        if (!MapEditor::Utils::isWithinMapBounds(*ctx.map, tx, ty, dest->z)) {
          r = 28u;
          g = 32u;
          b = 40u;
        } else if (const Domain::Tile *tile = ctx.map->getTile(
                       static_cast<int32_t>(tx), static_cast<int32_t>(ty),
                       dest->z)) {
          const uint8_t idx =
              Services::resolveTileMinimapColor(*tile, ctx.client_data);
          if (Domain::MinimapColorTable::isVisible(idx)) {
            Domain::MinimapColorTable::getRGB(idx, r, g, b);
          }
        }
      }
      const size_t o =
          (static_cast<size_t>(py) * static_cast<size_t>(span_w) +
           static_cast<size_t>(px)) *
          4u;
      state.rgba_pixels[o + 0u] = r;
      state.rgba_pixels[o + 1u] = g;
      state.rgba_pixels[o + 2u] = b;
      state.rgba_pixels[o + 3u] = 255u;
    }
  }

  if (isOpenGlTextureApiLoaded()) {
    const auto u_w = static_cast<uint32_t>(span_w);
    const auto u_h = static_cast<uint32_t>(span_h);
    if (state.minimap_texture.isValid() &&
        state.minimap_texture.getWidth() == u_w &&
        state.minimap_texture.getHeight() == u_h) {
      state.minimap_texture.update(state.rgba_pixels.data());
    } else {
      state.minimap_texture =
          Rendering::Texture(u_w, u_h, state.rgba_pixels.data());
    }
  }
}

void drawMinimapChunkGrid(ImDrawList *dl, ImVec2 origin, ImVec2 preview_max,
                          const Domain::Position &dest, int span_w, int span_h,
                          float px_per_tile_x, float px_per_tile_y) {
  constexpr int32_t kChunk = Config::Performance::CHUNK_SIZE;
  constexpr ImU32 kGridCol = IM_COL32(255, 255, 255, 22);
  const int64_t start_x = static_cast<int64_t>(dest.x) - (span_w / 2);
  const int64_t start_y = static_cast<int64_t>(dest.y) - (span_h / 2);
  auto firstMultiple = [](int64_t start) {
    return ((start >= 0) ? ((start + kChunk - 1) / kChunk) : (start / kChunk)) *
           kChunk;
  };
  dl->PushClipRect(origin, preview_max, true);
  for (int64_t gx = firstMultiple(start_x); gx < start_x + span_w; gx += kChunk) {
    const float sx = origin.x + static_cast<float>(gx - start_x) * px_per_tile_x;
    dl->AddLine(ImVec2(sx, origin.y), ImVec2(sx, preview_max.y), kGridCol);
  }
  for (int64_t gy = firstMultiple(start_y); gy < start_y + span_h; gy += kChunk) {
    const float sy = origin.y + static_cast<float>(gy - start_y) * px_per_tile_y;
    dl->AddLine(ImVec2(origin.x, sy), ImVec2(preview_max.x, sy), kGridCol);
  }
  dl->PopClipRect();
}

void drawMinimapReticle(ImDrawList *dl, float cx, float cy, float px_per_tile,
                        TeleportDestStatus status) {
  const ImU32 col = (status == TeleportDestStatus::OutOfBounds)
                        ? IM_COL32(255, 96, 96, 255)
                        : IM_COL32(90, 232, 255, 255);
  constexpr ImU32 kHalo = IM_COL32(0, 0, 0, 220);
  constexpr float kGap = 5.0f;
  constexpr float kArm = 18.0f;
  auto arm = [&](ImVec2 a, ImVec2 b) {
    dl->AddLine(a, b, kHalo, 3.5f);
    dl->AddLine(a, b, col, 1.5f);
  };
  arm(ImVec2(cx - kGap - kArm, cy), ImVec2(cx - kGap, cy));
  arm(ImVec2(cx + kGap, cy), ImVec2(cx + kGap + kArm, cy));
  arm(ImVec2(cx, cy - kGap - kArm), ImVec2(cx, cy - kGap));
  arm(ImVec2(cx, cy + kGap), ImVec2(cx, cy + kGap + kArm));

  const float box_r = std::max(3.0f, px_per_tile * 0.5f);
  dl->AddRect(ImVec2(cx - box_r - 1.0f, cy - box_r - 1.0f),
              ImVec2(cx + box_r + 1.0f, cy + box_r + 1.0f), kHalo, 0.0f, 0, 2.0f);
  dl->AddRect(ImVec2(cx - box_r, cy - box_r), ImVec2(cx + box_r, cy + box_r),
              col, 0.0f, 0, 1.5f);
}

[[nodiscard]] std::optional<Domain::Position>
renderGameCanvas(const std::optional<Domain::Position> &dest, int cols,
                 int rows, float preview_w, float preview_h,
                 TeleportDestStatus status, const TeleportPreviewContext &ctx) {
  std::optional<Domain::Position> clicked_dest;
  if (ctx.sprite_manager) {
    ctx.sprite_manager->getUiSpriteFactory().ensureGeneration(
        ctx.sprite_manager->getGeneration());
  }

  const int half_x = cols / 2;
  const int half_y = rows / 2;
  const float cell_w = preview_w / static_cast<float>(cols);
  const float cell_h = preview_h / static_cast<float>(rows);
  const float scale = cell_w / kTilePx;

  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 preview_max(origin.x + preview_w, origin.y + preview_h);
  const bool clicked = ImGui::InvisibleButton("##TeleGameCanvas",
                                              ImVec2(preview_w, preview_h));
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImVec4 frame_bg = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
  const ImU32 bg_col = ImGui::ColorConvertFloat4ToU32(SemanticColors::Darken(
      frame_bg, SemanticColors::IsLightTheme() ? 0.04f : 0.08f));
  const ImVec4 border_vec = ImGui::GetStyleColorVec4(ImGuiCol_Border);
  const ImU32 grid_col = ImGui::ColorConvertFloat4ToU32(
      ImVec4(border_vec.x, border_vec.y, border_vec.z, 0.30f));
  const ImU32 oob_fill = ImGui::ColorConvertFloat4ToU32(
      SemanticColors::FieldTint(SemanticColors::DANGER, 0.12f));

  dl->AddRectFilled(origin, preview_max, bg_col, 3.0f);
  if (dest.has_value() && ctx.map != nullptr) {
    dl->PushClipRect(origin, preview_max, true);
    for (int32_t dy = -half_y; dy <= half_y; ++dy) {
      const int64_t ty = static_cast<int64_t>(dest->y) + dy;
      for (int32_t dx = -half_x; dx <= half_x; ++dx) {
        const int64_t tx = static_cast<int64_t>(dest->x) + dx;
        const ImVec2 cmin(origin.x + static_cast<float>(dx + half_x) * cell_w,
                          origin.y + static_cast<float>(dy + half_y) * cell_h);
        const ImVec2 cmax(cmin.x + cell_w, cmin.y + cell_h);
        if (!MapEditor::Utils::isWithinMapBounds(*ctx.map, tx, ty, dest->z)) {
          dl->AddRectFilled(cmin, cmax, oob_fill);
          dl->AddLine(cmin, cmax, grid_col);
          continue;
        }
        if (const Domain::Tile *tile = ctx.map->getTile(
                static_cast<int32_t>(tx), static_cast<int32_t>(ty), dest->z)) {
          drawMiniTile(dl, *tile, cmin, cmax, scale, ctx);
        }
      }
    }
    dl->PopClipRect();
  }

  for (int i = 1; i < cols; ++i) {
    const float x = origin.x + cell_w * static_cast<float>(i);
    dl->AddLine(ImVec2(x, origin.y), ImVec2(x, preview_max.y), grid_col);
  }
  for (int j = 1; j < rows; ++j) {
    const float y = origin.y + cell_h * static_cast<float>(j);
    dl->AddLine(ImVec2(origin.x, y), ImVec2(preview_max.x, y), grid_col);
  }

  std::optional<Domain::Position> hovered_pos;
  bool hovered_in_bounds = false;
  if (hovered && dest.has_value() && ctx.map != nullptr) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (ImGui::IsMousePosValid(&mouse)) {
      const int cx = std::clamp(
          static_cast<int>(std::floor((mouse.x - origin.x) / cell_w)), 0,
          cols - 1);
      const int cy = std::clamp(
          static_cast<int>(std::floor((mouse.y - origin.y) / cell_h)), 0,
          rows - 1);
      const int64_t tx = static_cast<int64_t>(dest->x) + (cx - half_x);
      const int64_t ty = static_cast<int64_t>(dest->y) + (cy - half_y);
      hovered_in_bounds =
          MapEditor::Utils::isWithinMapBounds(*ctx.map, tx, ty, dest->z);
      hovered_pos = Domain::Position{static_cast<int32_t>(tx),
                                     static_cast<int32_t>(ty), dest->z};
      if (hovered_in_bounds) {
        const ImVec2 hmin(origin.x + static_cast<float>(cx) * cell_w,
                          origin.y + static_cast<float>(cy) * cell_h);
        const ImVec2 hmax(hmin.x + cell_w, hmin.y + cell_h);
        dl->AddRectFilled(
            hmin, hmax,
            ImGui::ColorConvertFloat4ToU32(
                SemanticColors::FieldTint(SemanticColors::INFO, 0.18f)));
        dl->AddRect(hmin, hmax,
                    ImGui::ColorConvertFloat4ToU32(SemanticColors::INFO), 0.0f,
                    0, 1.5f);
        if (clicked) clicked_dest = hovered_pos;
      }
    }
  }

  const ImVec2 c_min(origin.x + static_cast<float>(half_x) * cell_w,
                     origin.y + static_cast<float>(half_y) * cell_h);
  const ImVec2 c_max(c_min.x + cell_w, c_min.y + cell_h);
  dl->AddRect(ImVec2(c_min.x - 1.0f, c_min.y - 1.0f),
              ImVec2(c_max.x + 1.0f, c_max.y + 1.0f), IM_COL32(0, 0, 0, 190),
              0.0f, 0, 2.0f);
  dl->AddRect(c_min, c_max,
              ImGui::ColorConvertFloat4ToU32(centerAccentForStatus(status)),
              0.0f, 0, 2.0f);
  dl->AddRect(origin, preview_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);

  if (hovered) drawPreviewTooltip(hovered_pos, hovered_in_bounds);
  return clicked_dest;
}

[[nodiscard]] std::optional<Domain::Position>
renderMinimapCanvas(const std::optional<Domain::Position> &dest,
                    float preview_w, float preview_h, TeleportDestStatus status,
                    const TeleportPreviewContext &ctx) {
  std::optional<Domain::Position> clicked_dest;
  const int zoom_idx =
      ctx.state ? std::clamp(ctx.state->minimap_zoom_step, 0,
                             static_cast<int>(kMinimapZoomSpecs.size()) - 1)
                : 1;
  const auto [span_w, span_h] = kMinimapZoomSpecs[static_cast<size_t>(zoom_idx)];
  const int half_w = span_w / 2;
  const int half_h = span_h / 2;
  const float px_x = preview_w / static_cast<float>(span_w);
  const float px_y = preview_h / static_cast<float>(span_h);

  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 preview_max(origin.x + preview_w, origin.y + preview_h);
  const bool clicked = ImGui::InvisibleButton("##TeleMinimapCanvas",
                                              ImVec2(preview_w, preview_h));
  const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);

  if (hovered && ctx.state && ImGui::GetIO().MouseWheel != 0.0f) {
    const int delta = (ImGui::GetIO().MouseWheel > 0.0f) ? 1 : -1;
    ctx.state->minimap_zoom_step = std::clamp(
        ctx.state->minimap_zoom_step + delta, 0,
        static_cast<int>(kMinimapZoomSpecs.size()) - 1);
  }

  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(origin, preview_max, IM_COL32(10, 12, 16, 255), 3.0f);

  if (ctx.state) {
    syncMinimapCache(*ctx.state, dest, span_w, span_h, ctx);
    if (ctx.state->minimap_texture.isValid()) {
      dl->AddImage(
          static_cast<ImTextureID>(
              static_cast<uintptr_t>(ctx.state->minimap_texture.id())),
          origin, preview_max, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
          IM_COL32_WHITE);
    }
  }
  if (dest.has_value()) {
    drawMinimapChunkGrid(dl, origin, preview_max, *dest, span_w, span_h, px_x,
                         px_y);
  }

  std::optional<Domain::Position> hovered_pos;
  bool hovered_in_bounds = false;
  if (hovered && dest.has_value() && ctx.map != nullptr) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (ImGui::IsMousePosValid(&mouse)) {
      const int ox = std::clamp(
          static_cast<int>(std::floor((mouse.x - origin.x) / px_x)), 0,
          span_w - 1);
      const int oy = std::clamp(
          static_cast<int>(std::floor((mouse.y - origin.y) / px_y)), 0,
          span_h - 1);
      const int64_t tx = static_cast<int64_t>(dest->x) + (ox - half_w);
      const int64_t ty = static_cast<int64_t>(dest->y) + (oy - half_h);
      hovered_in_bounds =
          MapEditor::Utils::isWithinMapBounds(*ctx.map, tx, ty, dest->z);
      hovered_pos = Domain::Position{static_cast<int32_t>(tx),
                                     static_cast<int32_t>(ty), dest->z};
      if (hovered_in_bounds) {
        dl->AddCircle(
            ImVec2(origin.x + (static_cast<float>(ox) + 0.5f) * px_x,
                   origin.y + (static_cast<float>(oy) + 0.5f) * px_y),
            std::max(4.0f, px_x), IM_COL32(82, 224, 255, 220), 0, 1.5f);
        if (clicked) clicked_dest = hovered_pos;
      }
    }
  }

  drawMinimapReticle(
      dl, std::floor(origin.x + (static_cast<float>(half_w) + 0.5f) * px_x),
      std::floor(origin.y + (static_cast<float>(half_h) + 0.5f) * px_y), px_x,
      status);
  dl->AddRect(origin, preview_max, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);

  if (hovered) drawPreviewTooltip(hovered_pos, hovered_in_bounds);
  return clicked_dest;
}

} // namespace

TeleportDestStatus evaluateTeleportDestination(
    const Domain::ChunkedMap *map,
    const std::optional<Domain::Position> &dest) noexcept {
  if (!dest.has_value()) return TeleportDestStatus::Unset;
  if (!map || !MapEditor::Utils::isWithinMapBounds(*map, *dest) ||
      dest->x > Config::Map::MAX_SIZE || dest->y > Config::Map::MAX_SIZE) {
    return TeleportDestStatus::OutOfBounds;
  }
  const Domain::Tile *tile = map->getTile(*dest);
  if (!tile || !tile->hasGround()) return TeleportDestStatus::VoidTile;
  return tile->isBlocking() ? TeleportDestStatus::Blocking
                            : TeleportDestStatus::Walkable;
}

std::optional<Domain::Position>
renderTeleportPreview(const std::optional<Domain::Position> &dest,
                      const TeleportPreviewContext &ctx) {
  const TeleportDestStatus status = evaluateTeleportDestination(ctx.map, dest);
  if (ctx.compact) {
    const float side = std::min(kTilePx * static_cast<float>(kCompactGridTiles),
                                std::max(96.0f, ImGui::GetContentRegionAvail().x));
    return renderGameCanvas(dest, kCompactGridTiles, kCompactGridTiles, side,
                            side, status, ctx);
  }

  std::optional<Domain::Position> clicked_dest;
  const float avail_w = std::max(150.0f, ImGui::GetContentRegionAvail().x);
  const float preview_w = std::min(kFullPreviewMaxW, avail_w);
  const float preview_h =
      std::floor((preview_w / static_cast<float>(kFullCols)) *
                 static_cast<float>(kFullRows));
  const float offset_x = std::floor(std::max(0.0f, (avail_w - preview_w) * 0.5f));

  if (ImGui::BeginTabBar("##TelePreviewTabs", ImGuiTabBarFlags_None)) {
    const auto req =
        ctx.state ? ctx.state->requested_tab : std::optional<TeleportPreviewTab>{};
    const ImGuiTabItemFlags game_flags =
        (req == TeleportPreviewTab::Game) ? ImGuiTabItemFlags_SetSelected : 0;
    const ImGuiTabItemFlags mini_flags =
        (req == TeleportPreviewTab::Minimap) ? ImGuiTabItemFlags_SetSelected : 0;

    if (ImGui::BeginTabItem("Game", nullptr, game_flags)) {
      if (ctx.state) ctx.state->active_tab = TeleportPreviewTab::Game;
      if (offset_x > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset_x);
      clicked_dest = renderGameCanvas(dest, kFullCols, kFullRows, preview_w,
                                      preview_h, status, ctx);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Minimap", nullptr, mini_flags)) {
      if (ctx.state) ctx.state->active_tab = TeleportPreviewTab::Minimap;
      if (offset_x > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset_x);
      clicked_dest = renderMinimapCanvas(dest, preview_w, preview_h, status, ctx);
      ImGui::EndTabItem();
    }
    if (ctx.state) ctx.state->requested_tab.reset();
    ImGui::EndTabBar();
  }
  return clicked_dest;
}

TeleportActionButtonsResult
renderTeleportActionButtons(bool picking_active, bool can_go_to,
                            const char *go_to_disabled_tooltip) {
  namespace SC = SemanticColors;
  TeleportActionButtonsResult res{};
  const float avail_w = std::max(150.0f, ImGui::GetContentRegionAvail().x);
  const float bar_w = std::min(kFullPreviewMaxW, avail_w);
  const float offset_x = std::floor(std::max(0.0f, (avail_w - bar_w) * 0.5f));
  const float spacing = ImGui::GetStyle().ItemSpacing.x;
  const float btn_w = std::floor((bar_w - spacing) * 0.5f);
  const float btn_h = ImGui::GetFrameHeight();

  if (offset_x > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset_x);

  if (picking_active) {
    ImGui::PushStyleColor(ImGuiCol_Button, SC::INFO);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SC::Lighten(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, SC::Darken(SC::INFO));
    ImGui::PushStyleColor(ImGuiCol_Text, SC::AccentButtonText(SC::INFO));
  }
  const char *pick_label = picking_active
                               ? ICON_FA_CROSSHAIRS " Picking... (Esc)"
                               : ICON_FA_CROSSHAIRS " Pick from map";
  if (ImGui::Button(pick_label, ImVec2(btn_w, btn_h))) {
    res.pick_on_map = true;
  }
  if (picking_active) ImGui::PopStyleColor(4);
  setPropertyTooltipOnHover(
      picking_active ? "Cancel map destination picking (Esc or right-click map)"
                     : "Click any tile on the map to set teleport destination");

  ImGui::SameLine(0.0f, spacing);

  if (!can_go_to) ImGui::BeginDisabled(true);
  if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Go to destination",
                    ImVec2(bar_w - btn_w - spacing, btn_h))) {
    res.go_to_destination = true;
  }
  if (!can_go_to) ImGui::EndDisabled();
  setPropertyTooltipOnHover(
      can_go_to ? "Center map camera on teleport destination"
                : (go_to_disabled_tooltip ? go_to_disabled_tooltip
                                          : "Set a destination to jump"),
      ImGuiHoveredFlags_AllowWhenDisabled);

  return res;
}

bool renderTeleportPickBanner(bool modal_popup_open) {
  namespace SC = SemanticColors;
  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(
      ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 14.0f),
      ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::PushStyleColor(ImGuiCol_WindowBg, SC::BadgeBg(SC::INFO));
  ImGui::PushStyleColor(ImGuiCol_Border, SC::INFO);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.5f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);

  bool cancel_requested = false;
  const ImGuiWindowFlags flags =
      ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
      ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking;
  if (ImGui::Begin("##TeleportPickBanner", nullptr, flags)) {
    Typography::ScopedFont body_font(Typography::Role::Body);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(
        SC::InfoText(),
        ICON_FA_CROSSHAIRS
        " Pick Teleport Destination: Click any tile (PageUp/PageDown floor, Esc to cancel)");
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) cancel_requested = true;
  }
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(2);

  if (!cancel_requested && !modal_popup_open &&
      !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
      ImGui::IsKeyPressed(ImGuiKey_Escape)) {
    cancel_requested = true;
  }
  return cancel_requested;
}

} // namespace MapEditor::UI::Properties
