#pragma once

#include "Domain/ClientVersionTypes.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/IClientConfigEditorModel.h"
#include "UI/Core/Theme.h"
#include "UI/Utils/UIUtils.h"
#include <IconsFontAwesome6.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <imgui.h>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>

namespace MapEditor::UI {

[[nodiscard]] inline float labelColumnWidth() {
    return std::max(145.0f, ImGui::GetFontSize() * 10.5f);
}

inline void syncScratch(std::string& scratch, std::string_view source) {
    if (scratch != source) {
        scratch.assign(source);
    }
}

[[nodiscard]] inline float computeClusterButtonWidth(
    std::initializer_list<const char*> visible_labels,
    float min_width = 84.0f) {
    const float pad_x = ImGui::GetStyle().FramePadding.x * 2.0f + 16.0f;
    float width = min_width;
    for (const char* label : visible_labels) {
        if (!label) continue;
        width = std::max(width, ImGui::CalcTextSize(label).x + pad_x);
    }
    return std::ceil(width);
}

inline void alignClusterRight(size_t button_count, float button_width) {
    if (button_count == 0u) return;
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    const float cluster_w = button_width * static_cast<float>(button_count) +
                            sp * static_cast<float>(button_count - 1u);
    const float avail_x = ImGui::GetContentRegionAvail().x;
    if (avail_x > cluster_w) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail_x - cluster_w));
    }
}

class ScopedAccentButton {
public:
    explicit ScopedAccentButton(const ImVec4& accent, bool enabled = true)
        : active_(enabled) {
        if (!active_) return;
        ImGui::PushStyleColor(ImGuiCol_Button, accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(accent));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(accent));
        ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(accent));
    }

    ~ScopedAccentButton() {
        if (active_) ImGui::PopStyleColor(4);
    }

    ScopedAccentButton(const ScopedAccentButton&) = delete;
    ScopedAccentButton& operator=(const ScopedAccentButton&) = delete;

private:
    bool active_ = false;
};

class ScopedPropertyColor {
public:
    ScopedPropertyColor(const char* prop,
                        const std::unordered_map<std::string, Domain::PropertyVisualState>* states) {
        if (!states || !prop) return;
        const auto it = states->find(prop);
        if (it == states->end()) return;
        ImVec4 accent{};
        switch (it->second) {
        case Domain::PropertyVisualState::Pending:    accent = SemanticColors::WARNING; break;
        case Domain::PropertyVisualState::Undetected: accent = SemanticColors::DANGER;  break;
        case Domain::PropertyVisualState::Saved:      accent = SemanticColors::SAVED;   break;
        default: return;
        }
        ImGui::PushStyleColor(ImGuiCol_FrameBg, SemanticColors::FieldTint(accent, 0.22f));
        pushed_ = true;
    }

    ~ScopedPropertyColor() {
        if (pushed_) ImGui::PopStyleColor(1);
    }

    ScopedPropertyColor(const ScopedPropertyColor&) = delete;
    ScopedPropertyColor& operator=(const ScopedPropertyColor&) = delete;

private:
    bool pushed_ = false;
};

inline bool renderIconButton(const char* id_with_icon,
                             const char* tooltip,
                             bool enabled = true,
                             const ImVec4* accent = nullptr,
                             float width_override = 0.0f) {
    const float frame_h = ImGui::GetFrameHeight();
    const float btn_w = (width_override > 0.0f) ? width_override : frame_h;
    const bool is_light = SemanticColors::IsLightTheme();

    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, ImGui::GetStyle().FramePadding.y));
    int pushed_cols = 0;
    if (accent != nullptr && enabled) {
        ImGui::PushStyleColor(ImGuiCol_Button, *accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, SemanticColors::Lighten(*accent));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, SemanticColors::Darken(*accent));
        ImGui::PushStyleColor(ImGuiCol_Text, SemanticColors::AccentButtonText(*accent));
        pushed_cols = 4;
    } else {
        const ImVec4 bg = is_light ? ImVec4(0.0f, 0.0f, 0.0f, 0.06f) : ImVec4(1.0f, 1.0f, 1.0f, 0.08f);
        const ImVec4 hov = is_light ? ImVec4(0.0f, 0.0f, 0.0f, 0.12f) : ImVec4(1.0f, 1.0f, 1.0f, 0.16f);
        const ImVec4 act = is_light ? ImVec4(0.0f, 0.0f, 0.0f, 0.18f) : ImVec4(1.0f, 1.0f, 1.0f, 0.22f);
        const ImVec4 brd = is_light ? ImVec4(0.0f, 0.0f, 0.0f, 0.22f) : ImVec4(1.0f, 1.0f, 1.0f, 0.22f);
        ImGui::PushStyleColor(ImGuiCol_Button, bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, act);
        ImGui::PushStyleColor(ImGuiCol_Border, brd);
        pushed_cols = 4;
    }
    const bool clicked = ImGui::Button(id_with_icon, ImVec2(btn_w, frame_h));
    ImGui::PopStyleColor(pushed_cols);
    ImGui::PopStyleVar(1);
    ImGui::EndDisabled();
    if (tooltip && tooltip[0] != '\0') {
        Utils::SetTooltipOnHover(tooltip, ImGuiHoveredFlags_AllowWhenDisabled);
    }
    return clicked;
}

inline void renderFileStatusIcon(bool found, bool optional_field,
                                 const std::string& resolved_path,
                                 const char* missing_hint) {
    ImGui::AlignTextToFramePadding();
    if (found) {
        ImGui::TextColored(SemanticColors::SuccessText(), "%s", ICON_FA_CHECK);
    } else if (optional_field) {
        ImGui::TextColored(SemanticColors::MutedText(), "%s", ICON_FA_CIRCLE_INFO);
    } else {
        ImGui::TextColored(SemanticColors::DangerText(), "%s", ICON_FA_XMARK);
    }

    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        if (found && !resolved_path.empty()) {
            ImGui::TextColored(SemanticColors::SuccessText(), "Resolved file:");
            ImGui::TextUnformatted(resolved_path.c_str());
        } else {
            ImGui::TextUnformatted(missing_hint ? missing_hint : "File not found.");
        }
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

inline void renderPathTooltip(const char* role_desc,
                              const std::string& resolved_path,
                              Services::AssetSourceOrigin origin,
                              bool disabled,
                              const char* disabled_reason) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    if (disabled && disabled_reason) {
        ImGui::TextColored(SemanticColors::WarningText(), "%s", disabled_reason);
    } else {
        if (role_desc) ImGui::TextUnformatted(role_desc);
        if (!resolved_path.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(SemanticColors::MutedText(), "Resolved path:");
            ImGui::TextUnformatted(resolved_path.c_str());
        }
        if (origin == Services::AssetSourceOrigin::UserOverride) {
            ImGui::Spacing();
            ImGui::TextColored(SemanticColors::WarningText(), "Custom override");
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

inline void renderFooterReadinessTooltip(const Services::ClientConfig::ClientConfigDraft& draft) {
    if (!ImGui::IsItemHovered()) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);

    const bool has_fatal = draft.last_detection && !draft.last_detection->fatal_error.empty();
    if (has_fatal) {
        ImGui::TextColored(SemanticColors::DangerText(), ICON_FA_CIRCLE_XMARK "  Detection Error");
        ImGui::TextWrapped("%s", draft.last_detection->fatal_error.c_str());
    } else {
        const ImVec4 col =
            (draft.readiness.status == Services::ClientConfig::ClientReadinessStatus::Ready)
                ? SemanticColors::SuccessText()
                : (draft.readiness.status == Services::ClientConfig::ClientReadinessStatus::MissingFiles
                       ? SemanticColors::WarningText()
                       : SemanticColors::MutedText());
        ImGui::PushStyleColor(ImGuiCol_Text, col);
        ImGui::TextWrapped("%s", draft.readiness.summary.c_str());
        ImGui::PopStyleColor(1);
    }

    if (!has_fatal && draft.last_detection.has_value()) {
        const auto& det = *draft.last_detection;
        std::string meta_info;
        if (det.detected_source == Domain::ItemDataSource::Protobuf && det.object_count > 0u) {
            meta_info = std::format("Detected Protobuf: {} sprite sheets, {} objects, {} outfits",
                                    det.sprite_sheet_count, det.object_count, det.outfit_count);
        } else if (det.object_count > 0u || det.sprite_count > 0u) {
            meta_info = std::format("Detected Legacy: {} items, {} sprites",
                                    det.object_count, det.sprite_count);
        }
        if (det.otfi_file_name && !det.otfi_file_name->empty()) {
            if (!meta_info.empty()) meta_info += "  |  ";
            meta_info += "OTFI: " + *det.otfi_file_name;
        }
        if (!meta_info.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(SemanticColors::MutedText(), "%s", meta_info.c_str());
        }
    }

    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}

inline void renderFooterStatusCluster(
    const Services::ClientConfig::IClientConfigEditorModel& model,
    float left_w,
    const std::string& status_notice,
    bool status_notice_is_error) {
    const auto st = model.status();
    const bool dirty = st.has_dirty;
    const size_t dirty_cnt = st.dirty_draft_count;
    const uint32_t sel_idx = st.selected_index;
    const auto* sel_draft = model.getDraft(sel_idx);
    const float frame_h = ImGui::GetFrameHeight();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("##footer_status", ImVec2(left_w, frame_h), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 dot_pos = ImGui::GetCursorScreenPos();
    const float radius = 4.5f;
    const ImVec4 status_col = dirty ? SemanticColors::WarningText() : SemanticColors::SuccessText();
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(dot_pos.x + radius + 2.0f, dot_pos.y + frame_h * 0.5f),
        radius, ImGui::ColorConvertFloat4ToU32(status_col));
    ImGui::Dummy(ImVec2(radius * 2.0f + 6.0f, frame_h));
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();

    if (dirty) {
        const std::string dirty_txt = (dirty_cnt > 0u)
            ? std::format("{} unsaved change{}", dirty_cnt, dirty_cnt == 1u ? "" : "s")
            : std::string("Unsaved changes");
        ImGui::TextColored(SemanticColors::WarningText(), "%s", dirty_txt.c_str());
    } else {
        ImGui::TextColored(SemanticColors::SuccessText(), "All changes saved");
    }

    if (sel_draft != nullptr) {
        const bool is_scanning = st.isDetectingClient(sel_idx);
        const bool has_fatal = sel_draft->last_detection && !sel_draft->last_detection->fatal_error.empty();

        ImGui::SameLine();
        ImGui::TextColored(SemanticColors::MutedText(), "|");
        ImGui::SameLine();
        if (is_scanning) {
            ImGui::TextColored(SemanticColors::InfoText(), ICON_FA_SPINNER " Detecting...");
        } else if (has_fatal) {
            const char* err = sel_draft->last_detection->is_encrypted_enc3
                ? "ENC3 encrypted client" : "Detection error";
            ImGui::TextColored(SemanticColors::DangerText(), "%s %s", ICON_FA_CIRCLE_XMARK, err);
        } else if (sel_draft->readiness.status == Services::ClientConfig::ClientReadinessStatus::Ready) {
            ImGui::TextColored(SemanticColors::SuccessText(), "%s %s",
                               ICON_FA_CIRCLE_CHECK, sel_draft->readiness.summary.c_str());
        } else if (sel_draft->readiness.status == Services::ClientConfig::ClientReadinessStatus::MissingFiles) {
            ImGui::TextColored(SemanticColors::WarningText(), "%s %s",
                               ICON_FA_TRIANGLE_EXCLAMATION, sel_draft->readiness.summary.c_str());
        } else {
            ImGui::TextColored(SemanticColors::MutedText(), ICON_FA_CIRCLE_INFO " Needs setup");
        }
        renderFooterReadinessTooltip(*sel_draft);
    }

    if (!status_notice.empty()) {
        ImGui::SameLine();
        ImGui::TextColored(SemanticColors::MutedText(), "|");
        ImGui::SameLine();
        ImGui::TextColored(status_notice_is_error ? SemanticColors::DangerText() : SemanticColors::InfoText(),
                           "%s", status_notice.c_str());
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(1);
}

} // namespace MapEditor::UI
