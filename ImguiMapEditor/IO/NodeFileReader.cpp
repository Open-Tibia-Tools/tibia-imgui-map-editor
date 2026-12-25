#include "NodeFileReader.h"
#include <spdlog/spdlog.h>
#include <cstring>
#include <cassert>
#include <new>

namespace MapEditor {
namespace IO {

namespace {

int seekFile64(FILE* fp, int64_t offset, int origin) noexcept {
#ifdef _WIN32
    return _fseeki64(fp, offset, origin);
#else
    return fseeko(fp, static_cast<off_t>(offset), origin);
#endif
}

int64_t tellFile64(FILE* fp) noexcept {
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
    // We cannot call file_->freeNode(child_) here recursively because
    // it would cause stack overflow for deep trees.
    // The cleanup logic is now handled iteratively in NodeFileReadHandle::freeNode.
    // However, if a BinaryNode is destroyed manually (outside freeNode),
    // we must ensure child is freed.
    // But BinaryNode is designed to be managed by NodeFileReadHandle.
    // So we rely on freeNode.

    // Safety fallback: if we are destroyed and still have a child,
    // we must free it. But we can't be sure if we are in recursive context.
    // Ideally, freeNode clears child_ before calling destructor.
    if (child_) {
        file_->freeNode(child_);
    }
}

bool BinaryNode::getU8(uint8_t& value) { return getType(value); }
bool BinaryNode::getU16(uint16_t& value) { return getType(value); }
bool BinaryNode::getU32(uint32_t& value) { return getType(value); }
bool BinaryNode::getU64(uint64_t& value) { return getType(value); }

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

bool BinaryNode::getLongString(std::string& str) {
    uint32_t len;
    if (!getU32(len)) {
        return false;
    }
    return getRAW(str, len);
}

BinaryNode* BinaryNode::getChild() {
    assert(file_);
    assert(child_ == nullptr);
    
    if (file_->last_was_start_) {
        child_ = file_->getAndLoadNode(this);
        return child_;
    }
    return nullptr;
}

BinaryNode* BinaryNode::advance() {
    assert(file_);
    
    // Safety check: if error occurred, detach and stop
    if (file_->error_code_ != NodeFileError::None) {
        if (parent_) {
            parent_->child_ = nullptr;
        } else if (file_->root_node_ == this) {
            file_->root_node_ = nullptr;
        }
        file_->freeNode(this);
        return nullptr;
    }
    
    // Ensure we've processed all children first
    if (child_ == nullptr) {
        getChild();
    }
    
    // Skip through remaining child tree
    while (child_) {
        child_->getChild();
        // [UB FIX] Must update child_ with result!
        // child_->advance() frees the node if it returns nullptr (end of siblings).
        // Ignoring the return value leaves child_ pointing to a freed/pooled object (zombie).
        child_ = child_->advance();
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
            if (parent_) {
                parent_->child_ = nullptr;
            } else if (file_->root_node_ == this) {
                file_->root_node_ = nullptr;
            }
            file_->freeNode(this);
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
        if (parent_) {
            parent_->child_ = nullptr;
        } else if (file_->root_node_ == this) {
            file_->root_node_ = nullptr;
        }
        file_->last_was_start_ = false;
        file_->freeNode(this);
        return nullptr;
    } else {
        file_->error_code_ = NodeFileError::SyntaxError;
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

NodeFileReadHandle::NodeFileReadHandle() {
}

NodeFileReadHandle::~NodeFileReadHandle() {
    while (!unused_.empty()) {
        std::free(unused_.top());
        unused_.pop();
    }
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
    const uint8_t header[4],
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
        if (valid_id.size() == 4 && std::memcmp(header, valid_id.data(), 4) == 0) {
            return true;
        }
    }
    return false;
}

BinaryNode* NodeFileReadHandle::getNode(BinaryNode* parent) {
    void* mem;
    if (unused_.empty()) {
        mem = std::malloc(sizeof(BinaryNode));
        if (mem == nullptr) {
            error_code_ = NodeFileError::OutOfMemory;
            return nullptr;
        }
    } else {
        mem = unused_.top();
        unused_.pop();
    }
    return new (mem) BinaryNode(this, parent);
}

BinaryNode* NodeFileReadHandle::getAndLoadNode(BinaryNode* parent) {
    BinaryNode* node = getNode(parent);
    if (node != nullptr) {
        node->load();
    }
    return node;
}

void NodeFileReadHandle::freeNode(BinaryNode* node) {
    // Implement iterative destruction to prevent stack overflow
    // on deep trees (O(1) stack space instead of O(N)).
    while (node) {
        // Save child pointer before destruction
        BinaryNode* child = node->child_;

        // Detach child so destructor doesn't try to free it recursively
        node->child_ = nullptr;

        // Call destructor to clean up resources (std::string data_, etc.)
        node->~BinaryNode();

        // Return memory to the pool
        unused_.push(node);

        // Continue with child
        node = child;
    }
}

//=============================================================================
// DiskNodeFileReadHandle Implementation
//=============================================================================

DiskNodeFileReadHandle::DiskNodeFileReadHandle(
    const std::filesystem::path& path,
    const std::vector<std::string>& acceptable_identifiers) {
    
    #ifdef _WIN32
    if (_wfopen_s(&file_, path.c_str(), L"rb") != 0) {
        file_ = nullptr;
    }
    #else
    file_ = std::fopen(path.c_str(), "rb");
    #endif

    if (!file_ || std::ferror(file_)) {
        error_code_ = NodeFileError::CouldNotOpen;
        return;
    }
    
    // Read identifier (first 4 bytes)
    uint8_t identifier[4]{};
    if (std::fread(identifier, 1, 4, file_) != 4) {
        std::fclose(file_);
        file_ = nullptr;
        error_code_ = NodeFileError::SyntaxError;
        return;
    }

    if (!isAcceptableIdentifier(identifier, acceptable_identifiers)) {
        std::fclose(file_);
        file_ = nullptr;
        error_code_ = NodeFileError::InvalidIdentifier;
        return;
    }

    // Get file size using 64-bit positioning to support files > 2 GiB
    if (seekFile64(file_, 0, SEEK_END) != 0) {
        std::fclose(file_);
        file_ = nullptr;
        error_code_ = NodeFileError::ReadError;
        return;
    }
    const int64_t end_pos = tellFile64(file_);
    if (end_pos < 0 || seekFile64(file_, 4, SEEK_SET) != 0) {
        std::fclose(file_);
        file_ = nullptr;
        error_code_ = NodeFileError::ReadError;
        return;
    }
    file_size_ = static_cast<size_t>(end_pos);
}

DiskNodeFileReadHandle::~DiskNodeFileReadHandle() {
    close();
}

void DiskNodeFileReadHandle::close() {
    freeNode(root_node_);
    root_node_ = nullptr;
    file_size_ = 0;
    
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
    
    disk_cache_.clear();
    disk_cache_.shrink_to_fit();
    cache_ = nullptr;
}

size_t DiskNodeFileReadHandle::tell() const {
    if (file_) {
        const int64_t pos = tellFile64(file_);
        return pos > 0 ? static_cast<size_t>(pos) : 0u;
    }
    return 0;
}

bool DiskNodeFileReadHandle::isOk() const {
    return file_ != nullptr && error_code_ == NodeFileError::None && !std::ferror(file_);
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
    
    cache_length_ = std::fread(disk_cache_.data(), 1, disk_cache_.size(), file_);
    
    if (cache_length_ == 0 || std::ferror(file_)) {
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
    if (std::fread(&first, 1, 1, file_) != 1) {
        error_code_ = std::feof(file_) ? NodeFileError::PrematureEnd : NodeFileError::ReadError;
        return nullptr;
    }

    if (first == static_cast<uint8_t>(NodeMarker::Start)) {
        root_node_ = getAndLoadNode(nullptr);
        if (error_code_ != NodeFileError::None) {
            freeNode(root_node_);
            root_node_ = nullptr;
            return nullptr;
        }
        return root_node_;
    } else {
        error_code_ = NodeFileError::SyntaxError;
        return nullptr;
    }
}

} // namespace IO
} // namespace MapEditor
