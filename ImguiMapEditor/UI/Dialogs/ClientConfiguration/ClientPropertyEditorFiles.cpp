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

void ClientPropertyEditor::renderFilesSection() {
    if (!ImGui::TreeNodeEx("Files && Paths", ImGuiTreeNodeFlags_DefaultOpen)) return;
    renderClientPathField();
    renderDataDirectoryField();
    renderMetadataFileField();
    renderSpritesFileField();
    renderItemsDatabaseField();
    ImGui::TreePop();
}

void ClientPropertyEditor::renderClientPathField() {
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;
    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    bool pathStale = Presentation::ClientConfigurationController::isMetadataPathStale(
        eb.clientPath, eb.metadata);
    bool path_empty = (eb.clientPath[0] == '\0');
    bool client_version_set = (cv->getVersion() > 0);

    ImGui::TextUnformatted("Client Path:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 36);
    {
        if (pathStale) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.15f, 0.15f, 0.15f, 1.0f));
        } else if (path_empty && client_version_set) {
            float pulse = (std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f) + 1.0f) * 0.5f;
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.6f, 0.5f, 0.0f, 0.3f + pulse * 0.5f));
        }
        ScopedPropertyColor sc("clientPath", &states);
        if (ImGui::InputText("##clientpath", eb.clientPath, eb.clientPathSize)) {
            cv->setClientPath(eb.clientPath);
            cv->markDirty();
            controller_->setPropertyState(active_version_, "clientPath", Domain::PropertyVisualState::Pending);
        }
        if (pathStale) ImGui::PopStyleColor(2);
        else if (path_empty && client_version_set) ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered()) {
        if (pathStale)
            ImGui::SetTooltip("File path diverged from client folder.");
        else if (path_empty && client_version_set)
            ImGui::SetTooltip("Browse to your Tibia client folder");
        else
            ImGui::SetTooltip("Folder containing Tibia.dat/Tibia.spr or assets/catalog-content.json");
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (path_empty) {
        float pulse = (std::sin(static_cast<float>(ImGui::GetTime()) * 3.0f) + 1.0f) * 0.5f;
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 0.8f, 0.2f, 0.5f + pulse * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.9f, 0.3f, 1.0f));
    }
    if (ImGui::Button(ICON_FA_FOLDER_OPEN "##browse", ImVec2(28, 0))) {
        NFD::UniquePath outPath;
        if (NFD::PickFolder(outPath) == NFD_OKAY) {
            std::filesystem::path cp(outPath.get());
            std::strncpy(eb.clientPath, cp.string().c_str(), eb.clientPathSize - 1);
            eb.clientPath[eb.clientPathSize - 1] = '\0';
            cv->setClientPath(cp);
            cv->markDirty();
            controller_->autoDetectFromClientPath(cp);
            controller_->setPropertyState(active_version_, "clientPath", Domain::PropertyVisualState::Pending);
        }
    }
    if (path_empty) ImGui::PopStyleColor(2);
}

void ClientPropertyEditor::renderDataDirectoryField() {
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;
    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    renderPathField("Data Directory:", "##datadir", "dataDir",
                    eb.dataDir, eb.dataDirSize, states,
                    "Editor data subdirectory for this client version. Defaults to data/<version>",
                    false, false, ICON_FA_FOLDER_OPEN "##ddbrowse",
                    [&]() {
                        NFD::UniquePath outPath;
                        if (NFD::PickFolder(outPath) == NFD_OKAY) {
                            std::strncpy(eb.dataDir, outPath.get(), eb.dataDirSize - 1);
                            eb.dataDir[eb.dataDirSize - 1] = '\0';
                            cv->setDataDirectory(outPath.get());
                            cv->markDirty();
                            controller_->setPropertyState(active_version_, "dataDir", Domain::PropertyVisualState::Pending);
                        }
                    },
                    [&]() {
                        cv->setDataDirectory(eb.dataDir);
                        cv->markDirty();
                        controller_->setPropertyState(active_version_, "dataDir", Domain::PropertyVisualState::Pending);
                    });
}

void ClientPropertyEditor::renderMetadataFileField() {
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;
    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    const bool is_proto = (*eb.dataSourceIdx == static_cast<int>(Domain::ItemDataSource::Protobuf));
    renderPathField("Metadata File:", "##metadata", "metadataFile",
                    eb.metadata, eb.metadataSize, states,
                    is_proto
                        ? "Path to appearances-*.dat or assets/catalog-content.json"
                        : "Path to the DAT (.dat) file",
                    false, false, ICON_FA_FOLDER_OPEN "##metabrowse",
                    [&]() {
                        NFD::UniquePath outPath;
                        nfdfilteritem_t filters[1] = {{"Metadata / Catalog", "dat,json"}};
                        if (NFD::OpenDialog(outPath, filters, 1) == NFD_OKAY) {
                            std::filesystem::path sp(outPath.get());
                            std::strncpy(eb.metadata, sp.string().c_str(), eb.metadataSize - 1);
                            eb.metadata[eb.metadataSize - 1] = '\0';
                            cv->setMetadataFile(sp.string());
                            cv->markDirty();
                            controller_->setPropertyState(active_version_, "metadataFile", Domain::PropertyVisualState::Pending);
                            if (Presentation::ClientConfigurationController::isMetadataPathStale(
                                    eb.clientPath, eb.metadata)) {
                                controller_->invalidateClientPath();
                            }
                        }
                    },
                    [&]() {
                        cv->setMetadataFile(eb.metadata);
                        cv->markDirty();
                        controller_->setPropertyState(active_version_, "metadataFile", Domain::PropertyVisualState::Pending);
                        if (!controller_->isAutoFilling() &&
                            Presentation::ClientConfigurationController::isMetadataPathStale(
                                eb.clientPath, eb.metadata)) {
                            controller_->invalidateClientPath();
                        }
                    });
}

void ClientPropertyEditor::renderSpritesFileField() {
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;
    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    const bool is_proto = (*eb.dataSourceIdx == static_cast<int>(Domain::ItemDataSource::Protobuf));
    renderPathField("Sprites File:", "##sprites", "spritesFile",
                    eb.sprites, eb.spritesSize, states,
                    is_proto
                        ? "Path to catalog-content.json (e.g. assets/catalog-content.json)"
                        : "Path to the SPR (.spr) file",
                    false, false, ICON_FA_FOLDER_OPEN "##sprbrowse",
                    [&]() {
                        NFD::UniquePath outPath;
                        nfdfilteritem_t filters[1] = {{"Sprites / Catalog", "spr,json"}};
                        if (NFD::OpenDialog(outPath, filters, 1) == NFD_OKAY) {
                            std::filesystem::path sp(outPath.get());
                            std::strncpy(eb.sprites, sp.string().c_str(), eb.spritesSize - 1);
                            eb.sprites[eb.spritesSize - 1] = '\0';
                            cv->setSpritesFile(sp.string());
                            cv->markDirty();
                            controller_->setPropertyState(active_version_, "spritesFile", Domain::PropertyVisualState::Pending);
                            if (Presentation::ClientConfigurationController::isMetadataPathStale(
                                    eb.clientPath, eb.sprites)) {
                                controller_->invalidateClientPath();
                            }
                        }
                    },
                    [&]() {
                        cv->setSpritesFile(eb.sprites);
                        cv->markDirty();
                        controller_->setPropertyState(active_version_, "spritesFile", Domain::PropertyVisualState::Pending);
                        if (!controller_->isAutoFilling() &&
                            Presentation::ClientConfigurationController::isMetadataPathStale(
                                eb.clientPath, eb.sprites)) {
                            controller_->invalidateClientPath();
                        }
                    });
}

void ClientPropertyEditor::renderItemsDatabaseField() {
    auto* cv = registry_->getVersion(active_version_);
    if (!cv) return;
    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);
    bool no_items_db = (*eb.dataSourceIdx == static_cast<int>(Domain::ItemDataSource::DAT) ||
                        *eb.dataSourceIdx == static_cast<int>(Domain::ItemDataSource::Protobuf));

    renderPathField("Items Database:", "##itemsdb", "itemsDb",
                    eb.itemsDb, eb.itemsDbSize, states,
                    no_items_db
                        ? "Items Database is not used for DAT or Protobuf sources"
                        : "Path to a custom items database (leave empty to use default)",
                    no_items_db, no_items_db, ICON_FA_FOLDER_OPEN "##itemsdbbrowse",
                    [&]() {
                        if (no_items_db) return;
                        NFD::UniquePath outPath;
                        if (NFD::OpenDialog(outPath, nullptr, 0) == NFD_OKAY) {
                            std::string sel(outPath.get());
                            std::strncpy(eb.itemsDb, sel.c_str(), eb.itemsDbSize - 1);
                            eb.itemsDb[eb.itemsDbSize - 1] = '\0';
                            cv->setCustomItemsDbPath(std::filesystem::path(sel));
                            cv->markDirty();
                            controller_->setPropertyState(active_version_, "itemsDb", Domain::PropertyVisualState::Pending);
                            controller_->invalidateClientPath();
                        }
                    },
                    [&]() {
                        cv->setCustomItemsDbPath(std::filesystem::path(eb.itemsDb));
                        cv->markDirty();
                        controller_->setPropertyState(active_version_, "itemsDb", Domain::PropertyVisualState::Pending);
                        if (!controller_->isAutoFilling()) controller_->invalidateClientPath();
                    });
}

void ClientPropertyEditor::renderCompatibilitySection() {
    if (!ImGui::TreeNodeEx("Compatibility", ImGuiTreeNodeFlags_DefaultOpen)) return;

    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    char otb_id_buf[16], otb_major_buf[16];
    std::snprintf(otb_id_buf, sizeof(otb_id_buf), "%d", *eb.otbId);
    std::snprintf(otb_major_buf, sizeof(otb_major_buf), "%d", *eb.otbMajor);

    ImGui::TextUnformatted("OTB ID:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(80);
    {
        ScopedPropertyColor sc("otbId", &states);
        if (ImGui::InputText("##otbid", otb_id_buf, sizeof(otb_id_buf), ImGuiInputTextFlags_CharsDecimal)) {
            *eb.otbId = std::max(0, std::atoi(otb_id_buf));
            if (auto* cv = registry_->getVersion(active_version_)) {
                cv->markDirty(); cv->setOtbVersion(static_cast<uint32_t>(*eb.otbId));
                controller_->setPropertyState(active_version_, "otbId", Domain::PropertyVisualState::Pending);
            }
        }
    }
    ImGui::PopItemWidth();

    ImGui::TextUnformatted("Major:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(80);
    {
        ScopedPropertyColor sc("otbMajor", &states);
        if (ImGui::InputText("##otbmajor", otb_major_buf, sizeof(otb_major_buf), ImGuiInputTextFlags_CharsDecimal)) {
            *eb.otbMajor = std::max(0, std::atoi(otb_major_buf));
            if (auto* cv = registry_->getVersion(active_version_)) {
                cv->markDirty(); cv->setOtbMajor(static_cast<uint32_t>(*eb.otbMajor));
                controller_->setPropertyState(active_version_, "otbMajor", Domain::PropertyVisualState::Pending);
            }
        }
    }
    ImGui::PopItemWidth();

    ImGui::TextUnformatted("OTBM:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(80);
    {
        ScopedPropertyColor sc("otbmVersions", &states);
        if (ImGui::InputText("##otbmver", eb.otbmVersions, eb.otbmVersionsSize)) {
            if (auto* cv = registry_->getVersion(active_version_)) {
                cv->markDirty();
                std::vector<uint32_t> otbm;
                std::istringstream iss(eb.otbmVersions); std::string tok;
                while (std::getline(iss, tok, ',')) {
                    try {
                        uint32_t v = static_cast<uint32_t>(std::stoul(tok));
                        if (v >= Domain::kOtbmVersionMin && v <= Domain::kOtbmVersionMax) otbm.push_back(v);
                    } catch (...) {}
                }
                cv->setMapVersionsSupported(otbm);
                controller_->setPropertyState(active_version_, "otbmVersions", Domain::PropertyVisualState::Pending);
            }
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Comma-separated raw OTBM versions 0..4 (0=OTBM 1 .. 4=OTBM 5)");
    }
    ImGui::PopItemWidth();

    ImGui::TreePop();
}

void ClientPropertyEditor::renderSignaturesSection() {
    if (!ImGui::TreeNodeEx("Signatures", ImGuiTreeNodeFlags_DefaultOpen)) return;

    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);

    ImGui::TextUnformatted("DAT Signature:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(-1);
    {
        ScopedPropertyColor sc("datSignature", &states);
        if (ImGui::InputText("##datsig", eb.datSig, eb.datSigSize, ImGuiInputTextFlags_CharsHexadecimal)) {
            if (auto* cv = registry_->getVersion(active_version_)) {
                uint32_t sig = 0; std::istringstream(eb.datSig) >> std::hex >> sig;
                cv->setDatSignature(sig); cv->markDirty();
                controller_->setPropertyState(active_version_, "datSignature", Domain::PropertyVisualState::Pending);
            }
        }
    }
    ImGui::PopItemWidth();

    ImGui::TextUnformatted("SPR Signature:");
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(-1);
    {
        ScopedPropertyColor sc("sprSignature", &states);
        if (ImGui::InputText("##sprsig", eb.sprSig, eb.sprSigSize, ImGuiInputTextFlags_CharsHexadecimal)) {
            if (auto* cv = registry_->getVersion(active_version_)) {
                uint32_t sig = 0; std::istringstream(eb.sprSig) >> std::hex >> sig;
                cv->setSprSignature(sig); cv->markDirty();
                controller_->setPropertyState(active_version_, "sprSignature", Domain::PropertyVisualState::Pending);
            }
        }
    }
    ImGui::PopItemWidth();

    ImGui::TreePop();
}

void ClientPropertyEditor::renderFeaturesSection() {
    if (!ImGui::TreeNodeEx("Features", ImGuiTreeNodeFlags_DefaultOpen)) return;

    auto eb = controller_->getEditableBuffers();
    const auto& states = controller_->getStates(active_version_);
    float half = ImGui::GetContentRegionAvail().x * 0.48f;

    auto boolBox = [&](const char* label, const char* prop, bool* val, auto setter) {
        ScopedPropertyColor sc(prop, &states);
        if (ImGui::Checkbox(label, val)) {
            if (auto* cv = registry_->getVersion(active_version_)) {
                setter(cv, *val); cv->markDirty();
                controller_->setPropertyState(active_version_, prop, Domain::PropertyVisualState::Pending);
            }
        }
    };

    boolBox("Transparency", "transparency", eb.transparent,
            [](auto* c, bool v) { c->setTransparent(v); });
    ImGui::SameLine(0, 20);
    ImGui::SetCursorPosX(labelColumn() + half);
    boolBox("Extended", "extended", eb.extended,
            [](auto* c, bool v) { c->setExtended(v); });

    boolBox("Frame Durations", "frameDurations", eb.frameDurations,
            [](auto* c, bool v) { c->setFrameDurations(v); });
    ImGui::SameLine(0, 20);
    ImGui::SetCursorPosX(labelColumn() + half);
    boolBox("Frame Groups", "frameGroups", eb.frameGroups,
            [](auto* c, bool v) { c->setFrameGroups(v); });

    {
        ScopedPropertyColor sc("default", &states);
        if (ImGui::Checkbox("Set as Default", eb.isDefault)) {
            if (auto* cv = registry_->getVersion(active_version_)) {
                cv->setDefault(*eb.isDefault);
                if (*eb.isDefault && registry_) {
                    registry_->setDefaultVersion(cv->getIndex());
                } else if (registry_ && registry_->getDefaultVersion() == cv->getIndex()) {
                    registry_->setDefaultVersion(0);
                }
                cv->markDirty();
                controller_->setPropertyState(active_version_, "default", Domain::PropertyVisualState::Pending);
            }
        }
    }

    ImGui::TreePop();
}

} // namespace UI
} // namespace MapEditor
