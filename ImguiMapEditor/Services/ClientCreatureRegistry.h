#pragma once

#include "Domain/CreatureType.h"
#include "Domain/MountDefinition.h"
#include "Domain/Outfit.h"
#include "IO/Loader/SourceFragments.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace MapEditor::Services {

/**
 * Owns the loaded creature, mount, and client outfit catalogs together with
 * case-insensitive lookup indexes and DAT-validated display outfit resolution.
 */
class ClientCreatureRegistry {
public:
  struct MissingCreatureResult {
    Domain::CreatureType *creature = nullptr;
    bool inserted = false;
  };

  ClientCreatureRegistry() = default;
  ~ClientCreatureRegistry() = default;

  ClientCreatureRegistry(const ClientCreatureRegistry &) = delete;
  ClientCreatureRegistry &operator=(const ClientCreatureRegistry &) = delete;

  bool loadCreatureData(
      const std::filesystem::path &creatures_xml_path,
      std::vector<const Domain::CreatureType *> *out_loaded = nullptr,
      bool standard = true,
      bool client_loaded = false);

  Domain::CreatureType *upsertCreatureType(const Domain::CreatureType &def,
                                           bool standard = false,
                                           bool client_loaded = false);

  [[nodiscard]] const Domain::CreatureType *
  getCreatureType(const std::string &name) const;
  [[nodiscard]] const Domain::CreatureType *
  getCreatureType(const std::string &name, bool is_npc) const;
  [[nodiscard]] const Domain::CreatureType *
  findCreatureTypeAnyKind(std::string_view name) const;

  [[nodiscard]] MissingCreatureResult
  addMissingCreatureType(const std::string &name, bool is_npc);
  [[nodiscard]] bool hasMissingCreatureTypes() const noexcept;
  [[nodiscard]] std::vector<const Domain::CreatureType *>
  getMissingCreatureTypes() const;

  [[nodiscard]] const Domain::Outfit *resolveCreatureDisplayOutfitPtr(
      const Domain::Outfit *instance_outfit,
      std::string_view name,
      bool is_npc,
      bool client_loaded) const;
  [[nodiscard]] Domain::Outfit resolveCreatureDisplayOutfit(
      const Domain::Outfit &instance_outfit,
      std::string_view name,
      bool is_npc,
      bool client_loaded) const;

  [[nodiscard]] const std::vector<std::unique_ptr<Domain::CreatureType>> &
  getCreatures() const noexcept {
    return creatures_;
  }

  bool loadMountData(const std::filesystem::path &mounts_xml_path);
  [[nodiscard]] const std::vector<Domain::MountDefinition> &
  getMounts() const noexcept {
    return mounts_;
  }
  [[nodiscard]] const Domain::MountDefinition *
  getMountByClientId(uint16_t client_id) const;

  void setOutfits(std::vector<IO::ClientItem> outfits);
  void registerOutfitData(IO::ClientItem outfit);
  [[nodiscard]] const IO::ClientItem *getOutfitData(uint32_t look_type) const;
  [[nodiscard]] const std::unordered_map<uint16_t, IO::ClientItem> &
  getOutfits() const;
  [[nodiscard]] size_t getOutfitCount() const noexcept {
    return outfits_.size();
  }

  void clear();

private:
  [[nodiscard]] bool hasDatOutfits(bool client_loaded) const noexcept {
    return client_loaded || !outfits_.empty();
  }
  [[nodiscard]] bool isOutfitValidForDat(const Domain::Outfit &outfit,
                                         bool has_dat_outfits) const noexcept;
  [[nodiscard]] Domain::Outfit sanitizeLoadedOutfit(
      const Domain::Outfit &outfit,
      bool has_dat_outfits,
      size_t &substituted_count) const noexcept;

  std::vector<std::unique_ptr<Domain::CreatureType>> creatures_;
  std::unordered_map<std::string, Domain::CreatureType *> creature_map_;
  std::unordered_map<std::string, Domain::CreatureType *> monster_map_;
  std::unordered_map<std::string, Domain::CreatureType *> npc_map_;

  std::vector<Domain::MountDefinition> mounts_;
  std::unordered_map<uint16_t, size_t> mount_by_client_id_;

  std::vector<IO::ClientItem> outfits_;
  std::vector<uint32_t> outfit_flat_index_;
  std::unordered_map<uint32_t, size_t> outfit_index_;
  mutable std::unordered_map<uint16_t, IO::ClientItem> outfits_by_id_cache_;
  mutable bool outfits_cache_dirty_ = true;
};

} // namespace MapEditor::Services
