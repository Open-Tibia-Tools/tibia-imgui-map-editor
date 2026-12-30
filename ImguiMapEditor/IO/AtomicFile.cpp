#include "IO/AtomicFile.h"
#include "IO/SidecarPathUtils.h"
#include "Utils/PathUtf8.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include <spdlog/spdlog.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace MapEditor::IO {

namespace {

void removeQuietly(const std::filesystem::path& path) {
    if (path.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

#ifdef _WIN32
std::string formatWin32Error(DWORD code) {
    wchar_t* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                        FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(
        flags, nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::string message;
    if (length > 0 && buffer != nullptr) {
        const int utf8_len = WideCharToMultiByte(
            CP_UTF8, 0, buffer, static_cast<int>(length),
            nullptr, 0, nullptr, nullptr);
        if (utf8_len > 0) {
            message.resize(static_cast<size_t>(utf8_len));
            WideCharToMultiByte(
                CP_UTF8, 0, buffer, static_cast<int>(length),
                message.data(), utf8_len, nullptr, nullptr);
            while (!message.empty() &&
                   (message.back() == '\r' || message.back() == '\n' ||
                    message.back() == ' ')) {
                message.pop_back();
            }
        }
    }
    if (message.empty()) {
        message = "Win32 error " + std::to_string(code);
    }
    if (buffer != nullptr) {
        LocalFree(buffer);
    }
    return message;
}
#endif

#ifndef _WIN32
void syncPathBestEffort(const std::filesystem::path& path, bool is_dir) noexcept {
    if (path.empty()) {
        return;
    }
    const int flags = is_dir ? (O_RDONLY | O_DIRECTORY) : O_RDONLY;
    const int fd = ::open(path.c_str(), flags);
    if (fd >= 0) {
        (void)::fsync(fd);
        (void)::close(fd);
    }
}
#endif

bool ensureParentDirectory(const std::filesystem::path& path,
                           std::string* error_out) {
    const auto parent = path.parent_path();
    if (parent.empty()) {
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) {
        if (error_out) {
            *error_out = "Failed to create directory '" + fromUtf8Path(parent) +
                         "': " + Utils::formatErrorCode(ec);
        }
        return false;
    }
    return true;
}

} // namespace

uint64_t currentProcessId() noexcept {
#ifdef _WIN32
    return static_cast<uint64_t>(GetCurrentProcessId());
#else
    return static_cast<uint64_t>(getpid());
#endif
}

uint64_t nextTempSequence() noexcept {
    static std::atomic<uint64_t> s_temp_seq{0};
    return s_temp_seq.fetch_add(1, std::memory_order_relaxed);
}

bool moveFileReplace(const std::filesystem::path& src,
                     const std::filesystem::path& dst,
                     std::string* error_out) {
#ifdef _WIN32
    constexpr DWORD kMoveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    constexpr int kMaxAttempts = 4;
    DWORD last_error = 0;

    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        if (MoveFileExW(src.c_str(), dst.c_str(), kMoveFlags) != 0) {
            return true;
        }
        last_error = GetLastError();
        if (last_error != ERROR_SHARING_VIOLATION &&
            last_error != ERROR_ACCESS_DENIED) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5 * (attempt + 1)));
    }

    if (error_out) {
        *error_out = "Failed to move '" + fromUtf8Path(src) + "' -> '" +
                     fromUtf8Path(dst) + "': " + formatWin32Error(last_error);
    }
    return false;
#else
    syncPathBestEffort(src, false);
    std::error_code ec;
    std::filesystem::rename(src, dst, ec);
    if (ec) {
        if (error_out) {
            *error_out = "Failed to move '" + fromUtf8Path(src) + "' -> '" +
                         fromUtf8Path(dst) + "': " + Utils::formatErrorCode(ec);
        }
        return false;
    }
    syncPathBestEffort(dst.parent_path(), true);
    return true;
#endif
}

AtomicWriteResult writeFileAtomically(const std::filesystem::path& path,
                                      std::string_view content,
                                      bool create_backup) {
    if (path.empty()) {
        return {false, "Target file path is empty"};
    }

    std::string dir_error;
    if (!ensureParentDirectory(path, &dir_error)) {
        return {false, std::move(dir_error)};
    }

    const std::filesystem::path temp_path = appendUtf8Suffix(
        path, ".tmp." + std::to_string(currentProcessId()) + "." +
                  std::to_string(nextTempSequence()));

    {
        std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return {false, "Failed to create temp file '" + fromUtf8Path(temp_path) + "'"};
        }

        if (!content.empty()) {
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        out.flush();
        if (!out.good()) {
            out.close();
            removeQuietly(temp_path);
            return {false, "Failed to write/flush temp file '" + fromUtf8Path(temp_path) + "'"};
        }

        out.close();
        if (out.fail()) {
            removeQuietly(temp_path);
            return {false, "Failed to close temp file '" + fromUtf8Path(temp_path) + "'"};
        }
    }

    if (create_backup) {
        std::error_code exists_ec;
        if (std::filesystem::exists(path, exists_ec) && !exists_ec) {
            const std::filesystem::path bak_path = appendUtf8Suffix(path, ".bak");
            std::error_code copy_ec;
            std::filesystem::copy_file(
                path, bak_path,
                std::filesystem::copy_options::overwrite_existing, copy_ec);
            if (copy_ec) {
                spdlog::warn("[AtomicFile] Failed to create backup '{}': {}",
                             fromUtf8Path(bak_path), Utils::formatErrorCode(copy_ec));
            }
        }
    }

    std::string move_error;
    if (!moveFileReplace(temp_path, path, &move_error)) {
        removeQuietly(temp_path);
        return {false, std::move(move_error)};
    }

    return {true, {}};
}

AtomicFileTransaction::~AtomicFileTransaction() {
    if (!committed_ && !rolled_back_) {
        rollback();
    }
}

AtomicFileTransaction::AtomicFileTransaction(AtomicFileTransaction&& other) noexcept
    : entries_(std::move(other.entries_)),
      crash_marker_path_(std::move(other.crash_marker_path_)),
      crash_marker_info_(std::move(other.crash_marker_info_)),
      crash_marker_builder_(std::move(other.crash_marker_builder_)),
      crash_marker_written_(other.crash_marker_written_),
      committed_(other.committed_),
      rolled_back_(other.rolled_back_),
      backed_up_paths_(std::move(other.backed_up_paths_)),
      failed_restores_(std::move(other.failed_restores_)) {
    other.crash_marker_written_ = false;
    other.committed_ = true;
    other.rolled_back_ = true;
    other.entries_.clear();
}

AtomicFileTransaction& AtomicFileTransaction::operator=(
    AtomicFileTransaction&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    if (!committed_ && !rolled_back_) {
        rollback();
    }
    entries_ = std::move(other.entries_);
    crash_marker_path_ = std::move(other.crash_marker_path_);
    crash_marker_info_ = std::move(other.crash_marker_info_);
    crash_marker_builder_ = std::move(other.crash_marker_builder_);
    crash_marker_written_ = other.crash_marker_written_;
    committed_ = other.committed_;
    rolled_back_ = other.rolled_back_;
    backed_up_paths_ = std::move(other.backed_up_paths_);
    failed_restores_ = std::move(other.failed_restores_);
    other.crash_marker_written_ = false;
    other.committed_ = true;
    other.rolled_back_ = true;
    other.entries_.clear();
    return *this;
}

std::filesystem::path AtomicFileTransaction::stagePath(
    const std::filesystem::path& target,
    std::string* error_out) {
    if (target.empty()) {
        if (error_out) {
            *error_out = "Target file path is empty";
        }
        return {};
    }
    if (!ensureParentDirectory(target, error_out)) {
        return {};
    }
    return appendUtf8Suffix(
        target, ".tmp." + std::to_string(currentProcessId()) + "." +
                    std::to_string(nextTempSequence()));
}

void AtomicFileTransaction::registerTarget(const std::filesystem::path& target,
                                           const std::filesystem::path& staged_tmp) {
    const std::string target_key = Utils::pathComparisonKey(target);
    const std::filesystem::path norm_target = target.lexically_normal();
    for (auto& entry : entries_) {
        const bool same_target = !target_key.empty()
            ? (Utils::pathComparisonKey(entry.target) == target_key)
            : (entry.target.lexically_normal() == norm_target);
        if (same_target) {
            if (entry.staged_tmp != staged_tmp) {
                removeQuietly(entry.staged_tmp);
            }
            entry.target = target;
            entry.staged_tmp = staged_tmp;
            return;
        }
    }
    entries_.push_back(Entry{target, staged_tmp, {}, false, false, false});
}

void AtomicFileTransaction::setCrashMarker(const std::filesystem::path& marker_path,
                                           std::string_view info) {
    crash_marker_path_ = marker_path;
    crash_marker_info_.assign(info);
    crash_marker_builder_ = nullptr;
}

void AtomicFileTransaction::setCrashMarkerBuilder(
    const std::filesystem::path& marker_path,
    CrashMarkerBuilder builder) {
    crash_marker_path_ = marker_path;
    crash_marker_info_.clear();
    crash_marker_builder_ = std::move(builder);
}

AtomicWriteResult AtomicFileTransaction::commit(bool keep_backups) {
    if (committed_) {
        return {true, {}};
    }
    if (rolled_back_) {
        return {false, "Transaction has already been rolled back"};
    }
    if (entries_.empty()) {
        committed_ = true;
        return {true, {}};
    }

    for (auto& entry : entries_) {
        if (entry.target.empty() || entry.staged_tmp.empty()) {
            rollback();
            return {false, "Atomic transaction contains an empty target or staged path"};
        }
        std::error_code ec;
        const bool staged_ok = std::filesystem::exists(entry.staged_tmp, ec) &&
                               !ec && !std::filesystem::is_directory(entry.staged_tmp, ec);
        if (ec || !staged_ok) {
            const std::string err = "Staged file missing or invalid: '" +
                                    fromUtf8Path(entry.staged_tmp) + "'";
            rollback();
            return {false, err};
        }
        std::string dir_error;
        if (!ensureParentDirectory(entry.target, &dir_error)) {
            rollback();
            return {false, std::move(dir_error)};
        }

        std::error_code exists_ec;
        const bool exists = std::filesystem::exists(entry.target, exists_ec);
        if (exists_ec) {
            const std::string err = "Failed to inspect target '" +
                                    fromUtf8Path(entry.target) + "': " +
                                    Utils::formatErrorCode(exists_ec);
            rollback();
            return {false, err};
        }
        std::error_code dir_ec;
        const bool is_dir = exists && std::filesystem::is_directory(entry.target, dir_ec);
        if (dir_ec || is_dir) {
            const std::string err = "Target path is not a replaceable file: '" +
                                    fromUtf8Path(entry.target) + "'";
            rollback();
            return {false, err};
        }
        entry.had_existing = exists;
        entry.backup_path = appendUtf8Suffix(entry.target, "~");
    }

    if (!crash_marker_path_.empty()) {
        std::vector<std::filesystem::path> pending_backups;
        pending_backups.reserve(entries_.size());
        for (const auto& entry : entries_) {
            if (entry.had_existing) {
                pending_backups.push_back(entry.backup_path);
            }
        }

        std::string payload;
        if (crash_marker_builder_) {
            if (!pending_backups.empty()) {
                payload = crash_marker_builder_(pending_backups);
            }
        } else {
            payload = crash_marker_info_;
            if (payload.empty()) {
                for (const auto& backup_path : pending_backups) {
                    payload += fromUtf8Path(backup_path);
                    payload.push_back('\n');
                }
            }
        }

        if (!payload.empty()) {
            const AtomicWriteResult marker_res =
                writeFileAtomically(crash_marker_path_, payload, false);
            if (!marker_res.ok) {
                rollback();
                return {false, "Failed to write crash marker: " + marker_res.error};
            }
            crash_marker_written_ = true;
        }
    }

    backed_up_paths_.clear();
    for (auto& entry : entries_) {
        if (!entry.had_existing) {
            continue;
        }
        std::string move_err;
        if (!moveFileReplace(entry.target, entry.backup_path, &move_err)) {
            std::string rb_err;
            rollback(&rb_err);
            return {false, rb_err.empty() ? move_err : (move_err + "; rollback: " + rb_err)};
        }
        entry.backed_up = true;
        backed_up_paths_.push_back(entry.backup_path);
    }

    for (auto& entry : entries_) {
        std::string move_err;
        if (!moveFileReplace(entry.staged_tmp, entry.target, &move_err)) {
            std::string rb_err;
            rollback(&rb_err);
            return {false, rb_err.empty() ? move_err : (move_err + "; rollback: " + rb_err)};
        }
        entry.placed = true;
    }

    if (crash_marker_written_) {
        removeQuietly(crash_marker_path_);
        crash_marker_written_ = false;
    }
    if (!keep_backups) {
        for (const auto& entry : entries_) {
            if (entry.backed_up) {
                removeQuietly(entry.backup_path);
            }
        }
        backed_up_paths_.clear();
    }

    committed_ = true;
    return {true, {}};
}

bool AtomicFileTransaction::rollback(std::string* error_out) {
    if (committed_ || rolled_back_) {
        return failed_restores_.empty();
    }

    failed_restores_.clear();
    std::string combined_errors;

    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        auto& entry = *it;
        if (!entry.placed && !entry.staged_tmp.empty()) {
            removeQuietly(entry.staged_tmp);
        }

        if (entry.backed_up) {
            std::string restore_err;
            if (!moveFileReplace(entry.backup_path, entry.target, &restore_err)) {
                spdlog::error("[AtomicFile] Failed to restore backup '{}' -> '{}': {}",
                              fromUtf8Path(entry.backup_path),
                              fromUtf8Path(entry.target), restore_err);
                failed_restores_.push_back(entry.backup_path);
                if (!combined_errors.empty()) {
                    combined_errors += "; ";
                }
                combined_errors += restore_err;
            } else {
                entry.backed_up = false;
                entry.placed = false;
            }
        } else if (entry.placed) {
            removeQuietly(entry.target);
            entry.placed = false;
        }
    }

    if (crash_marker_written_ && failed_restores_.empty()) {
        removeQuietly(crash_marker_path_);
        crash_marker_written_ = false;
    }
    if (failed_restores_.empty()) {
        backed_up_paths_.clear();
    } else {
        backed_up_paths_ = failed_restores_;
    }

    rolled_back_ = true;
    if (error_out && !combined_errors.empty()) {
        *error_out = std::move(combined_errors);
    }
    return failed_restores_.empty();
}

} // namespace MapEditor::IO
