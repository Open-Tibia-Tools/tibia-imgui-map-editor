#include "UI/Windows/Palettes/AllItemsPaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/RawBrush.h"
#include "Core/ICanvasModeService.h"
#include "Core/UiAnimationMode.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "UI/Helpers/AllItemsModel.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "Utils/AsciiStringUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace MapEditor::UI {
namespace {

Utils::ResolvedBrushPreview buildItemPreview(
    const HardcodedPaletteContext &ctx, const Services::AppSettings &settings,
    const Domain::ItemType *type, uint16_t serverId, bool hovered,
    int64_t animElapsedMs) {
  const bool animate =
      (settings.uiAnimationMode == UiAnimationMode::Always) ||
      (settings.uiAnimationMode == UiAnimationMode::OnHover && hovered);
  const int frame =
      (animate && type && type->frames > 1)
          ? Rendering::ItemAnimation::getPhase(*type, animElapsedMs, 0, 0, 0)
          : 0;
  Utils::ResolvedBrushPreview preview;
  preview.isItem = true;
  preview.previewId = serverId;
  if (ctx.spriteManager && type) {
    preview.texture =
        Utils::GetItemPreview(*ctx.spriteManager, type, std::nullopt, frame);
  }
  preview.fallbackLabel = std::format("{}", serverId);
  return preview;
}

} // namespace

const char *AllItemsPaletteView::icon() const noexcept {
  return ICON_FA_BOXES_STACKED;
}

bool AllItemsPaletteView::effectiveHideEmpty(
    const Services::AppSettings &settings) const noexcept {
  return settings.paletteAllItemsHideEmpty && !transientShowEmptyOverride_;
}

bool AllItemsPaletteView::effectiveHideEmpty(
    const HardcodedPaletteContext &ctx) const noexcept {
  const bool prefHideEmpty =
      ctx.appSettings ? ctx.appSettings->paletteAllItemsHideEmpty : true;
  return prefHideEmpty && !transientShowEmptyOverride_;
}

void AllItemsPaletteView::onSessionUnbound() {
  cachedClientData_ = nullptr;
  cachedItemCount_ = 0;
  cachedSpriteSource_ = nullptr;
  cachedTechnicalItems_ = nullptr;
  cachedTechnicalVersion_ = 0;
  cachedBrushRegistry_ = nullptr;
  cachedNamedEpoch_ = 0;
  emptyPlaceholderCount_ = 0;
  pendingScrollServerId_.reset();
  transientShowEmptyOverride_ = false;
  allItems_.clear();
  filteredIndices_.clear();
  pendingSpriteChecks_.clear();
  pendingSpriteCheckCursor_ = 0;
  spriteVisibleCache_.clear();
  filterDirty_ = true;
  tooltipCard_.reset();
}

void AllItemsPaletteView::rebuildSourceIfNeeded(
    const HardcodedPaletteContext &ctx) {
  const auto *cd = ctx.clientData;
  const size_t count = cd ? cd->getItemTypes().size() : 0u;
  IO::ISpriteSource *spriteSource = cd ? cd->getSpriteSource().get() : nullptr;
  const auto *tech = ctx.technicalItems;
  const uint64_t techVersion = tech ? tech->getVersion() : 0u;
  const auto *brushReg = ctx.brushRegistry;
  const uint64_t namedEpoch = brushReg ? brushReg->getNamedBrushEpoch() : 0u;

  if (cd == cachedClientData_ && count == cachedItemCount_ &&
      spriteSource == cachedSpriteSource_ && tech == cachedTechnicalItems_ &&
      techVersion == cachedTechnicalVersion_ &&
      brushReg == cachedBrushRegistry_ && namedEpoch == cachedNamedEpoch_) {
    return;
  }
  cachedClientData_ = cd;
  cachedItemCount_ = count;
  cachedSpriteSource_ = spriteSource;
  cachedTechnicalItems_ = tech;
  cachedTechnicalVersion_ = techVersion;
  cachedBrushRegistry_ = brushReg;
  cachedNamedEpoch_ = namedEpoch;
  ++sourceRebuildCount_;
  emptyPlaceholderCount_ = 0;
  allItems_.clear();
  filteredIndices_.clear();
  pendingSpriteChecks_.clear();
  pendingSpriteCheckCursor_ = 0;
  spriteVisibleCache_.clear();
  filterDirty_ = true;
  tooltipCard_.onListRebuilt();

  if (!cd) {
    return;
  }

  const auto &items = cd->getItemTypes();
  allItems_.reserve(items.size());
  for (const auto &item : items) {
    if (!isAllItemsCatalogCandidate(item)) {
      continue;
    }
    ItemEntry entry;
    entry.serverId = static_cast<uint16_t>(item.server_id);
    entry.clientId = item.client_id;
    entry.hasDecay = item.decays();
    const EmptyPlaceholderState state =
        classifyEmptyPlaceholderMetadata(item, cd, tech, brushReg);
    if (state == EmptyPlaceholderState::Empty) {
      entry.isEmptyPlaceholder = true;
      ++emptyPlaceholderCount_;
    } else if (state == EmptyPlaceholderState::PendingSpriteCheck) {
      entry.needsSpriteCheck = true;
    }
    entry.type = &item;
    const std::string unprefixedName = formatRawItemNameOnly(entry.type);
    entry.displayName = formatRawDisplayName(entry.serverId, entry.type);
    if (!unprefixedName.empty()) {
      entry.listDisplayName = unprefixedName;
    } else if (const std::string_view trimmedSuffix =
                   MapEditor::Utils::trimAsciiWhitespace(item.editor_suffix);
               !trimmedSuffix.empty()) {
      entry.listDisplayName = std::string(trimmedSuffix);
    } else {
      entry.listDisplayName = "(unnamed)";
    }
    entry.lowerName = MapEditor::Utils::toLowerAscii(entry.displayName);
    entry.lowerSortName = MapEditor::Utils::toLowerAscii(unprefixedName);
    allItems_.push_back(std::move(entry));
  }
  std::sort(allItems_.begin(), allItems_.end(),
            [](const ItemEntry &a, const ItemEntry &b) {
              return a.serverId < b.serverId;
            });

  for (size_t i = 0; i < allItems_.size(); ++i) {
    if (allItems_[i].needsSpriteCheck) {
      pendingSpriteChecks_.push_back(i);
    }
  }
}

void AllItemsPaletteView::drainPendingSpriteChecks(
    IO::ISpriteSource *spriteSource, double budgetMs) {
  if (!spriteSource) {
    return;
  }
  if (pendingSpriteCheckCursor_ >= pendingSpriteChecks_.size()) {
    pendingSpriteChecks_.clear();
    pendingSpriteCheckCursor_ = 0;
    spriteVisibleCache_.clear();
    return;
  }

  const auto start = std::chrono::steady_clock::now();
  bool anyMarkedEmpty = false;

  while (pendingSpriteCheckCursor_ < pendingSpriteChecks_.size()) {
    const size_t entryIdx = pendingSpriteChecks_[pendingSpriteCheckCursor_++];
    if (entryIdx < allItems_.size()) {
      auto &entry = allItems_[entryIdx];
      if (entry.needsSpriteCheck && entry.type && !entry.isEmptyPlaceholder) {
        entry.needsSpriteCheck = false;
        if (!hasAnyVisibleSprite(*entry.type, spriteSource,
                                 spriteVisibleCache_)) {
          entry.isEmptyPlaceholder = true;
          ++emptyPlaceholderCount_;
          anyMarkedEmpty = true;
        }
      }
    }

    const double elapsedMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start)
            .count();
    if (elapsedMs >= budgetMs) {
      break;
    }
  }

  if (pendingSpriteCheckCursor_ >= pendingSpriteChecks_.size()) {
    pendingSpriteChecks_.clear();
    pendingSpriteCheckCursor_ = 0;
    spriteVisibleCache_.clear();
  }
  if (anyMarkedEmpty) {
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
  }
}

void AllItemsPaletteView::rebuildFiltered(
    const Services::AppSettings &settings) {
  filteredIndices_.clear();
  const bool hideEmpty = effectiveHideEmpty(settings);
  const std::string_view rawFilter =
      MapEditor::Utils::trimAsciiWhitespace(filterBuffer_);
  if (rawFilter.empty()) {
    filteredIndices_.reserve(allItems_.size());
    for (size_t i = 0; i < allItems_.size(); ++i) {
      if (hideEmpty && allItems_[i].isEmptyPlaceholder) {
        continue;
      }
      filteredIndices_.push_back(i);
    }
  } else {
    const std::string lowerQuery = MapEditor::Utils::toLowerAscii(rawFilter);
    for (size_t i = 0; i < allItems_.size(); ++i) {
      const auto &entry = allItems_[i];
      if (hideEmpty && entry.isEmptyPlaceholder) {
        continue;
      }
      if (matchesAllItemsQuery(lowerQuery, entry.lowerName, entry.serverId,
                               entry.clientId)) {
        filteredIndices_.push_back(i);
      }
    }
  }

  const auto sortKey = settings.paletteSortKey;
  const bool asc =
      (settings.paletteSortDir == Services::PaletteSortDirection::Ascending);
  if (sortKey == Services::PaletteSortKey::ById && !asc) {
    std::sort(filteredIndices_.begin(), filteredIndices_.end(),
              [this](size_t a, size_t b) {
                return allItems_[a].serverId > allItems_[b].serverId;
              });
  } else if (sortKey == Services::PaletteSortKey::ByName) {
    std::stable_sort(filteredIndices_.begin(), filteredIndices_.end(),
                     [this, asc](size_t a, size_t b) {
                       const auto &ea = allItems_[a];
                       const auto &eb = allItems_[b];
                       const bool aEmpty = ea.lowerSortName.empty();
                       const bool bEmpty = eb.lowerSortName.empty();
                       if (aEmpty != bEmpty) {
                         return !aEmpty;
                       }
                       if (ea.lowerSortName != eb.lowerSortName) {
                         return asc ? (ea.lowerSortName < eb.lowerSortName)
                                    : (ea.lowerSortName > eb.lowerSortName);
                       }
                       return asc ? (ea.serverId < eb.serverId)
                                  : (ea.serverId > eb.serverId);
                     });
  }

  lastEffectiveHideEmpty_ = hideEmpty;
  lastSortKey_ = sortKey;
  lastSortDir_ = settings.paletteSortDir;
  filterDirty_ = false;
}

void AllItemsPaletteView::renderControls(const HardcodedPaletteContext &ctx,
                                         bool /*horizontal*/) {
  rebuildSourceIfNeeded(ctx);
  if (ctx.clientData && !pendingSpriteChecks_.empty()) {
    drainPendingSpriteChecks(ctx.clientData->getSpriteSource().get(), 2.0);
  }
  Services::AppSettings transientDefaults{};
  Services::AppSettings &settings =
      ctx.appSettings ? *ctx.appSettings : transientDefaults;
  bool hideEmpty = effectiveHideEmpty(ctx);

  const PaletteToolbarOptions options{
      .showFilterAll = false,
      .searchHint = ICON_FA_MAGNIFYING_GLASS " Name, SID, CID or *...",
      .searchTooltip =
          "Filter all items by name, Server ID, Client ID, or wildcard (*). "
          "Press Enter to select first match, Esc to clear.",
      .showHideEmptyToggle = true,
      .hideEmptyItems = hideEmpty,
  };
  const PaletteToolbarResult res = toolbar_.render(
      settings, filterBuffer_, sizeof(filterBuffer_), "AllItemsToolbar", options);

  if (res.hideEmptyToggled) {
    const bool nextHideEmpty = !hideEmpty;
    const bool persistedChanged =
        (settings.paletteAllItemsHideEmpty != nextHideEmpty);
    transientShowEmptyOverride_ = false;
    settings.paletteAllItemsHideEmpty = nextHideEmpty;
    if (ctx.appSettings && persistedChanged && ctx.onSettingsChanged) {
      ctx.onSettingsChanged();
    }
    hideEmpty = effectiveHideEmpty(ctx);
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
  }
  if (res.filterChanged || res.filterCleared) {
    pendingScrollServerId_.reset();
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
  }
  if (res.settingsChanged) {
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
    if (ctx.appSettings && ctx.onSettingsChanged) {
      ctx.onSettingsChanged();
    }
  }
  if (hideEmpty != lastEffectiveHideEmpty_ ||
      settings.paletteSortKey != lastSortKey_ ||
      settings.paletteSortDir != lastSortDir_) {
    filterDirty_ = true;
  }
  if (filterDirty_) {
    rebuildFiltered(settings);
  }
  if (res.submitFirstMatch && !filteredIndices_.empty()) {
    activateRawItem(ctx, allItems_[filteredIndices_.front()].serverId);
  }

  const size_t visibleTotal =
      hideEmpty ? (allItems_.size() - emptyPlaceholderCount_)
                : allItems_.size();
  if (hideEmpty && emptyPlaceholderCount_ > 0) {
    ImGui::TextDisabled("%zu / %zu items (%zu empty hidden)",
                        filteredIndices_.size(), visibleTotal,
                        emptyPlaceholderCount_);
  } else {
    ImGui::TextDisabled("%zu / %zu items", filteredIndices_.size(),
                        visibleTotal);
  }
}

void AllItemsPaletteView::consumePendingScroll(int columns, float rowStride) {
  if (!pendingScrollServerId_.has_value()) {
    return;
  }
  const int safeCols = std::max(1, columns);
  for (size_t idx = 0; idx < filteredIndices_.size(); ++idx) {
    if (allItems_[filteredIndices_[idx]].serverId == *pendingScrollServerId_) {
      ImGui::SetScrollY(static_cast<float>(static_cast<int>(idx) / safeCols) *
                        rowStride);
      break;
    }
  }
  pendingScrollServerId_.reset();
}

void AllItemsPaletteView::activateRawItem(const HardcodedPaletteContext &ctx,
                                          uint16_t serverId) {
  if (!ctx.modeCoordinator || !ctx.brushRegistry) {
    return;
  }
  if (auto *raw = ctx.brushRegistry->getOrCreateRAWBrush(serverId)) {
    ctx.modeCoordinator->activateBrush(raw,
                                       Core::BrushActivationReason::UserPick);
    tooltipCard_.onClickItem(serverId);
  }
}

void AllItemsPaletteView::renderListView(
    const HardcodedPaletteContext &ctx, const Services::AppSettings &settings,
    const PaletteSlotColors &slotColors, uint16_t activeRawId, int spacing,
    ImDrawList *dl, const ItemEntry *&hoveredItem) {
  const int totalItems = static_cast<int>(filteredIndices_.size());
  const float rowH = paletteListRowHeight();
  const float availW = std::max(16.0f, ImGui::GetContentRegionAvail().x);
  const float rowW =
      std::max(16.0f, availW - 2.0f * static_cast<float>(spacing));
  const float startX = ImGui::GetCursorPosX();

  consumePendingScroll(1, rowH + 2.0f);

  ImGuiListClipper clipper;
  clipper.Begin(totalItems, rowH + 2.0f);
  while (clipper.Step()) {
    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
      const ItemEntry &entry =
          allItems_[filteredIndices_[static_cast<size_t>(i)]];
      ImGui::SetCursorPosX(startX + static_cast<float>(spacing));
      ImGui::PushID(static_cast<int>(entry.serverId));
      const ImVec2 rMin = ImGui::GetCursorScreenPos();
      const ImVec2 rMax(rMin.x + rowW, rMin.y + rowH);
      ImGui::InvisibleButton("##item_row", ImVec2(rowW, rowH));
      const bool hovered = ImGui::IsItemHovered();
      if (hovered) {
        hoveredItem = &entry;
      }
      if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        activateRawItem(ctx, entry.serverId);
      }
      const Utils::ResolvedBrushPreview preview = buildItemPreview(
          ctx, settings, entry.type, entry.serverId, hovered, uiAnimElapsedMs_);
      renderListRow(
          dl,
          PaletteListRowRenderSpec{
              .rowMin = rMin,
              .rowMax = rMax,
              .preview = &preview,
              .displayName = entry.listDisplayName,
              .serverId = entry.serverId,
              .dogEarCategory = PaletteDogEarCategory::DefaultRaw,
              .indicator = Utils::resolveItemIndicator(
                  entry.type, ctx.clientData, ctx.technicalItems),
              .showDogEar = settings.paletteShowDogEar,
              .showDecayBadge =
                  settings.paletteShowDecayMarkers && entry.hasDecay,
              .selected = (activeRawId == entry.serverId),
              .hovered = hovered,
          },
          slotColors);
      ImGui::PopID();
    }
  }
}

void AllItemsPaletteView::renderGridView(
    const HardcodedPaletteContext &ctx, const Services::AppSettings &settings,
    const PaletteSlotColors &slotColors, uint16_t activeRawId, int spacing,
    ImDrawList *dl, const ItemEntry *&hoveredItem) {
  const int totalItems = static_cast<int>(filteredIndices_.size());
  const float iconSize = settings.paletteIconSize;
  const bool showLabels = settings.paletteShowLabels;
  const float cellW = paletteGridCellWidth(iconSize);
  const float cellH = paletteGridCellHeight(iconSize, showLabels);
  const float rowStride = cellH + static_cast<float>(spacing);
  const int availW = std::max(
      1, static_cast<int>(std::floor(ImGui::GetContentRegionAvail().x)));
  const JustifiedGridLayout layout = computeJustifiedGridColumns(
      availW, static_cast<int>(std::lround(cellW)), spacing);
  const int columns = layout.columns;
  const int totalRows = (totalItems + columns - 1) / columns;
  const float startX = ImGui::GetCursorPosX();

  consumePendingScroll(columns, rowStride);

  ImGui::PushStyleVar(
      ImGuiStyleVar_ItemSpacing,
      ImVec2(static_cast<float>(spacing), static_cast<float>(spacing)));
  ImGuiListClipper clipper;
  clipper.Begin(totalRows, rowStride);
  while (clipper.Step()) {
    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
      const float rowY = ImGui::GetCursorPosY();
      const int rStart = row * columns;
      const int rEnd = std::min(rStart + columns, totalItems);
      for (int i = rStart; i < rEnd; ++i) {
        const ItemEntry &entry =
            allItems_[filteredIndices_[static_cast<size_t>(i)]];
        ImGui::SetCursorPos(ImVec2(
            startX + static_cast<float>(justifiedColumnX(layout, i - rStart)),
            rowY));
        ImGui::PushID(static_cast<int>(entry.serverId));
        const ImVec2 cMin = ImGui::GetCursorScreenPos();
        const ImVec2 cMax(cMin.x + cellW, cMin.y + cellH);
        ImGui::InvisibleButton("##item_slot", ImVec2(cellW, cellH));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) {
          hoveredItem = &entry;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
          activateRawItem(ctx, entry.serverId);
        }
        const Utils::ResolvedBrushPreview preview = buildItemPreview(
            ctx, settings, entry.type, entry.serverId, hovered, uiAnimElapsedMs_);
        renderGridSlot(
            dl,
            PaletteGridSlotRenderSpec{
                .cellMin = cMin,
                .cellMax = cMax,
                .iconSize = iconSize,
                .preview = &preview,
                .label = entry.displayName,
                .dogEarCategory = PaletteDogEarCategory::DefaultRaw,
                .indicator = Utils::resolveItemIndicator(
                    entry.type, ctx.clientData, ctx.technicalItems),
                .showLabels = showLabels,
                .showDogEar = settings.paletteShowDogEar,
                .showDecayBadge =
                    settings.paletteShowDecayMarkers && entry.hasDecay,
                .selected = (activeRawId == entry.serverId),
                .hovered = hovered,
            },
            slotColors);
        ImGui::PopID();
      }
    }
  }
  ImGui::PopStyleVar();
}

void AllItemsPaletteView::renderHoverTooltip(
    const HardcodedPaletteContext &ctx, const Services::AppSettings &settings,
    const PaletteSlotColors &slotColors, uint16_t hoveredServerId) {
  if (!settings.paletteTooltipEnabled || hoveredServerId == 0) {
    tooltipCard_.reset();
    return;
  }
  const double nowSeconds = ImGui::GetTime();
  if (tooltipCard_.updateHoverTarget(nullptr, hoveredServerId, nowSeconds,
                                     settings.paletteTooltipDelayMs)) {
    tooltipCard_.renderTooltip(PaletteTooltipRenderParams{
        .brush = nullptr,
        .rawItemId = hoveredServerId,
        .brushRegistry = ctx.brushRegistry,
        .clientData = ctx.clientData,
        .technicalItems = ctx.technicalItems,
        .spriteManager = ctx.spriteManager,
        .uiAnimationMode = settings.uiAnimationMode,
        .tileSize = settings.paletteTooltipTileSize,
        .elapsedMs = uiAnimElapsedMs_,
        .nowSeconds = nowSeconds,
        .isLightTheme = slotColors.isLightTheme,
    });
  }
}

void AllItemsPaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                     bool /*horizontal*/) {
  rebuildSourceIfNeeded(ctx);
  const Services::AppSettings defaultSettings{};
  const Services::AppSettings &settings =
      ctx.appSettings ? *ctx.appSettings : defaultSettings;
  if (effectiveHideEmpty(ctx) != lastEffectiveHideEmpty_ ||
      settings.paletteSortKey != lastSortKey_ ||
      settings.paletteSortDir != lastSortDir_) {
    filterDirty_ = true;
  }
  if (filterDirty_) {
    rebuildFiltered(settings);
  }
  if (!ctx.clientData || !ctx.brushRegistry) {
    ImGui::TextDisabled(ICON_FA_BOX_OPEN " Load a map to browse items");
    return;
  }

  const int spacing =
      Services::normalizePaletteGridSpacing(settings.paletteGridSpacing);
  const bool isList =
      (settings.paletteViewMode == Services::PaletteViewMode::List);
  const PaletteSlotColors slotColors = resolvePaletteSlotColors();

  uiAnimElapsedMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();

  const uint16_t activeRawId = [&]() -> uint16_t {
    if (!ctx.brushController) {
      return 0;
    }
    const auto idOpt = ctx.brushController->getCurrentItemId();
    return idOpt ? static_cast<uint16_t>(*idOpt) : 0;
  }();

  const ItemEntry *hoveredItem = nullptr;
  bool wheelScrolled = false;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                      ImVec2(0.0f, static_cast<float>(spacing)));
  if (ImGui::BeginChild("##AllItemsGrid", ImVec2(0, 0),
                        ImGuiChildFlags_Borders)) {
    const ImGuiIO &io = ImGui::GetIO();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f)) {
      tooltipCard_.onWheel();
      wheelScrolled = true;
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();
    if (filteredIndices_.empty()) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_FILTER_CIRCLE_XMARK " No items match filter");
      ImGui::Unindent(8.0f);
    } else if (isList) {
      renderListView(ctx, settings, slotColors, activeRawId, spacing, dl,
                     hoveredItem);
    } else {
      renderGridView(ctx, settings, slotColors, activeRawId, spacing, dl,
                     hoveredItem);
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  const uint16_t hoveredServerId =
      (!wheelScrolled && hoveredItem) ? hoveredItem->serverId : 0;
  renderHoverTooltip(ctx, settings, slotColors, hoveredServerId);
}

bool AllItemsPaletteView::jumpToBrush(const HardcodedPaletteContext &ctx,
                                      const Brushes::IBrush *brush) {
  if (!brush || brush->getType() != Brushes::BrushType::Raw) {
    return false;
  }
  const auto *rawBrush = dynamic_cast<const Brushes::RawBrush *>(brush);
  const uint16_t serverId =
      rawBrush ? rawBrush->getItemId()
               : static_cast<uint16_t>(brush->getLookId());
  if (serverId == 0) {
    return false;
  }

  rebuildSourceIfNeeded(ctx);
  auto it = std::lower_bound(
      allItems_.begin(), allItems_.end(), serverId,
      [](const ItemEntry &entry, uint16_t sid) { return entry.serverId < sid; });
  if (it == allItems_.end() || it->serverId != serverId) {
    return false;
  }

  if (filterBuffer_[0] != '\0') {
    filterBuffer_[0] = '\0';
    filterDirty_ = true;
  }
  const Services::AppSettings defaultSettings{};
  const Services::AppSettings &settings =
      ctx.appSettings ? *ctx.appSettings : defaultSettings;
  if (it->isEmptyPlaceholder && effectiveHideEmpty(ctx)) {
    transientShowEmptyOverride_ = true;
    filterDirty_ = true;
  }
  if (effectiveHideEmpty(ctx) != lastEffectiveHideEmpty_ ||
      settings.paletteSortKey != lastSortKey_ ||
      settings.paletteSortDir != lastSortDir_) {
    filterDirty_ = true;
  }
  if (filterDirty_) {
    rebuildFiltered(settings);
  }
  pendingScrollServerId_ = serverId;
  return true;
}

} // namespace MapEditor::UI
