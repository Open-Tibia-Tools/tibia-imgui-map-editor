#include "Platform/SdlFileDialogService.h"

#include "Platform/SdlWindow.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <spdlog/spdlog.h>
#include <system_error>
#include <utility>

namespace MapEditor::Platform {

struct SdlFileDialogService::DialogRequestContext {
    std::weak_ptr<SharedQueue> queue;
    Core::FileDialogOwnerToken owner;
    Callback callback;
    std::vector<std::pair<std::string, std::string>> filter_strings;
    std::vector<SDL_DialogFileFilter> sdl_filters;
    std::string default_location;
};

namespace {

[[nodiscard]] constexpr char preferredSeparatorChar() noexcept {
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

[[nodiscard]] constexpr bool isPathSeparator(char ch) noexcept {
    return ch == '/' || ch == '\\';
}

[[nodiscard]] SDL_Window* resolveSdlWindow(const SdlWindow* window) noexcept {
    return window ? window->getNativeHandle() : nullptr;
}

[[nodiscard]] std::filesystem::path resolveNearestExistingDirectory(
    const std::filesystem::path& dir) {
    if (dir.empty()) {
        return {};
    }
    std::filesystem::path cur = dir.lexically_normal();
    while (!cur.empty() && cur.filename().empty() && cur != cur.root_path()) {
        const auto parent = cur.parent_path();
        if (parent == cur) {
            break;
        }
        cur = parent;
    }

    std::error_code ec;
    while (!cur.empty()) {
        ec.clear();
        if (std::filesystem::is_directory(cur, ec) && !ec) {
            return Utils::safeAbsolutePath(cur).lexically_normal();
        }
        const auto parent = cur.parent_path();
        if (parent.empty() || parent == cur) {
            break;
        }
        cur = parent;
    }
    return {};
}

[[nodiscard]] bool isWindowsReservedDeviceStem(std::string_view name) noexcept {
    const size_t dot = name.find('.');
    const std::string_view stem =
        (dot == std::string_view::npos) ? name : name.substr(0, dot);
    if (stem.empty() || stem.size() > 4u) {
        return false;
    }
    if (Utils::equalsIgnoreCaseAscii(stem, "CON") ||
        Utils::equalsIgnoreCaseAscii(stem, "PRN") ||
        Utils::equalsIgnoreCaseAscii(stem, "AUX") ||
        Utils::equalsIgnoreCaseAscii(stem, "NUL")) {
        return true;
    }
    if (stem.size() == 4u && stem[3] >= '1' && stem[3] <= '9') {
        const std::string_view prefix = stem.substr(0, 3);
        if (Utils::equalsIgnoreCaseAscii(prefix, "COM") ||
            Utils::equalsIgnoreCaseAscii(prefix, "LPT")) {
            return true;
        }
    }
    return false;
}

} // namespace

SdlFileDialogService::SdlFileDialogService()
    : queue_(std::make_shared<SharedQueue>()) {}

SdlFileDialogService::~SdlFileDialogService() {
    if (!queue_) {
        return;
    }
    std::lock_guard<std::mutex> lock(queue_->mutex);
    queue_->alive = false;
    queue_->completed.clear();
}

std::string SdlFileDialogService::normalizeFilterPattern(std::string_view pattern) {
    std::string result;
    size_t start = 0;

    while (start <= pattern.size()) {
        const size_t delim = pattern.find_first_of(",;", start);
        const std::string_view raw_token = (delim == std::string_view::npos)
            ? pattern.substr(start)
            : pattern.substr(start, delim - start);
        std::string_view token = Utils::trimAsciiWhitespace(raw_token);

        if (token == "*" || token == "*.*") {
            return "*";
        }

        while (!token.empty() && (token.front() == '*' || token.front() == '.')) {
            token.remove_prefix(1);
        }
        token = Utils::trimAsciiWhitespace(token);

        if (!token.empty()) {
            if (token == "*") {
                return "*";
            }
            if (!result.empty()) {
                result.push_back(';');
            }
            result.append(token);
        }

        if (delim == std::string_view::npos) {
            break;
        }
        start = delim + 1;
    }

    return result.empty() ? std::string("*") : result;
}

std::string SdlFileDialogService::sanitizeDefaultFilename(
    std::string_view filename) {
    std::string out;
    out.reserve(filename.size());
    for (const char ch : filename) {
        if (!Utils::isOsIllegalFilenameChar(ch)) {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();
    }
    if (out.empty() || out == "." || out == "..") {
        return {};
    }
    if (isWindowsReservedDeviceStem(out)) {
        out.insert(out.begin(), '_');
    }
    return out;
}

std::string SdlFileDialogService::formatDefaultDirectoryLocation(
    const std::filesystem::path& dir) {
    std::filesystem::path existing = resolveNearestExistingDirectory(dir);
    if (existing.empty()) {
        return {};
    }
    existing.make_preferred();
    std::string out = Utils::fromUtf8Path(existing);
    if (out.empty()) {
        return {};
    }
    if (!isPathSeparator(out.back())) {
        out.push_back(preferredSeparatorChar());
    }
    return out;
}

std::string SdlFileDialogService::formatDefaultSaveLocation(
    const std::filesystem::path& default_directory,
    std::string_view default_filename) {
    const std::filesystem::path existing_dir =
        resolveNearestExistingDirectory(default_directory);
    const std::string sanitized_name = sanitizeDefaultFilename(default_filename);

    if (sanitized_name.empty()) {
        return formatDefaultDirectoryLocation(existing_dir);
    }

    if (existing_dir.empty()) {
        std::string out;
        out.reserve(sanitized_name.size() + 2u);
        out.push_back('.');
        out.push_back(preferredSeparatorChar());
        out.append(sanitized_name);
        return out;
    }

    std::filesystem::path target = existing_dir / Utils::toUtf8Path(sanitized_name);
    target = target.lexically_normal();
    target.make_preferred();
    std::string out = Utils::fromUtf8Path(target);
    while (!out.empty() && isPathSeparator(out.back())) {
        out.pop_back();
    }
    return out;
}

Core::FileDialogResult SdlFileDialogService::parseSdlCallbackResult(
    const char* const* filelist,
    const char* sdl_error) {
    Core::FileDialogResult result;
    if (!filelist) {
        result.outcome = Core::FileDialogOutcome::Error;
        result.error = (sdl_error && sdl_error[0] != '\0')
            ? std::string(sdl_error)
            : std::string("File dialog failed.");
        return result;
    }

    if (!filelist[0]) {
        result.outcome = Core::FileDialogOutcome::Cancelled;
        return result;
    }

    result.outcome = Core::FileDialogOutcome::Selected;
    for (size_t i = 0; filelist[i] != nullptr; ++i) {
        if (filelist[i][0] != '\0') {
            result.paths.push_back(Utils::toUtf8Path(filelist[i]));
        }
    }
    if (result.paths.empty()) {
        result.outcome = Core::FileDialogOutcome::Cancelled;
    }
    return result;
}

std::unique_ptr<SdlFileDialogService::DialogRequestContext>
SdlFileDialogService::buildRequestContext(
    const std::vector<Core::FileFilter>& filters,
    std::string default_location,
    Core::FileDialogOwnerToken owner,
    Callback callback) const {
    auto ctx = std::make_unique<DialogRequestContext>();
    ctx->queue = queue_;
    ctx->owner = std::move(owner);
    ctx->callback = std::move(callback);
    ctx->default_location = std::move(default_location);

    ctx->filter_strings.reserve(filters.size());
    ctx->sdl_filters.reserve(filters.size());
    for (const auto& f : filters) {
        std::string name = f.name.empty() ? std::string("Files") : f.name;
        std::string pattern = normalizeFilterPattern(f.pattern);
        ctx->filter_strings.emplace_back(std::move(name), std::move(pattern));
    }
    for (const auto& [name, pattern] : ctx->filter_strings) {
        ctx->sdl_filters.push_back(SDL_DialogFileFilter{name.c_str(), pattern.c_str()});
    }
    return ctx;
}

void SdlFileDialogService::deliverToQueue(
    const std::weak_ptr<SharedQueue>& weak_queue,
    Core::FileDialogOwnerToken owner,
    Callback callback,
    const char* const* filelist,
    const char* sdl_error) {
    Core::FileDialogResult result = parseSdlCallbackResult(filelist, sdl_error);
    if (result.outcome == Core::FileDialogOutcome::Error) {
        spdlog::error("SDL file dialog error: {}", result.error);
    }

    const auto q = weak_queue.lock();
    if (!q) {
        return;
    }

    std::lock_guard<std::mutex> lock(q->mutex);
    if (!q->alive) {
        return;
    }
    q->completed.push_back(CompletedDialog{
        std::move(owner),
        std::move(callback),
        std::move(result),
    });
}

void SdlFileDialogService::sdlDialogCallback(void* userdata,
                                             const char* const* filelist,
                                             int /*filter*/) {
    std::unique_ptr<DialogRequestContext> req(static_cast<DialogRequestContext*>(userdata));
    if (!req) {
        return;
    }
    deliverToQueue(req->queue,
                   std::move(req->owner),
                   std::move(req->callback),
                   filelist,
                   filelist ? nullptr : SDL_GetError());
}

void SdlFileDialogService::deliverDialogResult(
    Core::FileDialogOwnerToken owner,
    Callback callback,
    const char* const* filelist,
    const char* sdl_error) {
    deliverToQueue(queue_, std::move(owner), std::move(callback), filelist, sdl_error);
}

void SdlFileDialogService::showOpenFileDialog(
    const Core::OpenFileDialogOptions& options,
    Core::FileDialogOwnerToken owner,
    Callback callback) {
    if (!owner.isAlive() || !callback) {
        return;
    }
    auto req = buildRequestContext(
        options.filters,
        formatDefaultDirectoryLocation(options.default_directory),
        std::move(owner),
        std::move(callback));

    const SDL_DialogFileFilter* filter_ptr =
        req->sdl_filters.empty() ? nullptr : req->sdl_filters.data();
    const int filter_count = static_cast<int>(req->sdl_filters.size());
    const char* default_loc =
        req->default_location.empty() ? nullptr : req->default_location.c_str();
    SDL_Window* sdl_win = resolveSdlWindow(window_);

    SDL_ShowOpenFileDialog(&SdlFileDialogService::sdlDialogCallback,
                           req.release(),
                           sdl_win,
                           filter_ptr,
                           filter_count,
                           default_loc,
                           false);
}

void SdlFileDialogService::showSaveFileDialog(
    const Core::SaveFileDialogOptions& options,
    Core::FileDialogOwnerToken owner,
    Callback callback) {
    if (!owner.isAlive() || !callback) {
        return;
    }
    auto req = buildRequestContext(
        options.filters,
        formatDefaultSaveLocation(options.default_directory,
                                  options.default_filename),
        std::move(owner),
        std::move(callback));

    const SDL_DialogFileFilter* filter_ptr =
        req->sdl_filters.empty() ? nullptr : req->sdl_filters.data();
    const int filter_count = static_cast<int>(req->sdl_filters.size());
    const char* default_loc =
        req->default_location.empty() ? nullptr : req->default_location.c_str();
    SDL_Window* sdl_win = resolveSdlWindow(window_);

    SDL_ShowSaveFileDialog(&SdlFileDialogService::sdlDialogCallback,
                           req.release(),
                           sdl_win,
                           filter_ptr,
                           filter_count,
                           default_loc);
}

void SdlFileDialogService::showOpenFolderDialog(
    const Core::OpenFolderDialogOptions& options,
    Core::FileDialogOwnerToken owner,
    Callback callback) {
    if (!owner.isAlive() || !callback) {
        return;
    }
    auto req = buildRequestContext(
        {},
        formatDefaultDirectoryLocation(options.default_directory),
        std::move(owner),
        std::move(callback));

    const char* default_loc =
        req->default_location.empty() ? nullptr : req->default_location.c_str();
    SDL_Window* sdl_win = resolveSdlWindow(window_);

    SDL_ShowOpenFolderDialog(&SdlFileDialogService::sdlDialogCallback,
                             req.release(),
                             sdl_win,
                             default_loc,
                             false);
}

void SdlFileDialogService::drainMainThreadCallbacks() {
    if (!queue_) {
        return;
    }
    std::vector<CompletedDialog> pending;
    {
        std::lock_guard<std::mutex> lock(queue_->mutex);
        if (!queue_->alive || queue_->completed.empty()) {
            return;
        }
        pending.swap(queue_->completed);
    }

    for (auto& entry : pending) {
        if (entry.owner.isAlive() && entry.callback) {
            entry.callback(entry.result);
        }
    }
}

} // namespace MapEditor::Platform
