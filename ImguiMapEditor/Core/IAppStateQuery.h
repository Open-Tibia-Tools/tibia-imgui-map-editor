#pragma once

namespace MapEditor::Core {

/**
 * Narrow read-only query for top-level application mode state, implemented by
 * AppStateManager. Decouples Controllers from concrete Application/AppStateManager.h.
 */
class IAppStateQuery {
public:
  virtual ~IAppStateQuery() = default;

  [[nodiscard]] virtual bool isInStartupState() const noexcept = 0;

protected:
  IAppStateQuery() = default;
  IAppStateQuery(const IAppStateQuery &) = default;
  IAppStateQuery &operator=(const IAppStateQuery &) = default;
  IAppStateQuery(IAppStateQuery &&) = default;
  IAppStateQuery &operator=(IAppStateQuery &&) = default;
};

} // namespace MapEditor::Core
