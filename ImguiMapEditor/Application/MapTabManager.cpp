#include "MapTabManager.h"
#include "Domain/MapInstance.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Utils/PathUtf8.h"
#include <spdlog/spdlog.h>
#include <utility>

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
    document->refreshDiskMtimeFromPath();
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

  // Wire SessionID-tagged callbacks dynamically so late callback registration
  // works and background tabs always attribute mutations to their own ID.
  session->setOnModifiedCallback([this, session_id](bool modified) {
    if (on_session_modified_) {
      on_session_modified_(session_id, modified);
    }
  });
  session->setOnTilesMutatedCallback(
      [this, session_id](std::span<const Domain::Position> positions) {
        if (on_session_tiles_mutated_) {
          on_session_tiles_mutated_(session_id, positions);
        }
      });
  session->setOnFormatProfileChangedCallback([this, session_id]() {
    if (on_session_format_profile_changed_) {
      on_session_format_profile_changed_(session_id);
    }
  });
  session->setOnMapBoundsChangedCallback(
      [this, session_id](uint16_t width, uint16_t height) {
        if (on_session_map_bounds_changed_) {
          on_session_map_bounds_changed_(session_id, width, height);
        }
      });

  sessions_.push_back(std::move(session));
  int new_index = static_cast<int>(sessions_.size()) - 1;

  // Auto-activate the new tab
  setActiveTab(new_index);

  return new_index;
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

EditorSession *MapTabManager::findSessionById(
    EditorSession::SessionID session_id, int *out_index) noexcept {
  return const_cast<EditorSession *>(
      std::as_const(*this).findSessionById(session_id, out_index));
}

const EditorSession *MapTabManager::findSessionById(
    EditorSession::SessionID session_id, int *out_index) const noexcept {
  if (out_index) {
    *out_index = -1;
  }
  if (session_id == 0u) {
    return nullptr;
  }
  for (size_t i = 0; i < sessions_.size(); ++i) {
    if (sessions_[i] && sessions_[i]->getID() == session_id) {
      if (out_index) {
        *out_index = static_cast<int>(i);
      }
      return sessions_[i].get();
    }
  }
  return nullptr;
}

int MapTabManager::findSessionByPath(const std::filesystem::path &path) const {
  if (path.empty()) {
    return -1;
  }
  const std::string target_key = Utils::pathComparisonKey(path);
  if (target_key.empty()) {
    return -1;
  }
  for (size_t i = 0; i < sessions_.size(); ++i) {
    if (!sessions_[i]) {
      continue;
    }
    const auto &existing = sessions_[i]->getFilePath();
    if (existing.empty()) {
      continue;
    }
    std::error_code ec;
    if (std::filesystem::equivalent(existing, path, ec) && !ec) {
      return static_cast<int>(i);
    }
    if (Utils::pathComparisonKey(existing) == target_key) {
      return static_cast<int>(i);
    }
  }
  return -1;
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
