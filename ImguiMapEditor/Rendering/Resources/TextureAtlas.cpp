#include "Rendering/Resources/TextureAtlas.h"
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>
#include <vector>

namespace MapEditor {
namespace Rendering {

namespace {

// Temporarily unbinds GL_PIXEL_UNPACK_BUFFER so texture storage allocation
// (glTexImage3D with nullptr) and CPU-pointer uploads (fallback layer copy)
// are not misinterpreted as PBO offsets when called during PBO upload.
class ScopedPixelUnpackBufferUnbind {
public:
  ScopedPixelUnpackBufferUnbind() {
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &prev_pbo_);
    if (prev_pbo_ != 0) {
      glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }
  }

  ~ScopedPixelUnpackBufferUnbind() {
    if (prev_pbo_ != 0) {
      glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(prev_pbo_));
    }
  }

  ScopedPixelUnpackBufferUnbind(const ScopedPixelUnpackBufferUnbind &) = delete;
  ScopedPixelUnpackBufferUnbind &
  operator=(const ScopedPixelUnpackBufferUnbind &) = delete;

private:
  GLint prev_pbo_ = 0;
};

} // namespace

TextureAtlas::TextureAtlas() = default;

TextureAtlas::~TextureAtlas() { release(); }

TextureAtlas::TextureAtlas(TextureAtlas &&other) noexcept
    : texture_id_(other.texture_id_),
      allocated_layers_(other.allocated_layers_),
      max_layers_(other.max_layers_), version_(other.version_),
      shelf_allocator_(std::move(other.shelf_allocator_)) {
  other.texture_id_ = 0;
  other.allocated_layers_ = 0;
  other.max_layers_ = MAX_LAYERS;
  other.version_ = 0;
  other.shelf_allocator_.reset(other.max_layers_);
}

TextureAtlas &TextureAtlas::operator=(TextureAtlas &&other) noexcept {
  if (this != &other) {
    release();
    texture_id_ = other.texture_id_;
    allocated_layers_ = other.allocated_layers_;
    max_layers_ = other.max_layers_;
    version_ = other.version_;
    shelf_allocator_ = std::move(other.shelf_allocator_);

    other.texture_id_ = 0;
    other.allocated_layers_ = 0;
    other.max_layers_ = MAX_LAYERS;
    other.version_ = 0;
    other.shelf_allocator_.reset(other.max_layers_);
  }
  return *this;
}

bool TextureAtlas::initialize(int initial_layers) {
  if (texture_id_ != 0) {
    return true; // Already initialized
  }

  GLint gl_max_layers = 0;
  glGetIntegerv(GL_MAX_ARRAY_TEXTURE_LAYERS, &gl_max_layers);
  if (gl_max_layers > 0) {
    max_layers_ = std::min(static_cast<int>(gl_max_layers), MAX_LAYERS);
  } else {
    max_layers_ = MAX_LAYERS;
  }

  initial_layers = std::clamp(initial_layers, 1, max_layers_);

  glGenTextures(1, &texture_id_);
  if (texture_id_ == 0) {
    spdlog::error("TextureAtlas: Failed to generate texture");
    return false;
  }

  glBindTexture(GL_TEXTURE_2D_ARRAY, texture_id_);

  // Set texture parameters
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  // Allocate texture array storage (ensure no PBO is bound for nullptr data)
  {
    ScopedPixelUnpackBufferUnbind pbo_guard;
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, ATLAS_SIZE, ATLAS_SIZE,
                 initial_layers, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    GLubyte clear_val[4] = {0, 0, 0, 0};
    if (glClearTexSubImage) {
      glClearTexSubImage(texture_id_, 0, 0, 0, 0, ATLAS_SIZE, ATLAS_SIZE,
                         initial_layers, GL_RGBA, GL_UNSIGNED_BYTE, clear_val);
    }
  }

  glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

  allocated_layers_ = initial_layers;
  shelf_allocator_.reset(max_layers_);

  spdlog::info("TextureAtlas created: {}x{} x {} pre-allocated layers (max {}), id={}",
               ATLAS_SIZE, ATLAS_SIZE, initial_layers, max_layers_, texture_id_);
  return true;
}

int TextureAtlas::addLayer(AtlasShelfAllocator::LayerRole role) {
  const int current_layers = shelf_allocator_.layerCount();
  if (current_layers >= max_layers_) {
    spdlog::error("TextureAtlas: Max layers ({}) reached", max_layers_);
    return -1;
  }

  // Only reallocate GPU storage once active layers exhaust pre-allocated storage
  if (current_layers >= allocated_layers_) {
    int new_allocated = std::min(allocated_layers_ * 2, max_layers_);
    if (new_allocated <= allocated_layers_) {
      spdlog::error("TextureAtlas: Cannot expand beyond max layers ({})",
                    max_layers_);
      return -1;
    }

    spdlog::warn(
        "TextureAtlas: EXPANSION TRIGGERED! {} -> {} layers (old_texture={})",
        allocated_layers_, new_allocated, texture_id_);

    // Ensure GL_PIXEL_UNPACK_BUFFER is unbound for glTexImage3D(..., nullptr),
    // fallback CPU-side glTexSubImage3D, and glClearTexSubImage, then restore.
    ScopedPixelUnpackBufferUnbind pbo_guard;

    // Create new larger texture array
    GLuint old_texture = texture_id_;
    GLuint new_texture = 0;
    glGenTextures(1, &new_texture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, new_texture);

    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, ATLAS_SIZE, ATLAS_SIZE,
                 new_allocated, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
      spdlog::error("TextureAtlas: glTexImage3D failed with GL error 0x{:04X}",
                    err);
      glDeleteTextures(1, &new_texture);
      glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
      return -1;
    }

    // Copy existing layers to new texture using glCopyImageSubData (GL 4.3+)
    if (glCopyImageSubData) {
      glCopyImageSubData(texture_id_, GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0,
                         new_texture, GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0,
                         ATLAS_SIZE, ATLAS_SIZE, allocated_layers_);
      err = glGetError();
      if (err != GL_NO_ERROR) {
        spdlog::error(
            "TextureAtlas: glCopyImageSubData failed with GL error 0x{:04X}",
            err);
      }
    } else {
      static constexpr int RGBA_CHANNELS = 4;
      size_t layer_size =
          static_cast<size_t>(ATLAS_SIZE) * ATLAS_SIZE * RGBA_CHANNELS;
      std::vector<uint8_t> buffer(layer_size);

      GLuint fbo = 0;
      glGenFramebuffers(1, &fbo);
      glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);

      for (int layer = 0; layer < allocated_layers_; ++layer) {
        glFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                  texture_id_, 0, layer);

        GLenum status = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
          spdlog::error("TextureAtlas: FBO incomplete for layer {} (status "
                        "0x{:04X})",
                        layer, status);
          continue;
        }

        glReadPixels(0, 0, ATLAS_SIZE, ATLAS_SIZE, GL_RGBA, GL_UNSIGNED_BYTE,
                     buffer.data());

        glBindTexture(GL_TEXTURE_2D_ARRAY, new_texture);
        glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, layer, ATLAS_SIZE,
                        ATLAS_SIZE, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                        buffer.data());
      }

      glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
      glDeleteFramebuffers(1, &fbo);
    }

    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);

    GLubyte clear_val[4] = {0, 0, 0, 0};
    if (glClearTexSubImage) {
      glClearTexSubImage(new_texture, 0, 0, 0, allocated_layers_,
                         ATLAS_SIZE, ATLAS_SIZE,
                         new_allocated - allocated_layers_,
                         GL_RGBA, GL_UNSIGNED_BYTE, clear_val);
    }

    glFinish();

    glDeleteTextures(1, &texture_id_);
    texture_id_ = new_texture;
    allocated_layers_ = new_allocated;
    version_++;
    if (batch_upload_bound_) {
      glBindTexture(GL_TEXTURE_2D_ARRAY, texture_id_);
    }

    spdlog::warn("TextureAtlas: Expanded to {} layers (old_tex={}, new_tex={}, "
                 "version={})",
                 new_allocated, old_texture, new_texture, version_);
  }

  const std::optional<int> new_layer = shelf_allocator_.addLayer(role);
  if (!new_layer.has_value()) {
    return -1;
  }

  spdlog::debug(
      "TextureAtlas::addLayer complete - layer={}, active_layers={}, allocated={}",
      *new_layer, shelf_allocator_.layerCount(), allocated_layers_);
  return *new_layer;
}

std::optional<AtlasRegion>
TextureAtlas::allocateAndUploadRegion(int pixel_width, int pixel_height,
                                      const uint8_t *data_ptr) {
  int slot_width = 0;
  int slot_height = 0;
  if (!AtlasShelfAllocator::validateDimensions(pixel_width, pixel_height,
                                                 slot_width, slot_height)) {
    spdlog::error("TextureAtlas: unsupported sprite dimensions {}x{}",
                  pixel_width, pixel_height);
    return std::nullopt;
  }

  auto placement =
      shelf_allocator_.tryAllocateExisting(slot_width, slot_height);
  if (!placement) {
    const auto role = (slot_width == 1 && slot_height == 1)
                          ? AtlasShelfAllocator::LayerRole::Uniform1x1
                          : AtlasShelfAllocator::LayerRole::MultiCellShelf;
    const int new_layer = addLayer(role);
    if (new_layer < 0) {
      return std::nullopt;
    }
    placement =
        shelf_allocator_.allocateInNewLayer(new_layer, slot_width, slot_height);
    if (!placement) {
      return std::nullopt;
    }
  }

  const int pixel_x = placement->slot_x * AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int pixel_y = placement->slot_y * AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int layer = placement->layer;

  if (!batch_upload_bound_) {
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture_id_);
  }
  glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, pixel_x, pixel_y, layer, pixel_width,
                  pixel_height, 1, GL_RGBA, GL_UNSIGNED_BYTE, data_ptr);
  if (!batch_upload_bound_) {
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
  }

  // Exact un-inset normalized UV bounds; half-texel clamping is applied in
  // the fragment shaders via clampToSprite().
  AtlasRegion region;
  region.atlas_index = static_cast<uint32_t>(layer);
  region.pixel_x = pixel_x;
  region.pixel_y = pixel_y;
  region.pixel_width = pixel_width;
  region.pixel_height = pixel_height;
  region.slot_width = slot_width;
  region.slot_height = slot_height;
  region.u_min = static_cast<float>(pixel_x) / static_cast<float>(ATLAS_SIZE);
  region.v_min = static_cast<float>(pixel_y) / static_cast<float>(ATLAS_SIZE);
  region.u_max = static_cast<float>(pixel_x + pixel_width) /
                 static_cast<float>(ATLAS_SIZE);
  region.v_max = static_cast<float>(pixel_y + pixel_height) /
                 static_cast<float>(ATLAS_SIZE);

  return region;
}

std::optional<AtlasRegion> TextureAtlas::addSprite(const uint8_t *rgba_data,
                                                   int pixel_width,
                                                   int pixel_height) {
  if (!isValid()) {
    spdlog::error("TextureAtlas::addSprite called on uninitialized atlas");
    return std::nullopt;
  }
  if (!rgba_data) {
    spdlog::error("TextureAtlas::addSprite called with null data");
    return std::nullopt;
  }
  return allocateAndUploadRegion(pixel_width, pixel_height, rgba_data);
}

std::optional<AtlasRegion>
TextureAtlas::addSpriteFromPBO(const uint8_t *pbo_offset, int pixel_width,
                               int pixel_height) {
  if (!isValid()) {
    spdlog::error(
        "TextureAtlas::addSpriteFromPBO called on uninitialized atlas");
    return std::nullopt;
  }
  return allocateAndUploadRegion(pixel_width, pixel_height, pbo_offset);
}

void TextureAtlas::freeSlot(const AtlasRegion &region) {
  if (region.atlas_index == AtlasRegion::INVALID_SENTINEL ||
      region.pixel_x < 0 || region.pixel_y < 0 ||
      region.pixel_x % AtlasShelfAllocator::BASE_SLOT_SIZE != 0 ||
      region.pixel_y % AtlasShelfAllocator::BASE_SLOT_SIZE != 0) {
    return;
  }

  const int slot_x = region.pixel_x / AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int slot_y = region.pixel_y / AtlasShelfAllocator::BASE_SLOT_SIZE;
  const int layer = static_cast<int>(region.atlas_index);
  const int slot_width = std::max(1, region.slot_width);
  const int slot_height = std::max(1, region.slot_height);
  shelf_allocator_.free(layer, slot_x, slot_y, slot_width, slot_height);
}

void TextureAtlas::beginBatchUpload() {
  if (texture_id_ != 0 && !batch_upload_bound_) {
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture_id_);
    batch_upload_bound_ = true;
  }
}

void TextureAtlas::endBatchUpload() {
  if (batch_upload_bound_) {
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    batch_upload_bound_ = false;
  }
}

void TextureAtlas::bind(uint32_t slot) const {
  glActiveTexture(GL_TEXTURE0 + slot);
  glBindTexture(GL_TEXTURE_2D_ARRAY, texture_id_);
}

void TextureAtlas::unbind() const { glBindTexture(GL_TEXTURE_2D_ARRAY, 0); }

void TextureAtlas::release() {
  if (texture_id_ != 0) {
    glDeleteTextures(1, &texture_id_);
    texture_id_ = 0;
  }
  allocated_layers_ = 0;
  max_layers_ = MAX_LAYERS;
  batch_upload_bound_ = false;
  shelf_allocator_.reset(max_layers_);
}

} // namespace Rendering
} // namespace MapEditor
