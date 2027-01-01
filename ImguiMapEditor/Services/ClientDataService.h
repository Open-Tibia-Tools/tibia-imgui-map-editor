#pragma once

#include "Core/TileIndicatorTypes.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/CreatureType.h"
#include "Domain/FluidMapping.h"
#include "Domain/IClientDataProvider.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/MountDefinition.h"
#include "Domain/PreviewInteractionRules.h"
#include "IO/ISpriteSource.h"
#include "IO/Loader/SourceFragments.h"
#include "IO/OtbReader.h"
#include "Services/ClientCreatureRegistry.h"
#include "Services/GamePreview/PreviewInteractionCatalog.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace IO {
class ProtobufSpriteStore;
class SprReader;
struct DatResult;
} // namespace IO
namespace Services {

class TechnicalItemRegistry;

/**
 * Result of client data loading
 */
struct ClientDataResult {
    bool success = false;
    bool cancelled = false;
    std::string error;

    // Version info
    IO::OtbVersionInfo otb_version;
    uint32_t dat_signature = 0;
    uint32_t spr_signature = 0;

    // Statistics
    size_t item_count = 0;
    size_t outfit_count = 0;
    size_t effect_count = 0;
    size_t missile_count = 0;
    size_t sprite_count = 0;
    size_t creature_count = 0;
};

/**
 * Progress callback for loading operations
 */
using LoadProgressCallback = std::function<void(int percent, const std::string& status)>;

/**
 * Orchestrates loading of client data files (OTB, SRV, DAT, SPR, Protobuf/JSON).
 * Manages the item type database with server ID -> client ID mapping and
 * delegates creature/mount/outfit storage to ClientCreatureRegistry.
 */
class ClientDataService : public Domain::IClientDataProvider {
public:
    ClientDataService();
    ~ClientDataService() override;

    // Non-copyable
    ClientDataService(const ClientDataService&) = delete;
    ClientDataService& operator=(const ClientDataService&) = delete;

    /**
     * Load all client data for a specific version.
     * @param client_path Path to Tibia client directory
     * @param item_metadata_path Path to items.otb or items.srv file (unused for DAT/Protobuf)
     * @param client_version Client version with feature flags and configured paths
     * @param data_source The item configuration type (OTB, SRV, DAT, or Protobuf)
     * @param progress Optional progress callback
     * @param ignore_signatures If true, skip DAT/SPR signature validation checks
     * @return Result with load status and statistics
     */
    ClientDataResult load(const std::filesystem::path& client_path,
                          const std::filesystem::path& item_metadata_path,
                          const Domain::ClientVersion& client_version,
                          Domain::ItemDataSource data_source = Domain::ItemDataSource::OTB,
                          LoadProgressCallback progress = nullptr,
                          bool ignore_signatures = false,
                          const std::function<bool()>& is_cancelled = {});

    /**
     * Load creature data from creatures.xml.
     */
    bool loadCreatureData(
        const std::filesystem::path& creatures_xml_path,
        std::vector<const Domain::CreatureType*>* out_loaded = nullptr,
        bool standard = true);

    /**
     * Insert or update a single creature/NPC definition (used by XML/OT
     * importers). Validates outfit against loaded DAT and clears missing flag.
     */
    Domain::CreatureType* upsertCreatureType(const Domain::CreatureType& def,
                                             bool standard = false);

    /**
     * Load mount catalog from mounts.xml.
     */
    bool loadMountData(const std::filesystem::path& mounts_xml_path);

    /**
     * Load item game attributes from items.xml.
     * Must be called after load() - augments existing ItemType data.
     */
    bool loadItemData(const std::filesystem::path& items_xml_path);

    bool isLoaded() const { return loaded_; }
    uint32_t getClientVersion() const { return client_version_; }
    int getClientVersionNumber() const { return static_cast<int>(client_version_); }
    bool hasServerIdSupport() const { return max_server_id_ > 0; }
    Domain::ItemDataSource getDataSource() const { return data_source_; }
    void setDataSource(Domain::ItemDataSource data_source) noexcept { data_source_ = data_source; }

    // Resolved ID-space capabilities (single source of truth in ItemDefinitionResolver).
    [[nodiscard]] bool usesServerIdSpace() const noexcept;
    [[nodiscard]] bool usesClientIdAsItemId() const noexcept;

    [[nodiscard]] std::optional<Domain::FluidMapping> getDetectedFluidMapping() const noexcept {
        return detected_fluid_mapping_;
    }
    [[nodiscard]] uint64_t getCatalogEpoch() const noexcept { return catalog_epoch_; }

    const Domain::ItemDefinitionStore& getItemDefinitionStore() const override { return item_store_; }
    Domain::ItemDefinitionStore& getMutableItemDefinitionStore() { return item_store_; }

    const Domain::ItemType* getItemTypeByServerId(uint32_t server_id) const override {
        return item_store_.getItemTypeByServerId(server_id);
    }

    const Domain::ItemType* getItemTypeByClientId(uint32_t client_id) const {
        return item_store_.getItemTypeByClientId(client_id);
    }

    // Resolve item/lookItem by ServerID first, falling back to ClientID
    // only on client-ID-authoritative catalogs (DAT / Protobuf).
    [[nodiscard]] const Domain::ItemType* resolveItemTypeByLookId(uint32_t id) const;

    // Classify a resolved ItemType or raw item ID against TechnicalItemRegistry
    // using the active client's resolved ID-space capability (client-ID matching
    // when client_data is null).
    [[nodiscard]] static Core::TileIndicatorType classifyTechnicalItem(
        const Domain::ItemType* type,
        const ClientDataService* client_data,
        const TechnicalItemRegistry* tech_items) noexcept;
    [[nodiscard]] static Core::TileIndicatorType classifyTechnicalItemId(
        uint32_t item_id,
        const ClientDataService* client_data,
        const TechnicalItemRegistry* tech_items) noexcept;

    void registerDoorToggleMapping(uint16_t from_id, uint16_t to_id);
    void registerDoorTogglePair(uint16_t id_a, uint16_t id_b);
    [[nodiscard]] uint16_t resolveToggledDoorId(uint16_t server_id) const;

    bool loadPreviewItemsToml(const std::filesystem::path& toml_path,
                              bool layer_on_existing = false);
    void setPreviewInteractionConfig(Domain::PreviewInteractionConfig config);
    void rebuildPreviewInteractions();
    [[nodiscard]] const GamePreview::PreviewInteractionCatalog& getPreviewInteractions() const noexcept {
        return preview_interactions_;
    }

    const Domain::CreatureType* getCreatureType(const std::string& name) const {
        return creature_registry_.getCreatureType(name);
    }
    const Domain::CreatureType* getCreatureType(const std::string& name, bool isNpc) const {
        return creature_registry_.getCreatureType(name, isNpc);
    }
    [[nodiscard]] const Domain::CreatureType* findCreatureTypeAnyKind(std::string_view name) const {
        return creature_registry_.findCreatureTypeAnyKind(name);
    }
    Domain::CreatureType* addMissingCreatureType(const std::string& name, bool isNpc);
    [[nodiscard]] bool hasMissingCreatureTypes() const noexcept {
        return creature_registry_.hasMissingCreatureTypes();
    }
    [[nodiscard]] std::vector<const Domain::CreatureType*> getMissingCreatureTypes() const {
        return creature_registry_.getMissingCreatureTypes();
    }
    [[nodiscard]] const Domain::Outfit* resolveCreatureDisplayOutfitPtr(
        const Domain::Outfit* instanceOutfit,
        std::string_view name,
        bool isNpc) const override {
        return creature_registry_.resolveCreatureDisplayOutfitPtr(
            instanceOutfit, name, isNpc, loaded_);
    }
    [[nodiscard]] Domain::Outfit resolveCreatureDisplayOutfit(
        const Domain::Outfit& instanceOutfit,
        std::string_view name,
        bool isNpc) const {
        return creature_registry_.resolveCreatureDisplayOutfit(
            instanceOutfit, name, isNpc, loaded_);
    }
    const std::vector<Domain::MountDefinition>& getMounts() const {
        return creature_registry_.getMounts();
    }
    const Domain::MountDefinition* getMountByClientId(uint16_t client_id) const {
        return creature_registry_.getMountByClientId(client_id);
    }
    void registerOutfitData(IO::ClientItem outfit);

    const IO::ClientItem* getOutfitData(uint32_t lookType) const {
        return creature_registry_.getOutfitData(lookType);
    }
    const std::unordered_map<uint16_t, IO::ClientItem>& getOutfits() const {
        return creature_registry_.getOutfits();
    }
    size_t getOutfitCount() const { return creature_registry_.getOutfitCount(); }

    /**
     * Get legacy SPR reader (nullptr for Protobuf clients).
     */
    std::shared_ptr<IO::SprReader> getSpriteReader() { return spr_reader_; }
    const std::shared_ptr<IO::SprReader> getSpriteReader() const { return spr_reader_; }

    /**
     * Get unified sprite source (SprReader for legacy clients, ProtobufSpriteStore for Protobuf).
     */
    std::shared_ptr<IO::ISpriteSource> getSpriteSource() { return sprite_source_; }
    const std::shared_ptr<IO::ISpriteSource> getSpriteSource() const { return sprite_source_; }

    const std::vector<Domain::ItemType>& getItemTypes() const { return item_store_.getItemTypes(); }
    std::vector<Domain::ItemType>& getItemTypes() { return item_store_.getItemTypes(); }
    void rebuildItemIndexes() {
        item_store_.rebuildIndexes();
        rebuildPreviewInteractions();
        ++catalog_epoch_;
    }

    uint32_t getMaxServerId() const { return max_server_id_; }
    uint32_t getMaxClientId() const { return max_client_id_; }

    const std::vector<std::unique_ptr<Domain::CreatureType>>& getCreatures() const {
        return creature_registry_.getCreatures();
    }

    void clear();

private:
    ClientDataResult loadProtobuf(const std::filesystem::path& client_path,
                                  const Domain::ClientVersion& client_version,
                                  LoadProgressCallback progress,
                                  const std::function<bool()>& is_cancelled);

    void indexFragmentsAndStore(const std::vector<IO::ServerItemFragment>& server_items,
                                const IO::DatResult& dat_result,
                                Domain::ItemDataSource data_source);

    bool loaded_ = false;
    uint32_t client_version_ = 0;
    uint32_t max_server_id_ = 0;
    uint32_t max_client_id_ = 0;
    uint64_t catalog_epoch_ = 0;
    Domain::ItemDataSource data_source_ = Domain::ItemDataSource::OTB;
    std::optional<Domain::FluidMapping> detected_fluid_mapping_;

    // Item type storage
    Domain::ItemDefinitionStore item_store_;
    std::unordered_map<uint16_t, uint16_t> door_toggle_map_;
    Domain::PreviewInteractionConfig preview_interaction_config_{
        Domain::PreviewInteractionConfig::makeAttributeDefaults()
    };
    GamePreview::PreviewInteractionCatalog preview_interactions_;
    std::vector<IO::ServerItemFragment> server_item_fragments_;
    std::unordered_map<uint32_t, size_t> server_item_fragment_index_;
    std::vector<IO::ClientItem> client_item_fragments_;
    std::unordered_map<uint32_t, size_t> client_item_fragment_index_;

    // Creature, mount, and outfit catalog collaborator
    ClientCreatureRegistry creature_registry_;

    // Sprite sources
    std::shared_ptr<IO::ISpriteSource> sprite_source_;
    std::shared_ptr<IO::SprReader> spr_reader_;
    std::shared_ptr<IO::ProtobufSpriteStore> protobuf_sprite_store_;
};

} // namespace Services
} // namespace MapEditor
