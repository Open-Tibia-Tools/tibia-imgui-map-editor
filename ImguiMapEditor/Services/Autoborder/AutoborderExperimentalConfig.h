#pragma once

#include <cstdint>

namespace MapEditor::Services::Autoborder {

enum class ZOrderOverrideMode : uint8_t {
  StrictRmeParity = 0,
  ForceActiveBrushOnTop = 1,
  ForceActiveBrushUnderneath = 2,
};

enum class BorderArtEdgeStyle : uint8_t {
  SharpJagged = 0,
  Clean45 = 1,
};

enum class BorderArtStampPattern : uint8_t {
  MicroPatch = 0,
  BranchingVein = 1,
};

struct AutoborderExperimentalConfig {
  ZOrderOverrideMode z_order_mode = ZOrderOverrideMode::StrictRmeParity;
  bool enable_edge_feathering = false;
  float edge_feathering_strength = 0.55f;
  int edge_feathering_scale = 2;
  bool edge_feathering_auto_reroll = true;
  bool enable_border_art = false;
  BorderArtEdgeStyle border_art_edge_style = BorderArtEdgeStyle::SharpJagged;
  BorderArtStampPattern border_art_stamp_pattern =
      BorderArtStampPattern::MicroPatch;
  bool border_art_allow_ground_core = true;
  bool border_art_auto_reroll = true;
  bool border_art_no_stacked_diagonals = false;
  bool border_art_invert_inner_outer = false;

  void setEdgeFeatheringEnabled(bool enabled) noexcept {
    enable_edge_feathering = enabled;
    if (enabled) {
      enable_border_art = false;
    }
  }

  void setBorderArtEnabled(bool enabled) noexcept {
    enable_border_art = enabled;
    if (enabled) {
      enable_edge_feathering = false;
    }
  }

  void resetToStrictRmeParity() noexcept {
    *this = AutoborderExperimentalConfig{};
  }

  [[nodiscard]] bool hasAnyEnabled() const noexcept {
    return z_order_mode != ZOrderOverrideMode::StrictRmeParity ||
           enable_edge_feathering || enable_border_art;
  }
};

} // namespace MapEditor::Services::Autoborder
