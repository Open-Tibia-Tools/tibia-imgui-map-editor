#include "UI/Core/Theme.h"

// ============================================================================
// Light Rounded Theme
// ============================================================================
void ApplyLightRoundedTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.WindowRounding    = 3.f;
    style.ChildRounding     = 3.f;
    style.PopupRounding     = 3.f;
    style.FrameRounding     = 3.f;
    style.GrabRounding      = 3.f;
    style.TabRounding       = 3.f;
    style.ScrollbarRounding = 9.f;

    style.Alpha         = 1.0f;
    style.DisabledAlpha = 0.60f;
    style.WindowPadding     = ImVec2(9.1f, 8.0f);
    style.WindowBorderSize  = 0.0f;
    style.WindowMinSize     = ImVec2(20.0f, 32.0f);
    style.WindowTitleAlign  = ImVec2(0.5f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_Left;
    style.ChildBorderSize   = 1.0f;
    style.PopupBorderSize   = 0.0f;
    style.FramePadding      = ImVec2(2.1f, 1.0f);
    style.FrameBorderSize   = 0.0f;
    style.ItemSpacing       = ImVec2(3.3f, 3.7f);
    style.ItemInnerSpacing  = ImVec2(3.2f, 4.0f);
    style.CellPadding       = ImVec2(2.8f, 1.0f);
    style.IndentSpacing     = 9.2f;
    style.ColumnsMinSpacing = 6.3f;
    style.ScrollbarSize     = 15.5f;
    style.GrabMinSize       = 10.9f;
    style.TabBorderSize     = 1.0f;
    style.ColorButtonPosition = ImGuiDir_Right;
    style.ButtonTextAlign     = ImVec2(0.5f, 0.5f);
    style.SelectableTextAlign = ImVec2(0.0f, 0.5f);

    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.60f, 0.60f, 0.60f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.96f, 0.95f, 0.95f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(1.00f, 1.00f, 1.00f, 0.98f);
    colors[ImGuiCol_Border]                = ImVec4(0.00f, 0.00f, 0.00f, 0.30f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.26f, 0.59f, 0.98f, 0.40f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.96f, 0.96f, 0.96f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.82f, 0.82f, 0.82f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(1.00f, 1.00f, 1.00f, 0.51f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.98f, 0.98f, 0.98f, 0.53f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.69f, 0.69f, 0.69f, 0.80f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.49f, 0.49f, 0.49f, 0.80f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.49f, 0.49f, 0.49f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.26f, 0.59f, 0.98f, 0.78f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.46f, 0.54f, 0.80f, 0.60f);
    colors[ImGuiCol_Button]                = ImVec4(0.26f, 0.59f, 0.98f, 0.40f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.06f, 0.53f, 0.98f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.26f, 0.59f, 0.98f, 0.31f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_Separator]             = ImVec4(0.39f, 0.39f, 0.39f, 0.62f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.14f, 0.44f, 0.80f, 0.78f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.14f, 0.44f, 0.80f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.35f, 0.35f, 0.35f, 0.17f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(0.26f, 0.59f, 0.98f, 0.95f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.76f, 0.80f, 0.84f, 0.93f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.59f, 0.73f, 0.88f, 1.00f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.92f, 0.93f, 0.93f, 0.99f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.74f, 0.82f, 0.91f, 1.00f);
    colors[ImGuiCol_PlotLines]             = ImVec4(0.39f, 0.39f, 0.39f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(1.00f, 0.43f, 0.35f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(1.00f, 0.45f, 0.00f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.78f, 0.87f, 0.98f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.57f, 0.57f, 0.64f, 1.00f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.68f, 0.68f, 0.74f, 1.00f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(0.30f, 0.30f, 0.30f, 0.09f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(0.26f, 0.59f, 0.98f, 0.35f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(0.26f, 0.59f, 0.98f, 0.95f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(0.70f, 0.70f, 0.70f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.20f, 0.20f, 0.20f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.20f, 0.20f, 0.20f, 0.35f);
}

// ============================================================================
// Shades of Gray Theme
// ============================================================================
void ApplyShadesOfGrayTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.Alpha         = 1.0f;
    style.DisabledAlpha = 0.60f;
    style.WindowRounding = 0.0f;

    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.50f, 0.50f, 0.50f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.95f, 0.95f, 0.95f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.95f, 0.95f, 0.95f, 1.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.60f, 0.60f, 0.60f, 1.00f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.00f, 0.47f, 0.84f, 0.20f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.00f, 0.47f, 0.84f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.04f, 0.04f, 0.04f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.16f, 0.29f, 0.48f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.00f, 0.00f, 0.00f, 0.51f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.69f, 0.69f, 0.69f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.00f, 0.00f, 0.00f, 0.20f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.00f, 0.00f, 0.00f, 0.50f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.69f, 0.69f, 0.69f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.00f, 0.00f, 0.00f, 0.50f);
    colors[ImGuiCol_Button]                = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.00f, 0.47f, 0.84f, 0.20f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.00f, 0.47f, 0.84f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.00f, 0.47f, 0.84f, 0.20f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.00f, 0.47f, 0.84f, 1.00f);
    colors[ImGuiCol_Separator]             = ImVec4(0.43f, 0.43f, 0.50f, 0.50f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.10f, 0.40f, 0.75f, 0.78f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.26f, 0.59f, 0.98f, 0.20f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(0.26f, 0.59f, 0.98f, 0.95f);
    colors[ImGuiCol_PlotLines]             = ImVec4(0.61f, 0.61f, 0.61f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(1.00f, 0.43f, 0.35f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(1.00f, 0.60f, 0.00f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.31f, 0.31f, 0.35f, 1.00f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.23f, 0.23f, 0.25f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.75f, 0.75f, 0.80f, 1.00f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.56f, 0.56f, 0.60f, 0.15f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(0.26f, 0.59f, 0.98f, 0.35f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(1.00f, 1.00f, 0.00f, 0.90f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.80f, 0.80f, 0.80f, 0.35f);

    colors[ImGuiCol_TitleBg]           = ImVec4(0.18f, 0.35f, 0.58f, 0.86f);
    colors[ImGuiCol_TitleBgActive]     = ImVec4(0.20f, 0.41f, 0.68f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]  = ImVec4(0.07f, 0.10f, 0.15f, 0.97f);
    colors[ImGuiCol_Tab]               = ImVec4(0.78f, 0.79f, 0.81f, 0.86f);
    colors[ImGuiCol_TabHovered]        = ImVec4(0.66f, 0.73f, 0.81f, 0.80f);
    colors[ImGuiCol_TabActive]         = ImVec4(0.59f, 0.70f, 0.84f, 1.00f);
    colors[ImGuiCol_TabUnfocused]      = ImVec4(0.64f, 0.74f, 0.86f, 0.97f);
    colors[ImGuiCol_TabUnfocusedActive]= ImVec4(0.70f, 0.80f, 0.93f, 1.00f);

    ThemeHelpers::ApplySaturationMultiplier(style, 0.21f, style);
    ThemeHelpers::ApplyValueMultiplierBg(style, 1.0f, style);
    ThemeHelpers::ApplyValueMultiplierFront(style, 1.0f, style);
}

// ============================================================================
// Microsoft Style Theme
// ============================================================================
void ApplyMicrosoftStyleTheme() {
    ApplyShadesOfGrayTheme();

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding     = ImVec2(4.0f, 6.0f);
    style.WindowBorderSize  = 0.0f;
    style.WindowMinSize     = ImVec2(32.0f, 32.0f);
    style.WindowTitleAlign  = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_Left;
    style.ChildRounding     = 0.0f;
    style.ChildBorderSize   = 1.0f;
    style.PopupRounding     = 0.0f;
    style.PopupBorderSize   = 1.0f;
    style.FramePadding      = ImVec2(8.0f, 4.0f);
    style.FrameRounding     = 0.0f;
    style.FrameBorderSize   = 1.0f;
    style.ItemSpacing       = ImVec2(8.0f, 6.0f);
    style.ItemInnerSpacing  = ImVec2(8.0f, 6.0f);
    style.CellPadding       = ImVec2(4.0f, 2.0f);
    style.IndentSpacing     = 20.0f;
    style.ColumnsMinSpacing = 6.0f;
    style.ScrollbarSize     = 20.0f;
    style.ScrollbarRounding = 0.0f;
    style.GrabMinSize       = 5.0f;
    style.GrabRounding      = 0.0f;
    style.TabRounding       = 4.0f;
    style.TabBorderSize     = 0.0f;
    style.ColorButtonPosition = ImGuiDir_Right;
    style.ButtonTextAlign     = ImVec2(0.5f, 0.5f);
    style.SelectableTextAlign = ImVec2(0.0f, 0.0f);
}

// ============================================================================
// White Is White Theme
// ============================================================================
void ApplyWhiteIsWhiteTheme() {
    ApplyShadesOfGrayTheme();

    ImGuiStyle& style = ImGui::GetStyle();
    ThemeHelpers::ApplyValueMultiplierFront(style, 0.94f, style);
    ThemeHelpers::ApplyValueMultiplierBg(style, 7.f, style);
    ThemeHelpers::ApplyValueMultiplierFrameBg(style, 0.91f, style);
    style.Colors[ImGuiCol_FrameBg] = ThemeHelpers::ColorSetValue(style.Colors[ImGuiCol_FrameBg], 0.99f);
    style.FrameBorderSize = 1.f;
    style.FrameRounding   = 3.f;
}

// ============================================================================
// Black Is Black Theme
// ============================================================================
void ApplyBlackIsBlackTheme() {
    ApplySoDarkTheme(0.548f);

    ImGuiStyle& style = ImGui::GetStyle();
    ThemeHelpers::ApplyValueMultiplierFront(style, 1.356f, style);
    ThemeHelpers::ApplyValueMultiplierBg(style, 0.f, style);
    ThemeHelpers::ApplyValueMultiplierFrameBg(style, 1.12f, style);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(27.f / 255.f, 27.f / 255.f, 27.f / 255.f, 231.f / 255.f);
    style.Colors[ImGuiCol_Header]  = ImVec4(0.25f, 0.25f, 0.25f, 1.f);
}

