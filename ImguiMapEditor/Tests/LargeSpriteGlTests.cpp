#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/Readers/DatReaderBase.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/PixelBufferObject.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Overlays/OverlaySpriteCache.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Resources/TextureAtlas.h"
#include "Rendering/Sprites/CreatureSpriteService.h"
#include "Rendering/Sprites/ItemCompositor.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

void requireNear(float actual, float expected, const std::string &msg) {
  if (std::fabs(actual - expected) > 1e-6f) {
    throw std::runtime_error(msg + " (actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected) + ")");
  }
}

struct GlContextGuard {
  GLFWwindow *window = nullptr;
  GlContextGuard() {
    if (!glfwInit()) {
      throw std::runtime_error("Failed to initialize GLFW");
    }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    window = glfwCreateWindow(128, 128, "LargeSpriteGlTests", nullptr, nullptr);
    if (!window) {
      glfwTerminate();
      throw std::runtime_error("Failed to create headless GLFW window");
    }
    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
      glfwDestroyWindow(window);
      glfwTerminate();
      throw std::runtime_error("Failed to initialize GLAD");
    }
  }
  ~GlContextGuard() {
    if (window) {
      glfwDestroyWindow(window);
    }
    glfwTerminate();
  }
};

class SyntheticSpriteSource final : public IO::ISpriteSource {
public:
  void registerSprite(uint32_t id, uint16_t w, uint16_t h, uint8_t r, uint8_t g,
                      uint8_t b) {
    entries_[id] = Entry{w, h, r, g, b};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0xCAFEBABEu; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end())
      return {32, 32};
    return {it->second.w, it->second.h};
  }
  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end())
      return std::nullopt;
    IO::DecodedSprite spr;
    spr.width = it->second.w;
    spr.height = it->second.h;
    spr.rgba_data.resize(static_cast<size_t>(spr.width) * spr.height * 4u);
    for (size_t i = 0; i < static_cast<size_t>(spr.width) * spr.height; ++i) {
      spr.rgba_data[i * 4 + 0] = it->second.r;
      spr.rgba_data[i * 4 + 1] = it->second.g;
      spr.rgba_data[i * 4 + 2] = it->second.b;
      spr.rgba_data[i * 4 + 3] = 255;
    }
    return spr;
  }

private:
  struct Entry {
    uint16_t w = 32;
    uint16_t h = 32;
    uint8_t r = 0, g = 0, b = 0;
  };
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

void testShadersAndBatchPipeline(const fs::path &shader_dir) {
  auto tile_shader = Rendering::ShaderLoader::loadFromFiles(
      shader_dir / "tile_batch.vert", shader_dir / "tile_batch.frag");
  require(tile_shader && tile_shader->isValid(),
          "tile_batch shader compilation/link failed");

  auto sprite_shader = Rendering::ShaderLoader::loadFromFiles(
      shader_dir / "sprite_batch.vert", shader_dir / "sprite_batch.frag");
  require(sprite_shader && sprite_shader->isValid(),
          "sprite_batch shader compilation/link failed");

  Rendering::SpriteBatch batch(shader_dir);
  require(batch.initialize(), "SpriteBatch::initialize failed");
  require(glGetError() == GL_NO_ERROR, "GL error after shader & batch init");
}

void checkNoGlError(const char *step) {
  GLenum err = glGetError();
  if (err != GL_NO_ERROR) {
    throw std::runtime_error(std::string("GL error at ") + step + ": " +
                             std::to_string(err));
  }
}

void testPboAtlasUnInsetUvsAndPreallocation(const fs::path &shader_dir) {
  Rendering::AtlasManager atlas;
  Rendering::PixelBufferObject pbo;
  require(pbo.initialize(), "PBO initialize failed");
  checkNoGlError("pbo.initialize");

  std::vector<uint8_t> px32(32 * 32 * 4, 200);
  std::vector<uint8_t> px64x32(64 * 32 * 4, 210);
  std::vector<uint8_t> px32x64(32 * 64 * 4, 220);
  std::vector<uint8_t> px64(64 * 64 * 4, 230);

  require(pbo.stageSprite(10, px32.data(), 32, 32), "stage 32x32 failed");
  require(pbo.stageSprite(11, px64x32.data(), 64, 32), "stage 64x32 failed");
  require(pbo.stageSprite(12, px32x64.data(), 32, 64), "stage 32x64 failed");
  require(pbo.stageSprite(13, px64.data(), 64, 64), "stage 64x64 failed");
  checkNoGlError("pbo.stageSprite");
  require(pbo.uploadToAtlas(atlas) == 4, "Expected 4 PBO uploads");
  checkNoGlError("pbo.uploadToAtlas");

  // 32 GPU layers pre-allocated; 1 Uniform1x1 + 1 MultiCellShelf active; 0 reallocations
  require(atlas.getAllocatedLayerCount() == 32,
          "Expected 32 pre-allocated GPU layers, got " +
              std::to_string(atlas.getAllocatedLayerCount()));
  require(atlas.getLayerCount() == 2,
          "Expected 2 active layers (Uniform1x1 + MultiCellShelf), got " +
              std::to_string(atlas.getLayerCount()));
  require(atlas.getAtlasVersion() == 0,
          "Atlas version must remain 0 without premature reallocation");

  constexpr float inv_atlas = 1.0f / static_cast<float>(Rendering::TextureAtlas::ATLAS_SIZE);
  struct ExpectedDims {
    uint32_t id;
    int32_t w;
    int32_t h;
    int32_t sw;
    int32_t sh;
  };
  const std::array<ExpectedDims, 4> expected{{
      {10, 32, 32, 1, 1},
      {11, 64, 32, 2, 1},
      {12, 32, 64, 1, 2},
      {13, 64, 64, 2, 2},
  }};
  for (const auto &e : expected) {
    const auto *reg = atlas.getRegion(e.id);
    require(reg != nullptr, "Missing AtlasRegion for sprite " + std::to_string(e.id));
    require(reg->pixel_width == e.w && reg->pixel_height == e.h,
            "AtlasRegion pixel dimensions mismatch");
    require(reg->slot_width == e.sw && reg->slot_height == e.sh,
            "AtlasRegion slot dimensions mismatch");
    requireNear(reg->u_min, static_cast<float>(reg->pixel_x) * inv_atlas,
                "u_min must be exact un-inset");
    requireNear(reg->v_min, static_cast<float>(reg->pixel_y) * inv_atlas,
                "v_min must be exact un-inset");
    requireNear(reg->u_max,
                static_cast<float>(reg->pixel_x + e.w) * inv_atlas,
                "u_max must be exact un-inset");
    requireNear(reg->v_max,
                static_cast<float>(reg->pixel_y + e.h) * inv_atlas,
                "v_max must be exact un-inset");
  }

  // Exercise SpriteBatch both in dynamic (SpriteInstance) and cached (TileInstance) modes
  Rendering::SpriteAtlasLUT lut;
  require(lut.initialize(), "SpriteAtlasLUT::initialize failed");
  for (const auto &e : expected) {
    lut.update(e.id, *atlas.getRegion(e.id));
  }

  Rendering::SpriteBatch batch(shader_dir);
  require(batch.initialize(), "SpriteBatch::initialize failed");
  const glm::mat4 proj(1.0f);
  batch.begin(proj);
  batch.draw(0.0f, 0.0f, 64.0f, 32.0f, *atlas.getRegion(11));
  batch.draw(32.0f, 0.0f, 64.0f, 64.0f, *atlas.getRegion(13));
  batch.end(atlas);

  std::array<Rendering::TileInstance, 2> tiles{};
  tiles[0].x = 0.0f; tiles[0].y = 0.0f; tiles[0].w = 64.0f; tiles[0].h = 32.0f;
  tiles[0].sprite_id = 11;
  tiles[1].x = 32.0f; tiles[1].y = 0.0f; tiles[1].w = 64.0f; tiles[1].h = 64.0f;
  tiles[1].sprite_id = 13;

  GLuint vbo = 0;
  glGenBuffers(1, &vbo);
  glBindBuffer(GL_ARRAY_BUFFER, vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof(tiles), tiles.data(), GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  batch.beginTileBatch(proj, atlas, lut);
  batch.drawTileInstances(vbo, tiles.size(), atlas, lut);
  batch.endTileBatch();
  glDeleteBuffers(1, &vbo);

  require(glGetError() == GL_NO_ERROR, "GL error after SpriteBatch render");
}

void testCompositorsAndOverlayCache() {
  auto src = std::make_shared<SyntheticSpriteSource>();
  src->registerSprite(1, 32, 32, 255, 0, 0);
  src->registerSprite(2, 64, 32, 0, 255, 0);
  src->registerSprite(3, 32, 64, 0, 0, 255);
  src->registerSprite(4, 64, 64, 255, 255, 0);
  src->registerSprite(5, 64, 64, 255, 255, 0); // outfit template

  // 1. ItemCompositor (1x1 64x32 and 2x2 mixed -> 96x96)
  Services::ItemCompositor item_comp(src);
  Domain::ItemType item_single;
  item_single.client_id = 1001;
  item_single.width = 1;
  item_single.height = 1;
  item_single.sprite_ids = {2};
  auto *tex_single = item_comp.getCompositedItemTexture(&item_single);
  require(tex_single && tex_single->getWidth() == 64 &&
              tex_single->getHeight() == 32,
          "ItemCompositor 1x1 64x32 dimensions mismatch");

  Domain::ItemType item_multi;
  item_multi.client_id = 1002;
  item_multi.width = 2;
  item_multi.height = 2;
  item_multi.sprite_ids = {1, 2, 3, 4}; // col_w={32,64}=96, row_h={32,64}=96
  auto *tex_multi = item_comp.getCompositedItemTexture(&item_multi);
  require(tex_multi && tex_multi->getWidth() == 96 &&
              tex_multi->getHeight() == 96,
          "ItemCompositor 2x2 mixed dimensions mismatch (expected 96x96)");

  // 2. CreatureSpriteService
  Rendering::AtlasManager atlas;
  Services::CreatureSpriteService creature_svc(src, atlas);
  auto *outfit_tex =
      creature_svc.getColorizedOutfitSprite(4, 5, 10, 20, 30, 40);
  require(outfit_tex && outfit_tex->getWidth() == 64 &&
              outfit_tex->getHeight() == 64,
          "CreatureSpriteService 64x64 texture mismatch");

  const auto *outfit_reg =
      creature_svc.getColorizedOutfitRegion(4, 5, 10, 20, 30, 40);
  require(outfit_reg && outfit_reg->pixel_width == 64 &&
              outfit_reg->pixel_height == 64,
          "CreatureSpriteService 64x64 AtlasRegion mismatch");

  IO::ClientItem outfit_dat;
  outfit_dat.id = 77;
  outfit_dat.width = 2;
  outfit_dat.height = 2;
  outfit_dat.layers = 1;
  outfit_dat.pattern_x = 1;
  outfit_dat.sprite_ids = {1, 2, 3, 4};
  auto *comp_creature =
      creature_svc.getCompositedCreatureTexture(&outfit_dat, 1, 2, 3, 4);
  require(comp_creature && comp_creature->getWidth() == 96 &&
              comp_creature->getHeight() == 96,
          "CreatureSpriteService 2x2 composited dimensions mismatch");

  // 3. OverlaySpriteCache
  Rendering::OverlaySpriteCache overlay_cache(src);
  auto &ov2 = overlay_cache.getTextureOrPlaceholder(2);
  auto &ov4 = overlay_cache.getTextureOrPlaceholder(4);
  require(ov2.getWidth() == 64 && ov2.getHeight() == 32,
          "OverlaySpriteCache 64x32 dimensions mismatch");
  require(ov4.getWidth() == 64 && ov4.getHeight() == 64,
          "OverlaySpriteCache 64x64 dimensions mismatch");
  require(glGetError() == GL_NO_ERROR, "GL error after compositors/overlay");
}

fs::path resolveTestyDir() {
  fs::path testy_dir = "C:/Users/karol/OneDrive/Desktop/Testy";
#ifdef _WIN32
  char *raw = nullptr;
  size_t len = 0;
  if (_dupenv_s(&raw, &len, "TME_TESTY_DIR") == 0 && raw != nullptr) {
    if (*raw != '\0')
      testy_dir = raw;
    std::free(raw);
  }
#else
  if (const char *env_dir = std::getenv("TME_TESTY_DIR")) {
    if (*env_dir != '\0')
      testy_dir = env_dir;
  }
#endif
  return testy_dir;
}

void testConditionalTesty1525Gl() {
  const fs::path catalog_path = resolveTestyDir() / "tibia-client-15.25.0a00a0" /
                                "assets" / "catalog-content.json";
  if (!fs::exists(catalog_path)) {
    std::cout << "[LargeSpriteGlTests] Skipping Testy 15.25 GL check "
                 "(catalog not found)\n";
    return;
  }

  std::string err;
  auto store = IO::ProtobufSpriteStore::createFromCatalogFile(catalog_path, err);
  require(store != nullptr, "Testy ProtobufSpriteStore failed: " + err);

  std::array<uint32_t, 4> sample_ids{0, 0, 0, 0};
  for (const auto &sheet : store->sheets()) {
    if (sheet.spriteType < 4 && sample_ids[sheet.spriteType] == 0) {
      const uint32_t id = (sheet.firstSpriteId == 0 && sheet.lastSpriteId >= 1)
                              ? 1u
                              : sheet.firstSpriteId;
      if (id != 0)
        sample_ids[sheet.spriteType] = id;
    }
  }
  for (uint8_t t = 0; t < 4; ++t) {
    require(sample_ids[t] != 0,
            "Missing Testy spriteType " + std::to_string(t));
  }

  constexpr std::array<std::pair<int, int>, 4> expected_dims{
      {{32, 32}, {32, 64}, {64, 32}, {64, 64}}};

  Rendering::AtlasManager atlas;
  Services::ItemCompositor compositor(store);
  Rendering::OverlaySpriteCache overlay(store);

  for (size_t t = 0; t < 4; ++t) {
    const uint32_t id = sample_ids[t];
    auto dec = store->loadDecodedSprite(id);
    require(dec && dec->valid(), "Testy decode failed for sprite " + std::to_string(id));
    require(dec->width == expected_dims[t].first &&
                dec->height == expected_dims[t].second,
            "Testy sprite dims mismatch");

    const auto *reg =
        atlas.addSprite(id, dec->rgba_data.data(), dec->width, dec->height);
    require(reg && reg->pixel_width == dec->width &&
                reg->pixel_height == dec->height,
            "Testy AtlasManager upload dims mismatch");

    auto &ov = overlay.getTextureOrPlaceholder(id);
    require(ov.getWidth() == dec->width && ov.getHeight() == dec->height,
            "Testy OverlaySpriteCache dims mismatch");
  }

  Domain::ItemType multi;
  multi.client_id = 9999;
  multi.width = 2;
  multi.height = 2;
  multi.sprite_ids = {sample_ids[0], sample_ids[2], sample_ids[1], sample_ids[3]};
  auto *comp_tex = compositor.getCompositedItemTexture(&multi);
  require(comp_tex && comp_tex->getWidth() == 96 && comp_tex->getHeight() == 96,
          "Testy ItemCompositor 2x2 mixed dimensions mismatch");
  require(atlas.getAtlasVersion() == 0,
          "Testy sample upload should fit inside 32 pre-allocated layers");
  require(glGetError() == GL_NO_ERROR, "GL error during Testy 15.25 check");

  std::cout << "[Testy 15.25 GL] Verified 32x32, 32x64, 64x32, 64x64 sprites "
               "through AtlasManager + ItemCompositor + OverlaySpriteCache\n";
}

} // namespace

int main() {
  try {
    GlContextGuard gl_guard;
    const fs::path shader_dir = fs::path(LARGE_SPRITE_GL_SOURCE_DIR) / "shaders";
    testShadersAndBatchPipeline(shader_dir);
    testPboAtlasUnInsetUvsAndPreallocation(shader_dir);
    testCompositorsAndOverlayCache();
    testConditionalTesty1525Gl();
    std::cout << "LargeSpriteGlTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LargeSpriteGlTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
