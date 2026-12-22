#include "ZonePanelRegistry.h"
#include "CanaryZonePanelView.h"
#include "TfsZonePanelView.h"

namespace MapEditor::UI {

void ZonePanelRegistry::registerView(std::unique_ptr<IZonePanelView> view) {
  if (!view) {
    return;
  }
  const std::string_view id = view->systemId();
  for (auto &existing : views_) {
    if (existing && existing->systemId() == id) {
      existing = std::move(view);
      return;
    }
  }
  views_.push_back(std::move(view));
}

IZonePanelView *ZonePanelRegistry::find(std::string_view system_id) noexcept {
  for (auto &v : views_) {
    if (v && v->systemId() == system_id) {
      return v.get();
    }
  }
  return nullptr;
}

const IZonePanelView *
ZonePanelRegistry::find(std::string_view system_id) const noexcept {
  for (const auto &v : views_) {
    if (v && v->systemId() == system_id) {
      return v.get();
    }
  }
  return nullptr;
}

std::unique_ptr<ZonePanelRegistry> ZonePanelRegistry::clone() const {
  auto copy = std::make_unique<ZonePanelRegistry>();
  for (const auto &v : views_) {
    if (v) {
      copy->registerView(v->clone());
    }
  }
  return copy;
}

ZonePanelRegistry ZonePanelRegistry::createDefault() {
  ZonePanelRegistry reg;
  reg.registerView(std::make_unique<CanaryZonePanelView>());
  reg.registerView(std::make_unique<TfsZonePanelView>());
  return reg;
}

} // namespace MapEditor::UI
