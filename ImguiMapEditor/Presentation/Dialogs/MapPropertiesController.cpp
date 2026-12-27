#include "Presentation/Dialogs/MapPropertiesController.h"

#include "Core/IMapDocumentView.h"
#include "Core/ISessionHistoryView.h"
#include "Domain/ChunkedMap.h"
#include "Presentation/NotificationHelper.h"
#include "Services/Properties/MapPropertyService.h"
#include "UI/Dialogs/Properties/MapPropertiesDialog.h"

namespace MapEditor::Presentation {

namespace MapProps = Services::Properties::MapPropertyService;

bool MapPropertiesController::open(const OpenContext &ctx) {
  if (!ctx.dialog || !ctx.map) {
    return false;
  }

  const bool supported = MapProps::isSupported(*ctx.map);
  const auto metadata = MapProps::readMapMetadata(*ctx.map, ctx.versions);
  const auto edit = MapProps::readMapProperties(*ctx.map);

  session_id_ = ctx.session_id;
  open_ = true;
  active_dialog_ = ctx.dialog;
  ctx.dialog->open(edit, metadata, supported);
  return true;
}

void MapPropertiesController::cancel(UI::MapPropertiesDialog *dialog) noexcept {
  UI::MapPropertiesDialog *target = dialog ? dialog : active_dialog_;
  if (target) {
    target->reset();
  }
  open_ = false;
  session_id_ = 0u;
  active_dialog_ = nullptr;
}

void MapPropertiesController::cancelIfSession(
    SessionID session_id, UI::MapPropertiesDialog *dialog) noexcept {
  if (open_ && session_id_ == session_id) {
    cancel(dialog);
  }
}

void MapPropertiesController::processFrame(const ProcessContext &ctx) {
  if (!ctx.dialog) {
    return;
  }

  if (open_ && ctx.active_session_id != session_id_) {
    cancel(ctx.dialog);
    return;
  }

  const UI::MapPropertiesDialog::Result result = ctx.dialog->render();
  if (result == UI::MapPropertiesDialog::Result::None) {
    return;
  }

  const bool was_open = open_;
  const SessionID bound_session = session_id_;
  open_ = false;
  session_id_ = 0u;
  active_dialog_ = nullptr;

  if (result != UI::MapPropertiesDialog::Result::Confirmed || !was_open ||
      !ctx.document || !ctx.history || !ctx.document->getMap() ||
      ctx.active_session_id != bound_session) {
    return;
  }

  const auto plan = MapProps::planMapProperties(*ctx.document->getMap(),
                                                ctx.dialog->getEdit());
  if (!plan.supported || !plan.has_changes) {
    return;
  }

  if (MapProps::applyMapProperties(*ctx.document, *ctx.history, plan) &&
      ctx.show_notifications) {
    showSuccess("Map properties updated!", 2500);
  }
}

} // namespace MapEditor::Presentation
