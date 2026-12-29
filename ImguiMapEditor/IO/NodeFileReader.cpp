#include "NodeFileReader.h"
#include <spdlog/spdlog.h>
#include <array>
#include <cassert>
#include <cstring>
#include <new>

namespace MapEditor {
namespace IO {

namespace {

int seekFile64(std::FILE* fp, int64_t offset, int origin) noexcept {
#ifdef _WIN32
    return _fseeki64(fp, offset, origin);
#else
    return fseeko(fp, static_cast<off_t>(offset), origin);
#endif
}

int64_t tellFile64(std::FILE* fp) noexcept {
#ifdef _WIN32
    return _ftelli64(fp);
#else
    return static_cast<int64_t>(ftello(fp));
#endif
}

} // namespace

//=============================================================================
// BinaryNode Implementation
//=============================================================================

BinaryNode::BinaryNode(NodeFileReadHandle* file, BinaryNode* parent)
    : file_(file)
    , parent_(parent) {
}

BinaryNode::~BinaryNode() {
    // Iteratively destroy any remaining child chain to avoid stack overflow on deep trees.
    std::unique_ptr<BinaryNode> current = std::move(child_);
    while (current) {
        std::unique_ptr<BinaryNode> next = std::move(current->child_);
        current = std::move(next);
    }
}

void BinaryNode::reset(BinaryNode* parent) noexcept {
    data_.clear();
    read_offset_ = 0;
    parent_ = parent;
    child_.reset();
}

void BinaryNode::detachAndRecycleSelf() {
    NodeFileReadHandle* const owner = file_;
    std::unique_ptr<BinaryNode> self;
    if (parent_) {
        if (parent_->child_.get() == this) {
            self = std::move(parent_->child_);
        }
    } else if (owner->root_node_.get() == this) {
        self = std::move(owner->root_node_);
    }
    if (self) {
        owner->recycleNode(std::move(self));
    }
}

bool BinaryNode::getU8(uint8_t& value) { return getType(value); }
bool BinaryNode::getU16(uint16_t& value) { return getType(value); }
bool BinaryNode::getU32(uint32_t& value) { return getType(value); }

bool BinaryNode::peekU8(uint8_t& value) const {
    if (read_offset_ >= data_.size()) {
        return false;
    }
    // Access data directly without advancing offset
    value = static_cast<uint8_t>(data_[read_offset_]);
    return true;
}

bool BinaryNode::skip(size_t size) {
    if (size > bytesRemaining()) {
        read_offset_ = data_.size();
        return false;
    }
    read_offset_ += size;
    return true;
}

bool BinaryNode::getRAW(uint8_t* ptr, size_t size) {
    if (size > bytesRemaining()) {
        read_offset_ = data_.size();
        return false;
    }
    std::memcpy(ptr, data_.data() + read_offset_, size);
    read_offset_ += size;
    return true;
}

bool BinaryNode::getRAW(std::string& str, size_t size) {
    if (size > bytesRemaining()) {
        read_offset_ = data_.size();
        return false;
    }
    str.assign(data_.data() + read_offset_, size);
    read_offset_ += size;
    return true;
}

bool BinaryNode::getString(std::string& str) {
    uint16_t len;
    if (!getU16(len)) {
        return false;
    }
    return getRAW(str, len);
}

BinaryNode* BinaryNode::getChild() {
    assert(file_);
    assert(child_ == nullptr);

    if (file_->last_was_start_) {
        child_ = file_->acquireAndLoadNode(this);
        return child_.get();
    }
    return nullptr;
}

BinaryNode* BinaryNode::advance() {
    assert(file_);

    // Safety check: if error occurred, detach and stop
    if (file_->error_code_ != NodeFileError::None) {
        detachAndRecycleSelf();
        return nullptr;
    }

    // Ensure we've processed all children first
    if (child_ == nullptr) {
        getChild();
    }

    // Skip through remaining child tree
    while (child_) {
        child_->getChild();
        if (child_->advance() == nullptr) {
            if (child_) {
                file_->recycleNode(std::move(child_));
            }
            break;
        }
    }

    if (file_->last_was_start_) {
        // The next thing is a child node, not a sibling
        return nullptr;
    }

    // Last was NODE_END (0xFF)
    // Read next byte to see if there's another sibling
    const uint8_t*& cache = file_->cache_;
    size_t& cache_length = file_->cache_length_;
    size_t& local_read_index = file_->local_read_index_;

    if (local_read_index >= cache_length) {
        if (!file_->renewCache()) {
            detachAndRecycleSelf();
            return nullptr;
        }
    }

    uint8_t op = cache[local_read_index];
    ++local_read_index;

    if (op == static_cast<uint8_t>(NodeMarker::Start)) {
        // Another sibling follows - reuse this node
        read_offset_ = 0;
        data_.clear();
        load();
        return this;
    } else if (op == static_cast<uint8_t>(NodeMarker::End)) {
        // End of siblings - return to parent level
        file_->last_was_start_ = false;
        detachAndRecycleSelf();
        return nullptr;
    } else {
        file_->error_code_ = NodeFileError::SyntaxError;
        detachAndRecycleSelf();
        return nullptr;
    }
}

void BinaryNode::load() {
    assert(file_);

    // Pre-reserve to reduce reallocations (average node ~100-200 bytes)
    data_.reserve(256);

    const uint8_t*& cache = file_->cache_;
    size_t& cache_length = file_->cache_length_;
    size_t& local_read_index = file_->local_read_index_;

    while (true) {
        if (local_read_index >= cache_length) {
            if (!file_->renewCache()) {
                file_->error_code_ = NodeFileError::PrematureEnd;
                return;
            }
        }

        uint8_t op = cache[local_read_index];
        ++local_read_index;

        switch (op) {
            case static_cast<uint8_t>(NodeMarker::Start):
                file_->last_was_start_ = true;
                return;

            case static_cast<uint8_t>(NodeMarker::End):
                file_->last_was_start_ = false;
                return;

            case static_cast<uint8_t>(NodeMarker::Escape):
                if (local_read_index >= cache_length) {
                    if (!file_->renewCache()) {
                        file_->error_code_ = NodeFileError::PrematureEnd;
                        return;
                    }
                }
                op = cache[local_read_index];
                ++local_read_index;
                break;

            default:
                break;
        }

        data_.push_back(static_cast<char>(op));
    }
}

//=============================================================================
// NodeFileReadHandle Implementation
//=============================================================================

NodeFileReadHandle::NodeFileReadHandle() = default;

NodeFileReadHandle::~NodeFileReadHandle() {
    recycleNode(std::move(root_node_));
    unused_nodes_.clear();
}

std::string NodeFileReadHandle::getErrorMessage() const {
    switch (error_code_) {
        case NodeFileError::None: return "No error";
        case NodeFileError::CouldNotOpen: return "Could not open file";
        case NodeFileError::InvalidIdentifier: return "File magic number not recognized";
        case NodeFileError::StringTooLong: return "Too long string encountered";
        case NodeFileError::ReadError: return "Failed to read from file";
        case NodeFileError::WriteError: return "Failed to write to file";
        case NodeFileError::SyntaxError: return "Node file syntax error";
        case NodeFileError::PrematureEnd: return "File end encountered unexpectedly";
        case NodeFileError::OutOfMemory: return "Out of memory";
    }
    return "Unknown error";
}

bool NodeFileReadHandle::isAcceptableIdentifier(
    std::span<const uint8_t, 4> header,
    const std::vector<std::string>& acceptable_identifiers) {
    // Four zero bytes (0x00000000) are always accepted as the legacy wildcard magic.
    // Note: callers passing a C-string literal "\0\0\0\0" construct an empty std::string;
    // prefer {"OTBM", std::string(4, '\0')} to represent the explicit 4-byte wildcard.
    if (header[0] == 0 && header[1] == 0 && header[2] == 0 && header[3] == 0) {
        return true;
    }
    if (acceptable_identifiers.empty()) {
        return true;
    }
    for (const auto& valid_id : acceptable_identifiers) {
        if (valid_id.size() == 4 && std::memcmp(header.data(), valid_id.data(), 4) == 0) {
            return true;
        }
    }
    return false;
}

std::unique_ptr<BinaryNode> NodeFileReadHandle::acquireNode(BinaryNode* parent) {
    if (!unused_nodes_.empty()) {
        std::unique_ptr<BinaryNode> node = std::move(unused_nodes_.back());
        unused_nodes_.pop_back();
        node->reset(parent);
        return node;
    }
    try {
        return std::make_unique<BinaryNode>(this, parent);
    } catch (const std::bad_alloc&) {
        error_code_ = NodeFileError::OutOfMemory;
        return nullptr;
    }
}

std::unique_ptr<BinaryNode> NodeFileReadHandle::acquireAndLoadNode(BinaryNode* parent) {
    std::unique_ptr<BinaryNode> node = acquireNode(parent);
    if (node != nullptr) {
        node->load();
    }
    return node;
}

void NodeFileReadHandle::recycleNode(std::unique_ptr<BinaryNode> node) {
    // Iterative recycling prevents stack overflow on deep trees (O(1) stack space).
    while (node) {
        std::unique_ptr<BinaryNode> child = std::move(node->child_);
        node->data_.clear();
        node->read_offset_ = 0;
        node->parent_ = nullptr;
        unused_nodes_.push_back(std::move(node));
        node = std::move(child);
    }
}

//=============================================================================
// DiskNodeFileReadHandle Implementation
//=============================================================================

DiskNodeFileReadHandle::DiskNodeFileReadHandle(
    const std::filesystem::path& path,
    const std::vector<std::string>& acceptable_identifiers) {

    std::FILE* raw_file = nullptr;
    #ifdef _WIN32
    if (_wfopen_s(&raw_file, path.c_str(), L"rb") != 0) {
        raw_file = nullptr;
    }
    #else
    raw_file = std::fopen(path.c_str(), "rb");
    #endif

    ScopedFile opened(raw_file);
    if (!opened || std::ferror(opened.get())) {
        error_code_ = NodeFileError::CouldNotOpen;
        return;
    }

    // Read identifier (first 4 bytes)
    std::array<uint8_t, 4> identifier{};
    if (std::fread(identifier.data(), 1, identifier.size(), opened.get()) != identifier.size()) {
        error_code_ = NodeFileError::SyntaxError;
        return;
    }

    if (!isAcceptableIdentifier(identifier, acceptable_identifiers)) {
        error_code_ = NodeFileError::InvalidIdentifier;
        return;
    }

    // Get file size using 64-bit positioning to support files > 2 GiB
    if (seekFile64(opened.get(), 0, SEEK_END) != 0) {
        error_code_ = NodeFileError::ReadError;
        return;
    }
    const int64_t end_pos = tellFile64(opened.get());
    if (end_pos < 0 || seekFile64(opened.get(), 4, SEEK_SET) != 0) {
        error_code_ = NodeFileError::ReadError;
        return;
    }

    file_size_ = static_cast<size_t>(end_pos);
    file_ = std::move(opened);
}

DiskNodeFileReadHandle::~DiskNodeFileReadHandle() {
    close();
}

void DiskNodeFileReadHandle::close() {
    recycleNode(std::move(root_node_));
    file_size_ = 0;
    file_.reset();

    disk_cache_.clear();
    disk_cache_.shrink_to_fit();
    cache_ = nullptr;
}

bool DiskNodeFileReadHandle::isOk() const {
    return file_ != nullptr && error_code_ == NodeFileError::None && !std::ferror(file_.get());
}

bool DiskNodeFileReadHandle::renewCache() {
    if (disk_cache_.empty()) {
        try {
            disk_cache_.resize(cache_size_);
        } catch (const std::bad_alloc&) {
            spdlog::error("DiskNodeFileReadHandle: Failed to allocate {} bytes for cache", cache_size_);
            return false;
        }
        cache_ = disk_cache_.data();
    }

    cache_length_ = std::fread(disk_cache_.data(), 1, disk_cache_.size(), file_.get());

    if (cache_length_ == 0 || std::ferror(file_.get())) {
        return false;
    }

    local_read_index_ = 0;
    return true;
}

BinaryNode* DiskNodeFileReadHandle::getRootNode() {
    assert(root_node_ == nullptr);  // Should only be called once
    if (!file_) {
        error_code_ = NodeFileError::CouldNotOpen;
        return nullptr;
    }

    uint8_t first = 0;
    if (std::fread(&first, 1, 1, file_.get()) != 1) {
        error_code_ = std::feof(file_.get()) ? NodeFileError::PrematureEnd : NodeFileError::ReadError;
        return nullptr;
    }

    if (first == static_cast<uint8_t>(NodeMarker::Start)) {
        root_node_ = acquireAndLoadNode(nullptr);
        if (error_code_ != NodeFileError::None) {
            recycleNode(std::move(root_node_));
            return nullptr;
        }
        return root_node_.get();
    } else {
        error_code_ = NodeFileError::SyntaxError;
        return nullptr;
    }
}

} // namespace IO
} // namespace MapEditor
