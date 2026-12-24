#include "UI/Windows/Palettes/AllItemsPaletteView.h"

#include "Brushes/BrushController.h"
#include "Brushes/BrushRegistry.h"
#include "Brushes/Types/RawBrush.h"
#include "Core/UiAnimationMode.h"
#include "Domain/ItemType.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "Services/TechnicalItemRegistry.h"
#include "UI/Helpers/AllItemsModel.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Utils/BrushIndicatorResolver.h"
#include "UI/Utils/BrushPreviewResolver.h"
#include "UI/Utils/PreviewUtils.h"
#include "UI/Widgets/PaletteSlotRenderer.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string_view>

namespace MapEditor::UI {
namespace {

bool matchesWildcardToken(std::string_view token,
                          std::string_view lowerName,
                          uint16_t serverId, uint32_t clientId) {
  if (token.empty()) {
    return true;
  }
  const bool prefixWild = token.starts_with('*');
  const bool suffixWild = token.ends_with('*') && token.size() > 1;
  std::string_view core = token;
  if (prefixWild) core.remove_prefix(1);
  if (suffixWild && !core.empty()) core.remove_suffix(1);
  if (core.empty()) {
    return true;
  }

  uint32_t num = 0;
  const auto res = std::from_chars(core.data(), core.data() + core.size(), num);
  if (res.ec == std::errc{} && res.ptr == core.data() + core.size()) {
    if (serverId == num || clientId == num) {
      return true;
    }
    if (prefixWild || suffixWild) {
      char sBuf[16], cBuf[16];
      const auto sRes = std::to_chars(sBuf, sBuf + sizeof(sBuf), serverId);
      const auto cRes = std::to_chars(cBuf, cBuf + sizeof(cBuf), clientId);
      const std::string_view sSv(sBuf, static_cast<size_t>(sRes.ptr - sBuf));
      const std::string_view cSv(cBuf, static_cast<size_t>(cRes.ptr - cBuf));
      auto matchId = [&](std::string_view idSv) {
        if (prefixWild && suffixWild) return idSv.find(core) != std::string_view::npos;
        if (suffixWild) return idSv.starts_with(core);
        return idSv.ends_with(core);
      };
      if (matchId(sSv) || matchId(cSv)) {
        return true;
      }
    }
  }
  return lowerName.find(core) != std::string_view::npos;
}

bool matchesAllItemsQuery(std::string_view query, std::string_view lowerName,
                          uint16_t serverId, uint32_t clientId) {
  size_t pos = 0;
  while (pos < query.size()) {
    while (pos < query.size() &&
           std::isspace(static_cast<unsigned char>(query[pos])) != 0) {
      ++pos;
    }
    if (pos >= query.size()) break;
    size_t end = pos;
    while (end < query.size() &&
           std::isspace(static_cast<unsigned char>(query[end])) == 0) {
      ++end;
    }
    if (!matchesWildcardToken(query.substr(pos, end - pos), lowerName, serverId,
                              clientId)) {
      return false;
    }
    pos = end;
  }
  return true;
}

} // namespace

const char *AllItemsPaletteView::icon() const noexcept {
  return ICON_FA_BOXES_STACKED;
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
    if (!item.name.empty()) {
      entry.displayName = item.name;
    } else {
      entry.displayName = std::format("Item {}", item.server_id);
    }
    entry.lowerName = toAsciiLower(entry.displayName);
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
  const std::string_view rawFilter = trimAsciiWhitespace(filterBuffer_);
  if (rawFilter.empty()) {
    filteredIndices_.reserve(allItems_.size());
    for (size_t i = 0; i < allItems_.size(); ++i) {
      if (hideEmptyItems_ && allItems_[i].isEmptyPlaceholder) {
        continue;
      }
      filteredIndices_.push_back(i);
    }
  } else {
    const std::string lowerQuery = toAsciiLower(rawFilter);
    for (size_t i = 0; i < allItems_.size(); ++i) {
      const auto &entry = allItems_[i];
      if (hideEmptyItems_ && entry.isEmptyPlaceholder) {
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
                       if (ea.lowerName != eb.lowerName) {
                         return asc ? (ea.lowerName < eb.lowerName)
                                    : (ea.lowerName > eb.lowerName);
                       }
                       return asc ? (ea.serverId < eb.serverId)
                                  : (ea.serverId > eb.serverId);
                     });
  }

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
  Services::AppSettings &settings =
      ctx.appSettings ? *ctx.appSettings : fallbackSettings_;

  const PaletteToolbarOptions options{
      .showFilterAll = false,
      .searchHint = ICON_FA_MAGNIFYING_GLASS " Name, SID, CID or *...",
      .searchTooltip =
          "Filter all items by name, Server ID, Client ID, or wildcard (*). "
          "Press Enter to select first match, Esc to clear.",
      .showHideEmptyToggle = true,
      .hideEmptyItems = hideEmptyItems_,
  };
  const PaletteToolbarResult res = toolbar_.render(
      settings, filterBuffer_, sizeof(filterBuffer_), "AllItemsToolbar", options);

  if (res.hideEmptyToggled) {
    hideEmptyItems_ = !hideEmptyItems_;
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
  }
  if (res.filterChanged || res.filterCleared) {
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
  }
  if (res.settingsChanged) {
    filterDirty_ = true;
    tooltipCard_.onListRebuilt();
    if (ctx.onSettingsChanged) {
      ctx.onSettingsChanged();
    }
  }
  if (settings.paletteSortKey != lastSortKey_ ||
      settings.paletteSortDir != lastSortDir_) {
    filterDirty_ = true;
  }
  if (filterDirty_) {
    rebuildFiltered(settings);
  }
  if (res.submitFirstMatch && !filteredIndices_.empty() &&
      ctx.brushController && ctx.brushRegistry) {
    const uint16_t sid = allItems_[filteredIndices_.front()].serverId;
    if (auto *raw = ctx.brushRegistry->getOrCreateRAWBrush(sid)) {
      ctx.brushController->setBrush(raw);
      tooltipCard_.onClick(raw);
    }
  }

  const size_t visibleTotal =
      hideEmptyItems_ ? (allItems_.size() - emptyPlaceholderCount_)
                      : allItems_.size();
  if (hideEmptyItems_ && emptyPlaceholderCount_ > 0) {
    ImGui::TextDisabled("%zu / %zu items (%zu empty hidden)",
                        filteredIndices_.size(), visibleTotal,
                        emptyPlaceholderCount_);
  } else {
    ImGui::TextDisabled("%zu / %zu items", filteredIndices_.size(),
                        visibleTotal);
  }
}

void AllItemsPaletteView::renderBody(const HardcodedPaletteContext &ctx,
                                     bool /*horizontal*/) {
  rebuildSourceIfNeeded(ctx);
  const Services::AppSettings &settings =
      ctx.appSettings ? *ctx.appSettings : fallbackSettings_;
  if (settings.paletteSortKey != lastSortKey_ ||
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
  const float iconSize = settings.paletteIconSize;
  const bool showLabels = settings.paletteShowLabels;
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
    const int totalItems = static_cast<int>(filteredIndices_.size());
    if (totalItems == 0) {
      ImGui::Indent(8.0f);
      ImGui::Spacing();
      ImGui::TextDisabled(ICON_FA_FILTER_CIRCLE_XMARK " No items match filter");
      ImGui::Unindent(8.0f);
    } else if (isList) {
      const float rowH = paletteListRowHeight();
      const float availW = std::max(16.0f, ImGui::GetContentRegionAvail().x);
      const float rowW = std::max(16.0f, availW - 2.0f * static_cast<float>(spacing));
      const float startX = ImGui::GetCursorPosX();

      ImGuiListClipper clipper;
      clipper.Begin(totalItems, rowH + 2.0f);
      while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
          const ItemEntry &entry = allItems_[filteredIndices_[static_cast<size_t>(i)]];
          ImGui::SetCursorPosX(startX + static_cast<float>(spacing));
          ImGui::PushID(static_cast<int>(entry.serverId));
          const ImVec2 rMin = ImGui::GetCursorScreenPos();
          const ImVec2 rMax(rMin.x + rowW, rMin.y + rowH);
          ImGui::InvisibleButton("##item_row", ImVec2(rowW, rowH));
          const bool hovered = ImGui::IsItemHovered();
          if (hovered) {
            hoveredItem = &entry;
          }
          if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && ctx.brushController) {
            if (auto *raw = ctx.brushRegistry->getOrCreateRAWBrush(entry.serverId)) {
              ctx.brushController->setBrush(raw);
              tooltipCard_.onClick(raw);
            }
          }
          const bool animate = (settings.uiAnimationMode == UiAnimationMode::Always) ||
                               (settings.uiAnimationMode == UiAnimationMode::OnHover && hovered);
          const int frame = (animate && entry.type && entry.type->frames > 1)
                                ? Rendering::ItemAnimation::getPhase(*entry.type, uiAnimElapsedMs_, 0, 0, 0)
                                : 0;
          Utils::ResolvedBrushPreview preview;
          preview.isItem = true;
          preview.previewId = entry.serverId;
          if (ctx.spriteManager && entry.type) {
            preview.texture = Utils::GetItemPreview(*ctx.spriteManager, entry.type, std::nullopt, frame);
          }
          preview.fallbackLabel = std::format("{}", entry.serverId);
          const auto ind = Utils::resolveItemIndicator(
              entry.type, ctx.clientData, ctx.technicalItems);
          const PaletteListRowRenderSpec spec{
              .rowMin = rMin,
              .rowMax = rMax,
              .preview = &preview,
              .displayName = entry.displayName,
              .serverId = entry.serverId,
              .dogEarCategory = PaletteDogEarCategory::DefaultRaw,
              .indicator = ind,
              .showDogEar = settings.paletteShowDogEar,
              .showDecayBadge = settings.paletteShowDecayMarkers && entry.hasDecay,
              .selected = (activeRawId == entry.serverId),
              .hovered = hovered,
          };
          renderListRow(dl, spec, slotColors);
          ImGui::PopID();
        }
      }
    } else {
      const float cellW = paletteGridCellWidth(iconSize);
      const float cellH = paletteGridCellHeight(iconSize, showLabels);
      const float rowStride = cellH + static_cast<float>(spacing);
      const int availW =
          std::max(1, static_cast<int>(std::floor(ImGui::GetContentRegionAvail().x)));
      const JustifiedGridLayout layout = computeJustifiedGridColumns(
          availW, static_cast<int>(std::lround(cellW)), spacing);
      const int columns = layout.columns;
      const int totalRows = (totalItems + columns - 1) / columns;
      const float startX = ImGui::GetCursorPosX();

      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,
                          ImVec2(static_cast<float>(spacing), static_cast<float>(spacing)));
      ImGuiListClipper clipper;
      clipper.Begin(totalRows, rowStride);
      while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
          const float rowY = ImGui::GetCursorPosY();
          const int rStart = row * columns;
          const int rEnd = std::min(rStart + columns, totalItems);
          for (int i = rStart; i < rEnd; ++i) {
            const int col = i - rStart;
            const ItemEntry &entry = allItems_[filteredIndices_[static_cast<size_t>(i)]];
            ImGui::SetCursorPos(ImVec2(
                startX + static_cast<float>(justifiedColumnX(layout, col)), rowY));
            ImGui::PushID(static_cast<int>(entry.serverId));
            const ImVec2 cMin = ImGui::GetCursorScreenPos();
            const ImVec2 cMax(cMin.x + cellW, cMin.y + cellH);
            ImGui::InvisibleButton("##item_slot", ImVec2(cellW, cellH));
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) {
              hoveredItem = &entry;
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && ctx.brushController) {
              if (auto *raw = ctx.brushRegistry->getOrCreateRAWBrush(entry.serverId)) {
                ctx.brushController->setBrush(raw);
                tooltipCard_.onClick(raw);
              }
            }
            const bool animate = (settings.uiAnimationMode == UiAnimationMode::Always) ||
                                 (settings.uiAnimationMode == UiAnimationMode::OnHover && hovered);
            const int frame = (animate && entry.type && entry.type->frames > 1)
                                  ? Rendering::ItemAnimation::getPhase(*entry.type, uiAnimElapsedMs_, 0, 0, 0)
                                  : 0;
            Utils::ResolvedBrushPreview preview;
            preview.isItem = true;
            preview.previewId = entry.serverId;
            if (ctx.spriteManager && entry.type) {
              preview.texture = Utils::GetItemPreview(*ctx.spriteManager, entry.type, std::nullopt, frame);
            }
            preview.fallbackLabel = std::format("{}", entry.serverId);
            const auto ind = Utils::resolveItemIndicator(
                entry.type, ctx.clientData, ctx.technicalItems);
            const PaletteGridSlotRenderSpec spec{
                .cellMin = cMin,
                .cellMax = cMax,
                .iconSize = iconSize,
                .preview = &preview,
                .label = entry.displayName,
                .dogEarCategory = PaletteDogEarCategory::DefaultRaw,
                .indicator = ind,
                .showLabels = showLabels,
                .showDogEar = settings.paletteShowDogEar,
                .showDecayBadge = settings.paletteShowDecayMarkers && entry.hasDecay,
                .selected = (activeRawId == entry.serverId),
                .hovered = hovered,
            };
            renderGridSlot(dl, spec, slotColors);
            ImGui::PopID();
          }
        }
      }
      ImGui::PopStyleVar();
    }
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();

  const Brushes::IBrush *hoveredBrush = nullptr;
  if (!wheelScrolled && hoveredItem) {
    hoveredBrush = ctx.brushRegistry->getOrCreateRAWBrush(hoveredItem->serverId);
  }

  if (settings.paletteTooltipEnabled && hoveredBrush) {
    const double nowSeconds = ImGui::GetTime();
    if (tooltipCard_.updateHover(hoveredBrush, nowSeconds,
                                 settings.paletteTooltipDelayMs)) {
      tooltipCard_.renderTooltip(PaletteTooltipRenderParams{
          .brush = hoveredBrush,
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
  } else {
    tooltipCard_.reset();
  }
}

} // namespace MapEditor::UI
