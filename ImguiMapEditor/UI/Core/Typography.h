#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>

namespace MapEditor::UI::Typography {

// Editor-wide 3-role typography standard (single font family: Verdana).
// Every role is strictly within +/- ROLE_DELTA (2.0 pt) of the global base size:
//   Small = Base - 2.0f  (footnotes, secondary metadata/hints, less important info)
//   Body  = Base         (default: readable text, menus, toolbars, buttons, inputs, tables, tabs)
//   Title = Base + 2.0f  (rare primary titles only)
enum class Role : uint8_t {
    Small,
    Body,
    Title,
};

inline constexpr float DEFAULT_BASE_SIZE = 15.0f;
inline constexpr float MIN_BASE_SIZE = 12.0f;
inline constexpr float MAX_BASE_SIZE = 20.0f;
inline constexpr float ROLE_DELTA = 2.0f;

namespace detail {

[[nodiscard]] inline float& baseSizeStorage() noexcept {
    static float base_size = DEFAULT_BASE_SIZE;
    return base_size;
}

} // namespace detail

[[nodiscard]] inline float clampBaseSize(float size) noexcept {
    if (!std::isfinite(size)) {
        return DEFAULT_BASE_SIZE;
    }
    return std::clamp(size, MIN_BASE_SIZE, MAX_BASE_SIZE);
}

[[nodiscard]] inline float getBaseSize() noexcept {
    return detail::baseSizeStorage();
}

inline void setBaseSize(float size) noexcept {
    const float clamped = clampBaseSize(size);
    detail::baseSizeStorage() = clamped;
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGuiStyle& style = ImGui::GetStyle();
        // Dear ImGui 1.93.1 restores style.FontSizeBase on PopFont()/EndFrame(),
        // so updating _NextFrameFontSizeBase guarantees immediate next-frame application
        // even when called mid-frame (matches ImGui::ShowStyleEditor).
        style.FontSizeBase = clamped;
        style._NextFrameFontSizeBase = clamped;
    }
}

[[nodiscard]] inline float getSize(Role role) noexcept {
    const float base = getBaseSize();
    switch (role) {
        case Role::Small:
            return base - ROLE_DELTA;
        case Role::Title:
            return base + ROLE_DELTA;
        case Role::Body:
        default:
            return base;
    }
}

// RAII font role guard using Dear ImGui 1.93.1 dynamic unscaled font sizing.
// Dear ImGui automatically applies style.FontScaleMain and style.FontScaleDpi.
class ScopedFont {
public:
    explicit ScopedFont(Role role) noexcept {
        if (ImGui::GetCurrentContext() != nullptr && ImGui::GetFont() != nullptr) {
            ImGui::PushFont(nullptr, getSize(role));
            pushed_ = true;
        }
    }

    ~ScopedFont() noexcept {
        if (pushed_ && ImGui::GetCurrentContext() != nullptr) {
            ImGui::PopFont();
        }
    }

    ScopedFont(const ScopedFont&) = delete;
    ScopedFont& operator=(const ScopedFont&) = delete;
    ScopedFont(ScopedFont&&) = delete;
    ScopedFont& operator=(ScopedFont&&) = delete;

private:
    bool pushed_ = false;
};

} // namespace MapEditor::UI::Typography
