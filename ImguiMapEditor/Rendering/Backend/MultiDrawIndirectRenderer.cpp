#include "Rendering/Backend/MultiDrawIndirectRenderer.h"
#include <algorithm>
#include <cstring>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace Rendering {

MultiDrawIndirectRenderer::MultiDrawIndirectRenderer() {
    commands_.reserve(MAX_COMMANDS);
}

MultiDrawIndirectRenderer::~MultiDrawIndirectRenderer() {
    cleanup();
}

MultiDrawIndirectRenderer::MultiDrawIndirectRenderer(MultiDrawIndirectRenderer&& other) noexcept
    : commands_(std::move(other.commands_))
    , command_buffer_(other.command_buffer_)
    , mapped_ptr_(other.mapped_ptr_)
    , gpu_capacity_(other.gpu_capacity_)
    , ring_cursor_(other.ring_cursor_)
    , last_draw_offset_(other.last_draw_offset_)
    , available_(other.available_)
    , initialized_(other.initialized_)
{
    other.command_buffer_ = 0;
    other.mapped_ptr_ = nullptr;
    other.gpu_capacity_ = 0;
    other.ring_cursor_ = 0;
    other.last_draw_offset_ = 0;
    other.available_ = false;
    other.initialized_ = false;
}

MultiDrawIndirectRenderer& MultiDrawIndirectRenderer::operator=(MultiDrawIndirectRenderer&& other) noexcept {
    if (this != &other) {
        cleanup();
        commands_ = std::move(other.commands_);
        command_buffer_ = other.command_buffer_;
        mapped_ptr_ = other.mapped_ptr_;
        gpu_capacity_ = other.gpu_capacity_;
        ring_cursor_ = other.ring_cursor_;
        last_draw_offset_ = other.last_draw_offset_;
        available_ = other.available_;
        initialized_ = other.initialized_;
        other.command_buffer_ = 0;
        other.mapped_ptr_ = nullptr;
        other.gpu_capacity_ = 0;
        other.ring_cursor_ = 0;
        other.last_draw_offset_ = 0;
        other.available_ = false;
        other.initialized_ = false;
    }
    return *this;
}

bool MultiDrawIndirectRenderer::initialize() {
    if (initialized_) return true;

    // Runtime-only check - function pointer is set by GLAD if GL 4.3+ is available
    // No preprocessor check needed - GLAD sets the function pointer at runtime
    available_ = (glMultiDrawElementsIndirect != nullptr);
    
    if (!available_) {
        spdlog::warn("MultiDrawIndirectRenderer: glMultiDrawElementsIndirect not available (requires GL 4.3+)");
        return false;
    }
    
    spdlog::info("MultiDrawIndirectRenderer: GL 4.3+ detected, MDI enabled");

    // Create buffer for indirect commands
    glGenBuffers(1, &command_buffer_);
    if (command_buffer_ == 0) {
        spdlog::error("MultiDrawIndirectRenderer: Failed to create command buffer");
        available_ = false;
        return false;
    }

    // Pre-allocate buffer storage (persistently mapped ring on GL 4.4+)
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, command_buffer_);
    if (glBufferStorage != nullptr && glMapBufferRange != nullptr) {
        gpu_capacity_ = std::max<size_t>(MAX_COMMANDS * 8u, 65536u);
        const GLsizeiptr bytes = static_cast<GLsizeiptr>(
            gpu_capacity_ * sizeof(DrawElementsIndirectCommand));
        constexpr GLbitfield kFlags =
            GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glBufferStorage(GL_DRAW_INDIRECT_BUFFER, bytes, nullptr, kFlags);
        mapped_ptr_ = static_cast<DrawElementsIndirectCommand*>(
            glMapBufferRange(GL_DRAW_INDIRECT_BUFFER, 0, bytes, kFlags));
        if (!mapped_ptr_) {
            glDeleteBuffers(1, &command_buffer_);
            glGenBuffers(1, &command_buffer_);
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, command_buffer_);
            gpu_capacity_ = MAX_COMMANDS;
            glBufferData(GL_DRAW_INDIRECT_BUFFER,
                         gpu_capacity_ * sizeof(DrawElementsIndirectCommand),
                         nullptr, GL_STREAM_DRAW);
        }
    } else {
        gpu_capacity_ = MAX_COMMANDS;
        glBufferData(GL_DRAW_INDIRECT_BUFFER,
                     gpu_capacity_ * sizeof(DrawElementsIndirectCommand),
                     nullptr, GL_STREAM_DRAW);
    }
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    ring_cursor_ = 0;
    last_draw_offset_ = 0;

    initialized_ = true;
    spdlog::info("MultiDrawIndirectRenderer: Initialized (max {} commands)", MAX_COMMANDS);
    
    return true;
}

void MultiDrawIndirectRenderer::cleanup() {
    if (command_buffer_ != 0) {
        if (mapped_ptr_ != nullptr) {
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, command_buffer_);
            glUnmapBuffer(GL_DRAW_INDIRECT_BUFFER);
            glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
            mapped_ptr_ = nullptr;
        }
        glDeleteBuffers(1, &command_buffer_);
        command_buffer_ = 0;
    }
    commands_.clear();
    gpu_capacity_ = 0;
    ring_cursor_ = 0;
    last_draw_offset_ = 0;
    initialized_ = false;
}

void MultiDrawIndirectRenderer::clear() {
    commands_.clear();
}

void MultiDrawIndirectRenderer::addDrawCommand(GLuint count, GLuint instanceCount,
                                                GLuint firstIndex, GLuint baseVertex,
                                                GLuint baseInstance) {
    if (instanceCount == 0) return;  // Skip empty draws

    DrawElementsIndirectCommand cmd;
    cmd.count = count;
    cmd.instanceCount = instanceCount;
    cmd.firstIndex = firstIndex;
    cmd.baseVertex = baseVertex;
    cmd.baseInstance = baseInstance;

    commands_.push_back(cmd);
}

void MultiDrawIndirectRenderer::upload() {
    if (commands_.empty() || !initialized_) return;

    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, command_buffer_);
    const size_t n = commands_.size();
    if (mapped_ptr_ != nullptr && n <= gpu_capacity_) {
        if (ring_cursor_ + n > gpu_capacity_) {
            ring_cursor_ = 0;
        }
        last_draw_offset_ = ring_cursor_;
        std::memcpy(mapped_ptr_ + ring_cursor_, commands_.data(),
                    n * sizeof(DrawElementsIndirectCommand));
        ring_cursor_ += n;
        return;
    }

    last_draw_offset_ = 0;
    if (mapped_ptr_ != nullptr) {
        // Cannot call glBufferData on an immutable glBufferStorage buffer;
        // unmap and recreate as a resizable buffer if commands ever exceed ring capacity.
        glUnmapBuffer(GL_DRAW_INDIRECT_BUFFER);
        mapped_ptr_ = nullptr;
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        glDeleteBuffers(1, &command_buffer_);
        glGenBuffers(1, &command_buffer_);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, command_buffer_);
    }
    if (n > gpu_capacity_) {
        gpu_capacity_ = std::max(n, gpu_capacity_ * 2u);
    }
    // Orphan previous storage to avoid pipeline stalls on GL 4.3 fallback
    glBufferData(GL_DRAW_INDIRECT_BUFFER,
                 gpu_capacity_ * sizeof(DrawElementsIndirectCommand),
                 nullptr, GL_STREAM_DRAW);
    glBufferSubData(GL_DRAW_INDIRECT_BUFFER, 0,
                    n * sizeof(DrawElementsIndirectCommand),
                    commands_.data());
    // Keep buffer bound for execute()
}

void MultiDrawIndirectRenderer::execute() {
    if (commands_.empty() || !available_ || !initialized_) return;

    // Buffer should still be bound from upload()
    const auto byte_offset = static_cast<uintptr_t>(
        last_draw_offset_ * sizeof(DrawElementsIndirectCommand));
    glMultiDrawElementsIndirect(GL_TRIANGLES, GL_UNSIGNED_INT,
                                reinterpret_cast<const void*>(byte_offset),
                                static_cast<GLsizei>(commands_.size()),
                                sizeof(DrawElementsIndirectCommand));
}

} // namespace Rendering  
} // namespace MapEditor
