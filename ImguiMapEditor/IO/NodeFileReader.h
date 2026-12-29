#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include "Core/Config.h"

namespace MapEditor {
namespace IO {

/**
 * Node markers for binary node file format
 */
enum class NodeMarker : uint8_t {
    Start = 0xFE,
    End = 0xFF,
    Escape = 0xFD
};

/**
 * Error codes for node file operations
 */
enum class NodeFileError {
    None,
    CouldNotOpen,
    InvalidIdentifier,
    StringTooLong,
    ReadError,
    WriteError,
    SyntaxError,
    PrematureEnd,
    OutOfMemory
};

// Forward declarations
class NodeFileReadHandle;

/**
 * Represents a node in a binary tree structure
 * Provides methods to read data and navigate to children/siblings
 */
class BinaryNode {
public:
    BinaryNode(NodeFileReadHandle* file, BinaryNode* parent);
    ~BinaryNode();

    // Non-copyable
    BinaryNode(const BinaryNode&) = delete;
    BinaryNode& operator=(const BinaryNode&) = delete;

    // Data reading methods
    bool getU8(uint8_t& value);
    bool getU16(uint16_t& value);
    bool getU32(uint32_t& value);
    bool peekU8(uint8_t& value) const;
    bool getString(std::string& str);
    bool getRAW(uint8_t* ptr, size_t size);
    bool getRAW(std::string& str, size_t size);
    bool skip(size_t size);

    /**
     * Get first child node
     * @return Child node or nullptr if no child
     */
    BinaryNode* getChild();

    /**
     * Advance to next sibling node
     * @return This node if successful, nullptr if no more siblings
     */
    BinaryNode* advance();

    /**
     * Get remaining bytes in this node
     */
    size_t bytesRemaining() const {
        return data_.size() > read_offset_ ? data_.size() - read_offset_ : 0;
    }

    // Iterator support for range-based for loops
    class Iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = BinaryNode;
        using difference_type = std::ptrdiff_t;
        using pointer = BinaryNode*;
        using reference = BinaryNode&;

        Iterator() = default;
        explicit Iterator(BinaryNode* node) : current_(node) {}

        reference operator*() const { return *current_; }
        pointer operator->() const { return current_; }

        Iterator& operator++() {
            if (current_) current_ = current_->advance();
            return *this;
        }

        Iterator operator++(int) {
            Iterator temp = *this;
            ++(*this);
            return temp;
        }

        bool operator==(const Iterator& other) const { return current_ == other.current_; }
        bool operator!=(const Iterator& other) const { return current_ != other.current_; }

    private:
        BinaryNode* current_ = nullptr;
    };

    struct ChildrenView {
        BinaryNode* parent_;
        Iterator begin() { return Iterator(parent_->getChild()); }
        Iterator end() { return Iterator(nullptr); }
    };

    [[nodiscard]] ChildrenView children() { return ChildrenView{this}; }

private:
    template<typename T>
    bool getType(T& ref) {
        // Prevent integer overflow during bounds check
        if (read_offset_ >= data_.size() || sizeof(T) > data_.size() - read_offset_) {
            read_offset_ = data_.size();
            return false;
        }
        // Fix UB: unaligned access via memcpy
        std::memcpy(&ref, data_.data() + read_offset_, sizeof(T));
        read_offset_ += sizeof(T);
        return true;
    }

    void reset(BinaryNode* parent) noexcept;
    void detachAndRecycleSelf();
    void load();

    std::string data_;
    size_t read_offset_ = 0;
    NodeFileReadHandle* file_;
    BinaryNode* parent_;
    std::unique_ptr<BinaryNode> child_;

    friend class NodeFileReadHandle;
    friend class DiskNodeFileReadHandle;
    friend class MemoryNodeFileReadHandle;
};

/**
 * Abstract base for node-based file reading
 * Implements buffered reading with escape sequence handling
 */
class NodeFileReadHandle {
public:
    NodeFileReadHandle();
    virtual ~NodeFileReadHandle();

    // Non-copyable
    NodeFileReadHandle(const NodeFileReadHandle&) = delete;
    NodeFileReadHandle& operator=(const NodeFileReadHandle&) = delete;

    /**
     * Get the root node of the file
     * @return Root node or nullptr on error
     */
    virtual BinaryNode* getRootNode() = 0;

    /**
     * Get file size
     */
    virtual size_t size() const = 0;

    /**
     * Check if file is valid
     */
    virtual bool isOk() const { return error_code_ == NodeFileError::None; }

    /**
     * Get error code
     */
    NodeFileError getErrorCode() const { return error_code_; }

    /**
     * Get error message
     */
    std::string getErrorMessage() const;

protected:
    static bool isAcceptableIdentifier(std::span<const uint8_t, 4> header,
                                       const std::vector<std::string>& acceptable_identifiers);
    std::unique_ptr<BinaryNode> acquireNode(BinaryNode* parent);
    std::unique_ptr<BinaryNode> acquireAndLoadNode(BinaryNode* parent);
    void recycleNode(std::unique_ptr<BinaryNode> node);
    virtual bool renewCache() = 0;

    bool last_was_start_ = false;
    const uint8_t* cache_ = nullptr;
    size_t cache_size_ = Config::Data::FILE_BUFFER_SIZE;
    size_t cache_length_ = 0;
    size_t local_read_index_ = 0;

    std::unique_ptr<BinaryNode> root_node_;
    NodeFileError error_code_ = NodeFileError::None;

    // Reusable node pool to avoid per-node heap churn
    std::vector<std::unique_ptr<BinaryNode>> unused_nodes_;

    friend class BinaryNode;
};

/**
 * Disk-based node file reader
 * Reads node files from disk with buffered I/O
 */
class DiskNodeFileReadHandle : public NodeFileReadHandle {
public:
    /**
     * Open a node file
     * @param path Path to the file
     * @param acceptable_identifiers List of valid 4-byte file identifiers
     */
    DiskNodeFileReadHandle(const std::filesystem::path& path,
                           const std::vector<std::string>& acceptable_identifiers = {});
    ~DiskNodeFileReadHandle() override;

    void close();
    BinaryNode* getRootNode() override;

    size_t size() const override { return file_size_; }
    bool isOk() const override;

protected:
    struct FileCloser {
        void operator()(std::FILE* fp) const noexcept {
            if (fp) {
                std::fclose(fp);
            }
        }
    };
    using ScopedFile = std::unique_ptr<std::FILE, FileCloser>;

    bool renewCache() override;

    ScopedFile file_;
    size_t file_size_ = 0;
    std::vector<uint8_t> disk_cache_;
};

/**
 * Memory-based node file reader
 * Reads node data from a memory buffer
 */
class MemoryNodeFileReadHandle : public NodeFileReadHandle {
public:
    /**
     * Create reader from memory buffer
     * Does NOT take ownership of the memory
     */
    explicit MemoryNodeFileReadHandle(
        std::span<const uint8_t> data,
        const std::vector<std::string>& acceptable_identifiers = {});
    MemoryNodeFileReadHandle(
        const uint8_t* data, size_t size,
        const std::vector<std::string>& acceptable_identifiers = {});
    ~MemoryNodeFileReadHandle() override;

    void assign(std::span<const uint8_t> data,
                const std::vector<std::string>& acceptable_identifiers = {});
    void assign(const uint8_t* data, size_t size,
                const std::vector<std::string>& acceptable_identifiers = {});
    void close();

    BinaryNode* getRootNode() override;
    size_t size() const override { return cache_size_; }
    bool isOk() const override { return error_code_ == NodeFileError::None && cache_ != nullptr; }

protected:
    bool renewCache() override;
};

} // namespace IO
} // namespace MapEditor
