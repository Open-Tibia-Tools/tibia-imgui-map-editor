#pragma once

#include <concepts>
#include <type_traits>

namespace MapEditor::Domain {

template <typename E> struct EnableBitmaskOperators : std::false_type {};

template <typename E>
inline constexpr bool EnableBitmaskOperatorsV =
    EnableBitmaskOperators<E>::value;

template <typename E>
concept BitmaskEnum = std::is_enum_v<E> && EnableBitmaskOperatorsV<E>;

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator|(E a, E b) noexcept {
  using U = std::underlying_type_t<E>;
  return static_cast<E>(static_cast<U>(a) | static_cast<U>(b));
}

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator&(E a, E b) noexcept {
  using U = std::underlying_type_t<E>;
  return static_cast<E>(static_cast<U>(a) & static_cast<U>(b));
}

template <BitmaskEnum E>
[[nodiscard]] constexpr E operator^(E a, E b) noexcept {
  using U = std::underlying_type_t<E>;
  return static_cast<E>(static_cast<U>(a) ^ static_cast<U>(b));
}

template <BitmaskEnum E> [[nodiscard]] constexpr E operator~(E a) noexcept {
  using U = std::underlying_type_t<E>;
  return static_cast<E>(~static_cast<U>(a));
}

template <BitmaskEnum E> constexpr E &operator|=(E &a, E b) noexcept {
  a = a | b;
  return a;
}

template <BitmaskEnum E> constexpr E &operator&=(E &a, E b) noexcept {
  a = a & b;
  return a;
}

template <BitmaskEnum E> constexpr E &operator^=(E &a, E b) noexcept {
  a = a ^ b;
  return a;
}

template <BitmaskEnum E>
[[nodiscard]] constexpr bool hasFlag(E mask, E bit) noexcept {
  using U = std::underlying_type_t<E>;
  return (static_cast<U>(mask) & static_cast<U>(bit)) != U{0};
}

} // namespace MapEditor::Domain
