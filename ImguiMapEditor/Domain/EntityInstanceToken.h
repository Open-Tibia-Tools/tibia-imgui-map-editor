#pragma once

#include <cstdint>

namespace MapEditor::Domain {

/**
 * Per-tile monotonic entity identity token.
 * Resets to 0 on copy so cloned entities never alias an existing tile entity
 * (ABA-proof), while preserving identity across moves.
 */
struct EntityInstanceToken {
  uint64_t value = 0;

  constexpr EntityInstanceToken() noexcept = default;
  constexpr explicit EntityInstanceToken(uint64_t id) noexcept : value(id) {}
  constexpr EntityInstanceToken(const EntityInstanceToken &) noexcept
      : value(0) {}
  constexpr EntityInstanceToken &
  operator=(const EntityInstanceToken &other) noexcept {
    if (this != &other) {
      value = 0;
    }
    return *this;
  }
  constexpr EntityInstanceToken(EntityInstanceToken &&) noexcept = default;
  constexpr EntityInstanceToken &
  operator=(EntityInstanceToken &&) noexcept = default;
};

} // namespace MapEditor::Domain
