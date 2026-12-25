#include "MapTabManager.h"
#include "Domain/MapInstance.h"
#include "Rendering/Frame/RenderingManager.h"
#include <spdlog/spdlog.h>

namespace MapEditor::AppLogic {

MapTabManager::MapTabManager() : clipboard_(copybuffer_) {}

MapTabManager::~MapTabManager() {
  if (rendering_manager_) {
    for (const auto &session : sessions_) {
      rendering_manager_->destroyRenderState(session->getID());
    }
  }
}

int MapTabManager::openMap(std::unique_ptr<Domain::ChunkedMap> map,
                           const std::filesystem::path &path) {
  if (!rendering_manager_) {
    spdlog::warn("MapTabManager: RenderingManager not set!");
  }

  // 1. Create Document (Domain)
  auto document = std::make_unique<Domain::MapInstance>(std::move(map));
  if (!path.empty()) {
    document->setFilePath(path);
  }

  // 2. Generate Session ID
  auto session_id = next_session_id_++;

  // 3. Create Render State (Presentation)
  if (rendering_manager_) {
    rendering_manager_->createRenderState(session_id, client_data_);
  }

  // 4. Create Session (App Logic View)
  auto session = std::make_unique<EditorSession>(std::move(document),
                                                 session_id, client_data_);

  // Wire up modification callback for cache invalidation
  if (on_session_modified_) {
    session->setOnModifiedCallback(on_session_modified_);
  }
  if (on_session_tiles_mutated_) {
    session->setOnTilesMutatedCallback(on_session_tiles_mutated_);
  }

  sessions_.push_back(std::move(session));
  int new_index = static_cast<int>(sessions_.size()) - 1;

  // Auto-activate the new tab
  setActiveTab(new_index);

  return new_index;
}

int MapTabManager::createNewMap(uint16_t width, uint16_t height,
                                uint32_t version) {
  auto map = std::make_unique<Domain::ChunkedMap>();
  map->createNew(width, height, version);
  return openMap(std::move(map));
}

void MapTabManager::closeTab(int index) {
  if (index < 0 || index >= static_cast<int>(sessions_.size())) {
    return;
  }

  // Calculate new active index BEFORE erasing
  int old_active = active_index_;
  int new_active = active_index_;

  if (sessions_.size() == 1) {
    // Last tab being closed
    new_active = -1;
  } else if (index == active_index_) {
    // Closing active tab - switch to previous or next
    new_active = (index > 0) ? index - 1 : 0;
  } else if (index < active_index_) {
    // Closing tab before active - active shifts down
    new_active = active_index_ - 1;
  }
  // else: closing tab after active - no change

  // Keep the closing session alive until after on_tab_changed_ has rebound
  // observers and UI consumers to the next active session (or nullptr).
  auto it = sessions_.begin() + index;
  std::unique_ptr<EditorSession> removed = std::move(*it);
  const auto session_id = removed->getID();

  sessions_.erase(it);
  active_index_ = new_active;

  // Fire callback only when the active tab changed (or no tabs remain).
  // Closing a background tab must not clobber the active tab's live state.
  if (on_tab_changed_ && (index == old_active || sessions_.empty())) {
    on_tab_changed_(-1, active_index_); // -1 means don't try to save old state
  }

  // Destroy render state and allow `removed` to destruct cleanly at scope exit.
  if (rendering_manager_) {
    rendering_manager_->destroyRenderState(session_id);
  }
}

std::vector<std::unique_ptr<EditorSession>>
MapTabManager::extractAllSessions() {
  // Note: This method does not check for unsaved changes. The caller must
  // ensure users are prompted before calling this (as done in
  // Application::changeClientVersion).
  std::vector<std::unique_ptr<EditorSession>> extracted;
  extracted.reserve(sessions_.size());

  // We do NOT destroy render states here, assuming caller wants to keep them
  // alive alongside the extracted sessions, OR caller will destroy everything.
  // Actually, if sessions are extracted, MapTabManager no longer tracks them.
  // This allows deferred destruction. RenderingManager still holds the states.
  // Caller must eventually ensure states are cleaned up via
  // RenderingManager::release() if resetting app, or if closing sessions
  // manually.

  for (auto &session : sessions_) {
    extracted.push_back(std::move(session));
  }

  int old_active = active_index_;
  sessions_.clear();
  active_index_ = -1;

  if (on_tab_changed_) {
    on_tab_changed_(old_active, active_index_);
  }

  return extracted;
}

std::unique_ptr<EditorSession> MapTabManager::extractSession(int index) {
  if (index < 0 || index >= static_cast<int>(sessions_.size())) {
    spdlog::warn("MapTabManager::extractSession - invalid index {}", index);
    return nullptr;
  }

  int old_active = active_index_;
  int new_active = active_index_;

  // Calculate new active index
  if (sessions_.size() == 1) {
    new_active = -1;
  } else if (index == active_index_) {
    new_active = (index > 0) ? index - 1 : 0;
  } else if (index < active_index_) {
    new_active = active_index_ - 1;
  }

  // Extract the session (move ownership out)
  std::unique_ptr<EditorSession> extracted = std::move(sessions_[index]);

  // Erase the empty slot
  sessions_.erase(sessions_.begin() + index);
  active_index_ = new_active;

  // Fire callback only when the active tab changed (or no tabs remain).
  // Closing a background tab must not clobber the active tab's live state.
  if (on_tab_changed_ && (index == old_active || sessions_.empty())) {
    on_tab_changed_(-1, active_index_);
  }

  return extracted;
}

void MapTabManager::setActiveTab(int index) {
  if (index < 0 || index >= static_cast<int>(sessions_.size())) {
    return;
  }

  if (active_index_ != index) {
    int old_index = active_index_;
    active_index_ = index;
    if (on_tab_changed_) {
      on_tab_changed_(old_index, active_index_);
    }
  }
}

EditorSession *MapTabManager::getActiveSession() {
  if (active_index_ < 0 ||
      active_index_ >= static_cast<int>(sessions_.size())) {
    return nullptr;
  }
  return sessions_[active_index_].get();
}

const EditorSession *MapTabManager::getActiveSession() const {
  if (active_index_ < 0 ||
      active_index_ >= static_cast<int>(sessions_.size())) {
    return nullptr;
  }
  return sessions_[active_index_].get();
}

EditorSession *MapTabManager::getSession(int index) {
  if (index < 0 || index >= static_cast<int>(sessions_.size())) {
    return nullptr;
  }
  return sessions_[index].get();
}

const EditorSession *MapTabManager::getSession(int index) const {
  if (index < 0 || index >= static_cast<int>(sessions_.size())) {
    return nullptr;
  }
  return sessions_[index].get();
}

bool MapTabManager::hasUnsavedChanges() const {
  for (const auto &session : sessions_) {
    if (session->isModified()) {
      return true;
    }
  }
  return false;
}

} // namespace MapEditor::AppLogic
