#include "UI/Windows/Palettes/ZonePaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/Types/ZoneBrush.h"
#include "Core/ICanvasModeService.h"
#include "Domain/ChunkedMap.h"
#include "Domain/MapBrushSessionState.h"
#include "Domain/Zones/CanaryZoneStore.h"
#include "UI/Panels/Zones/IZonePanelView.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <imgui.h>

namespace MapEditor::UI {

ZonePaletteView::ZonePaletteView()
    : ownedRegistry_(
          std::make_unique<ZonePanelRegistry>(ZonePanelRegistry::createDefault())) {}

const char *ZonePaletteView::icon() const noexcept {
  return ICON_FA_VECTOR_SQUARE;
}

bool ZonePaletteView::isAvailable(
    const HardcodedPaletteContext &ctx) const noexcept {
  return ctx.map != nullptr && ctx.map->getFormatProfile().hasZones();
}

ZonePanelRegistry &
ZonePaletteView::syncRegistry(const HardcodedPaletteContext &ctx) {
  if (ctx.zonePanelRegistry) {
    if (!ownedRegistry_ || clonedFromRegistry_ != ctx.zonePanelRegistry) {
      ownedRegistry_ = ctx.zonePanelRegistry->clone();
      clonedFromRegistry_ = ctx.zonePanelRegistry;
    }
  } else if (!ownedRegistry_) {
    ownedRegistry_ =
        std::make_unique<ZonePanelRegistry>(ZonePanelRegistry::createDefault());
    clonedFromRegistry_ = nullptr;
  }
  return *ownedRegistry_;
}

IZonePanelView *
ZonePaletteView::resolveView(const HardcodedPaletteContext &ctx) {
  if (!ctx.map || !ctx.map->getFormatProfile().hasZones()) {
    return nullptr;
  }
  return syncRegistry(ctx).find(ctx.map->getFormatProfile().zone_system_id);
}

const IZonePanelView *
ZonePaletteView::resolveViewConst(
    const HardcodedPaletteContext &ctx) const noexcept {
  if (!ctx.map || !ctx.map->getFormatProfile().hasZones()) {
    return nullptr;
  }
  const std::string_view systemId = ctx.map->getFormatProfile().zone_system_id;
  if (ctx.zonePanelRegistry && clonedFromRegistry_ != ctx.zonePanelRegistry) {
    return ctx.zonePanelRegistry->find(systemId);
  }
  return ownedRegistry_ ? ownedRegistry_->find(systemId) : nullptr;
}

ZonePanelContext
ZonePaletteView::buildPanelContext(const HardcodedPaletteContext &ctx) {
  return ZonePanelContext{
      .map = ctx.map,
      .history = ctx.history,
      .brushController = ctx.brushController,
      .modeCoordinator = ctx.modeCoordinator,
      .feedbackSink = ctx.feedbackSink,
      .onNavigateToPosition = ctx.onNavigateToPosition,
      .onMapModified = ctx.onMapModified,
      .onActiveZoneChanged = ctx.onActiveZoneChanged,
  };
}

void ZonePaletteView::onActivated(const HardcodedPaletteContext &ctx) {
  (void)syncRegistry(ctx);
  if (ctx.map && ctx.map->getFormatProfile().hasZones()) {
    if (const auto *canary = ctx.map->getCanaryZoneStore()) {
      if (activeZoneId_ != 0 && canary->getZones().contains(activeZoneId_)) {
        if (ctx.brushController) {
          if (auto *zb = ctx.brushController->getZoneBrush()) {
            zb->setZoneId(activeZoneId_, ctx.map->getZoneName(activeZoneId_));
            if (ctx.modeCoordinator) {
              ctx.modeCoordinator->activateBrush(
                  zb, Core::BrushActivationReason::UserPick);
            }
          }
        }
        if (ctx.onActiveZoneChanged) {
          ctx.onActiveZoneChanged(activeZoneId_);
        }
        return;
      }
    } else if (ctx.map->getTfsZoneStore() != nullptr) {
      if (activeZoneId_ > 0) {
        if (ctx.brushController) {
          if (auto *zb = ctx.brushController->getZoneBrush()) {
            zb->setZoneId(activeZoneId_);
            if (ctx.modeCoordinator) {
              ctx.modeCoordinator->activateBrush(
                  zb, Core::BrushActivationReason::UserPick);
            }
          }
        }
        if (ctx.onActiveZoneChanged) {
          ctx.onActiveZoneChanged(activeZoneId_);
        }
        return;
      }
      if (ctx.brushController) {
        const auto *zb = ctx.brushController->getZoneBrush();
        if (zb && ctx.brushController->isCurrentBrush(zb) &&
            zb->getZoneId() == 0) {
          if (ctx.onActiveZoneChanged) {
            ctx.onActiveZoneChanged(0);
          }
          return;
        }
      }
    }
  }
  if (ctx.onActiveZoneChanged) {
    ctx.onActiveZoneChanged(0);
  }
  if (ctx.brushController && ctx.brushController->hasBrush() &&
      ctx.modeCoordinator) {
    ctx.modeCoordinator->setBaseTool(Core::CanvasBaseTool::Select);
  }
}

void ZonePaletteView::saveMapSessionState(
    Domain::MapBrushSessionState &out) const {
  if (activeZoneId_ != 0) {
    out.zone_id = activeZoneId_;
  }
}

void ZonePaletteView::restoreMapSessionState(
    const Domain::MapBrushSessionState &state, const Domain::ChunkedMap *map) {
  activeZoneId_ = 0;
  if (!map || !map->getFormatProfile().hasZones()) {
    return;
  }
  if (const auto *canary = map->getCanaryZoneStore()) {
    if (state.zone_id != 0 && canary->getZones().contains(state.zone_id)) {
      activeZoneId_ = state.zone_id;
    }
  } else if (map->getTfsZoneStore() != nullptr) {
    activeZoneId_ = state.zone_id;
  }
}

void ZonePaletteView::onSessionUnbound() {
  activeZoneId_ = 0;
  if (ownedRegistry_) {
    for (const auto &v : ownedRegistry_->all()) {
      if (v) {
        v->onSessionUnbound();
      }
    }
  }
}

void ZonePaletteView::onMapSessionChanged() {
  onSessionUnbound();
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
  const auto *view = resolveViewConst(ctx);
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
  auto &reg = syncRegistry(ctx);
  auto *activeView = resolveView(ctx);
  if (activeView) {
    activeView->renderModals(buildPanelContext(ctx), activeZoneId_);
  }
  ZonePanelContext inactiveCtx{};
  uint16_t dummyZoneId = 0;
  for (const auto &v : reg.all()) {
    if (v && v.get() != activeView) {
      v->renderModals(inactiveCtx, dummyZoneId);
    }
  }
}

} // namespace MapEditor::UI
