#include "UI/Widgets/Outfit/OutfitCatalogBrowser.h"
#include "UI/Core/SlotChrome.h"
#include "Core/UiAnimationMode.h"
#include "Domain/CreatureType.h"
#include "Services/AppSettings.h"
#include "Services/ClientDataService.h"
#include "UI/Utils/ToolbarButtons.h"
#include "UI/Widgets/Outfit/OutfitPaletteRenderer.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/StackFormat.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <array>
#include <imgui.h>
#include <limits>
#include <string_view>
#include <unordered_map>

namespace MapEditor::UI {

void OutfitCatalogBrowser::reset() noexcept {
  clearSearch();
  last_hovered_card_key_ = -1;
}

void OutfitCatalogBrowser::clearSearch() noexcept {
  search_buf_[0] = '\0';
  last_filter_kind_ = -1;
  last_filter_key_.clear();
}

void OutfitCatalogBrowser::invalidate() noexcept {
  cached_client_data_ = nullptr;
  cached_catalog_epoch_ = 0;
  cached_outfit_count_ = 0;
  cached_mount_count_ = 0;
  last_filter_kind_ = -1;
  last_filter_key_.clear();
}

void OutfitCatalogBrowser::ensureLoaded(
    const Services::ClientDataService *client_data) {
  if (!client_data) {
    outfits_.clear();
    mounts_.clear();
    invalidate();
    return;
  }
  const uint64_t epoch = client_data->getCatalogEpoch();
  const size_t outfit_cnt = client_data->getOutfitCount();
  const size_t mount_cnt = client_data->getMounts().size();
  if (cached_client_data_ == client_data && cached_catalog_epoch_ == epoch &&
      cached_outfit_count_ == outfit_cnt && cached_mount_count_ == mount_cnt) {
    return;
  }

  cached_client_data_ = client_data;
  cached_catalog_epoch_ = epoch;
  cached_outfit_count_ = outfit_cnt;
  cached_mount_count_ = mount_cnt;
  last_filter_kind_ = -1;
  last_filter_key_.clear();
  outfits_.clear();
  mounts_.clear();

  std::unordered_map<uint16_t, std::string> creature_names;
  for (const auto &ct : client_data->getCreatures()) {
    if (ct && ct->outfit.lookType != 0 && !ct->name.empty()) {
      creature_names.try_emplace(ct->outfit.lookType, ct->name);
    }
  }

  const auto &outfits = client_data->getOutfits();
  outfits_.reserve(outfits.size());
  for (const auto &data : outfits) {
    if (data.id == 0 || data.id > std::numeric_limits<uint16_t>::max()) {
      continue;
    }
    const uint16_t id = static_cast<uint16_t>(data.id);
    std::string label = data.name;
    if (label.empty()) {
      if (const auto *md = client_data->getMountByClientId(id);
          md && !md->name.empty()) {
        label = md->name;
      } else if (auto it = creature_names.find(id);
                 it != creature_names.end()) {
        label = it->second;
      }
    }
    outfits_.push_back(
        Entry{id, label, ::MapEditor::Utils::toLowerAscii(label)});
  }

  const auto &catalog = client_data->getMounts();
  mounts_.reserve(catalog.size());
  for (const auto &m : catalog) {
    if (const IO::ClientItem *data = client_data->getOutfitData(m.client_id);
        data && data->pattern_z <= 1) {
      mounts_.push_back(
          Entry{m.client_id, m.name, ::MapEditor::Utils::toLowerAscii(m.name)});
    }
  }

  auto by_id = [](const Entry &a, const Entry &b) { return a.id < b.id; };
  std::sort(outfits_.begin(), outfits_.end(), by_id);
  std::sort(mounts_.begin(), mounts_.end(), by_id);
}

std::string_view OutfitCatalogBrowser::lookupName(uint16_t id,
                                                  bool is_mount) const noexcept {
  if (id == 0) {
    return {};
  }
  const auto &list = is_mount ? mounts_ : outfits_;
  const auto it = std::lower_bound(
      list.begin(), list.end(), id,
      [](const Entry &e, uint16_t target) { return e.id < target; });
  if (it != list.end() && it->id == id) {
    return it->name;
  }
  return {};
}

void OutfitCatalogBrowser::renderSearchBar(const char *id_scope) {
  ImGui::PushID(id_scope ? id_scope : "CatalogSearch");
  const float frame_h = ImGui::GetFrameHeight();
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  ImGui::SetNextItemWidth(
      std::max(60.0f, ImGui::GetContentRegionAvail().x - frame_h - sp));
  ImGui::InputTextWithHint("##Search", "Search ID or name...",
                           search_buf_.data(), search_buf_.size());
  ImGui::SameLine(0.0f, sp);
  if (Utils::RenderSquareIconButton("Clear", ICON_FA_XMARK,
                                    "Clear search filter", false,
                                    search_buf_[0] == '\0')) {
    search_buf_[0] = '\0';
  }
  ImGui::PopID();
}

void OutfitCatalogBrowser::rebuildFilter(bool is_mount) {
  const int filter_kind = is_mount ? 1 : 0;
  const std::string filter_lower =
      ::MapEditor::Utils::toLowerAscii(search_buf_.data());
  if (last_filter_kind_ == filter_kind && last_filter_key_ == filter_lower) {
    return;
  }
  last_filter_kind_ = filter_kind;
  last_filter_key_ = filter_lower;
  filtered_indices_.clear();
  const auto &source = is_mount ? mounts_ : outfits_;
  for (size_t i = 0; i < source.size(); ++i) {
    if (filter_lower.empty() ||
        std::to_string(source[i].id).find(filter_lower) != std::string::npos ||
        source[i].name_lower.find(filter_lower) != std::string::npos) {
      filtered_indices_.push_back(i);
    }
  }
}

bool OutfitCatalogBrowser::renderGrid(
    bool is_mount, bool use_mount_colors, const Domain::Outfit &preview_colors,
    uint16_t selected_id, uint16_t &out_picked_id,
    const Services::ClientDataService *client_data,
    Services::SpriteManager *sprite_manager,
    const Services::AppSettings *app_settings) {
  const auto &source = is_mount ? mounts_ : outfits_;
  if (!client_data || source.empty()) {
    ImGui::TextWrapped("%s", is_mount ? "No mounts available for this client."
                                      : "No outfits loaded.");
    return false;
  }

  rebuildFilter(is_mount);

  bool picked = false;
  const float sp = ImGui::GetStyle().ItemSpacing.x;
  ImGui::BeginChild(is_mount ? "##MountCardsScroll" : "##OutfitCardsScroll",
                    ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
  const UiAnimationMode anim_mode =
      app_settings ? app_settings->uiAnimationMode : UiAnimationMode::OnHover;
  const int64_t elapsed_ms = OutfitWidgets::nowMs();
  int hovered_this_frame = -1;
  constexpr float kCardW = 78.0f;
  constexpr float kThumb = 64.0f;
  const int cols = std::max(
      1, static_cast<int>((ImGui::GetContentRegionAvail().x + sp) /
                          (kCardW + sp)));
  const int rows = static_cast<int>(
      (filtered_indices_.size() + static_cast<size_t>(cols) - 1u) /
      static_cast<size_t>(cols));

  const SlotChromeColors slot_colors = resolveSlotChromeColors();
  ImGuiListClipper clipper;
  clipper.Begin(rows);
  while (clipper.Step()) {
    for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
      for (int c = 0; c < cols; ++c) {
        const size_t fi = static_cast<size_t>(r * cols + c);
        if (fi >= filtered_indices_.size()) {
          break;
        }
        if (c > 0) {
          ImGui::SameLine(0.0f, sp);
        }
        const int mode_offset = is_mount ? 100000 : 0;
        ImGui::PushID(static_cast<int>(fi) + mode_offset);
        const auto &entry = source[filtered_indices_[fi]];
        const int card_key = mode_offset + static_cast<int>(entry.id);
        const bool animate_card =
            (anim_mode == UiAnimationMode::Always) ||
            (anim_mode == UiAnimationMode::OnHover &&
             card_key == last_hovered_card_key_);
        const Core::UiTextureRegion tex = OutfitWidgets::resolveBrowserCardTexture(
            entry.id, is_mount, use_mount_colors, preview_colors, animate_card,
            elapsed_ms, client_data, sprite_manager);
        std::array<char, 24> cap_buf{};
        const std::string_view caption =
            entry.name.empty()
                ? MapEditor::Utils::formatToStack(cap_buf, "#{}", entry.id)
                : std::string_view(entry.name);
        std::array<char, 128> tip_buf{};
        const std::string_view tip =
            entry.name.empty()
                ? MapEditor::Utils::formatToStack(tip_buf, "ID #{}", entry.id)
                : MapEditor::Utils::formatToStack(tip_buf, "#{} - {}",
                                                  entry.id, entry.name);
        if (OutfitWidgets::drawBrowserCard("##card", tex, caption, tip, kCardW,
                                           kThumb, selected_id == entry.id,
                                           &slot_colors)) {
          out_picked_id = entry.id;
          picked = true;
        }
        if (ImGui::IsItemHovered()) {
          hovered_this_frame = card_key;
        }
        ImGui::PopID();
      }
    }
  }
  last_hovered_card_key_ = hovered_this_frame;
  ImGui::EndChild();
  return picked;
}

} // namespace MapEditor::UI
