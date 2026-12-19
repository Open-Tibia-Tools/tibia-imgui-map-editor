#include <glad/glad.h>

#include "Core/Config.h"
#include "Domain/ClientVersion.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "IO/ISpriteSource.h"
#include "Rendering/Animation/AnimationTicks.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Backend/TileInstance.h"
#include "Rendering/Core/PixelBufferObject.h"
#include "Rendering/Resources/AtlasManager.h"
#include "Rendering/Sprites/SpriteLoadQueue.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Rendering/Tile/CreatureRenderer.h"
#include "Rendering/Tile/ItemRenderer.h"
#include "Rendering/Tile/TileColor.h"
#include "Rendering/Utils/SpriteEmitter.h"
#include "Services/ClientDataService.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;

void require(bool condition, const std::string &msg) {
  if (!condition)
    throw std::runtime_error(msg);
}

void requireNear(float actual, float expected, const std::string &msg) {
  if (std::fabs(actual - expected) > 1e-4f) {
    throw std::runtime_error(msg + " (actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected) + ")");
  }
}

struct StubState {
  GLuint next_tex = 1, next_buf = 1, bound_pbo = 0;
  std::unordered_map<GLuint, std::vector<uint8_t>> buffers;
  struct UploadRecord {
    GLint x = 0, y = 0, layer = 0;
    GLsizei w = 0, h = 0;
    std::array<uint8_t, 4> first_pixel{};
  };
  std::vector<UploadRecord> uploads;
};
StubState &stubState() {
  static StubState s;
  return s;
}

const GLubyte *APIENTRY stubGetString(GLenum name) {
  return reinterpret_cast<const GLubyte *>(name == GL_VERSION ? "4.4.0 Stub" : "");
}
void APIENTRY stubGetIntegerv(GLenum pname, GLint *data) {
  if (!data) return;
  if (pname == GL_MAX_ARRAY_TEXTURE_LAYERS) *data = 2048;
  else if (pname == GL_MAJOR_VERSION || pname == GL_MINOR_VERSION) *data = 4;
  else *data = 0;
}
GLenum APIENTRY stubGetError() { return GL_NO_ERROR; }
void APIENTRY stubGenTextures(GLsizei n, GLuint *t) { for (GLsizei i = 0; i < n; ++i) t[i] = stubState().next_tex++; }
void APIENTRY stubDeleteTextures(GLsizei, const GLuint *) {}
void APIENTRY stubBindTexture(GLenum, GLuint) {}
void APIENTRY stubTexParameteri(GLenum, GLenum, GLint) {}
void APIENTRY stubTexImage2D(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *) {}
void APIENTRY stubTexImage3D(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *) {}
void APIENTRY stubTexSubImage3D(GLenum, GLint, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei, GLenum, GLenum, const void *pixels) {
  StubState::UploadRecord rec{x, y, z, w, h, {}};
  const uint8_t *src = nullptr;
  if (stubState().bound_pbo != 0) {
    const auto &buf = stubState().buffers[stubState().bound_pbo];
    const auto offset = reinterpret_cast<uintptr_t>(pixels);
    if (offset + 4 <= buf.size()) src = buf.data() + offset;
  } else if (pixels) {
    src = static_cast<const uint8_t *>(pixels);
  }
  if (src) std::memcpy(rec.first_pixel.data(), src, 4);
  stubState().uploads.push_back(rec);
}
void APIENTRY stubGenBuffers(GLsizei n, GLuint *b) { for (GLsizei i = 0; i < n; ++i) b[i] = stubState().next_buf++; }
void APIENTRY stubDeleteBuffers(GLsizei n, const GLuint *b) { for (GLsizei i = 0; i < n; ++i) stubState().buffers.erase(b[i]); }
void APIENTRY stubBindBuffer(GLenum target, GLuint b) { if (target == GL_PIXEL_UNPACK_BUFFER) stubState().bound_pbo = b; }
void APIENTRY stubBufferStorage(GLenum target, GLsizeiptr sz, const void *d, GLbitfield) {
  if (target == GL_PIXEL_UNPACK_BUFFER && stubState().bound_pbo != 0) {
    auto &buf = stubState().buffers[stubState().bound_pbo];
    buf.assign(static_cast<size_t>(sz), 0);
    if (d) std::memcpy(buf.data(), d, static_cast<size_t>(sz));
  }
}
void APIENTRY stubBufferData(GLenum target, GLsizeiptr sz, const void *d, GLenum) { stubBufferStorage(target, sz, d, 0); }
void *APIENTRY stubMapBufferRange(GLenum target, GLintptr off, GLsizeiptr, GLbitfield) {
  return (target == GL_PIXEL_UNPACK_BUFFER && stubState().bound_pbo != 0) ? (stubState().buffers[stubState().bound_pbo].data() + off) : nullptr;
}
GLboolean APIENTRY stubUnmapBuffer(GLenum) { return GL_TRUE; }
GLsync APIENTRY stubFenceSync(GLenum, GLbitfield) { return reinterpret_cast<GLsync>(uintptr_t{1}); }
void APIENTRY stubDeleteSync(GLsync) {}
GLenum APIENTRY stubClientWaitSync(GLsync, GLbitfield, GLuint64) { return GL_ALREADY_SIGNALED; }

void installHeadlessGlStubs() {
  GLVersion.major = 4;
  GLVersion.minor = 4;
  GLAD_GL_VERSION_4_4 = 1;
  glad_glGetString = stubGetString;
  glad_glGetIntegerv = stubGetIntegerv;
  glad_glGetError = stubGetError;
  glad_glGenTextures = stubGenTextures;
  glad_glDeleteTextures = stubDeleteTextures;
  glad_glBindTexture = stubBindTexture;
  glad_glTexParameteri = stubTexParameteri;
  glad_glTexImage2D = stubTexImage2D;
  glad_glTexImage3D = stubTexImage3D;
  glad_glTexSubImage3D = stubTexSubImage3D;
  glad_glGenBuffers = stubGenBuffers;
  glad_glDeleteBuffers = stubDeleteBuffers;
  glad_glBindBuffer = stubBindBuffer;
  glad_glBufferStorage = stubBufferStorage;
  glad_glBufferData = stubBufferData;
  glad_glMapBufferRange = stubMapBufferRange;
  glad_glUnmapBuffer = stubUnmapBuffer;
  glad_glFenceSync = stubFenceSync;
  glad_glDeleteSync = stubDeleteSync;
  glad_glClientWaitSync = stubClientWaitSync;
}

class MockSpriteSource final : public IO::ISpriteSource {
public:
  void registerSprite(uint32_t id, uint16_t w, uint16_t h, uint8_t tag) {
    entries_[id] = {w, h, tag};
    max_id_ = std::max(max_id_, id);
  }
  uint32_t getSpriteCount() const override { return max_id_; }
  uint32_t getSignature() const override { return 0x12345678u; }
  bool isTransparent() const override { return true; }
  std::pair<uint16_t, uint16_t>
  getSpriteDimensions(uint32_t sprite_id) const override {
    auto it = entries_.find(sprite_id);
    return it == entries_.end() ? std::pair<uint16_t, uint16_t>{32, 32}
                                : std::pair<uint16_t, uint16_t>{it->second.w,
                                                                it->second.h};
  }
  std::optional<IO::DecodedSprite>
  loadDecodedSprite(uint32_t sprite_id) override {
    auto it = entries_.find(sprite_id);
    if (it == entries_.end())
      return std::nullopt;
    IO::DecodedSprite spr{it->second.w, it->second.h, {}};
    spr.rgba_data.assign(static_cast<size_t>(spr.width) * spr.height * 4u, 255);
    spr.rgba_data[0] = it->second.tag;
    spr.rgba_data[1] = static_cast<uint8_t>(sprite_id & 0xFFu);
    return spr;
  }

private:
  struct Entry {
    uint16_t w, h;
    uint8_t tag;
  };
  std::unordered_map<uint32_t, Entry> entries_;
  uint32_t max_id_ = 0;
};

void verifyCachedVsDynamicParity(
    const std::vector<Rendering::TileInstance> &cached,
    const std::vector<Rendering::SpriteInstance> &dynamic,
    const Rendering::AtlasManager &atlas) {
  require(cached.size() == dynamic.size(), "Cached vs dynamic count mismatch");
  for (size_t i = 0; i < cached.size(); ++i) {
    const auto &t = cached[i];
    const auto &s = dynamic[i];
    requireNear(t.x, s.x, "Quad x mismatch");
    requireNear(t.y, s.y, "Quad y mismatch");
    requireNear(t.w, s.w, "Quad w mismatch");
    requireNear(t.h, s.h, "Quad h mismatch");
    const auto *region = atlas.getRegion(t.sprite_id);
    require(region != nullptr, "Missing AtlasRegion for sprite_id");
    requireNear(s.u_min, region->u_min, "u_min mismatch");
    requireNear(s.v_min, region->v_min, "v_min mismatch");
    requireNear(s.u_max, region->u_max, "u_max mismatch");
    requireNear(s.v_max, region->v_max, "v_max mismatch");
    requireNear(s.atlas_layer, static_cast<float>(region->atlas_index),
                "atlas_layer mismatch");
  }
}

void testItemRendererCachedVsDynamicAndAnchoring() {
  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(1, 32, 32, 1);
  src->registerSprite(2, 64, 32, 2);
  src->registerSprite(3, 32, 64, 3);
  src->registerSprite(4, 64, 64, 4);
  src->registerSprite(10, 32, 32, 10);
  src->registerSprite(11, 64, 64, 11);
  src->registerSprite(20, 32, 32, 20);
  src->registerSprite(21, 64, 32, 21);
  src->registerSprite(22, 32, 64, 22);
  src->registerSprite(23, 64, 64, 23);
  src->registerSprite(24, 64, 32, 24);

  Services::SpriteManager sprites(src, false);
  Rendering::SpriteBatch dummy_batch;
  Rendering::SpriteEmitter emitter(dummy_batch);
  Rendering::ItemRenderer renderer(emitter, sprites, nullptr);
  Rendering::AnimationTicks ticks{0};

  auto emitBoth = [&](const Domain::ItemType &type, float sx, float sy,
                      float size, const Domain::Item *inst = nullptr) {
    std::vector<Rendering::TileInstance> cached;
    std::vector<Rendering::SpriteInstance> dynamic;
    std::vector<uint32_t> miss_c, miss_d;
    emitter.setTileCache(&cached);
    emitter.setCache(nullptr);
    renderer.queueWithColor(&type, sx, sy, size, 100, 100, 7, ticks, miss_c,
                            1.0f, 1.0f, 1.0f, 1.0f, nullptr, inst);
    emitter.setTileCache(nullptr);
    emitter.setCache(&dynamic);
    renderer.queueWithColor(&type, sx, sy, size, 100, 100, 7, ticks, miss_d,
                            1.0f, 1.0f, 1.0f, 1.0f, nullptr, inst);
    require(miss_c == miss_d, "Missing sprites differ between cached/dynamic");
    verifyCachedVsDynamicParity(cached, dynamic, sprites.getAtlasManager());
    return std::make_pair(cached, miss_c);
  };

  // 1. 1x1 items: 32x32, 64x32, 32x64, 64x64 at zoom=1.0 and zoom=2.0
  const std::array<std::tuple<uint32_t, float, float>, 4> size_cases{{
      {1, 32.0f, 32.0f}, {2, 64.0f, 32.0f}, {3, 32.0f, 64.0f}, {4, 64.0f, 64.0f},
  }};
  for (const auto &[sid, w, h] : size_cases) {
    Domain::ItemType t;
    t.width = 1; t.height = 1; t.draw_offset_x = 4; t.draw_offset_y = 2;
    t.sprite_ids = {sid};
    auto [q1, m1] = emitBoth(t, 100.0f, 200.0f, 32.0f);
    require(m1.empty() && q1.size() == 1, "Expected 1 quad at zoom 1");
    requireNear(q1[0].x, std::round(96.0f - std::max(0.0f, w - 32.0f)), "z1 x");
    requireNear(q1[0].y, std::round(198.0f - std::max(0.0f, h - 32.0f)), "z1 y");
    requireNear(q1[0].w, w, "z1 w");
    requireNear(q1[0].h, h, "z1 h");

    auto [q2, m2] = emitBoth(t, 100.0f, 200.0f, 64.0f);
    require(m2.empty() && q2.size() == 1, "Expected 1 quad at zoom 2");
    requireNear(q2[0].x, std::round(92.0f - std::max(0.0f, w - 32.0f) * 2.0f), "z2 x");
    requireNear(q2[0].y, std::round(196.0f - std::max(0.0f, h - 32.0f) * 2.0f), "z2 y");
    requireNear(q2[0].w, w * 2.0f, "z2 w");
    requireNear(q2[0].h, h * 2.0f, "z2 h");
  }

  // 2. Stackable 1x1 (can_use_subtype) with 64x64 sprite at count>=50
  Domain::ItemType stack_t;
  stack_t.width = 1; stack_t.height = 1;
  stack_t.flags = Domain::ItemFlag::Stackable;
  stack_t.sprite_ids = {10, 10, 10, 10, 10, 10, 10, 11};
  Domain::Item item_one(500, 1), item_fifty(500, 50);
  auto [q_one, _1] = emitBoth(stack_t, 50.0f, 50.0f, 32.0f, &item_one);
  require(q_one.size() == 1 && q_one[0].sprite_id == 10 && q_one[0].w == 32.0f,
          "Stack count 1 mismatch");
  auto [q_fifty, _2] = emitBoth(stack_t, 50.0f, 50.0f, 32.0f, &item_fifty);
  require(q_fifty.size() == 1 && q_fifty[0].sprite_id == 11 &&
              q_fifty[0].x == 18.0f && q_fifty[0].y == 18.0f &&
              q_fifty[0].w == 64.0f && q_fifty[0].h == 64.0f,
          "Stack count 50 64x64 anchoring mismatch");

  // 3. Mixed 2x2x2 multi-tile item: col_w={64,64}, row_h={32,64}, se=(332,432)
  Domain::ItemType multi;
  multi.width = 2; multi.height = 2; multi.layers = 2;
  multi.sprite_ids = {20, 21, 22, 23, 24, 0, 0, 0};
  auto [qm, mm] = emitBoth(multi, 300.0f, 400.0f, 32.0f);
  require(mm.empty() && qm.size() == 5, "Expected 5 quads for 2x2x2 item");
  requireNear(qm[0].x, 300.0f, "(0,0,0) x"); requireNear(qm[0].y, 400.0f, "(0,0,0) y");
  requireNear(qm[1].x, 268.0f, "(0,0,1) x"); requireNear(qm[1].w, 64.0f, "(0,0,1) w");
  requireNear(qm[2].x, 204.0f, "(1,0,0) x"); requireNear(qm[2].y, 400.0f, "(1,0,0) y");
  requireNear(qm[3].x, 300.0f, "(0,1,0) x"); requireNear(qm[3].y, 336.0f, "(0,1,0) y");
  requireNear(qm[4].x, 204.0f, "(1,1,0) x"); requireNear(qm[4].y, 336.0f, "(1,1,0) y");

  // 3b. Heterogeneous 2x2 item: (0,0)=32x64, (1,0)=64x64, (0,1)=32x32, (1,1)=64x32
  Domain::ItemType het;
  het.width = 2; het.height = 2; het.layers = 1;
  het.sprite_ids = {3, 4, 1, 2};
  auto [qh, mh] = emitBoth(het, 200.0f, 200.0f, 32.0f);
  require(mh.empty() && qh.size() == 4, "Expected 4 quads for heterogeneous 2x2 item");
  requireNear(qh[0].x, 200.0f, "het (0,0) x"); requireNear(qh[0].y, 168.0f, "het (0,0) y");
  requireNear(qh[0].w, 32.0f, "het (0,0) w"); requireNear(qh[0].h, 64.0f, "het (0,0) h");
  requireNear(qh[1].x, 136.0f, "het (1,0) x"); requireNear(qh[1].y, 168.0f, "het (1,0) y");
  requireNear(qh[1].w, 64.0f, "het (1,0) w"); requireNear(qh[1].h, 64.0f, "het (1,0) h");
  requireNear(qh[2].x, 200.0f, "het (0,1) x"); requireNear(qh[2].y, 136.0f, "het (0,1) y");
  requireNear(qh[2].w, 32.0f, "het (0,1) w"); requireNear(qh[2].h, 32.0f, "het (0,1) h");
  requireNear(qh[3].x, 136.0f, "het (1,1) x"); requireNear(qh[3].y, 136.0f, "het (1,1) y");
  requireNear(qh[3].w, 64.0f, "het (1,1) w"); requireNear(qh[3].h, 32.0f, "het (1,1) h");

  // 4. Missing-sprite reporting on multi-tile item: ALL missing IDs reported
  Domain::ItemType missing_multi;
  missing_multi.width = 2; missing_multi.height = 2; missing_multi.layers = 1;
  missing_multi.sprite_ids = {991, 1, 992, 993};
  auto [q_miss, missing] = emitBoth(missing_multi, 100.0f, 100.0f, 32.0f);
  require(q_miss.size() == 1 && q_miss[0].sprite_id == 1, "Loaded cell should emit");
  require(missing == std::vector<uint32_t>({991, 992, 993}),
          "All missing sprite IDs must be reported");
}

void writeU16(std::vector<uint8_t> &out, uint16_t v) {
  out.push_back(static_cast<uint8_t>(v & 0xFFu));
  out.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
}
void writeU32(std::vector<uint8_t> &out, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
}
void writeBytes(const fs::path &p, const std::vector<uint8_t> &bytes) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  require(f.is_open(), "Failed to create " + p.string());
  f.write(reinterpret_cast<const char *>(bytes.data()),
          static_cast<std::streamsize>(bytes.size()));
}

void testCreatureRendererAnchoring() {
  const fs::path dir = fs::temp_directory_path() / "tme-large-sprite-render";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir);

  std::vector<uint8_t> dat;
  writeU32(dat, 0x11223344u);
  writeU16(dat, 100); writeU16(dat, 3); writeU16(dat, 0); writeU16(dat, 0);
  dat.insert(dat.end(), {0xFF, 1, 1, 1, 1, 1, 1}); writeU16(dat, 1);
  // Outfit 1: 1x1, layers=2 (501, 502)
  dat.insert(dat.end(), {0xFF, 1, 1, 2, 1, 1, 1});
  writeU16(dat, 501); writeU16(dat, 502);
  // Outfit 2: 2x2, layers=1 (601..604)
  dat.insert(dat.end(), {0xFF, 2, 2, 32, 1, 1, 1, 1});
  writeU16(dat, 601); writeU16(dat, 602); writeU16(dat, 603); writeU16(dat, 604);
  // Outfit 3: missing sprite 777
  dat.insert(dat.end(), {0xFF, 1, 1, 1, 1, 1, 1}); writeU16(dat, 777);
  writeBytes(dir / "Tibia.dat", dat);

  std::vector<uint8_t> spr;
  writeU32(spr, 0xAABBCCDDu); writeU16(spr, 1); writeU32(spr, 0);
  writeBytes(dir / "Tibia.spr", spr);

  const std::string xml = R"(<?xml version="1.0"?>
<creatures><monsters>
  <monster name="BigBoss" looktype="1"/>
  <monster name="Titan" looktype="2"/>
  <monster name="Ghost" looktype="3"/>
</monsters></creatures>)";
  writeBytes(dir / "creatures.xml", {xml.begin(), xml.end()});

  Domain::ClientVersion ver(0, 740, "7.40", 1);
  Services::ClientDataService client_data;
  require(client_data.load(dir, {}, ver, Domain::ItemDataSource::DAT).success,
          "ClientDataService::load failed");
  require(client_data.loadCreatureData(dir / "creatures.xml"),
          "loadCreatureData failed");

  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(501, 64, 64, 51); src->registerSprite(502, 64, 64, 52);
  src->registerSprite(601, 32, 64, 61); src->registerSprite(602, 64, 64, 62);
  src->registerSprite(603, 32, 32, 63); src->registerSprite(604, 64, 32, 64);

  Services::SpriteManager sprites(src, false);
  Rendering::SpriteBatch batch;
  Rendering::SpriteEmitter emitter(batch);
  std::vector<Rendering::SpriteInstance> emitted;
  emitter.setCache(&emitted);
  Rendering::CreatureRenderer renderer(emitter, sprites, &client_data);
  Rendering::AnimationTicks ticks{0};
  Rendering::TileColor color{1.0f, 1.0f, 1.0f};
  std::vector<uint32_t> missing;

  Domain::Creature boss("BigBoss");
  renderer.queue(&boss, 100.0f, 100.0f, 32.0f, 10, 10, 7, ticks, color, 1.0f,
                 2, false, 0.0f, missing);
  require(missing.empty() && emitted.size() == 1, "BigBoss should emit 1 quad");
  requireNear(emitted[0].x, 68.0f, "BigBoss x");
  requireNear(emitted[0].y, 68.0f, "BigBoss y");
  requireNear(emitted[0].w, 64.0f, "BigBoss w");
  requireNear(emitted[0].h, 64.0f, "BigBoss h");

  emitted.clear();
  Domain::Creature titan("Titan");
  renderer.queue(&titan, 200.0f, 200.0f, 32.0f, 10, 10, 7, ticks, color, 1.0f,
                 2, false, 0.0f, missing);
  require(missing.empty() && emitted.size() == 4, "Titan should emit 4 quads");
  requireNear(emitted[0].x, 200.0f, "Titan (0,0) x"); requireNear(emitted[0].y, 168.0f, "Titan (0,0) y");
  requireNear(emitted[0].w, 32.0f, "Titan (0,0) w");  requireNear(emitted[0].h, 64.0f, "Titan (0,0) h");
  requireNear(emitted[1].x, 136.0f, "Titan (1,0) x"); requireNear(emitted[1].y, 168.0f, "Titan (1,0) y");
  requireNear(emitted[1].w, 64.0f, "Titan (1,0) w");  requireNear(emitted[1].h, 64.0f, "Titan (1,0) h");
  requireNear(emitted[2].x, 200.0f, "Titan (0,1) x"); requireNear(emitted[2].y, 136.0f, "Titan (0,1) y");
  requireNear(emitted[2].w, 32.0f, "Titan (0,1) w");  requireNear(emitted[2].h, 32.0f, "Titan (0,1) h");
  requireNear(emitted[3].x, 136.0f, "Titan (1,1) x"); requireNear(emitted[3].y, 136.0f, "Titan (1,1) y");
  requireNear(emitted[3].w, 64.0f, "Titan (1,1) w");  requireNear(emitted[3].h, 32.0f, "Titan (1,1) h");

  Domain::Creature ghost("Ghost");
  renderer.queue(&ghost, 0.0f, 0.0f, 32.0f, 0, 0, 7, ticks, color, 1.0f, 2,
                 false, 0.0f, missing);
  require(missing == std::vector<uint32_t>{777},
          "Missing outfit sprite 777 must be reported");

  fs::remove_all(dir, ec);
}

void testPboAndSpriteLoadQueueMetadata() {
  stubState().uploads.clear();
  Rendering::PixelBufferObject pbo;
  require(pbo.initialize(), "PBO initialize failed");

  std::vector<uint8_t> d32(32 * 32 * 4, 11), d64x32(64 * 32 * 4, 22),
      d32x64(32 * 64 * 4, 33), d64(64 * 64 * 4, 44), d384(384 * 384 * 4, 55);
  require(pbo.stageSprite(101, d32.data(), 32, 32), "stage 32x32");
  require(pbo.stageSprite(102, d64x32.data(), 64, 32), "stage 64x32");
  require(pbo.stageSprite(103, d32x64.data(), 32, 64), "stage 32x64");
  require(pbo.stageSprite(104, d64.data(), 64, 64), "stage 64x64");
  int big_count = 0;
  while (pbo.stageSprite(200 + big_count, d384.data(), 384, 384))
    ++big_count;
  require(big_count == 7, "4MB PBO capacity check mismatch");

  Rendering::AtlasManager atlas;
  const size_t uploaded = pbo.uploadToAtlas(atlas);
  require(uploaded == 11, "uploadToAtlas count mismatch");
  require(atlas.getRegion(102)->pixel_width == 64 &&
              atlas.getRegion(102)->pixel_height == 32, "Atlas 64x32 mismatch");
  require(atlas.getRegion(103)->pixel_width == 32 &&
              atlas.getRegion(103)->pixel_height == 64, "Atlas 32x64 mismatch");
  require(atlas.getRegion(104)->pixel_width == 64 &&
              atlas.getRegion(104)->pixel_height == 64, "Atlas 64x64 mismatch");
  require(stubState().uploads[1].w == 64 && stubState().uploads[1].h == 32 &&
              stubState().uploads[1].first_pixel[0] == 22,
          "PBO upload offset/data mismatch for 64x32");

  auto src = std::make_shared<MockSpriteSource>();
  src->registerSprite(1, 32, 32, 1); src->registerSprite(2, 32, 64, 2);
  src->registerSprite(3, 64, 32, 3); src->registerSprite(4, 64, 64, 4);

  Services::SpriteLoadQueue queue(2);
  queue.setLoader([src](uint32_t id) { return src->loadDecodedSprite(id); });
  queue.requestSprites({1, 2, 3, 4, 999});

  std::unordered_map<uint32_t, Services::SpriteLoadQueue::LoadResult> results;
  for (int attempt = 0; attempt < 200 && results.size() < 5; ++attempt) {
    for (auto &r : queue.getCompletedSprites())
      results[r.sprite_id] = std::move(r);
    if (results.size() < 5)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  queue.shutdown();

  require(results.size() == 5, "Expected 5 completed load results");
  require(results[1].success && results[1].width == 32 && results[1].height == 32, "Q1");
  require(results[2].success && results[2].width == 32 && results[2].height == 64, "Q2");
  require(results[3].success && results[3].width == 64 && results[3].height == 32, "Q3");
  require(results[4].success && results[4].width == 64 && results[4].height == 64, "Q4");
  require(!results[999].success, "Missing sprite 999 should fail cleanly");
}

} // namespace

int main() {
  try {
    installHeadlessGlStubs();
    testItemRendererCachedVsDynamicAndAnchoring();
    testCreatureRendererAnchoring();
    testPboAndSpriteLoadQueueMetadata();
    std::cout << "LargeSpriteRenderTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "LargeSpriteRenderTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
