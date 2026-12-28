#include "Rendering/Backend/RingBuffer.h"
#include <spdlog/spdlog.h>
#include <cstring>

namespace MapEditor {
namespace Rendering {

RingBuffer::~RingBuffer() {
    cleanup();
}

RingBuffer::RingBuffer(RingBuffer&& other) noexcept
    : buffer_(std::move(other.buffer_))
    , mapped_ptr_(other.mapped_ptr_)
    , element_size_(other.element_size_)
    , max_elements_(other.max_elements_)
    , section_size_(other.section_size_)
    , current_section_(other.current_section_)
    , use_persistent_mapping_(other.use_persistent_mapping_)
    , initialized_(other.initialized_)
{
    for (size_t i = 0; i < BUFFER_COUNT; ++i) {
        fences_[i] = std::move(other.fences_[i]);
    }
    other.mapped_ptr_ = nullptr;
    other.initialized_ = false;
}

RingBuffer& RingBuffer::operator=(RingBuffer&& other) noexcept {
    if (this != &other) {
        cleanup();
        buffer_ = std::move(other.buffer_);
        mapped_ptr_ = other.mapped_ptr_;
        for (size_t i = 0; i < BUFFER_COUNT; ++i) {
            fences_[i] = std::move(other.fences_[i]);
        }
        element_size_ = other.element_size_;
        max_elements_ = other.max_elements_;
        section_size_ = other.section_size_;
        current_section_ = other.current_section_;
        use_persistent_mapping_ = other.use_persistent_mapping_;
        initialized_ = other.initialized_;
        
        other.mapped_ptr_ = nullptr;
        other.initialized_ = false;
    }
    return *this;
}

bool RingBuffer::initialize(size_t element_size, size_t max_elements) {
    if (initialized_) {
        spdlog::warn("RingBuffer::initialize called on already-initialized buffer");
        return true;
    }

    element_size_ = element_size;
    max_elements_ = max_elements;
    section_size_ = element_size * max_elements;
    current_section_ = 0;
    mapped_ptr_ = nullptr;
    use_persistent_mapping_ = false;

    // Create buffer using RAII handle
    buffer_.create();
    if (!buffer_.isValid()) {
        spdlog::error("RingBuffer: Failed to generate buffer");
        return false;
    }

    glBindBuffer(GL_ARRAY_BUFFER, buffer_.get());

    bool has_buffer_storage = false;
#ifdef GLAD_GL_VERSION_4_4
    has_buffer_storage = (GLAD_GL_VERSION_4_4 != 0);
#endif
#ifdef GLAD_GL_ARB_buffer_storage
    has_buffer_storage =
        has_buffer_storage || (GLAD_GL_ARB_buffer_storage != 0);
#endif
    has_buffer_storage = has_buffer_storage &&
                         (glBufferStorage != nullptr) &&
                         (glMapBufferRange != nullptr);

    if (has_buffer_storage) {
        // GL 4.4+ persistent coherent mapping (3 sections)
        const size_t total_size = section_size_ * BUFFER_COUNT;
        const GLbitfield storage_flags = GL_MAP_WRITE_BIT |
                                         GL_MAP_PERSISTENT_BIT |
                                         GL_MAP_COHERENT_BIT;

        glBufferStorage(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(total_size), nullptr, storage_flags);
        mapped_ptr_ = glMapBufferRange(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(total_size), storage_flags);

        if (mapped_ptr_) {
            use_persistent_mapping_ = true;
            spdlog::info("RingBuffer: Using persistent mapping ({} bytes x {} sections)",
                        section_size_, BUFFER_COUNT);
        } else {
            spdlog::warn("RingBuffer: Persistent mapping failed, falling back to buffer orphaning");
            while (glGetError() != GL_NO_ERROR) {}
            glBindBuffer(GL_ARRAY_BUFFER, 0);
            buffer_.reset();
            buffer_.create();
            if (!buffer_.isValid()) {
                spdlog::error("RingBuffer: Failed to recreate fallback buffer");
                return false;
            }
            glBindBuffer(GL_ARRAY_BUFFER, buffer_.get());
        }
    }

    if (!use_persistent_mapping_) {
        // GL 3.3 fallback: single mutable buffer updated via orphaning + glMapBufferRange
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(section_size_), nullptr, GL_STREAM_DRAW);
        spdlog::info("RingBuffer: Using GL 3.3 buffer-orphaning fallback ({} bytes)", section_size_);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);

    initialized_ = true;
    return true;
}

void RingBuffer::cleanup() {
    if (!initialized_) return;

    // Reset fences (SyncHandle destructor handles glDeleteSync)
    for (size_t i = 0; i < BUFFER_COUNT; ++i) {
        fences_[i].reset();
    }

    // Unmap if persistently mapped
    if (mapped_ptr_ && use_persistent_mapping_) {
        glBindBuffer(GL_ARRAY_BUFFER, buffer_.get());
        glUnmapBuffer(GL_ARRAY_BUFFER);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        mapped_ptr_ = nullptr;
    }

    // Reset buffer (DeferredVBOHandle destructor handles glDeleteBuffers)
    buffer_.reset();

    use_persistent_mapping_ = false;
    current_section_ = 0;
    initialized_ = false;
}

void* RingBuffer::waitAndMap(size_t count) {
    if (!initialized_ || count > max_elements_) {
        spdlog::error("RingBuffer::waitAndMap: not initialized or count too large ({} > {})",
                      count, max_elements_);
        return nullptr;
    }

    if (!use_persistent_mapping_) {
        glBindBuffer(GL_ARRAY_BUFFER, buffer_.get());
        // Orphan previous storage to avoid pipeline stalls on GL 3.3 drivers
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(section_size_), nullptr, GL_STREAM_DRAW);
        const size_t map_bytes = (count > 0) ? (count * element_size_) : section_size_;
        void* ptr = glMapBufferRange(
            GL_ARRAY_BUFFER,
            0,
            static_cast<GLsizeiptr>(map_bytes),
            GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
        if (!ptr) {
            spdlog::error("RingBuffer: glMapBufferRange fallback failed");
            return nullptr;
        }
        return ptr;
    }

    // Wait for fence on current section if it exists
    if (fences_[current_section_]) {
        // Wait with timeout - should be very fast in practice
        GLenum result = fences_[current_section_].clientWait(
            GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000);  // 1 second timeout

        if (result == GL_TIMEOUT_EXPIRED || result == GL_WAIT_FAILED) {
            spdlog::warn("RingBuffer: Fence wait timeout/failed on section {} (result: {})",
                        current_section_, (result == GL_TIMEOUT_EXPIRED ? "GL_TIMEOUT_EXPIRED" : "GL_WAIT_FAILED"));

            // [UB FIX] Do NOT proceed if GPU is still reading!
            // Writing to mapped memory while GPU reads it is Undefined Behavior.
            // Return nullptr so the caller skips this batch.
            return nullptr;
        }

        // Reset the fence (SyncHandle handles cleanup)
        fences_[current_section_].reset();
    }

    // Return pointer to current section
    return static_cast<char*>(mapped_ptr_) + (current_section_ * section_size_);
}

void RingBuffer::finishWrite() {
    if (!initialized_ || use_persistent_mapping_) {
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, buffer_.get());
    glUnmapBuffer(GL_ARRAY_BUFFER);
}

void RingBuffer::signalFinished() {
    if (!initialized_ || !use_persistent_mapping_) return;

    // Insert fence for this section (SyncHandle takes ownership)
    fences_[current_section_].reset(glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0));

    // Advance to next section
    current_section_ = (current_section_ + 1) % BUFFER_COUNT;
}

size_t RingBuffer::getCurrentSectionOffset() const {
    return use_persistent_mapping_ ? (current_section_ * section_size_) : 0;
}

} // namespace Rendering
} // namespace MapEditor
