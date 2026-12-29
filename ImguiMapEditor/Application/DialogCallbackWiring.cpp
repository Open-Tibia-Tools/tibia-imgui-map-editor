#include "Application/DialogCallbackWiring.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

#include "Application/ClientVersionManager.h"
#include "Application/DialogContainer.h"
#include "Application/EditorSession.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Controllers/WorkspaceController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/FluidColorMap.h"
#include "Domain/GamePreviewState.h"
#include "Domain/MapFormatProfile.h"
#include "Domain/Position.h"
#include "IO/ISpriteSource.h"
#include "Presentation/Dialogs/MapParityValidatorController.h"
#include "Presentation/Dialogs/MapPropertiesController.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Frame/RenderingManager.h"
#include "Rendering/Map/MapRenderer.h"
#include "Rendering/Map/TileRenderer.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/SecondaryClientData.h"
#include "UI/Dialogs/ExportMinimapDialog.h"
#include "UI/Dialogs/SetOutfitDialog.h"
#include "UI/Map/MapPanel.h"
#include "UI/PreferencesDialog.h"
#include "UI/Windows/IngameBoxWindow.h"
#include "Utils/PathUtf8.h"

namespace MapEditor {

namespace {

Presentation::MapParityValidatorController::LiveContext
buildParityLiveContext(const DialogCallbackWiring::Context &ctx,
                       AppLogic::EditorSession *session) {
  Presentation::MapParityValidatorController::LiveContext live{};
  if (!session || !session->getMap()) {
    return live;
  }
  auto *client_data =
      (ctx.version_manager && ctx.version_manager->getClientData())
          ? ctx.version_manager->getClientData()
          : session->getClientData();
  live.session_id = session->getID();
  live.map = session->getMap();
  live.map_name = session->getDisplayName();
  live.catalog =
      client_data ? &client_data->getItemDefinitionStore() : nullptr;
  live.catalog_epoch = client_data ? client_data->getCatalogEpoch() : 0u;
  live.client_version =
      ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                          : nullptr;
  live.history = &session->getHistoryManager();
  return live;
}

void wireSetOutfitDialog(const DialogCallbackWiring::Context &ctx) {
  if (!ctx.ingame_box || !ctx.set_outfit) {
    return;
  }
  ctx.set_outfit->setAppSettings(ctx.app_settings);
  ctx.ingame_box->setOpenSetOutfitCallback(
      [d = ctx.set_outfit](
          const Domain::PreviewPlayerProfile &cur,
          Services::ClientDataService *cd, Services::SpriteManager *sm,
          std::function<void(const Domain::PreviewPlayerProfile &)> on_apply) {
        d->open(cur, cd, sm, std::move(on_apply));
      });
}

void wireParityValidatorDialog(const DialogCallbackWiring::Context &ctx) {
  if (ctx.dialogs) {
    auto &parity_ctrl = ctx.dialogs->map_parity_validator_controller;
    parity_ctrl.setLiveContextProvider([ctx]() {
      auto *session =
          ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
      return buildParityLiveContext(ctx, session);
    });
    parity_ctrl.setCallbacks(
        Presentation::MapParityValidatorController::Callbacks{
            .on_jump_to_pos =
                [mp = ctx.map_panel](const Domain::Position &pos) {
                  if (mp) {
                    mp->centerOnTile(pos);
                  }
                },
            .on_map_mutated =
                [tab_mgr = ctx.tab_manager, rm = ctx.rendering_manager](
                    Presentation::MapParityValidatorController::SessionID sid,
                    std::span<const Domain::Position> positions,
                    bool props_changed) {
                  if (!tab_mgr) {
                    return;
                  }
                  AppLogic::EditorSession *target = nullptr;
                  for (int i = 0; i < tab_mgr->getTabCount(); ++i) {
                    if (auto *s = tab_mgr->getSession(i);
                        s && s->getID() == sid) {
                      target = s;
                      break;
                    }
                  }
                  if (!target) {
                    return;
                  }
                  if (!positions.empty()) {
                    target->notifyTilesMutated(positions);
                  }
                  if (props_changed || positions.empty()) {
                    target->setModified(true);
                    if (rm) {
                      if (auto *state = rm->getRenderState(sid)) {
                        state->invalidateAll();
                      }
                    }
                  }
                },
        });
  }

  if (ctx.workspace_controller) {
    ctx.workspace_controller->setParitySessionBoundCallback(
        [ctx](Core::IEditorSessionView *session) {
          DialogCallbackWiring::bindParityValidatorSession(ctx, session);
        });
    ctx.workspace_controller->setParitySessionUnboundCallback(
        [dialogs = ctx.dialogs]() {
          if (dialogs) {
            dialogs->map_parity_validator_controller.resetSessionState();
          }
        });
  }
}

void wireMapPropertiesDialog(const DialogCallbackWiring::Context &ctx) {
  if (!ctx.map_properties_controller) {
    return;
  }
  ctx.map_properties_controller->setCatalogProvider(
      [vm = ctx.version_manager, tabs = ctx.tab_manager]()
          -> Presentation::MapPropertiesController::CatalogSnapshot {
        const Services::ClientDataService *cd =
            (vm && vm->getClientData()) ? vm->getClientData() : nullptr;
        if (!cd && tabs) {
          if (const auto *session = tabs->getActiveSession()) {
            cd = session->getClientData();
          }
        }
        return cd ? Presentation::MapPropertiesController::CatalogSnapshot{
                        &cd->getItemDefinitionStore(), cd->getCatalogEpoch()}
                  : Presentation::MapPropertiesController::CatalogSnapshot{};
      });
  ctx.map_properties_controller->setDetectedFluidMappingProvider(
      [vm = ctx.version_manager,
       tabs = ctx.tab_manager]() -> std::optional<Domain::FluidMapping> {
        if (vm && vm->getClientData()) {
          return vm->getClientData()->getDetectedFluidMapping();
        }
        if (tabs) {
          if (const auto *session = tabs->getActiveSession();
              session && session->getClientData()) {
            return session->getClientData()->getDetectedFluidMapping();
          }
        }
        return std::nullopt;
      });
  ctx.map_properties_controller->setWorkspaceIntentLockedProvider(
      [tabs = ctx.tab_manager]() -> bool {
        return tabs && tabs->getTabCount() > 1;
      });
  ctx.map_properties_controller->setClientVersionProvider(
      [vm = ctx.version_manager]() -> const Domain::ClientVersion * {
        return vm ? vm->getLoadedClientSnapshot() : nullptr;
      });
  ctx.map_properties_controller->setZoneCodecRegistry(
      ctx.map_operations ? ctx.map_operations->getZoneCodecRegistry()
                         : nullptr);
  ctx.map_properties_controller->setSaveConvertedCopyCallback(
      [ops = ctx.map_operations](const Domain::MapFormatProfile &profile,
                                 uint32_t items_major, uint32_t items_minor,
                                 bool remap_fluid_subtypes) {
        if (ops) {
          ops->handleSaveConvertedCopy(profile, items_major, items_minor,
                                       remap_fluid_subtypes);
        }
      });
}

void wireSecondaryClientPreferences(const DialogCallbackWiring::Context &ctx) {
  if (!ctx.preferences) {
    return;
  }

  ctx.preferences->setLoadSecondaryCallback(
      [ctx](const std::filesystem::path &folder_path) -> bool {
        if (!ctx.versions || !ctx.version_manager) {
          return false;
        }
        auto secondary = std::make_unique<Services::SecondaryClientData>();
        auto result = secondary->loadFromFolder(folder_path, *ctx.versions);
        if (!result.success) {
          spdlog::error("Failed to load secondary client: {}", result.error);
          ctx.preferences->setSecondaryClientProvider(nullptr);
          return false;
        }
        if (ctx.config) {
          secondary->loadSettingsFromConfig(*ctx.config);
        }

        ctx.version_manager->setSecondaryClient(std::move(secondary));

        auto secondary_provider = [vm = ctx.version_manager]()
            -> Services::SecondaryClientData * {
          return vm ? vm->getSecondaryClient() : nullptr;
        };
        ctx.preferences->setSecondaryClientProvider(secondary_provider);

        if (ctx.version_manager->getSpriteManager()) {
          auto sprite_source_provider = [vm = ctx.version_manager]()
              -> IO::ISpriteSource * {
            auto *sec = vm ? vm->getSecondaryClient() : nullptr;
            return sec ? sec->getSpriteSource() : nullptr;
          };
          ctx.version_manager->getSpriteManager()
              ->setSecondarySpriteSourceProvider(sprite_source_provider);
        }

        if (ctx.rendering_manager && ctx.rendering_manager->getRenderer()) {
          ctx.rendering_manager->getRenderer()
              ->getTileRenderer()
              .setSecondaryClientProvider(secondary_provider);
          ctx.rendering_manager->invalidateCache();
        }

        spdlog::info("Secondary client v{} loaded: {} items",
                     result.client_version, result.item_count);
        return true;
      });

  ctx.preferences->setUnloadSecondaryCallback([ctx]() {
    if (ctx.version_manager && ctx.version_manager->hasSecondaryClient()) {
      ctx.version_manager->clearSecondaryClient();
      ctx.preferences->setSecondaryClientProvider(nullptr);

      if (ctx.version_manager->getSpriteManager()) {
        ctx.version_manager->getSpriteManager()
            ->setSecondarySpriteSourceProvider(nullptr);
      }
      if (ctx.rendering_manager && ctx.rendering_manager->getRenderer()) {
        ctx.rendering_manager->getRenderer()
            ->getTileRenderer()
            .setSecondaryClientProvider(nullptr);
        ctx.rendering_manager->invalidateCache();
      }

      spdlog::info("Secondary client unloaded");
    }
  });

  ctx.preferences->setToggleSecondaryCallback(
      [vm = ctx.version_manager, rm = ctx.rendering_manager](bool active) {
        if (vm && vm->hasSecondaryClient()) {
          vm->getSecondaryClient()->setActive(active);
          if (rm) {
            rm->invalidateCache();
          }
          spdlog::info("Secondary client {}",
                       active ? "activated" : "deactivated");
        }
      });

  ctx.preferences->setSecondaryClientProvider(
      [vm = ctx.version_manager]() -> Services::SecondaryClientData * {
        return vm ? vm->getSecondaryClient() : nullptr;
      });
}

} // namespace

void DialogCallbackWiring::wire(const Context &ctx) {
  wireSetOutfitDialog(ctx);
  wireSecondaryClientPreferences(ctx);
  wireParityValidatorDialog(ctx);
  wireMapPropertiesDialog(ctx);
}

void DialogCallbackWiring::openMapProperties(const Context &ctx) {
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  if (session && session->getMap() && ctx.map_properties_controller) {
    const auto *client_data =
        (ctx.version_manager && ctx.version_manager->getClientData())
            ? ctx.version_manager->getClientData()
            : session->getClientData();
    const auto *client_version =
        ctx.version_manager ? ctx.version_manager->getLoadedClientSnapshot()
                            : nullptr;
    (void)ctx.map_properties_controller->open({
        .dialog = ctx.map_properties,
        .map = session->getMap(),
        .versions = ctx.versions,
        .session_id = session->getID(),
        .client_data = client_data,
        .client_version = client_version,
    });
  }
}

void DialogCallbackWiring::openExportMinimap(const Context &ctx) {
  if (!ctx.export_minimap) {
    return;
  }
  auto *session =
      ctx.tab_manager ? ctx.tab_manager->getActiveSession() : nullptr;
  std::string base = "minimap";
  if (session && !session->getFilePath().empty()) {
    base = Utils::fromUtf8Path(session->getFilePath().stem());
  }
  const std::string dir =
      ctx.app_settings ? ctx.app_settings->minimapExportDir : "";
  const int16_t floor = ctx.map_panel ? ctx.map_panel->getCurrentFloor() : 7;
  ctx.export_minimap->show(dir, base, floor);
}

void DialogCallbackWiring::bindParityValidatorSession(
    const Context &ctx, Core::IEditorSessionView *session) {
  if (!ctx.dialogs) {
    return;
  }
  if (!session || !session->getMap()) {
    ctx.dialogs->map_parity_validator_controller.resetSessionState();
    return;
  }

  ctx.dialogs->map_parity_validator_controller.onSessionChanged(
      session->getID());
  if (ctx.version_manager && ctx.version_manager->getSpriteManager()) {
    ctx.version_manager->getSpriteManager()->setActiveFluidMapping(
        session->getMap()->getFormatProfile().fluid_mapping);
  }
}

} // namespace MapEditor
