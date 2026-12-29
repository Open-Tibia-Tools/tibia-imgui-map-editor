#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Services::Visual {

struct RasterizedItemSprite {
    uint16_t width = 0;
    uint16_t height = 0;
    std::vector<uint8_t> rgba; // width * height * 4, top-down straight-alpha RGBA8

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 &&
               rgba.size() >= static_cast<size_t>(width) * height * 4u;
    }
};

struct ItemRasterizeOptions {
    uint32_t frame = 0;
    std::optional<uint16_t> subtype = std::nullopt;
    Domain::FluidMapping fluid_mapping = Domain::FluidMapping::Tfs;
    bool crop_empty_cells = false;
    bool use_uncached_sprite_reads = true;
};

/**
 * Pure-CPU composite rasterizer for an ItemType's representative UI sprite.
 * Produces top-down straight-alpha RGBA8 with zero GPU/ImGui dependencies.
 * Falls back to pattern (0, 0, 0) when the representative UI pattern produces
 * no visible pixels.
 */
[[nodiscard]] std::optional<RasterizedItemSprite>
rasterizeItemSprite(const Domain::ItemType& type,
                    IO::ISpriteSource& sprite_source,
                    const ItemRasterizeOptions& options = {});

} // namespace MapEditor::Services::Visual
