#pragma once

#include "Domain/CopyBuffer.h"
#include "Domain/Position.h"
#include <vector>

namespace MapEditor {

namespace Domain {
class IZoneClipboardPayload;
}

namespace Core {

/**
 * Narrow role interface for interactive floating paste-preview lifecycle.
 * Isolates Domain/CopyBuffer.h coupling from non-paste consumers.
 */
class ISessionPasteView {
public:
  virtual ~ISessionPasteView() = default;

  [[nodiscard]] virtual bool isPasting() const = 0;
  [[nodiscard]] virtual bool isPasteReplaceMode() const = 0;
  virtual void
  startPaste(const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
             bool replace_mode = false,
             const Domain::IZoneClipboardPayload *zone_payload = nullptr) = 0;
  virtual void cancelPaste() = 0;
  virtual void confirmPaste(const Domain::Position &target_pos,
                            bool replace_mode = false) = 0;

protected:
  ISessionPasteView() = default;
  ISessionPasteView(const ISessionPasteView &) = default;
  ISessionPasteView &operator=(const ISessionPasteView &) = default;
  ISessionPasteView(ISessionPasteView &&) = default;
  ISessionPasteView &operator=(ISessionPasteView &&) = default;
};

} // namespace Core
} // namespace MapEditor
