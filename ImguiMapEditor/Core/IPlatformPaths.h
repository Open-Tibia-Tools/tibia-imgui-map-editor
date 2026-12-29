#pragma once

#include <filesystem>

namespace MapEditor::Core {

/**
 * Platform-provided application base and user preference directories.
 */
class IPlatformPaths {
public:
    virtual ~IPlatformPaths() = default;

    [[nodiscard]] virtual std::filesystem::path getBaseDir() const = 0;
    [[nodiscard]] virtual std::filesystem::path getPrefDir() const = 0;
};

} // namespace MapEditor::Core
