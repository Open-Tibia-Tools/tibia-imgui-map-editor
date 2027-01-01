#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace MapEditor::TestEntry {

inline std::string readTestEnvVar(const char* name) {
#ifdef _WIN32
    char* buf = nullptr;
    size_t len = 0;
    if (_dupenv_s(&buf, &len, name) == 0 && buf != nullptr) {
        std::string value(buf);
        std::free(buf);
        return value;
    }
    std::free(buf);
    return {};
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string{};
#endif
}

[[nodiscard]] inline const char* resolveTestSourceDir() {
    static const std::string kDir = []() -> std::string {
        if (std::string env_dir = readTestEnvVar("TME_TEST_SOURCE_DIR");
            !env_dir.empty()) {
            return env_dir;
        }
        std::error_code ec;
        const std::filesystem::path cwd = std::filesystem::current_path(ec);
        if (!ec) {
            for (const char* rel : {"../ImguiMapEditor", "../../ImguiMapEditor",
                                    "ImguiMapEditor"}) {
                const std::filesystem::path candidate = cwd / rel;
                std::error_code exists_ec;
                if (std::filesystem::is_regular_file(
                        candidate / "clients_templates.toml", exists_ec) &&
                    !exists_ec) {
                    std::error_code canon_ec;
                    const std::filesystem::path resolved =
                        std::filesystem::weakly_canonical(candidate, canon_ec);
                    const auto u8 = (canon_ec ? candidate : resolved).generic_u8string();
                    return std::string(u8.begin(), u8.end());
                }
            }
        }
        return "ImguiMapEditor";
    }();
    return kDir.c_str();
}

} // namespace MapEditor::TestEntry

#include "TmeTestSourceDirs.h"

#if defined(TME_STANDALONE_TEST_EXE)
#define TME_TEST_MAIN(Name) int main()
#else
#define TME_TEST_MAIN(Name) int tme_test_##Name##_main()
#endif
