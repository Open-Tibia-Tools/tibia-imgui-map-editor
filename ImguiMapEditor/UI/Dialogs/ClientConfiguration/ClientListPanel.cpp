#include "UI/Dialogs/ClientConfiguration/ClientListPanel.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditorInternal.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <string>
#include <vector>

namespace MapEditor {
namespace UI {

namespace {

void renderListHeaderBar(Services::ClientConfig::IClientConfigEditorModel& model,
                         const Services::ClientConfig::ClientConfigEditorStatus& st,
                         ClientListActions& actions,
                         bool& scroll_to_selected,
                         bool file_dialog_available) {
    const float frame_h = ImGui::GetFrameHeight();
    const float icon_btn_w = frame_h;
    const uint32_t sel_idx = st.selected_index;
    const auto* sel_draft = model.getDraft(sel_idx);
    const bool has_sel = (sel_idx != 0u && sel_draft != nullptr);
    const bool locked_active = st.isClientLockedActive(sel_idx);
    const bool can_delete = has_sel && !locked_active;

    if (renderIconButton(ICON_FA_PLUS "##add_client",
                         "Add new client profile",
                         true,
                         &SemanticColors::INFO,
                         icon_btn_w)) {
        model.addClient();
        scroll_to_selected = true;
        actions.added_client = true;
    }

    ImGui::SameLine();
    if (renderIconButton(ICON_FA_COPY "##dup_client",
                         has_sel ? "Duplicate selected client" : "Select a client to duplicate",
                         has_sel,
                         nullptr,
                         icon_btn_w)) {
        actions.request_duplicate = sel_idx;
    }

    ImGui::SameLine();
    if (renderIconButton(ICON_FA_FILE_IMPORT "##import_client",
                         file_dialog_available
                             ? "Import client profile (.toml)..."
                             : "File dialog service is unavailable",
                         file_dialog_available,
                         nullptr,
                         icon_btn_w)) {
        actions.request_import = true;
    }

    ImGui::SameLine();
    if (renderIconButton(ICON_FA_FILE_EXPORT "##export_client",
                         has_sel ? "Export selected client profile (.toml)..."
                                 : "Select a client to export",
                         has_sel,
                         nullptr,
                         icon_btn_w)) {
        actions.request_export = sel_idx;
    }

    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetWindowContentRegionMax().x - icon_btn_w));
    const char* del_tip = !can_delete
        ? (locked_active ? "Cannot delete the currently loaded client"
                         : "Select a client to delete")
        : "Delete selected client...";
    if (renderIconButton(ICON_FA_TRASH "##del_client",
                         del_tip,
                         can_delete,
                         &SemanticColors::DANGER,
                         icon_btn_w)) {
        actions.request_delete = sel_idx;
    }
}

void renderEmptyNoClients(Services::ClientConfig::IClientConfigEditorModel& model,
                          ClientListActions& actions,
                          bool& scroll_to_selected) {
    const float avail_y = ImGui::GetContentRegionAvail().y;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(24.0f, avail_y * 0.22f));

    const float pad = 16.0f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(120.0f, ImGui::GetContentRegionAvail().x - pad));
    ImGui::TextColored(SemanticColors::HeaderText(), ICON_FA_FOLDER_OPEN "  No clients configured");
    ImGui::Spacing();
    ImGui::TextColored(SemanticColors::MutedText(),
                       "Add a Tibia client folder to auto-detect assets and start editing maps.");
    ImGui::Spacing();
    ImGui::Spacing();

    {
        ScopedAccentButton accent(SemanticColors::INFO);
        if (ImGui::Button(ICON_FA_PLUS " Add First Client", ImVec2(-pad, ImGui::GetFrameHeight()))) {
            model.addClient();
            scroll_to_selected = true;
            actions.added_client = true;
        }
    }

    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
}

void renderProfileRowTooltip(const Services::ClientConfig::ClientConfigDraft& draft,
                             bool locked_active,
                             bool is_scanning) {
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
    if (is_scanning) {
        ImGui::TextColored(SemanticColors::InfoText(), "Scanning client folder...");
    } else {
        const ImVec4 col =
            (draft.readiness.status == Services::ClientConfig::ClientReadinessStatus::Ready)
                ? SemanticColors::SuccessText()
                : (draft.readiness.status == Services::ClientConfig::ClientReadinessStatus::MissingFiles
                       ? SemanticColors::WarningText()
                       : SemanticColors::MutedText());
        ImGui::TextColored(col, "%s", draft.readiness.summary.c_str());
    }
    if (draft.last_detection && !draft.last_detection->fatal_error.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(SemanticColors::DangerText(), "%s",
                           draft.last_detection->fatal_error.c_str());
    }
    if (locked_active) {
        ImGui::Spacing();
        ImGui::TextColored(SemanticColors::WarningText(),
                           "Currently loaded in editor (rename/delete locked)");
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

} // namespace

ClientListActions ClientListPanel::render(Services::ClientConfig::IClientConfigEditorModel& model,
                                          float panel_width,
                                          bool file_dialog_available) {
    ClientListActions actions;
    const auto st = model.status();

    ImGui::BeginChild("##client_list_pane", ImVec2(panel_width, 0.0f), ImGuiChildFlags_Borders);

    renderListHeaderBar(model, st, actions, scroll_to_selected_, file_dialog_available);
    ImGui::Separator();

    const size_t total = model.status().total_draft_count;
    if (total == 0u) {
        renderEmptyNoClients(model, actions, scroll_to_selected_);
        ImGui::EndChild();
        return actions;
    }

    const ImGuiTableFlags table_flags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_Sortable |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_BordersOuterH |
        ImGuiTableFlags_PadOuterX |
        ImGuiTableFlags_SizingStretchProp;

    const float frame_h = ImGui::GetFrameHeight();
    const float version_col_w = std::max(64.0f, ImGui::CalcTextSize("Version").x + 18.0f);
    const float type_col_w = std::max(50.0f, ImGui::CalcTextSize("Type").x + 18.0f);
    const float default_col_w = std::max(58.0f, ImGui::CalcTextSize("Default").x + 18.0f);

    const bool is_light = SemanticColors::IsLightTheme();
    const ImVec4 sel_bg = ImVec4(SemanticColors::INFO.x, SemanticColors::INFO.y,
                                 SemanticColors::INFO.z, is_light ? 0.20f : 0.26f);
    const ImVec4 sel_hov = ImVec4(SemanticColors::INFO.x, SemanticColors::INFO.y,
                                  SemanticColors::INFO.z, is_light ? 0.30f : 0.36f);
    const ImVec4 sel_act = ImVec4(SemanticColors::INFO.x, SemanticColors::INFO.y,
                                  SemanticColors::INFO.z, is_light ? 0.38f : 0.44f);

    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_Header, sel_bg);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, sel_hov);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, sel_act);

    if (ImGui::BeginTable("##client_list_table", 4, table_flags)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name",
                                ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort,
                                1.0f,
                                static_cast<ImGuiID>(Services::ClientConfig::ClientSortColumn::Name));
        ImGui::TableSetupColumn("Version",
                                ImGuiTableColumnFlags_WidthFixed,
                                version_col_w,
                                static_cast<ImGuiID>(Services::ClientConfig::ClientSortColumn::Version));
        ImGui::TableSetupColumn("Type",
                                ImGuiTableColumnFlags_WidthFixed,
                                type_col_w,
                                static_cast<ImGuiID>(Services::ClientConfig::ClientSortColumn::Type));
        ImGui::TableSetupColumn("Default",
                                ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize,
                                default_col_w,
                                static_cast<ImGuiID>(Services::ClientConfig::ClientSortColumn::Default));
        ImGui::TableHeadersRow();

        if (ImGuiTableSortSpecs* sort_specs = ImGui::TableGetSortSpecs()) {
            if (sort_specs->SpecsDirty && sort_specs->SpecsCount > 0) {
                const auto col = static_cast<Services::ClientConfig::ClientSortColumn>(
                    sort_specs->Specs[0].ColumnUserID);
                const bool asc = (sort_specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending);
                model.setSortSpec(col, asc);
                sort_specs->SpecsDirty = false;
            }
        }

        const auto cur_st = model.status();
        const std::vector<uint32_t> row_ids = model.filteredVersions();
        std::optional<uint32_t> pending_select;
        std::optional<uint32_t> pending_default_toggle;

        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(row_ids.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const uint32_t idx = row_ids[static_cast<size_t>(row)];
                const auto* draft = model.getDraft(idx);
                if (!draft) continue;

                const auto& cv = draft->client;
                const bool selected = (cur_st.selected_index == idx);
                const bool locked_active = cur_st.isClientLockedActive(idx);
                const bool is_default = (cur_st.default_index == idx);
                const bool is_scanning = cur_st.isDetectingClient(idx);
                const bool has_fatal = draft->last_detection && !draft->last_detection->fatal_error.empty();
                const bool missing_files =
                    (draft->readiness.status == Services::ClientConfig::ClientReadinessStatus::MissingFiles);

                ImGui::TableNextRow(ImGuiTableRowFlags_None, frame_h);
                ImGui::PushID(static_cast<int>(idx));

                // Col 0: Name (spanning selectable row)
                ImGui::TableSetColumnIndex(0);
                std::string label = cv.getName().empty() ? "<Unnamed>" : cv.getName();
                if (draft->is_dirty) label += " *";
                if (locked_active) label = std::string(ICON_FA_LOCK " ") + label;
                if (has_fatal) label += " " ICON_FA_CIRCLE_XMARK;
                else if (missing_files) label += " " ICON_FA_TRIANGLE_EXCLAMATION;

                const bool empty_name = cv.getName().empty();
                const bool warn_tint = !empty_name && !selected && (has_fatal || missing_files);
                if ((empty_name && !selected) || has_fatal) {
                    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::DangerText());
                } else if (warn_tint) {
                    ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::WarningText());
                }

                const std::string selectable_id =
                    std::format("{}###row_{}", Utils::escapeImGuiLabel(label), idx);
                if (ImGui::Selectable(selectable_id.c_str(), selected,
                                      ImGuiSelectableFlags_SpanAllColumns |
                                          ImGuiSelectableFlags_AllowOverlap,
                                      ImVec2(0.0f, frame_h))) {
                    pending_select = idx;
                }
                if ((empty_name && !selected) || has_fatal || warn_tint) {
                    ImGui::PopStyleColor(1);
                }
                if (selected && scroll_to_selected_) {
                    ImGui::SetScrollHereY(0.5f);
                    scroll_to_selected_ = false;
                }
                if (ImGui::IsItemHovered()) {
                    renderProfileRowTooltip(*draft, locked_active, is_scanning);
                }

                // Spacious, readable context menu
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 6.0f));
                if (ImGui::BeginPopupContextItem(std::format("row_ctx_{}", idx).c_str())) {
                    if (ImGui::MenuItem(ICON_FA_COPY "  Duplicate")) {
                        actions.request_duplicate = idx;
                    }
                    if (ImGui::MenuItem(is_default ? ICON_FA_STAR "  Unset Default"
                                                   : ICON_FA_STAR "  Set as Default")) {
                        pending_default_toggle = is_default ? 0u : idx;
                    }
                    if (ImGui::MenuItem(ICON_FA_FILE_EXPORT "  Export...")) {
                        actions.request_export = idx;
                    }
                    ImGui::Spacing();
                    ImGui::Separator();
                    ImGui::Spacing();
                    if (ImGui::MenuItem(ICON_FA_TRASH "  Delete...", nullptr, false, !locked_active)) {
                        actions.request_delete = idx;
                    }
                    if (locked_active) {
                        Utils::SetTooltipOnHover("Cannot delete the currently loaded client",
                                                 ImGuiHoveredFlags_AllowWhenDisabled);
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopStyleVar(2);

                // Col 1: Version
                ImGui::TableSetColumnIndex(1);
                ImGui::AlignTextToFramePadding();
                const std::string ver_str =
                    Services::ClientConfig::formatClientVersionNumber(cv.getVersion());
                ImGui::TextColored(cv.getVersion() == 0u ? SemanticColors::DangerText()
                                                         : SemanticColors::MutedText(),
                                   "%s", ver_str.c_str());

                // Col 2: Type
                ImGui::TableSetColumnIndex(2);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(SemanticColors::MutedText(), "%s",
                                   Services::ClientConfig::formatDataSourceShort(cv.getDataSource()));

                // Col 3: Default star toggle (horizontally centered inside row height)
                ImGui::TableSetColumnIndex(3);
                {
                    const float col_w = ImGui::GetContentRegionAvail().x;
                    if (col_w > frame_h) {
                        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                                             std::floor((col_w - frame_h) * 0.5f));
                    }
                }
                ImVec4 star_col = is_default
                    ? (is_light ? SemanticColors::WarningText() : SemanticColors::GOLD)
                    : SemanticColors::MutedText();
                if (!is_default) star_col.w = 0.45f;
                const ImVec4 hover_bg = is_light
                    ? ImVec4(0.0f, 0.0f, 0.0f, 0.08f)
                    : ImVec4(1.0f, 1.0f, 1.0f, 0.10f);
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover_bg);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, hover_bg);
                ImGui::PushStyleColor(ImGuiCol_Text, star_col);
                if (ImGui::Button(ICON_FA_STAR "##row_star", ImVec2(frame_h, frame_h))) {
                    pending_default_toggle = is_default ? 0u : idx;
                }
                ImGui::PopStyleColor(4);
                Utils::SetTooltipOnHover(is_default ? "Default client profile (click to unset)"
                                                    : "Set as default client profile");

                ImGui::PopID();
            }
        }
        ImGui::PopStyleVar(1);
        ImGui::EndTable();

        if (pending_select.has_value()) {
            model.selectClient(*pending_select);
        }
        if (pending_default_toggle.has_value()) {
            model.setDefaultClient(*pending_default_toggle);
        }
    }

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(1);
    ImGui::EndChild();
    return actions;
}

} // namespace UI
} // namespace MapEditor
