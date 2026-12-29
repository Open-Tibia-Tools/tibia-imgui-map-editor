#pragma once
#include "Domain/CopyBuffer.h"
#include "Domain/Position.h"
#include <cstddef>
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

struct ClipboardPasteOptions {
  bool merge_paste = false;
  bool replace_mode = false;
  bool select_pasted = true;
  bool borderize_paste = false;
  const ::MapEditor::Brushes::BrushRegistry *brush_registry = nullptr;
  std::function<void(const std::vector<Domain::Position> &)> on_borderize_tiles;
  std::vector<Domain::Position> *out_affected_tiles = nullptr;
  const Domain::IZoneClipboardPayload *zone_payload = nullptr;
};

/**
 * Dedicated collaborator that commits copied clipboard tiles onto a ChunkedMap
 * with undo history, zone payload remapping, optional post-paste borderization,
 * and pasted-entity reselection.
 */
class ClipboardPasteExecutor {
public:
  using PasteOptions = ClipboardPasteOptions;

  static size_t commitTiles(
      const std::vector<Domain::CopyBuffer::CopiedTile> &tiles,
      Domain::ChunkedMap *map,
      Services::Selection::SelectionService *selection,
      Domain::History::HistoryManager *history,
      const Domain::Position &target_pos, const PasteOptions &options = {});
};

} // namespace MapEditor::Services
