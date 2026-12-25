#pragma once

#include "Domain/CopyBuffer.h"
#include "Domain/Position.h"
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace MapEditor {

namespace Brushes {
class BrushSystem;
}

namespace Domain {
class ChunkedMap;
class IZoneClipboardPayload;
namespace History {
class HistoryManager;
}
} // namespace Domain

namespace Services {
class ClientDataService;
struct ViewSettings;
namespace Preview {
class PreviewService;
}
namespace Selection {
class SelectionService;
}
} // namespace Services

namespace Core {

/**
 * Per-tab camera, floor, and lighting view state preserved across tab switches.
 */
struct SessionViewState {
  float camera_x = 0.0f;
  float camera_y = 0.0f;
  float zoom = 1.0f;
  int current_floor = 7;
  bool lighting_enabled = false;
  int server_light_intensity = 40;
  int server_light_color = 215;
  int client_ambient_percent = 0;
  int ambient_light = 128; // Legacy compat
  bool show_ingame_box = false;
};

/**
 * Per-tab Browse Tile window visibility state preserved across tab switches.
 */
struct BrowseTileState {
  bool is_open = false;
};

/**
 * Narrow, non-owning session interface implemented by AppLogic::EditorSession.
 * Lives in Core/ so UI/, Services/, and Controllers/ never depend on
 * Application/ or Rendering/.
 */
class IEditorSessionView {
public:
  virtual ~IEditorSessionView() = default;

  // Map & service access
  [[nodiscard]] virtual Domain::ChunkedMap *getMap() = 0;
  [[nodiscard]] virtual const Domain::ChunkedMap *getMap() const = 0;
  [[nodiscard]] virtual Services::ClientDataService *getClientData() const = 0;
  [[nodiscard]] virtual const Services::ViewSettings *
  getViewSettings() const noexcept = 0;
  [[nodiscard]] virtual Brushes::BrushSystem *
  getBrushSystem() const noexcept = 0;

  // Selection access & operations
  [[nodiscard]] virtual Services::Selection::SelectionService &
  getSelectionService() = 0;
  [[nodiscard]] virtual const Services::Selection::SelectionService &
  getSelectionService() const = 0;
  virtual void clearSelection() = 0;
  virtual void deleteSelection() = 0;

  // Undo/Redo & history
  [[nodiscard]] virtual bool canUndo() const = 0;
  [[nodiscard]] virtual bool canRedo() const = 0;
  virtual std::string undo() = 0;
  virtual std::string redo() = 0;
  [[nodiscard]] virtual Domain::History::HistoryManager &
  getHistoryManager() = 0;

  // Dirty / mutation notifications
  virtual void setModified(bool modified) = 0;
  [[nodiscard]] virtual uint64_t getMapMutationEpoch() const noexcept = 0;
  virtual void
  notifyTilesMutated(std::span<const Domain::Position> positions) = 0;

  // Paste preview mode
  [[nodiscard]] virtual bool isPasting() const = 0;
  [[nodiscard]] virtual bool isPasteReplaceMode() const = 0;
  virtual void
  startPaste(const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
             bool replace_mode = false,
             const Domain::IZoneClipboardPayload *zone_payload = nullptr) = 0;
  virtual void cancelPaste() = 0;
  virtual void confirmPaste(const Domain::Position &target_pos,
                            bool replace_mode = false) = 0;

  // Per-tab view state & preview service
  [[nodiscard]] virtual SessionViewState &getViewState() = 0;
  [[nodiscard]] virtual const SessionViewState &getViewState() const = 0;
  [[nodiscard]] virtual BrowseTileState &getBrowseTileState() = 0;
  [[nodiscard]] virtual const BrowseTileState &getBrowseTileState() const = 0;
  [[nodiscard]] virtual Services::Preview::PreviewService &
  getPreviewService() = 0;
  [[nodiscard]] virtual const Services::Preview::PreviewService &
  getPreviewService() const = 0;

protected:
  IEditorSessionView() = default;
  IEditorSessionView(const IEditorSessionView &) = default;
  IEditorSessionView &operator=(const IEditorSessionView &) = default;
  IEditorSessionView(IEditorSessionView &&) = default;
  IEditorSessionView &operator=(IEditorSessionView &&) = default;
};

} // namespace Core
} // namespace MapEditor
