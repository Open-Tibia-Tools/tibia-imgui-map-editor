#pragma once

#include "Core/Config.h"
#include "Core/CreatureHudLayout.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/GamePreviewState.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/Outfit.h"
#include "Domain/Position.h"
#include "Domain/Tile.h"
#include "IO/Loader/SourceFragments.h"
#include "Rendering/Passes/IngamePreviewRenderer.h"
#include "Services/ClientDataService.h"
#include "Services/CreatureHudMetadata.h"
#include "Services/ViewSettings.h"
#include "Tests/CreatureHudRenderTests.h"
#include "UI/Core/Typography.h"
#include "UI/Windows/IngamePreviewHud.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <memory>
#include <string_view>

namespace IngamePreviewHudTests {

using namespace MapEditor;
using namespace MapEditor::Core::CreatureHud;
using CreatureHudRenderTests::expectedTextQuadBounds;
using CreatureHudRenderTests::measureVertsInRect;
using CreatureHudRenderTests::require;
using CreatureHudRenderTests::requireBoxNear;
using CreatureHudRenderTests::requireNear;
using CreatureHudRenderTests::VertBox;

enum class VertKind : uint8_t { Any, SolidRect, GlyphText };

inline VertBox measureVertsByKind(const ImDrawList &dl, float x0, float y0,
                                  float x1, float y1, ImU32 required_col,
                                  VertKind kind) noexcept {
  const ImVec2 white_uv = ImGui::GetFontTexUvWhitePixel();
  VertBox box;
  for (int i = 0; i < dl.VtxBuffer.Size; ++i) {
    const ImDrawVert &v = dl.VtxBuffer[i];
    if (v.pos.x < x0 || v.pos.x > x1 || v.pos.y < y0 || v.pos.y > y1) {
      continue;
    }
    if (required_col != 0u && v.col != required_col) {
      continue;
    }
    const bool is_white_uv = std::fabs(v.uv.x - white_uv.x) < 1e-6f &&
                             std::fabs(v.uv.y - white_uv.y) < 1e-6f;
    if (kind == VertKind::SolidRect && !is_white_uv) {
      continue;
    }
    if (kind == VertKind::GlyphText && is_white_uv) {
      continue;
    }
    box.add(v.pos.x, v.pos.y);
  }
  return box;
}

inline void verifyNameBarEntry(const ImDrawList &dl, ImFont *bold_font,
                               float font_size, float ascent, float ui_scale,
                               const NameBarLayout &lay, std::string_view name,
                               std::string_view tag) {
  const ImU32 col_green = IM_COL32(kGreen.r, kGreen.g, kGreen.b, kGreen.a);
  const ImU32 col_black = IM_COL32(kBlack.r, kBlack.g, kBlack.b, kBlack.a);
  const float outline_px = std::max(1.0f, std::round(ui_scale));

  const VertBox bar_bg = measureVertsByKind(
      dl, lay.bar_background.x - 0.5f, lay.bar_background.y - 0.5f,
      lay.bar_background.x + lay.bar_background.w + 0.5f,
      lay.bar_background.y + lay.bar_background.h + 0.5f, col_black,
      VertKind::SolidRect);
  const VertBox bar_fill = measureVertsByKind(
      dl, lay.bar_background.x, lay.bar_background.y,
      lay.bar_background.x + lay.bar_background.w,
      lay.bar_background.y + lay.bar_background.h, col_green,
      VertKind::SolidRect);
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

  const char *begin = name.data();
  const char *end = begin + name.size();
  const ImVec2 name_sz =
      bold_font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, begin, end);
  const float name_x = std::round(lay.anchor_x - name_sz.x * 0.5f);
  const float name_y =
      computeNameTextTopY(lay.bar_background.y, name_sz.y, ascent, ui_scale);
  const VertBox exp_name =
      expectedTextQuadBounds(bold_font, font_size, name_x, name_y, name);
  const float pad = 4.0f * ui_scale;
  const VertBox got_fg = measureVertsByKind(
      dl, exp_name.min_x - pad, exp_name.min_y - pad, exp_name.max_x + pad,
      exp_name.max_y + pad, col_green, VertKind::GlyphText);
  const VertBox got_ol = measureVertsByKind(
      dl, exp_name.min_x - pad, exp_name.min_y - pad, exp_name.max_x + pad,
      exp_name.max_y + pad, col_black, VertKind::GlyphText);
  requireBoxNear(got_fg, exp_name, std::format("{} name fg", tag));
  requireBoxNear(got_ol,
                 {exp_name.min_x - outline_px, exp_name.min_y - outline_px,
                  exp_name.max_x + outline_px, exp_name.max_y + outline_px, 1},
                 std::format("{} name ol", tag));
  const float emitted_baseline_y =
      (got_fg.min_y - (exp_name.min_y - name_y)) + ascent;
  requireNear(bar_bg.min_y - emitted_baseline_y,
              std::round(kNameBaselineOffsetFromBar * ui_scale),
              std::format("{} name baseline-to-bar gap", tag));
}

inline void testMountedPlayerHudDisplacementAndAnchor() {
  Services::ClientDataService cd;

  IO::ClientItem citizen{};
  citizen.id = 128;
  citizen.category = IO::DatCategory::Outfit;
  citizen.pattern_z = 2;
  citizen.has_offset = true;
  citizen.offset_x = 8;
  citizen.offset_y = 8;
  cd.registerOutfitData(citizen);

  IO::ClientItem dragon{};
  dragon.id = 34;
  dragon.category = IO::DatCategory::Outfit;
  dragon.pattern_z = 1;
  dragon.has_offset = true;
  dragon.offset_x = 8;
  dragon.offset_y = 8;
  cd.registerOutfitData(dragon);

  IO::ClientItem widow_zero{};
  widow_zero.id = 368;
  widow_zero.category = IO::DatCategory::Outfit;
  widow_zero.has_offset = false;
  cd.registerOutfitData(widow_zero);

  IO::ClientItem bear_shifted{};
  bear_shifted.id = 370;
  bear_shifted.category = IO::DatCategory::Outfit;
  bear_shifted.has_offset = true;
  bear_shifted.offset_x = 8;
  bear_shifted.offset_y = 8;
  cd.registerOutfitData(bear_shifted);

  using Services::CreatureHud::resolvePlayerHudDisplacement;
  using Services::CreatureHud::SpriteDisplacement;

  Domain::Outfit unmounted{.lookType = 128, .lookMount = 0};
  require(resolvePlayerHudDisplacement(unmounted, &cd) ==
              SpriteDisplacement{8, 8},
          "Unmounted citizen displacement must be {8, 8}");

  Domain::Outfit mounted_zero{.lookType = 128, .lookMount = 368};
  require(resolvePlayerHudDisplacement(mounted_zero, &cd) ==
              SpriteDisplacement{8, 8},
          "Mounted citizen on zero-offset mount must keep rider {8, 8} offset");

  Domain::Outfit mounted_shifted{.lookType = 128, .lookMount = 370};
  require(resolvePlayerHudDisplacement(mounted_shifted, &cd) ==
              SpriteDisplacement{16, 16},
          "Mounted citizen on (8,8) mount must use combined {16, 16} offset");

  Domain::Outfit non_mountable{.lookType = 34, .lookMount = 370};
  require(resolvePlayerHudDisplacement(non_mountable, &cd) ==
              SpriteDisplacement{8, 8},
          "pattern_z <= 1 outfit must ignore lookMount in player HUD anchor");

  Domain::Outfit item_disguise{.lookType = 0, .lookItem = 2190, .lookMount = 370};
  require(resolvePlayerHudDisplacement(item_disguise, &cd) ==
              SpriteDisplacement{0, 0},
          "lookItem disguise must ignore lookMount and return {0, 0}");

  Domain::Outfit missing_outfit{.lookType = 9999, .lookMount = 370};
  require(resolvePlayerHudDisplacement(missing_outfit, &cd) ==
              SpriteDisplacement{0, 0},
          "Missing outfit_data must return {0, 0} matching placeholder draw");

  const Rendering::FramebufferCrop crop =
      Rendering::IngamePreviewRenderer::computeFramebufferCrop({15, 11}, 0.0f,
                                                               0.0f);
  Domain::PreviewPlayerState player;
  player.pos = {100, 100, 7};
  player.outfit = mounted_zero;
  float ax = 0.0f, ay = 0.0f;
  require(Rendering::IngamePreviewRenderer::computePlayerHudAnchor(
              player, player.pos, crop, 960.0f, 704.0f, &cd, ax, ay),
          "Mounted player anchor should be visible");
  requireNear(ax, 464.0f, "Mounted zero-offset mount anchor_x");
  requireNear(ay, 304.0f, "Mounted zero-offset mount anchor_y");

  player.outfit = mounted_shifted;
  require(Rendering::IngamePreviewRenderer::computePlayerHudAnchor(
              player, player.pos, crop, 960.0f, 704.0f, &cd, ax, ay),
          "Mounted (8,8) mount anchor should be visible");
  requireNear(ax, 448.0f, "Mounted (8,8) mount anchor_x");
  requireNear(ay, 288.0f, "Mounted (8,8) mount anchor_y");

  player.current_elevation = 12.0f;
  require(Rendering::IngamePreviewRenderer::computePlayerHudAnchor(
              player, player.pos, crop, 960.0f, 704.0f, &cd, ax, ay),
          "Elevated mounted player anchor should be visible");
  requireNear(ax, 424.0f, "Elevated mounted anchor_x");
  requireNear(ay, 264.0f, "Elevated mounted anchor_y");
}

inline void testIngamePreviewMapCreatureAndPlayerHudRender() {
  Services::ClientDataService cd;
  IO::ClientItem dragon_dat{};
  dragon_dat.id = 34;
  dragon_dat.category = IO::DatCategory::Outfit;
  dragon_dat.has_offset = true;
  dragon_dat.offset_x = 8;
  dragon_dat.offset_y = 8;
  cd.registerOutfitData(dragon_dat);

  IO::ClientItem npc_dat{};
  npc_dat.id = 135;
  npc_dat.category = IO::DatCategory::Outfit;
  npc_dat.has_offset = true;
  npc_dat.offset_x = 8;
  npc_dat.offset_y = 8;
  cd.registerOutfitData(npc_dat);

  IO::ClientItem citizen_dat{};
  citizen_dat.id = 128;
  citizen_dat.category = IO::DatCategory::Outfit;
  citizen_dat.pattern_z = 2;
  citizen_dat.has_offset = true;
  citizen_dat.offset_x = 8;
  citizen_dat.offset_y = 8;
  cd.registerOutfitData(citizen_dat);

  IO::ClientItem widow_dat{};
  widow_dat.id = 368;
  widow_dat.category = IO::DatCategory::Outfit;
  widow_dat.has_offset = false;
  cd.registerOutfitData(widow_dat);

  Domain::ItemType parcel_type{};
  parcel_type.server_id = 2595;
  parcel_type.flags = Domain::ItemFlag::HasElevation;
  parcel_type.elevation = 10;

  Domain::ChunkedMap map;
  {
    auto *t = map.getOrCreateTile(99, 100, 7);
    auto parcel = std::make_unique<Domain::Item>(2595);
    parcel->setType(&parcel_type);
    t->addStackedItem(std::move(parcel));
    auto dragon = std::make_unique<Domain::Creature>("Dragon", 90, 2, false);
    dragon->outfit.lookType = 34;
    t->setCreature(std::move(dragon));
  }
  {
    auto *t = map.getOrCreateTile(102, 100, 7);
    auto npc = std::make_unique<Domain::Creature>("Lizzie", 60, 2, true);
    npc->outfit.lookType = 135;
    t->setCreature(std::move(npc));
  }
  {
    // Upper floor creature must NOT render when preview camera is on z=7
    auto *t = map.getOrCreateTile(100, 100, 6);
    auto bat = std::make_unique<Domain::Creature>("UpperBat", 45, 2, false);
    bat->outfit.lookType = 34;
    t->setCreature(std::move(bat));
  }
  {
    // Far off-screen creature on same floor must be culled
    auto *t = map.getOrCreateTile(130, 100, 7);
    auto demon = std::make_unique<Domain::Creature>("FarDemon", 45, 2, false);
    demon->outfit.lookType = 34;
    t->setCreature(std::move(demon));
  }

  struct ImGuiGuard {
    ImGuiContext *ctx = nullptr;
    ~ImGuiGuard() {
      UI::Typography::setBoldFont(nullptr);
      if (ctx) {
        ImGui::DestroyContext(ctx);
      }
    }
  } guard{ImGui::CreateContext()};

  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(1280.0f, 900.0f);
  io.DeltaTime = 1.0f / 60.0f;
  ImFont *regular_font = io.Fonts->AddFontDefault();
  ImFont *bold_font = io.Fonts->AddFontDefault();
  io.FontDefault = regular_font;
  UI::Typography::setBoldFont(bold_font);
  unsigned char *pixels = nullptr;
  int tex_w = 0, tex_h = 0;
  io.Fonts->GetTexDataAsRGBA32(&pixels, &tex_w, &tex_h);

  ImGui::NewFrame();

  const Domain::Position cam_pos{101, 100, 7};
  const float walk_off_x = -12.0f;
  const float walk_off_y = 8.0f;
  const Rendering::FramebufferCrop crop =
      Rendering::IngamePreviewRenderer::computeFramebufferCrop(
          {15, 11}, walk_off_x, walk_off_y);
  const UI::IngamePreviewHud::ViewportRect vp{40.0f, 60.0f, 960.0f, 704.0f};
  const float scale = 2.0f;

  UI::IngamePreviewHud hud;
  ImDrawList dl(ImGui::GetDrawListSharedData());

  auto resetDrawList = [&]() {
    dl._ResetForNewFrame();
    dl.PushTexture(io.Fonts->TexRef);
    dl.PushClipRectFullScreen();
  };

  auto measureFont = [&](float &out_size, float &out_ascent) {
    UI::Typography::ScopedFont scoped(UI::Typography::Role::Small,
                                      UI::Typography::Weight::Bold);
    out_size = ImGui::GetFontSize();
    const ImFontBaked *baked = bold_font->GetFontBaked(out_size);
    out_ascent =
        baked ? scaleFontAscent(baked->Ascent, baked->Size, out_size) : 0.0f;
  };

  // 1. Default preview HUD render at 1x DPI: Dragon + Lizzie render, NO timers,
  //    UpperBat (z=6) and FarDemon (offscreen) suppressed, show_as_minimap ignored.
  ImGui::GetStyle().FontScaleDpi = 1.0f;
  resetDrawList();
  Services::ViewSettings settings{};
  settings.show_creatures = true;
  settings.show_creature_names = true;
  settings.show_creature_timers = true; // Must be suppressed in In-Game Preview
  settings.show_as_minimap = true;      // Must be isolated from In-Game Preview
  hud.renderMapCreatures(&dl, map, &cd, settings, cam_pos, crop, vp, nullptr);

  float font_size_1x = 0.0f, ascent_1x = 0.0f;
  measureFont(font_size_1x, ascent_1x);
  require(ascent_1x > 0.0f, "Preview bold font must have positive ascent");

  const float dragon_sx = 384.0f;
  const float dragon_sy = 364.0f;
  const NameBarLayout dragon_lay = computeCreatureNameBarLayout(
      dragon_sx, dragon_sy, scale, 8, 8, 10.0f, 10.0f, 1.0f);
  verifyNameBarEntry(dl, bold_font, font_size_1x, ascent_1x, 1.0f, dragon_lay,
                     "Dragon", "Preview-1x Dragon");

  const float lizzie_sx = 576.0f;
  const float lizzie_sy = 364.0f;
  const NameBarLayout lizzie_lay = computeCreatureNameBarLayout(
      lizzie_sx, lizzie_sy, scale, 8, 8, 0.0f, 0.0f, 1.0f);
  verifyNameBarEntry(dl, bold_font, font_size_1x, ascent_1x, 1.0f, lizzie_lay,
                     "Lizzie", "Preview-1x Lizzie");

  // Confirm NO spawn timer ("90s") rendered in Dragon's bottom-right tile area
  require(measureVertsInRect(dl, dragon_sx, dragon_sy + 16.0f,
                             dragon_sx + 64.0f, dragon_sy + 64.0f)
                  .count == 0u,
          "In-Game Preview must NOT render monster spawn timers");

  // Confirm UpperBat on z=6 produced no geometry at tile (100,100) screen area
  require(measureVertsInRect(dl, 430.0f, 310.0f, 495.0f, 360.0f).count == 0u,
          "Creature on z!=preview_floor must NOT render in In-Game Preview");

  // Confirm draw commands are clipped strictly to preview viewport rect
  bool found_preview_clip = false;
  for (int i = 0; i < dl.CmdBuffer.Size; ++i) {
    const ImDrawCmd &cmd = dl.CmdBuffer[i];
    if (cmd.ElemCount == 0) {
      continue;
    }
    requireNear(cmd.ClipRect.x, vp.min_x, "ClipRect.x");
    requireNear(cmd.ClipRect.y, vp.min_y, "ClipRect.y");
    requireNear(cmd.ClipRect.z, vp.min_x + vp.width, "ClipRect.z");
    requireNear(cmd.ClipRect.w, vp.min_y + vp.height, "ClipRect.w");
    found_preview_clip = true;
  }
  require(found_preview_clip, "Expected clipped preview creature draw commands");

  // 2. Visibility gating: show_creature_names=false hides map creature HUD
  resetDrawList();
  settings.show_creatures = true;
  settings.show_creature_names = false;
  settings.show_creature_timers = true;
  hud.renderMapCreatures(&dl, map, &cd, settings, cam_pos, crop, vp, nullptr);
  require(dl.VtxBuffer.Size == 0,
          "show_creature_names=false must hide In-Game Preview creature HUD");

  // 3. Visibility gating: show_creatures=false hides map creature HUD
  resetDrawList();
  settings.show_creatures = false;
  settings.show_creature_names = true;
  settings.show_creature_timers = true;
  hud.renderMapCreatures(&dl, map, &cd, settings, cam_pos, crop, vp, nullptr);
  require(dl.VtxBuffer.Size == 0,
          "show_creatures=false must hide In-Game Preview creature HUD");

  // 4. HiDPI 2x scaling check inside In-Game Preview
  ImGui::GetStyle().FontScaleDpi = 2.0f;
  resetDrawList();
  settings.show_creatures = true;
  settings.show_creature_names = true;
  hud.renderMapCreatures(&dl, map, &cd, settings, cam_pos, crop, vp, nullptr);
  float font_size_2x = 0.0f, ascent_2x = 0.0f;
  measureFont(font_size_2x, ascent_2x);
  const NameBarLayout dragon_lay_2x = computeCreatureNameBarLayout(
      dragon_sx, dragon_sy, scale, 8, 8, 10.0f, 10.0f, 2.0f);
  verifyNameBarEntry(dl, bold_font, font_size_2x, ascent_2x, 2.0f,
                     dragon_lay_2x, "Dragon", "Preview-2x Dragon");
  ImGui::GetStyle().FontScaleDpi = 1.0f;

  // 5. Mounted local player HUD render emits HP, Mana, and bold "Explorer"
  resetDrawList();
  Domain::PreviewPlayerState player;
  player.pos = cam_pos;
  player.walk_offset_x = walk_off_x;
  player.walk_offset_y = walk_off_y;
  player.nickname = "Explorer";
  player.outfit.lookType = 128;
  player.outfit.lookMount = 368;
  player.show_nameplate = true;
  player.show_bars = true;
  hud.renderLocalPlayer(&dl, player, map, &cd, crop, vp, nullptr);

  const ImU32 col_green = IM_COL32(kGreen.r, kGreen.g, kGreen.b, kGreen.a);
  const ImU32 col_mana = IM_COL32(0, 96, 255, 255);
  // Walk offset cancels against crop.src_x/y so mounted Explorer stays locked
  // at cx = 40 + 464 = 504, head_anchor_y = 60 + 304 = 364:
  //   bar_x = 489 (fill 490..519), hp_y = 353 (fill 354..356), mp_y = 358 (fill 359..361).
  const VertBox hp_fill = measureVertsByKind(
      dl, 488.0f, 352.0f, 521.0f, 357.5f, col_green, VertKind::SolidRect);
  const VertBox mana_fill = measureVertsByKind(
      dl, vp.min_x, vp.min_y, vp.min_x + vp.width, vp.min_y + vp.height,
      col_mana, VertKind::SolidRect);
  const VertBox name_fg = measureVertsByKind(
      dl, 450.0f, 320.0f, 560.0f, 360.0f, col_green, VertKind::GlyphText);
  requireBoxNear(hp_fill, {490.0f, 354.0f, 519.0f, 356.0f, 4},
                 "Mounted Explorer HP fill");
  requireBoxNear(mana_fill, {490.0f, 359.0f, 519.0f, 361.0f, 4},
                 "Mounted Explorer Mana fill");
  require(name_fg.count > 0u,
          "Mounted Explorer nameplate must render above HP/Mana bars");

  ImGui::Render();
}

} // namespace IngamePreviewHudTests
