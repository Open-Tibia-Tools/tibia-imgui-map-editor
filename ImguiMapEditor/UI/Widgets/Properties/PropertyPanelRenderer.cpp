#include "PropertyPanelRenderer.h"

#include "Core/Config.h"
#include "Domain/ChunkedMap.h"
#include "Domain/Creature.h"
#include "Domain/Item.h"
#include "Domain/ItemType.h"
#include "Domain/OtbmVersion.h"
#include "Domain/Position.h"
#include "Domain/Spawn.h"
#include "PodiumPropertySection.h"
#include "PropertyWidgets.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "UI/Utils/PreviewUtils.h"
#include "ext/fontawesome6/IconsFontAwesome6.h"
#include <algorithm>
#include <cstdint>
#include <imgui.h>
#include <limits>
#include <optional>
#include <string>

namespace MapEditor::UI::Properties {

namespace {

constexpr int kMaxUint16Attr = std::numeric_limits<uint16_t>::max();
constexpr int kMaxUint8Attr = std::numeric_limits<uint8_t>::max();
constexpr int kMinStackCount = 1;
constexpr int kMaxStackCount = 100;

} // namespace

void PropertyPanelRenderer::setContext(const Context &ctx) {
  const uint64_t next_instance_id =
      ctx.item       ? ctx.item->getInstanceId()
      : ctx.spawn    ? ctx.spawn->getInstanceId()
      : ctx.creature ? ctx.creature->getInstanceId()
                     : uint64_t{0};
  const uint32_t next_otbm_version = ctx.otbm_version.value_or(
      ctx.map ? ctx.map->getVersion().otbm_version : 0u);
  const uint32_t next_map_rev = ctx.map ? ctx.map->getRevision() : 0u;
  const bool context_changed =
      (item_ != ctx.item || spawn_ != ctx.spawn || creature_ != ctx.creature ||
       tile_pos_ != ctx.tile_pos || target_instance_id_ != next_instance_id ||
       map_ != ctx.map || otbm_version_ != next_otbm_version);
  const bool external_map_change =
      (ctx.map != nullptr && next_map_rev != last_map_revision_);

  item_ = ctx.item;
  spawn_ = ctx.spawn;
  creature_ = ctx.creature;
  tile_pos_ = ctx.tile_pos;
  target_instance_id_ = next_instance_id;
  otbm_version_ = next_otbm_version;
  sprite_manager_ = ctx.sprite_manager;
  map_width_ = ctx.map_width;
  map_height_ = ctx.map_height;
  map_ = ctx.map;
  history_ = ctx.history;
  item_type_ = item_ ? item_->getType() : nullptr;
  caps_ = item_
              ? Services::Map::EntityPropertyService::resolveItemCapabilities(
                    *item_, otbm_version_)
              : Services::Map::ItemPropertyCapabilities{};
  panel_type_ = detectPanelType();

  if (context_changed || external_map_change) {
    dirty_ = false;
    podium_dirty_ = false;
    loadValuesFromContext();
    last_map_revision_ = next_map_rev;
  }
}

PanelType PropertyPanelRenderer::detectPanelType() const noexcept {
  if (spawn_ && !item_ && !creature_) {
    return PanelType::Spawn;
  }
  if (creature_ && !item_) {
    return PanelType::Creature;
  }
  if (!item_) {
    return PanelType::None;
  }
  if (caps_.is_depot) {
    return PanelType::Depot;
  }
  if (caps_.is_container) {
    return PanelType::Container;
  }
  if (caps_.is_writable) {
    return PanelType::Writeable;
  }
  if (caps_.is_fluid) {
    return PanelType::Splash;
  }
  if (caps_.is_door) {
    return PanelType::Door;
  }
  if (caps_.is_teleport) {
    return PanelType::Teleport;
  }
  if (caps_.is_podium) {
    return PanelType::Podium;
  }
  return PanelType::NormalItem;
}

const char *PropertyPanelRenderer::getPanelName() const noexcept {
  switch (panel_type_) {
  case PanelType::Container:
    return "Container";
  case PanelType::Writeable:
    return "Text";
  case PanelType::Splash:
    return "Fluid";
  case PanelType::Depot:
    return "Depot";
  case PanelType::Door:
    return "Door";
  case PanelType::Teleport:
    return "Teleport";
  case PanelType::Podium:
    return "Podium";
  case PanelType::NormalItem:
    return "Item";
  case PanelType::Spawn:
    return "Spawn";
  case PanelType::Creature:
    return "Creature";
  default:
    return "Properties";
  }
}

void PropertyPanelRenderer::loadValuesFromContext() {
  edit_ = EditState{};

  if (item_) {
    const auto snapshot =
        Services::Map::EntityPropertyService::readItemProperties(*item_);
    edit_.action_id = static_cast<int>(snapshot.action_id);
    edit_.unique_id = static_cast<int>(snapshot.unique_id);
    edit_.count = static_cast<int>(snapshot.count);
    edit_.tier = static_cast<int>(snapshot.tier);
    edit_.charges = static_cast<int>(snapshot.charges);
    edit_.door_id = static_cast<int>(snapshot.door_id);
    edit_.depot_id = static_cast<int>(snapshot.depot_id);
    edit_.fluid_type = static_cast<int>(snapshot.fluid_type);
    edit_.text = snapshot.text;
    edit_.has_teleport = snapshot.teleport_dest.has_value();
    if (snapshot.teleport_dest.has_value()) {
      edit_.tele_x = snapshot.teleport_dest->x;
      edit_.tele_y = snapshot.teleport_dest->y;
      edit_.tele_z = snapshot.teleport_dest->z;
    }
    if (caps_.is_podium) {
      edit_.podium =
          Services::Map::EntityPropertyService::readPodiumProperties(*item_);
    }
  }

  if (spawn_) {
    edit_.spawn_radius = spawn_->radius;
    edit_.spawn_npc_radius = spawn_->npc_radius;
  }

  if (creature_) {
    edit_.spawn_time = creature_->spawn_time;
    edit_.direction = creature_->direction;
  }
}

Services::Map::ItemPropertyEdit PropertyPanelRenderer::getItemEditValues() const {
  std::optional<Domain::Position> teleport_dest;
  if (edit_.has_teleport) {
    teleport_dest = Domain::Position{
        std::max(0, edit_.tele_x),
        std::max(0, edit_.tele_y),
        static_cast<int16_t>(
            std::clamp(edit_.tele_z, static_cast<int>(Config::Map::MIN_FLOOR),
                       static_cast<int>(Config::Map::MAX_FLOOR))),
    };
  }

  std::optional<Services::Map::PodiumPropertyEdit> podium;
  if (caps_.is_podium &&
      (podium_dirty_ || (item_ && item_->hasPodiumOutfit()))) {
    podium = edit_.podium;
  }

  return Services::Map::ItemPropertyEdit{
      .action_id = static_cast<uint16_t>(
          std::clamp(edit_.action_id, 0, kMaxUint16Attr)),
      .unique_id = static_cast<uint16_t>(
          std::clamp(edit_.unique_id, 0, kMaxUint16Attr)),
      .count = static_cast<uint16_t>(
          std::clamp(edit_.count, kMinStackCount, kMaxStackCount)),
      .charges = static_cast<uint16_t>(
          std::clamp(edit_.charges, 0, kMaxUint16Attr)),
      .tier =
          static_cast<uint8_t>(std::clamp(edit_.tier, 0, kMaxUint8Attr)),
      .depot_id = static_cast<uint32_t>(
          std::clamp(edit_.depot_id, 0, kMaxUint16Attr)),
      .fluid_type = static_cast<uint16_t>(
          std::clamp(edit_.fluid_type, 0, kMaxUint16Attr)),
      .text = edit_.text,
      .teleport_dest = teleport_dest,
      .door_id =
          static_cast<uint32_t>(std::clamp(edit_.door_id, 0, kMaxUint8Attr)),
      .podium = podium,
  };
}

void PropertyPanelRenderer::setItemEditValues(
    const Services::Map::ItemPropertyEdit &edit) {
  edit_.action_id = std::clamp(static_cast<int>(edit.action_id), 0, kMaxUint16Attr);
  edit_.unique_id = std::clamp(static_cast<int>(edit.unique_id), 0, kMaxUint16Attr);
  edit_.count =
      std::clamp(static_cast<int>(edit.count), kMinStackCount, kMaxStackCount);
  edit_.charges = std::clamp(static_cast<int>(edit.charges), 0, kMaxUint16Attr);
  edit_.tier = std::clamp(static_cast<int>(edit.tier), 0, kMaxUint8Attr);
  edit_.depot_id = std::clamp(static_cast<int>(edit.depot_id), 0, kMaxUint16Attr);
  edit_.fluid_type = static_cast<int>(edit.fluid_type);
  edit_.text = edit.text;
  edit_.has_teleport = edit.teleport_dest.has_value();
  if (edit.teleport_dest.has_value()) {
    edit_.tele_x = std::max(0, edit.teleport_dest->x);
    edit_.tele_y = std::max(0, edit.teleport_dest->y);
    edit_.tele_z = std::clamp(static_cast<int>(edit.teleport_dest->z),
                              static_cast<int>(Config::Map::MIN_FLOOR),
                              static_cast<int>(Config::Map::MAX_FLOOR));
  } else {
    edit_.tele_x = 0;
    edit_.tele_y = 0;
    edit_.tele_z = static_cast<int>(Config::Map::GROUND_LAYER);
  }
  edit_.door_id = std::clamp(static_cast<int>(edit.door_id), 0, kMaxUint8Attr);
  if (edit.podium.has_value()) {
    edit_.podium = *edit.podium;
    podium_dirty_ = true;
  }
  dirty_ = true;
}

Services::Map::SpawnPropertyEdit
PropertyPanelRenderer::getSpawnEditValues() const {
  const bool show_npc = (map_ && map_->getFormatProfile().usesSplitSpawns()) ||
                        (spawn_ && spawn_->npc_radius > 0) ||
                        edit_.spawn_npc_radius > 0;
  return Services::Map::SpawnPropertyEdit{
      .radius = std::clamp(edit_.spawn_radius, Config::Spawn::MIN_RADIUS,
                           Config::Spawn::MAX_RADIUS),
      .npc_radius = show_npc
                        ? std::optional<int32_t>{std::clamp(
                              edit_.spawn_npc_radius, 0,
                              Config::Spawn::MAX_RADIUS)}
                        : std::nullopt,
  };
}

void PropertyPanelRenderer::setSpawnEditValues(
    const Services::Map::SpawnPropertyEdit &edit) {
  edit_.spawn_radius = std::clamp(edit.radius, Config::Spawn::MIN_RADIUS,
                                  Config::Spawn::MAX_RADIUS);
  if (edit.npc_radius.has_value()) {
    edit_.spawn_npc_radius =
        std::clamp(*edit.npc_radius, 0, Config::Spawn::MAX_RADIUS);
  }
  dirty_ = true;
}

Services::Map::CreaturePropertyEdit
PropertyPanelRenderer::getCreatureEditValues() const {
  return Services::Map::CreaturePropertyEdit{
      .spawn_time = std::clamp(edit_.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
                               Config::Spawn::MAX_SPAWN_TIME),
      .direction = std::clamp(edit_.direction, 0, 3),
  };
}

void PropertyPanelRenderer::setCreatureEditValues(
    const Services::Map::CreaturePropertyEdit &edit) {
  edit_.spawn_time = std::clamp(edit.spawn_time, Config::Spawn::MIN_SPAWN_TIME,
                                Config::Spawn::MAX_SPAWN_TIME);
  edit_.direction = std::clamp(edit.direction, 0, 3);
  dirty_ = true;
}

bool PropertyPanelRenderer::applyPendingChanges() {
  dirty_ = false;

  if (!map_ || target_instance_id_ == 0) {
    podium_dirty_ = false;
    return false;
  }

  Services::Map::EntityPropertyUpdateResult result{};
  if (item_) {
    const auto edit = getItemEditValues();
    podium_dirty_ = false;
    result = Services::Map::EntityPropertyService::applyItemProperties(
        *map_, history_, tile_pos_, target_instance_id_, edit);
  } else if (spawn_) {
    podium_dirty_ = false;
    result = Services::Map::EntityPropertyService::applySpawnProperties(
        *map_, history_, tile_pos_, target_instance_id_, getSpawnEditValues());
  } else if (creature_) {
    podium_dirty_ = false;
    result = Services::Map::EntityPropertyService::applyCreatureProperties(
        *map_, history_, tile_pos_, target_instance_id_,
        getCreatureEditValues());
  } else {
    podium_dirty_ = false;
    return false;
  }

  if (result.target_missing) {
    item_ = nullptr;
    spawn_ = nullptr;
    creature_ = nullptr;
    item_type_ = nullptr;
    target_instance_id_ = 0;
    caps_ = {};
    panel_type_ = PanelType::None;
    return false;
  }

  if (result.applied) {
    last_map_revision_ = map_->getRevision();
    if (item_) {
      caps_ = Services::Map::EntityPropertyService::resolveItemCapabilities(
          *item_, otbm_version_);
      panel_type_ = detectPanelType();
    }
    just_applied_ = true;
    apply_flash_frames_ = 15; // Flash for ~0.25s at 60fps
    return true;
  }
  return false;
}

void PropertyPanelRenderer::render() {
  if (panel_type_ == PanelType::None) {
    ImGui::TextDisabled("Select an item to view properties");
    return;
  }

  switch (panel_type_) {
  case PanelType::Container:
    renderContainerSection();
    break;
  case PanelType::Writeable:
    renderWriteableSection();
    break;
  case PanelType::Splash:
    renderSplashSection();
    break;
  case PanelType::Depot:
    renderDepotSection();
    break;
  case PanelType::Door:
    renderDoorSection();
    break;
  case PanelType::Teleport:
    renderTeleportSection();
    break;
  case PanelType::Podium:
    renderPodiumSection();
    break;
  case PanelType::NormalItem:
    renderNormalSection();
    break;
  case PanelType::Spawn:
    renderSpawnSection();
    break;
  case PanelType::Creature:
    renderCreatureSection();
    break;
  default:
    break;
  }

  if (dirty_) {
    (void)applyPendingChanges();
  }

  renderApplyIndicator();
}

void PropertyPanelRenderer::renderApplyIndicator() {
  if (apply_flash_frames_ > 0) {
    const float alpha = static_cast<float>(apply_flash_frames_) / 15.0f;
    const ImU32 color =
        IM_COL32(100, 255, 100, static_cast<int>(200.0f * alpha));

    const ImVec2 min = ImGui::GetWindowPos();
    const ImVec2 max(min.x + ImGui::GetWindowWidth(),
                     min.y + ImGui::GetWindowHeight());
    ImGui::GetWindowDrawList()->AddRect(min, max, color, 0, 0, 2.0f);

    --apply_flash_frames_;
  }
}

void PropertyPanelRenderer::renderCommonItemFields() {
  if (!item_) {
    return;
  }

  ImGui::Text("ID: %u", static_cast<unsigned>(item_->getServerId()));
  if (item_type_ && !item_type_->name.empty()) {
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", item_type_->name.c_str());
  }

  ImGui::Separator();

  dirty_ |= PropertyWidgets::inputActionId(edit_.action_id);
  dirty_ |= PropertyWidgets::inputUniqueId(edit_.unique_id);

  if (caps_.is_stackable) {
    dirty_ |= PropertyWidgets::inputCount(edit_.count, kMaxStackCount);
  }

  if (caps_.has_charges) {
    dirty_ |= PropertyWidgets::inputCharges(edit_.charges);
  }

  if (caps_.supports_tier) {
    dirty_ |= PropertyWidgets::inputTier(edit_.tier);
  }
}

void PropertyPanelRenderer::renderNormalSection() { renderCommonItemFields(); }

void PropertyPanelRenderer::renderContainerSection() {
  renderCommonItemFields();

  if (!item_) {
    return;
  }

  ImGui::Separator();

  const auto &items = item_->getContainerItems();
  const size_t used = items.size();
  uint16_t volume = item_type_ ? item_type_->volume : uint16_t{20};
  if (volume == 0) {
    volume = 20;
  }

  ImGui::Text(ICON_FA_BOX_OPEN " Container Contents: %zu / %u", used,
              static_cast<unsigned>(volume));

  constexpr int kCols = 5;
  constexpr int kVisibleRows = 4;
  constexpr float kSlotSize = 36.0f;
  constexpr float kPadding = 2.0f;
  const float child_height =
      kVisibleRows * (kSlotSize + kPadding) + kPadding + 8.0f;

  ImGui::BeginChild("ContainerItems", ImVec2(0, child_height), true);

  for (size_t i = 0; i < volume; ++i) {
    if (i % static_cast<size_t>(kCols) != 0) {
      ImGui::SameLine(0, kPadding);
    }

    const Domain::Item *slot_item =
        (i < items.size()) ? items[i].get() : nullptr;

    ImGui::PushID(static_cast<int>(i));

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImDrawList *dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(pos, ImVec2(pos.x + kSlotSize, pos.y + kSlotSize),
                      IM_COL32(40, 40, 40, 255));
    dl->AddRect(pos, ImVec2(pos.x + kSlotSize, pos.y + kSlotSize),
                IM_COL32(80, 80, 80, 255));

    if (slot_item && sprite_manager_) {
      const Domain::ItemType *slot_type = slot_item->getType();
      if (slot_type) {
        if (auto *tex = Utils::GetItemPreview(*sprite_manager_, slot_type)) {
          ImGui::SetCursorScreenPos(pos);
          Utils::RenderPreviewCard(tex, kSlotSize, false);

          if (ImGui::IsItemHovered()) {
            if (slot_type->name.empty()) {
              ImGui::SetTooltip("Item %u",
                                static_cast<unsigned>(slot_item->getServerId()));
            } else {
              ImGui::SetTooltip("%s (%u)", slot_type->name.c_str(),
                                static_cast<unsigned>(slot_item->getServerId()));
            }
          }
        } else {
          constexpr float kMargin = 4.0f;
          dl->AddRectFilled(
              ImVec2(pos.x + kMargin, pos.y + kMargin),
              ImVec2(pos.x + kSlotSize - kMargin, pos.y + kSlotSize - kMargin),
              IM_COL32(100, 150, 200, 255));
          ImGui::Dummy(ImVec2(kSlotSize, kSlotSize));
        }
      } else {
        ImGui::Dummy(ImVec2(kSlotSize, kSlotSize));
      }
    } else {
      ImGui::Dummy(ImVec2(kSlotSize, kSlotSize));
    }

    ImGui::PopID();
  }

  ImGui::EndChild();
}

void PropertyPanelRenderer::renderWriteableSection() {
  renderCommonItemFields();

  ImGui::Separator();
  ImGui::TextUnformatted("Text:");
  dirty_ |= PropertyWidgets::inputText(edit_.text);
}

void PropertyPanelRenderer::renderSplashSection() {
  renderCommonItemFields();

  ImGui::Separator();
  dirty_ |= PropertyWidgets::inputFluidType(edit_.fluid_type);
}

void PropertyPanelRenderer::renderDepotSection() {
  renderCommonItemFields();

  ImGui::Separator();

  if (map_) {
    const auto &towns = map_->getTowns();

    const char *preview = "No Town";
    for (const auto &town : towns) {
      if (static_cast<int>(town.id) == edit_.depot_id) {
        preview = town.name.c_str();
        break;
      }
    }

    ImGui::TextUnformatted("Depot Town:");
    if (ImGui::BeginCombo("##DepotTown", preview)) {
      const bool is_none = (edit_.depot_id == 0);
      if (ImGui::Selectable("No Town", is_none)) {
        edit_.depot_id = 0;
        dirty_ = true;
      }
      if (is_none) {
        ImGui::SetItemDefaultFocus();
      }

      for (const auto &town : towns) {
        ImGui::PushID(static_cast<int>(town.id));
        const bool is_selected = (static_cast<int>(town.id) == edit_.depot_id);
        if (ImGui::Selectable(town.name.c_str(), is_selected)) {
          edit_.depot_id = static_cast<int>(town.id);
          dirty_ = true;
        }
        if (is_selected) {
          ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
      }
      ImGui::EndCombo();
    }

    ImGui::TextDisabled("(Depot ID: %d)", edit_.depot_id);
  } else {
    dirty_ |= PropertyWidgets::inputDepotId(edit_.depot_id);
  }
}

void PropertyPanelRenderer::renderDoorSection() {
  renderCommonItemFields();

  ImGui::Separator();
  dirty_ |= PropertyWidgets::inputDoorId(edit_.door_id);
}

void PropertyPanelRenderer::renderTeleportSection() {
  renderCommonItemFields();

  ImGui::Separator();
  dirty_ |= ImGui::Checkbox("Teleport Destination", &edit_.has_teleport);
  if (edit_.has_teleport) {
    dirty_ |= PropertyWidgets::inputPosition(
        edit_.tele_x, edit_.tele_y, edit_.tele_z, map_width_, map_height_);
  }
}

void PropertyPanelRenderer::renderPodiumSection() {
  renderCommonItemFields();

  ImGui::Separator();
  if (renderPodiumControls(edit_.podium,
                           Domain::otbmOmitsPodiumOutfit(otbm_version_))) {
    dirty_ = true;
    podium_dirty_ = true;
  }
}

void PropertyPanelRenderer::renderSpawnSection() {
  ImGui::TextUnformatted("Spawn Point");
  ImGui::Separator();
  if (spawn_ && !dirty_ && !ImGui::IsAnyItemActive()) {
    edit_.spawn_radius = spawn_->radius;
    edit_.spawn_npc_radius = spawn_->npc_radius;
  }
  dirty_ |= PropertyWidgets::inputSpawnRadius(edit_.spawn_radius,
                                              Config::Spawn::MAX_RADIUS);
  if (spawn_) {
    const bool show_npc = (map_ && map_->getFormatProfile().usesSplitSpawns()) ||
                          spawn_->npc_radius > 0;
    if (show_npc) {
      dirty_ |= ImGui::SliderInt("NPC Radius", &edit_.spawn_npc_radius, 0,
                                 Config::Spawn::MAX_RADIUS);
      if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Split-spawn NPC radius (0 = inherit radius, %d-%d tiles)",
            Config::Spawn::MIN_RADIUS, Config::Spawn::MAX_RADIUS);
      }
      const char *kinds =
          (spawn_->hasMonsters() && spawn_->hasNpcs()) ? "Monster + NPC"
          : spawn_->hasMonsters()                      ? "Monster"
          : spawn_->hasNpcs()                          ? "NPC"
                                                       : "None";
      ImGui::TextDisabled("Kinds: %s", kinds);
    }
    ImGui::TextDisabled("Center: %d, %d, %d", spawn_->position.x,
                        spawn_->position.y, spawn_->position.z);
  }
}

void PropertyPanelRenderer::renderCreatureSection() {
  if (creature_) {
    ImGui::Text("Creature: %s", creature_->name.c_str());
  }
  ImGui::Separator();

  dirty_ |= PropertyWidgets::inputSpawnTime(edit_.spawn_time);
  dirty_ |= PropertyWidgets::inputDirection(edit_.direction);
}

} // namespace MapEditor::UI::Properties
