#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace MapEditor::Utils {

constexpr uint32_t kFnvPrime = 16777619u;
constexpr uint32_t kFnvOffsetBasis = 2166136261u;

constexpr uint64_t kFnv64OffsetBasis = 14695981039346656037ULL;
constexpr uint64_t kFnv64Prime = 1099511628211ULL;

inline void mixSeed(uint32_t &seed, uint32_t value) noexcept {
  seed ^= value;
  seed *= kFnvPrime;
}

inline void mixSeed(uint32_t &seed, std::string_view value) noexcept {
  for (const auto ch : value) {
    mixSeed(seed, static_cast<uint8_t>(ch));
  }
}

[[nodiscard]] constexpr uint64_t fnv1a64Mix(uint64_t h,
                                            uint64_t value) noexcept {
  return (h ^ value) * kFnv64Prime;
}

constexpr void fnv1a64MixByte(uint64_t &h, uint8_t b) noexcept {
  h ^= static_cast<uint64_t>(b);
  h *= kFnv64Prime;
}

constexpr void fnv1a64MixU16(uint64_t &h, uint16_t v) noexcept {
  fnv1a64MixByte(h, static_cast<uint8_t>(v & 0xFFu));
  fnv1a64MixByte(h, static_cast<uint8_t>((v >> 8u) & 0xFFu));
}

constexpr void fnv1a64MixU32(uint64_t &h, uint32_t v) noexcept {
  for (unsigned shift = 0u; shift < 32u; shift += 8u) {
    fnv1a64MixByte(h, static_cast<uint8_t>((v >> shift) & 0xFFu));
  }
}

constexpr void fnv1a64MixU64(uint64_t &h, uint64_t v) noexcept {
  for (unsigned shift = 0u; shift < 64u; shift += 8u) {
    fnv1a64MixByte(h, static_cast<uint8_t>((v >> shift) & 0xFFu));
  }
}

constexpr void fnv1a64MixBytes(uint64_t &h,
                               std::span<const uint8_t> bytes) noexcept {
  for (const uint8_t b : bytes) {
    fnv1a64MixByte(h, b);
  }
}

constexpr void fnv1a64MixString(uint64_t &h, std::string_view sv) noexcept {
  fnv1a64MixU64(h, static_cast<uint64_t>(sv.size()));
  for (const char ch : sv) {
    fnv1a64MixByte(h, static_cast<uint8_t>(ch));
  }
}

} // namespace MapEditor::Utils
