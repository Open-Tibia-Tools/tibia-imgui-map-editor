#pragma once

#include "Core/ScopedOwnerToken.h"
#include "Domain/FluidColorMap.h"
#include "Domain/MapFormatProfile.h"
#include <cstdint>
#include <functional>
#include <optional>

namespace MapEditor {

namespace Core {
class IMapDocumentView;
class ISessionHistoryView;
namespace UserFeedback {
class IFeedbackSink;
}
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
 * performs zero tile/chunk scans on open or edit, and commits via
 * MapPropertyService + optional undoable fluid subtype remapping.
 */
class MapPropertiesController final {
public:
  using SessionID = uint64_t;
  using FormatProfileChangedCallback = std::function<void(SessionID)>;
  using SaveConvertedCopyCallback = std::function<void(
      const Domain::MapFormatProfile &, uint32_t items_major,
      uint32_t items_minor, bool remap_fluid_subtypes)>;
  using SaveConvertedCopyForSessionCallback = std::function<void(
      SessionID session_id, const Domain::MapFormatProfile &,
      uint32_t items_major, uint32_t items_minor, bool remap_fluid_subtypes,
      std::function<void(bool accepted)> on_dialog_resolved)>;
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
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  struct ProcessContext {
    UI::MapPropertiesDialog *dialog = nullptr;
    Core::IMapDocumentView *document = nullptr;
    Core::ISessionHistoryView *history = nullptr;
    SessionID active_session_id = 0;
    bool show_notifications = true;
    Core::UserFeedback::IFeedbackSink *feedback = nullptr;
  };

  void setSaveConvertedCopyCallback(
      SaveConvertedCopyForSessionCallback callback) {
    on_save_converted_copy_ = std::move(callback);
  }
  void setSaveConvertedCopyCallback(SaveConvertedCopyCallback callback) {
    if (!callback) {
      on_save_converted_copy_ = nullptr;
      return;
    }
    on_save_converted_copy_ =
        [cb = std::move(callback)](
            SessionID, const Domain::MapFormatProfile &profile,
            uint32_t items_major, uint32_t items_minor,
            bool remap_fluid_subtypes,
            std::function<void(bool accepted)> on_dialog_resolved) {
          cb(profile, items_major, items_minor, remap_fluid_subtypes);
          if (on_dialog_resolved) {
            on_dialog_resolved(true);
          }
        };
  }
  void setFormatProfileChangedCallback(FormatProfileChangedCallback callback) {
    on_format_profile_changed_ = std::move(callback);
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
  void setFeedbackSink(Core::UserFeedback::IFeedbackSink *feedback) noexcept {
    feedback_sink_ = feedback;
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
  [[nodiscard]] Core::UserFeedback::IFeedbackSink *effectiveFeedback(
      Core::UserFeedback::IFeedbackSink *frame_feedback = nullptr)
      const noexcept {
    if (frame_feedback) {
      return frame_feedback;
    }
    return last_feedback_ ? last_feedback_ : feedback_sink_;
  }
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

  void syncFormatContext(
      UI::MapPropertiesDialog &dialog, const Domain::ChunkedMap &map,
      const Services::ClientDataService *live_client_data,
      const Domain::ClientVersion *transient_client_version = nullptr) const;
  [[nodiscard]] bool commitEdit(UI::MapPropertiesDialog &dialog,
                                Core::IMapDocumentView *document,
                                Core::ISessionHistoryView *history,
                                bool show_notifications,
                                Core::UserFeedback::IFeedbackSink *feedback,
                                bool close_after_commit);
  void triggerSaveConvertedCopy(UI::MapPropertiesDialog &dialog,
                                Core::IMapDocumentView *document,
                                bool show_notifications,
                                Core::UserFeedback::IFeedbackSink *feedback);

  bool open_ = false;
  bool converted_copy_dialog_pending_ = false;
  SessionID session_id_ = 0;
  UI::MapPropertiesDialog *active_dialog_ = nullptr;
  const Services::ClientVersionRegistry *versions_ = nullptr;
  Core::UserFeedback::IFeedbackSink *feedback_sink_ = nullptr;
  Core::UserFeedback::IFeedbackSink *last_feedback_ = nullptr;
  Core::ScopedOwner feedback_owner_{};

  SaveConvertedCopyForSessionCallback on_save_converted_copy_;
  FormatProfileChangedCallback on_format_profile_changed_;
  DetectedFluidMappingProvider detected_fluid_mapping_provider_;
  WorkspaceIntentLockedProvider workspace_intent_locked_provider_;
  ClientVersionProvider client_version_provider_;
  CatalogProvider catalog_provider_;
  const IO::ZoneCodecRegistry *zone_codecs_ = nullptr;
};

} // namespace Presentation
} // namespace MapEditor
