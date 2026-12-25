#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditor.h"
#include "UI/Dialogs/ClientConfiguration/ClientPropertyEditorInternal.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <string>
#include <utility>

namespace MapEditor {
namespace UI {

namespace {

constexpr std::array<std::pair<Domain::DatFormat, const char*>, 10> kDatFormatOptions = {{
    {Domain::DatFormat::Unknown,    "Auto (from version)"},
    {Domain::DatFormat::Format710,  "7.10"},
    {Domain::DatFormat::Format74,   "7.40"},
    {Domain::DatFormat::Format755,  "7.55"},
    {Domain::DatFormat::Format78,   "7.80"},
    {Domain::DatFormat::Format86,   "8.60 (8.55+)"},
    {Domain::DatFormat::Format96,   "9.60+"},
    {Domain::DatFormat::Format1010, "10.10+"},
    {Domain::DatFormat::Format1050, "10.50+"},
    {Domain::DatFormat::Format1057, "10.57+"},
}};

const char* datFormatLabel(Domain::DatFormat fmt) {
    for (const auto& [val, lbl] : kDatFormatOptions) {
        if (val == fmt) return lbl;
    }
    return "Auto (from version)";
}

const char* datFormatShortLabel(Domain::DatFormat fmt) {
    if (fmt == Domain::DatFormat::Format86) return "8.60";
    return datFormatLabel(fmt);
}

std::string buildDatFormatPreview(const Services::ClientConfig::ClientConfigDraft& draft) {
    const auto& cv = draft.client;
    if (cv.getDataSource() == Domain::ItemDataSource::Protobuf) {
        return "Protobuf (Appearances)";
    }
    if (cv.getDatFormat() != Domain::DatFormat::Unknown) {
        return datFormatLabel(cv.getDatFormat());
    }
    Domain::DatFormat effective = Domain::DatFormat::Unknown;
    if (draft.last_detection && draft.last_detection->base.dat_format.has_value()) {
        effective = *draft.last_detection->base.dat_format;
    } else {
        effective = Domain::datFormatForVersion(cv.getVersion());
    }
    if (effective != Domain::DatFormat::Unknown) {
        return std::format("{} (Auto)", datFormatShortLabel(effective));
    }
    return "Auto (from version)";
}

const char* dataSourceTooltip(Domain::ItemDataSource ds) {
    switch (ds) {
    case Domain::ItemDataSource::OTB:
        return "Legacy DAT/SPR client with OpenTibia items.otb mapping";
    case Domain::ItemDataSource::SRV:
        return "Legacy DAT/SPR client with CipSoft items.srv mapping";
    case Domain::ItemDataSource::DAT:
        return "Load item definitions directly from .dat (no items.otb / items.srv)";
    case Domain::ItemDataSource::Protobuf:
        return "Modern Tibia 12+ client using assets/catalog-content.json & appearances";
    default:
        return "";
    }
}

} // namespace

void ClientPropertyEditor::render(Services::ClientConfig::IClientConfigEditorModel& model,
                                  PropertyEditorRequests& requests) {
    const auto* draft = model.getSelectedDraft();
    if (!draft) {
        const float avail_y = ImGui::GetContentRegionAvail().y;
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(24.0f, avail_y * 0.30f));
        ImGui::Indent(20.0f);
        ImGui::TextColored(SemanticColors::HeaderText(), ICON_FA_SLIDERS "  Client Inspector");
        ImGui::Spacing();
        ImGui::TextColored(SemanticColors::MutedText(),
                           "Select a client profile on the left to inspect and edit its "
                           "identity, asset paths, compatibility settings, and feature flags.");
        ImGui::Unindent(20.0f);
        return;
    }

    if (focus_inspector_once_) {
        focus_inspector_once_ = false;
        ImGui::SetScrollY(0.0f);
        ImGui::SetWindowFocus();
    }

    ImGui::PushID(static_cast<int>(model.status().selected_index));

    if (renderFatalAndWarnings(*draft)) {
        ImGui::Spacing();
    }

    renderIdentitySection(model, *draft, requests);
    ImGui::Spacing();
    renderFilesSection(model, *draft);
    ImGui::Spacing();
    renderCompatibilitySection(model, *draft);
    ImGui::Spacing();
    renderFeaturesSection(model, *draft);
    ImGui::Spacing();
    renderDefaultClientSection(model, *draft);

    ImGui::PopID();
}

bool ClientPropertyEditor::renderFatalAndWarnings(
    const Services::ClientConfig::ClientConfigDraft& draft) {
    const bool has_fatal = draft.last_detection && !draft.last_detection->fatal_error.empty();
    const bool has_warnings = draft.last_detection && !draft.last_detection->base.warnings.empty();
    if (!has_fatal && !has_warnings) return false;

    if (has_fatal) {
        ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::DangerText());
        const bool open = ImGui::CollapsingHeader(
            ICON_FA_CIRCLE_XMARK " Detection Error###fatal_error",
            ImGuiTreeNodeFlags_DefaultOpen);
        ImGui::PopStyleColor(1);
        if (open) {
            ImGui::Indent(10.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::DangerText());
            ImGui::TextWrapped("%s", draft.last_detection->fatal_error.c_str());
            ImGui::PopStyleColor(1);
            ImGui::Unindent(10.0f);
        }
    }

    if (has_warnings) {
        const auto& warnings = draft.last_detection->base.warnings;
        const std::string header = std::format(
            "{} Detector Warnings ({})###detector_warnings",
            ICON_FA_TRIANGLE_EXCLAMATION, warnings.size());
        if (has_fatal) ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::WarningText());
        const bool open = ImGui::CollapsingHeader(header.c_str());
        ImGui::PopStyleColor(1);
        if (open) {
            ImGui::Indent(10.0f);
            for (size_t i = 0; i < warnings.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::Bullet();
                ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::WarningText());
                ImGui::TextWrapped("%s", warnings[i].c_str());
                ImGui::PopStyleColor(1);
                ImGui::PopID();
            }
            ImGui::Unindent(10.0f);
        }
    }
    return true;
}

void ClientPropertyEditor::renderIdentitySection(
    Services::ClientConfig::IClientConfigEditorModel& model,
    const Services::ClientConfig::ClientConfigDraft& draft,
    PropertyEditorRequests& requests) {
    if (!ImGui::CollapsingHeader("Identity", ImGuiTreeNodeFlags_DefaultOpen)) return;

    using Services::ClientConfig::ClientConfigTextField;
    const auto& cv = draft.client;
    const auto st = model.status();
    const uint32_t idx = st.selected_index;
    const auto& form = model.formState();
    const auto& states = draft.property_states;
    const float label_w = labelColumnWidth();
    const bool locked_active = st.isClientLockedActive(idx);

    ImGui::Indent(6.0f);

    // 1. Item Data Source segmented buttons (OTB, DAT, PROTO, SRV)
    const float frame_h = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Item Data Source:");
    ImGui::SameLine(label_w);
    const float seg_w = std::max(58.0f, ImGui::GetFontSize() * 4.0f);
    const Domain::ItemDataSource current_ds = cv.getDataSource();

    auto renderSourceBtn = [&](const char* label, Domain::ItemDataSource ds, bool same_line) {
        if (same_line) ImGui::SameLine();
        const bool active = (current_ds == ds);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, SemanticColors::INFO);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(SemanticColors::INFO));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(SemanticColors::INFO));
            ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(SemanticColors::INFO));
        }
        if (ImGui::Button(label, ImVec2(seg_w, frame_h))) {
            model.setDataSource(ds);
        }
        if (active) {
            ImGui::PopStyleColor(4);
        }
        Utils::SetTooltipOnHover(dataSourceTooltip(ds));
    };

    renderSourceBtn("OTB##ds_otb", Domain::ItemDataSource::OTB, false);
    renderSourceBtn("DAT##ds_dat", Domain::ItemDataSource::DAT, true);
    renderSourceBtn("PROTO##ds_proto", Domain::ItemDataSource::Protobuf, true);
    renderSourceBtn("SRV##ds_srv", Domain::ItemDataSource::SRV, true);

    // 2. Client Version dropdown + square Apply Template Defaults icon + inline DAT Format dropdown
    renderVersionAndDatFormatRow(model, draft, requests);

    // 3. Name (syncs even when empty; locked if active loaded client)
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Name:");
    ImGui::SameLine(label_w);
    const float lock_badge_w = locked_active ? (frame_h + 6.0f) : 0.0f;
    ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - lock_badge_w));
    {
        const bool is_empty = form.name.empty();
        const bool is_dup = !is_empty && model.isNameDuplicate(form.name, idx);
        const bool invalid_name = is_empty || is_dup;

        ImGui::BeginDisabled(locked_active);
        if (invalid_name) {
            ImGui::PushStyleColor(ImGuiCol_FrameBg,
                                  SemanticColors::FieldTint(SemanticColors::DANGER, 0.25f));
        }
        ScopedPropertyColor sc("name", invalid_name ? nullptr : &states);
        syncScratch(scratch_.name, form.name);
        if (ImGui::InputText("##client_name", &scratch_.name)) {
            model.setTextField(ClientConfigTextField::Name, scratch_.name, true);
        }
        if (invalid_name) {
            ImGui::PopStyleColor(1);
        }
        ImGui::EndDisabled();

        if (locked_active) {
            Utils::SetTooltipOnHover("Cannot rename the currently loaded client",
                                     ImGuiHoveredFlags_AllowWhenDisabled);
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(SemanticColors::WarningText(), "%s", ICON_FA_LOCK);
            Utils::SetTooltipOnHover("Currently loaded in editor");
        } else if (is_empty) {
            ImGui::SetCursorPosX(label_w);
            ImGui::TextColored(SemanticColors::DangerText(), "Client name is required.");
        } else if (is_dup) {
            ImGui::SetCursorPosX(label_w);
            ImGui::TextColored(SemanticColors::DangerText(), "Another client already uses this name.");
        }
    }

    // 4. Description (syncs even when empty)
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Description:");
    ImGui::SameLine(label_w);
    ImGui::SetNextItemWidth(-1.0f);
    {
        ScopedPropertyColor sc("desc", &states);
        syncScratch(scratch_.description, form.description);
        if (ImGui::InputTextWithHint("##client_desc", "Sample description...", &scratch_.description)) {
            model.setTextField(ClientConfigTextField::Description, scratch_.description, true);
        }
    }

    ImGui::Unindent(6.0f);
}

void ClientPropertyEditor::renderVersionAndDatFormatRow(
    Services::ClientConfig::IClientConfigEditorModel& model,
    const Services::ClientConfig::ClientConfigDraft& draft,
    PropertyEditorRequests& requests) {
    const auto& cv = draft.client;
    const auto& states = draft.property_states;
    const auto& templates = model.templates();
    const Domain::ClientTemplate* matched_tpl = model.findMatchingTemplate(cv);
    std::string version_preview;
    if (matched_tpl != nullptr) {
        version_preview = std::format("{} ({})", matched_tpl->name, matched_tpl->version);
    } else if (cv.getVersion() > 0u) {
        version_preview = std::format("Custom ({})", cv.getVersion());
    } else {
        version_preview = "Select version...";
    }

    const float label_w = labelColumnWidth();
    const float frame_h = ImGui::GetFrameHeight();
    const float sp = ImGui::GetStyle().ItemSpacing.x;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Client Version:");
    ImGui::SameLine(label_w);

    const float avail_x = ImGui::GetContentRegionAvail().x;
    const float apply_btn_w = frame_h;
    const float dat_lbl_w = ImGui::CalcTextSize("DAT Format:").x;
    const float combos_total = std::max(180.0f, avail_x - apply_btn_w - dat_lbl_w - sp * 4.0f);
    const float ver_combo_w = std::floor(combos_total * 0.56f);
    const float dat_combo_w = std::max(90.0f, combos_total - ver_combo_w);

    ImGui::SetNextItemWidth(ver_combo_w);
    const bool version_zero = (cv.getVersion() == 0u);
    if (version_zero) {
        ImGui::PushStyleColor(ImGuiCol_FrameBg,
                              SemanticColors::FieldTint(SemanticColors::WARNING, 0.28f));
    }
    if (ImGui::BeginCombo("##version_combo", version_preview.c_str())) {
        for (size_t i = 0; i < templates.size(); ++i) {
            const auto& tpl = templates[i];
            const bool is_sel = (matched_tpl == &tpl);
            ImGui::PushID(static_cast<int>(i));
            const std::string item_lbl = std::format(
                "{} ({}) [{}]", tpl.name, tpl.version,
                Services::ClientConfig::formatDataSourceShort(tpl.data_source));
            if (ImGui::Selectable(item_lbl.c_str(), is_sel)) {
                model.applyTemplate(tpl, true);
            }
            if (is_sel) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable(ICON_FA_WRENCH " <Custom Version...>")) {
            requests.open_custom_version_modal = true;
        }
        ImGui::EndCombo();
    }
    if (version_zero) {
        ImGui::PopStyleColor(1);
    }

    ImGui::SameLine();
    if (renderIconButton(ICON_FA_ROTATE "##apply_tpl",
                         matched_tpl != nullptr
                             ? "Apply template defaults (preserves Name and Client Folder)"
                             : "No built-in template matches this custom version",
                         matched_tpl != nullptr,
                         nullptr,
                         apply_btn_w)) {
        if (matched_tpl != nullptr) {
            model.applyTemplate(*matched_tpl, false);
        }
    }

    const bool is_proto = (cv.getDataSource() == Domain::ItemDataSource::Protobuf);
    const std::string dat_fmt_preview = buildDatFormatPreview(draft);
    ImGui::SameLine(0.0f, sp * 2.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("DAT Format:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(dat_combo_w);
    ImGui::BeginDisabled(is_proto);
    {
        ScopedPropertyColor sc("datFormat", is_proto ? nullptr : &states);
        if (ImGui::BeginCombo("##dat_format", dat_fmt_preview.c_str())) {
            for (size_t i = 0; i < kDatFormatOptions.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const bool sel = (cv.getDatFormat() == kDatFormatOptions[i].first);
                if (ImGui::Selectable(kDatFormatOptions[i].second, sel)) {
                    model.setDatFormat(kDatFormatOptions[i].first);
                }
                if (sel) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    ImGui::EndDisabled();
    if (is_proto) {
        Utils::SetTooltipOnHover("DAT format is not used for Protobuf clients (uses appearances-*.dat)",
                                 ImGuiHoveredFlags_AllowWhenDisabled);
    } else {
        Utils::SetTooltipOnHover("Binary Tibia.dat parser format (Auto derives format from Client Version)");
    }
}

} // namespace UI
} // namespace MapEditor
