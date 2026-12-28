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

  static void mergeXmlOverride(Domain::ItemType &item,
                               const IO::XmlItemFragment &xml,
                               bool allow_pickupable_aliases_pickupable = false);

private:
  static void applyServerFragment(Domain::ItemType &item,
                                  const IO::ServerItemFragment &server_item);
  static Domain::ItemType
  createDatOwnedItem(const IO::DatItemFragment &dat,
                     Domain::ItemDefPrecedence precedence);
  static void normalizeResolvedItemType(Domain::ItemType &item);
};

} // namespace MapEditor::Services
