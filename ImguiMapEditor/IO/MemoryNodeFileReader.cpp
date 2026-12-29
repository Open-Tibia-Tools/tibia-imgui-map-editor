#include "NodeFileReader.h"
#include <cassert>
#include <span>

namespace MapEditor::IO {

MemoryNodeFileReadHandle::MemoryNodeFileReadHandle(
    std::span<const uint8_t> data,
    const std::vector<std::string>& acceptable_identifiers) {
    assign(data, acceptable_identifiers);
}

MemoryNodeFileReadHandle::MemoryNodeFileReadHandle(
    const uint8_t* data,
    size_t size,
    const std::vector<std::string>& acceptable_identifiers) {
    assign(data, size, acceptable_identifiers);
}

MemoryNodeFileReadHandle::~MemoryNodeFileReadHandle() {
    recycleNode(std::move(root_node_));
    cache_ = nullptr;
}

void MemoryNodeFileReadHandle::assign(
    std::span<const uint8_t> data,
    const std::vector<std::string>& acceptable_identifiers) {
    assign(data.data(), data.size(), acceptable_identifiers);
}

void MemoryNodeFileReadHandle::assign(
    const uint8_t* data,
    size_t size,
    const std::vector<std::string>& acceptable_identifiers) {
    recycleNode(std::move(root_node_));
    last_was_start_ = false;
    error_code_ = NodeFileError::None;
    cache_ = nullptr;
    cache_size_ = 0;
    cache_length_ = 0;
    local_read_index_ = 0;

    if (data == nullptr || size == 0) {
        error_code_ = NodeFileError::PrematureEnd;
        return;
    }

    if (!acceptable_identifiers.empty()) {
        if (size < 4) {
            error_code_ = NodeFileError::SyntaxError;
            return;
        }
        if (!isAcceptableIdentifier(std::span<const uint8_t, 4>(data, 4), acceptable_identifiers)) {
            error_code_ = NodeFileError::InvalidIdentifier;
            return;
        }
        local_read_index_ = 4;
    }

    // Non-owning view over caller-provided immutable memory buffer.
    cache_ = data;
    cache_size_ = size;
    cache_length_ = size;
}

void MemoryNodeFileReadHandle::close() {
    recycleNode(std::move(root_node_));
    last_was_start_ = false;
    error_code_ = NodeFileError::None;
    cache_ = nullptr;
    cache_size_ = 0;
    cache_length_ = 0;
    local_read_index_ = 0;
}

bool MemoryNodeFileReadHandle::renewCache() {
    return false;
}

BinaryNode* MemoryNodeFileReadHandle::getRootNode() {
    assert(root_node_ == nullptr);
    if (!isOk()) {
        return nullptr;
    }
    if (local_read_index_ >= cache_length_) {
        error_code_ = NodeFileError::PrematureEnd;
        return nullptr;
    }
    if (cache_[local_read_index_] != static_cast<uint8_t>(NodeMarker::Start)) {
        error_code_ = NodeFileError::SyntaxError;
        return nullptr;
    }

    ++local_read_index_;
    last_was_start_ = true;
    root_node_ = acquireAndLoadNode(nullptr);
    if (error_code_ != NodeFileError::None) {
        recycleNode(std::move(root_node_));
        return nullptr;
    }
    return root_node_.get();
}

} // namespace MapEditor::IO
