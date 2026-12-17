#include "UI/Core/Theme.h"

// ============================================================================
// SoDark Theme (parameterized by hue)
// ============================================================================
void ApplySoDarkTheme(float hue) {
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.50f, 0.50f, 0.50f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.10f, 0.10f, 0.10f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.19f, 0.19f, 0.19f, 0.92f);
    colors[ImGuiCol_Border]                = ImVec4(0.39f, 0.39f, 0.39f, 0.59f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.24f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.25f, 0.25f, 0.25f, 0.54f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.19f, 0.19f, 0.19f, 0.54f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.20f, 0.22f, 0.23f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.06f, 0.06f, 0.06f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.14f, 0.14f, 0.14f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.05f, 0.05f, 0.05f, 0.54f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.34f, 0.34f, 0.34f, 0.54f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.40f, 0.40f, 0.40f, 0.54f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.56f, 0.56f, 0.56f, 0.54f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.33f, 0.67f, 0.86f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.34f, 0.34f, 0.34f, 0.54f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.56f, 0.56f, 0.56f, 0.54f);
    colors[ImGuiCol_Button]                = ImVec4(0.30f, 0.30f, 0.30f, 0.54f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.19f, 0.19f, 0.19f, 0.54f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.20f, 0.22f, 0.23f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.00f, 0.00f, 0.00f, 0.52f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.00f, 0.00f, 0.00f, 0.36f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.20f, 0.22f, 0.23f, 0.33f);
    colors[ImGuiCol_Separator]             = ImVec4(0.28f, 0.28f, 0.28f, 0.29f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.44f, 0.44f, 0.44f, 0.29f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.40f, 0.44f, 0.47f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.28f, 0.28f, 0.28f, 0.29f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(0.44f, 0.44f, 0.44f, 0.29f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(0.40f, 0.44f, 0.47f, 1.00f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.00f, 0.00f, 0.00f, 0.52f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.14f, 0.14f, 0.14f, 1.00f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.20f, 0.20f, 0.20f, 0.36f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.00f, 0.00f, 0.00f, 0.52f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.14f, 0.14f, 0.14f, 1.00f);
    colors[ImGuiCol_DockingPreview]        = ImVec4(0.33f, 0.67f, 0.86f, 1.00f);
    colors[ImGuiCol_DockingEmptyBg]        = ImVec4(1.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotLines]             = ImVec4(1.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(1.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(1.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(1.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.00f, 0.00f, 0.00f, 0.52f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.00f, 0.00f, 0.00f, 0.52f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.28f, 0.28f, 0.28f, 0.29f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(0.20f, 0.22f, 0.23f, 1.00f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(0.33f, 0.67f, 0.86f, 1.00f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(1.00f, 0.00f, 0.00f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 0.00f, 0.00f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(1.00f, 0.00f, 0.00f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(1.00f, 0.00f, 0.00f, 0.35f);

    style.WindowPadding     = ImVec2(8.00f, 8.00f);
    style.FramePadding      = ImVec2(5.00f, 2.00f);
    style.CellPadding       = ImVec2(6.00f, 6.00f);
    style.ItemSpacing       = ImVec2(6.00f, 6.00f);
    style.ItemInnerSpacing  = ImVec2(6.00f, 6.00f);
    style.TouchExtraPadding = ImVec2(0.00f, 0.00f);
    style.IndentSpacing     = 25;
    style.ScrollbarSize     = 15;
    style.GrabMinSize       = 10;
    style.WindowBorderSize  = 1;
    style.ChildBorderSize   = 1;
    style.PopupBorderSize   = 1;
    style.FrameBorderSize   = 1;
    style.TabBorderSize     = 1;
    style.WindowRounding    = 7;
    style.ChildRounding     = 4;
    style.FrameRounding     = 3;
    style.PopupRounding     = 4;
    style.ScrollbarRounding = 9;
    style.GrabRounding      = 3;
    style.TabRounding       = 4;

    ThemeHelpers::ApplyHue(style, hue);
}

// ============================================================================
// Material Flat Theme
// ============================================================================
void ApplyMaterialFlatTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.Alpha         = 1.0f;
    style.DisabledAlpha = 0.5f;
    style.WindowPadding     = ImVec2(8.0f, 8.0f);
    style.WindowRounding    = 0.0f;
    style.WindowBorderSize  = 1.0f;
    style.WindowMinSize     = ImVec2(32.0f, 32.0f);
    style.WindowTitleAlign  = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_Left;
    style.ChildRounding     = 0.0f;
    style.ChildBorderSize   = 1.0f;
    style.PopupRounding     = 0.0f;
    style.PopupBorderSize   = 1.0f;
    style.FramePadding      = ImVec2(4.0f, 3.0f);
    style.FrameRounding     = 0.0f;
    style.FrameBorderSize   = 0.0f;
    style.ItemSpacing       = ImVec2(8.0f, 4.0f);
    style.ItemInnerSpacing  = ImVec2(4.0f, 4.0f);
    style.CellPadding       = ImVec2(4.0f, 2.0f);
    style.IndentSpacing     = 21.0f;
    style.ColumnsMinSpacing = 6.0f;
    style.ScrollbarSize     = 14.0f;
    style.ScrollbarRounding = 0.0f;
    style.GrabMinSize       = 10.0f;
    style.GrabRounding      = 0.0f;
    style.TabRounding       = 0.0f;
    style.TabBorderSize     = 0.0f;
    style.ColorButtonPosition = ImGuiDir_Left;
    style.ButtonTextAlign     = ImVec2(0.5f, 0.5f);
    style.SelectableTextAlign = ImVec2(0.0f, 0.0f);

    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(0.83f, 0.85f, 0.88f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.83f, 0.85f, 0.88f, 0.50f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.17f, 0.19f, 0.24f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.00f, 0.00f, 0.00f, 0.16f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.17f, 0.19f, 0.24f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.24f, 0.34f, 0.53f, 1.00f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.11f, 0.11f, 0.14f, 0.50f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.31f, 0.62f, 0.93f, 0.25f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.11f, 0.11f, 0.14f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.11f, 0.11f, 0.14f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.11f, 0.11f, 0.14f, 1.00f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.11f, 0.11f, 0.14f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.53f, 0.53f, 0.53f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.33f, 0.33f, 0.33f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.60f, 0.60f, 0.60f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.24f, 0.52f, 0.88f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_Button]                = ImVec4(0.35f, 0.41f, 0.44f, 0.50f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.15f, 0.17f, 0.21f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.23f, 0.26f, 0.32f, 1.00f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.31f, 0.62f, 0.93f, 0.25f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_Separator]             = ImVec4(0.43f, 0.43f, 0.50f, 0.50f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.10f, 0.40f, 0.75f, 0.78f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.11f, 0.11f, 0.14f, 1.00f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(0.31f, 0.62f, 0.93f, 0.25f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.15f, 0.17f, 0.21f, 1.00f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.31f, 0.62f, 0.93f, 0.25f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.15f, 0.17f, 0.21f, 1.00f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.31f, 0.62f, 0.93f, 1.00f);
    colors[ImGuiCol_PlotLines]             = ImVec4(0.61f, 0.61f, 0.61f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(1.00f, 0.43f, 0.35f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(1.00f, 0.60f, 0.00f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.11f, 0.11f, 0.14f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.20f, 0.23f, 0.28f, 1.00f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.20f, 0.23f, 0.28f, 0.50f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(1.00f, 1.00f, 1.00f, 0.04f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(0.20f, 0.23f, 0.28f, 1.00f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(1.00f, 1.00f, 0.00f, 0.90f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(0.20f, 0.23f, 0.28f, 0.75f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.11f, 0.11f, 0.14f, 0.75f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.11f, 0.11f, 0.14f, 0.75f);
}

// ============================================================================
// Photoshop Theme
// ============================================================================
void ApplyPhotoshopTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.Alpha         = 1.0f;
    style.DisabledAlpha = 0.60f;
    style.WindowPadding     = ImVec2(8.0f, 8.0f);
    style.WindowRounding    = 4.0f;
    style.WindowBorderSize  = 1.0f;
    style.WindowMinSize     = ImVec2(32.0f, 32.0f);
    style.WindowTitleAlign  = ImVec2(0.0f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_Left;
    style.ChildRounding     = 4.0f;
    style.ChildBorderSize   = 1.0f;
    style.PopupRounding     = 2.0f;
    style.PopupBorderSize   = 1.0f;
    style.FramePadding      = ImVec2(4.0f, 3.0f);
    style.FrameRounding     = 2.0f;
    style.FrameBorderSize   = 1.0f;
    style.ItemSpacing       = ImVec2(8.0f, 4.0f);
    style.ItemInnerSpacing  = ImVec2(4.0f, 4.0f);
    style.CellPadding       = ImVec2(4.0f, 2.0f);
    style.IndentSpacing     = 21.0f;
    style.ColumnsMinSpacing = 6.0f;
    style.ScrollbarSize     = 13.0f;
    style.ScrollbarRounding = 12.0f;
    style.GrabMinSize       = 7.0f;
    style.GrabRounding      = 0.0f;
    style.TabRounding       = 0.0f;
    style.TabBorderSize     = 1.0f;
    style.ColorButtonPosition = ImGuiDir_Right;
    style.ButtonTextAlign     = ImVec2(0.5f, 0.5f);
    style.SelectableTextAlign = ImVec2(0.0f, 0.0f);

    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.50f, 0.50f, 0.50f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.18f, 0.18f, 0.18f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.28f, 0.28f, 0.28f, 0.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.31f, 0.31f, 0.31f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.36f, 0.36f, 0.36f, 0.60f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.24f, 0.24f, 0.24f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.25f, 0.25f, 0.25f, 1.00f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.28f, 0.28f, 0.28f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.15f, 0.15f, 0.15f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.15f, 0.15f, 0.15f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.15f, 0.15f, 0.15f, 1.00f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.19f, 0.19f, 0.19f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.16f, 0.16f, 0.16f, 1.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.27f, 0.27f, 0.27f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.30f, 0.30f, 0.30f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.39f, 0.39f, 0.39f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_Button]                = ImVec4(1.00f, 1.00f, 1.00f, 0.12f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(1.00f, 1.00f, 1.00f, 0.39f);
    colors[ImGuiCol_Header]                = ImVec4(0.31f, 0.31f, 0.31f, 1.00f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.47f, 0.47f, 0.47f, 1.00f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.47f, 0.47f, 0.47f, 1.00f);
    colors[ImGuiCol_Separator]             = ImVec4(0.26f, 0.26f, 0.26f, 1.00f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.39f, 0.39f, 0.39f, 1.00f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(1.00f, 1.00f, 1.00f, 0.25f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(1.00f, 1.00f, 1.00f, 0.67f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.09f, 0.09f, 0.09f, 1.00f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.35f, 0.35f, 0.35f, 1.00f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.19f, 0.19f, 0.19f, 1.00f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.09f, 0.09f, 0.09f, 1.00f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.19f, 0.19f, 0.19f, 1.00f);
    colors[ImGuiCol_PlotLines]             = ImVec4(0.47f, 0.47f, 0.47f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(0.58f, 0.58f, 0.58f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.19f, 0.19f, 0.20f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.31f, 0.31f, 0.35f, 1.00f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.23f, 0.23f, 0.25f, 1.00f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 0.39f, 0.00f, 1.00f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.00f, 0.00f, 0.00f, 0.59f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.00f, 0.00f, 0.00f, 0.59f);
}

// ============================================================================
// Cherry Theme
// ============================================================================
void ApplyCherryTheme() {
    ImGuiStyle& style = ImGui::GetStyle();

    style.Alpha         = 1.0f;
    style.DisabledAlpha = 0.60f;
    style.WindowPadding     = ImVec2(6.0f, 3.0f);
    style.WindowRounding    = 0.0f;
    style.WindowBorderSize  = 1.0f;
    style.WindowMinSize     = ImVec2(32.0f, 32.0f);
    style.WindowTitleAlign  = ImVec2(0.5f, 0.5f);
    style.WindowMenuButtonPosition = ImGuiDir_Left;
    style.ChildRounding     = 0.0f;
    style.ChildBorderSize   = 1.0f;
    style.PopupRounding     = 0.0f;
    style.PopupBorderSize   = 1.0f;
    style.FramePadding      = ImVec2(5.0f, 1.0f);
    style.FrameRounding     = 3.0f;
    style.FrameBorderSize   = 1.0f;
    style.ItemSpacing       = ImVec2(7.0f, 3.0f);
    style.ItemInnerSpacing  = ImVec2(1.0f, 1.0f);
    style.CellPadding       = ImVec2(4.0f, 2.0f);
    style.IndentSpacing     = 6.0f;
    style.ColumnsMinSpacing = 6.0f;
    style.ScrollbarSize     = 13.0f;
    style.ScrollbarRounding = 16.0f;
    style.GrabMinSize       = 20.0f;
    style.GrabRounding      = 2.0f;
    style.TabRounding       = 4.0f;
    style.TabBorderSize     = 1.0f;
    style.ColorButtonPosition = ImGuiDir_Right;
    style.ButtonTextAlign     = ImVec2(0.5f, 0.5f);
    style.SelectableTextAlign = ImVec2(0.0f, 0.0f);

    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(0.86f, 0.93f, 0.89f, 0.88f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.86f, 0.93f, 0.89f, 0.28f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.13f, 0.14f, 0.17f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.20f, 0.22f, 0.27f, 0.90f);
    colors[ImGuiCol_Border]                = ImVec4(0.54f, 0.48f, 0.25f, 0.16f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.45f, 0.20f, 0.30f, 0.78f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.45f, 0.20f, 0.30f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.23f, 0.20f, 0.27f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.50f, 0.07f, 0.25f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.20f, 0.22f, 0.27f, 0.75f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.20f, 0.22f, 0.27f, 0.47f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.09f, 0.15f, 0.16f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.45f, 0.20f, 0.30f, 0.78f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.45f, 0.20f, 0.30f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.71f, 0.22f, 0.27f, 1.00f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.47f, 0.77f, 0.83f, 0.14f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.71f, 0.22f, 0.27f, 1.00f);
    colors[ImGuiCol_Button]                = ImVec4(0.47f, 0.77f, 0.83f, 0.14f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.45f, 0.20f, 0.30f, 0.86f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.45f, 0.20f, 0.30f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.45f, 0.20f, 0.30f, 0.76f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.45f, 0.20f, 0.30f, 0.86f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.50f, 0.07f, 0.25f, 1.00f);
    colors[ImGuiCol_Separator]             = ImVec4(0.43f, 0.43f, 0.50f, 0.50f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.10f, 0.40f, 0.75f, 0.78f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.47f, 0.77f, 0.83f, 0.04f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(0.45f, 0.20f, 0.30f, 0.78f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(0.45f, 0.20f, 0.30f, 1.00f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.18f, 0.35f, 0.58f, 0.86f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.20f, 0.41f, 0.68f, 1.00f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.07f, 0.10f, 0.15f, 0.97f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.13f, 0.26f, 0.42f, 1.00f);
    colors[ImGuiCol_PlotLines]             = ImVec4(0.86f, 0.93f, 0.89f, 0.63f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(0.45f, 0.20f, 0.30f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(0.86f, 0.93f, 0.89f, 0.63f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(0.45f, 0.20f, 0.30f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.19f, 0.19f, 0.20f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.31f, 0.31f, 0.35f, 1.00f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.23f, 0.23f, 0.25f, 1.00f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(0.45f, 0.20f, 0.30f, 0.43f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(1.00f, 1.00f, 0.00f, 0.90f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.80f, 0.80f, 0.80f, 0.35f);

    ThemeHelpers::ApplyHue(style, 0.853f);
    ThemeHelpers::ApplyValueMultiplierFront(style, 0.971f, style);
    ThemeHelpers::ApplyValueMultiplierBg(style, 0.969f, style);
    ThemeHelpers::ApplyValueMultiplierText(style, 0.937f, style);
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.13f, 0.14f, 0.17f, 1.00f);
}

// ============================================================================
// Darcula Theme
// ============================================================================
void ApplyDarculaTheme(
    float rounding,
    float hue,
    float saturation_multiplier,
    float value_multiplier_front,
    float value_multiplier_bg,
    float alpha_bg_transparency)
{
    ImGuiStyle& style = ImGui::GetStyle();
    ImVec4* colors = style.Colors;

    colors[ImGuiCol_Text]                  = ImVec4(0.73f, 0.73f, 0.73f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.35f, 0.35f, 0.35f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.24f, 0.25f, 0.25f, 0.94f * alpha_bg_transparency);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.24f, 0.25f, 0.25f, 0.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.24f, 0.25f, 0.25f, 0.94f * alpha_bg_transparency);
    colors[ImGuiCol_Border]                = ImVec4(0.53f, 0.53f, 0.53f, 0.50f);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.16f, 0.16f, 0.16f, 0.00f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.17f, 0.17f, 0.17f, 0.54f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.45f, 0.67f, 1.00f, 0.67f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.47f, 0.47f, 0.47f, 0.67f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.04f, 0.04f, 0.04f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.00f, 0.00f, 0.00f, 0.51f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.16f, 0.29f, 0.48f, 1.00f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.27f, 0.29f, 0.29f, 0.80f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.27f, 0.29f, 0.29f, 0.60f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.42f, 0.41f, 0.52f, 0.51f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.22f, 0.31f, 0.42f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.14f, 0.19f, 0.26f, 0.91f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.90f, 0.90f, 0.90f, 0.83f);
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.70f, 0.70f, 0.70f, 0.62f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.30f, 0.33f, 0.36f, 0.62f);
    colors[ImGuiCol_Button]                = ImVec4(0.33f, 0.35f, 0.36f, 0.40f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.37f, 0.39f, 0.40f, 0.69f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.20f, 0.22f, 0.23f, 0.69f);
    colors[ImGuiCol_Header]                = ImVec4(0.33f, 0.35f, 0.36f, 0.53f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.37f, 0.39f, 0.40f, 0.69f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.20f, 0.22f, 0.23f, 0.69f);
    colors[ImGuiCol_Separator]             = ImVec4(0.44f, 0.44f, 0.44f, 0.50f);
    colors[ImGuiCol_SeparatorHovered]      = ImVec4(0.37f, 0.39f, 0.40f, 0.69f);
    colors[ImGuiCol_SeparatorActive]       = ImVec4(0.20f, 0.22f, 0.23f, 0.69f);
    colors[ImGuiCol_ResizeGrip]            = ImVec4(0.33f, 0.35f, 0.36f, 0.40f);
    colors[ImGuiCol_ResizeGripHovered]     = ImVec4(0.37f, 0.39f, 0.40f, 0.69f);
    colors[ImGuiCol_ResizeGripActive]      = ImVec4(0.20f, 0.22f, 0.23f, 0.69f);
    colors[ImGuiCol_Tab]                   = ImVec4(0.16f, 0.29f, 0.48f, 0.86f);
    colors[ImGuiCol_TabHovered]            = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
    colors[ImGuiCol_TabActive]             = ImVec4(0.20f, 0.41f, 0.68f, 1.00f);
    colors[ImGuiCol_TabUnfocused]          = ImVec4(0.07f, 0.10f, 0.15f, 0.97f);
    colors[ImGuiCol_TabUnfocusedActive]    = ImVec4(0.13f, 0.26f, 0.42f, 1.00f);
    colors[ImGuiCol_PlotLines]             = ImVec4(0.61f, 0.61f, 0.61f, 1.00f);
    colors[ImGuiCol_PlotLinesHovered]      = ImVec4(1.00f, 0.43f, 0.35f, 1.00f);
    colors[ImGuiCol_PlotHistogram]         = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    colors[ImGuiCol_PlotHistogramHovered]  = ImVec4(1.00f, 0.60f, 0.00f, 1.00f);
    colors[ImGuiCol_TableHeaderBg]         = ImVec4(0.19f, 0.19f, 0.20f, 1.00f);
    colors[ImGuiCol_TableBorderStrong]     = ImVec4(0.31f, 0.31f, 0.35f, 1.00f);
    colors[ImGuiCol_TableBorderLight]      = ImVec4(0.23f, 0.23f, 0.25f, 1.00f);
    colors[ImGuiCol_TableRowBg]            = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_TableRowBgAlt]         = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
    colors[ImGuiCol_TextSelectedBg]        = ImVec4(0.20f, 0.22f, 0.23f, 1.00f);
    colors[ImGuiCol_DragDropTarget]        = ImVec4(1.00f, 1.00f, 0.00f, 0.90f);
    colors[ImGuiCol_NavHighlight]          = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(0.70f, 0.70f, 0.70f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg]     = ImVec4(0.20f, 0.20f, 0.20f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.20f, 0.20f, 0.20f, 0.35f);

    style.WindowRounding    = rounding;
    style.FrameRounding     = rounding;
    style.GrabRounding      = rounding;
    style.PopupRounding     = rounding;
    style.ScrollbarRounding = rounding;
    style.TabRounding       = rounding;
    style.FrameBorderSize   = 1.f;

    if (hue >= 0.f)
        ThemeHelpers::ApplyHue(style, hue);
    if (saturation_multiplier != 1.f)
        ThemeHelpers::ApplySaturationMultiplier(style, saturation_multiplier, style);
    if (value_multiplier_front != 1.f)
        ThemeHelpers::ApplyValueMultiplierFront(style, value_multiplier_front, style);
    if (value_multiplier_bg != 1.f)
        ThemeHelpers::ApplyValueMultiplierBg(style, value_multiplier_bg, style);
}

// ============================================================================
// Darcula Darker Theme
// ============================================================================
void ApplyDarculaDarkerTheme() {
    ApplyDarculaTheme(3.f, 0.61f, 0.993f, 0.981f, 0.585f, 0.92f);

    ImGuiStyle& style = ImGui::GetStyle();
    ThemeHelpers::ApplyValueMultiplierFrameBg(style, 2.5f, style);
    style.Colors[ImGuiCol_Header] = ThemeHelpers::ColorValueMultiply(style.Colors[ImGuiCol_Header], 1.4f);
    style.Colors[ImGuiCol_Text]         = ImVec4(0.88f, 0.88f, 0.88f, 1.f);
    style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.60f, 0.60f, 0.60f, 1.f);
    style.Colors[ImGuiCol_FrameBg]      = ImVec4(37.f / 255.f, 31.f / 255.f, 31.f / 255.f, 222.f / 255.f);
}

