#pragma once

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

namespace MapEditor::UI {


inline const char* getParserName(uint32_t version,
                                 Domain::ItemDataSource ds = Domain::ItemDataSource::OTB) {
    if (ds == Domain::ItemDataSource::Protobuf || version >= 1330) return "Protobuf Appearances";
    if (version >= 1057) return "DAT Parser 10.57+";
    if (version >= 1050) return "DAT Parser 10.50+";
    if (version >= 1010) return "DAT Parser 10.10+";
    if (version >= 960)  return "DAT Parser 9.60+";
    if (version >= 860)  return "DAT Parser 8.60";
    if (version >= 780)  return "DAT Parser 7.80";
    if (version >= 755)  return "DAT Parser 7.55";
    if (version >= 740)  return "DAT Parser 7.40";
    if (version >= 710)  return "DAT Parser 7.10";
    return "Unknown Parser";
}

inline ImVec4 blend(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                  a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
}

constexpr ImVec4 kRed       = SemanticColors::DANGER;
constexpr ImVec4 kYellow    = SemanticColors::PULSE_BASE;
constexpr ImVec4 kGreen     = SemanticColors::SAVED;
constexpr ImVec4 kTextMuted = SemanticColors::MUTED;
constexpr ImVec4 kGreenStatus = SemanticColors::SAVED;
constexpr ImVec4 kBlueAccent  = SemanticColors::INFO;
constexpr ImVec4 kBlueHover   = SemanticColors::Lighten(SemanticColors::INFO);

inline float labelColumn() { return 195.0f; }

class ScopedPropertyColor {
public:
    ScopedPropertyColor(const char* prop,
                        const std::unordered_map<std::string, Domain::PropertyVisualState>* st)
        : states_(st), name_(prop) {
        if (!states_) return;
        auto it = states_->find(name_);
        if (it == states_->end()) return;
        switch (it->second) {
        case Domain::PropertyVisualState::Pending:    tint_ = kYellow; break;
        case Domain::PropertyVisualState::Undetected: tint_ = kRed;    break;
        case Domain::PropertyVisualState::Saved:      tint_ = kGreen;  break;
        default: return;
        }
        ImGui::PushStyleColor(ImGuiCol_FrameBg,
            blend(ImGui::GetStyleColorVec4(ImGuiCol_FrameBg), tint_, 0.30f));
        pushed_ = true;
    }
    ~ScopedPropertyColor() { if (pushed_) ImGui::PopStyleColor(); }
private:
    const std::unordered_map<std::string, Domain::PropertyVisualState>* states_ = nullptr;
    const char* name_ = nullptr;
    ImVec4 tint_{1,1,1,0};
    bool pushed_ = false;
};

// Helper: render a text field with label + ScopedPropertyColor
template<typename OnChange>
inline void renderTextField(const char* label, const char* id, const char* stateKey,
                     char* buf, size_t bufSize, const auto& states,
                     const char* tooltip, OnChange&& onChange) {
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(-1);
    {
        ScopedPropertyColor sc(stateKey, &states);
        if (ImGui::InputText(id, buf, bufSize) && buf[0])
            onChange();
    }
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    ImGui::PopItemWidth();
}

// Helper: render a path field with label + InputText + folder browse button
template<typename OnBrowse, typename OnChange>
inline void renderPathField(const char* label, const char* inputId, const char* stateKey,
                     char* buf, size_t bufSize, const auto& states,
                     const char* tooltip, bool disabled, bool readOnly,
                     const char* browseId, OnBrowse&& onBrowse, OnChange&& onChange) {
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelColumn());
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x - 36);
    {
        if (disabled) ImGui::BeginDisabled();
        ScopedPropertyColor sc(stateKey, &states);
        auto flags = readOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None;
        if (ImGui::InputText(inputId, buf, bufSize, flags) && !readOnly)
            onChange();
        if (disabled) ImGui::EndDisabled();
    }
    if (tooltip && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
    ImGui::PopItemWidth();
    ImGui::SameLine();
    {
        if (disabled) ImGui::BeginDisabled();
        if (ImGui::Button(browseId, ImVec2(28, 0))) onBrowse();
        if (disabled) ImGui::EndDisabled();
    }
}


} // namespace MapEditor::UI
