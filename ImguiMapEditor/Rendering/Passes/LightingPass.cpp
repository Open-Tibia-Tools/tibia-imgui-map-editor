#include "Rendering/Passes/LightingPass.h"

#include "Domain/LightingSettings.h"
#include "Rendering/Backend/SpriteBatch.h"
#include "Rendering/Frame/RenderState.h"
#include "Rendering/Light/LightManager.h"
#include "Rendering/Visibility/FloorIterator.h"
#include "Services/LightingPolicy.h"
#include "Services/ViewSettings.h"
#include <algorithm>
#include <cstdint>

namespace MapEditor::Rendering {

void LightingPass::prepare(SDL_GPUCopyPass *copy_pass,
                           const RenderContext &context) {
  lighting_active_this_frame_ = false;
  if (copy_pass == nullptr || context.staging_ring == nullptr ||
      !context.view_settings || !context.view_settings->map_lighting_enabled) {
    return;
  }

  if (!context.state.light_manager ||
      !context.state.light_manager->isInitialized()) {
    return;
  }

  const Domain::WorldLight server_light{
      static_cast<uint8_t>(std::clamp(
          context.view_settings->map_server_light_intensity, 0, 255)),
      static_cast<uint8_t>(
          std::clamp(context.view_settings->map_server_light_color, 0, 215)),
  };
  const Services::EffectiveAmbient effective = Services::computeEffectiveAmbient(
      context.current_floor, server_light,
      context.view_settings->map_client_ambient_percent);
  if (!effective.is_dark) {
    return;
  }

  const bool show_all_floors = context.view_settings->show_all_floors;
  const Core::FloorVisibilityMode vis_mode =
      context.view_settings->floor_visibility_mode;
  const FloorRange floor_range = FloorIterator::calculateRangeWithToggle(
      context.current_floor, show_all_floors, vis_mode);

  const int8_t show_all_flag = show_all_floors ? 1 : 0;
  const int8_t vis_mode_flag = static_cast<int8_t>(vis_mode);
  const bool ambient_changed =
      effective.intensity != context.state.last_effective_ambient_level ||
      effective.color != context.state.last_effective_ambient_color;
  const bool show_all_changed =
      context.state.last_show_all_floors != -1 &&
      show_all_flag != context.state.last_show_all_floors;
  const bool vis_mode_changed =
      show_all_floors && context.state.last_floor_visibility_mode != -1 &&
      vis_mode_flag != context.state.last_floor_visibility_mode;
  const bool floor_changed =
      context.state.last_lighting_floor != -1 &&
      context.current_floor != context.state.last_lighting_floor;

  if (ambient_changed || show_all_changed || vis_mode_changed ||
      (show_all_floors && floor_changed)) {
    context.state.light_manager->invalidateAll();
  }
  context.state.last_effective_ambient_level = effective.intensity;
  context.state.last_effective_ambient_color = effective.color;
  context.state.last_ambient_light = effective.intensity;
  context.state.last_show_all_floors = show_all_flag;
  context.state.last_floor_visibility_mode = vis_mode_flag;
  context.state.last_lighting_floor = context.current_floor;

  Domain::LightConfig config;
  config.enabled = true;
  config.ambient_level = effective.intensity;
  config.ambient_color = effective.color;

  context.state.light_manager->setConfig(show_all_floors);
  // Pass floor_range.end_z (not super_end_z) so upper hidden roofs/floors
  // never pollute lighting on the active floor.
  context.state.light_manager->prepare(
      context.map, context.viewport_width, context.viewport_height,
      context.camera.getX(), context.camera.getY(), context.camera.getZoom(),
      static_cast<int>(context.current_floor), floor_range.start_z,
      floor_range.end_z, config, copy_pass, *context.staging_ring);
  lighting_active_this_frame_ = true;
}

void LightingPass::record(SDL_GPUCommandBuffer *cmd,
                          SDL_GPURenderPass *render_pass,
                          SDL_GPUTextureFormat target_format,
                          const RenderContext &context) {
  if (!lighting_active_this_frame_ || !context.state.light_manager) {
    return;
  }
  context.state.light_manager->record(
      cmd, render_pass, target_format, context.viewport_width,
      context.viewport_height, context.camera.getX(), context.camera.getY(),
      context.camera.getZoom());
  if (context.sprite_batch != nullptr) {
    context.sprite_batch->recordDrawStats(1u, 0u);
  }
}

} // namespace MapEditor::Rendering
