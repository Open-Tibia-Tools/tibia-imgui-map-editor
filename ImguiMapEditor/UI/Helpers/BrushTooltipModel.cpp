#include "UI/Helpers/BrushTooltipModel.h"

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <unordered_set>
#include <utility>

namespace MapEditor::UI {
namespace {

constexpr size_t kMaxFlags = 14;

[[nodiscard]] std::string_view
decayStatusLabel(TooltipDecayStatus status) noexcept {
  switch (status) {
  case TooltipDecayStatus::Transforms:
    return "Transforms";
  case TooltipDecayStatus::Vanishes:
    return "Vanishes";
  case TooltipDecayStatus::Loop:
    return "Loop";
  case TooltipDecayStatus::Invalid:
    return "Invalid";
  case TooltipDecayStatus::Unknown:
  case TooltipDecayStatus::None:
  default:
    return {};
  }
}

[[nodiscard]] std::string formatDecayFieldValue(const TooltipDecaySummary &decay,
                                                size_t decayingCount,
                                                size_t totalFlagItems) {
  const std::string_view statusText = decayStatusLabel(decay.status);
  const std::string duration = formatCompactDuration(decay.totalDurationSeconds);
  if (!statusText.empty()) {
    if (totalFlagItems > 1 && decayingCount > 0 &&
        decayingCount < totalFlagItems) {
      return std::format("{} ({}/{})", statusText, decayingCount,
                         totalFlagItems);
    }
    if (!duration.empty()) {
      return std::format("{} ({})", statusText, duration);
    }
    return std::string(statusText);
  }
  if (totalFlagItems <= 1) {
    return duration.empty() ? std::string("Yes") : duration;
  }
  return std::format("{} of {}", decayingCount, totalFlagItems);
}

void appendVisualAndDecayFields(const TooltipItemVisualFacts &visual,
                                const TooltipDecaySummary &decay,
                                size_t decayingCount, size_t totalFlagItems,
                                std::vector<TooltipField> &out) {
  if (visual.hasLight) {
    out.push_back(TooltipField{
        .label = "Light",
        .value = visual.lightSwatch.has_value()
                     ? std::string{}
                     : std::format("Lvl {}", visual.lightIntensity),
        .tone = TooltipFieldTone::Default,
        .swatch = visual.lightSwatch,
    });
  }
  if (visual.hasMinimapColor && visual.minimapColor != 0) {
    out.push_back(TooltipField{
        .label = "Minimap",
        .value = visual.minimapSwatch.has_value()
                     ? std::string{}
                     : std::format("#{}", visual.minimapColor),
        .tone = TooltipFieldTone::Default,
        .swatch = visual.minimapSwatch,
    });
  }
  if (decay.status != TooltipDecayStatus::None || decayingCount > 0) {
    out.push_back(TooltipField{
        .label = "Decays",
        .value = formatDecayFieldValue(decay, decayingCount, totalFlagItems),
        .tone = TooltipFieldTone::Accent,
        .swatch = std::nullopt,
    });
  }
}

[[nodiscard]] std::vector<TooltipAttributeItem>
makeAttributeItems(std::span<const std::string_view> labels) {
  std::vector<TooltipAttributeItem> items;
  items.reserve(labels.size());
  for (const std::string_view label : labels) {
    items.push_back(TooltipAttributeItem{
        .label = label,
        .tone = toneForTooltipAttribute(label),
    });
  }
  return items;
}

void buildBrushAttributeGroups(
    const std::optional<TooltipItemFlagFacts> &primaryFlags,
    std::span<const TooltipItemFlagFacts> flagItems,
    std::vector<TooltipAttributeGroup> &outGroups, size_t &outDecaying,
    size_t &outTotalItems) {
  outGroups.clear();
  outDecaying = 0;
  outTotalItems = 0;

  const TooltipItemFlagFacts *mainSrc = nullptr;
  std::span<const TooltipItemFlagFacts> otherSrcs{};
  if (primaryFlags.has_value()) {
    mainSrc = &*primaryFlags;
    otherSrcs = flagItems;
  } else if (!flagItems.empty()) {
    mainSrc = &flagItems.front();
    otherSrcs = flagItems.subspan(1);
  } else {
    return;
  }

  outTotalItems = 1 + otherSrcs.size();
  outDecaying = mainSrc->decays ? 1 : 0;

  const std::vector<std::string_view> allMain = describeTooltipFlags(*mainSrc);
  std::vector<std::string_view> mainCapped = allMain;
  if (mainCapped.size() > kMaxFlags) {
    mainCapped.resize(kMaxFlags);
  }

  std::vector<std::string_view> otherFlags;
  for (const TooltipItemFlagFacts &item : otherSrcs) {
    outDecaying += item.decays ? 1 : 0;
    for (const std::string_view name : describeTooltipFlags(item)) {
      if (std::ranges::find(allMain, name) == allMain.end() &&
          std::ranges::find(otherFlags, name) == otherFlags.end() &&
          otherFlags.size() < kMaxFlags) {
        otherFlags.push_back(name);
      }
    }
  }

  if (otherFlags.empty()) {
    outGroups.push_back(TooltipAttributeGroup{
        .title = "Attributes",
        .items = makeAttributeItems(mainCapped),
    });
  } else {
    outGroups.push_back(TooltipAttributeGroup{
        .title = "Main brush",
        .items = makeAttributeItems(mainCapped),
    });
    outGroups.push_back(TooltipAttributeGroup{
        .title = "Others",
        .items = makeAttributeItems(otherFlags),
    });
  }
}

} // namespace

std::string formatCompactDuration(uint32_t seconds) {
  if (seconds == 0) {
    return {};
  }
  if (seconds < 60) {
    return std::format("{}s", seconds);
  }
  if (seconds < 3600) {
    const uint32_t mins = seconds / 60;
    const uint32_t remS = seconds % 60;
    return (remS == 0) ? std::format("{}m", mins)
                       : std::format("{}m {}s", mins, remS);
  }
  const uint32_t hours = seconds / 3600;
  const uint32_t remM = (seconds % 3600) / 60;
  return (remM == 0) ? std::format("{}h", hours)
                     : std::format("{}h {}m", hours, remM);
}

std::string formatTypeSubtitle(std::string_view kind, uint32_t serverId,
                               uint32_t clientId) {
  std::string idPart;
  if (serverId != 0 && clientId != 0) {
    idPart = std::format("SID {} / CID {}", serverId, clientId);
  } else if (serverId != 0) {
    idPart = std::format("#{}", serverId);
  } else if (clientId != 0) {
    idPart = std::format("CID {}", clientId);
  }
  if (!kind.empty() && !idPart.empty()) {
    return std::format("{}  |  {}", kind, idPart);
  }
  if (!kind.empty()) {
    return std::string(kind);
  }
  return idPart;
}

TooltipAttributeTone
toneForTooltipAttribute(std::string_view label) noexcept {
  if (label == "Walkable" || label == "Moveable") {
    return TooltipAttributeTone::Positive;
  }
  if (label == "Unpassable" || label == "Unmovable" ||
      label == "Blocks missiles" || label == "Blocks pathfinder") {
    return TooltipAttributeTone::Warning;
  }
  if (label.starts_with("Floor change") || label == "Teleport" ||
      label == "Magic field" || label == "Depot" || label == "Mailbox" ||
      label == "Trash holder" || label == "Bed" || label == "Door" ||
      label == "Podium" || label == "Fluid container" || label == "Container" ||
      label == "Key") {
    return TooltipAttributeTone::Accent;
  }
  return TooltipAttributeTone::Neutral;
}

std::vector<std::string_view>
describeTooltipFlags(const TooltipItemFlagFacts &flags) {
  std::vector<std::string_view> names;
  names.reserve(20);
  names.push_back(flags.unpassable ? "Unpassable" : "Walkable");
  names.push_back(flags.moveable ? "Moveable" : "Unmovable");
  const bool hasDirectionalFloorChange =
      flags.floorChangeDown || flags.floorChangeNorth ||
      flags.floorChangeSouth || flags.floorChangeEast || flags.floorChangeWest;
  const auto prioritizedFlags =
      std::to_array<std::pair<bool, std::string_view>>({
          {flags.pickupable, "Pickupable"},
          {flags.stackable, "Stackable"},
          {flags.blockMissiles, "Blocks missiles"},
          {flags.blockPathfinder, "Blocks pathfinder"},
          {flags.floorChangeDown, "Floor change: Down"},
          {flags.floorChangeNorth, "Floor change: North"},
          {flags.floorChangeSouth, "Floor change: South"},
          {flags.floorChangeEast, "Floor change: East"},
          {flags.floorChangeWest, "Floor change: West"},
          {!hasDirectionalFloorChange && flags.floorChange, "Floor change"},
          {flags.isTeleport, "Teleport"},
          {flags.isMagicField, "Magic field"},
          {flags.isDepot, "Depot"},
          {flags.isMailbox, "Mailbox"},
          {flags.isTrashHolder, "Trash holder"},
          {flags.isBed, "Bed"},
          {flags.isDoor, "Door"},
          {flags.isPodium, "Podium"},
          {flags.isFluidContainer, "Fluid container"},
          {flags.isContainer, "Container"},
          {flags.isKey, "Key"},
          {flags.hasElevation, "Has elevation"},
          {flags.fullTile, "Full tile"},
          {flags.readable, "Readable"},
          {flags.writeable, "Writeable"},
          {flags.forceUse, "Force use"},
          {flags.distRead, "Distance read"},
          {flags.rotatable, "Rotatable"},
          {flags.hangable, "Hangable"},
          {flags.hookSouth, "Hook south"},
          {flags.hookEast, "Hook east"},
      });
  for (const auto &[isSet, name] : prioritizedFlags) {
    if (isSet) {
      names.push_back(name);
    }
  }
  return names;
}

size_t selectTooltipAnimatedFrameIndex(size_t frameCount,
                                       uint32_t step) noexcept {
  if (frameCount <= 1) {
    return 0;
  }
  return static_cast<size_t>(step) % frameCount;
}

TooltipDecaySummary
resolveTooltipDecaySummary(uint32_t rootItemId,
                           const TooltipDecayLookupFn &lookup) {
  TooltipDecaySummary out;
  if (rootItemId == 0 || !lookup) {
    return out;
  }

  const TooltipDecayNodeInfo root = lookup(rootItemId);
  if (!root.exists) {
    return out;
  }
  if (!root.configured) {
    if (root.hasDecaysFlag) {
      out.status = TooltipDecayStatus::Unknown;
      out.sourceItemId = rootItemId;
    }
    return out;
  }

  out.sourceItemId = rootItemId;
  uint64_t durationSum = 0;
  TooltipDecayNodeInfo cur = root;
  std::unordered_set<uint32_t> visited{rootItemId};

  while (true) {
    if (cur.durationKnown) {
      durationSum += cur.durationSeconds;
    }
    if (!cur.targetKnown) {
      out.status = TooltipDecayStatus::Invalid;
      break;
    }
    if (cur.targetId == 0) {
      out.status = TooltipDecayStatus::Vanishes;
      out.terminatesEmpty = true;
      break;
    }

    const uint32_t nextId = cur.targetId;
    const TooltipDecayNodeInfo next = lookup(nextId);
    if (!next.exists) {
      out.status = TooltipDecayStatus::Invalid;
      break;
    }
    if (!visited.insert(nextId).second) {
      out.status = TooltipDecayStatus::Loop;
      break;
    }
    out.targetIds.push_back(nextId);
    if (!next.configured) {
      out.status = TooltipDecayStatus::Transforms;
      break;
    }
    cur = next;
  }

  out.totalDurationSeconds = static_cast<uint32_t>(
      std::min<uint64_t>(durationSum, std::numeric_limits<uint32_t>::max()));
  return out;
}

TooltipCardData buildBrushTooltipCardData(const TooltipBrushFacts &input) {
  TooltipCardData card;
  card.title = input.name;
  card.accent = input.accent;
  card.headerBadge = input.headerBadge;
  card.headerItemId = input.primaryItemId;
  card.subtitle =
      formatTypeSubtitle(input.kind, input.primaryItemId, input.primaryClientId);
  card.searchOriginLine = input.searchOriginLine;
  card.searchHintLine = input.searchHintLine;

  size_t decaying = 0;
  size_t totalItems = 0;
  buildBrushAttributeGroups(input.primaryFlags, input.flagItems,
                            card.attributeGroups, decaying, totalItems);
  if (!input.borderUsedBy.empty()) {
    card.leftFields.push_back(TooltipField{
        .label = "Used by",
        .value = input.borderUsedBy,
        .tone = TooltipFieldTone::Default,
        .swatch = std::nullopt,
    });
  }
  appendVisualAndDecayFields(input.visual, input.decay, decaying, totalItems,
                             card.leftFields);
  TooltipDetail::populateBrushVisualGrids(input, card);
  return card;
}

TooltipCardData buildItemTooltipCardData(const TooltipItemFacts &input) {
  TooltipCardData card;
  card.title = input.name.empty() ? std::format("Item {}", input.serverId)
                                  : input.name;
  card.subtitle =
      formatTypeSubtitle(input.kind, input.serverId, input.clientId);
  card.headerItemId = input.serverId;

  std::vector<std::string_view> flags = describeTooltipFlags(input.flags);
  if (flags.size() > kMaxFlags) {
    flags.resize(kMaxFlags);
  }
  if (!flags.empty()) {
    card.attributeGroups.push_back(TooltipAttributeGroup{
        .title = "Attributes",
        .items = makeAttributeItems(flags),
    });
  }
  appendVisualAndDecayFields(input.visual, input.decay,
                             input.flags.decays ? 1u : 0u, 1u, card.leftFields);
  TooltipDetail::appendItemVisualGrids(input.rotateToIds, input.decay, card);
  return card;
}

} // namespace MapEditor::UI
