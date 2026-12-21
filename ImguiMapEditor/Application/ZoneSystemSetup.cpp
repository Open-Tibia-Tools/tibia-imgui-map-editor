#include "ZoneSystemSetup.h"

namespace MapEditor::AppLogic {

ZoneSystemBundle createDefaultZoneSystems() {
  return ZoneSystemBundle{
      .codecs = std::make_unique<IO::ZoneCodecRegistry>(
          IO::ZoneCodecRegistry::createDefault()),
      .tools = std::make_unique<Services::ZoneToolRegistry>(
          Services::ZoneToolRegistry::createDefault()),
      .panels = std::make_unique<UI::ZonePanelRegistry>(
          UI::ZonePanelRegistry::createDefault()),
  };
}

} // namespace MapEditor::AppLogic
