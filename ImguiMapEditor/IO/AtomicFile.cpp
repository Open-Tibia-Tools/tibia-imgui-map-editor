#include "IO/AtomicFile.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>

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
#include <unistd.h>
#endif

namespace MapEditor::IO {

namespace {

uint64_t currentProcessId() {
#ifdef _WIN32
    return static_cast<uint64_t>(GetCurrentProcessId());
#else
    return static_cast<uint64_t>(getpid());
#endif
}

void removeQuietly(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

#ifdef _WIN32
std::string formatWin32Error(DWORD code) {
    char* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                        FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageA(
        flags, nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer), 0, nullptr);
    std::string message;
    if (length > 0 && buffer != nullptr) {
        message.assign(buffer, length);
        while (!message.empty() &&
               (message.back() == '\r' || message.back() == '\n' ||
                message.back() == ' ')) {
            message.pop_back();
        }
    } else {
        message = "Win32 error " + std::to_string(code);
    }
    if (buffer != nullptr) {
        LocalFree(buffer);
    }
    return message;
}
#endif

} // namespace

AtomicWriteResult writeFileAtomically(const std::filesystem::path& path,
                                      std::string_view content,
                                      bool create_backup) {
    if (path.empty()) {
        return {false, "Target file path is empty"};
    }

    std::error_code ec;
    const auto parent = path.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            return {false, "Failed to create directory '" + parent.string() +
                               "': " + ec.message()};
        }
    }

    static std::atomic<uint64_t> s_temp_seq{0};
    const uint64_t pid = currentProcessId();
    const uint64_t seq = s_temp_seq.fetch_add(1, std::memory_order_relaxed);

    std::filesystem::path temp_path = path;
    temp_path += "." + std::to_string(pid) + "." + std::to_string(seq) + ".tmp";

    {
        std::ofstream out(temp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            return {false, "Failed to create temp file '" + temp_path.string() + "'"};
        }

        if (!content.empty()) {
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
        }
        out.flush();
        if (!out.good()) {
            out.close();
            removeQuietly(temp_path);
            return {false, "Failed to write/flush temp file '" + temp_path.string() + "'"};
        }

        out.close();
        if (out.fail()) {
            removeQuietly(temp_path);
            return {false, "Failed to close temp file '" + temp_path.string() + "'"};
        }
    }

    if (create_backup) {
        std::error_code exists_ec;
        if (std::filesystem::exists(path, exists_ec) && !exists_ec) {
            std::filesystem::path bak_path = path;
            bak_path += ".bak";
            std::error_code copy_ec;
            std::filesystem::copy_file(
                path, bak_path,
                std::filesystem::copy_options::overwrite_existing, copy_ec);
            if (copy_ec) {
                spdlog::warn("[AtomicFile] Failed to create backup '{}': {}",
                             bak_path.string(), copy_ec.message());
            }
        }
    }

#ifdef _WIN32
    constexpr DWORD kMoveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    constexpr int kMaxAttempts = 4;
    DWORD last_error = 0;
    bool moved = false;

    for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
        if (MoveFileExW(temp_path.c_str(), path.c_str(), kMoveFlags) != 0) {
            moved = true;
            break;
        }
        last_error = GetLastError();
        if (last_error != ERROR_SHARING_VIOLATION &&
            last_error != ERROR_ACCESS_DENIED) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5 * (attempt + 1)));
    }

    if (!moved) {
        removeQuietly(temp_path);
        return {false, "Failed to replace '" + path.string() + "': " +
                           formatWin32Error(last_error)};
    }
#else
    std::filesystem::rename(temp_path, path, ec);
    if (ec) {
        removeQuietly(temp_path);
        return {false, "Failed to replace '" + path.string() + "': " + ec.message()};
    }
#endif

    return {true, {}};
}

} // namespace MapEditor::IO
