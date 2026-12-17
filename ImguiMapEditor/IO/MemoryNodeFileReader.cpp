#include "NodeFileReader.h"
#include <cassert>
#include <cstring>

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
    freeNode(root_node_);
    root_node_ = nullptr;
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
    freeNode(root_node_);
    root_node_ = nullptr;
    last_was_start_ = false;
    error_code_ = NodeFileError::None;
    cache_ = nullptr;
    cache_size_ = 0;
    cache_length_ = 0;
    local_read_index_ = 0;

    if (data == nullptr || size == 0) {
        return;
    }

    if (!acceptable_identifiers.empty()) {
        if (size < 4) {
            error_code_ = NodeFileError::SyntaxError;
            return;
        }
        const bool is_wildcard =
            (data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 0);
        if (!is_wildcard) {
            bool accepted = false;
            for (const auto& valid_id : acceptable_identifiers) {
                if (valid_id.size() == 4 &&
                    std::memcmp(data, valid_id.data(), 4) == 0) {
                    accepted = true;
                    break;
                }
            }
            if (!accepted) {
                error_code_ = NodeFileError::InvalidIdentifier;
                return;
            }
        }
        local_read_index_ = 4;
    }

    // Non-owning view over caller-provided immutable memory buffer.
    cache_ = const_cast<uint8_t*>(data);
    cache_size_ = size;
    cache_length_ = size;
}

void MemoryNodeFileReadHandle::close() {
    assign(nullptr, 0);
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
    root_node_ = getAndLoadNode(nullptr);
    if (error_code_ != NodeFileError::None) {
        freeNode(root_node_);
        root_node_ = nullptr;
        return nullptr;
    }
    return root_node_;
}

} // namespace MapEditor::IO
