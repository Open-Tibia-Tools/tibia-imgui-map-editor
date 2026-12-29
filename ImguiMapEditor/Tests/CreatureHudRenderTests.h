#pragma once

#include "Core/Config.h"
#include "Core/CreatureHudLayout.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/ICoordinateTransformer.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/SpawnXmlReader.h"
#include "Presentation/Overlays/CreatureHudOverlay.h"
#include "Services/ViewSettings.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/Typography.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <glm/glm.hpp>
#include <imgui.h>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace CreatureHudRenderTests {

using namespace MapEditor;
using namespace MapEditor::Core::CreatureHud;
using MapEditor::Presentation::CreatureHudOverlay;

inline void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

inline void requireNear(float actual, float expected, std::string_view label) {
  if (std::fabs(actual - expected) > 1e-3f) {
    throw std::runtime_error(
        std::format("{}: expected {}, got {}", label, expected, actual));
  }
}

struct ScopedTempFile {
  std::filesystem::path path;
  ~ScopedTempFile() {
    if (!path.empty()) {
      std::error_code ec;
      std::filesystem::remove(path, ec);
    }
  }
};

struct MockCamera final : public Domain::ICoordinateTransformer {
  glm::vec2 origin_tile{98.0f, 98.0f};
  glm::vec2 viewport_pos{0.0f, 0.0f};
  glm::vec2 viewport_size{800.0f, 600.0f};
  float zoom = 2.0f;
  int floor = 7;

  Domain::Position screenToTile(const glm::vec2 &p) const override {
    const float tp = Config::Rendering::TILE_SIZE * zoom;
    return Domain::Position(
        static_cast<int32_t>(std::floor(origin_tile.x + (p.x - viewport_pos.x) / tp)),
        static_cast<int32_t>(std::floor(origin_tile.y + (p.y - viewport_pos.y) / tp)),
        static_cast<int16_t>(floor));
  }
  glm::vec2 tileToScreen(const Domain::Position &t) const override {
    const float tp = Config::Rendering::TILE_SIZE * zoom;
    return viewport_pos + glm::vec2((static_cast<float>(t.x) - origin_tile.x) * tp,
                                    (static_cast<float>(t.y) - origin_tile.y) * tp);
  }
  glm::vec2 getCameraPosition() const override { return origin_tile; }
  float getZoom() const override { return zoom; }
  int getCurrentFloor() const override { return floor; }
  glm::vec2 getViewportPos() const override { return viewport_pos; }
  glm::vec2 getViewportSize() const override { return viewport_size; }
};

struct VertBox {
  float min_x = std::numeric_limits<float>::infinity();
  float min_y = std::numeric_limits<float>::infinity();
  float max_x = -std::numeric_limits<float>::infinity();
  float max_y = -std::numeric_limits<float>::infinity();
  size_t count = 0;

  void add(float x, float y) noexcept {
    min_x = std::min(min_x, x);
    min_y = std::min(min_y, y);
    max_x = std::max(max_x, x);
    max_y = std::max(max_y, y);
    ++count;
  }
};

inline void writeTextFile(const std::filesystem::path &path, std::string_view content) {
  std::ofstream out(path, std::ios::binary);
  require(out.is_open(), "Failed to create temp XML test file");
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  require(out.good(), "Failed to write temp XML test file");
}

inline VertBox measureVertsInRect(const ImDrawList &dl, float x0, float y0, float x1, float y1,
                                  ImU32 required_col = 0u) noexcept {
  VertBox box;
  for (int i = 0; i < dl.VtxBuffer.Size; ++i) {
    const ImDrawVert &v = dl.VtxBuffer[i];
    if (v.pos.x >= x0 && v.pos.x <= x1 && v.pos.y >= y0 && v.pos.y <= y1 &&
        (required_col == 0u || v.col == required_col)) {
      box.add(v.pos.x, v.pos.y);
    }
  }
  return box;
}

inline VertBox expectedTextQuadBounds(ImFont *font, float font_size, float text_x, float text_y,
                                      std::string_view text) {
  VertBox box;
  ImFontBaked *baked = font->GetFontBaked(font_size);
  const float scale = font_size / baked->Size;
  float pen_x = text_x;
  for (char c : text) {
    const ImFontGlyph *g = baked->FindGlyph(static_cast<ImWchar>(static_cast<unsigned char>(c)));
    if (g && g->Visible) {
      box.add(pen_x + g->X0 * scale, text_y + g->Y0 * scale);
      box.add(pen_x + g->X1 * scale, text_y + g->Y1 * scale);
    }
    if (g) {
      pen_x += g->AdvanceX * scale;
    }
  }
  return box;
}

inline void requireBoxNear(const VertBox &actual, const VertBox &expected, std::string_view label) {
  require(actual.count > 0u, std::format("{} emitted zero vertices", label));
  requireNear(actual.min_x, expected.min_x, std::format("{}.min_x", label));
  requireNear(actual.min_y, expected.min_y, std::format("{}.min_y", label));
  requireNear(actual.max_x, expected.max_x, std::format("{}.max_x", label));
  requireNear(actual.max_y, expected.max_y, std::format("{}.max_y", label));
}

inline void verifyTypographyScopedFont(ImGuiIO &io, ImFont *regular_font, ImFont *bold_font) {
  UI::Typography::setBoldFont(nullptr);
  require(UI::Typography::resolveFont(UI::Typography::Weight::Bold) == regular_font,
          "resolveFont(Bold) falls back to regular font when bold is unset");
  UI::Typography::setBoldFont(bold_font);
  require(UI::Typography::resolveFont(UI::Typography::Weight::Bold) == bold_font,
          "resolveFont(Bold) returns registered bold font");
  require(UI::Typography::resolveFont(UI::Typography::Weight::Regular) == regular_font,
          "resolveFont(Regular) returns regular font");

  {
    UI::Typography::ScopedFont bold_scope(UI::Typography::Role::Small, UI::Typography::Weight::Bold);
    require(ImGui::GetFont() == bold_font, "ScopedFont(Bold) activates bold font");
    UI::Typography::ScopedFont nested_reg(UI::Typography::Role::Body, UI::Typography::Weight::Regular);
    require(ImGui::GetFont() == regular_font, "Nested ScopedFont(Regular) restores regular font");
  }
  require(ImGui::GetFont() == regular_font, "Exiting ScopedFont restores outer regular font");

  // Nested Regular-inside-Bold and Bold-unset fallback when io.FontDefault == nullptr
  io.FontDefault = nullptr;
  require(UI::Typography::resolveFont(UI::Typography::Weight::Regular) == regular_font,
          "resolveFont(Regular) falls back to Fonts[0] when FontDefault is null");
  require(UI::Typography::resolveFont(UI::Typography::Weight::Bold) == bold_font,
          "resolveFont(Bold) returns bold font when FontDefault is null");
  {
    UI::Typography::ScopedFont bold_scope(UI::Typography::Role::Small, UI::Typography::Weight::Bold);
    require(ImGui::GetFont() == bold_font, "ScopedFont(Bold) activates bold with null FontDefault");
    {
      UI::Typography::ScopedFont nested_reg(UI::Typography::Role::Body, UI::Typography::Weight::Regular);
      require(ImGui::GetFont() == regular_font,
              "Nested ScopedFont(Regular) restores Fonts[0] when FontDefault is null");
    }
    require(ImGui::GetFont() == bold_font, "Popping nested Regular restores Bold with null FontDefault");
  }
  UI::Typography::setBoldFont(nullptr);
  require(UI::Typography::resolveFont(UI::Typography::Weight::Bold) == regular_font,
          "resolveFont(Bold) falls back to Fonts[0] when bold unset and FontDefault is null");
  {
    UI::Typography::ScopedFont bold_fallback(UI::Typography::Role::Small, UI::Typography::Weight::Bold);
    require(ImGui::GetFont() == regular_font,
            "ScopedFont(Bold) falls back to Fonts[0] when bold unset and FontDefault is null");
  }
  io.FontDefault = regular_font;
  UI::Typography::setBoldFont(bold_font);
}

inline float verifyCatGeometryAtScale(ImDrawList &dl, CreatureHudOverlay &overlay,
                                      const MockCamera &camera, const Domain::ChunkedMap &map,
                                      ImGuiIO &io, ImFont *bold_font, const glm::vec2 &cat_tl,
                                      float tile_px, float ui_scale, std::string_view tag) {
  const ImU32 col_green = IM_COL32(kGreen.r, kGreen.g, kGreen.b, kGreen.a);
  const ImU32 col_black = IM_COL32(kBlack.r, kBlack.g, kBlack.b, kBlack.a);
  ImGui::GetStyle().FontScaleDpi = ui_scale;

  dl._ResetForNewFrame();
  dl.PushTexture(io.Fonts->TexRef);
  dl.PushClipRectFullScreen();
  Services::ViewSettings settings{};
  settings.show_creatures = true;
  settings.show_creature_names = true;
  settings.show_creature_timers = true;
  settings.show_as_minimap = false;
  overlay.render(&dl, camera, &map, nullptr, settings, 7);

  float font_size = 0.0f;
  float ascent = 0.0f;
  {
    UI::Typography::ScopedFont scoped(UI::Typography::Role::Small, UI::Typography::Weight::Bold);
    font_size = ImGui::GetFontSize();
    const ImFontBaked *baked = bold_font->GetFontBaked(font_size);
    ascent = baked ? scaleFontAscent(baked->Ascent, baked->Size, font_size) : 0.0f;
  }
  require(ascent > 0.0f, std::format("{} bold font must have positive ascent", tag));
  const float outline_px = std::max(1.0f, std::round(ui_scale));
  const NameBarLayout lay =
      computeCreatureNameBarLayout(cat_tl.x, cat_tl.y, camera.zoom, 0, 0, 0.0f, 0.0f, ui_scale);

  const VertBox bar_bg = measureVertsInRect(
      dl, lay.bar_background.x - 0.5f, lay.bar_background.y - 0.5f,
      lay.bar_background.x + lay.bar_background.w + 0.5f,
      lay.bar_background.y + lay.bar_background.h + 0.5f, col_black);
  const VertBox bar_fill = measureVertsInRect(
      dl, lay.bar_background.x, lay.bar_background.y,
      lay.bar_background.x + lay.bar_background.w,
      lay.bar_background.y + lay.bar_background.h, col_green);
  requireBoxNear(bar_bg,
                 {lay.bar_background.x, lay.bar_background.y,
                  lay.bar_background.x + lay.bar_background.w,
                  lay.bar_background.y + lay.bar_background.h, 4},
                 std::format("{} bar_bg", tag));
  requireBoxNear(bar_fill,
                 {lay.health_fill.x, lay.health_fill.y,
                  lay.health_fill.x + lay.health_fill.w,
                  lay.health_fill.y + lay.health_fill.h, 4},
                 std::format("{} bar_fill", tag));

  const ImVec2 name_sz = bold_font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, "Cat", "Cat" + 3);
  const float name_x = std::round(lay.anchor_x - name_sz.x * 0.5f);
  const float name_y = computeNameTextTopY(lay.bar_background.y, name_sz.y, ascent, ui_scale);
  const VertBox exp_name = expectedTextQuadBounds(bold_font, font_size, name_x, name_y, "Cat");
  const VertBox got_name_fg = measureVertsInRect(
      dl, cat_tl.x - 40.0f, cat_tl.y - 80.0f,
      cat_tl.x + tile_px + 40.0f, lay.bar_background.y - 0.5f, col_green);
  const VertBox got_name_ol = measureVertsInRect(
      dl, cat_tl.x - 40.0f, cat_tl.y - 80.0f,
      cat_tl.x + tile_px + 40.0f, lay.bar_background.y - 0.5f, col_black);
  requireBoxNear(got_name_fg, exp_name, std::format("{} Cat name fg", tag));
  requireBoxNear(got_name_ol,
                 {exp_name.min_x - outline_px, exp_name.min_y - outline_px,
                  exp_name.max_x + outline_px, exp_name.max_y + outline_px, 1},
                 std::format("{} Cat name ol", tag));
  const float emitted_baseline_y = (got_name_fg.min_y - (exp_name.min_y - name_y)) + ascent;
  requireNear(bar_bg.min_y - emitted_baseline_y,
              std::round(kNameBaselineOffsetFromBar * ui_scale),
              std::format("{} name baseline-to-bar gap", tag));

  const TimerLayout tlay = computeCreatureTimerLayout(cat_tl.x, cat_tl.y, camera.zoom, ui_scale);
  const ImVec2 timer_sz = bold_font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, "90s", "90s" + 3);
  const float timer_x = std::round(tlay.right_x - timer_sz.x);
  const float timer_y = computeTimerTextTopY(tlay.bottom_y, timer_sz.y, ascent);
  const VertBox exp_timer = expectedTextQuadBounds(bold_font, font_size, timer_x, timer_y, "90s");
  const VertBox got_timer_fg = measureVertsInRect(
      dl, cat_tl.x, cat_tl.y + tile_px * 0.25f, cat_tl.x + tile_px, cat_tl.y + tile_px, col_green);
  const VertBox got_timer_ol = measureVertsInRect(
      dl, cat_tl.x, cat_tl.y + tile_px * 0.25f, cat_tl.x + tile_px, cat_tl.y + tile_px, col_black);
  requireBoxNear(got_timer_fg, exp_timer, std::format("{} 90s timer fg", tag));
  requireBoxNear(got_timer_ol,
                 {exp_timer.min_x - outline_px, exp_timer.min_y - outline_px,
                  exp_timer.max_x + outline_px, exp_timer.max_y + outline_px, 1},
                 std::format("{} 90s timer ol", tag));

  const float emitted_timer_base = (got_timer_fg.min_y - (exp_timer.min_y - timer_y)) + ascent;
  const float pad = std::round(kTimerPadding * ui_scale);
  const float expected_margin = pad - outline_px;
  requireNear((cat_tl.y + tile_px) - (emitted_timer_base + outline_px), expected_margin,
              std::format("{} 90s timer bottom outline margin", tag));
  require(got_timer_ol.max_x <= cat_tl.x + tile_px - expected_margin + 1e-3f,
          std::format("{} 90s timer right outline {} exceeds tile right margin {} (max_y={}, tile_bottom={}, ascent={}, exp_max_y={})",
                      tag, got_timer_ol.max_x, cat_tl.x + tile_px - expected_margin,
                      got_timer_ol.max_y, cat_tl.y + tile_px, ascent, exp_timer.max_y));
  require(got_timer_ol.max_y <= cat_tl.y + tile_px + 1e-3f,
          std::format("{} 90s timer bottom outline {} exceeds tile bottom {} (ascent={}, font_size={}, timer_y={}, fg_max_y={})",
                      tag, got_timer_ol.max_y, cat_tl.y + tile_px, ascent, font_size, timer_y, got_timer_fg.max_y));
  return font_size;
}

inline void testEndToEndMonsterTimerAndNameHudRender() {
  Domain::ChunkedMap map;
  const Domain::Position cat_pos{100, 100, 7};
  const Domain::Position lizzie_pos{104, 100, 7};
  require(map.getOrCreateTile(cat_pos) != nullptr, "create Cat tile");
  require(map.getOrCreateTile(lizzie_pos) != nullptr, "create Lizzie tile");

  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  ScopedTempFile monster_xml{std::filesystem::temp_directory_path() /
                             std::format("tme_hud_monsters_{}.xml", stamp)};
  ScopedTempFile npc_xml{std::filesystem::temp_directory_path() /
                         std::format("tme_hud_npcs_{}.xml", stamp)};
  writeTextFile(monster_xml.path,
                "<?xml version=\"1.0\"?>\n<monsters>\n"
                "  <monster centerx=\"100\" centery=\"100\" centerz=\"7\" radius=\"2\">\n"
                "    <monster name=\"Cat\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"90\" direction=\"2\" />\n"
                "  </monster>\n</monsters>\n");
  writeTextFile(npc_xml.path,
                "<?xml version=\"1.0\"?>\n<npcs>\n"
                "  <npc centerx=\"104\" centery=\"100\" centerz=\"7\" radius=\"1\">\n"
                "    <npc name=\"Lizzie\" x=\"0\" y=\"0\" z=\"7\" spawntime=\"60\" direction=\"2\" />\n"
                "  </npc>\n</npcs>\n");

  const auto m_res = IO::SpawnXmlReader::read(monster_xml.path, map, IO::SpawnKindFilter::MonstersOnly);
  const auto n_res = IO::SpawnXmlReader::read(npc_xml.path, map, IO::SpawnKindFilter::NpcsOnly);
  require(m_res.success && m_res.creatures_loaded == 1, "SpawnXmlReader loaded Cat monster");
  require(n_res.success && n_res.creatures_loaded == 1, "SpawnXmlReader loaded Lizzie NPC");
  const Domain::Creature *cat = map.getTile(cat_pos)->getCreature();
  const Domain::Creature *lizzie = map.getTile(lizzie_pos)->getCreature();
  require(cat && !cat->is_npc && cat->spawn_time == 90, "Cat is monster with 90s spawn_time");
  require(lizzie && lizzie->is_npc && lizzie->spawn_time == 60, "Lizzie is NPC with 60s spawn_time");

  struct ImGuiGuard {
    UI::ImGuiContextData ctx_data{};
    ImGuiContext *ctx = nullptr;
    ImGuiGuard() : ctx(ImGui::CreateContext()) {
      (void)UI::attachImGuiContextData(&ctx_data);
    }
    ~ImGuiGuard() {
      UI::Typography::setBoldFont(nullptr);
      if (ctx) {
        (void)UI::detachImGuiContextData(&ctx_data);
        ImGui::DestroyContext(ctx);
      }
    }
  } guard;

  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(800.0f, 600.0f);
  io.DeltaTime = 1.0f / 60.0f;
  ImFont *regular_font = io.Fonts->AddFontDefault();
  ImFont *bold_font = io.Fonts->AddFontDefault();
  io.FontDefault = regular_font;
  unsigned char *pixels = nullptr;
  int tex_w = 0, tex_h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &tex_w, &tex_h);

  ImGui::NewFrame();
  verifyTypographyScopedFont(io, regular_font, bold_font);

  MockCamera camera;
  CreatureHudOverlay overlay;
  ImDrawList dl(ImGui::GetDrawListSharedData());
  const ImU32 col_green = IM_COL32(kGreen.r, kGreen.g, kGreen.b, kGreen.a);
  const glm::vec2 cat_tl = camera.tileToScreen(cat_pos);
  const glm::vec2 liz_tl = camera.tileToScreen(lizzie_pos);
  const float tile_px = kTileSize * camera.zoom;

  const float font_1x = verifyCatGeometryAtScale(dl, overlay, camera, map, io, bold_font,
                                                 cat_tl, tile_px, 1.0f, "1x");
  require(measureVertsInRect(dl, liz_tl.x + tile_px * 0.4f, liz_tl.y + tile_px * 0.5f,
                             liz_tl.x + tile_px, liz_tl.y + tile_px).count == 0u,
          "Lizzie NPC must NOT render a spawn timer in bottom-right corner");
  require(measureVertsInRect(dl, liz_tl.x - 20.0f, liz_tl.y - 40.0f,
                             liz_tl.x + tile_px + 20.0f, liz_tl.y + 4.0f, col_green).count > 0u,
          "Lizzie NPC must still render name and health bar");

  const float font_2x = verifyCatGeometryAtScale(dl, overlay, camera, map, io, bold_font,
                                                 cat_tl, tile_px, 2.0f, "2x-HiDPI");
  requireNear(font_2x, font_1x * 2.0f, "2x HiDPI font size scales linearly with FontScaleDpi");
  ImGui::GetStyle().FontScaleDpi = 1.0f;

  auto runPass = [&](bool show_creatures, bool show_names, bool show_timers) {
    dl._ResetForNewFrame();
    dl.PushTexture(io.Fonts->TexRef);
    dl.PushClipRectFullScreen();
    Services::ViewSettings settings{};
    settings.show_creatures = show_creatures;
    settings.show_creature_names = show_names;
    settings.show_creature_timers = show_timers;
    settings.show_as_minimap = false;
    overlay.render(&dl, camera, &map, nullptr, settings, 7);
  };

  runPass(true, true, false);
  require(measureVertsInRect(dl, cat_tl.x + tile_px * 0.4f, cat_tl.y + tile_px * 0.5f,
                             cat_tl.x + tile_px, cat_tl.y + tile_px).count == 0u,
          "show_creature_timers=false must suppress Cat spawn timer");
  require(dl.VtxBuffer.Size > 0, "show_creature_names=true still emits names and bars");

  runPass(true, false, true);
  require(measureVertsInRect(dl, cat_tl.x + tile_px * 0.4f, cat_tl.y + tile_px * 0.5f,
                             cat_tl.x + tile_px, cat_tl.y + tile_px, col_green).count > 0u,
          "Timers-only mode must still render Cat spawn timer");
  require(measureVertsInRect(dl, cat_tl.x - 20.0f, cat_tl.y - 40.0f,
                             cat_tl.x + tile_px + 20.0f, cat_tl.y + 4.0f).count == 0u,
          "show_creature_names=false must suppress names and bars");

  runPass(false, true, true);
  require(dl.VtxBuffer.Size == 0, "show_creatures=false must suppress all creature HUD");

  ImGui::Render();
}

} // namespace CreatureHudRenderTests
