#include "Core/HighlightSettings.h"
#include "Domain/SelectionSettings.h"
#include "Presentation/Overlays/HighlightStyleResolver.h"
#include "Services/AppSettings.h"
#include "Services/ConfigService.h"
#include "Services/SettingsRegistry.h"
#include "Tests/TestImGuiHarness.h"
#include "UI/Widgets/HighlightPreferencesSection.h"
#include "Utils/HighlightPalette.h"
#include "Utils/OklabColor.h"
#include "Tests/TestEntry.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>

namespace {

using namespace MapEditor::Core;
using namespace MapEditor::Utils;
using MapEditor::Domain::SelectionSettings;
using MapEditor::Services::AppSettings;
using MapEditor::Services::ConfigService;
using MapEditor::Services::SettingsRegistry;

void require(bool cond, const char *msg) {
  if (!cond) {
    throw std::runtime_error(msg);
  }
}

std::array<float, 3> quantize8Bit(const std::array<float, 3> &rgb) noexcept {
  return {
      static_cast<float>(highlightFloatToByte(rgb[0])) / 255.0f,
      static_cast<float>(highlightFloatToByte(rgb[1])) / 255.0f,
      static_cast<float>(highlightFloatToByte(rgb[2])) / 255.0f,
  };
}

void testHighlightSettingsDefaultsAndHex() {
  const HighlightSettings defaults{};
  require(defaults.mode == HighlightMode::Modern,
          "HighlightSettings::mode must default to Modern");
  require(defaults.modern_pulse,
          "HighlightSettings::modern_pulse must default to true");
  require(!defaults.modern_preview_translucent,
          "HighlightSettings::modern_preview_translucent must default to false");
  require(formatHighlightHexRgb(defaults.modern_color) == "#FFC444",
          "Default modern highlight color must be Search Gold #FFC444");
  require(kModernHighlightPresets.size() == 6u,
          "Must expose 6 curated highlight presets");
  require(std::string(kModernHighlightPresets[0].hex) == "#FFC444",
          "Search Gold #FFC444 must be the first curated preset");

  // Operator== must compare modern_preview_translucent cleanly.
  HighlightSettings diff_translucent = defaults;
  diff_translucent.modern_preview_translucent = true;
  require(!(diff_translucent == defaults),
          "HighlightSettings::operator== must detect modern_preview_translucent");

  require(highlightModeToString(HighlightMode::Classic) == "classic",
          "Classic mode string mismatch");
  require(highlightModeToString(HighlightMode::Modern) == "modern",
          "Modern mode string mismatch");
  require(highlightModeFromString("classic") == HighlightMode::Classic,
          "classic string must parse to Classic");
  require(highlightModeFromString("modern") == HighlightMode::Modern,
          "modern string must parse to Modern");
  require(highlightModeFromString("unknown") == HighlightMode::Modern,
          "unknown mode string must fall back to Modern");

  std::array<float, 3> parsed{};
  require(parseHighlightHexRgb("#38D9FF", parsed),
          "Valid #RRGGBB hex must parse");
  require(formatHighlightHexRgb(parsed) == "#38D9FF",
          "Parsed #38D9FF must round-trip cleanly");

  require(parseHighlightHexRgb("#2EE68AE0", parsed),
          "#RRGGBBAA must be tolerated ignoring alpha");
  require(formatHighlightHexRgb(parsed) == "#2EE68A",
          "#RRGGBBAA parse must preserve RGB bytes");

  const auto sentinel = parsed;
  require(!parseHighlightHexRgb("", parsed), "Empty string must fail");
  require(!parseHighlightHexRgb("FFC444", parsed), "Missing # must fail");
  require(!parseHighlightHexRgb("#12345", parsed), "Short hex must fail");
  require(!parseHighlightHexRgb("#GGGGGG", parsed), "Non-hex chars must fail");
  require(!parseHighlightHexRgb("#FFC444ZZ", parsed),
          "Malformed alpha tail must fail");
  require(parsed == sentinel, "Failed parse must not mutate output");
}

void testOklabRoundTripAndGamutClamp() {
  for (int ri = 0; ri <= 4; ++ri) {
    for (int gi = 0; gi <= 4; ++gi) {
      for (int bi = 0; bi <= 4; ++bi) {
        const std::array<float, 3> rgb{
            static_cast<float>(ri) * 0.25f,
            static_cast<float>(gi) * 0.25f,
            static_cast<float>(bi) * 0.25f,
        };
        const OklabColor lab = srgbToOklab(rgb);
        const OklchColor lch = oklabToOklch(lab);
        const auto rt = oklchToSrgbGamutSafe(lch);
        for (size_t c = 0; c < 3u; ++c) {
          require(std::abs(rt[c] - rgb[c]) < 5e-4f,
                  "OKLab/OKLCh round-trip exceeded tolerance");
        }
      }
    }
  }

  const OklabColor lut_lab = srgb8ToOklab(255u, 196u, 68u);
  const OklabColor flt_lab = srgbToOklab(kSearchGoldRgb);
  require(std::abs(lut_lab.L - flt_lab.L) < 1e-5f &&
              std::abs(lut_lab.a - flt_lab.a) < 1e-5f &&
              std::abs(lut_lab.b - flt_lab.b) < 1e-5f,
          "srgb8ToOklab LUT must match float srgbToOklab");

  // High out-of-gamut chroma must clamp cleanly inside [0, 1]^3.
  const auto clamped = oklchToSrgbGamutSafe({0.75f, 0.45f, 1.4f});
  for (float ch : clamped) {
    require(std::isfinite(ch) && ch >= 0.0f && ch <= 1.0f,
            "Gamut-clamped sRGB channel out of [0, 1]");
  }
}

void testSearchGoldFidelity() {
  const DerivedHighlightPalette gold = deriveHighlightPalette(kSearchGoldRgb);
  require(gold.dark_halo, "Search Gold must use dark ink halo");
  require(!gold.reverse_pulse, "Search Gold must pulse brighter, not reverse");

  require(highlightFloatToByte(gold.core_base[0]) == 255u &&
              highlightFloatToByte(gold.core_base[1]) == 196u &&
              highlightFloatToByte(gold.core_base[2]) == 68u,
          "Search Gold steady core must preserve exact #FFC444 (255,196,68)");

  const uint8_t pr = highlightFloatToByte(gold.core_peak[0]);
  const uint8_t pg = highlightFloatToByte(gold.core_peak[1]);
  const uint8_t pb = highlightFloatToByte(gold.core_peak[2]);
  require(pr >= 250u && pg >= 235u && pg <= 252u && pb >= 135u && pb <= 172u,
          "Search Gold pulse peak must match warm incandescent gold near #FFF49C");

  const uint8_t hr = highlightFloatToByte(gold.halo_rgb[0]);
  const uint8_t hg = highlightFloatToByte(gold.halo_rgb[1]);
  const uint8_t hb = highlightFloatToByte(gold.halo_rgb[2]);
  require(hr <= 24u && hg <= 24u && hb <= 24u,
          "Search Gold contrast halo must be deep dark ink near (10,12,16)");

  const uint8_t wr = highlightFloatToByte(gold.wash_rgb[0]);
  const uint8_t wg = highlightFloatToByte(gold.wash_rgb[1]);
  const uint8_t wb = highlightFloatToByte(gold.wash_rgb[2]);
  require(wr >= 245u && wg >= 195u && wg <= 228u && wb >= 48u && wb <= 88u,
          "Search Gold wash must remain warm gold near (255,212,64)");

  // Default Modern settings (Search Gold) must flag search distinction.
  const HighlightSettings modern_gold{};
  const auto search_style = resolveHighlightColors(
      modern_gold, HighlightContext::SearchTarget, 1.0f, 0.0f, false);
  require(search_style.use_search_distinction,
          "Modern Search Gold must activate SearchTarget distinction");
  require(search_style.pulse_t > 0.9f,
          "SearchTarget at t=0 with modern_pulse=true must start near peak");
}

void testUniversalWcagContrastAcrossRgbCube() {
  // Dense 11x11x11 = 1331-color cube across full sRGB space.
  for (int ri = 0; ri <= 10; ++ri) {
    for (int gi = 0; gi <= 10; ++gi) {
      for (int bi = 0; bi <= 10; ++bi) {
        const std::array<float, 3> rgb{
            static_cast<float>(ri) * 0.1f,
            static_cast<float>(gi) * 0.1f,
            static_cast<float>(bi) * 0.1f,
        };
        const auto pal = deriveHighlightPalette(rgb);
        const float raw_contrast =
            wcagContrastRatio(pal.core_base, pal.halo_rgb);
        const float q_contrast = wcagContrastRatio(quantize8Bit(pal.core_base),
                                                   quantize8Bit(pal.halo_rgb));
        require(raw_contrast >= 5.0f && q_contrast >= 5.0f,
                "Every RGB cube color must guarantee >= 5.0:1 core-vs-halo "
                "WCAG contrast");
      }
    }
  }

  // Adversarial corners & curated presets.
  const auto black_pal = deriveHighlightPalette({0.0f, 0.0f, 0.0f});
  require(!black_pal.dark_halo &&
              relativeLuminanceSrgb(black_pal.halo_rgb) > 0.80f &&
              black_pal.core_halo_contrast >= 15.0f,
          "Pure black must receive a crisp light ivory contrast halo");

  const auto navy_pal =
      deriveHighlightPalette({10.0f / 255.0f, 26.0f / 255.0f, 79.0f / 255.0f});
  require(!navy_pal.dark_halo && navy_pal.core_halo_contrast >= 10.0f,
          "Dark navy must receive a light ivory contrast halo");

  for (const auto &preset : kModernHighlightPresets) {
    const auto pal = deriveHighlightPalette(preset.rgb);
    require(pal.dark_halo, "All 6 curated presets must use dark ink halo");
    require(isHighlightRgbEqual8Bit(pal.core_base, preset.rgb),
            "All 6 curated presets must preserve exact RGB without shifting");
    require(pal.core_halo_contrast >= 6.0f,
            "All 6 curated presets must achieve >= 6.0:1 core-halo contrast");
  }
}

void testNearWhiteReversePulse() {
  const std::array<float, 3> pure_white = {1.0f, 1.0f, 1.0f};
  const auto pal = deriveHighlightPalette(pure_white);
  require(pal.dark_halo && pal.reverse_pulse,
          "Pure white must activate reverse-pulse breathing");
  require(isHighlightRgbEqual8Bit(pal.core_peak, pure_white),
          "Near-white pulse peak must remain pure white");

  const float l_peak = srgbToOklab(pal.core_peak).L;
  const float l_trough = srgbToOklab(pal.core_trough).L;
  require((l_peak - l_trough) >= 0.08f,
          "Near-white reverse pulse must have visible trough-to-peak Delta L");
  require(wcagContrastRatio(pal.core_trough, pal.halo_rgb) >= 5.0f,
          "Near-white pulse trough must stay >= 5.0:1 against dark halo");

  // Static mode (modern_pulse == false) must render crisp exact white.
  HighlightSettings static_white{};
  static_white.mode = HighlightMode::Modern;
  static_white.modern_color = pure_white;
  static_white.modern_pulse = false;
  const auto resolved_static = resolveHighlightColors(
      static_white, HighlightContext::CommittedSelection, 1.0f, 0.0f, false);
  require(highlightFloatToByte(resolved_static.outline_core.r) == 255u &&
              highlightFloatToByte(resolved_static.outline_core.g) == 255u &&
              highlightFloatToByte(resolved_static.outline_core.b) == 255u,
          "Static pure white must not dim to trough color");
}

void testSearchGoldProximityClassicGuardAndSemantics() {
  require(isNearSearchGold(kSearchGoldRgb),
          "#FFC444 must match isNearSearchGold");
  require(isNearSearchGold({1.0f, 184.0f / 255.0f, 48.0f / 255.0f}),
          "Amber gold #FFB830 must match isNearSearchGold");
  require(!isNearSearchGold(kModernHighlightPresets[1].rgb),
          "Electric Cyan must NOT match isNearSearchGold");
  require(!isNearSearchGold(kModernHighlightPresets[2].rgb),
          "Emerald Mint must NOT match isNearSearchGold");
  require(!isNearSearchGold(kModernHighlightPresets[3].rgb),
          "Royal Violet must NOT match isNearSearchGold");
  require(!isNearSearchGold(kModernHighlightPresets[4].rgb),
          "Coral Rose must NOT match isNearSearchGold");
  require(!isNearSearchGold(kModernHighlightPresets[5].rgb),
          "Ice White (achromatic) must NOT match isNearSearchGold");
  require(!isNearSearchGold({1.0f, 1.0f, 1.0f}),
          "Pure white must NOT match isNearSearchGold");
  require(!isNearSearchGold({0.0f, 0.0f, 0.0f}),
          "Pure black must NOT match isNearSearchGold");
  require(!isNearSearchGold(kSemanticDangerRgb),
          "Danger red must NOT match isNearSearchGold");
  require(!isNearSearchGold({74.0f / 255.0f, 56.0f / 255.0f, 0.0f}),
          "Dark brown must NOT match isNearSearchGold");

  // Classic mode SearchTarget must ignore modern_pulse=false and modern_color.
  HighlightSettings classic_no_pulse{};
  classic_no_pulse.mode = HighlightMode::Classic;
  classic_no_pulse.modern_color = kModernHighlightPresets[1].rgb;
  classic_no_pulse.modern_pulse = false;
  const auto classic_search_t0 = resolveHighlightColors(
      classic_no_pulse, HighlightContext::SearchTarget, 1.0f, 0.0f, false);
  const auto classic_search_settled = resolveHighlightColors(
      classic_no_pulse, HighlightContext::SearchTarget, 1.0f, 3.0f, false);
  require(classic_search_t0.pulse_t > 0.9f &&
              classic_search_settled.pulse_t == 0.0f,
          "Classic SearchTarget must keep 2s burst -> settle regardless of "
          "modern_pulse");
  require(!classic_search_t0.use_search_distinction,
          "Classic SearchTarget must ignore modern_color");

  // Modern mode SearchTarget respects modern_pulse=false (immediate settle).
  HighlightSettings modern_no_pulse{};
  modern_no_pulse.mode = HighlightMode::Modern;
  modern_no_pulse.modern_color = kModernHighlightPresets[1].rgb;
  modern_no_pulse.modern_pulse = false;
  const auto modern_search_t0 = resolveHighlightColors(
      modern_no_pulse, HighlightContext::SearchTarget, 1.0f, 0.0f, false);
  require(modern_search_t0.pulse_t == 0.0f &&
              !modern_search_t0.use_search_distinction,
          "Modern SearchTarget must honor modern_pulse=false and Cyan non-gold");

  // Destructive contexts render outline-only semantic Danger Red + dark halo
  // (zero wash fill / diagonal hatch shade) regardless of user accent color.
  HighlightSettings red_user{};
  red_user.mode = HighlightMode::Modern;
  red_user.modern_color = {1.0f, 0.0f, 0.0f};
  const auto doomed = resolveHighlightColors(
      red_user, HighlightContext::DestructivePreview, 1.0f, 0.5f, false);
  const auto aftermath = resolveHighlightColors(
      red_user, HighlightContext::DestructiveAftermath, 1.0f, 0.5f, false);
  require(doomed.wash_fill.a == 0.0f && doomed.hatch_fill.a == 0.0f &&
              doomed.outline_core.a > 0.8f && doomed.contrast_halo.a > 0.7f,
          "DestructivePreview must be outline-only Red (zero wash/hatch)");
  require(aftermath.wash_fill.a == 0.0f && aftermath.hatch_fill.a == 0.0f &&
              aftermath.outline_core.a > 0.8f &&
              aftermath.contrast_halo.a > 0.7f,
          "DestructiveAftermath must be outline-only Red (zero wash/hatch)");
}

void testBrushStyleResolverAndNullFallback() {
  HighlightSettings modern{};
  modern.mode = HighlightMode::Modern;
  modern.modern_pulse = true;
  const auto brush_vis = MapEditor::Presentation::resolveHighlightVisuals(
      &modern, HighlightContext::BrushPreview, 1.0f, 0.5, false);
  require(brush_vis.is_modern && brush_vis.max_search_radius == 8 &&
              brush_vis.core_width_px > 0.0f &&
              brush_vis.halo_width_px > brush_vis.core_width_px,
          "HighlightStyleResolver must map BrushPreview with max_search_radius=8");

  const auto destructive_vis = MapEditor::Presentation::resolveHighlightVisuals(
      &modern, HighlightContext::DestructivePreview, 1.0f, 0.5, false);
  require(destructive_vis.wash_color == 0u && destructive_vis.hatch_color == 0u &&
              (destructive_vis.marquee_fill_color & 0xFFu) > 200u,
          "DestructivePreview must have zero wash/hatch while keeping red "
          "Alt-subtract marquee fill");

  const auto null_vis = MapEditor::Presentation::resolveHighlightVisuals(
      nullptr, HighlightContext::BrushPreview, 1.0f, 0.5, false);
  require(!null_vis.is_modern && null_vis.pulse_intensity == 0.0f,
          "HighlightStyleResolver nullptr settings must fall back to Classic");
}

void testTomlRoundTripAndLegacyKeyIgnore() {
  const auto stamp =
      std::chrono::steady_clock::now().time_since_epoch().count();
  const auto tmp_path = std::filesystem::temp_directory_path() /
                        ("tme_highlight_prefs_" + std::to_string(stamp) +
                         ".toml");

  // 1. Legacy TOML containing retired selection visual keys & no [highlight].
  {
    ConfigService legacy_w;
    legacy_w.setConfigPath(tmp_path);
    legacy_w.set("selection.hover_highlight_color", "#FF00FFFF");
    legacy_w.set("selection.hover_highlight_hatch", true);
    legacy_w.set("selection.hover_highlight_hatch_opacity", 50);
    legacy_w.set("selection.bucket_preview_outline", false);
    legacy_w.set("selection.bucket_preview_color", "#11223344");
    legacy_w.set("selection.bucket_preview_wash", true);
    legacy_w.set("highlight.modern_secondary_color", "#38D9FF");
    require(legacy_w.save(), "Failed writing legacy TOML fixture");
  }
  {
    ConfigService legacy_r;
    legacy_r.setConfigPath(tmp_path);
    require(legacy_r.load(), "Failed loading legacy TOML fixture");

    AppSettings app{};
    app.highlight.mode = HighlightMode::Classic;
    app.highlight.modern_pulse = false;
    app.highlight.modern_preview_translucent = true;
    app.highlight.modern_color = {0.0f, 0.0f, 0.0f};
    app.loadFromConfig(legacy_r);
    require(app.highlight.mode == HighlightMode::Modern &&
                app.highlight.modern_pulse &&
                !app.highlight.modern_preview_translucent &&
                formatHighlightHexRgb(app.highlight.modern_color) == "#FFC444",
            "Missing [highlight] keys must load clean Modern/#FFC444/"
            "pulse=true/translucent=false defaults while ignoring retired "
            "legacy keys");

    SelectionSettings sel{};
    sel.hover_highlight = false;
    SettingsRegistry::loadSelectionSettings(legacy_r, sel);
    require(sel.hover_highlight,
            "Missing selection.hover_highlight must default to true");
  }

  // 2. Round-trip custom [highlight] + selection.hover_highlight=false.
  {
    AppSettings saved_app{};
    saved_app.highlight.mode = HighlightMode::Classic;
    saved_app.highlight.modern_color = kModernHighlightPresets[1].rgb;
    saved_app.highlight.modern_pulse = false;
    saved_app.highlight.modern_preview_translucent = true;

    SelectionSettings saved_sel{};
    saved_sel.hover_highlight = false;

    ConfigService w;
    w.setConfigPath(tmp_path);
    saved_app.saveToConfig(w);
    SettingsRegistry::saveSelectionSettings(w, saved_sel);
    require(w.save(), "Failed saving custom [highlight] TOML");
  }
  {
    ConfigService r;
    r.setConfigPath(tmp_path);
    require(r.load(), "Failed reloading custom [highlight] TOML");

    AppSettings loaded_app{};
    loaded_app.loadFromConfig(r);
    require(loaded_app.highlight.mode == HighlightMode::Classic &&
                !loaded_app.highlight.modern_pulse &&
                loaded_app.highlight.modern_preview_translucent &&
                formatHighlightHexRgb(loaded_app.highlight.modern_color) ==
                    "#38D9FF",
            "Custom [highlight] TOML round-trip mismatch");

    SelectionSettings loaded_sel{};
    SettingsRegistry::loadSelectionSettings(r, loaded_sel);
    require(!loaded_sel.hover_highlight,
            "selection.hover_highlight=false round-trip mismatch");
  }

  // 3. Malformed values fall back cleanly.
  {
    ConfigService bad_w;
    bad_w.setConfigPath(tmp_path);
    bad_w.set("highlight.mode", "invalid_mode");
    bad_w.set("highlight.modern_color", "not-a-hex");
    require(bad_w.save(), "Failed saving malformed [highlight] fixture");
  }
  {
    ConfigService bad_r;
    bad_r.setConfigPath(tmp_path);
    require(bad_r.load(), "Failed loading malformed [highlight] fixture");
    AppSettings loaded{};
    loaded.loadFromConfig(bad_r);
    require(loaded.highlight.mode == HighlightMode::Modern &&
                !loaded.highlight.modern_preview_translucent &&
                formatHighlightHexRgb(loaded.highlight.modern_color) ==
                    "#FFC444",
            "Malformed [highlight] values must fall back safely");
  }

  std::error_code ec;
  std::filesystem::remove(tmp_path, ec);
}

void testPreferencesImGuiSmoke() {
  // Headless Dear ImGui v1.93.1 draw-list smoke test for
  // renderHighlightPreferencesSection (both Classic and Modern modes).
  TestHarness::ScopedHeadlessImGui imgui(ImVec2(800.0f, 600.0f));

  auto measureModeGeometry = [](HighlightSettings s) {
    int total_verts = 0;
    int total_indices = 0;
    float max_abs_coord = 0.0f;
    TestHarness::runImGuiFrame([&]() {
      ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
      ImGui::SetNextWindowSize(ImVec2(640.0f, 500.0f));
      if (ImGui::Begin("HighlightPrefsSmoke")) {
        (void)MapEditor::UI::Widgets::renderHighlightPreferencesSection(s);
      }
      ImGui::End();
    });
    const ImDrawData *dd = ImGui::GetDrawData();
    if (dd) {
      total_verts = dd->TotalVtxCount;
      total_indices = dd->TotalIdxCount;
      for (const ImDrawList *list : dd->CmdLists) {
        if (!list) continue;
        for (const ImDrawVert &v : list->VtxBuffer) {
          max_abs_coord = std::max(
              max_abs_coord, std::max(std::abs(v.pos.x), std::abs(v.pos.y)));
        }
      }
    }
    return std::tuple<int, int, float>{total_verts, total_indices, max_abs_coord};
  };

  HighlightSettings classic{};
  classic.mode = HighlightMode::Classic;
  const auto [classic_v, classic_i, classic_max] = measureModeGeometry(classic);
  require(classic_v > 0 && classic_i > 0 && classic_max <= 800.0f,
          "Classic HighlightPreferencesSection must emit bounded ImGui geometry");

  HighlightSettings modern{};
  modern.mode = HighlightMode::Modern;
  modern.modern_pulse = true;
  const auto [modern_v, modern_i, modern_max] = measureModeGeometry(modern);
  require(modern_v > classic_v + 100 && modern_i > classic_i + 100 &&
              modern_max <= 800.0f,
          "Modern HighlightPreferencesSection must emit bounded swatches, "
          "picker, pulse checkbox, and Dark Cave / Bright Snow preview cards");

  modern.modern_pulse = false;
  modern.modern_preview_translucent = true;
  modern.modern_color = {1.0f, 1.0f, 1.0f};
  const auto [static_v, static_i, static_max] = measureModeGeometry(modern);
  require(static_v > classic_v + 100 && static_i > classic_i + 100 &&
              static_max <= 800.0f,
          "Modern static-pulse translucent near-white preview must render "
          "bounded geometry");

  // Narrow-width wrap smoke test (< 390px) for single-line toggle wrap safety.
  TestHarness::runImGuiFrame([&]() {
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(360.0f, 520.0f));
    if (ImGui::Begin("HighlightPrefsNarrowSmoke")) {
      (void)MapEditor::UI::Widgets::renderHighlightPreferencesSection(modern);
    }
    ImGui::End();
  });
  const ImDrawData *narrow_dd = ImGui::GetDrawData();
  require(narrow_dd != nullptr && narrow_dd->TotalVtxCount > 0,
          "Narrow HighlightPreferencesSection wrap must render cleanly");
}

} // namespace

TME_TEST_MAIN(HighlightPaletteTests) {
  try {
    testHighlightSettingsDefaultsAndHex();
    testOklabRoundTripAndGamutClamp();
    testSearchGoldFidelity();
    testUniversalWcagContrastAcrossRgbCube();
    testNearWhiteReversePulse();
    testSearchGoldProximityClassicGuardAndSemantics();
    testBrushStyleResolverAndNullFallback();
    testTomlRoundTripAndLegacyKeyIgnore();
    testPreferencesImGuiSmoke();
    std::cout << "HighlightPaletteTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "HighlightPaletteTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
