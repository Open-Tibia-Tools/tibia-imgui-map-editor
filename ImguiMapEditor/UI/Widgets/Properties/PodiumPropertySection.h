#pragma once

namespace MapEditor::Services::Map {
struct PodiumPropertyEdit;
} // namespace MapEditor::Services::Map

namespace MapEditor::UI::Properties {

bool renderPodiumControls(Services::Map::PodiumPropertyEdit &podium,
                          bool warn_otbm5_omitted);

} // namespace MapEditor::UI::Properties
