#pragma once

#include "IO/Zones/ZoneCodecRegistry.h"
#include "Domain/Zones/ZoneToolRegistry.h"
#include "UI/Panels/Zones/ZonePanelRegistry.h"
#include <memory>

namespace MapEditor::AppLogic {

struct ZoneSystemBundle {
  std::unique_ptr<IO::ZoneCodecRegistry> codecs;
  std::unique_ptr<Domain::ZoneToolRegistry> tools;
  std::unique_ptr<UI::ZonePanelRegistry> panels;
};

[[nodiscard]] ZoneSystemBundle createDefaultZoneSystems();

} // namespace MapEditor::AppLogic
