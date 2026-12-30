#pragma once
#include "Core/ISessionTabProvider.h"
#include "Services/ClipboardService.h"
#include "Domain/CopyBuffer.h"
#include "EditorSession.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace MapEditor::Services {
class ClientDataService;
}

namespace MapEditor::Rendering {
class RenderingManager;
}

namespace MapEditor::AppLogic {

/**
 * Manages multiple editor sessions (tabs).
 * Owns the shared CopyBuffer for cross-tab clipboard operations.
 */
class MapTabManager : public Core::ISessionTabProvider {
public:
  MapTabManager();
  ~MapTabManager() override;

  // Set client data service for session creation
  void setClientData(Services::ClientDataService *client_data) {
    client_data_ = client_data;
  }

  // Set rendering manager for render state lifecycle
  void setRenderingManager(Rendering::RenderingManager *rendering_manager) {
    rendering_manager_ = rendering_manager;
  }

  // Non-copyable
  MapTabManager(const MapTabManager &) = delete;
  MapTabManager &operator=(const MapTabManager &) = delete;

  // Tab management
  /**
   * Open an existing map as a new tab.
   * @param map The loaded map to open
   * @param path File path (empty for new/untitled maps)
   * @return Tab index of the opened map
   */
  int openMap(std::unique_ptr<Domain::ChunkedMap> map,
              const std::filesystem::path &path = {});

  /**
   * Extract all sessions from the manager without destroying them.
   * Used for deferred destruction to avoid GPU resource hazards.
   */
  std::vector<std::unique_ptr<EditorSession>> extractAllSessions();

  /**
   * Extract a session from the manager without destroying it.
   * Used for deferred destruction to avoid GPU resource hazards.
   * @param index Tab index to extract
   * @return Unique pointer to the extracted session, or nullptr if invalid
   * index
   */
  std::unique_ptr<EditorSession> extractSession(int index);

  // Active tab
  void setActiveTab(int index) override;
  int getActiveTabIndex() const override { return active_index_; }
  EditorSession *getActiveSession() override;
  const EditorSession *getActiveSession() const override;

  // Core::IActiveSessionProvider interface
  Core::IMapDocumentView *getActiveDocumentView() override {
    return getActiveSession();
  }
  const Core::IMapDocumentView *getActiveDocumentView() const override {
    return getActiveSession();
  }
  Core::ISessionHistoryView *getActiveHistoryView() override {
    return getActiveSession();
  }
  const Core::ISessionHistoryView *getActiveHistoryView() const override {
    return getActiveSession();
  }
  Core::ISessionPasteView *getActivePasteView() override {
    return getActiveSession();
  }
  const Core::ISessionPasteView *getActivePasteView() const override {
    return getActiveSession();
  }
  Services::ClipboardService *getClipboardService() override {
    return &clipboard_;
  }
  const Services::ClipboardService *getClipboardService() const override {
    return &clipboard_;
  }

  // Tab queries
  int getTabCount() const override { return static_cast<int>(sessions_.size()); }
  EditorSession *getSession(int index) override;
  const EditorSession *getSession(int index) const override;
  [[nodiscard]] EditorSession *
  findSessionById(EditorSession::SessionID session_id,
                  int *out_index = nullptr) noexcept;
  [[nodiscard]] const EditorSession *
  findSessionById(EditorSession::SessionID session_id,
                  int *out_index = nullptr) const noexcept;
  [[nodiscard]] int
  findSessionByPath(const std::filesystem::path &path) const;
  bool hasUnsavedChanges() const;

  // Clipboard (shared across all tabs)
  Services::ClipboardService &getClipboard() { return clipboard_; }
  const Services::ClipboardService &getClipboard() const { return clipboard_; }
  Domain::CopyBuffer &getCopyBuffer() { return copybuffer_; }

  // Unnamed map counter (monotonic, never reuses, resets on app restart)
  uint32_t nextUnnamedNumber() { return next_unnamed_number_++; }

  // Events - callback receives (old_index, new_index) for proper state
  // save/restore
  using TabChangedCallback = std::function<void(int old_index, int new_index)>;
  void setTabChangedCallback(TabChangedCallback cb) {
    on_tab_changed_ = std::move(cb);
  }

  // Session modification callback - tagged with owning SessionID
  using SessionModifiedCallback =
      std::function<void(EditorSession::SessionID session_id, bool modified)>;
  void setSessionModifiedCallback(SessionModifiedCallback cb) {
    on_session_modified_ = std::move(cb);
  }
  using SessionTilesMutatedCallback = std::function<void(
      EditorSession::SessionID session_id, std::span<const Domain::Position>)>;
  void setSessionTilesMutatedCallback(SessionTilesMutatedCallback cb) {
    on_session_tiles_mutated_ = std::move(cb);
  }
  using SessionFormatProfileChangedCallback =
      std::function<void(EditorSession::SessionID session_id)>;
  void setSessionFormatProfileChangedCallback(
      SessionFormatProfileChangedCallback cb) {
    on_session_format_profile_changed_ = std::move(cb);
  }
  using SessionMapBoundsChangedCallback = std::function<void(
      EditorSession::SessionID session_id, uint16_t width, uint16_t height)>;
  void setSessionMapBoundsChangedCallback(SessionMapBoundsChangedCallback cb) {
    on_session_map_bounds_changed_ = std::move(cb);
  }

private:
  std::vector<std::unique_ptr<EditorSession>> sessions_;
  int active_index_ = -1;

  Domain::CopyBuffer copybuffer_; // Shared across all tabs
  Services::ClipboardService clipboard_;
  TabChangedCallback on_tab_changed_;
  SessionModifiedCallback on_session_modified_;
  SessionTilesMutatedCallback on_session_tiles_mutated_;
  SessionFormatProfileChangedCallback on_session_format_profile_changed_;
  SessionMapBoundsChangedCallback on_session_map_bounds_changed_;
  Services::ClientDataService *client_data_ = nullptr;
  Rendering::RenderingManager *rendering_manager_ = nullptr;
  EditorSession::SessionID next_session_id_ = 1;
  uint32_t next_unnamed_number_ = 1;
};

} // namespace MapEditor::AppLogic
