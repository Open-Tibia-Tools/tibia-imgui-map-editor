#include "Services/Visual/ItemSpriteRasterizer.h"

#include "Domain/PatternCalculator.h"
#include "Services/Visual/SpriteUtils.h"
#include "Utils/ImageBlending.h"

#include <algorithm>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

namespace MapEditor::Services::Visual {
namespace {

struct RasterPart {
    int cx = 0;
    int cy = 0;
    IO::DecodedSprite sprite;
};

[[nodiscard]] bool hasVisiblePixels(const IO::DecodedSprite& spr) noexcept {
    for (size_t i = 3; i < spr.rgba_data.size(); i += 4u) {
        if (spr.rgba_data[i] != 0u) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool gatherParts(const Domain::ItemType& type,
                               IO::ISpriteSource& sprite_source,
                               uint8_t pat_x,
                               uint8_t pat_y,
                               uint8_t pat_z,
                               int frame,
                               bool use_uncached,
                               std::vector<RasterPart>& out_parts,
                               std::vector<int>& col_widths,
                               std::vector<int>& row_heights,
                               std::vector<bool>& occupied) {
    out_parts.clear();
    const int grid_w = std::max<int>(1, type.width);
    const int grid_h = std::max<int>(1, type.height);
    const int layers = std::max<int>(1, type.layers);

    col_widths.assign(static_cast<size_t>(grid_w), 32);
    row_heights.assign(static_cast<size_t>(grid_h), 32);
    occupied.assign(static_cast<size_t>(grid_w) * static_cast<size_t>(grid_h), false);

    bool any_visible = false;
    for (int layer = 0; layer < layers; ++layer) {
        for (int cy = 0; cy < grid_h; ++cy) {
            for (int cx = 0; cx < grid_w; ++cx) {
                const size_t idx = SpriteUtils::getSpriteIndex(
                    &type, cx, cy, layer, pat_x, pat_y, pat_z, frame);
                if (idx >= type.sprite_ids.size()) {
                    continue;
                }
                const uint32_t sid = type.sprite_ids[idx];
                if (sid == 0u) {
                    continue;
                }

                auto decoded = use_uncached
                                   ? sprite_source.loadDecodedSpriteUncached(sid)
                                   : sprite_source.loadDecodedSprite(sid);
                if (!decoded || !decoded->valid() || !hasVisiblePixels(*decoded)) {
                    continue;
                }

                col_widths[static_cast<size_t>(cx)] = std::max(
                    col_widths[static_cast<size_t>(cx)],
                    static_cast<int>(decoded->width));
                row_heights[static_cast<size_t>(cy)] = std::max(
                    row_heights[static_cast<size_t>(cy)],
                    static_cast<int>(decoded->height));
                occupied[static_cast<size_t>(cy) * static_cast<size_t>(grid_w) +
                         static_cast<size_t>(cx)] = true;
                out_parts.push_back(RasterPart{cx, cy, std::move(*decoded)});
                any_visible = true;
            }
        }
    }
    return any_visible;
}

} // namespace

std::optional<RasterizedItemSprite>
rasterizeItemSprite(const Domain::ItemType& type,
                    IO::ISpriteSource& sprite_source,
                    const ItemRasterizeOptions& options) {
    if (type.sprite_ids.empty()) {
        return std::nullopt;
    }

    const auto pat =
        Domain::calculateUiPattern(type, options.subtype, options.fluid_mapping);
    const uint32_t safe_frames = std::max<uint32_t>(1u, type.frames);
    const int use_frame = static_cast<int>(options.frame % safe_frames);

    std::vector<RasterPart> parts;
    std::vector<int> col_widths;
    std::vector<int> row_heights;
    std::vector<bool> occupied;

    bool ok = gatherParts(type, sprite_source, pat.x, pat.y, pat.z, use_frame,
                          options.use_uncached_sprite_reads, parts, col_widths,
                          row_heights, occupied);
    if (!ok && (pat.x != 0u || pat.y != 0u || pat.z != 0u)) {
        ok = gatherParts(type, sprite_source, 0u, 0u, 0u, use_frame,
                         options.use_uncached_sprite_reads, parts, col_widths,
                         row_heights, occupied);
    }
    if (!ok || parts.empty()) {
        return std::nullopt;
    }

    const int grid_w = static_cast<int>(col_widths.size());
    const int grid_h = static_cast<int>(row_heights.size());
    const int full_w = std::accumulate(col_widths.begin(), col_widths.end(), 0);
    const int full_h = std::accumulate(row_heights.begin(), row_heights.end(), 0);
    if (full_w <= 0 || full_h <= 0) {
        return std::nullopt;
    }

    // Tibia multi-tile sprites lay out right-to-left (cx) and bottom-to-top (cy).
    std::vector<int> col_offsets(static_cast<size_t>(grid_w), 0);
    int acc_x = full_w;
    for (int cx = 0; cx < grid_w; ++cx) {
        acc_x -= col_widths[static_cast<size_t>(cx)];
        col_offsets[static_cast<size_t>(cx)] = acc_x;
    }

    std::vector<int> row_offsets(static_cast<size_t>(grid_h), 0);
    int acc_y = full_h;
    for (int cy = 0; cy < grid_h; ++cy) {
        acc_y -= row_heights[static_cast<size_t>(cy)];
        row_offsets[static_cast<size_t>(cy)] = acc_y;
    }

    int origin_x = 0;
    int origin_y = 0;
    int out_w = full_w;
    int out_h = full_h;

    if (options.crop_empty_cells && (grid_w > 1 || grid_h > 1)) {
        int min_x = full_w;
        int min_y = full_h;
        int max_x = 0;
        int max_y = 0;
        bool any_occ = false;
        for (int cy = 0; cy < grid_h; ++cy) {
            for (int cx = 0; cx < grid_w; ++cx) {
                if (!occupied[static_cast<size_t>(cy) * static_cast<size_t>(grid_w) +
                              static_cast<size_t>(cx)]) {
                    continue;
                }
                const int x0 = col_offsets[static_cast<size_t>(cx)];
                const int y0 = row_offsets[static_cast<size_t>(cy)];
                const int x1 = x0 + col_widths[static_cast<size_t>(cx)];
                const int y1 = y0 + row_heights[static_cast<size_t>(cy)];
                if (!any_occ) {
                    min_x = x0;
                    min_y = y0;
                    max_x = x1;
                    max_y = y1;
                    any_occ = true;
                } else {
                    min_x = std::min(min_x, x0);
                    min_y = std::min(min_y, y0);
                    max_x = std::max(max_x, x1);
                    max_y = std::max(max_y, y1);
                }
            }
        }
        if (!any_occ) {
            return std::nullopt;
        }
        origin_x = min_x;
        origin_y = min_y;
        out_w = max_x - min_x;
        out_h = max_y - min_y;
    }

    if (out_w <= 0 || out_h <= 0 ||
        out_w > static_cast<int>(std::numeric_limits<uint16_t>::max()) ||
        out_h > static_cast<int>(std::numeric_limits<uint16_t>::max())) {
        return std::nullopt;
    }

    RasterizedItemSprite out;
    out.width = static_cast<uint16_t>(out_w);
    out.height = static_cast<uint16_t>(out_h);
    out.rgba.assign(static_cast<size_t>(out_w) * static_cast<size_t>(out_h) * 4u, 0u);

    for (const auto& part : parts) {
        const int dst_x = col_offsets[static_cast<size_t>(part.cx)] +
                          (col_widths[static_cast<size_t>(part.cx)] -
                           static_cast<int>(part.sprite.width)) -
                          origin_x;
        const int dst_y = row_offsets[static_cast<size_t>(part.cy)] +
                          (row_heights[static_cast<size_t>(part.cy)] -
                           static_cast<int>(part.sprite.height)) -
                          origin_y;
        Utils::ImageBlending::blendSpriteTile(
            part.sprite.rgba_data.data(),
            static_cast<int>(part.sprite.width),
            static_cast<int>(part.sprite.height),
            out.rgba.data(), out_w, dst_x, dst_y, out_h);
    }

    return out;
}

} // namespace MapEditor::Services::Visual
