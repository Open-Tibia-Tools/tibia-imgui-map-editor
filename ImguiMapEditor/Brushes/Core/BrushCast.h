#pragma once

#include "Brushes/Core/IBrush.h"
#include <concepts>
#include <type_traits>

namespace MapEditor::Brushes {

class WallBrush;

/**
 * Type-matching traits for BrushCast helpers.
 *
 * Leaf concrete brush classes match their single `T::kStaticType`.
 * Polymorphic base brush classes with derived brush subclasses (currently only
 * `WallBrush`, extended by `WallDecorationBrush`) specialize this trait so
 * `asBrush<WallBrush>` matches the exact same runtime types as
 * `dynamic_cast<WallBrush *>`, while derived subclasses inherit no custom
 * matcher and match only their own `kStaticType`.
 */
template <typename T>
struct BrushTypeTraits {
  [[nodiscard]] static constexpr bool matches(BrushType type) noexcept {
    return type == T::kStaticType;
  }
};

template <>
struct BrushTypeTraits<WallBrush> {
  [[nodiscard]] static constexpr bool matches(BrushType type) noexcept {
    return type == BrushType::Wall || type == BrushType::WallDecoration;
  }
};

template <typename T>
concept StaticTypedBrush =
    std::derived_from<std::remove_cv_t<T>, IBrush> &&
    requires {
      { std::remove_cv_t<T>::kStaticType } -> std::convertible_to<BrushType>;
    };

template <typename T>
  requires StaticTypedBrush<T>
[[nodiscard]] inline bool isBrush(const IBrush *brush) noexcept {
  using RawT = std::remove_cv_t<T>;
  return brush != nullptr && BrushTypeTraits<RawT>::matches(brush->getType());
}

template <typename T>
  requires StaticTypedBrush<T>
[[nodiscard]] inline T *asBrush(IBrush *brush) noexcept {
  return isBrush<T>(brush) ? static_cast<T *>(brush) : nullptr;
}

template <typename T>
  requires StaticTypedBrush<T>
[[nodiscard]] inline const std::remove_const_t<T> *
asBrush(const IBrush *brush) noexcept {
  using RawT = std::remove_cv_t<T>;
  return isBrush<RawT>(brush) ? static_cast<const RawT *>(brush) : nullptr;
}

} // namespace MapEditor::Brushes
