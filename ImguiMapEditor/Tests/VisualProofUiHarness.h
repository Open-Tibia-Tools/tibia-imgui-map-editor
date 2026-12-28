#pragma once

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <imgui_internal.h>
#include <stb_image_write.h>
#include <IconsFontAwesome6.h>

#include "Application/EditorSession.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/BrushSystem.h"
#include "Core/Config.h"
#include "Core/INotificationSink.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/MapInstance.h"
#include "Domain/SelectionSettings.h"
#include "IO/Otbm/OtbmReader.h"
#include "Presentation/MainWindow.h"
#include "Presentation/MenuBar.h"
#include "Presentation/Overlays/OverlayManager.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/HotkeyRegistry.h"
#include "Services/StoragePaths.h"
#include "Services/TechnicalItemRegistry.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "UI/Core/ImGuiContextData.h"
#include "UI/Core/SlotChrome.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Map/MapPanel.h"
#include "UI/Panels/BrushSettingsPanel.h"
#include "UI/Ribbon/Panels/BrushesPanel.h"
#include "UI/Ribbon/Panels/EditPanel.h"
#include "UI/Ribbon/Panels/FilePanel.h"
#include "UI/Ribbon/Panels/PalettesPanel.h"
#include "UI/Ribbon/Panels/SelectionPanel.h"
#include "UI/Ribbon/Panels/ThemePanel.h"
#include "UI/Ribbon/Panels/ViewPanel.h"
#include "UI/Ribbon/RibbonController.h"
#include "UI/Utils/IconTextureCache.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "UI/Windows/MinimapWindow.h"
#include "UI/Windows/PaletteWindowManager.h"
#include "Utils/PathUtf8.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dxgi1_4.h>
#include <windows.h>
#endif

namespace VisualProof {

namespace fs = std::filesystem;
using namespace MapEditor;

constexpr int kCaptureWidth = 1920;
constexpr int kCaptureHeight = 1080;

inline fs::path findDataRoot() {
  std::error_code ec;
  const auto bundled = Services::StoragePaths::getBundledDataDir();
  if (fs::is_directory(bundled / "1098", ec)) return bundled;
  const auto exe = Services::StoragePaths::getExecutableDir();
  const auto cwd = fs::current_path(ec);
  for (const auto &cand : {cwd / "data", exe / ".." / ".." / "data",
                           exe / ".." / "data", cwd / ".." / "data"}) {
    ec.clear();
    if (fs::is_directory(cand / "1098", ec)) return cand.lexically_normal();
  }
  return bundled;
}

inline fs::path findAssetsPngDir() {
  std::error_code ec;
  const auto exe = Services::StoragePaths::getExecutableDir();
  const auto cwd = fs::current_path(ec);
  for (const auto &cand : {cwd / "assets" / "png",
                           exe / "assets" / "png",
                           exe / ".." / "assets" / "png",
                           exe / ".." / ".." / "assets" / "png"}) {
    ec.clear();
    if (fs::is_directory(cand, ec)) return cand.lexically_normal();
  }
  return fs::path("assets/png");
}

inline fs::path findFontFile(const char *name) {
  std::error_code ec;
  const auto exe = Services::StoragePaths::getExecutableDir();
  const auto cwd = fs::current_path(ec);
  const auto data_root = findDataRoot();
  for (const auto &cand : {data_root / "fonts" / name,
                           cwd / "data" / "fonts" / name,
                           cwd / "ImguiMapEditor" / "ext" / "fontawesome6" / name,
                           exe / ".." / ".." / "ImguiMapEditor" / "ext" / "fontawesome6" / name}) {
    ec.clear();
    if (fs::is_regular_file(cand, ec)) return cand.lexically_normal();
  }
#ifdef _WIN32
  const fs::path win_font = fs::path("C:/Windows/Fonts") / name;
  ec.clear();
  if (fs::is_regular_file(win_font, ec)) return win_font;
#endif
  return {};
}

inline std::string queryDxgiAdapterName(const char *gl_renderer) {
#ifdef _WIN32
  auto wideToUtf8 = [](const wchar_t *wstr) -> std::string {
    if (!wstr || !wstr[0]) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), needed, nullptr, nullptr);
    return out;
  };
  auto lower = [](std::string s) {
    for (char &c : s) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
  };
  IDXGIFactory4 *factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) return {};
  const std::string gl_low = gl_renderer ? lower(gl_renderer) : std::string{};
  IDXGIAdapter3 *best = nullptr;
  SIZE_T best_vram = 0;
  std::string best_name;
  bool found_match = false;
  IDXGIAdapter1 *raw = nullptr;
  for (UINT i = 0; factory->EnumAdapters1(i, &raw) != DXGI_ERROR_NOT_FOUND; ++i) {
    DXGI_ADAPTER_DESC1 desc{};
    if (SUCCEEDED(raw->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
      IDXGIAdapter3 *a3 = nullptr;
      if (SUCCEEDED(raw->QueryInterface(IID_PPV_ARGS(&a3))) && a3) {
        const std::string name = wideToUtf8(desc.Description);
        const std::string name_low = lower(name);
        const bool match = !gl_low.empty() &&
                           (gl_low.find(name_low) != std::string::npos ||
                            (name_low.find("9070") != std::string::npos &&
                             gl_low.find("9070") != std::string::npos));
        if (!best || (match && !found_match) ||
            (match == found_match && desc.DedicatedVideoMemory > best_vram)) {
          if (best) best->Release();
          best = a3;
          best_vram = desc.DedicatedVideoMemory;
          best_name = name;
          found_match = match;
        } else {
          a3->Release();
        }
      }
    }
    raw->Release();
    raw = nullptr;
  }
  if (best) {
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    (void)best->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
    best->Release();
  }
  factory->Release();
  return best_name;
#else
  (void)gl_renderer;
  return {};
#endif
}

struct GlOffscreenContext {
  GLFWwindow *window = nullptr;
  std::string gl_vendor;
  std::string gl_renderer;
  std::string gl_version;
  std::string dxgi_adapter;

  GlOffscreenContext() {
    if (!glfwInit()) throw std::runtime_error("glfwInit failed");
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_SRGB_CAPABLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 5);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    window = glfwCreateWindow(kCaptureWidth, kCaptureHeight, "VisualProofCapture", nullptr, nullptr);
    if (!window) {
      glfwTerminate();
      throw std::runtime_error("glfwCreateWindow (GL 4.5) failed");
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(0);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(window);
      glfwTerminate();
      throw std::runtime_error("gladLoadGLLoader failed");
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (const auto *v = reinterpret_cast<const char *>(glGetString(GL_VENDOR))) gl_vendor = v;
    if (const auto *r = reinterpret_cast<const char *>(glGetString(GL_RENDERER))) gl_renderer = r;
    if (const auto *ver = reinterpret_cast<const char *>(glGetString(GL_VERSION))) gl_version = ver;
    dxgi_adapter = queryDxgiAdapterName(gl_renderer.c_str());
  }
  ~GlOffscreenContext() {
    if (window) glfwDestroyWindow(window);
    glfwTerminate();
  }
  GlOffscreenContext(const GlOffscreenContext &) = delete;
  GlOffscreenContext &operator=(const GlOffscreenContext &) = delete;
};

struct OffscreenRgbaFbo {
  GLuint fbo = 0;
  GLuint tex = 0;
  int width = 0;
  int height = 0;

  OffscreenRgbaFbo(int w, int h) : width(w), height(h) {
    glGenFramebuffers(1, &fbo);
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      throw std::runtime_error("OffscreenRgbaFbo incomplete");
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
  }
  ~OffscreenRgbaFbo() {
    if (tex) glDeleteTextures(1, &tex);
    if (fbo) glDeleteFramebuffers(1, &fbo);
  }
  OffscreenRgbaFbo(const OffscreenRgbaFbo &) = delete;
  OffscreenRgbaFbo &operator=(const OffscreenRgbaFbo &) = delete;

  void bindAndClear(float r = 0.0f, float g = 0.0f, float b = 0.0f, float a = 1.0f) const {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, width, height);
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
  }

  std::vector<uint8_t> readBottomUp() const {
    std::vector<uint8_t> rgba(static_cast<size_t>(width) * height * 4u);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    return rgba;
  }
};

inline std::vector<uint8_t> readTextureTopDown(uint32_t tex_id, int w, int h) {
  std::vector<uint8_t> raw(static_cast<size_t>(w) * h * 4u);
  GLuint fbo = 0;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_id, 0);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, raw.data());
  glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
  glDeleteFramebuffers(1, &fbo);

  std::vector<uint8_t> flipped(raw.size());
  const size_t row_bytes = static_cast<size_t>(w) * 4u;
  for (int y = 0; y < h; ++y) {
    const uint8_t *src = raw.data() + static_cast<size_t>(h - 1 - y) * row_bytes;
    uint8_t *dst = flipped.data() + static_cast<size_t>(y) * row_bytes;
    std::copy_n(src, row_bytes, dst);
  }
  return flipped;
}

inline std::vector<uint8_t> flipBottomUpToTopDown(const std::vector<uint8_t> &raw, int w, int h) {
  std::vector<uint8_t> flipped(raw.size());
  const size_t row_bytes = static_cast<size_t>(w) * 4u;
  for (int y = 0; y < h; ++y) {
    const uint8_t *src = raw.data() + static_cast<size_t>(h - 1 - y) * row_bytes;
    uint8_t *dst = flipped.data() + static_cast<size_t>(y) * row_bytes;
    std::copy_n(src, row_bytes, dst);
  }
  return flipped;
}

inline void saveTopDownPng(const fs::path &path, const std::vector<uint8_t> &top_down_rgba, int w, int h) {
  const std::string utf8 = Utils::fromUtf8Path(path);
  if (!stbi_write_png(utf8.c_str(), w, h, 4, top_down_rgba.data(), w * 4)) {
    throw std::runtime_error("stbi_write_png failed: " + utf8);
  }
}

inline std::pair<size_t, int> compareRgbaPixels(const std::vector<uint8_t> &a,
                                                const std::vector<uint8_t> &b) {
  size_t diff = 0;
  int max_delta = 0;
  const size_t n = std::min(a.size(), b.size()) / 4u;
  for (size_t i = 0; i < n; ++i) {
    const int md = std::max({std::abs(int(a[i * 4 + 0]) - int(b[i * 4 + 0])),
                             std::abs(int(a[i * 4 + 1]) - int(b[i * 4 + 1])),
                             std::abs(int(a[i * 4 + 2]) - int(b[i * 4 + 2])),
                             std::abs(int(a[i * 4 + 3]) - int(b[i * 4 + 3]))});
    if (md > 0) {
      ++diff;
      max_delta = std::max(max_delta, md);
    }
  }
  return {diff, max_delta};
}

struct ScopedImGuiGlfw {
  UI::ImGuiContextData ctx_data{};
  ImGuiStyle base_style{};

  explicit ScopedImGuiGlfw(GLFWwindow *win) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    (void)UI::attachImGuiContextData(&ctx_data);
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigDpiScaleFonts = false;
    io.ConfigDpiScaleViewports = false;

    ImGui_ImplGlfw_InitForOpenGL(win, false);
    ImGui_ImplOpenGL3_Init("#version 450");

    constexpr float kBase = UI::Typography::DEFAULT_BASE_SIZE;
    UI::Typography::setBaseSize(kBase);
    const fs::path verdana = findFontFile("verdana.ttf");
    ImFont *primary = nullptr;
    if (!verdana.empty()) {
      ImFontConfig cfg{};
      cfg.SizePixels = kBase;
      primary = io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(verdana).c_str(), kBase, &cfg);
    }
    if (!primary) {
      ImFontConfig cfg{};
      cfg.SizePixels = kBase;
      primary = io.Fonts->AddFontDefaultVector(&cfg);
    }
    io.FontDefault = primary;

    const fs::path fa = findFontFile("fa-solid-900.ttf");
    if (!fa.empty()) {
      ImFontConfig icfg{};
      icfg.MergeMode = true;
      icfg.PixelSnapH = true;
      icfg.SizePixels = kBase;
      icfg.GlyphMinAdvanceX = kBase;
      static const ImWchar icon_ranges[] = {0xe005, 0xf8ff, 0};
      static const ImWchar icon_excl[] = {0x0001, 0xe004, 0xf900, 0xffff, 0};
      icfg.GlyphExcludeRanges = icon_excl;
      (void)io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(fa).c_str(), kBase, &icfg, icon_ranges);
    }

    const fs::path verdanab = findFontFile("verdanab.ttf");
    if (!verdanab.empty()) {
      ImFontConfig bcfg{};
      bcfg.SizePixels = kBase;
      bcfg.PixelSnapH = true;
      bcfg.OversampleH = 1;
      bcfg.OversampleV = 1;
      bcfg.ExtraSizeScale = 13.5f / 13.0f;
      bcfg.RasterizerMultiply = 1.40f;
      UI::Typography::setBoldFont(
          io.Fonts->AddFontFromFileTTF(Utils::fromUtf8Path(verdanab).c_str(), kBase, &bcfg));
    }

    ApplyTheme(ThemeType::DocumentDark);
    base_style = ImGui::GetStyle();
    base_style._MainScale = 1.0f;
  }

  ~ScopedImGuiGlfw() {
    UI::Typography::setBoldFont(nullptr);
    (void)UI::detachImGuiContextData(&ctx_data);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
  }

  void applyDpiScale(float scale) const {
    ImGuiStyle &style = ImGui::GetStyle();
    style = base_style;
    if (std::abs(scale - 1.0f) > 1e-3f) {
      style.ScaleAllSizes(scale);
    }
    style.FontScaleDpi = scale;
    style.FontSizeBase = UI::Typography::DEFAULT_BASE_SIZE;
    style._NextFrameFontSizeBase = UI::Typography::DEFAULT_BASE_SIZE;
  }

  void beginFrame() const {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    ImGui::NewFrame();
  }

  std::vector<uint8_t> endAndReadTopDown(const OffscreenRgbaFbo &fbo) const {
    ImGui::Render();
    fbo.bindAndClear(0.08f, 0.08f, 0.09f, 1.0f);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glFinish();
    return flipBottomUpToTopDown(fbo.readBottomUp(), kCaptureWidth, kCaptureHeight);
  }
};

inline void captureFullUiAtDpiScales(GLFWwindow *win, const fs::path &data_1098_dir,
                                     const fs::path &out_dir, const fs::path &shader_dir) {
  const fs::path otbm_path = data_1098_dir / "thais.otbm";
  const fs::path bundled_root = findDataRoot();
  const fs::path ver_data = bundled_root / "1098";

  Domain::ClientVersion cv;
  cv.setVersion(1098);
  cv.setDatFormat(Domain::DatFormat::Format1057);
  cv.setOtbVersion(57);
  cv.setOtbMajor(3);
  cv.setClientPath(data_1098_dir);
  cv.setDataDirectory("1098");
  cv.setExtended(true);
  cv.setFrameDurations(true);
  cv.setFrameGroups(true);
  cv.setTransparent(false);

  Services::ClientDataService client_data;
  auto cd_res = client_data.load(data_1098_dir, data_1098_dir / "items.otb", cv,
                                 Domain::ItemDataSource::OTB, nullptr, true);
  if (!cd_res.success) throw std::runtime_error("1098 client load failed: " + cd_res.error);

  Brushes::BrushSystem brush_system;
  auto &brush_reg = brush_system.getRegistry();
  brush_reg.setClientDataService(&client_data);
  Services::TilesetService tileset_svc(brush_reg);
  tileset_svc.setClientDataService(&client_data);
  if (fs::is_directory(ver_data)) {
    (void)tileset_svc.loadMaterials(ver_data, [&](const IO::MaterialsLoadReport &rep) {
      if (!rep.loaded_items && fs::exists(ver_data / "items.xml")) {
        (void)client_data.loadItemData(ver_data / "items.xml");
      }
    });
    if (client_data.getCreatures().empty() && fs::exists(ver_data / "creatures.xml")) {
      (void)client_data.loadCreatureData(ver_data / "creatures.xml");
    }
  }
  for (const auto &c : client_data.getCreatures()) {
    if (c) (void)brush_reg.upsertCreatureBrush(c->name, c->outfit, c->is_npc);
  }
  (void)tileset_svc.resolveAllPlaceholders();

  Services::SpriteManager sprite_mgr(client_data.getSpriteSource(), false);
  sprite_mgr.initializeAsync(Config::Performance::SPRITE_LOADER_THREADS);
  (void)sprite_mgr.getAtlasManager().getWhitePixel();
  (void)sprite_mgr.getInvalidItemPlaceholder();
  sprite_mgr.syncLUTWithAtlas();

  auto otbm_res = IO::OtbmReader::read(otbm_path, &client_data.getItemDefinitionStore());
  if (!otbm_res.success || !otbm_res.map) {
    throw std::runtime_error("thais.otbm load failed: " + otbm_res.error);
  }
  Domain::Position center(1000, 1000, 7);
  size_t best_score = 0;
  otbm_res.map->forEachChunk([&](const Domain::Chunk *c, int16_t z) {
    if (z != 7 || !c) return;
    size_t score = 0;
    int32_t sum_x = 0, sum_y = 0, cnt = 0;
    c->forEachTile([&](const Domain::Tile *t) {
      if (t && (t->hasGround() || !t->getItems().empty())) {
        score += 1u + t->getItems().size();
        sum_x += t->getPosition().x;
        sum_y += t->getPosition().y;
        ++cnt;
      }
    });
    if (score > best_score && cnt > 0) {
      best_score = score;
      center = Domain::Position(sum_x / cnt, sum_y / cnt, 7);
    }
  });
  if (best_score == 0 && !otbm_res.map->getTowns().empty()) {
    center = otbm_res.map->getTowns().front().temple_position;
  }

  ScopedImGuiGlfw imgui(win);
  Services::ViewSettings vs;
  vs.show_minimap_window = true;
  vs.show_brush_settings = true;
  vs.show_all_floors = true;
  vs.show_grid = true;
  vs.zoom = 1.0f;
  vs.current_floor = center.z;
  Domain::SelectionSettings sel_settings;
  Services::AppSettings app_settings;
  Services::HotkeyRegistry hotkey_reg;
  Services::TechnicalItemRegistry tech_items;
  Rendering::RenderingManager rend_mgr;
  rend_mgr.setShaderDirectory(shader_dir);
  rend_mgr.setTechnicalItemRegistry(&tech_items);
  auto map_renderer = rend_mgr.createRenderer(&client_data, &sprite_mgr);
  map_renderer->setViewSettings(&vs);
  rend_mgr.setRenderer(std::move(map_renderer), &sprite_mgr);

  AppLogic::MapTabManager tab_mgr;
  Core::NullNotificationSink null_sink;

  tab_mgr.setClientData(&client_data);
  tab_mgr.setRenderingManager(&rend_mgr);
  const int tab_idx = tab_mgr.openMap(std::move(otbm_res.map), otbm_path);
  auto *session = tab_mgr.getSession(tab_idx);

  auto overlay_mgr = std::make_unique<Presentation::OverlayManager>();
  overlay_mgr->setShaderDirectory(shader_dir);
  UI::MapPanel map_panel(std::move(overlay_mgr));
  map_panel.setViewSettings(vs);
  map_panel.setSelectionSettings(&sel_settings);
  map_panel.setHighlightSettings(&app_settings.highlight);
  map_panel.setBrushController(&brush_system.getController());
  map_panel.setTechnicalItemRegistry(&tech_items);
  map_panel.setEditorSession(session);
  map_panel.setCameraCenter(center);

  UI::MinimapWindow minimap;
  minimap.setShaderDirectory(shader_dir);
  minimap.setViewSettings(&vs);
  minimap.setMap(session->getMap(), &client_data);
  minimap.setNotificationSink(&null_sink);

  UI::IngameBoxWindow ingame_box;
  UI::IconTextureCache icon_cache;
  icon_cache.loadAll(Utils::fromUtf8Path(findAssetsPngDir()));
  UI::Panels::BrushSettingsPanel brush_panel(&brush_system.getSettingsService(),
                                             &brush_system.getController(),
                                             &brush_reg, &icon_cache);

  UI::PaletteWindowManager palette_mgr;
  palette_mgr.initialize(&client_data, &sprite_mgr, &brush_system.getController(),
                         tileset_svc.getTilesetRegistry(),
                         tileset_svc.getPaletteRegistry(), &app_settings, &brush_reg);
  palette_mgr.setMapSession(session->getMap(), &session->getHistoryManager());
  palette_mgr.showOrFocusPalette("Terrain");

  Presentation::MenuBar menu_bar(vs, sel_settings, &map_panel, &tab_mgr);
  menu_bar.setAppSettings(&app_settings);
  menu_bar.setBrushSettingsService(&brush_system.getSettingsService());
  menu_bar.setHotkeyRegistry(&hotkey_reg);
  menu_bar.setPaletteDependencies(&palette_mgr, &tileset_svc.getPaletteRegistry());
  if (const auto mb_toml = Services::StoragePaths::findBundledMenuBarToml(); !mb_toml.empty()) {
    (void)menu_bar.loadBundledMenuBar();
  }

  UI::Ribbon::RibbonController ribbon;
  ribbon.AddPanel(std::make_unique<UI::Ribbon::FilePanel>());
  ribbon.AddPanel(std::make_unique<UI::Ribbon::EditPanel>(&tab_mgr));
  ribbon.AddPanel(std::make_unique<UI::Ribbon::ViewPanel>(vs, &map_panel, &sel_settings));
  ribbon.AddPanel(std::make_unique<UI::Ribbon::ThemePanel>());
  ribbon.AddPanel(std::make_unique<UI::Ribbon::SelectionPanel>(sel_settings, &tab_mgr, &vs));
  ribbon.AddPanel(std::make_unique<UI::Ribbon::BrushesPanel>(&brush_system.getController(), &palette_mgr, &hotkey_reg));
  ribbon.AddPanel(std::make_unique<UI::Ribbon::PalettesPanel>(&palette_mgr, tileset_svc.getPaletteRegistry(), &app_settings));

  Presentation::MainWindow main_win(vs, map_panel, ingame_box, menu_bar, &tab_mgr);
  main_win.setBrushController(&brush_system.getController());
  main_win.setSelectionSettings(&sel_settings);
  main_win.setTechnicalItemRegistry(&tech_items);
  main_win.setBrushRegistry(&brush_reg);

  const Rendering::AnimationTicks ticks = Rendering::AnimationTicks::calculate(5000, 5000);
  OffscreenRgbaFbo fbo(kCaptureWidth, kCaptureHeight);
  bool dock_built = false;

  auto renderOneUiFrame = [&]() {
    imgui.beginFrame();
    UI::setActiveSlotStyle(app_settings.slotStyle);
    (void)main_win.renderEditor(session->getMap(), &rend_mgr, &ticks);
    if (!dock_built) {
      dock_built = true;
      ImGuiContext &g = *GImGui;
      ImGuiID dock_id = 0;
      for (int n = 0; n < g.DockContext.Nodes.Data.Size; ++n) {
        auto *node = static_cast<ImGuiDockNode *>(g.DockContext.Nodes.Data[n].val_p);
        if (node && node->IsDockSpace() && node->HostWindow) { dock_id = node->ID; break; }
      }
      if (dock_id != 0) {
        ImGuiID top_id = 0, body_id = 0, left_id = 0, mid_id = 0, right_id = 0, rtop_id = 0, rbot_id = 0;
        ImGui::DockBuilderRemoveNode(dock_id);
        ImGui::DockBuilderAddNode(dock_id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dock_id, ImVec2(static_cast<float>(kCaptureWidth), static_cast<float>(kCaptureHeight)));
        ImGui::DockBuilderSplitNode(dock_id, ImGuiDir_Up, 0.09f, &top_id, &body_id);
        ImGui::DockBuilderSplitNode(body_id, ImGuiDir_Left, 0.17f, &left_id, &mid_id);
        ImGui::DockBuilderSplitNode(mid_id, ImGuiDir_Right, 0.22f, &right_id, &mid_id);
        ImGui::DockBuilderSplitNode(right_id, ImGuiDir_Up, 0.45f, &rtop_id, &rbot_id);
        ImGui::DockBuilderDockWindow("File###RibbonFile", top_id);
        ImGui::DockBuilderDockWindow("Edit###RibbonEdit", top_id);
        ImGui::DockBuilderDockWindow("View###RibbonView", top_id);
        ImGui::DockBuilderDockWindow("Theme###RibbonTheme", top_id);
        ImGui::DockBuilderDockWindow("Selection###RibbonSelection", top_id);
        ImGui::DockBuilderDockWindow("Brushes###RibbonBrushes", top_id);
        ImGui::DockBuilderDockWindow("Palettes", top_id);
        ImGui::DockBuilderDockWindow("###PaletteWindow_1", left_id);
        ImGui::DockBuilderDockWindow(ICON_FA_MAP " Minimap###MinimapWindow", rtop_id);
        ImGui::DockBuilderDockWindow("Brush settings###BrushSettings", rbot_id);
        const std::string map_win_id =
            session->getDisplayName() + "###MapSession" + std::to_string(session->getID());
        ImGui::DockBuilderDockWindow(map_win_id.c_str(), mid_id);
        ImGui::DockBuilderFinish(dock_id);
      }
    }
    ribbon.Render();
    const auto cam_p = map_panel.getCameraPosition();
    const auto vp_s = map_panel.getViewportSize();
    minimap.syncWithCamera(cam_p.x, cam_p.y, map_panel.getCurrentFloor(),
                           vp_s.x / 32.0f, vp_s.y / 32.0f);
    minimap.render(&vs.show_minimap_window);
    palette_mgr.renderAllWindows();
    brush_panel.render(&vs.show_brush_settings);
    return imgui.endAndReadTopDown(fbo);
  };

  struct DpiTarget { float scale; const char *filename; };
  const DpiTarget targets[] = {{1.0f, "08a_ui_100.png"},
                               {1.5f, "08b_ui_150.png"},
                               {2.0f, "08c_ui_200.png"}};
  for (const auto &t : targets) {
    imgui.applyDpiScale(t.scale);
    std::vector<uint8_t> rgba;
    for (int f = 0; f < 8; ++f) {
      rgba = renderOneUiFrame();
      for (int d = 0; d < 40; ++d) {
        const size_t up = sprite_mgr.processAsyncLoads();
        if (sprite_mgr.getPendingLoadCount() == 0 && up == 0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
    rgba = renderOneUiFrame();
    saveTopDownPng(out_dir / t.filename, rgba, kCaptureWidth, kCaptureHeight);
    std::cout << "[CAPTURED] " << t.filename << " (DPI=" << t.scale << "x)\n";
  }

  map_panel.setEditorSession(nullptr);
  palette_mgr.unbindSession();
  minimap.releaseGpuResources();
  (void)tab_mgr.extractAllSessions();
  rend_mgr.release();
}

} // namespace VisualProof
