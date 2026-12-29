#pragma once

#include "Domain/Position.h"
#include <cstdint>
#include <optional>
#include <string_view>

namespace MapEditor::Services::Properties {

struct PositionParseOptions {
  uint32_t max_width = 0;  // 0 = unbounded (still enforces [0, 65535])
  uint32_t max_height = 0; // 0 = unbounded (still enforces [0, 65535])
};

/**
 * Pure std::from_chars parser for clipboard/script coordinates.
 * Supports:
 * - Lua tables: {x = 100, y = 200, z = 7}, {z = 7, y = 200, x = 100}
 * - JSON objects: {"x": 100, "y": 200, "z": 7}
 * - Range tables: {fromPos = {x=100, y=200, z=7}, toPos = {x=110, y=210, z=7}},
 *   {{100, 200, 7}, {110, 210, 7}}, or "100, 200, 7 - 110, 210, 7"
 *   (extracts the starting position)
 * - Function calls: Position(100, 200, 7) (case-insensitive)
 * - Tuples/brackets: (100, 200, 7), [100, 200, 7], {100, 200, 7}
 * - CSV / semicolon / slash: 100, 200, 7 | 100;200;7 | 100/200/7
 * - Space-separated: 100 200 7
 */
[[nodiscard]] std::optional<Domain::Position>
parsePositionString(std::string_view input,
                    PositionParseOptions options = {}) noexcept;

} // namespace MapEditor::Services::Properties
