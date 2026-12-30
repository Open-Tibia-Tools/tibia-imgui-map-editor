#include "Tests/SystemFeedbackVisualCommon.h"
#include "Tests/TestTempDir.h"

#include "Rendering/Core/GpuFrameContext.h"
#include "Rendering/Core/GpuRenderTarget.h"
#include "Services/StoragePaths.h"
#include "Utils/PathUtf8.h"

#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor;
using namespace SystemFeedbackVisual;

std::optional<fs::path> resolveExplicitOutputDir(int argc, char **argv) {
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::string_view(argv[i]) == "--out-dir") {
      return Utils::toUtf8Path(argv[i + 1]);
    }
  }
  if (const char *env_dir = SDL_getenv("TME_SCREENSHOT_OUT_DIR");
      env_dir && *env_dir != '\0') {
    return Utils::toUtf8Path(env_dir);
  }
  return std::nullopt;
}

} // namespace

int main(int argc, char **argv) {
  try {
    const auto explicit_out = resolveExplicitOutputDir(argc, argv);
    std::optional<TestHarness::ScopedTempDir> scoped_out;
    if (!explicit_out.has_value()) {
      scoped_out.emplace("tme_sys_feedback_shots");
    }
    const fs::path out_dir =
        explicit_out.has_value() ? *explicit_out : scoped_out->path;
    std::error_code ec;
    fs::create_directories(out_dir, ec);
    require(!ec, "Failed to create screenshot output directory: " +
                     Utils::fromUtf8Path(out_dir));

    const fs::path shader_dir =
        Services::StoragePaths{}.findBundledShadersDir();
    require(!shader_dir.empty(),
            "Could not locate bundled compiled shaders directory");

    VisualProof::GpuOffscreenContext gpu(
        /*debug_gpu=*/true, /*requested_driver=*/{}, shader_dir, kShotWidth,
        kShotHeight, "SystemFeedbackVisualTests");
    VisualProof::ScopedImGuiSdl imgui(gpu.window(), gpu.device, kShotWidth,
                                      kShotHeight);
    Rendering::GpuFrameContext frame_ctx;
    Rendering::GpuRenderTarget target(gpu.device.handle());
    target.setClearColorHint(0.08f, 0.08f, 0.09f, 1.0f);
    require(target.resize(kShotWidth, kShotHeight),
            "GpuRenderTarget::resize failed");

    CaptureEnv env{gpu, imgui, frame_ctx, target, out_dir};
    runCoreScenarios(env);
    runImportScenarios(env);
    runPolishScenarios(env);

    target.reset();
    gpu.assertNoValidationErrors();
    std::cout << "ALL SystemFeedbackVisualTests PASSED (out_dir="
              << Utils::fromUtf8Path(out_dir) << ")\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "SystemFeedbackVisualTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
