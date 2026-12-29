#include "Rendering/Camera/ViewCamera.h"
#include "Core/Config.h"
#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>


namespace MapEditor::Rendering {

ViewCamera::ViewCamera() = default;

void ViewCamera::setPosition(float x, float y) {
  position_ = glm::vec2(x, y);
  updateMatrix();
}

void ViewCamera::setZoom(float zoom) {
  // Clamp to Config limits (duplicated from MapRenderer logic for safety)
  zoom_ = std::clamp(zoom, Config::Camera::MIN_ZOOM, Config::Camera::MAX_ZOOM);
  updateMatrix();
}

void ViewCamera::setFloor(int floor) {
  // [PR FIX] Use Config constants for floor limits instead of magic numbers
  floor_ = std::clamp(floor, static_cast<int>(Config::Map::MIN_FLOOR),
                      static_cast<int>(Config::Map::MAX_FLOOR));
  // Floor doesn't affect view matrix, but is part of camera state
}

void ViewCamera::setViewport(int width, int height) {
  if (width != viewport_width_ || height != viewport_height_) {
    viewport_width_ = width;
    viewport_height_ = height;
    updateMatrix();
  }
}

void ViewCamera::updateMatrix() {
  // Same logic as MapRenderer::render
  float tile_size = Config::Rendering::TILE_SIZE;

  glm::vec3 center(viewport_width_ / 2.0f, viewport_height_ / 2.0f, 0.0f);
  glm::vec3 camera_pos_px(-position_.x * tile_size, -position_.y * tile_size,
                          0.0f);

  view_matrix_ = glm::mat4(1.0f);
  view_matrix_ = glm::translate(view_matrix_, center);
  view_matrix_ = glm::scale(view_matrix_, glm::vec3(zoom_, zoom_, 1.0f));
  view_matrix_ = glm::translate(view_matrix_, camera_pos_px);
}

VisibleBounds ViewCamera::getVisibleBounds() const {
  return VisibleBounds::calculate(position_.x, position_.y, zoom_,
                                  viewport_width_, viewport_height_,
                                  Config::Rendering::TILE_SIZE);
}

} // namespace MapEditor::Rendering
