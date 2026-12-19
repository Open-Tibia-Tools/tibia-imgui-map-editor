#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace MapEditor::IO {

struct AtomicWriteResult {
    bool ok = false;
    std::string error;
};

[[nodiscard]] AtomicWriteResult writeFileAtomically(const std::filesystem::path& path,
                                                    std::string_view content,
                                                    bool create_backup = false);

} // namespace MapEditor::IO
