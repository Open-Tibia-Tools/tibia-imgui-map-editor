#include "UI/Dialogs/Replace/ReplaceSimilarityBadges.h"

#include "Brushes/Core/IBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Services/Replace/SmartMetaTable.h"
#include "Services/Replace/VisualSimilarityService.h"
#include "UI/Core/Theme.h"
#include "UI/Core/Typography.h"
#include "UI/Helpers/PaletteGridModel.h"
#include "UI/Helpers/RawItemFormatting.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace MapEditor::UI::Dialogs {
namespace {

namespace SC = SemanticColors;

constexpr float kScoreStripTopGap = 2.0f;
constexpr float kScorePillPadX = 4.0f;
constexpr float kScorePillPadY = 2.0f;

struct ScoreTierStyle {
  ImVec4 bg{};
  ImVec4 border{};
  ImVec4 fg{};
};

[[nodiscard]] ScoreTierStyle resolveScoreTierStyle(int pct) {
  if (pct >= 85) {
    const ImVec4 fg = SC::SuccessText();
    return {SC::BadgeBg(SC::SAVED), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (pct >= 70) {
    const ImVec4 fg = SC::InfoText();
    return {SC::BadgeBg(SC::INFO), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  if (pct >= 50) {
    const ImVec4 fg = SC::WarningText();
    return {SC::BadgeBg(SC::WARNING), ImVec4(fg.x, fg.y, fg.z, 0.55f), fg};
  }
  return {SC::FieldTint(SC::MUTED, 0.10f),
          ImGui::GetStyleColorVec4(ImGuiCol_Border), SC::BadgeMutedText()};
}

[[nodiscard]] int toRoundedPercent(float score) noexcept {
  return std::clamp(
      static_cast<int>(std::lround(static_cast<double>(score) * 100.0)), 0,
      100);
}

[[nodiscard]] const char *
resolveMatchClassLabel(const ReplaceDialogRenderContext &ctx,
                       const Domain::Replace::SimilarItemMatch &match) noexcept {
  if (ctx.visual_similarity &&
      ctx.visual_similarity->findSmartMeta(match.item_id) != nullptr) {
    const char *lbl = ctx.visual_similarity->getItemClassLabel(match.item_id);
    if (lbl && lbl[0] != '\0') {
      return lbl;
    }
  }
  return Services::Replace::archetypeDisplayName(match.archetype);
}

} // namespace

float similarityScoreStripHeight() {
  if (ImGui::GetCurrentContext() == nullptr) {
    return 21.0f;
  }
  Typography::ScopedFont small_font(Typography::Role::Small);
  return kScoreStripTopGap +
         std::ceil(ImGui::GetTextLineHeight() + 2.0f * kScorePillPadY);
}

void drawSimilarityScoreCaption(ImDrawList *dl, ImVec2 strip_min,
                                ImVec2 strip_max, float score) {
  if (!dl || score < 0.0f) {
    return;
  }
  const int pct = toRoundedPercent(score);
  std::array<char, 12> buf{};
  const auto res = std::format_to_n(buf.data(), buf.size() - 1u, "{}%", pct);
  *res.out = '\0';

  Typography::ScopedFont small_font(Typography::Role::Small);
  const float strip_w = std::max(1.0f, strip_max.x - strip_min.x);
  const float pill_h =
      std::max(1.0f, (strip_max.y - strip_min.y) - kScoreStripTopGap);
  const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), res.out);
  const float pill_w =
      std::min(strip_w, std::ceil(tsz.x + 2.0f * kScorePillPadX));
  const float px0 = std::floor(strip_min.x + (strip_w - pill_w) * 0.5f);
  const float py0 = std::floor(strip_min.y + kScoreStripTopGap);
  const ImVec2 p_min(px0, py0);
  const ImVec2 p_max(px0 + pill_w, py0 + pill_h);

  const ScoreTierStyle tier = resolveScoreTierStyle(pct);
  dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.bg), 2.0f);
  dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.border), 2.0f);
  dl->PushClipRect(p_min, p_max, true);
  dl->AddText(ImVec2(std::floor(p_min.x + (pill_w - tsz.x) * 0.5f),
                     std::floor(p_min.y + (pill_h - tsz.y) * 0.5f)),
              ImGui::ColorConvertFloat4ToU32(tier.fg), buf.data(), res.out);
  dl->PopClipRect();
}

TooltipFooterBanner
buildSimilarityTooltipBanner(const ReplaceDialogRenderContext &ctx,
                             const Domain::Replace::SimilarItemMatch &match) {
  TooltipFooterBanner banner{};
  if (match.score < 0.0f) {
    return banner;
  }
  banner.visible = true;
  if (match.has_breakdown) {
    const int match_pct = toRoundedPercent(match.match_score);
    const int shape_pct = toRoundedPercent(match.shape_score);
    const int color_pct = toRoundedPercent(match.color_score);
    const double aff =
        std::clamp(static_cast<double>(match.affinity_multiplier), 0.0, 9.99);
    banner.score_pct = match_pct;
    banner.primary_line = std::format(
        "Match: {}% | Shape: {}% | Color: {}%", match_pct, shape_pct,
        color_pct);
    banner.secondary_line =
        std::format("Class: {} ({:.2f}x)", resolveMatchClassLabel(ctx, match),
                    aff);
  } else {
    const double clamped =
        std::clamp(static_cast<double>(match.score) * 100.0, 0.0, 100.0);
    banner.score_pct =
        std::clamp(static_cast<int>(std::lround(clamped)), 0, 100);
    banner.primary_line = std::format("Similarity: {:.1f}%", clamped);
  }
  return banner;
}

void renderFallbackTooltip(const ReplaceDialogRenderContext &ctx,
                           uint16_t item_id, const Brushes::IBrush *brush,
                           const Domain::Replace::SimilarItemMatch *match) {
  if (!ImGui::BeginTooltip()) {
    return;
  }
  {
    std::array<char, 96> meta{};
    if (brush) {
      ImGui::TextUnformatted(brush->getName().data(),
                             brush->getName().data() + brush->getName().size());
      const char *cat = brushCategoryLabel(brush->getType());
      if (const uint16_t pid = brush->getPreviewItemId(); pid != 0u) {
        *std::format_to_n(meta.data(), meta.size() - 1u, "{} | Preview SID: {}",
                          cat ? cat : "Brush", pid)
             .out = '\0';
      } else {
        *std::format_to_n(meta.data(), meta.size() - 1u, "{}",
                          cat ? cat : "Brush")
             .out = '\0';
      }
    } else {
      const Domain::ItemType *type =
          ctx.item_store ? ctx.item_store->getItemTypeByServerId(item_id)
                         : nullptr;
      const std::string title = formatRawBrushTitle(item_id, type);
      ImGui::TextUnformatted(title.data(), title.data() + title.size());
      if (type) {
        *std::format_to_n(meta.data(), meta.size() - 1u, "SID: {} | CID: {}",
                          item_id, type->client_id)
             .out = '\0';
      } else {
        *std::format_to_n(meta.data(), meta.size() - 1u, "SID: {}", item_id)
             .out = '\0';
      }
    }

    {
      Typography::ScopedFont small_font(Typography::Role::Small);
      ImGui::TextColored(SC::MutedText(), "%s", meta.data());
    }
    if (!brush && match && match->score >= 0.0f) {
      const TooltipFooterBanner banner =
          buildSimilarityTooltipBanner(ctx, *match);
      if (banner.visible) {
        if (!banner.primary_line.empty()) {
          Typography::ScopedFont f1(Typography::Role::Small,
                                    match->has_breakdown
                                        ? Typography::Weight::Bold
                                        : Typography::Weight::Regular);
          ImGui::TextColored(resolveScoreTierStyle(banner.score_pct).fg, "%.*s",
                             static_cast<int>(banner.primary_line.size()),
                             banner.primary_line.data());
        }
        if (!banner.secondary_line.empty()) {
          Typography::ScopedFont f2(Typography::Role::Small);
          ImGui::TextColored(SC::BadgeMutedText(), "%.*s",
                             static_cast<int>(banner.secondary_line.size()),
                             banner.secondary_line.data());
        }
      }
    }
  }
  ImGui::EndTooltip();
}

} // namespace MapEditor::UI::Dialogs
