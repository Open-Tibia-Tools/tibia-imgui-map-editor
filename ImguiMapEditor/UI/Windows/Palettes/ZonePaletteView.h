#pragma once

#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>

namespace MapEditor::UI {

/**
 * Hardcoded "Zone" palette hosting the pluggable ZonePanelRegistry
 * (Canary / TFS / future zone systems). Uses the app-scoped registry from
 * HardcodedPaletteContext when wired (fallback local registry for isolated tests).
 */
class ZonePaletteView final : public IHardcodedPalette {
public:
  ZonePaletteView();

  [[nodiscard]] std::string_view id() const noexcept override { return "zone"; }
  [[nodiscard]] std::string_view displayName() const noexcept override {
    return "Zone";
  }
  [[nodiscard]] const char *icon() const noexcept override;
  [[nodiscard]] bool
  isAvailable(const HardcodedPaletteContext &ctx) const noexcept override;

  void onActivated(const HardcodedPaletteContext &ctx) override;
  void onSessionUnbound() override;
  void renderControls(const HardcodedPaletteContext &ctx,
                      bool horizontal) override;
  void renderBody(const HardcodedPaletteContext &ctx,
                  bool horizontal) override;
  [[nodiscard]] float
  footerHeight(const HardcodedPaletteContext &ctx) const noexcept override;
  void renderFooter(const HardcodedPaletteContext &ctx) override;
  void renderModals(const HardcodedPaletteContext &ctx) override;

  [[nodiscard]] uint16_t getActiveZoneId() const noexcept {
    return activeZoneId_;
  }

private:
  [[nodiscard]] IZonePanelView *
  resolveView(const HardcodedPaletteContext &ctx) const;
  [[nodiscard]] static ZonePanelContext
  buildPanelContext(const HardcodedPaletteContext &ctx);

  mutable ZonePanelRegistry fallbackRegistry_;
  mutable ZonePanelRegistry *lastRegistry_ = nullptr;
  uint16_t activeZoneId_ = 0;
};

} // namespace MapEditor::UI
