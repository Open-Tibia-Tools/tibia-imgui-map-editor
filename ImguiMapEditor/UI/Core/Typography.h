#pragma once

#include "UI/Core/ImGuiContextData.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <imgui.h>

namespace MapEditor::UI::Typography {

// Editor-wide 3-role typography standard (single font family: Verdana).
// Every role is strictly within +/- ROLE_DELTA (2.0 pt) of the global base size:
//   Small = Base - 2.0f  (footnotes, secondary metadata/hints, creature HUD labels)
//   Body  = Base         (default: readable text, menus, toolbars, buttons, inputs, tables, tabs)
//   Title = Base + 2.0f  (rare primary titles only)
enum class Role : uint8_t {
    Small,
    Body,
    Title,
};

enum class Weight : uint8_t {
    Regular,
    Bold,
};

inline constexpr float DEFAULT_BASE_SIZE = 15.0f;
inline constexpr float MIN_BASE_SIZE = 12.0f;
inline constexpr float MAX_BASE_SIZE = 20.0f;
inline constexpr float ROLE_DELTA = 2.0f;

static_assert(ImGuiContextData::kDefaultTypographyBaseSize == DEFAULT_BASE_SIZE,
              "ImGuiContextData default typography base size must match Typography::DEFAULT_BASE_SIZE");

inline void setBoldFont(ImFont* font) noexcept {
    if (auto* ctx = tryGetImGuiContextData()) {
        ctx->typography_bold_font = font;
    }
}

[[nodiscard]] inline ImFont* getBoldFont() noexcept {
    if (const auto* ctx = tryGetImGuiContextData()) {
        return ctx->typography_bold_font;
    }
    return nullptr;
}

[[nodiscard]] inline ImFont* resolveFont(Weight weight) noexcept {
    if (weight == Weight::Bold) {
        if (ImFont* bold = getBoldFont(); bold != nullptr) {
            return bold;
        }
    }
    if (ImGui::GetCurrentContext() != nullptr) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.FontDefault != nullptr) {
            return io.FontDefault;
        }
        if (io.Fonts != nullptr && !io.Fonts->Fonts.empty()) {
            return io.Fonts->Fonts[0];
        }
    }
    return nullptr;
}

[[nodiscard]] inline float clampBaseSize(float size) noexcept {
    if (!std::isfinite(size)) {
        return DEFAULT_BASE_SIZE;
    }
    return std::clamp(size, MIN_BASE_SIZE, MAX_BASE_SIZE);
}

[[nodiscard]] inline float getBaseSize() noexcept {
    if (const auto* ctx = tryGetImGuiContextData()) {
        return ctx->typography_base_size;
    }
    return DEFAULT_BASE_SIZE;
}

inline void setBaseSize(float size) noexcept {
    const float clamped = clampBaseSize(size);
    if (auto* ctx = tryGetImGuiContextData()) {
        ctx->typography_base_size = clamped;
    }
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
    explicit ScopedFont(Role role, Weight weight = Weight::Regular) noexcept {
        if (ImGui::GetCurrentContext() != nullptr && ImGui::GetFont() != nullptr) {
            ImGui::PushFont(resolveFont(weight), getSize(role));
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
