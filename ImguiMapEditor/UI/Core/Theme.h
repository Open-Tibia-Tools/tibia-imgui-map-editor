#pragma once

#include <algorithm>
#include <cmath>
#include <ranges>
#include <imgui.h>
#include <string>
#include <iterator>
#include <functional>

// ============================================================================
// Semantic Colors — universal across all themes
// ============================================================================
namespace SemanticColors {
    // State indicators
    inline constexpr ImVec4 MODIFIED     { 1.00f, 0.80f, 0.00f, 1.00f };
    inline constexpr ImVec4 SAVED        { 0.20f, 0.80f, 0.20f, 1.00f };
    inline constexpr ImVec4 DANGER       { 0.90f, 0.30f, 0.30f, 1.00f };
    inline constexpr ImVec4 WARNING      { 0.90f, 0.70f, 0.20f, 1.00f };
    inline constexpr ImVec4 INFO         { 0.20f, 0.50f, 0.90f, 1.00f };
    inline constexpr ImVec4 GOLD         { 1.00f, 0.80f, 0.00f, 1.00f };

    // Text roles
    inline constexpr ImVec4 LABEL        { 0.55f, 0.58f, 0.62f, 1.00f };
    inline constexpr ImVec4 VALUE        { 0.95f, 0.95f, 0.95f, 1.00f };
    inline constexpr ImVec4 EMPTY        { 0.40f, 0.42f, 0.45f, 1.00f };
    inline constexpr ImVec4 HEADER_TEXT  { 0.85f, 0.88f, 0.92f, 1.00f };
    inline constexpr ImVec4 MUTED        { 0.67f, 0.70f, 0.75f, 1.00f };

    // Pulse/Glow base
    inline constexpr ImVec4 PULSE_BASE   { 0.60f, 0.50f, 0.00f, 1.00f };

    // Misc
    inline constexpr float DISABLED_ALPHA = 0.5f;

    namespace detail {
        constexpr ImVec4 ClampRgb(const ImVec4& c) {
            return ImVec4(std::clamp(c.x, 0.0f, 1.0f),
                          std::clamp(c.y, 0.0f, 1.0f),
                          std::clamp(c.z, 0.0f, 1.0f),
                          std::clamp(c.w, 0.0f, 1.0f));
        }

        inline float LinearizeSrgb(float channel) {
            const float c = std::clamp(channel, 0.0f, 1.0f);
            return (c <= 0.04045f) ? (c / 12.92f)
                                   : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }

        constexpr ImVec4 BlendRgb(const ImVec4& base, const ImVec4& overlay,
                                  float weight, float out_alpha) {
            const float t = std::clamp(weight, 0.0f, 1.0f);
            const ImVec4 b = ClampRgb(base);
            const ImVec4 o = ClampRgb(overlay);
            return ImVec4(b.x + (o.x - b.x) * t,
                          b.y + (o.y - b.y) * t,
                          b.z + (o.z - b.z) * t,
                          std::clamp(out_alpha, 0.0f, 1.0f));
        }

        inline ImVec4 SampleStyleColor(ImGuiCol idx, const ImVec4& fallback) {
            return ImGui::GetCurrentContext() ? ImGui::GetStyleColorVec4(idx) : fallback;
        }

        inline ImVec4 CompositeOver(const ImVec4& bg, const ImVec4& fg) {
            const ImVec4 c = ClampRgb(fg);
            return (c.w < 1.0f) ? BlendRgb(bg, c, c.w, 1.0f)
                                : ImVec4(c.x, c.y, c.z, 1.0f);
        }
    } // namespace detail

    // Helpers for deriving hover/active variants
    constexpr ImVec4 Lighten(const ImVec4& c, float amount = 0.12f) {
        return ImVec4(std::clamp(c.x + amount, 0.0f, 1.0f),
                      std::clamp(c.y + amount, 0.0f, 1.0f),
                      std::clamp(c.z + amount, 0.0f, 1.0f), c.w);
    }
    constexpr ImVec4 Darken(const ImVec4& c, float amount = 0.12f) {
        return ImVec4(std::clamp(c.x - amount, 0.0f, 1.0f),
                      std::clamp(c.y - amount, 0.0f, 1.0f),
                      std::clamp(c.z - amount, 0.0f, 1.0f), c.w);
    }

    // WCAG 2.x relative luminance & contrast ratio helpers
    [[nodiscard]] inline float RelativeLuminance(const ImVec4& color) {
        return 0.2126f * detail::LinearizeSrgb(color.x) +
               0.7152f * detail::LinearizeSrgb(color.y) +
               0.0722f * detail::LinearizeSrgb(color.z);
    }

    [[nodiscard]] inline float ContrastRatio(const ImVec4& a, const ImVec4& b) {
        const float la = RelativeLuminance(a);
        const float lb = RelativeLuminance(b);
        const float lighter = std::max(la, lb);
        const float darker = std::min(la, lb);
        return (lighter + 0.05f) / (darker + 0.05f);
    }

    // Theme-adaptive text & surface colors (WCAG >= 4.5:1 across all light & dark themes)
    [[nodiscard]] inline bool IsLightTheme() {
        const ImVec4 bg = detail::SampleStyleColor(
            ImGuiCol_WindowBg, ImVec4{ 0.12f, 0.12f, 0.12f, 1.00f });
        return RelativeLuminance(bg) > 0.5f;
    }

    inline ImVec4 TextPrimary() {
        return detail::SampleStyleColor(
            ImGuiCol_Text, ImVec4{ 0.95f, 0.95f, 0.95f, 1.00f });
    }
    inline ImVec4 TextDim() {
        return detail::SampleStyleColor(
            ImGuiCol_TextDisabled, ImVec4{ 0.55f, 0.58f, 0.62f, 1.00f });
    }

    [[nodiscard]] inline ImVec4 SuccessText() {
        return IsLightTheme()
            ? ImVec4{ 0.06f, 0.43f, 0.11f, 1.00f }
            : ImVec4{ 0.40f, 0.88f, 0.48f, 1.00f };
    }

    [[nodiscard]] inline ImVec4 WarningText() {
        return IsLightTheme()
            ? ImVec4{ 0.54f, 0.31f, 0.00f, 1.00f }
            : ImVec4{ 0.98f, 0.78f, 0.28f, 1.00f };
    }

    [[nodiscard]] inline ImVec4 DangerText() {
        return IsLightTheme()
            ? ImVec4{ 0.70f, 0.11f, 0.11f, 1.00f }
            : ImVec4{ 1.00f, 0.62f, 0.60f, 1.00f };
    }

    [[nodiscard]] inline ImVec4 InfoText() {
        return IsLightTheme()
            ? ImVec4{ 0.08f, 0.34f, 0.72f, 1.00f }
            : ImVec4{ 0.54f, 0.80f, 1.00f, 1.00f };
    }

    [[nodiscard]] inline ImVec4 HeaderText() {
        const ImVec4 primary = TextPrimary();
        const ImVec4 emphasized = IsLightTheme()
            ? Darken(primary, 0.04f)
            : Lighten(primary, 0.08f);
        return ImVec4(emphasized.x, emphasized.y, emphasized.z,
                      std::max(primary.w, 0.95f));
    }

    [[nodiscard]] inline ImVec4 MutedText() {
        return TextDim();
    }

    [[nodiscard]] inline ImVec4 AccentButtonText(const ImVec4& bg) {
        constexpr ImVec4 kWhite{ 1.00f, 1.00f, 1.00f, 1.00f };
        constexpr ImVec4 kNearBlack{ 0.08f, 0.08f, 0.10f, 1.00f };

        ImVec4 effective_bg = detail::ClampRgb(bg);
        if (effective_bg.w < 1.0f) {
            const ImVec4 win_bg = detail::SampleStyleColor(
                ImGuiCol_WindowBg, ImVec4{ 0.12f, 0.12f, 0.12f, 1.00f });
            effective_bg = detail::BlendRgb(win_bg, effective_bg, effective_bg.w, 1.0f);
        }

        const float white_contrast = ContrastRatio(effective_bg, kWhite);
        const float dark_contrast = ContrastRatio(effective_bg, kNearBlack);
        return (white_contrast >= dark_contrast) ? kWhite : kNearBlack;
    }

    [[nodiscard]] inline ImVec4 FieldTint(const ImVec4& semantic_accent,
                                          float alpha = 0.20f) {
        const ImVec4 win_bg = detail::SampleStyleColor(
            ImGuiCol_WindowBg, ImVec4{ 0.12f, 0.12f, 0.12f, 1.00f });
        ImVec4 frame_bg = detail::ClampRgb(detail::SampleStyleColor(
            ImGuiCol_FrameBg, ImVec4{ 0.20f, 0.20f, 0.20f, 1.00f }));
        if (frame_bg.w < 1.0f) {
            frame_bg = detail::BlendRgb(win_bg, frame_bg, frame_bg.w, 1.0f);
        }
        return detail::BlendRgb(frame_bg, semantic_accent, alpha, 1.0f);
    }

    [[nodiscard]] inline ImVec4 BadgeBg(const ImVec4& semantic_accent) {
        const ImVec4 win_bg = detail::ClampRgb(detail::SampleStyleColor(
            ImGuiCol_WindowBg, ImVec4{ 0.12f, 0.12f, 0.12f, 1.00f }));
        const ImVec4 accent = detail::ClampRgb(semantic_accent);
        if (IsLightTheme()) {
            return detail::BlendRgb(win_bg, accent, 0.14f, 1.0f);
        }
        // Slightly recess lighter dark surfaces (e.g. Darcula) so semantic badge
        // text maintains >= 4.5:1 contrast across every dark theme.
        const ImVec4 base = (RelativeLuminance(win_bg) > 0.035f)
            ? Darken(win_bg, 0.05f)
            : win_bg;
        const float weight = (RelativeLuminance(accent) > 0.30f) ? 0.14f : 0.20f;
        return detail::BlendRgb(base, accent, weight, 1.0f);
    }

    // Readable muted text guaranteed >= 4.5:1 WCAG AA contrast inside tinted
    // BadgeBg / FieldTint pills and tooltip cards across all 16 themes.
    [[nodiscard]] inline ImVec4 BadgeMutedText() {
        constexpr float kTargetContrast = 4.7f;
        const ImVec4 win_bg = detail::ClampRgb(detail::SampleStyleColor(
            ImGuiCol_WindowBg, ImVec4{ 0.12f, 0.12f, 0.12f, 1.00f }));
        const ImVec4 opaque_bg(win_bg.x, win_bg.y, win_bg.z, 1.0f);
        const bool light = IsLightTheme();
        const ImVec4 eff_primary = detail::CompositeOver(opaque_bg, TextPrimary());
        ImVec4 candidate = detail::BlendRgb(eff_primary, opaque_bg, 0.28f, 1.0f);

        const ImVec4 ref_badge = BadgeBg(light ? INFO : WARNING);
        const ImVec4 ref_field = FieldTint(MUTED, 0.10f);
        const ImVec4 ref_card = light
            ? ImVec4{ 235.0f / 255.0f, 236.0f / 255.0f, 240.0f / 255.0f, 1.0f }
            : ImVec4{  24.0f / 255.0f,  26.0f / 255.0f,  30.0f / 255.0f, 1.0f };

        auto pickWorst = [light](const ImVec4& a, const ImVec4& b) {
            const float la = RelativeLuminance(a);
            const float lb = RelativeLuminance(b);
            return light ? ((la < lb) ? a : b) : ((la > lb) ? a : b);
        };
        const ImVec4 worst_surface =
            pickWorst(pickWorst(opaque_bg, ref_badge), pickWorst(ref_field, ref_card));

        auto adjustToward = [&](const ImVec4& from, const ImVec4& toward) {
            if (ContrastRatio(from, worst_surface) >= kTargetContrast) {
                return from;
            }
            float lo = 0.0f;
            float hi = 1.0f;
            for (int i = 0; i < 10; ++i) {
                const float mid = 0.5f * (lo + hi);
                if (ContrastRatio(detail::BlendRgb(from, toward, mid, 1.0f),
                                  worst_surface) >= kTargetContrast) {
                    hi = mid;
                } else {
                    lo = mid;
                }
            }
            return detail::BlendRgb(from, toward, hi, 1.0f);
        };

        candidate = adjustToward(candidate, eff_primary);
        if (ContrastRatio(candidate, worst_surface) < kTargetContrast) {
            const ImVec4 extreme = light
                ? ImVec4{ 0.04f, 0.04f, 0.05f, 1.00f }
                : ImVec4{ 0.96f, 0.96f, 0.98f, 1.00f };
            candidate = adjustToward(candidate, extreme);
        }
        return candidate;
    }

    // Recessed tinted fill for ImGui::ProgressBar so overlaid ImGuiCol_Text
    // maintains >= 4.5:1 WCAG AA contrast across all 16 themes.
    [[nodiscard]] inline ImVec4 ProgressBarFill(const ImVec4& accent = INFO) {
        constexpr float kTargetContrast = 4.7f;
        const bool light = IsLightTheme();
        const ImVec4 text_col = detail::ClampRgb(TextPrimary());
        const ImVec4 base_fill = FieldTint(accent, light ? 0.28f : 0.40f);
        auto textContrast = [&](const ImVec4& fill) {
            const ImVec4 eff_text = detail::CompositeOver(fill, text_col);
            return ContrastRatio(eff_text, fill);
        };
        if (textContrast(base_fill) >= kTargetContrast) {
            return base_fill;
        }
        const ImVec4 recess = light
            ? ImVec4{ 0.97f, 0.97f, 0.97f, 1.00f }
            : ImVec4{ 0.04f, 0.04f, 0.06f, 1.00f };
        float lo = 0.0f;
        float hi = 1.0f;
        for (int i = 0; i < 10; ++i) {
            const float mid = 0.5f * (lo + hi);
            const ImVec4 cand = detail::BlendRgb(base_fill, recess, mid, 1.0f);
            if (textContrast(cand) >= kTargetContrast) {
                hi = mid;
            } else {
                lo = mid;
            }
        }
        return detail::BlendRgb(base_fill, recess, hi, 1.0f);
    }
} // namespace SemanticColors

// ============================================================================
// Theme selection
// ============================================================================
#include "Core/ThemeType.h"

struct ThemeInfo {
    ThemeType type;
    const char* name;
    const char* description;
    ImVec4 preview_color;
};

constexpr ThemeInfo AVAILABLE_THEMES[] = {
    { ThemeType::DocumentLight, "Document Light", "Warm parchment and ink", {0.96f, 0.94f, 0.89f, 1.0f} },
    { ThemeType::DocumentDark, "Document Dark", "Inkwell and candlelight", {0.11f, 0.10f, 0.08f, 1.0f} },
    { ThemeType::DocumentMidnight, "Document Midnight", "Warm charcoal and power-tool orange", {0.08f, 0.07f, 0.04f, 1.0f} },
    { ThemeType::MaterialFlat, "Material Flat", "Material Design flat style", {0.17f, 0.19f, 0.24f, 1.0f} },
    { ThemeType::PhotoshopStyle, "Photoshop", "Adobe Photoshop inspired", {0.18f, 0.18f, 0.18f, 1.0f} },
    { ThemeType::Cherry, "Cherry", "Dark cherry blossom", {0.13f, 0.14f, 0.17f, 1.0f} },
    { ThemeType::Darcula, "Darcula", "JetBrains Darcula inspired", {0.24f, 0.25f, 0.25f, 1.0f} },
    { ThemeType::DarculaDarker, "Darcula Darker", "Darker Darcula variant", {0.14f, 0.12f, 0.12f, 1.0f} },
    { ThemeType::LightRounded, "Light Rounded", "Clean light with rounded corners", {0.96f, 0.95f, 0.95f, 1.0f} },
    { ThemeType::SoDarkAccentBlue, "So Dark (Blue)", "Deep dark with blue accents", {0.10f, 0.10f, 0.10f, 1.0f} },
    { ThemeType::SoDarkAccentYellow, "So Dark (Yellow)", "Deep dark with yellow accents", {0.10f, 0.10f, 0.10f, 1.0f} },
    { ThemeType::SoDarkAccentRed, "So Dark (Red)", "Deep dark with red accents", {0.10f, 0.10f, 0.10f, 1.0f} },
    { ThemeType::ShadesOfGray, "Shades of Gray", "Desaturated professional gray", {0.95f, 0.95f, 0.95f, 1.0f} },
    { ThemeType::MicrosoftStyle, "Microsoft", "Microsoft Fluent inspired", {0.95f, 0.95f, 0.95f, 1.0f} },
    { ThemeType::WhiteIsWhite, "White Is White", "High contrast white", {1.0f, 1.0f, 1.0f, 1.0f} },
    { ThemeType::BlackIsBlack, "Black Is Black", "True black with blue accents", {0.0f, 0.0f, 0.0f, 1.0f} },
};

constexpr size_t THEME_COUNT = std::size(AVAILABLE_THEMES);

inline const char* GetThemeName(ThemeType type) {
    const auto it = std::ranges::find(AVAILABLE_THEMES, type, &ThemeInfo::type);
    if (it != std::end(AVAILABLE_THEMES)) {
        return it->name;
    }
    return "Unknown";
}

// ============================================================================
// Theme helper functions (from hello_imgui)
// ============================================================================
namespace ThemeHelpers {
    enum class ColorCategory { Bg, Front, Text, FrameBg };

    inline ColorCategory GetColorCategory(ImGuiCol_ col) {
        if (col == ImGuiCol_FrameBg) return ColorCategory::FrameBg;
        if (col == ImGuiCol_WindowBg || col == ImGuiCol_ChildBg || col == ImGuiCol_PopupBg)
            return ColorCategory::Bg;
        if (col == ImGuiCol_Text || col == ImGuiCol_TextDisabled)
            return ColorCategory::Text;
        return ColorCategory::Front;
    }

    inline void ApplyHue(ImGuiStyle& style, float hue) {
        for (int i = 0; i < ImGuiCol_COUNT; i++) {
            ImVec4& col = style.Colors[i];
            float h, s, v;
            ImGui::ColorConvertRGBtoHSV(col.x, col.y, col.z, h, s, v);
            h = hue;
            ImGui::ColorConvertHSVtoRGB(h, s, v, col.x, col.y, col.z);
        }
    }

    inline void ApplySaturationMultiplier(ImGuiStyle& style, float sat_mul, const ImGuiStyle& ref) {
        for (int i = 0; i < ImGuiCol_COUNT; i++) {
            ImVec4& col = style.Colors[i];
            const ImVec4& col_ref = ref.Colors[i];
            float h, s, v;
            ImGui::ColorConvertRGBtoHSV(col.x, col.y, col.z, h, s, v);
            float h_ref, s_ref, v_ref;
            ImGui::ColorConvertRGBtoHSV(col_ref.x, col_ref.y, col_ref.z, h_ref, s_ref, v_ref);
            s = s_ref * sat_mul;
            ImGui::ColorConvertHSVtoRGB(h, s, v, col.x, col.y, col.z);
        }
    }

    inline void ApplyValueMultiplier(ImGuiStyle& style, float val_mul, const ImGuiStyle& ref, ColorCategory cat) {
        for (int i = 0; i < ImGuiCol_COUNT; i++) {
            if (GetColorCategory(static_cast<ImGuiCol_>(i)) == cat) {
                ImVec4& col = style.Colors[i];
                const ImVec4& col_ref = ref.Colors[i];
                float h, s, v;
                ImGui::ColorConvertRGBtoHSV(col.x, col.y, col.z, h, s, v);
                float h_ref, s_ref, v_ref;
                ImGui::ColorConvertRGBtoHSV(col_ref.x, col_ref.y, col_ref.z, h_ref, s_ref, v_ref);
                v = v_ref * val_mul;
                ImGui::ColorConvertHSVtoRGB(h, s, v, col.x, col.y, col.z);
            }
        }
    }

    inline void ApplyValueMultiplierFront(ImGuiStyle& s, float m, const ImGuiStyle& r) {
        ApplyValueMultiplier(s, m, r, ColorCategory::Front);
    }
    inline void ApplyValueMultiplierBg(ImGuiStyle& s, float m, const ImGuiStyle& r) {
        ApplyValueMultiplier(s, m, r, ColorCategory::Bg);
    }
    inline void ApplyValueMultiplierText(ImGuiStyle& s, float m, const ImGuiStyle& r) {
        ApplyValueMultiplier(s, m, r, ColorCategory::Text);
    }
    inline void ApplyValueMultiplierFrameBg(ImGuiStyle& s, float m, const ImGuiStyle& r) {
        ApplyValueMultiplier(s, m, r, ColorCategory::FrameBg);
    }

    inline ImVec4 ColorValueMultiply(ImVec4 col, float val_mul) {
        float h, s, v;
        ImGui::ColorConvertRGBtoHSV(col.x, col.y, col.z, h, s, v);
        v *= val_mul;
        ImGui::ColorConvertHSVtoRGB(h, s, v, col.x, col.y, col.z);
        return col;
    }

    inline ImVec4 ColorSetValue(ImVec4 col, float value) {
        float h, s, v;
        ImGui::ColorConvertRGBtoHSV(col.x, col.y, col.z, h, s, v);
        v = value;
        ImGui::ColorConvertHSVtoRGB(h, s, v, col.x, col.y, col.z);
        return col;
    }
} // namespace ThemeHelpers


void ApplySoDarkTheme(float hue);
void ApplyMaterialFlatTheme();
void ApplyPhotoshopTheme();
void ApplyCherryTheme();
void ApplyDarculaTheme(
    float rounding = 1.f,
    float hue = -1.f,
    float saturation_multiplier = 1.f,
    float value_multiplier_front = 1.f,
    float value_multiplier_bg = 1.f,
    float alpha_bg_transparency = 1.f);
void ApplyDarculaDarkerTheme();
void ApplyLightRoundedTheme();
void ApplyShadesOfGrayTheme();
void ApplyMicrosoftStyleTheme();
void ApplyWhiteIsWhiteTheme();
void ApplyBlackIsBlackTheme();
void ApplyDocumentMidnight();
void ApplyDocumentDarkTheme();
void ApplyDocumentLightTheme();
void ApplyTheme(ThemeType type);

