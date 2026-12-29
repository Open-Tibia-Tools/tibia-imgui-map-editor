#pragma once

#include <vector>

namespace MapEditor {

namespace Domain {
struct CopiedTile;
class IZoneClipboardPayload;
struct Position;
} // namespace Domain

namespace Core {

/**
 * Narrow role interface for interactive floating paste-preview lifecycle.
 * Uses forward declarations to avoid coupling Core/ to Domain/ headers.
 */
class ISessionPasteView {
public:
  virtual ~ISessionPasteView() = default;

  [[nodiscard]] virtual bool isPasting() const = 0;
  [[nodiscard]] virtual bool isPasteReplaceMode() const = 0;
  virtual void
  startPaste(const std::vector<Domain::CopiedTile> &tiles,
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
