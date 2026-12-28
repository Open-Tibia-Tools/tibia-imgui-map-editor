#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

#include "UI/Utils/IconTextureCache.h"

namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

struct ScopedCurrentPath {
  fs::path original;
  fs::path tempRoot;

  ScopedCurrentPath(const fs::path &root, const fs::path &target)
      : original(fs::current_path()), tempRoot(root) {
    fs::create_directories(target);
    fs::current_path(target);
  }

  ~ScopedCurrentPath() {
    std::error_code ec;
    fs::current_path(original, ec);
    ec.clear();
    fs::remove_all(tempRoot, ec);
  }
};

void testRelativeLoadFromNestedWorkingDir() {
  const fs::path tempRoot = fs::temp_directory_path() / "tme_icon_cache_cwd_test";
  const fs::path nestedCwd = tempRoot / "level1" / "level2";
  ScopedCurrentPath guard(tempRoot, nestedCwd);

  MapEditor::UI::IconTextureCache relCache;
  relCache.loadAll("assets/png");

  auto optionalBorder = relCache.getIcon("optional_border");
  require(optionalBorder.textureId != ImTextureID{},
          "Optional border icon should load via relative path from nested cwd");
  require(optionalBorder.width > 0 && optionalBorder.height > 0,
          "Optional border icon dimensions should be > 0");

  auto eraser = relCache.getIcon("eraser");
  require(eraser.textureId != ImTextureID{},
          "Eraser icon should load via relative path from nested cwd");
  require(eraser.width > 0 && eraser.height > 0,
          "Eraser icon dimensions should be > 0");

  std::cout << "Nested working directory icon cache fallback test OK" << std::endl;
}

void testPNGIconCacheLoading() {
  if (!glfwInit()) {
    throw std::runtime_error("Failed to initialize GLFW");
  }

  glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
  GLFWwindow *window =
      glfwCreateWindow(100, 100, "Headless Test Context", nullptr, nullptr);
  if (!window) {
    glfwTerminate();
    throw std::runtime_error("Failed to create headless GLFW window");
  }

  glfwMakeContextCurrent(window);
  if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
    glfwDestroyWindow(window);
    glfwTerminate();
    throw std::runtime_error("Failed to initialize GLAD loader");
  }

  try {
    MapEditor::UI::IconTextureCache cache;
    fs::path projectRoot = BRUSH_SETTINGS_TESTS_SOURCE_DIR;
    fs::path assetsDir = projectRoot.parent_path() / "assets" / "png";

    std::cout << "[Test] Loading assets from resolved dir: "
              << assetsDir.string() << std::endl;
    cache.loadAll(assetsDir.string());

    auto eraserInfo = cache.getIcon("eraser");
    require(eraserInfo.textureId != ImTextureID{},
            "Eraser icon texture should be loaded");
    require(eraserInfo.width > 0 && eraserInfo.height > 0,
            "Eraser icon dimensions should be > 0");

    auto pzInfo = cache.getIcon("protection_zone");
    require(pzInfo.textureId != ImTextureID{},
            "PZ icon texture should be loaded");

    auto npcSpawnInfo = cache.getIcon("place_npc_spawn");
    require(npcSpawnInfo.textureId != ImTextureID{} &&
                npcSpawnInfo.width == 32 && npcSpawnInfo.height == 32,
            "place_npc_spawn 32x32 icon texture should be loaded");

    testRelativeLoadFromNestedWorkingDir();

    glfwDestroyWindow(window);
    glfwTerminate();
    std::cout << "PNG Icon Cache tests OK" << std::endl;
  } catch (const std::exception &) {
    glfwDestroyWindow(window);
    glfwTerminate();
    throw;
  }
}

} // namespace

int main() {
  try {
    testPNGIconCacheLoading();
    std::cout << "All BrushSettings GL tests passed successfully!"
              << std::endl;
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "Test suite failed: " << ex.what() << std::endl;
    return 1;
  }
}
