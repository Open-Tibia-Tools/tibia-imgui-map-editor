#include "BinaryReader.h"
#include "Utils/PathUtf8.h"
#include <format>
#include <limits>

namespace MapEditor {
namespace IO {

BinaryReader::BinaryReader(const std::filesystem::path& path) {
    open(path);
}

BinaryReader::~BinaryReader() {
    close();
}

BinaryReader::BinaryReader(BinaryReader&& other) noexcept
    : file_(std::move(other.file_))
    , file_size_(other.file_size_)
    , position_(other.position_)
    , error_(other.error_)
    , error_message_(std::move(other.error_message_))
{
    other.file_size_ = 0;
    other.position_ = 0;
    other.error_ = false;
}

BinaryReader& BinaryReader::operator=(BinaryReader&& other) noexcept {
    if (this != &other) {
        close();
        file_ = std::move(other.file_);
        file_size_ = other.file_size_;
        position_ = other.position_;
        error_ = other.error_;
        error_message_ = std::move(other.error_message_);
        other.file_size_ = 0;
        other.position_ = 0;
        other.error_ = false;
    }
    return *this;
}

bool BinaryReader::open(const std::filesystem::path& path) {
    close();

    file_.open(path, std::ios::binary);
    if (!file_) {
        setError("Failed to open file: " + Utils::fromUtf8Path(path));
        return false;
    }

    // Get file size
    file_.seekg(0, std::ios::end);
    const std::streampos end_pos = file_.tellg();
    if (end_pos < 0) {
        close();
        setError("Failed to determine file size: " + Utils::fromUtf8Path(path));
        return false;
    }
    file_size_ = static_cast<size_t>(end_pos);
    file_.seekg(0, std::ios::beg);
    position_ = 0;

    return true;
}

void BinaryReader::close() {
    if (file_.is_open()) {
        file_.close();
    }
    file_size_ = 0;
    position_ = 0;
    clearError();
}

uint8_t BinaryReader::readU8() {
    uint8_t value = 0;
    file_.read(reinterpret_cast<char*>(&value), 1);
    const std::streamsize got = file_.gcount();
    if (got > 0) {
        position_ += static_cast<size_t>(got);
    }
    if (!file_) setError("Failed to read U8");
    return value;
}

uint16_t BinaryReader::readU16() {
    uint16_t value = 0;
    file_.read(reinterpret_cast<char*>(&value), 2);
    const std::streamsize got = file_.gcount();
    if (got > 0) {
        position_ += static_cast<size_t>(got);
    }
    if (!file_) setError("Failed to read U16");
    return value;
}

uint32_t BinaryReader::readU32() {
    uint32_t value = 0;
    file_.read(reinterpret_cast<char*>(&value), 4);
    const std::streamsize got = file_.gcount();
    if (got > 0) {
        position_ += static_cast<size_t>(got);
    }
    if (!file_) setError("Failed to read U32");
    return value;
}

uint64_t BinaryReader::readU64() {
    uint64_t value = 0;
    file_.read(reinterpret_cast<char*>(&value), 8);
    const std::streamsize got = file_.gcount();
    if (got > 0) {
        position_ += static_cast<size_t>(got);
    }
    if (!file_) setError("Failed to read U64");
    return value;
}

int16_t BinaryReader::readS16() {
    return static_cast<int16_t>(readU16());
}

std::string BinaryReader::readString() {
    uint16_t length = readU16();
    if (error_) return "";
    return readString(length);
}

std::string BinaryReader::readString(size_t length) {
    if (length == 0) return "";

    // Safety check: Don't attempt to allocate more memory than file size
    // This prevents DoS attacks via malicious length fields
    size_t rem = remaining();
    if (length > rem) {
        setError(std::format("String length {} exceeds remaining file size {}", length, rem));
        return "";
    }

    // Safety check: Prevent overflow when casting to streamsize (signed)
    if (length > static_cast<size_t>(std::numeric_limits<std::streamsize>::max())) {
        setError(std::format("String length {} exceeds maximum stream size", length));
        return "";
    }

    std::string result(length, '\0');
    file_.read(result.data(), static_cast<std::streamsize>(length));
    const std::streamsize got = file_.gcount();
    if (got > 0) {
        position_ += static_cast<size_t>(got);
    }
    if (!file_) {
        setError("Failed to read string");
        return "";
    }
    return result;
}

std::vector<uint8_t> BinaryReader::readBytes(size_t count) {
    // Safety check: Don't attempt to allocate more memory than file size
    size_t rem = remaining();
    if (count > rem) {
        setError(std::format("Byte count {} exceeds remaining file size {}", count, rem));
        return {};
    }

    std::vector<uint8_t> result(count);
    if (count > 0) {
        file_.read(reinterpret_cast<char*>(result.data()),
                   static_cast<std::streamsize>(count));
        const std::streamsize got = file_.gcount();
        if (got > 0) {
            position_ += static_cast<size_t>(got);
        }
        if (!file_) {
            setError("Failed to read bytes");
            result.clear();
        }
    }
    return result;
}

bool BinaryReader::readBytes(uint8_t* buffer, size_t count) {
    if (count == 0) return true;
    file_.read(reinterpret_cast<char*>(buffer), static_cast<std::streamsize>(count));
    const std::streamsize got = file_.gcount();
    if (got > 0) {
        position_ += static_cast<size_t>(got);
    }
    if (!file_) {
        setError("Failed to read bytes");
        return false;
    }
    return true;
}

size_t BinaryReader::tell() const noexcept {
    if (!file_.is_open()) {
        return static_cast<size_t>(-1);
    }
    return position_;
}

bool BinaryReader::skip(size_t bytes) {
    if (!file_.is_open()) {
        return false;
    }
    if (bytes > remaining() ||
        bytes > static_cast<size_t>(std::numeric_limits<std::streamoff>::max())) {
        file_.setstate(std::ios::eofbit | std::ios::failbit);
        return false;
    }
    file_.seekg(static_cast<std::streamoff>(bytes), std::ios::cur);
    if (!file_.good()) {
        return false;
    }
    position_ += bytes;
    return true;
}

size_t BinaryReader::remaining() const noexcept {
    if (!file_.is_open() || position_ >= file_size_) {
        return 0;
    }
    return file_size_ - position_;
}

bool BinaryReader::eof() const noexcept {
    return file_.eof() || remaining() == 0;
}

void BinaryReader::setError(const std::string& message) {
    error_ = true;
    error_message_ = message;
}

void BinaryReader::clearError() {
    error_ = false;
    error_message_.clear();
    if (file_.is_open()) {
        file_.clear();
    }
}

} // namespace IO
} // namespace MapEditor
