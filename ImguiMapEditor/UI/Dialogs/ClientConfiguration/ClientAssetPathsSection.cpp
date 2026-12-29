#include "UI/Dialogs/ClientConfiguration/ClientAssetPathsSection.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditorInternal.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "UI/Core/Theme.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string>
#include <unordered_map>
#include <utility>

namespace MapEditor {
namespace UI {

namespace {

using Services::ClientConfig::ClientConfigTextField;

void openFileAndApplyPath(Core::IFileDialogService* file_dialog_service,
                          Core::FileDialogOwnerToken owner_token,
                          Services::ClientConfig::IClientConfigEditorModel& model,
                          uint32_t target_client_index,
                          ClientConfigTextField field,
                          const char* filter_name,
                          const char* filter_spec) {
    if (!file_dialog_service) {
        return;
    }
    Core::OpenFileDialogOptions opts;
    opts.filters = {{filter_name, filter_spec}};
    file_dialog_service->showOpenFileDialog(
        opts, std::move(owner_token),
        [&model, target_client_index, field](const Core::FileDialogResult& res) {
            if (!res.isSelected()) {
                return;
            }
            const auto st = model.status();
            if (!st.is_open || st.selected_index != target_client_index) {
                return;
            }
            const std::string formatted =
                Services::ClientConfig::formatNativePath(res.firstPath());
            model.setTextField(field, formatted, true);
        });
}

struct AssetPathRowSpec {
    const char* label = "";
    const char* input_id = "";
    const char* hint = "";
    const char* browse_id = "";
    const char* reset_id = "";
    const char* prop_key = "";
    std::string* text = nullptr;
    bool found = false;
    bool optional_field = false;
    std::string resolved_path;
    Services::AssetSourceOrigin origin = Services::AssetSourceOrigin::None;
    bool can_reset = false;
    const char* reset_tooltip = nullptr;
    const char* role_desc = nullptr;
    const char* missing_hint = nullptr;
    bool disabled = false;
    const char* disabled_reason = nullptr;
};

template <typename OnEdit, typename OnCommit, typename OnBrowse, typename OnReset>
void renderAssetPathRow(const AssetPathRowSpec& s,
                        const std::unordered_map<std::string, Domain::PropertyVisualState>& states,
                        OnEdit&& on_edit,
                        OnCommit&& on_commit,
                        OnBrowse&& on_browse,
                        OnReset&& on_reset) {
    const float label_w = labelColumnWidth();
    const float frame_h = ImGui::GetFrameHeight();
    const float spacing_x = ImGui::GetStyle().ItemSpacing.x;
    const float status_slot_w = std::max(ImGui::CalcTextSize(ICON_FA_CHECK).x,
                                         ImGui::CalcTextSize(ICON_FA_XMARK).x) + 2.0f;
    const float icon_btn_w = frame_h;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(s.label);
    ImGui::SameLine(label_w);

    float right_controls_w = (spacing_x + status_slot_w) + (spacing_x + icon_btn_w);
    if (!s.disabled && s.can_reset) right_controls_w += (spacing_x + icon_btn_w);

    const float input_w = std::max(80.0f, ImGui::GetContentRegionAvail().x - right_controls_w);
    ImGui::SetNextItemWidth(input_w);
    ImGui::BeginDisabled(s.disabled);
    {
        ScopedPropertyColor sc(s.prop_key, s.disabled ? nullptr : &states);
        if (s.text && ImGui::InputTextWithHint(s.input_id, s.hint ? s.hint : "", s.text)) on_edit();
        if (ImGui::IsItemDeactivatedAfterEdit()) on_commit();
    }
    ImGui::EndDisabled();
    renderPathTooltip(s.role_desc, s.resolved_path, s.origin, s.disabled, s.disabled_reason);

    ImGui::SameLine();
    const float status_x = ImGui::GetCursorPosX();
    if (!s.disabled) renderFileStatusIcon(s.found, s.optional_field, s.resolved_path, s.missing_hint);
    else { ImGui::AlignTextToFramePadding(); ImGui::TextColored(SemanticColors::MutedText(), "-"); }

    float next_x = status_x + status_slot_w + spacing_x;
    if (!s.disabled && s.can_reset) {
        ImGui::SameLine(next_x);
        if (renderIconButton(s.reset_id,
                             s.reset_tooltip ? s.reset_tooltip : "Reset override to default",
                             true, nullptr, icon_btn_w)) {
            on_reset();
        }
        next_x += icon_btn_w + spacing_x;
    }
    ImGui::SameLine(next_x);
    if (renderIconButton(s.browse_id,
                         (s.disabled && s.disabled_reason) ? s.disabled_reason : "Browse...",
                         !s.disabled, nullptr, icon_btn_w)) {
        on_browse();
    }
}

} // namespace

void ClientAssetPathsSection::render(
    Services::ClientConfig::IClientConfigEditorModel& model,
    const Services::ClientConfig::ClientConfigDraft& draft) {
    const uint32_t target_client_index = draft.client.getIndex();
    if (last_selected_client_index_ != target_client_index) {
        file_dialog_owner_.cancelPending();
        last_selected_client_index_ = target_client_index;
    }
    if (!ImGui::CollapsingHeader("Files & Paths", ImGuiTreeNodeFlags_DefaultOpen)) return;

    ImGui::Indent(6.0f);
    renderClientFolderRow(model, draft, target_client_index);
    renderCoreAssetRows(model, draft, target_client_index);
    renderItemsAndDataRows(model, draft, target_client_index);
    ImGui::Unindent(6.0f);
}

void ClientAssetPathsSection::renderClientFolderRow(
    Services::ClientConfig::IClientConfigEditorModel& model,
    const Services::ClientConfig::ClientConfigDraft& draft,
    uint32_t target_client_index) {
    const auto& cv = draft.client;
    const auto& r = draft.readiness;
    const auto& form = model.formState();
    const auto& states = draft.property_states;
    auto noReset = []() {};

    syncScratch(scratch_.client_path, form.client_path);
    renderAssetPathRow(
        AssetPathRowSpec{
            "Client Folder:", "##client_folder", "Browse or enter folder containing client files...",
            ICON_FA_FOLDER_OPEN "##browse_folder", "", "clientPath", &scratch_.client_path,
            r.has_client_folder, false, Services::ClientConfig::formatNativePath(cv.getClientPath()),
            r.has_client_folder ? Services::AssetSourceOrigin::ClientFolder : Services::AssetSourceOrigin::None,
            false, nullptr,
            "Folder containing Tibia.dat/Tibia.spr or assets/catalog-content.json",
            "Client folder path is empty or does not exist."},
        states,
        [&]() { model.setTextField(ClientConfigTextField::ClientPath, scratch_.client_path, false); },
        [&]() { model.setTextField(ClientConfigTextField::ClientPath, scratch_.client_path, true); },
        [&]() {
            if (!file_dialog_service_) {
                return;
            }
            Core::OpenFolderDialogOptions opts;
            if (!cv.getClientPath().empty()) {
                opts.default_directory = cv.getClientPath();
            }
            file_dialog_service_->showOpenFolderDialog(
                opts, file_dialog_owner_.token(),
                [&model, target_client_index](const Core::FileDialogResult& res) {
                    if (!res.isSelected()) {
                        return;
                    }
                    const auto st = model.status();
                    if (!st.is_open || st.selected_index != target_client_index) {
                        return;
                    }
                    model.applyClientFolderAndDetect(res.firstPath());
                });
        },
        noReset);

    if (cv.getVersion() == 0u && cv.getClientPath().empty()) {
        ImGui::SetCursorPosX(labelColumnWidth());
        ImGui::TextColored(SemanticColors::MutedText(),
                           ICON_FA_WAND_MAGIC_SPARKLES
                           " Browse a Client Folder to auto-detect version, files, and flags.");
    }
}

void ClientAssetPathsSection::renderCoreAssetRows(
    Services::ClientConfig::IClientConfigEditorModel& model,
    const Services::ClientConfig::ClientConfigDraft& draft,
    uint32_t target_client_index) {
    const auto& cv = draft.client;
    const auto& r = draft.readiness;
    const auto& form = model.formState();
    const auto& states = draft.property_states;
    const bool is_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);
    auto noReset = []() {};

    // Metadata File
    syncScratch(scratch_.metadata_file, form.metadata_file);
    renderAssetPathRow(
        AssetPathRowSpec{
            "Metadata File:", "##metadata_file", is_proto ? "assets/appearances-*.dat" : "Tibia.dat",
            ICON_FA_FOLDER_OPEN "##browse_meta", "", "metadataFile", &scratch_.metadata_file,
            r.has_metadata, false, r.resolved_metadata_path, r.metadata_origin, false, nullptr,
            is_proto ? "Appearances DAT or assets/catalog-content.json"
                     : "Full resolved path to Tibia.dat (stored relative when inside Client Folder)",
            is_proto ? "Appearances file not found." : "Metadata (.dat) file not found."},
        states,
        [&]() { model.setTextField(ClientConfigTextField::MetadataFile, scratch_.metadata_file, false); },
        [&]() { model.setTextField(ClientConfigTextField::MetadataFile, scratch_.metadata_file, true); },
        [&]() {
            openFileAndApplyPath(file_dialog_service_, file_dialog_owner_.token(), model,
                                 target_client_index, ClientConfigTextField::MetadataFile,
                                 "Metadata / Catalog", "dat;json");
        },
        noReset);

    // Sprites File
    syncScratch(scratch_.sprites_file, form.sprites_file);
    renderAssetPathRow(
        AssetPathRowSpec{
            "Sprites File:", "##sprites_file", is_proto ? "assets/catalog-content.json" : "Tibia.spr",
            ICON_FA_FOLDER_OPEN "##browse_spr", "", "spritesFile", &scratch_.sprites_file,
            r.has_sprites, false, r.resolved_sprites_path, r.sprites_origin, false, nullptr,
            is_proto ? "Path to catalog-content.json (e.g. assets/catalog-content.json)"
                     : "Full resolved path to Tibia.spr (stored relative when inside Client Folder)",
            is_proto ? "catalog-content.json not found." : "Sprites (.spr) file not found."},
        states,
        [&]() { model.setTextField(ClientConfigTextField::SpritesFile, scratch_.sprites_file, false); },
        [&]() { model.setTextField(ClientConfigTextField::SpritesFile, scratch_.sprites_file, true); },
        [&]() {
            openFileAndApplyPath(file_dialog_service_, file_dialog_owner_.token(), model,
                                 target_client_index, ClientConfigTextField::SpritesFile,
                                 "Sprites / Catalog", "spr;json");
        },
        noReset);
}

void ClientAssetPathsSection::renderItemsAndDataRows(
    Services::ClientConfig::IClientConfigEditorModel& model,
    const Services::ClientConfig::ClientConfigDraft& draft,
    uint32_t target_client_index) {
    const auto& cv = draft.client;
    const auto& r = draft.readiness;
    const auto& form = model.formState();
    const auto& states = draft.property_states;
    const bool is_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);
    const bool no_items_db = (cv.getDataSource() == Domain::ItemDataSource::DAT || is_proto);
    auto noReset = []() {};

    // Items Database (OTB / SRV) - NEVER clears Client Folder
    const bool items_db_override = (r.items_db_origin == Services::AssetSourceOrigin::UserOverride);
    syncScratch(scratch_.items_db, form.items_db);
    renderAssetPathRow(
        AssetPathRowSpec{
            "Items Database:", "##items_db", r.items_db_hint.c_str(),
            ICON_FA_FOLDER_OPEN "##browse_items_db", ICON_FA_XMARK "##reset_items_db", "itemsDb",
            &scratch_.items_db, r.has_items_db, false, r.resolved_items_db_path, r.items_db_origin,
            items_db_override, "Reset override back to Auto / Bundled",
            "Full resolved path to items.otb or items.srv (clear or click X to restore Auto / Bundled)",
            "items.otb / items.srv was not found in client folder or bundled data.",
            no_items_db, "Items Database is not used for DAT or Protobuf sources"},
        states,
        [&]() { model.setTextField(ClientConfigTextField::ItemsDbPath, scratch_.items_db, false); },
        [&]() { model.setTextField(ClientConfigTextField::ItemsDbPath, scratch_.items_db, true); },
        [&]() {
            openFileAndApplyPath(file_dialog_service_, file_dialog_owner_.token(), model,
                                 target_client_index, ClientConfigTextField::ItemsDbPath,
                                 "Items Database (OTB / SRV)", "otb;srv");
        },
        [&]() { model.setTextField(ClientConfigTextField::ItemsDbPath, "", true); });

    // Items XML - Bundled from Data Directory unless explicitly overridden by user
    const bool items_xml_override = (r.items_xml_origin == Services::AssetSourceOrigin::UserOverride);
    syncScratch(scratch_.items_xml, form.items_xml);
    renderAssetPathRow(
        AssetPathRowSpec{
            "Items XML:", "##items_xml", r.items_xml_hint.c_str(),
            ICON_FA_FOLDER_OPEN "##browse_items_xml", ICON_FA_XMARK "##reset_items_xml", "itemsXml",
            &scratch_.items_xml, r.has_items_xml, true, r.resolved_items_xml_path, r.items_xml_origin,
            items_xml_override, "Revert to bundled items.xml from Data Directory",
            "Always resolved from Data Directory (Bundled) unless you explicitly edit or browse an override",
            "Optional: bundled items.xml not found in Data Directory."},
        states,
        [&]() { model.setTextField(ClientConfigTextField::ItemsXmlPath, scratch_.items_xml, false); },
        [&]() { model.setTextField(ClientConfigTextField::ItemsXmlPath, scratch_.items_xml, true); },
        [&]() {
            openFileAndApplyPath(file_dialog_service_, file_dialog_owner_.token(), model,
                                 target_client_index, ClientConfigTextField::ItemsXmlPath,
                                 "Items XML", "xml");
        },
        [&]() { model.setTextField(ClientConfigTextField::ItemsXmlPath, "", true); });

    // Data Directory
    syncScratch(scratch_.data_dir, form.data_dir);
    renderAssetPathRow(
        AssetPathRowSpec{
            "Data Directory:", "##data_dir", "e.g. 1098, 860, 1330",
            ICON_FA_FOLDER_OPEN "##browse_data_dir", "", "dataDir", &scratch_.data_dir,
            r.has_data_dir, true, r.resolved_data_dir_path, r.data_dir_origin, false, nullptr,
            "Full resolved path to bundled version data folder (stored portably when inside data/) or custom folder",
            "Version data directory not found (materials/brushes may fall back to defaults)."},
        states,
        [&]() { model.setTextField(ClientConfigTextField::DataDirectory, scratch_.data_dir, false); },
        [&]() { model.setTextField(ClientConfigTextField::DataDirectory, scratch_.data_dir, true); },
        [&]() {
            if (!file_dialog_service_) {
                return;
            }
            file_dialog_service_->showOpenFolderDialog(
                {}, file_dialog_owner_.token(),
                [&model, target_client_index](const Core::FileDialogResult& res) {
                    if (!res.isSelected()) {
                        return;
                    }
                    const auto st = model.status();
                    if (!st.is_open || st.selected_index != target_client_index) {
                        return;
                    }
                    const std::string formatted =
                        Services::ClientConfig::formatNativePath(res.firstPath());
                    model.setTextField(ClientConfigTextField::DataDirectory, formatted, true);
                });
        },
        noReset);
}

} // namespace UI
} // namespace MapEditor
