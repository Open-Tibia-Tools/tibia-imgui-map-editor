#pragma once

#include "Domain/FluidColorMap.h"
#include "Domain/MapFormatProfile.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor {

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
} // namespace Core

namespace Domain {
class ChunkedMap;
class ClientVersion;
} // namespace Domain

namespace Services {
class ClientDataService;
class ClientVersionRegistry;
} // namespace Services

namespace UI {
class MapPropertiesDialog;
} // namespace UI

namespace Presentation {

/**
 * Value-ownable Presentation controller for the non-modal MapPropertiesDialog.
 * Binds open edits to SessionID so tab switches, closes, or map reloads can
 * never apply metadata to the wrong map, drives live FormatChangeAnalysis
 * pre-flight feedback, and commits via MapPropertyService + optional undoable
 * fluid subtype remapping.
 */
class MapPropertiesController {
public:
  using SessionID = uint64_t;
  using SaveConvertedCopyCallback = std::function<void(
      const Domain::MapFormatProfile &, uint32_t items_major,
      uint32_t items_minor, bool remap_fluid_subtypes)>;
  using DetectedFluidMappingProvider =
      std::function<std::optional<Domain::FluidMapping>()>;
  using WorkspaceIntentLockedProvider = std::function<bool()>;
  using ClientVersionProvider = std::function<const Domain::ClientVersion *()>;

  struct OpenContext {
    UI::MapPropertiesDialog *dialog = nullptr;
    const Domain::ChunkedMap *map = nullptr;
    const Services::ClientVersionRegistry *versions = nullptr;
    SessionID session_id = 0;
    const Services::ClientDataService *client_data = nullptr;
    const Domain::ClientVersion *client_version = nullptr;
  };

  struct ProcessContext {
    UI::MapPropertiesDialog *dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    SessionID active_session_id = 0;
    bool show_notifications = true;
  };

  void setSaveConvertedCopyCallback(SaveConvertedCopyCallback callback) {
    on_save_converted_copy_ = std::move(callback);
  }
  void setDetectedFluidMappingProvider(DetectedFluidMappingProvider provider) {
    detected_fluid_mapping_provider_ = std::move(provider);
  }
  void setWorkspaceIntentLockedProvider(
      WorkspaceIntentLockedProvider provider) {
    workspace_intent_locked_provider_ = std::move(provider);
  }
  void setClientVersionProvider(ClientVersionProvider provider) {
    client_version_provider_ = std::move(provider);
  }

  [[nodiscard]] bool open(const OpenContext &ctx);

  void cancel(UI::MapPropertiesDialog *dialog = nullptr) noexcept;

  void cancelIfSession(SessionID session_id,
                       UI::MapPropertiesDialog *dialog = nullptr) noexcept;

  void processFrame(const ProcessContext &ctx);

  [[nodiscard]] bool isOpen() const noexcept { return open_; }
  [[nodiscard]] SessionID activeSessionId() const noexcept {
    return session_id_;
  }

private:
  struct AnalysisKey {
    const Domain::ChunkedMap *map = nullptr;
    uint32_t map_revision = 0;
    const Services::ClientDataService *client_data = nullptr;
    const Domain::ClientVersion *client_version = nullptr;
    bool workspace_locked = false;
    Domain::MapFormatProfile proposed_profile{};
    uint32_t proposed_items_major = 0;
    uint32_t proposed_items_minor = 0;

    [[nodiscard]] bool operator==(const AnalysisKey &) const = default;
  };

  [[nodiscard]] const Domain::ClientVersion *
  resolveClientVersion(const Domain::ChunkedMap &map) const noexcept;
  [[nodiscard]] std::optional<Domain::FluidMapping>
  resolveDetectedFluidMapping(
      const Services::ClientDataService *client_data) const;
  [[nodiscard]] bool isWorkspaceIntentLocked() const;

  void refreshAnalysisIfNeeded(UI::MapPropertiesDialog &dialog,
                               const Domain::ChunkedMap &map,
                               const Services::ClientDataService *client_data);
  void commitEdit(const ProcessContext &ctx, bool close_after_commit);

  bool open_ = false;
  SessionID session_id_ = 0;
  UI::MapPropertiesDialog *active_dialog_ = nullptr;
  const Services::ClientVersionRegistry *versions_ = nullptr;
  const Services::ClientDataService *open_client_data_ = nullptr;
  const Domain::ClientVersion *open_client_version_ = nullptr;
  std::optional<AnalysisKey> last_analysis_key_;

  SaveConvertedCopyCallback on_save_converted_copy_;
  DetectedFluidMappingProvider detected_fluid_mapping_provider_;
  WorkspaceIntentLockedProvider workspace_intent_locked_provider_;
  ClientVersionProvider client_version_provider_;
};

} // namespace Presentation
} // namespace MapEditor
