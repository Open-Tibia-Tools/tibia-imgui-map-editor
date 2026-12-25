#pragma once
#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Core/ISessionPasteView.h"
#include "Domain/CopyBuffer.h"
#include <concepts>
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

  // === Narrow Role-Interface API ===

  /**
   * Copy selected entities from document + selection views to buffer.
   * @return Number of tiles copied
   */
  size_t copy(const Core::IMapDocumentView &document,
              const Core::ISessionHistoryView &history);

  /**
   * Cut selected entities (copy + undoable delete from map).
   * Records a full HistoryManager operation via history.getHistoryManager().
   * @return Number of tiles cut
   */
  size_t cut(Core::IMapDocumentView &document,
             Core::ISessionHistoryView &history,
             std::vector<Domain::Position> *out_affected_tiles = nullptr);

  /**
   * Start interactive paste preview mode in session.
   * @return Number of tiles in clipboard
   */
  size_t paste(Core::ISessionPasteView &paste_view);

  // Convenience overloads for composite session types implementing both roles.
  template <typename Session>
    requires std::derived_from<Session, Core::IMapDocumentView> &&
             std::derived_from<Session, Core::ISessionHistoryView>
  size_t copy(const Session &session) {
    return copy(static_cast<const Core::IMapDocumentView &>(session),
                static_cast<const Core::ISessionHistoryView &>(session));
  }

  template <typename Session>
    requires std::derived_from<Session, Core::IMapDocumentView> &&
             std::derived_from<Session, Core::ISessionHistoryView>
  size_t cut(Session &session,
             std::vector<Domain::Position> *out_affected_tiles = nullptr) {
    return cut(static_cast<Core::IMapDocumentView &>(session),
               static_cast<Core::ISessionHistoryView &>(session),
               out_affected_tiles);
  }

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
  size_t cutImpl(Domain::ChunkedMap *map,
                 Services::Selection::SelectionService &selection,
                 Domain::History::HistoryManager *history,
                 std::vector<Domain::Position> *out_affected_tiles,
                 const CutOptions &options, bool *out_modified);

  Domain::CopyBuffer &buffer_;
};

} // namespace MapEditor::Services
