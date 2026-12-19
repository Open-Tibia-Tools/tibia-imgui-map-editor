#pragma once
#include <cstdint>
#include <optional>
#include <vector>

namespace MapEditor::Domain {

struct OpaqueTileAttribute {
    uint8_t attributeId = 0;
    std::vector<uint8_t> rawBytes;

    bool operator==(const OpaqueTileAttribute&) const = default;
};

struct OpaqueChildNode {
    uint8_t nodeType = 0;
    std::vector<uint8_t> rawBytes;
    std::vector<OpaqueChildNode> children;

    bool operator==(const OpaqueChildNode&) const = default;

    [[nodiscard]] bool empty() const noexcept {
        return rawBytes.empty() && children.empty();
    }
};

enum class InvalidOtbmItemKind : uint8_t {
    None,
    MissingGround,
    MissingItem,
};

struct InvalidOtbmItemData {
    InvalidOtbmItemKind kind = InvalidOtbmItemKind::None;
    std::vector<uint8_t> rawInlineBytes;
    std::optional<OpaqueChildNode> rawNode;

    bool operator==(const InvalidOtbmItemData&) const = default;

    [[nodiscard]] bool isGroundLike() const noexcept {
        return kind == InvalidOtbmItemKind::MissingGround;
    }

    [[nodiscard]] bool hasRawInlineBytes() const noexcept {
        return !rawInlineBytes.empty();
    }

    [[nodiscard]] bool hasRawNode() const noexcept {
        return rawNode.has_value();
    }

    [[nodiscard]] bool hasPreservedContent() const noexcept {
        return hasRawInlineBytes() || hasRawNode();
    }
};

struct InvalidZoneState {
    std::vector<OpaqueTileAttribute> opaqueAttributes;
    std::vector<OpaqueChildNode> opaqueChildNodes;
    uint32_t rawMapFlags = 0;
    uint32_t unknownMapFlags = 0;
    bool hasStructuralMismatch = false;

    bool operator==(const InvalidZoneState&) const = default;

    [[nodiscard]] bool hasContent() const noexcept {
        return !opaqueAttributes.empty() || !opaqueChildNodes.empty() ||
               unknownMapFlags != 0 || hasStructuralMismatch;
    }
};

} // namespace MapEditor::Domain
