#pragma once

#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include "UI/Windows/Palettes/IHardcodedPalette.h"

#include <cstdint>
#include <memory>

namespace MapEditor::UI {

/**
 * Hardcoded "Zone" palette hosting a per-window cloned ZonePanelRegistry
 * (Canary / TFS / future zone systems) so multi-window palettes keep isolated
 * modal and UI state while honoring custom registrations.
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
  void onMapSessionChanged() override;
  void saveMapSessionState(Domain::MapBrushSessionState &out) const override;
  void restoreMapSessionState(const Domain::MapBrushSessionState &state,
                              const Domain::ChunkedMap *map) override;
  void renderControls(const HardcodedPaletteContext &ctx,
                      bool horizontal) override;
  void renderBody(const HardcodedPaletteContext &ctx,
                  bool horizontal) override;
  [[nodiscard]] float
  footerHeight(const HardcodedPaletteContext &ctx) const noexcept override;
  void renderFooter(const HardcodedPaletteContext &ctx) override;
  void renderModals(const HardcodedPaletteContext &ctx) override;

  [[nodiscard]] IZonePanelView *
  resolveView(const HardcodedPaletteContext &ctx);

private:
  [[nodiscard]] ZonePanelRegistry &
  syncRegistry(const HardcodedPaletteContext &ctx);
  [[nodiscard]] const IZonePanelView *
  resolveViewConst(const HardcodedPaletteContext &ctx) const noexcept;
  [[nodiscard]] static ZonePanelContext
  buildPanelContext(const HardcodedPaletteContext &ctx);

  std::unique_ptr<ZonePanelRegistry> ownedRegistry_;
  const ZonePanelRegistry *clonedFromRegistry_ = nullptr;
  uint16_t activeZoneId_ = 0;
};

} // namespace MapEditor::UI
