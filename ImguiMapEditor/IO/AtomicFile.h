#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace MapEditor::IO {

struct AtomicWriteResult {
    bool ok = false;
    std::string error;
};

[[nodiscard]] AtomicWriteResult writeFileAtomically(const std::filesystem::path& path,
                                                    std::string_view content,
                                                    bool create_backup = false);

/**
 * Multi-file atomic save transaction for OTBM + sidecar XML files.
 * Stages temp files alongside each target (preserving subdirectories), backs up
 * existing targets to `<target>~` before replacing them, writes an optional
 * crash-recovery marker, and rolls back all targets on any failure.
 */
class AtomicFileTransaction {
public:
    AtomicFileTransaction() = default;
    ~AtomicFileTransaction();

    AtomicFileTransaction(const AtomicFileTransaction&) = delete;
    AtomicFileTransaction& operator=(const AtomicFileTransaction&) = delete;
    AtomicFileTransaction(AtomicFileTransaction&& other) noexcept;
    AtomicFileTransaction& operator=(AtomicFileTransaction&& other) noexcept;

    [[nodiscard]] std::filesystem::path stagePath(const std::filesystem::path& target,
                                                  std::string* error_out = nullptr);

    void registerTarget(const std::filesystem::path& target,
                        const std::filesystem::path& staged_tmp);

    void setCrashMarker(const std::filesystem::path& marker_path,
                        std::string_view info = {});

    [[nodiscard]] AtomicWriteResult commit(bool keep_backups = true);

    bool rollback(std::string* error_out = nullptr);

    [[nodiscard]] bool isCommitted() const noexcept { return committed_; }
    [[nodiscard]] const std::vector<std::filesystem::path>& failedRestores() const noexcept {
        return failed_restores_;
    }

private:
    struct Entry {
        std::filesystem::path target;
        std::filesystem::path staged_tmp;
        std::filesystem::path backup_path;
        bool had_existing = false;
        bool backed_up = false;
        bool placed = false;
    };

    std::vector<Entry> entries_;
    std::filesystem::path crash_marker_path_;
    std::string crash_marker_info_;
    bool crash_marker_written_ = false;
    bool committed_ = false;
    bool rolled_back_ = false;
    std::vector<std::filesystem::path> failed_restores_;
};

} // namespace MapEditor::IO
