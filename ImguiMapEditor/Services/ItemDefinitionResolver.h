#pragma once

#include "Domain/ClientVersionTypes.h"
#include "Domain/FormatRules.h"
#include "Domain/ItemType.h"
#include "IO/Loader/SourceFragments.h"

#include <cstdint>
#include <vector>

namespace MapEditor::IO {
struct DatResult;
}

namespace MapEditor::Services {

enum class DatVisualOverwriteMode : uint8_t {
  PreserveServerFallback, // Keep OTB/SRV minimap_color & IsAnimation when set
  ReplaceVisuals,         // DAT/Protobuf owns visual defaults (and XML clientid remap)
};

/**
 * Resolved ID-space capabilities for an ItemDataSource.
 * Callers query these capabilities instead of branching on ItemDataSource.
 */
struct ItemIdSpaceCapabilities {
  // True only for OTB catalogs whose items.otb assigns OTServ server IDs
  // distinct from Tibia client IDs (e.g. OTB 459 -> CID 469). False for SRV,
  // DAT, and Protobuf whose item IDs live in client/TypeID space.
  bool uses_server_id_space = false;

  // True when the catalog is purely client-ID-owned with no server item
  // database (DAT-only and Protobuf): ClientID == ItemID, lookItem falls back
  // to ClientID, and OTB-indexed items.xml overlays are rejected.
  bool client_id_is_authoritative = false;
};

/**
 * Resolves server metadata and DAT client visuals into one final ItemType table.
 *
 * This is the single place where source precedence is allowed. Callers receive
 * final ItemType rows and must not reason about whether a property came from
 * OTB, SRV, DAT, XML, or a future source adapter.
 */
class ItemDefinitionResolver {
public:
  [[nodiscard]] static Domain::ItemDefPrecedence
  precedenceForSource(Domain::ItemDataSource source) noexcept;

  [[nodiscard]] static constexpr ItemIdSpaceCapabilities
  idSpaceForSource(Domain::ItemDataSource source) noexcept {
    switch (source) {
      case Domain::ItemDataSource::OTB:
        return {.uses_server_id_space = true, .client_id_is_authoritative = false};
      case Domain::ItemDataSource::SRV:
        return {.uses_server_id_space = false, .client_id_is_authoritative = false};
      case Domain::ItemDataSource::DAT:
      case Domain::ItemDataSource::Protobuf:
        return {.uses_server_id_space = false, .client_id_is_authoritative = true};
    }
    return {.uses_server_id_space = true, .client_id_is_authoritative = false};
  }

  static std::vector<Domain::ItemType>
  resolve(Domain::ItemDataSource source,
          const std::vector<IO::ServerItemFragment> &server_items,
          const IO::DatResult &dat_result);

  static std::vector<Domain::ItemType>
  resolve(Domain::ItemDefPrecedence precedence,
          const std::vector<IO::ServerItemFragment> &server_items,
          const IO::DatResult &dat_result);

  static void applyDatVisualsOnly(
      Domain::ItemType &item,
      const IO::DatItemFragment &dat,
      DatVisualOverwriteMode mode = DatVisualOverwriteMode::PreserveServerFallback);

  static void applyDatClassificationAndGameplay(
      Domain::ItemType &item, const IO::DatItemFragment &dat,
      Domain::ItemDefPrecedence precedence = Domain::ItemDefPrecedence::DatOnly);

  static void normalizeResolvedItemTypes(std::vector<Domain::ItemType> &items);
  static void normalizeResolvedItemType(Domain::ItemType &item);

  static void mergeXmlOverride(Domain::ItemType &item,
                               const IO::XmlItemFragment &xml,
                               bool allow_pickupable_aliases_pickupable = false);

private:
  static void applyServerFragment(Domain::ItemType &item,
                                  const IO::ServerItemFragment &server_item);
  static Domain::ItemType
  createDatOwnedItem(const IO::DatItemFragment &dat,
                     Domain::ItemDefPrecedence precedence);
};

} // namespace MapEditor::Services
