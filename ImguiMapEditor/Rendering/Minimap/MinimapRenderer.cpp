#include "MinimapRenderer.h"
#include "Core/Config.h"
#include "MinimapGlStateGuard.h"
#include "Rendering/Core/GLOffset.h"
#include "Rendering/Resources/ShaderLoader.h"
#include "Rendering/Visibility/FloorIterator.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>
#include <utility>

namespace MapEditor {
namespace Rendering {

namespace {
constexpr float kMinimapShadeAlpha = 0.45f;
} // namespace

void MinimapRenderer::setDataSource(IMinimapDataSource *source) {
  if (data_source_ != source) {
    data_source_ = source;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setShaderDirectory(
    std::filesystem::path shader_directory) {
  shader_directory_ = std::move(shader_directory);
}

void MinimapRenderer::setFramebufferScale(float sx, float sy) noexcept {
  const float next_x = (sx > 0.0f && std::isfinite(sx)) ? sx : 1.0f;
  const float next_y = (sy > 0.0f && std::isfinite(sy)) ? sy : 1.0f;
  if (std::abs(fb_scale_x_ - next_x) > 1e-4f ||
      std::abs(fb_scale_y_ - next_y) > 1e-4f) {
    fb_scale_x_ = next_x;
    fb_scale_y_ = next_y;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setViewCenter(double x, double y) {
  if (std::abs(center_x_ - x) > 1e-6 || std::abs(center_y_ - y) > 1e-6) {
    center_x_ = x;
    center_y_ = y;
    view_dirty_ = true;
  }
}

void MinimapRenderer::panByPixels(double dx, double dy) {
  const double tpp = getTilesPerPixel();
  setViewCenter(center_x_ - dx * tpp, center_y_ - dy * tpp);
}

void MinimapRenderer::setFloor(int16_t floor) {
  floor = std::clamp<int16_t>(floor, Config::Map::MIN_FLOOR,
                              Config::Map::MAX_FLOOR);
  if (floor_ != floor) {
    floor_ = floor;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setShowAllFloors(bool show_all) {
  if (show_all_floors_ != show_all) {
    show_all_floors_ = show_all;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setFloorVisibilityMode(Core::FloorVisibilityMode mode) {
  if (floor_visibility_mode_ != mode) {
    floor_visibility_mode_ = mode;
    view_dirty_ = true;
  }
}

void MinimapRenderer::setUpdateDelayMs(int delay_ms) {
  update_delay_ms_ = std::clamp(delay_ms, 50, 5000);
}

void MinimapRenderer::zoomIn() { setZoomStep(zoom_step_ + 1); }

void MinimapRenderer::zoomOut() { setZoomStep(zoom_step_ - 1); }

void MinimapRenderer::setZoomStep(int step) {
  step = std::clamp(step, 0, NUM_ZOOM_STEPS - 1);
  if (zoom_step_ != step) {
    zoom_step_ = step;
    view_dirty_ = true;
  }
}

void MinimapRenderer::zoomAtScreenPoint(int delta_steps, double local_x,
                                        double local_y) {
  const int new_step =
      std::clamp(zoom_step_ + delta_steps, 0, NUM_ZOOM_STEPS - 1);
  if (new_step == zoom_step_) {
    return;
  }
  const double old_tpp = kZoomFactors[zoom_step_];
  const double new_tpp = kZoomFactors[new_step];
  const double off_x = local_x - static_cast<double>(view_width_) * 0.5;
  const double off_y = local_y - static_cast<double>(view_height_) * 0.5;
  const double world_x = center_x_ + off_x * old_tpp;
  const double world_y = center_y_ + off_y * old_tpp;

  zoom_step_ = new_step;
  center_x_ = world_x - off_x * new_tpp;
  center_y_ = world_y - off_y * new_tpp;
  view_dirty_ = true;
}

void MinimapRenderer::setZoomLevel(int legacy_level) {
  setZoomStep(DEFAULT_ZOOM_STEP - legacy_level * 2);
}

void MinimapRenderer::syncZoomToViewport(double vis_tiles_w,
                                         double vis_tiles_h, int view_width,
                                         int view_height) {
  if (vis_tiles_w <= 0.0 || vis_tiles_h <= 0.0 || view_width <= 0 ||
      view_height <= 0) {
    return;
  }
  const double base_tpp = std::max(vis_tiles_w / static_cast<double>(view_width),
                                   vis_tiles_h / static_cast<double>(view_height));
  const double target_tpp = base_tpp * 1.15;
  int best_step = 0;
  for (int i = NUM_ZOOM_STEPS - 1; i >= 0; --i) {
    if (kZoomFactors[i] >= target_tpp) {
      best_step = i;
      break;
    }
  }
  setZoomStep(best_step);
}

std::string MinimapRenderer::getZoomLabel() const {
  return std::to_string(zoom_step_ + 1);
}

std::string MinimapRenderer::getZoomRatioString() const {
  const double tpp = getTilesPerPixel();
  if (tpp >= 1.0) {
    const int ratio = static_cast<int>(std::lround(tpp));
    return (std::abs(tpp - ratio) < 0.01) ? std::format("1:{}", ratio)
                                          : std::format("1:{:.1f}", tpp);
  }
  const double ppt = 1.0 / tpp;
  const int mag = static_cast<int>(std::lround(ppt));
  return (std::abs(ppt - mag) < 0.01) ? std::format("x{}", mag)
                                      : std::format("x{:.1f}", ppt);
}

MinimapRenderer::VisibleWorldRect
MinimapRenderer::computeVisibleWorldRect(double center_x, double center_y,
                                         int view_width, int view_height,
                                         double tpp) noexcept {
  const double half_w = static_cast<double>(view_width) * 0.5 * tpp;
  const double half_h = static_cast<double>(view_height) * 0.5 * tpp;
  return {center_x - half_w, center_y - half_h, center_x + half_w,
          center_y + half_h};
}

MinimapRenderer::VisibleWorldRect
MinimapRenderer::getVisibleWorldRect() const noexcept {
  return computeVisibleWorldRect(center_x_, center_y_, view_width_,
                                 view_height_, getTilesPerPixel());
}

void MinimapRenderer::screenToWorld(double sx, double sy, int32_t &world_x,
                                    int32_t &world_y) const {
  const VisibleWorldRect vis = getVisibleWorldRect();
  const double tpp = getTilesPerPixel();
  world_x = static_cast<int32_t>(std::floor(vis.min_x + sx * tpp));
  world_y = static_cast<int32_t>(std::floor(vis.min_y + sy * tpp));
}

void MinimapRenderer::worldToScreen(double world_x, double world_y, float &sx,
                                    float &sy) const {
  const VisibleWorldRect vis = getVisibleWorldRect();
  const double tpp = getTilesPerPixel();
  sx = static_cast<float>((world_x - vis.min_x) / tpp);
  sy = static_cast<float>((world_y - vis.min_y) / tpp);
}

void MinimapRenderer::worldToScreen(int32_t world_x, int32_t world_y, int &sx,
                                    int &sy) const {
  float fx = 0.0f;
  float fy = 0.0f;
  worldToScreen(static_cast<double>(world_x), static_cast<double>(world_y), fx,
                fy);
  sx = static_cast<int>(std::lround(fx));
  sy = static_cast<int>(std::lround(fy));
}

uint32_t MinimapRenderer::getTextureId() const {
  return render_target_.isValid() ? render_target_.getTextureId() : 0;
}

bool MinimapRenderer::ensureGpuResources() {
  if (!shader_) {
    shader_ = ShaderLoader::load("minimap", shader_directory_);
    if (!shader_ || !shader_->isValid()) {
      spdlog::error("MinimapRenderer: failed to load minimap shader");
      shader_.reset();
      return false;
    }
    loc_proj_ = glGetUniformLocation(shader_->id(), "uProjection");
    loc_index_tex_ = glGetUniformLocation(shader_->id(), "uIndexTex");
    loc_palette_tex_ = glGetUniformLocation(shader_->id(), "uPaletteTex");
    loc_mode_ = glGetUniformLocation(shader_->id(), "uMode");
    loc_solid_color_ = glGetUniformLocation(shader_->id(), "uSolidColor");
  }

  if (!palette_tex_.isValid()) {
    palette_tex_.create();
    glBindTexture(GL_TEXTURE_1D, palette_tex_.get());
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_1D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexImage1D(GL_TEXTURE_1D, 0, GL_RGBA8, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 Domain::MinimapColorTable::getPalette().data());
  }

  if (!quad_vao_.isValid()) {
    quad_vao_.create();
    quad_vbo_.create();
    glBindVertexArray(quad_vao_.get());
    glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 24, nullptr, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 4,
                          nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(float) * 4,
                          glByteOffset(sizeof(float) * 2));
  }
  return true;
}

void MinimapRenderer::drawQuad(float x0, float y0, float x1, float y1, float u0,
                               float v0, float u1, float v1) {
  const float verts[24] = {
      x0, y0, u0, v0, x1, y0, u1, v0, x1, y1, u1, v1,
      x0, y0, u0, v0, x1, y1, u1, v1, x0, y1, u0, v1,
  };
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(verts), verts);
  glDrawArrays(GL_TRIANGLES, 0, 6);
}

void MinimapRenderer::drawShadeOverlay(int view_width, int view_height) {
  glUniform1i(loc_mode_, 1);
  glUniform4f(loc_solid_color_, 0.0f, 0.0f, 0.0f, kMinimapShadeAlpha);
  drawQuad(0.0f, 0.0f, static_cast<float>(view_width),
           static_cast<float>(view_height), 0.0f, 0.0f, 1.0f, 1.0f);
  glUniform1i(loc_mode_, 0);
}

void MinimapRenderer::renderFloorChunked(
    const Domain::ChunkedMap &map,
    const Services::ClientDataService *client_data, uint64_t map_key,
    int16_t floor, const VisibleWorldRect &vis, double tpp, bool use_overview,
    bool allow_dirty_refresh) {
  const int32_t page_span = use_overview
                                ? MinimapOverviewCache::WORLD_PAGE_SIZE
                                : MinimapPageCache::PAGE_SIZE;
  const int32_t min_tile_x = static_cast<int32_t>(std::floor(vis.min_x));
  const int32_t min_tile_y = static_cast<int32_t>(std::floor(vis.min_y));
  const int32_t max_tile_x = static_cast<int32_t>(std::ceil(vis.max_x));
  const int32_t max_tile_y = static_cast<int32_t>(std::ceil(vis.max_y));

  const int32_t px_min = MinimapPageCache::floorDiv(min_tile_x, page_span);
  const int32_t py_min = MinimapPageCache::floorDiv(min_tile_y, page_span);
  const int32_t px_max = MinimapPageCache::floorDiv(max_tile_x, page_span);
  const int32_t py_max = MinimapPageCache::floorDiv(max_tile_y, page_span);

  glActiveTexture(GL_TEXTURE0);
  for (int32_t py = py_min; py <= py_max; ++py) {
    for (int32_t px = px_min; px <= px_max; ++px) {
      const GLuint tex =
          use_overview
              ? overview_cache_.syncAndGetPage(map, client_data, map_key, floor,
                                               px, py, allow_dirty_refresh)
              : page_cache_.syncAndGetPage(map, client_data, map_key, floor, px,
                                           py, allow_dirty_refresh);
      if (tex == 0) {
        continue;
      }
      const double wx0 = static_cast<double>(px) * page_span;
      const double wy0 = static_cast<double>(py) * page_span;
      const float sx0 = static_cast<float>((wx0 - vis.min_x) / tpp);
      const float sy0 = static_cast<float>((wy0 - vis.min_y) / tpp);
      const float sx1 = static_cast<float>((wx0 + page_span - vis.min_x) / tpp);
      const float sy1 = static_cast<float>((wy0 + page_span - vis.min_y) / tpp);
      glBindTexture(GL_TEXTURE_2D, tex);
      drawQuad(sx0, sy0, sx1, sy1, 0.0f, 0.0f, 1.0f, 1.0f);
    }
  }
}

void MinimapRenderer::renderFloorFallback(IMinimapDataSource &source,
                                          int view_width, int view_height,
                                          int16_t floor,
                                          const VisibleWorldRect &vis,
                                          double tpp) {
  const size_t count =
      static_cast<size_t>(view_width) * static_cast<size_t>(view_height);
  fallback_buf_.resize(count);
  for (int y = 0; y < view_height; ++y) {
    const int32_t wy =
        static_cast<int32_t>(std::floor(vis.min_y + (y + 0.5) * tpp));
    for (int x = 0; x < view_width; ++x) {
      const int32_t wx =
          static_cast<int32_t>(std::floor(vis.min_x + (x + 0.5) * tpp));
      fallback_buf_[static_cast<size_t>(y) * static_cast<size_t>(view_width) +
                    static_cast<size_t>(x)] = source.getTileColor(wx, wy, floor);
    }
  }
  fallback_tex_.create();
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, fallback_tex_.get());
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, view_width, view_height, 0,
               GL_RED_INTEGER, GL_UNSIGNED_BYTE, fallback_buf_.data());
  drawQuad(0.0f, 0.0f, static_cast<float>(view_width),
           static_cast<float>(view_height), 0.0f, 0.0f, 1.0f, 1.0f);
}

bool MinimapRenderer::renderIntoTarget(RenderTarget &target, int view_width,
                                       int view_height,
                                       const RenderViewParams &params) {
  if (view_width <= 0 || view_height <= 0 ||
      glad_glGenFramebuffers == nullptr || glad_glBindFramebuffer == nullptr) {
    return false;
  }

  const int phys_w = std::max(
      1, static_cast<int>(
             std::lround(static_cast<double>(view_width) * fb_scale_x_)));
  const int phys_h = std::max(
      1, static_cast<int>(
             std::lround(static_cast<double>(view_height) * fb_scale_y_)));

  MinimapGlStateGuard state;
  if (!ensureGpuResources() ||
      !target.resize(phys_w, phys_h, static_cast<float>(view_width),
                     static_cast<float>(view_height))) {
    return false;
  }

  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glEnable(GL_BLEND);
  // Keep FBO alpha strictly 1.0 so semi-transparent floor shading never bleeds window background through ImGui.
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);

  target.beginPass(glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));

  // Y-up ortho maps sy=0 (North) to FBO row 0 / tex v=0 so ImGui::Image(0,0..1,1)
  // and glReadPixels PNG readback are both right-side-up with zero row flips.
  const glm::mat4 proj = glm::ortho(0.0f, static_cast<float>(view_width), 0.0f,
                                    static_cast<float>(view_height), -1.0f, 1.0f);
  shader_->use();
  glUniformMatrix4fv(loc_proj_, 1, GL_FALSE, &proj[0][0]);
  glUniform1i(loc_index_tex_, 0);
  glUniform1i(loc_palette_tex_, 1);
  glUniform1i(loc_mode_, 0);

  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_1D, palette_tex_.get());
  glBindVertexArray(quad_vao_.get());
  glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_.get());

  IMinimapDataSource *source =
      params.data_source ? params.data_source : data_source_;
  if (source) {
    const int clamped_zoom = std::clamp(params.zoom_step, 0, NUM_ZOOM_STEPS - 1);
    const int16_t clamped_floor = std::clamp<int16_t>(
        params.floor, Config::Map::MIN_FLOOR, Config::Map::MAX_FLOOR);
    const double tpp = kZoomFactors[static_cast<size_t>(clamped_zoom)];
    const VisibleWorldRect vis = computeVisibleWorldRect(
        params.center_x, params.center_y, view_width, view_height, tpp);
    const FloorRange range = FloorIterator::calculateRangeWithToggle(
        clamped_floor, params.show_all_floors, params.floor_visibility_mode);
    const bool use_overview = tpp >= OVERVIEW_THRESHOLD_TPP;
    const Domain::ChunkedMap *chunked_map = source->getChunkedMap();
    const Services::ClientDataService *client_data = source->getClientData();
    const uint64_t map_key = source->getMapKey();

    for (int z = range.start_z; z >= clamped_floor; --z) {
      if (z == clamped_floor && params.show_all_floors &&
          clamped_floor < range.start_z) {
        drawShadeOverlay(view_width, view_height);
      }
      if (chunked_map) {
        renderFloorChunked(*chunked_map, client_data, map_key,
                           static_cast<int16_t>(z), vis, tpp, use_overview,
                           params.allow_dirty_refresh);
      } else {
        renderFloorFallback(*source, view_width, view_height,
                            static_cast<int16_t>(z), vis, tpp);
      }
    }
  }
  return target.isValid();
}

void MinimapRenderer::renderFrame(bool allow_dirty_refresh) {
  (void)renderIntoTarget(render_target_, view_width_, view_height_,
                         RenderViewParams{
                             .data_source = data_source_,
                             .center_x = center_x_,
                             .center_y = center_y_,
                             .floor = floor_,
                             .zoom_step = zoom_step_,
                             .show_all_floors = show_all_floors_,
                             .floor_visibility_mode = floor_visibility_mode_,
                             .allow_dirty_refresh = allow_dirty_refresh,
                         });
}

bool MinimapRenderer::renderViewTo(RenderTarget &target, int view_width,
                                   int view_height,
                                   const RenderViewParams &params) {
  return renderIntoTarget(target, view_width, view_height, params);
}

void MinimapRenderer::update(int view_width, int view_height) {
  if (view_width <= 0 || view_height <= 0) {
    return;
  }
  const bool size_changed =
      (view_width != view_width_ || view_height != view_height_);
  if (size_changed) {
    view_width_ = view_width;
    view_height_ = view_height;
    view_dirty_ = true;
  }

  const auto now = std::chrono::steady_clock::now();
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              now - last_dirty_sync_)
                              .count();
  const bool dirty_tick =
      (last_dirty_sync_.time_since_epoch().count() == 0) ||
      (elapsed_ms >= update_delay_ms_);

  if (!view_dirty_ && !dirty_tick) {
    return;
  }
  if (dirty_tick) {
    last_dirty_sync_ = now;
  }
  renderFrame(dirty_tick);
  view_dirty_ = false;
}

bool MinimapRenderer::captureCleanRgba(std::vector<uint8_t> &out_rgba,
                                       int &out_w, int &out_h) {
  if (view_width_ <= 0 || view_height_ <= 0) {
    return false;
  }
  last_dirty_sync_ = std::chrono::steady_clock::now();
  renderFrame(true);
  view_dirty_ = false;
  if (!render_target_.isValid()) {
    return false;
  }

  out_w = render_target_.getWidth();
  out_h = render_target_.getHeight();
  out_rgba.resize(static_cast<size_t>(out_w) * out_h * 4u);

  GLint prev_fbo = 0;
  GLint prev_align = 4;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
  glGetIntegerv(GL_PACK_ALIGNMENT, &prev_align);
  render_target_.bind();
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, out_w, out_h, GL_RGBA, GL_UNSIGNED_BYTE, out_rgba.data());
  glPixelStorei(GL_PACK_ALIGNMENT, prev_align);
  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
  return true;
}

void MinimapRenderer::forgetMap(uint64_t map_key) {
  page_cache_.evictMap(map_key);
  overview_cache_.evictMap(map_key);
}

void MinimapRenderer::releaseGpuResources() {
  page_cache_.clear();
  overview_cache_.clear();
  fallback_tex_.reset();
  palette_tex_.reset();
  quad_vao_.reset();
  quad_vbo_.reset();
  shader_.reset();
  render_target_ = RenderTarget{};
  view_width_ = 0;
  view_height_ = 0;
  view_dirty_ = true;
}

} // namespace Rendering
} // namespace MapEditor
