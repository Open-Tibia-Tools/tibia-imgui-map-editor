#include "HistoryBuffer.h"
#include <boost/circular_buffer.hpp>
#include <spdlog/spdlog.h>

namespace MapEditor::Domain::History {

struct HistoryBuffer::Impl {
    explicit Impl(size_t capacity) : entries(capacity) {}
    boost::circular_buffer<std::unique_ptr<HistoryEntry>> entries;
};

HistoryBuffer::HistoryBuffer(const HistoryConfig& config)
    : impl_(std::make_unique<Impl>(config.max_entries))
    , config_(config) {
}

HistoryBuffer::~HistoryBuffer() = default;
HistoryBuffer::HistoryBuffer(HistoryBuffer&& other) noexcept
    : impl_(std::move(other.impl_))
    , current_index_(other.current_index_)
    , config_(other.config_)
    , current_memory_(other.current_memory_)
    , next_revision_id_(other.next_revision_id_)
    , base_revision_id_(other.base_revision_id_)
    , saved_revision_id_(other.saved_revision_id_) {
    other.current_index_ = 0u;
    other.current_memory_ = 0u;
    other.base_revision_id_ = other.next_revision_id_;
    other.saved_revision_id_.reset();
}

HistoryBuffer& HistoryBuffer::operator=(HistoryBuffer&& other) noexcept {
    if (this != &other) {
        impl_ = std::move(other.impl_);
        current_index_ = other.current_index_;
        config_ = other.config_;
        current_memory_ = other.current_memory_;
        next_revision_id_ = other.next_revision_id_;
        base_revision_id_ = other.base_revision_id_;
        saved_revision_id_ = other.saved_revision_id_;
        other.current_index_ = 0u;
        other.current_memory_ = 0u;
        other.base_revision_id_ = other.next_revision_id_;
        other.saved_revision_id_.reset();
    }
    return *this;
}

bool HistoryBuffer::canRedo() const {
    return impl_ && current_index_ < impl_->entries.size();
}

size_t HistoryBuffer::size() const {
    return impl_ ? impl_->entries.size() : 0u;
}

void HistoryBuffer::push(std::unique_ptr<HistoryEntry> entry) {
    if (!impl_ || !entry || !entry->hasChanges()) {
        return;
    }
    
    // Compress the entry into 256 KiB LZ4 blocks
    entry->compress();
    
    // Truncate any redo entries ahead of current_index_. Revision IDs are
    // strictly monotonic, so any save-point in the discarded redo tail satisfies
    // *saved_revision_id_ > head_rev.
    if (current_index_ < impl_->entries.size()) {
        const uint64_t head_rev = currentRevisionId();
        if (saved_revision_id_.has_value() && *saved_revision_id_ > head_rev) {
            invalidateSavePoint();
        }
        while (impl_->entries.size() > current_index_) {
            current_memory_ -= impl_->entries.back()->memsize();
            impl_->entries.pop_back();
        }
    }

    const uint64_t assigned_rev = next_revision_id_++;
    entry->setRevisionId(assigned_rev);

    if (impl_->entries.capacity() == 0u) {
        base_revision_id_ = assigned_rev;
        if (saved_revision_id_.has_value() &&
            *saved_revision_id_ < base_revision_id_) {
            invalidateSavePoint();
        }
        return;
    }
    
    // Track memory
    const size_t entry_size = entry->memsize();
    current_memory_ += entry_size;
    
    // Handle capacity limit manually to prevent memory tracking leaks and index shifting mismatches
    if (impl_->entries.full()) {
        evictOldestEntry();
    }
    
    // Add new entry
    impl_->entries.push_back(std::move(entry));
    current_index_ = impl_->entries.size();
    
    // Trim if over memory limit
    trimToMemoryLimit();
    
    spdlog::debug("[History] Pushed entry rev={}, {} entries, {} bytes",
                  assigned_rev, impl_->entries.size(), current_memory_);
}

HistoryEntry* HistoryBuffer::moveBack() {
    if (!canUndo()) {
        return nullptr;
    }
    
    --current_index_;
    return impl_->entries[current_index_].get();
}

HistoryEntry* HistoryBuffer::moveForward() {
    if (!canRedo()) {
        return nullptr;
    }
    
    HistoryEntry* entry = impl_->entries[current_index_].get();
    ++current_index_;
    return entry;
}

std::string HistoryBuffer::getUndoDescription() const {
    if (!canUndo()) {
        return "";
    }
    return impl_->entries[current_index_ - 1]->getDescription();
}

std::optional<ActionType> HistoryBuffer::getUndoActionType() const noexcept {
    if (!canUndo()) {
        return std::nullopt;
    }
    return impl_->entries[current_index_ - 1]->getType();
}

std::string HistoryBuffer::getRedoDescription() const {
    if (!canRedo()) {
        return "";
    }
    return impl_->entries[current_index_]->getDescription();
}

void HistoryBuffer::clear() {
    if (impl_) {
        impl_->entries.clear();
    }
    current_index_ = 0u;
    current_memory_ = 0u;
    base_revision_id_ = next_revision_id_++;
    invalidateSavePoint();
}

uint64_t HistoryBuffer::currentRevisionId() const noexcept {
    if (current_index_ == 0u) {
        return base_revision_id_;
    }
    return impl_->entries[current_index_ - 1u]->getRevisionId();
}

void HistoryBuffer::markSavePoint() noexcept {
    saved_revision_id_ = currentRevisionId();
}

bool HistoryBuffer::isAtSavePoint() const noexcept {
    return saved_revision_id_.has_value() &&
           currentRevisionId() == *saved_revision_id_;
}

void HistoryBuffer::invalidateSavePoint() noexcept {
    saved_revision_id_.reset();
}

void HistoryBuffer::evictOldestEntry() {
    if (impl_->entries.empty()) {
        return;
    }
    const uint64_t evicted_rev = impl_->entries.front()->getRevisionId();
    const size_t oldest_size = impl_->entries.front()->memsize();
    impl_->entries.pop_front();
    current_memory_ -= oldest_size;
    if (current_index_ > 0u) {
        --current_index_;
    }
    base_revision_id_ = evicted_rev;
    if (saved_revision_id_.has_value() &&
        *saved_revision_id_ < base_revision_id_) {
        invalidateSavePoint();
    }
}

void HistoryBuffer::trimToMemoryLimit() {
    // Remove oldest entries if over memory limit
    while (current_memory_ > config_.max_memory_bytes && !impl_->entries.empty()) {
        evictOldestEntry();
    }
}

} // namespace MapEditor::Domain::History
