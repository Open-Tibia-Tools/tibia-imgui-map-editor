#pragma once

#include "Domain/ClientVersionTypes.h"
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
class ItemDefinitionStore;
} // namespace Domain

namespace IO {
class ZoneCodecRegistry;
} // namespace IO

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
 * never apply metadata to the wrong map, queries live ClientVersion and item
 * catalog providers on every frame/commit to prevent UAF on client reload,
 * drives live FormatChangeAnalysis pre-flight feedback, and commits via
 * MapPropertyService + optional undoable fluid subtype remapping.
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

  struct CatalogSnapshot {
    const Domain::ItemDefinitionStore *catalog = nullptr;
    uint64_t catalog_epoch = 0;
  };
  using CatalogProvider = std::function<CatalogSnapshot()>;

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
  void setCatalogProvider(CatalogProvider provider) {
    catalog_provider_ = std::move(provider);
  }
  void setZoneCodecRegistry(const IO::ZoneCodecRegistry *zone_codecs) noexcept {
    zone_codecs_ = zone_codecs;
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
    uint64_t map_instance_id = 0;
    uint32_t map_revision = 0;
    uint64_t catalog_epoch = 0;
    bool has_catalog = false;
    bool has_client_version = false;
    uint32_t client_version_index = 0;
    uint32_t client_version_number = 0;
    Domain::ItemDataSource client_data_source = Domain::ItemDataSource::OTB;
    uint32_t client_otb_major = 0;
    uint32_t client_otb_minor = 0;
    bool workspace_locked = false;
    Domain::MapFormatProfile proposed_profile{};
    uint32_t proposed_items_major = 0;
    uint32_t proposed_items_minor = 0;

    [[nodiscard]] bool operator==(const AnalysisKey &) const = default;
  };

  [[nodiscard]] const Domain::ClientVersion *resolveClientVersion(
      const Domain::ChunkedMap &map,
      const Domain::ClientVersion *transient_client_version = nullptr)
      const noexcept;
  [[nodiscard]] CatalogSnapshot resolveCatalog(
      const Core::IMapDocumentView *document,
      const Services::ClientDataService *transient_client_data = nullptr) const;
  [[nodiscard]] std::optional<Domain::FluidMapping>
  resolveDetectedFluidMapping(
      const Services::ClientDataService *client_data) const;
  [[nodiscard]] bool isWorkspaceIntentLocked() const;

  void refreshAnalysisIfNeeded(
      UI::MapPropertiesDialog &dialog, const Domain::ChunkedMap &map,
      const CatalogSnapshot &catalog_snap,
      const Services::ClientDataService *live_client_data,
      const Domain::ClientVersion *transient_client_version = nullptr);
  void commitEdit(const ProcessContext &ctx, bool close_after_commit);

  bool open_ = false;
  SessionID session_id_ = 0;
  UI::MapPropertiesDialog *active_dialog_ = nullptr;
  const Services::ClientVersionRegistry *versions_ = nullptr;
  std::optional<AnalysisKey> last_analysis_key_;

  SaveConvertedCopyCallback on_save_converted_copy_;
  DetectedFluidMappingProvider detected_fluid_mapping_provider_;
  WorkspaceIntentLockedProvider workspace_intent_locked_provider_;
  ClientVersionProvider client_version_provider_;
  CatalogProvider catalog_provider_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;
};

} // namespace Presentation
} // namespace MapEditor
