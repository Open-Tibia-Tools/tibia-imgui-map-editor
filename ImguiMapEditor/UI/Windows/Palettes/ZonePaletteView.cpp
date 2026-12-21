#include "UI/Windows/Palettes/ZonePaletteView.h"

#include "Domain/ChunkedMap.h"
#include "UI/Panels/Zones/IZonePanelView.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <imgui.h>

namespace MapEditor::UI {

ZonePaletteView::ZonePaletteView()
    : fallbackRegistry_(ZonePanelRegistry::createDefault()) {}

const char *ZonePaletteView::icon() const noexcept {
  return ICON_FA_VECTOR_SQUARE;
}

bool ZonePaletteView::isAvailable(
    const HardcodedPaletteContext &ctx) const noexcept {
  return ctx.map != nullptr && ctx.map->getFormatProfile().hasZones();
}

IZonePanelView *
ZonePaletteView::resolveView(const HardcodedPaletteContext &ctx) const {
  if (!ctx.map || !ctx.map->getFormatProfile().hasZones()) {
    return nullptr;
  }
  if (ctx.zonePanelRegistry) {
    lastRegistry_ = ctx.zonePanelRegistry;
  }
  ZonePanelRegistry *reg =
      ctx.zonePanelRegistry ? ctx.zonePanelRegistry : &fallbackRegistry_;
  return reg->find(ctx.map->getFormatProfile().zone_system_id);
}

ZonePanelContext
ZonePaletteView::buildPanelContext(const HardcodedPaletteContext &ctx) {
  return ZonePanelContext{
      .map = ctx.map,
      .history = ctx.history,
      .brushController = ctx.brushController,
      .onNavigateToPosition = ctx.onNavigateToPosition,
      .onMapModified = ctx.onMapModified,
      .onActiveZoneChanged = ctx.onActiveZoneChanged,
      .onNotify = ctx.onNotify,
  };
}

void ZonePaletteView::onActivated(const HardcodedPaletteContext &ctx) {
  if (activeZoneId_ != 0 && ctx.onActiveZoneChanged) {
    ctx.onActiveZoneChanged(activeZoneId_);
  }
}

void ZonePaletteView::onSessionUnbound() {
  activeZoneId_ = 0;
  for (const std::string_view sysId : {"canary", "tfs"}) {
    if (auto *v = fallbackRegistry_.find(sysId)) {
      v->onSessionUnbound();
    }
    if (lastRegistry_) {
      if (auto *v = lastRegistry_->find(sysId)) {
        v->onSessionUnbound();
      }
    }
  }
  lastRegistry_ = nullptr;
}

void ZonePaletteView::renderControls(const HardcodedPaletteContext &ctx,
                                     bool /*horizontal*/) {
  auto *view = resolveView(ctx);
  if (!view) {
    ImGui::TextDisabled("No zone system active");
    return;
  }
  view->renderControls(buildPanelContext(ctx), activeZoneId_);
}

void ZonePaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                 bool /*horizontal*/) {
  auto *view = resolveView(ctx);
  if (!view) {
    ImGui::TextDisabled(ICON_FA_VECTOR_SQUARE
                        " Active map has no zone system");
    return;
  }
  view->renderBody(buildPanelContext(ctx), activeZoneId_);
}

float ZonePaletteView::footerHeight(
    const HardcodedPaletteContext &ctx) const noexcept {
  auto *view = resolveView(ctx);
  return view ? view->footerHeight() : 0.0f;
}

void ZonePaletteView::renderFooter(const HardcodedPaletteContext &ctx) {
  auto *view = resolveView(ctx);
  if (!view) {
    return;
  }
  view->renderFooter(buildPanelContext(ctx), activeZoneId_);
}

void ZonePaletteView::renderModals(const HardcodedPaletteContext &ctx) {
  auto *view = resolveView(ctx);
  if (!view) {
    return;
  }
  view->renderModals(buildPanelContext(ctx), activeZoneId_);
}

} // namespace MapEditor::UI
