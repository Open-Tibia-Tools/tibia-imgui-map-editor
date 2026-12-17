#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditor.h"
#include "UI/Core/Theme.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/ClientVersionRegistry.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <imgui.h>
#include <nfd.hpp>
#include <sstream>
#include <vector>

#include "ClientPropertyEditorInternal.h"

namespace MapEditor {
namespace UI {


void ClientPropertyEditor::render() {
    if (active_version_ == 0 || !registry_ || !controller_) return;
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;

    renderIdentitySection();
    if (cv->getVersion() > 0) {
        renderFilesSection();
        renderCompatibilitySection();
        renderSignaturesSection();
        renderFeaturesSection();
    }
}

void ClientPropertyEditor::renderStatusBar() {
    if (!registry_ || !controller_) return;
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::SetCursorPosX(12);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 3);

    bool dirty = cv->isDirty();
    ImU32 dot = dirty ? IM_COL32(231, 209, 46, 255) : IM_COL32(110, 209, 110, 255);
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + 7), 5, dot);

    ImGui::SetCursorPosX(24);
    ImGui::TextColored(kTextMuted, "Status: ");
    ImGui::SameLine(0, 0);
    ImVec4 col = dirty ? ImVec4(0.9f, 0.7f, 0.2f, 1.0f) : kGreenStatus;
    ImGui::TextColored(col, "%s", cv->getName().c_str());
    ImGui::SameLine(0, 0);
    ImGui::TextColored(kTextMuted, "  |  ");
    ImGui::SameLine(0, 0);
    ImGui::TextColored(col, "%s", dirty ? "Modified" : "Saved");
}

void ClientPropertyEditor::renderIdentitySection() {
    if (!ImGui::TreeNodeEx("Identity", ImGuiTreeNodeFlags_DefaultOpen)) return;

    auto* cv = registry_->getVersion(active_version_);
    if (!cv) { ImGui::TreePop(); return; }
    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    ImGui::TextUnformatted("Item Data Source:");
    ImGui::SameLine(labelColumn());

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 4));

    auto dataSrcButton = [&](const char* name, int idx, Domain::ItemDataSource ds) {
        bool active = (*eb.dataSourceIdx == idx);
        if (active) { ImGui::PushStyleColor(ImGuiCol_Button, kBlueAccent); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kBlueHover); }
        if (ImGui::Button(name, ImVec2(50, 0))) {
            *eb.dataSourceIdx = idx;
            if (cv) {
                cv->setDataSource(ds);
                cv->markDirty();
                controller_->setPropertyState(active_version_, "dataSource", Domain::PropertyVisualState::Pending);
            }
        }
        if (active) ImGui::PopStyleColor(2);
    };

    dataSrcButton("OTB", 0, Domain::ItemDataSource::OTB); ImGui::SameLine();
    dataSrcButton("SRV", 1, Domain::ItemDataSource::SRV); ImGui::SameLine();
    dataSrcButton("DAT", 2, Domain::ItemDataSource::DAT); ImGui::SameLine();
    dataSrcButton("PROTO", 3, Domain::ItemDataSource::Protobuf);
    ImGui::PopStyleVar();

    ImGui::TextUnformatted("Client Version:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(140);
    // Show templates from clients.json (read-only reference)
    const auto& templates = registry_->getTemplates();
    std::vector<std::string> ver_labels;
    for (const auto& tpl : templates) {
        ver_labels.push_back(std::format("{} ({})", tpl.name, tpl.version));
    }
    int ver_sel = -1;
    for (size_t i = 0; i < templates.size(); ++i)
        if (static_cast<int>(templates[i].version) == *eb.versionInt) { ver_sel = static_cast<int>(i); break; }
    static bool open_custom_popup = false;
    bool version_empty = (cv->getVersion() == 0);
    if (version_empty) {
        float pulse = (std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f) + 1.0f) * 0.5f;
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.6f, 0.5f, 0.0f, 0.3f + pulse * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.6f, 0.5f, 0.0f, 0.5f + pulse * 0.5f));
    }
    if (ImGui::BeginCombo("##versioncombo", ver_sel >= 0 ? ver_labels[ver_sel].c_str() : version_empty ? "Select version..." : "")) {
        for (size_t i = 0; i < templates.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(ver_labels[i].c_str(), ver_sel == static_cast<int>(i))) {
                const auto& tpl = templates[i];
                *eb.versionInt = static_cast<int>(tpl.version);
                *eb.dataSourceIdx = static_cast<int>(tpl.data_source);
                if (cv) {
                    cv->setVersion(tpl.version);
                    cv->setDataSource(tpl.data_source);
                    cv->setOtbVersion(tpl.otb_id);
                    *eb.otbId = static_cast<int>(tpl.otb_id);
                    cv->setOtbMajor(tpl.otb_major);
                    *eb.otbMajor = static_cast<int>(tpl.otb_major);
                    cv->setMapVersionsSupported(tpl.otbm_versions);
                    std::string otbm_str;
                    for (size_t j = 0; j < tpl.otbm_versions.size(); ++j) {
                        if (j > 0) otbm_str += ", ";
                        otbm_str += std::to_string(tpl.otbm_versions[j]);
                    }
                    std::strncpy(eb.otbmVersions, otbm_str.c_str(), eb.otbmVersionsSize - 1);
                    eb.otbmVersions[eb.otbmVersionsSize - 1] = '\0';
                    cv->setDatSignature(tpl.dat_signature);
                    std::snprintf(eb.datSig, eb.datSigSize, "%08X", tpl.dat_signature);
                    cv->setSprSignature(tpl.spr_signature);
                    std::snprintf(eb.sprSig, eb.sprSigSize, "%08X", tpl.spr_signature);
                    cv->setTransparent(tpl.transparency);
                    cv->setExtended(tpl.extended);
                    cv->setFrameDurations(tpl.frame_durations);
                    cv->setFrameGroups(tpl.frame_groups);
                    *eb.transparent = tpl.transparency;
                    *eb.extended = tpl.extended;
                    *eb.frameDurations = tpl.frame_durations;
                    *eb.frameGroups = tpl.frame_groups;
                    if (tpl.data_source == Domain::ItemDataSource::Protobuf) {
                        cv->setDatFormat(Domain::DatFormat::Format1057);
                        if (eb.metadata[0] == '\0') {
                            std::strncpy(eb.metadata, "assets/catalog-content.json", eb.metadataSize - 1);
                            eb.metadata[eb.metadataSize - 1] = '\0';
                            cv->setMetadataFile(eb.metadata);
                        }
                        if (eb.sprites[0] == '\0') {
                            std::strncpy(eb.sprites, "assets/catalog-content.json", eb.spritesSize - 1);
                            eb.sprites[eb.spritesSize - 1] = '\0';
                            cv->setSpritesFile(eb.sprites);
                        }
                        eb.itemsDb[0] = '\0';
                        cv->setCustomItemsDbPath({});
                    }
                    std::string dd_src = tpl.data_directory.empty()
                        ? std::to_string(tpl.version)
                        : tpl.data_directory;
                    cv->setDataDirectory(dd_src);
                    std::strncpy(eb.dataDir, cv->getDataDirectory().c_str(), eb.dataDirSize - 1);
                    eb.dataDir[eb.dataDirSize - 1] = '\0';
                    cv->markDirty();
                }
            }
            if (ver_sel == static_cast<int>(i)) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable("<custom>"))
            open_custom_popup = true;
        ImGui::EndCombo();
    }
    if (version_empty) ImGui::PopStyleColor(2);
    ImGui::PopItemWidth();

    if (open_custom_popup) {
        open_custom_popup = false;
        ImGui::OpenPopup("Custom Version");
    }

    // Custom version modal
    ImGui::SetNextWindowSize(ImVec2(300, 0), ImGuiCond_Always);
    if (ImGui::BeginPopupModal("Custom Version", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        static char new_name_buf[64] = {};
        static char new_ver_buf[16] = {};
        ImGui::TextUnformatted("Name:");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##customname", new_name_buf, sizeof(new_name_buf));
        ImGui::TextUnformatted("Version:");
        ImGui::SetNextItemWidth(-1);
        ImGui::InputText("##customver", new_ver_buf, sizeof(new_ver_buf),
                         ImGuiInputTextFlags_CharsDecimal);
        ImGui::Spacing();
        if (ImGui::Button("OK", ImVec2(100, 0))) {
            int v = std::atoi(new_ver_buf);
            if (v > 0 && new_name_buf[0]) {
                controller_->addClient();
                auto eb = controller_->getEditableBuffers();
                std::strncpy(eb.name, new_name_buf, eb.nameSize - 1);
                eb.name[eb.nameSize - 1] = '\0';
                *eb.versionInt = v;
                if (auto* cv = controller_->registry()->getVersion(controller_->activeVersion())) {
                    controller_->syncToClient(*cv);
                }
                new_name_buf[0] = '\0';
                new_ver_buf[0] = '\0';
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            new_name_buf[0] = '\0';
            new_ver_buf[0] = '\0';
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine();
    ImGui::TextUnformatted("Parser:");
    ImGui::SameLine();
    ImGui::TextColored(
        kGreenStatus, "%s",
        getParserName(static_cast<uint32_t>(*eb.versionInt),
                      static_cast<Domain::ItemDataSource>(std::clamp(
                          *eb.dataSourceIdx, 0,
                          static_cast<int>(Domain::ItemDataSource::Protobuf)))));

    renderTextField("Name:", "##name", "name", eb.name, eb.nameSize, states, nullptr,
                    [&]() { cv->setName(eb.name); cv->markDirty(); controller_->setPropertyState(active_version_, "name", Domain::PropertyVisualState::Pending); });
    renderTextField("Description:", "##desc", "desc", eb.desc, eb.descSize, states, nullptr,
                    [&]() { cv->setDescription(eb.desc); cv->markDirty(); controller_->setPropertyState(active_version_, "desc", Domain::PropertyVisualState::Pending); });

    ImGui::TreePop();
}

// --- Files Section (split into sub-functions) ---

} // namespace UI
} // namespace MapEditor
