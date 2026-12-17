#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

namespace MapEditor::IO {

enum class WireType : uint8_t {
    Varint = 0,
    Fixed64 = 1,
    LengthDelimited = 2,
    StartGroup = 3,
    EndGroup = 4,
    Fixed32 = 5,
};

/**
 * Pure C++20 zero-copy protobuf binary wire-format reader.
 */
class ProtobufWireReader {
public:
    explicit ProtobufWireReader(std::span<const uint8_t> data) noexcept
        : data_(data) {}

    [[nodiscard]] bool eof() const noexcept { return pos_ >= data_.size(); }
    [[nodiscard]] size_t position() const noexcept { return pos_; }
    [[nodiscard]] size_t remaining() const noexcept { return data_.size() - pos_; }

    [[nodiscard]] bool readVarint(uint64_t& out) noexcept {
        uint64_t result = 0;
        uint32_t shift = 0;
        while (pos_ < data_.size()) {
            const uint8_t byte = data_[pos_++];
            if (shift >= 64u || (shift == 63u && (byte & 0xFEu) != 0u)) {
                return false;
            }
            result |= static_cast<uint64_t>(byte & 0x7Fu) << shift;
            if ((byte & 0x80u) == 0u) {
                out = result;
                return true;
            }
            shift += 7u;
        }
        return false;
    }

    [[nodiscard]] bool readTag(uint32_t& field_number, WireType& wire_type) noexcept {
        uint64_t raw = 0;
        if (!readVarint(raw) || raw > 0xFFFFFFFFull) {
            return false;
        }
        const uint32_t tag = static_cast<uint32_t>(raw);
        field_number = tag >> 3u;
        wire_type = static_cast<WireType>(tag & 0x07u);
        return field_number != 0u;
    }

    [[nodiscard]] bool readVarint32(uint32_t& out) noexcept {
        uint64_t raw = 0;
        if (!readVarint(raw)) {
            return false;
        }
        out = static_cast<uint32_t>(raw);
        return true;
    }

    [[nodiscard]] bool readInt32(int32_t& out) noexcept {
        uint64_t raw = 0;
        if (!readVarint(raw)) {
            return false;
        }
        out = static_cast<int32_t>(raw);
        return true;
    }

    [[nodiscard]] bool readBool(bool& out) noexcept {
        uint64_t raw = 0;
        if (!readVarint(raw)) {
            return false;
        }
        out = (raw != 0u);
        return true;
    }

    [[nodiscard]] bool readFixed32(uint32_t& out) noexcept {
        if (remaining() < 4u) {
            return false;
        }
        const uint8_t* p = data_.data() + pos_;
        out = static_cast<uint32_t>(p[0]) |
              (static_cast<uint32_t>(p[1]) << 8u) |
              (static_cast<uint32_t>(p[2]) << 16u) |
              (static_cast<uint32_t>(p[3]) << 24u);
        pos_ += 4u;
        return true;
    }

    [[nodiscard]] bool readFixed64(uint64_t& out) noexcept {
        if (remaining() < 8u) {
            return false;
        }
        std::memcpy(&out, data_.data() + pos_, sizeof(out));
        pos_ += 8u;
        return true;
    }

    [[nodiscard]] bool readBytes(std::span<const uint8_t>& out) noexcept {
        uint64_t len = 0;
        if (!readVarint(len) || len > remaining()) {
            return false;
        }
        out = data_.subspan(pos_, static_cast<size_t>(len));
        pos_ += static_cast<size_t>(len);
        return true;
    }

    [[nodiscard]] bool readString(std::string& out) {
        std::span<const uint8_t> bytes;
        if (!readBytes(bytes)) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return true;
    }

    [[nodiscard]] bool skipField(WireType wire_type, uint32_t depth = 0) noexcept {
        static constexpr uint32_t kMaxGroupDepth = 64u;
        switch (wire_type) {
            case WireType::Varint: {
                uint64_t dummy = 0;
                return readVarint(dummy);
            }
            case WireType::Fixed64: {
                if (remaining() < 8u) return false;
                pos_ += 8u;
                return true;
            }
            case WireType::LengthDelimited: {
                std::span<const uint8_t> dummy;
                return readBytes(dummy);
            }
            case WireType::Fixed32: {
                if (remaining() < 4u) return false;
                pos_ += 4u;
                return true;
            }
            case WireType::StartGroup: {
                if (depth >= kMaxGroupDepth) return false;
                while (!eof()) {
                    uint32_t sub_field = 0;
                    WireType sub_wire = WireType::Varint;
                    if (!readTag(sub_field, sub_wire)) {
                        return false;
                    }
                    if (sub_wire == WireType::EndGroup) {
                        return true;
                    }
                    if (!skipField(sub_wire, depth + 1u)) {
                        return false;
                    }
                }
                return false;
            }
            case WireType::EndGroup:
                return false;
        }
        return false;
    }

private:
    std::span<const uint8_t> data_;
    size_t pos_ = 0;
};

} // namespace MapEditor::IO
