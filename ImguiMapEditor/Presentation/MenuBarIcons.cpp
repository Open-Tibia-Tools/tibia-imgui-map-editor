#include "Presentation/MenuBarIcons.h"

#include <array>
#include <string_view>

#include "ext/fontawesome6/IconsFontAwesome6.h"

namespace MapEditor::Presentation {
namespace {

struct IconEntry {
    std::string_view name;
    std::string_view glyph;
};

constexpr auto kIconTable = std::to_array<IconEntry>({
    {"anchor", ICON_FA_ANCHOR},
    {"arrow-down", ICON_FA_ARROW_DOWN},
    {"arrow-left", ICON_FA_ARROW_LEFT},
    {"arrow-pointer", ICON_FA_ARROW_POINTER},
    {"arrows-rotate", ICON_FA_ARROWS_ROTATE},
    {"ban", ICON_FA_BAN},
    {"bars", ICON_FA_BARS},
    {"bolt", ICON_FA_BOLT},
    {"border-all", ICON_FA_BORDER_ALL},
    {"border-none", ICON_FA_BORDER_NONE},
    {"box", ICON_FA_BOX},
    {"boxes-stacked", ICON_FA_BOXES_STACKED},
    {"broom", ICON_FA_BROOM},
    {"bullseye", ICON_FA_BULLSEYE},
    {"camera", ICON_FA_CAMERA},
    {"chart-bar", ICON_FA_CHART_BAR},
    {"circle-info", ICON_FA_CIRCLE_INFO},
    {"circle-pause", ICON_FA_CIRCLE_PAUSE},
    {"city", ICON_FA_CITY},
    {"clock", ICON_FA_CLOCK},
    {"clock-rotate-left", ICON_FA_CLOCK_ROTATE_LEFT},
    {"cloud", ICON_FA_CLOUD},
    {"comment-dots", ICON_FA_COMMENT_DOTS},
    {"copy", ICON_FA_COPY},
    {"crosshairs", ICON_FA_CROSSHAIRS},
    {"desktop", ICON_FA_DESKTOP},
    {"dragon", ICON_FA_DRAGON},
    {"eraser", ICON_FA_ERASER},
    {"expand", ICON_FA_EXPAND},
    {"eye", ICON_FA_EYE},
    {"file", ICON_FA_FILE},
    {"file-export", ICON_FA_FILE_EXPORT},
    {"file-import", ICON_FA_FILE_IMPORT},
    {"file-zipper", ICON_FA_FILE_ZIPPER},
    {"film", ICON_FA_FILM},
    {"fingerprint", ICON_FA_FINGERPRINT},
    {"fire", ICON_FA_FIRE},
    {"flag", ICON_FA_FLAG},
    {"floppy-disk", ICON_FA_FLOPPY_DISK},
    {"folder-closed", ICON_FA_FOLDER_CLOSED},
    {"folder-open", ICON_FA_FOLDER_OPEN},
    {"folder-tree", ICON_FA_FOLDER_TREE},
    {"gamepad", ICON_FA_GAMEPAD},
    {"gear", ICON_FA_GEAR},
    {"ghost", ICON_FA_GHOST},
    {"globe", ICON_FA_GLOBE},
    {"hand-pointer", ICON_FA_HAND_POINTER},
    {"highlighter", ICON_FA_HIGHLIGHTER},
    {"house", ICON_FA_HOUSE},
    {"house-crack", ICON_FA_HOUSE_CRACK},
    {"layer-group", ICON_FA_LAYER_GROUP},
    {"lightbulb", ICON_FA_LIGHTBULB},
    {"link", ICON_FA_LINK},
    {"list", ICON_FA_LIST},
    {"location-dot", ICON_FA_LOCATION_DOT},
    {"lock", ICON_FA_LOCK},
    {"magnifying-glass", ICON_FA_MAGNIFYING_GLASS},
    {"magnifying-glass-minus", ICON_FA_MAGNIFYING_GLASS_MINUS},
    {"magnifying-glass-plus", ICON_FA_MAGNIFYING_GLASS_PLUS},
    {"map", ICON_FA_MAP},
    {"paintbrush", ICON_FA_PAINTBRUSH},
    {"palette", ICON_FA_PALETTE},
    {"paste", ICON_FA_PASTE},
    {"pen-to-square", ICON_FA_PEN_TO_SQUARE},
    {"plus", ICON_FA_PLUS},
    {"power-off", ICON_FA_POWER_OFF},
    {"puzzle-piece", ICON_FA_PUZZLE_PIECE},
    {"right-left", ICON_FA_RIGHT_LEFT},
    {"rotate-left", ICON_FA_ROTATE_LEFT},
    {"rotate-right", ICON_FA_ROTATE_RIGHT},
    {"route", ICON_FA_ROUTE},
    {"scissors", ICON_FA_SCISSORS},
    {"server", ICON_FA_SERVER},
    {"shuffle", ICON_FA_SHUFFLE},
    {"sliders", ICON_FA_SLIDERS},
    {"square", ICON_FA_SQUARE},
    {"square-minus", ICON_FA_SQUARE_MINUS},
    {"star", ICON_FA_STAR},
    {"sun", ICON_FA_SUN},
    {"table", ICON_FA_TABLE},
    {"tag", ICON_FA_TAG},
    {"trash", ICON_FA_TRASH},
    {"trash-can", ICON_FA_TRASH_CAN},
    {"triangle-exclamation", ICON_FA_TRIANGLE_EXCLAMATION},
    {"up-right-and-down-left-from-center", ICON_FA_UP_RIGHT_AND_DOWN_LEFT_FROM_CENTER},
    {"vector-square", ICON_FA_VECTOR_SQUARE},
    {"wand-magic", ICON_FA_WAND_MAGIC},
    {"wand-magic-sparkles", ICON_FA_WAND_MAGIC_SPARKLES},
    {"window-maximize", ICON_FA_WINDOW_MAXIMIZE},
    {"wrench", ICON_FA_WRENCH},
    {"xmark", ICON_FA_XMARK},
});

} // namespace

std::string_view resolveMenuBarIcon(std::string_view icon_name) noexcept {
    if (icon_name.empty()) {
        return {};
    }
    for (const auto& entry : kIconTable) {
        if (entry.name == icon_name) {
            return entry.glyph;
        }
    }
    return {};
}

} // namespace MapEditor::Presentation
