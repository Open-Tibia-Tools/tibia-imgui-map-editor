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
