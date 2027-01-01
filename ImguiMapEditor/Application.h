#pragma once

#include <memory>

namespace MapEditor {

/**
 * Main application composition root and main-loop host.
 * Owns top-level lifecycle ordering; delegates wiring, persistence, rendering,
 * close/exit flows, and workspace transitions to dedicated collaborators.
 */
class Application {
public:
  Application();
  ~Application();

  Application(const Application &) = delete;
  Application &operator=(const Application &) = delete;

  bool initialize();
  int run();
  void quit();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace MapEditor
