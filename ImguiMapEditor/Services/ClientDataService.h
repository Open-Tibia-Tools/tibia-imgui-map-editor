#pragma once
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "Domain/FluidColorMap.h"
#include "Domain/ItemType.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/PreviewInteractionRules.h"
#include "Services/GamePreview/PreviewInteractionCatalog.h"
#include "Domain/CreatureType.h"
#include "Domain/MountDefinition.h"
#include "IO/ISpriteSource.h"
#include "IO/OtbReader.h"
#include "IO/Protobuf/ProtobufSpriteStore.h"
#include "IO/SrvReader.h"
#include "IO/SprReader.h"
#include "IO/Readers/DatReaderFactory.h"
#include "IO/CreatureXmlReader.h"
#include "IO/ItemXmlReader.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace MapEditor {
namespace Services {

/**
 * Result of client data loading
 */
struct ClientDataResult {
    bool success = false;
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
 * Manages the item type database with server ID -> client ID mapping.
 */
class ClientDataService {
public:
    ClientDataService() = default;
    ~ClientDataService() = default;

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
                          bool ignore_signatures = false);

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
    [[nodiscard]] std::optional<Domain::FluidMapping> getDetectedFluidMapping() const noexcept {
        return detected_fluid_mapping_;
    }
    [[nodiscard]] uint64_t getCatalogEpoch() const noexcept { return catalog_epoch_; }

    const Domain::ItemDefinitionStore& getItemDefinitionStore() const { return item_store_; }
    Domain::ItemDefinitionStore& getMutableItemDefinitionStore() { return item_store_; }

    const Domain::ItemType* getItemTypeByServerId(uint32_t server_id) const {
        return item_store_.getItemTypeByServerId(server_id);
    }

    const Domain::ItemType* getItemTypeByClientId(uint32_t client_id) const {
        return item_store_.getItemTypeByClientId(client_id);
    }

    // Resolve item/lookItem by ServerID first, falling back to ClientID
    // only on Protobuf/DAT catalogs where ClientID is authoritative (never OTB).
    [[nodiscard]] const Domain::ItemType* resolveItemTypeByLookId(uint32_t id) const {
        if (const auto* by_sid = item_store_.getItemTypeByServerId(id)) {
            return by_sid;
        }
        if (data_source_ == Domain::ItemDataSource::Protobuf ||
            data_source_ == Domain::ItemDataSource::DAT) {
            return item_store_.getItemTypeByClientId(id);
        }
        return nullptr;
    }

    void registerDoorToggleMapping(uint16_t from_id, uint16_t to_id);
    void registerDoorTogglePair(uint16_t id_a, uint16_t id_b);
    [[nodiscard]] uint16_t resolveToggledDoorId(uint16_t server_id) const;
    [[nodiscard]] uint16_t resolveOpenedHoleId(uint16_t server_id) const noexcept;

    bool loadPreviewItemsToml(const std::filesystem::path& toml_path,
                              bool layer_on_existing = false);
    void setPreviewInteractionConfig(Domain::PreviewInteractionConfig config);
    void rebuildPreviewInteractions();
    [[nodiscard]] const GamePreview::PreviewInteractionCatalog& getPreviewInteractions() const noexcept {
        return preview_interactions_;
    }

    const Domain::CreatureType* getCreatureType(const std::string& name) const;
    const Domain::CreatureType* getCreatureType(const std::string& name, bool isNpc) const;
    [[nodiscard]] const Domain::CreatureType* findCreatureTypeAnyKind(std::string_view name) const;
    Domain::CreatureType* addMissingCreatureType(const std::string& name, bool isNpc);
    [[nodiscard]] bool hasMissingCreatureTypes() const noexcept;
    [[nodiscard]] std::vector<const Domain::CreatureType*> getMissingCreatureTypes() const;
    [[nodiscard]] const Domain::Outfit* resolveCreatureDisplayOutfitPtr(
        const Domain::Outfit* instanceOutfit,
        std::string_view name,
        bool isNpc) const;
    [[nodiscard]] Domain::Outfit resolveCreatureDisplayOutfit(
        const Domain::Outfit& instanceOutfit,
        std::string_view name,
        bool isNpc) const;
    const std::vector<Domain::MountDefinition>& getMounts() const { return mounts_; }
    const Domain::MountDefinition* getMountByClientId(uint16_t client_id) const;
    void registerOutfitData(IO::ClientItem outfit);

    const IO::ClientItem* getOutfitData(uint32_t lookType) const;
    std::vector<uint32_t> getOutfitSpriteIds(uint32_t lookType) const;
    const std::unordered_map<uint16_t, IO::ClientItem>& getOutfits() const;
    size_t getOutfitCount() const { return outfits_.size(); }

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

    const std::vector<std::unique_ptr<Domain::CreatureType>>& getCreatures() const { return creatures_; }
    const std::unordered_map<std::string, Domain::CreatureType*>& getCreatureMap() const { return creature_map_; }

    void clear();

private:
    ClientDataResult loadProtobuf(const std::filesystem::path& client_path,
                                  const Domain::ClientVersion& client_version,
                                  LoadProgressCallback progress);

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

    // Creature storage
    std::vector<std::unique_ptr<Domain::CreatureType>> creatures_;
    std::unordered_map<std::string, Domain::CreatureType*> creature_map_;
    std::unordered_map<std::string, Domain::CreatureType*> monster_map_;
    std::unordered_map<std::string, Domain::CreatureType*> npc_map_;
    std::vector<Domain::MountDefinition> mounts_;
    std::unordered_map<uint16_t, size_t> mount_by_client_id_;

    // Outfit storage (from DAT / Protobuf for creature sprite lookup)
    std::vector<IO::ClientItem> outfits_;
    std::vector<uint32_t> outfit_flat_index_;
    std::unordered_map<uint32_t, size_t> outfit_index_;
    mutable std::unordered_map<uint16_t, IO::ClientItem> outfits_by_id_cache_;
    mutable bool outfits_cache_dirty_ = true;

    // Sprite sources
    std::shared_ptr<IO::ISpriteSource> sprite_source_;
    std::shared_ptr<IO::SprReader> spr_reader_;
    std::shared_ptr<IO::ProtobufSpriteStore> protobuf_sprite_store_;
};

} // namespace Services
} // namespace MapEditor
