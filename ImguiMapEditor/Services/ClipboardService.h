#pragma once
#include "Domain/CopyBuffer.h"
#include <functional>
#include <vector>

namespace MapEditor::Brushes {
class BrushRegistry;
}

namespace MapEditor::Domain {
class ChunkedMap;
class IZoneClipboardPayload;
namespace History {
class HistoryManager;
}
} // namespace MapEditor::Domain

namespace MapEditor::Services::Selection {
class SelectionService;
}

namespace MapEditor::Core {
class IEditorSessionView;
}

namespace MapEditor::Services {

/**
 * Handles pointer-free copy/cut/paste operations between editor sessions.
 * Operates on the shared CopyBuffer.
 */
class ClipboardService {
public:
  struct CutOptions {
    bool borderize_cut = false;
    const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr;
    std::function<void(const std::vector<Domain::Position> &)>
        on_borderize_tiles;
  };

  struct PasteOptions {
    bool merge_paste = false;
    bool replace_mode = false;
    bool select_pasted = true;
    bool borderize_paste = false;
    const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr;
    std::function<void(const std::vector<Domain::Position> &)>
        on_borderize_tiles;
    std::vector<Domain::Position> *out_affected_tiles = nullptr;
    const Domain::IZoneClipboardPayload *zone_payload = nullptr;
  };

  explicit ClipboardService(Domain::CopyBuffer &buffer);

  // === Session-Level API ===

  /**
   * Copy selected entities from session to buffer.
   * @return Number of tiles copied
   */
  size_t copy(const Core::IEditorSessionView &session);

  /**
   * Cut selected entities (copy + undoable delete from map).
   * Records a full HistoryManager operation via session.getHistoryManager().
   * @return Number of tiles cut
   */
  size_t cut(Core::IEditorSessionView &session,
             std::vector<Domain::Position> *out_affected_tiles = nullptr);

  /**
   * Start interactive paste preview mode in session.
   * @return Number of tiles in clipboard
   */
  size_t paste(Core::IEditorSessionView &session,
               const Domain::Position &target_pos);

  // === Pure Service-Level API (for direct callers & headless tests) ===

  size_t copy(const Domain::ChunkedMap *map,
              const Services::Selection::SelectionService &selection);

  size_t cut(Domain::ChunkedMap *map,
             Services::Selection::SelectionService &selection,
             Domain::History::HistoryManager *history = nullptr,
             std::vector<Domain::Position> *out_affected_tiles = nullptr,
             const CutOptions &options = {});

  size_t pasteAt(Domain::ChunkedMap *map,
                 Services::Selection::SelectionService *selection,
                 Domain::History::HistoryManager *history,
                 const Domain::Position &target_pos,
                 const PasteOptions &options = {}) const;

  static size_t commitTiles(
      const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
      Domain::ChunkedMap *map,
      Services::Selection::SelectionService *selection,
      Domain::History::HistoryManager *history,
      const Domain::Position &target_pos, const PasteOptions &options = {});

  // === Queries ===

  [[nodiscard]] bool canPaste() const;
  [[nodiscard]] int32_t getClipboardWidth() const;
  [[nodiscard]] int32_t getClipboardHeight() const;
  [[nodiscard]] size_t getItemCount() const { return buffer_.size(); }
  [[nodiscard]] const Domain::CopyBuffer &getBuffer() const { return buffer_; }

private:
  Domain::CopyBuffer &buffer_;
};

} // namespace MapEditor::Services
