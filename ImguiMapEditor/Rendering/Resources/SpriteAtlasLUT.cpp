#include "Rendering/Resources/SpriteAtlasLUT.h"
#include "Rendering/Resources/TextureAtlas.h"
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

SpriteAtlasLUT::SpriteAtlasLUT() = default;

SpriteAtlasLUT::~SpriteAtlasLUT() { releaseResources(); }

void SpriteAtlasLUT::releaseResources() {
  if (mapped_entries_ && buffer_id_ != 0) {
    GLenum target = use_ssbo_ ? GL_SHADER_STORAGE_BUFFER : GL_TEXTURE_BUFFER;
    glBindBuffer(target, buffer_id_);
    glUnmapBuffer(target);
    glBindBuffer(target, 0);
    mapped_entries_ = nullptr;
  }
  if (texture_id_ != 0) {
    glDeleteTextures(1, &texture_id_);
    texture_id_ = 0;
  }
  if (buffer_id_ != 0) {
    glDeleteBuffers(1, &buffer_id_);
    buffer_id_ = 0;
  }
  initialized_ = false;
}

SpriteAtlasLUT::SpriteAtlasLUT(SpriteAtlasLUT &&other) noexcept
    : buffer_id_(other.buffer_id_), texture_id_(other.texture_id_),
      cpu_data_(std::move(other.cpu_data_)),
      mapped_entries_(other.mapped_entries_), use_ssbo_(other.use_ssbo_),
      force_tbo_(other.force_tbo_), initialized_(other.initialized_),
      dirty_start_(other.dirty_start_), dirty_end_(other.dirty_end_) {
  other.buffer_id_ = 0;
  other.texture_id_ = 0;
  other.mapped_entries_ = nullptr;
  other.initialized_ = false;
}

SpriteAtlasLUT &SpriteAtlasLUT::operator=(SpriteAtlasLUT &&other) noexcept {
  if (this != &other) {
    releaseResources();
    buffer_id_ = other.buffer_id_;
    texture_id_ = other.texture_id_;
    cpu_data_ = std::move(other.cpu_data_);
    mapped_entries_ = other.mapped_entries_;
    use_ssbo_ = other.use_ssbo_;
    force_tbo_ = other.force_tbo_;
    initialized_ = other.initialized_;
    dirty_start_ = other.dirty_start_;
    dirty_end_ = other.dirty_end_;

    other.buffer_id_ = 0;
    other.texture_id_ = 0;
    other.mapped_entries_ = nullptr;
    other.initialized_ = false;
  }
  return *this;
}

bool SpriteAtlasLUT::initialize() {
  if (initialized_) {
    return true;
  }

  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  use_ssbo_ = !force_tbo_ && ((major > 4) || (major == 4 && minor >= 3));
  const bool can_persistent_map =
      use_ssbo_ && ((major > 4) || (major == 4 && minor >= 4)) &&
      (glBufferStorage != nullptr) && (glMapBufferRange != nullptr);

  glGenBuffers(1, &buffer_id_);
  if (buffer_id_ == 0) {
    spdlog::error("SpriteAtlasLUT: Failed to create buffer");
    return false;
  }

  const GLenum target =
      use_ssbo_ ? GL_SHADER_STORAGE_BUFFER : GL_TEXTURE_BUFFER;
  const size_t buffer_size = static_cast<size_t>(MAX_SPRITES) * sizeof(Entry);
  glBindBuffer(target, buffer_id_);

  if (can_persistent_map) {
    const GLbitfield flags =
        GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glBufferStorage(target, static_cast<GLsizeiptr>(buffer_size), nullptr,
                    flags);
    if (glGetError() == GL_NO_ERROR) {
      mapped_entries_ = static_cast<Entry *>(
          glMapBufferRange(target, 0, static_cast<GLsizeiptr>(buffer_size),
                           flags));
      if (mapped_entries_) {
        std::memset(mapped_entries_, 0, buffer_size);
      }
    }
    if (!mapped_entries_) {
      // Drain any error from glMapBufferRange before recreating mutable buffer
      // (glBufferData on an immutable glBufferStorage buffer is GL_INVALID_OPERATION).
      while (glGetError() != GL_NO_ERROR) {
      }
      glBindBuffer(target, 0);
      glDeleteBuffers(1, &buffer_id_);
      glGenBuffers(1, &buffer_id_);
      if (buffer_id_ == 0) {
        spdlog::error("SpriteAtlasLUT: Failed to recreate fallback buffer");
        return false;
      }
      glBindBuffer(target, buffer_id_);
    }
  }

  if (!mapped_entries_) {
    cpu_data_.assign(MAX_SPRITES, Entry{});
    glBufferData(target, static_cast<GLsizeiptr>(buffer_size), cpu_data_.data(),
                 GL_DYNAMIC_DRAW);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
      spdlog::error("SpriteAtlasLUT: Buffer allocation failed ({})", err);
      glBindBuffer(target, 0);
      glDeleteBuffers(1, &buffer_id_);
      buffer_id_ = 0;
      return false;
    }
  }

  if (!use_ssbo_) {
    glGenTextures(1, &texture_id_);
    if (texture_id_ == 0) {
      spdlog::error("SpriteAtlasLUT: Failed to create TBO texture");
      glBindBuffer(target, 0);
      glDeleteBuffers(1, &buffer_id_);
      buffer_id_ = 0;
      return false;
    }
    glBindTexture(GL_TEXTURE_BUFFER, texture_id_);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, buffer_id_);
  }

  glBindBuffer(target, 0);
  initialized_ = true;

  // Mark transparent sentinel slot (valid = -1.0 -> shader discards cleanly)
  Entry transparent_entry{};
  transparent_entry.valid = -1.0f;
  if (mapped_entries_) {
    mapped_entries_[TRANSPARENT_LUT_ID] = transparent_entry;
  } else {
    cpu_data_[TRANSPARENT_LUT_ID] = transparent_entry;
    uploadEntry(TRANSPARENT_LUT_ID);
  }

  spdlog::info("SpriteAtlasLUT: GL {}.{}, mode={} ({} MB)", major, minor,
               mapped_entries_ ? "persistent-SSBO"
                               : (use_ssbo_ ? "SSBO" : "TBO"),
               buffer_size / (1024 * 1024));
  return true;
}

void SpriteAtlasLUT::stageUpdate(uint32_t sprite_id,
                                 const AtlasRegion &region) {
  if (!initialized_ || sprite_id >= MAX_SPRITES) {
    return;
  }

  Entry e;
  e.u_min = region.u_min;
  e.v_min = region.v_min;
  e.u_max = region.u_max;
  e.v_max = region.v_max;
  e.layer = static_cast<float>(region.atlas_index);
  e.valid = 1.0f;

  if (mapped_entries_) {
    mapped_entries_[sprite_id] = e;
    return;
  }

  cpu_data_[sprite_id] = e;
  dirty_start_ = std::min(dirty_start_, sprite_id);
  dirty_end_ = std::max(dirty_end_, sprite_id + 1u);
}

void SpriteAtlasLUT::flushDirty() {
  if (!initialized_ || mapped_entries_ || dirty_start_ >= dirty_end_) {
    return;
  }
  uploadRange(dirty_start_, dirty_end_ - dirty_start_);
  dirty_start_ = UINT32_MAX;
  dirty_end_ = 0;
}

void SpriteAtlasLUT::update(uint32_t sprite_id, const AtlasRegion &region) {
  if (!initialized_ || sprite_id >= MAX_SPRITES) {
    return;
  }
  Entry e;
  e.u_min = region.u_min;
  e.v_min = region.v_min;
  e.u_max = region.u_max;
  e.v_max = region.v_max;
  e.layer = static_cast<float>(region.atlas_index);
  e.valid = 1.0f;

  if (mapped_entries_) {
    mapped_entries_[sprite_id] = e;
    return;
  }
  // Do NOT expand dirty_start_/dirty_end_ for immediate single-entry uploads
  // (sentinel/outfit IDs near 2M would otherwise force a 64 MB flushDirty()).
  cpu_data_[sprite_id] = e;
  uploadEntry(sprite_id);
}

void SpriteAtlasLUT::updateBatch(
    const std::vector<std::pair<uint32_t, const AtlasRegion *>> &entries) {
  if (!initialized_ || entries.empty()) {
    return;
  }
  for (const auto &[sprite_id, region] : entries) {
    if (region) {
      stageUpdate(sprite_id, *region);
    }
  }
  flushDirty();
}

void SpriteAtlasLUT::markPlaceholder(uint32_t sprite_id) {
  if (!initialized_ || sprite_id >= MAX_SPRITES) {
    return;
  }
  if (mapped_entries_) {
    mapped_entries_[sprite_id].valid = 0.0f;
    return;
  }
  cpu_data_[sprite_id].valid = 0.0f;
  uploadEntry(sprite_id);
}

void SpriteAtlasLUT::bind(uint32_t binding_point) const {
  if (!initialized_) {
    return;
  }
  if (use_ssbo_) {
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, binding_point, buffer_id_);
  } else {
    glActiveTexture(GL_TEXTURE0 + binding_point);
    glBindTexture(GL_TEXTURE_BUFFER, texture_id_);
  }
}

void SpriteAtlasLUT::clear() {
  if (!initialized_) {
    return;
  }
  const size_t buffer_size = static_cast<size_t>(MAX_SPRITES) * sizeof(Entry);
  Entry transparent_entry{};
  transparent_entry.valid = -1.0f;
  if (mapped_entries_) {
    std::memset(mapped_entries_, 0, buffer_size);
    mapped_entries_[TRANSPARENT_LUT_ID] = transparent_entry;
    return;
  }
  std::fill(cpu_data_.begin(), cpu_data_.end(), Entry{});
  cpu_data_[TRANSPARENT_LUT_ID] = transparent_entry;
  GLenum target = use_ssbo_ ? GL_SHADER_STORAGE_BUFFER : GL_TEXTURE_BUFFER;
  glBindBuffer(target, buffer_id_);
  glBufferSubData(target, 0, static_cast<GLsizeiptr>(buffer_size),
                  cpu_data_.data());
  glBindBuffer(target, 0);
  dirty_start_ = UINT32_MAX;
  dirty_end_ = 0;
}

void SpriteAtlasLUT::uploadEntry(uint32_t sprite_id) {
  if (!initialized_ || mapped_entries_ || sprite_id >= MAX_SPRITES) {
    return;
  }
  GLenum target = use_ssbo_ ? GL_SHADER_STORAGE_BUFFER : GL_TEXTURE_BUFFER;
  glBindBuffer(target, buffer_id_);
  glBufferSubData(target, static_cast<GLintptr>(sprite_id * sizeof(Entry)),
                  sizeof(Entry), &cpu_data_[sprite_id]);
  glBindBuffer(target, 0);
}

void SpriteAtlasLUT::uploadRange(uint32_t start_id, uint32_t count) {
  if (!initialized_ || mapped_entries_ || start_id >= MAX_SPRITES) {
    return;
  }
  count = std::min(count, MAX_SPRITES - start_id);
  GLenum target = use_ssbo_ ? GL_SHADER_STORAGE_BUFFER : GL_TEXTURE_BUFFER;
  glBindBuffer(target, buffer_id_);
  glBufferSubData(target, static_cast<GLintptr>(start_id * sizeof(Entry)),
                  static_cast<GLsizeiptr>(count * sizeof(Entry)),
                  &cpu_data_[start_id]);
  glBindBuffer(target, 0);
}

} // namespace Rendering
} // namespace MapEditor
