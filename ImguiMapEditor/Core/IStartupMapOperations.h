#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>

namespace MapEditor {

namespace Domain {
enum class FluidMapping : uint8_t;
struct NewMapConfig;
} // namespace Domain

namespace Core {

/**
 * Narrow startup map lifecycle operations contract implemented by
 * AppLogic::MapOperationHandler. Decouples Controllers/StartupController from
 * concrete Application/MapOperationHandler.h.
 */
class IStartupMapOperations {
public:
  virtual ~IStartupMapOperations() = default;

  [[nodiscard]] virtual std::optional<Domain::FluidMapping>
  getDetectedFluidMapping() const noexcept = 0;

  [[nodiscard]] virtual bool
  createAndSaveNewMap(const Domain::NewMapConfig &config,
                      const std::filesystem::path &save_path) = 0;

  virtual void handleOpenRecentMap(const std::filesystem::path &path,
                                   uint32_t index,
                                   bool ignore_signatures = false,
                                   bool skip_compat_check = false) = 0;

protected:
  IStartupMapOperations() = default;
  IStartupMapOperations(const IStartupMapOperations &) = default;
  IStartupMapOperations &operator=(const IStartupMapOperations &) = default;
  IStartupMapOperations(IStartupMapOperations &&) = default;
  IStartupMapOperations &operator=(IStartupMapOperations &&) = default;
};

} // namespace Core
} // namespace MapEditor
