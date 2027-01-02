#include "Core/SlotStyle.h"
#include "Core/ThemeType.h"
#include "Core/TileIndicatorTypes.h"
#include "Domain/Search/SearchTypes.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/SettingsRegistry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Helpers/BrushTooltipLayout.h"
#include "UI/Helpers/BrushTooltipModel.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/PreferencesDialog.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "UI/Widgets/PaletteEntityCard.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "UI/Widgets/PaletteTooltipPainter.h"
#include "UI/Widgets/Search/SearchResultCardRenderer.h"
#include "UI/Widgets/Search/SearchSlotBadges.h"
#include "Tests/TestEntry.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <imgui_internal.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace MapEditor;
using namespace MapEditor::Core;
using namespace MapEditor::Services;
using namespace MapEditor::UI;

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

struct ScopedTempFile {
  std::filesystem::path path;
  explicit ScopedTempFile(std::filesystem::path p) : path(std::move(p)) {}
  ~ScopedTempFile() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
  }
};

std::filesystem::path makeTempTomlPath(std::string_view stem) {
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path() /
         (std::string(stem) + "_" + std::to_string(stamp) + ".toml");
}

void testSlotStyleStringRoundTrip() {
  require(slotStyleToString(SlotStyle::Sunken) == "sunken",
          "SlotStyle::Sunken must serialize to 'sunken'");
  require(slotStyleToString(SlotStyle::Rounded) == "rounded",
          "SlotStyle::Rounded must serialize to 'rounded'");

  require(slotStyleFromString("sunken") == SlotStyle::Sunken,
          "'sunken' must parse to SlotStyle::Sunken");
  require(slotStyleFromString("rounded") == SlotStyle::Rounded,
          "'rounded' must parse to SlotStyle::Rounded");

  // Unknown/empty strings must safely fall back to default Rounded
  require(slotStyleFromString("") == SlotStyle::Rounded,
          "empty string must fall back to SlotStyle::Rounded");
  require(slotStyleFromString("classic") == SlotStyle::Rounded,
          "unknown string must fall back to SlotStyle::Rounded");
  require(slotStyleFromString("SUNKEN") == SlotStyle::Rounded,
          "case-mismatched string must fall back to SlotStyle::Rounded");
}

void testAppSettingsAndRegistryPersistence() {
  AppSettings defaults;
  require(defaults.slotStyle == SlotStyle::Rounded,
          "AppSettings::slotStyle must default to SlotStyle::Rounded");

  // Round-trip Sunken through ConfigService TOML
  const auto tomlPath = makeTempTomlPath("tme_slot_style_roundtrip");
  ScopedTempFile guard(tomlPath);

  {
    ConfigService writer;
    writer.setConfigPath(tomlPath);
    AppSettings saved;
    saved.slotStyle = SlotStyle::Sunken;
    saved.saveToConfig(writer);
    require(writer.get<std::string>("app.slotStyle", "") == "sunken",
            "app.slotStyle TOML key must store 'sunken'");
    require(writer.save(), "ConfigService::save() failed for sunken");
  }
  {
    ConfigService reader;
    reader.setConfigPath(tomlPath);
    require(reader.load(), "ConfigService::load() failed for sunken");
    AppSettings loaded;
    require(loaded.slotStyle == SlotStyle::Rounded,
            "fresh AppSettings must start Rounded before load");
    loaded.loadFromConfig(reader);
    require(loaded.slotStyle == SlotStyle::Sunken,
            "AppSettings must reload SlotStyle::Sunken from app.slotStyle");
  }

  // Round-trip Rounded through ConfigService TOML
  {
    ConfigService writer;
    writer.setConfigPath(tomlPath);
    AppSettings saved;
    saved.slotStyle = SlotStyle::Rounded;
    saved.saveToConfig(writer);
    require(writer.get<std::string>("app.slotStyle", "") == "rounded",
            "app.slotStyle TOML key must store 'rounded'");
    require(writer.save(), "ConfigService::save() failed for rounded");
  }
  {
    ConfigService reader;
    reader.setConfigPath(tomlPath);
    require(reader.load(), "ConfigService::load() failed for rounded");
    AppSettings loaded;
    loaded.slotStyle = SlotStyle::Sunken;
    loaded.loadFromConfig(reader);
    require(loaded.slotStyle == SlotStyle::Rounded,
            "AppSettings must reload SlotStyle::Rounded from app.slotStyle");
  }

  // Missing key & corrupt value fallbacks
  const auto corruptPath = makeTempTomlPath("tme_slot_style_corrupt");
  ScopedTempFile corruptGuard(corruptPath);
  {
    std::ofstream out(corruptPath);
    out << "[app]\nslotStyle = \"not_a_real_style\"\n";
  }
  {
    ConfigService reader;
    reader.setConfigPath(corruptPath);
    require(reader.load(), "ConfigService::load() failed for corrupt value");
    AppSettings loaded;
    loaded.slotStyle = SlotStyle::Sunken;
    loaded.loadFromConfig(reader);
    require(loaded.slotStyle == SlotStyle::Rounded,
            "corrupt app.slotStyle must fall back to SlotStyle::Rounded");
  }
}

void testContextAttachmentAndScopedIsolation() {
  // Safe without an active ImGui context
  require(ImGui::GetCurrentContext() == nullptr,
          "expected no active ImGui context before harness");
  require(getActiveSlotStyle() == SlotStyle::Rounded,
          "getActiveSlotStyle() without context must default to Rounded");
  require(activeSlotRounding(3.0f) == 3.0f,
          "activeSlotRounding without context must return rounded radius");
  setActiveSlotStyle(SlotStyle::Sunken); // no-op safe
  {
    ScopedSlotStyle noCtxGuard(SlotStyle::Sunken);
    require(getActiveSlotStyle() == SlotStyle::Rounded,
            "ScopedSlotStyle without context must be a safe no-op");
  }
  const SlotChromeColors lightNoCtx = resolveSlotChromeColors(true);
  const SlotChromeColors darkNoCtx = resolveSlotChromeColors(false);
  require(lightNoCtx.wellNormal != darkNoCtx.wellNormal &&
              lightNoCtx.roundedNormalBg != darkNoCtx.roundedNormalBg &&
              lightNoCtx.wellSelected != lightNoCtx.wellNormal &&
              darkNoCtx.wellSelected != darkNoCtx.wellNormal,
          "headless theme-derived SlotChrome fallback palettes must be distinct");

  // Per-ImGuiContext attachment & nested ScopedSlotStyle isolation
  TestHarness::ScopedHeadlessImGui outer(ImVec2(800.0f, 600.0f));
  require(getActiveSlotStyle() == SlotStyle::Rounded,
          "ScopedHeadlessImGui must default to SlotStyle::Rounded");
  require(activeSlotRounding(3.0f) == 3.0f,
          "activeSlotRounding in Rounded mode must return 3.0f");
  require(activeSlotRounding(3.0f, SlotStyle::Sunken) == 0.0f,
          "style_override Sunken must force 0.0f rounding");

  setActiveSlotStyle(SlotStyle::Sunken);
  require(getActiveSlotStyle() == SlotStyle::Sunken,
          "setActiveSlotStyle(Sunken) must mutate attached ImGuiContextData");
  require(activeSlotRounding(3.0f) == 0.0f,
          "activeSlotRounding in Sunken mode must return 0.0f");
  require(activeSlotRounding(4.0f, SlotStyle::Rounded) == 4.0f,
          "style_override Rounded must return requested radius");

  {
    ScopedSlotStyle s1(SlotStyle::Rounded);
    require(getActiveSlotStyle() == SlotStyle::Rounded,
            "outer ScopedSlotStyle must switch to Rounded");
    {
      ScopedSlotStyle s2(SlotStyle::Sunken);
      require(getActiveSlotStyle() == SlotStyle::Sunken,
              "nested ScopedSlotStyle must switch to Sunken");
    }
    require(getActiveSlotStyle() == SlotStyle::Rounded,
            "exiting nested ScopedSlotStyle must restore Rounded");
  }
  require(getActiveSlotStyle() == SlotStyle::Sunken,
          "exiting outer ScopedSlotStyle must restore Sunken");

  // Works even when io.UserData is nullptr (e.g. raw ImGui context)
  require(detachImGuiContextData(&outer.imgui_context_data),
          "detachImGuiContextData must detach matching context");
  require(ImGui::GetIO().UserData == nullptr,
          "detachImGuiContextData must clear io.UserData");
  require(tryGetImGuiContextData() == nullptr,
          "tryGetImGuiContextData must return nullptr when UserData is null");
  require(getActiveSlotStyle() == SlotStyle::Rounded,
          "null UserData must fall back to Rounded");
  {
    ScopedSlotStyle nullUserDataScope(SlotStyle::Sunken);
    require(getActiveSlotStyle() == SlotStyle::Sunken,
            "ScopedSlotStyle must work even when io.UserData was nullptr");
    {
      ScopedSlotStyle nestedNullScope(SlotStyle::Rounded);
      require(getActiveSlotStyle() == SlotStyle::Rounded,
              "nested ScopedSlotStyle over null-backed local context must work");
    }
    require(getActiveSlotStyle() == SlotStyle::Sunken,
            "exiting nested ScopedSlotStyle must restore Sunken");
  }
  require(ImGui::GetIO().UserData == nullptr,
          "ScopedSlotStyle must restore nullptr io.UserData on exit");

  // Foreign io.UserData without kMagic must be safely ignored without UB and
  // never overwritten by attach/detach/set/ScopedSlotStyle.
  struct ForeignUserData {
    uint64_t foreign_magic = 0xDEADBEEFCAFEBABEULL;
    uint32_t foreign_version = 1u;
    uint32_t sentinel = 0x12345678u;
  };
  ForeignUserData foreign{};
  ImGui::GetIO().UserData = &foreign;
  require(tryGetImGuiContextData() == nullptr,
          "foreign io.UserData without kMagic must return nullptr");
  require(getActiveSlotStyle() == SlotStyle::Rounded,
          "foreign io.UserData must safely fall back to SlotStyle::Rounded");
  setActiveSlotStyle(SlotStyle::Sunken);
  require(foreign.foreign_magic == 0xDEADBEEFCAFEBABEULL &&
              foreign.sentinel == 0x12345678u,
          "setActiveSlotStyle must not mutate foreign io.UserData");
  require(!attachImGuiContextData(&outer.imgui_context_data) &&
              ImGui::GetIO().UserData == &foreign,
          "attachImGuiContextData must refuse to overwrite foreign io.UserData");
  require(!detachImGuiContextData(nullptr) &&
              ImGui::GetIO().UserData == &foreign,
          "detachImGuiContextData(nullptr) must not clear foreign io.UserData");
  {
    ScopedSlotStyle foreignScope(SlotStyle::Sunken);
    require(ImGui::GetIO().UserData == &foreign &&
                getActiveSlotStyle() == SlotStyle::Rounded,
            "ScopedSlotStyle must not clobber foreign io.UserData");
  }
  require(ImGui::GetIO().UserData == &foreign,
          "foreign io.UserData must remain intact after ScopedSlotStyle exits");

  // Version mismatch must also be safely rejected
  ImGuiContextData wrongVersion{};
  wrongVersion.version = ImGuiContextData::kVersion + 1u;
  wrongVersion.slot_style = SlotStyle::Sunken;
  ImGui::GetIO().UserData = &wrongVersion;
  require(tryGetImGuiContextData() == nullptr &&
              getActiveSlotStyle() == SlotStyle::Rounded,
          "ImGuiContextData with mismatched version must fall back to Rounded");

  // Restore outer ImGuiContextData cleanly
  ImGui::GetIO().UserData = nullptr;
  require(attachImGuiContextData(&outer.imgui_context_data),
          "re-attaching outer ImGuiContextData must succeed");

  // Per-ImGuiContext isolation: second context must not leak into outer context
  setActiveSlotStyle(SlotStyle::Sunken);
  {
    TestHarness::ScopedHeadlessImGui inner(ImVec2(640.0f, 480.0f));
    require(getActiveSlotStyle() == SlotStyle::Rounded,
            "new ScopedHeadlessImGui must have isolated default Rounded state");
    setActiveSlotStyle(SlotStyle::Rounded);
  }
  require(getActiveSlotStyle() == SlotStyle::Sunken,
          "outer ImGuiContext SlotStyle must remain Sunken after inner exits");
}

void testDrawSpriteSlotChromeThemesAndContracts() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  constexpr std::array<ThemeType, 4> kThemes{
      ThemeType::DocumentLight,
      ThemeType::LightRounded,
      ThemeType::DocumentDark,
      ThemeType::DocumentMidnight,
  };

  const ImVec2 slot_min(100.0f, 100.0f);
  const ImVec2 slot_max(140.0f, 140.0f);

  for (const ThemeType theme : kThemes) {
    ApplyTheme(theme);

    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
      ImGui::Begin("##SlotChromeTestWin");
      ImDrawList *dl = ImGui::GetWindowDrawList();

      // Rounded mode contract checks
      {
        ScopedSlotStyle guard(SlotStyle::Rounded);
        const SlotChromeColors colors = resolveSlotChromeColors();
        require(colors.style == SlotStyle::Rounded,
                "resolveSlotChromeColors must capture Rounded style");
        require(colors.roundedSelectedBg != colors.roundedNormalBg,
                "Rounded selected bg must differ from normal bg");
        require(colors.roundedBorderSelected != colors.roundedBorderNormal,
                "Rounded selected border must differ from normal border");
        require(activeSlotRounding(3.0f) == 3.0f &&
                    activeSlotRounding(3.0f, SlotStyle::Sunken) == 0.0f,
                "activeSlotRounding must honor Rounded mode and Sunken override");

        const auto v_norm = resolveSlotChromeVisuals({}, colors);
        const auto v_hov = resolveSlotChromeVisuals({.hovered = true}, colors);
        const auto v_sel = resolveSlotChromeVisuals({.selected = true}, colors);
        const auto v_emp = resolveSlotChromeVisuals({.empty = true}, colors);
        const auto v_emp_hov =
            resolveSlotChromeVisuals({.hovered = true, .empty = true}, colors);
        const auto v_dis = resolveSlotChromeVisuals({.disabled = true}, colors);
        const auto v_dis_hov = resolveSlotChromeVisuals(
            {.hovered = true, .disabled = true}, colors);
        const auto v_acc = resolveSlotChromeVisuals(
            {.accent_outline = true, .accent_thickness = 1.5f}, colors);
        const auto v_pulse =
            resolveSlotChromeVisuals({.pulse_alpha = 0.75f}, colors);
        const auto v_zero =
            resolveSlotChromeVisuals({.alpha_scale = 0.0f}, colors);
        const auto v_fade = resolveSlotChromeVisuals(
            {.selected = true, .alpha_scale = 0.35f}, colors);

        require(v_norm.visible && !v_norm.draw_sunken_bevel &&
                    v_norm.rounding == 3.0f && v_norm.border_thickness == 1.0f,
                "Rounded normal state must resolve rounded bevel-free chrome");
        require(v_hov.fill_color != v_norm.fill_color &&
                    v_hov.border_color != v_norm.border_color,
                "Rounded hovered state must update fill and border colors");
        require(v_sel.fill_color == colors.roundedSelectedBg &&
                    v_sel.border_color == colors.roundedBorderSelected &&
                    v_sel.border_thickness == 2.0f && v_sel.draw_accent_frame,
                "Rounded selected state must use 2px selection accent border");
        require(v_emp_hov.fill_color != v_emp.fill_color &&
                    v_emp_hov.border_color != v_emp.border_color,
                "Rounded empty slot must provide hover feedback");
        require(v_dis_hov.fill_color == v_dis.fill_color &&
                    v_dis_hov.border_color == v_dis.border_color,
                "Rounded disabled slot must stay dimmed on hover");
        require(v_acc.draw_accent_frame && v_acc.border_thickness == 2.0f &&
                    v_acc.border_color == colors.roundedBorderSelected,
                "Rounded accent_outline must resolve crisp accent border");
        require(v_pulse.draw_accent_frame && v_pulse.border_thickness == 2.0f &&
                    v_pulse.border_color != colors.roundedBorderNormal,
                "Rounded pulse state must resolve 2px pulse border");
        require(!v_zero.visible, "alpha_scale = 0 must resolve invisible");
        require(((v_fade.fill_color >> IM_COL32_A_SHIFT) & 0xFFu) <
                    ((v_sel.fill_color >> IM_COL32_A_SHIFT) & 0xFFu),
                "alpha_scale = 0.35 must scale resolved alpha proportionally");

        // Exercise draw paths cleanly across all option variants
        drawSpriteSlotChrome(dl, slot_min, slot_max, {}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.hovered = true}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.selected = true}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.disabled = true}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max,
                             {.accent_outline = true, .accent_thickness = 1.5f},
                             &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.pulse_alpha = 0.75f},
                             &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.divider_y = 128.0f},
                             &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max,
                             {.selected = true, .alpha_scale = 0.35f}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.alpha_scale = 0.0f},
                             &colors);
        drawSlotDividerVertical(dl, 136.0f, 102.0f, 138.0f, colors);
      }

      // Classic Sunken mode contract checks
      {
        ScopedSlotStyle guard(SlotStyle::Sunken);
        const SlotChromeColors colors = resolveSlotChromeColors();
        require(colors.style == SlotStyle::Sunken,
                "resolveSlotChromeColors must capture Sunken style");
        require(colors.wellSelected != colors.wellNormal &&
                    colors.wellHover != colors.wellNormal &&
                    colors.outerShadow != colors.outerLip,
                "Sunken palette must provide distinct normal/hover/selected wells and bevel");
        require(activeSlotRounding(3.0f) == 0.0f &&
                    activeSlotRounding(3.0f, SlotStyle::Rounded) == 3.0f,
                "activeSlotRounding must return 0px in Sunken mode and honor Rounded override");

        const auto v_norm = resolveSlotChromeVisuals({}, colors);
        const auto v_hov = resolveSlotChromeVisuals({.hovered = true}, colors);
        const auto v_sel = resolveSlotChromeVisuals({.selected = true}, colors);
        const auto v_emp = resolveSlotChromeVisuals({.empty = true}, colors);
        const auto v_emp_hov =
            resolveSlotChromeVisuals({.hovered = true, .empty = true}, colors);
        const auto v_dis = resolveSlotChromeVisuals({.disabled = true}, colors);
        const auto v_dis_hov = resolveSlotChromeVisuals(
            {.hovered = true, .disabled = true}, colors);
        constexpr ImU32 kAccent = IM_COL32(88, 188, 245, 255);
        const auto v_acc = resolveSlotChromeVisuals(
            {.accent_border = kAccent, .accent_thickness = 1.5f}, colors);
        const auto v_pulse =
            resolveSlotChromeVisuals({.pulse_alpha = 0.5f}, colors);

        require(v_norm.visible && v_norm.draw_sunken_bevel &&
                    v_norm.rounding == 0.0f && !v_norm.draw_accent_frame,
                "Sunken normal state must resolve 0px bevelled chrome without accent frame");
        require(v_hov.fill_color == colors.wellHover &&
                    v_sel.fill_color == colors.wellSelected &&
                    v_sel.draw_accent_frame && v_sel.border_thickness == 2.0f &&
                    v_sel.border_color == colors.selectionBorder,
                "Sunken hover/selected states must resolve well colors and 2px selection frame");
        require(v_emp_hov.fill_color != v_emp.fill_color &&
                    ((v_emp.fill_color >> IM_COL32_A_SHIFT) & 0xFFu) <
                        ((v_norm.fill_color >> IM_COL32_A_SHIFT) & 0xFFu),
                "Sunken empty slot must dim at rest and highlight on hover");
        require(v_dis_hov.fill_color == v_dis.fill_color &&
                    v_dis_hov.border_color == v_dis.border_color,
                "Sunken disabled slot must stay dimmed on hover");
        require(v_acc.draw_accent_frame && v_acc.border_color == kAccent &&
                    v_acc.border_thickness == 1.5f,
                "Sunken accent_border must preserve explicit accent color and thickness");
        require(v_pulse.draw_accent_frame && v_pulse.border_thickness == 2.0f,
                "Sunken pulse state must activate 2px pulse frame");

        // Exercise draw paths cleanly across all option variants
        drawSpriteSlotChrome(dl, slot_min, slot_max, {}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.hovered = true}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.selected = true}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.disabled = true}, &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.accent_border = kAccent},
                             &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.pulse_alpha = 0.5f},
                             &colors);
        drawSpriteSlotChrome(dl, slot_min, slot_max, {.divider_y = 128.0f},
                             &colors);
        drawSlotDividerVertical(dl, 136.0f, 102.0f, 138.0f, colors);
      }

      ImGui::End();
    });
  }
}

void testMigratedSurfacesRenderInBothStyles() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));
  ApplyTheme(ThemeType::DocumentDark);

  ImVec2 rounded_outfit_sz{};
  ImVec2 sunken_outfit_sz{};

  for (const SlotStyle style : {SlotStyle::Rounded, SlotStyle::Sunken}) {
    setActiveSlotStyle(style);

    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
      ImGui::Begin("##MigratedSurfacesSmoke");
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const PaletteSlotColors palColors = resolvePaletteSlotColors();
      require(palColors.style == style,
              "PaletteSlotColors must reflect active SlotStyle");

      // 1. Palette grid slot (with labels & pulse) and list row
      UI::Utils::ResolvedBrushPreview emptyPreview;
      emptyPreview.fallbackLabel = "T";
      renderGridSlot(dl,
                     {.cellMin = {10.0f, 10.0f},
                      .cellMax = {46.0f, 78.0f},
                      .iconSize = 32.0f,
                      .preview = &emptyPreview,
                      .label = "wooden chair",
                      .showLabels = true,
                      .selected = true,
                      .pulseAlpha = 0.5f},
                     palColors);
      renderListRow(dl,
                    {.rowMin = {10.0f, 84.0f},
                     .rowMax = {260.0f, 120.0f},
                     .preview = &emptyPreview,
                     .displayName = "wooden chair",
                     .serverId = 1650,
                     .selected = true},
                    palColors);

      // 2. Palette entity card (swatch + divider)
      drawPaletteEntityCard(dl,
                            {.minPos = {10.0f, 126.0f},
                             .maxPos = {260.0f, 170.0f},
                             .indexText = "#1",
                             .swatchColor = IM_COL32(60, 140, 220, 255),
                             .title = "Zone Alpha",
                             .subtitle = "12 tiles",
                             .rightBadge = "Active",
                             .showChevron = true,
                             .expanded = true,
                             .selected = true},
                            palColors);

      // 3. Palette tooltip layout (header, single slot, composite group frame)
      Core::Tooltips::TooltipCardData card;
      card.title = "Oak Table";
      card.subtitle = "Table Brush";
      card.twoColumn = true;
      card.accent = Core::Tooltips::TooltipCardAccent::Table;
      TooltipCardLayout layout;
      layout.width = 240.0f;
      layout.height = 120.0f;
      layout.padding = 8.0f;
      layout.dividerY = 46.0f;
      layout.headerSlot = {8.0f, 8.0f, 32.0f, 32.0f};
      layout.titleX = 48.0f;
      layout.titleY = 10.0f;
      layout.subtitleY = 26.0f;
      layout.colDividerX = 110.0f;
      layout.colDividerTop = 52.0f;
      layout.colDividerBottom = 112.0f;
      TooltipPositionedSection sec;
      sec.title = "Preview";
      sec.titleX = 118.0f;
      sec.titleY = 52.0f;
      sec.groupFrames.push_back({118.0f, 70.0f, 64.0f, 32.0f});
      TooltipPositionedSlot psFlush;
      psFlush.slotRect = {118.0f, 70.0f, 32.0f, 32.0f};
      psFlush.flushInGroup = true;
      psFlush.groupFrameIndex = 0;
      psFlush.slot.emptyLabel = "A";
      sec.slots.push_back(psFlush);
      TooltipPositionedSlot psSingle;
      psSingle.slotRect = {190.0f, 70.0f, 32.0f, 32.0f};
      psSingle.slot.emptyLabel = "B";
      sec.slots.push_back(psSingle);
      layout.rightSections.push_back(std::move(sec));
      TooltipPaintContext tipCtx;
      tipCtx.isLightTheme = palColors.isLightTheme;
      renderTooltipLayout(dl, ImVec2(280.0f, 10.0f), card, layout, tipCtx);

      // 4. Search result cards (group, normal removed, container + strip)
      Domain::Search::SearchResultGroup grp;
      grp.title = "Backpack";
      grp.item_id = 1988;
      Domain::Search::SearchResultEntry entry;
      entry.position = {100, 200, 7};
      entry.kind = Domain::Search::SearchResultKind::Container;
      entry.item_id = 1988;
      entry.is_removed = true;
      entry.container_items.push_back({.item_id = 2148, .count = 50});
      entry.container_items.push_back({.item_id = 2160, .count = 2});
      grp.entries.push_back(entry);

      Widgets::Search::SearchVisualContext searchCtx;
      searchCtx.slot_colors = palColors;
      (void)Widgets::Search::renderGroupHeader(
          dl,
          {.row_min = {10.0f, 180.0f},
           .row_max = {320.0f, 218.0f},
           .group = &grp,
           .display_index = 1,
           .match_count = 1,
           .expanded = true,
           .selected = true,
           .id = 1},
          searchCtx);
      (void)Widgets::Search::renderNormalChild(
          dl,
          {.row_min = {10.0f, 222.0f},
           .row_max = {320.0f, 266.0f},
           .group = &grp,
           .entry = &entry,
           .display_index = 1,
           .selected = false,
           .id = 2},
          searchCtx);
      (void)Widgets::Search::renderContainerChild(
          dl,
          {.row_min = {10.0f, 270.0f},
           .row_max = {320.0f, 344.0f},
           .group = &grp,
           .entry = &entry,
           .display_index = 1,
           .selected = true,
           .id = 3},
          searchCtx);

      // 5. Outfit browser card preserves exact widget geometry in both styles
      ImGui::SetCursorScreenPos(ImVec2(340.0f, 180.0f));
      (void)OutfitWidgets::drawBrowserCard("##outfit_card", Core::UiTextureRegion{},
                                           "Citizen", "#128 - Citizen", 78.0f,
                                           64.0f, true, &palColors);
      const ImVec2 card_sz = ImGui::GetItemRectSize();
      require(std::abs(card_sz.x - 78.0f) < 0.5f && card_sz.y >= 64.0f,
              "OutfitWidgets::drawBrowserCard must honor requested card geometry");
      if (style == SlotStyle::Rounded) {
        rounded_outfit_sz = card_sz;
      } else {
        sunken_outfit_sz = card_sz;
      }

      ImGui::End();
    });

    require(getActiveSlotStyle() == style,
            "rendering migrated surfaces must not mutate active SlotStyle");
  }

  require(std::abs(rounded_outfit_sz.x - sunken_outfit_sz.x) < 0.5f &&
              std::abs(rounded_outfit_sz.y - sunken_outfit_sz.y) < 0.5f,
          "Rounded and Sunken styles must produce zero layout shift on migrated surfaces");
}

ImGuiWindow *findChildWindowContaining(std::string_view needle) {
  ImGuiContext *g = ImGui::GetCurrentContext();
  if (!g) {
    return nullptr;
  }
  for (ImGuiWindow *w : g->Windows) {
    if (w && w->Name &&
        std::string_view(w->Name).find(needle) != std::string_view::npos) {
      return w;
    }
  }
  return nullptr;
}

void testPreferencesDialogSlotStyleToggle() {
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(1024.0f, 768.0f));
  ApplyTheme(ThemeType::DocumentLight);

  AppSettings settings;
  settings.slotStyle = SlotStyle::Rounded;
  ThemeType theme = ThemeType::DocumentLight;
  int apply_calls = 0;

  PreferencesDialog prefs;
  prefs.setAppSettings(&settings);
  prefs.setThemePtr(&theme);
  prefs.setApplySettingsCallback([&]() { ++apply_calls; });
  prefs.show();

  // Open popup and settle layout over 2 frames
  TestHarness::runImGuiFrame([&]() { (void)prefs.render(); });
  TestHarness::runImGuiFrame([&]() { (void)prefs.render(); });

  require(prefs.isOpen(), "PreferencesDialog must be open");
  require(getActiveSlotStyle() == SlotStyle::Rounded,
          "PreferencesDialog side-by-side ScopedSlotStyle preview must not leak Sunken");

  ImGuiWindow *preview_win = findChildWindowContaining("##SlotStylePreview");
  require(preview_win != nullptr,
          "PreferencesDialog must render ##SlotStylePreview child window");
  const float initial_content_w = preview_win->ContentSize.x;

  // Click the right-side 'Classic Sunken' preview block inside ##SlotStylePreview
  // (left 'Rounded (Active)' block is ~125px wide + 24px gap)
  const float sunken_x = preview_win->Pos.x + 150.0f;
  const float preview_y = preview_win->Pos.y + preview_win->Size.y * 0.65f;

  ImGuiIO &io = ImGui::GetIO();
  auto clickAt = [&](float x, float y) {
    io.AddMousePosEvent(x, y);
    TestHarness::runImGuiFrame([&]() { (void)prefs.render(); });
    io.AddMouseButtonEvent(0, true);
    TestHarness::runImGuiFrame([&]() { (void)prefs.render(); });
    io.AddMouseButtonEvent(0, false);
    TestHarness::runImGuiFrame([&]() { (void)prefs.render(); });
  };

  clickAt(sunken_x, preview_y);
  require(settings.slotStyle == SlotStyle::Sunken,
          "clicking Classic Sunken preview in PreferencesDialog must update AppSettings::slotStyle");
  require(getActiveSlotStyle() == SlotStyle::Sunken,
          "PreferencesDialog toggle must immediately update getActiveSlotStyle()");
  require(apply_calls == 1,
          "PreferencesDialog SlotStyle change must invoke on_apply_settings callback");
  require(std::abs(preview_win->ContentSize.x - initial_content_w) < 0.5f,
          "Toggling SlotStyle preview must not shift preview block widths horizontally");

  // Click back to Rounded preview block on the left
  const float rounded_x = preview_win->Pos.x + 30.0f;
  clickAt(rounded_x, preview_y);
  require(settings.slotStyle == SlotStyle::Rounded,
          "clicking Rounded preview in PreferencesDialog must switch back to Rounded");
  require(getActiveSlotStyle() == SlotStyle::Rounded,
          "PreferencesDialog switch back must immediately update getActiveSlotStyle()");
  require(apply_calls == 2,
          "switching back to Rounded must invoke on_apply_settings callback again");
}

} // namespace

TME_TEST_MAIN(SlotStyleTests) {
  try {
    testSlotStyleStringRoundTrip();
    testAppSettingsAndRegistryPersistence();
    testContextAttachmentAndScopedIsolation();
    testDrawSpriteSlotChromeThemesAndContracts();
    testMigratedSurfacesRenderInBothStyles();
    testPreferencesDialogSlotStyleToggle();
    std::cout << "SlotStyleTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SlotStyleTests FAILED: " << e.what() << '\n';
    return 1;
  }
}
