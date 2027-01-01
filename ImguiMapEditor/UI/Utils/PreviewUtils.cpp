#include "PreviewUtils.h"
#include "Domain/CreatureType.h"
#include "Rendering/Animation/CreatureAnimation.h"
#include "Rendering/Animation/ItemAnimation.h"
#include "Rendering/Core/Texture.h"
#include "Rendering/Sprites/SpriteManager.h"
#include "Services/ClientDataService.h"
#include <algorithm>
#include <imgui.h>

namespace MapEditor::UI::Utils {

FittedRect FitSpriteInSlot(ImVec2 slot_min, ImVec2 slot_max, float tex_w,
                           float tex_h) noexcept {
  const float avail_w = std::max(1.0f, slot_max.x - slot_min.x);
  const float avail_h = std::max(1.0f, slot_max.y - slot_min.y);
  const float safe_tw = std::max(1.0f, tex_w);
  const float safe_th = std::max(1.0f, tex_h);
  const float scale = std::min(avail_w / safe_tw, avail_h / safe_th);
  const float draw_w = safe_tw * scale;
  const float draw_h = safe_th * scale;
  const float ox = slot_min.x + (avail_w - draw_w) * 0.5f;
  const float oy = slot_min.y + (avail_h - draw_h) * 0.5f;
  return FittedRect{ox, oy, ox + draw_w, oy + draw_h};
}

Rendering::Texture *GetItemPreview(
    Services::SpriteManager &spriteManager, const Domain::ItemType *itemType,
    std::optional<uint16_t> subtype, int frame,
    std::optional<Domain::FluidMapping> fluid_mapping) {
  if (!itemType) {
    return nullptr;
  }
  return spriteManager.getUiSpriteFactory().getItemTexture(
      itemType, subtype, frame, fluid_mapping);
}

CreaturePreviewResult
GetCreaturePreview(const Services::ClientDataService &clientData,
                   Services::SpriteManager &spriteManager,
                   std::string_view name, CreaturePreviewOptions options) {
  if (name.empty()) {
    return {};
  }
  Domain::Outfit resolved{};
  switch (options.kind) {
  case CreaturePreviewKind::Monster:
    resolved = clientData.resolveCreatureDisplayOutfit(Domain::Outfit{}, name, false);
    break;
  case CreaturePreviewKind::Npc:
    resolved = clientData.resolveCreatureDisplayOutfit(Domain::Outfit{}, name, true);
    break;
  case CreaturePreviewKind::Any: {
    const Domain::CreatureType *ct = clientData.findCreatureTypeAnyKind(name);
    const Domain::Outfit base = ct ? ct->outfit : Domain::Outfit{};
    const bool is_npc = ct ? ct->is_npc : false;
    resolved = clientData.resolveCreatureDisplayOutfit(base, name, is_npc);
    break;
  }
  }
  if (!Domain::hasAppearance(resolved)) {
    return {};
  }
  options.outfit_already_resolved = true;
  return GetCreaturePreview(clientData, spriteManager, resolved, options);
}

CreaturePreviewResult
GetCreaturePreview(const Services::ClientDataService &clientData,
                   Services::SpriteManager &spriteManager,
                   const Domain::Outfit &outfit,
                   CreaturePreviewOptions options) {
  CreaturePreviewResult result;
  auto &factory = spriteManager.getUiSpriteFactory();

  const Domain::Outfit effective =
      options.outfit_already_resolved
          ? outfit
          : clientData.resolveCreatureDisplayOutfit(outfit, {}, false);
  if (!Domain::hasAppearance(effective)) {
    return result;
  }

  // Item disguise (lookType == 0 && lookItem > 0)
  if (effective.lookType == 0) {
    if (effective.lookItem > 0) {
      const auto *item_type =
          clientData.getItemTypeByServerId(static_cast<uint16_t>(effective.lookItem));
      if (!item_type) {
        item_type = clientData.getItemTypeByClientId(
            static_cast<uint16_t>(effective.lookItem));
      }
      if (item_type) {
        const int frame =
            (options.animate && item_type->frames > 1)
                ? Rendering::ItemAnimation::getPhase(*item_type,
                                                     options.elapsed_ms, 0, 0, 0)
                : 0;
        if (auto *tex = factory.getItemTexture(item_type, std::nullopt, frame)) {
          result.texture = tex;
          result.width = static_cast<float>(tex->getWidth());
          result.height = static_cast<float>(tex->getHeight());
          result.size = std::max(result.width, result.height);
        }
      }
    }
    return result;
  }

  const IO::DatItemFragment *outfit_data =
      clientData.getOutfitData(static_cast<uint16_t>(effective.lookType));
  if (!outfit_data) {
    return result;
  }

  const auto body_res = Rendering::CreatureAnimation::resolveStandingFrame(
      *outfit_data, options.animate, options.elapsed_ms);
  const IO::DatItemFragment *mount_data =
      (effective.lookMount > 0)
          ? clientData.getOutfitData(static_cast<uint16_t>(effective.lookMount))
          : nullptr;
  Rendering::ResolvedCreatureFrame mount_res;
  if (mount_data) {
    mount_res = Rendering::CreatureAnimation::resolveStandingFrame(
        *mount_data, options.animate, options.elapsed_ms);
  }

  if (auto *tex = factory.getOutfitTexture(
          outfit_data, effective, 2, body_res.frame, body_res.use_walking_group,
          mount_data, mount_res.frame, mount_res.use_walking_group)) {
    result.texture = tex;
    result.width = static_cast<float>(tex->getWidth());
    result.height = static_cast<float>(tex->getHeight());
    result.size = std::max(result.width, result.height);
  }
  return result;
}

} // namespace MapEditor::UI::Utils
