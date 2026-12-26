#pragma once

#include "Domain/PreviewInteractionRules.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

struct PreviewInteractionsLoadResult {
    bool success = false;
    Domain::PreviewInteractionConfig config;
    std::string error;
    std::vector<std::string> warnings;
};

/**
 * Parses data/preview_items.toml (or a user override TOML) into a
 * Domain::PreviewInteractionConfig.
 */
class PreviewInteractionsTomlReader {
public:
    [[nodiscard]] static PreviewInteractionsLoadResult loadFromFile(
        const std::filesystem::path& path,
        Domain::PreviewInteractionConfig base_config =
            Domain::PreviewInteractionConfig::makeAttributeDefaults());

    [[nodiscard]] static PreviewInteractionsLoadResult loadFromString(
        std::string_view toml_text,
        std::string_view source_label = "preview_items.toml",
        Domain::PreviewInteractionConfig base_config =
            Domain::PreviewInteractionConfig::makeAttributeDefaults());
};

} // namespace MapEditor::IO
