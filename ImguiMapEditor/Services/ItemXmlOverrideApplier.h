#pragma once

#include "Domain/ItemType.h"
#include "IO/Loader/SourceFragments.h"

namespace MapEditor::Services {

/**
 * Applies parsed items.xml override fragments onto a resolved Domain::ItemType
 * while preserving server parity contracts.
 */
class ItemXmlOverrideApplier {
public:
  ItemXmlOverrideApplier() = delete;

  static void apply(Domain::ItemType &item, const IO::XmlItemFragment &xml,
                    bool allow_pickupable_aliases_pickupable = false);
};

} // namespace MapEditor::Services
