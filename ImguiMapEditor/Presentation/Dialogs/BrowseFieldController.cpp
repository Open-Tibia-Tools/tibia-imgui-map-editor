#include "Presentation/Dialogs/BrowseFieldController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Tile.h"
#include "Presentation/Dialogs/TileStackActionDispatcher.h"
#include <type_traits>
#include <variant>

namespace MapEditor::Presentation {

bool BrowseFieldController::openForTile(const Domain::Position &pos,
                                        const OpenContext &ctx) {
  if (!ctx.dialog || !ctx.map || !pos.isValid()) {
    return false;
  }

  tile_pos_ = pos;
  session_id_ = ctx.session_id;
  open_ = true;
  ctx.dialog->open(ctx.initial_item_instance_id);
  return true;
}

void BrowseFieldController::cancel(UI::BrowseFieldDialog *dialog) noexcept {
  if (dialog) {
    dialog->close();
  }
  open_ = false;
  session_id_ = 0u;
  tile_pos_ = {};
}

void BrowseFieldController::cancelIfSession(
    SessionID session_id, UI::BrowseFieldDialog *dialog) noexcept {
  if (open_ && session_id_ == session_id) {
    cancel(dialog);
  }
}

void BrowseFieldController::processFrame(const ProcessContext &ctx) {
  if (!open_ || !ctx.dialog) {
    return;
  }
  if (!ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    if (!ctx.read_only) {
      cancel(ctx.dialog);
    }
    return;
  }

  const Domain::ChunkedMap &map = *ctx.document->getMap();
  const Domain::Tile *tile = map.getTile(tile_pos_);

  const UI::BrowseFieldDialog::RenderContext render_ctx{
      .map = &map,
      .tile = tile,
      .tile_pos = tile_pos_,
      .client_data = ctx.client_data,
      .sprite_manager = ctx.sprite_manager,
      .brushes = ctx.brushes,
      .brush_controller = ctx.brush_controller,
      .technical_items = ctx.technical_items,
      .read_only = ctx.read_only,
  };

  const auto action = ctx.dialog->render(render_ctx);
  if (ctx.read_only) {
    return;
  }
  if (UI::hasBrowseFieldAction(action)) {
    (void)handleAction(action, ctx);
  }
  if (!ctx.dialog->isOpen() && open_) {
    open_ = false;
    session_id_ = 0u;
    tile_pos_ = {};
  }
}

bool BrowseFieldController::handleAction(const UI::BrowseFieldAction &action,
                                         const ProcessContext &ctx) {
  if (!open_) {
    return false;
  }
  return std::visit(
      [&](const auto &act) -> bool {
        using T = std::decay_t<decltype(act)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return false;
        } else if constexpr (std::is_same_v<T, UI::BrowseFieldCloseAction>) {
          cancel(ctx.dialog);
          return true;
        } else {
          return handleStackAction(act, ctx);
        }
      },
      action);
}

bool BrowseFieldController::handleStackAction(
    const UI::Properties::TileStackAction &action, const ProcessContext &ctx) {
  if (!open_ || !action.hasAction()) {
    return false;
  }
  if (!ctx.document || !ctx.document->getMap() ||
      ctx.active_session_id != session_id_) {
    return false;
  }

  const auto res = TileStackActionDispatcher::dispatch(
      action,
      TileStackActionDispatcher::Context{
          .document = ctx.document,
          .history = ctx.history,
          .client_data = ctx.client_data,
          .brushes = ctx.brushes,
          .mutable_brushes = ctx.mutable_brushes,
          .brush_controller = ctx.brush_controller,
          .tile_pos = tile_pos_,
          .on_open_properties = ctx.on_open_properties,
          .on_select_raw = ctx.on_select_raw,
          .on_context_action = ctx.on_context_action,
          .show_notifications = ctx.show_notifications,
          .notify_noop_actions = true,
          .feedback = ctx.feedback,
      });

  if (res.mutated && res.updated_target.has_value() && ctx.dialog) {
    ctx.dialog->setSelectedInstanceId(res.updated_target->instance_id);
  }
  return res.handled;
}

} // namespace MapEditor::Presentation
