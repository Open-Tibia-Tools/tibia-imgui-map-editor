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
          ImGui::GetStyleColorVec4(ImGuiCol_Border), SC::TextDim()};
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

void renderSimilarityTooltipBand(
    const ReplaceDialogRenderContext &ctx,
    const Domain::Replace::SimilarItemMatch &match) {
  if (match.score < 0.0f || !ImGui::BeginTooltip()) {
    return;
  }
  // Keep every Typography::ScopedFont inside an inner block strictly BEFORE
  // ImGui::EndTooltip() to guarantee zero Missing PopFont assertions.
  {
    if (match.has_breakdown) {
      const int match_pct = toRoundedPercent(match.match_score);
      const int shape_pct = toRoundedPercent(match.shape_score);
      const int color_pct = toRoundedPercent(match.color_score);
      std::array<char, 80> line1{};
      const auto r1 = std::format_to_n(
          line1.data(), line1.size() - 1u,
          "Match: {}% | Shape: {}% | Color: {}%", match_pct, shape_pct,
          color_pct);
      *r1.out = '\0';

      const char *class_label = resolveMatchClassLabel(ctx, match);
      const double aff =
          std::clamp(static_cast<double>(match.affinity_multiplier), 0.0, 9.99);
      std::array<char, 64> line2{};
      const auto r2 =
          std::format_to_n(line2.data(), line2.size() - 1u,
                           "Class: {} ({:.2f}x)", class_label, aff);
      *r2.out = '\0';

      ImVec2 sz1{};
      ImVec2 sz2{};
      {
        Typography::ScopedFont f1(Typography::Role::Small,
                                  Typography::Weight::Bold);
        sz1 = ImGui::CalcTextSize(line1.data(), r1.out);
      }
      {
        Typography::ScopedFont f2(Typography::Role::Small);
        sz2 = ImGui::CalcTextSize(line2.data(), r2.out);
      }

      const float min_w = std::ceil(std::max(sz1.x, sz2.x) + 14.0f);
      const float draw_w =
          std::ceil(std::max(ImGui::GetContentRegionAvail().x, min_w));
      constexpr float kLineGap = 2.0f;
      const float h = std::ceil(sz1.y + kLineGap + sz2.y + 8.0f);
      const ImVec2 pos = ImGui::GetCursorScreenPos();
      // Reserve min_w (not draw_w) so AlwaysAutoResize can shrink when
      // switching from a wider tooltip card to a narrower one.
      ImGui::Dummy(ImVec2(min_w, h));
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y));
      const ImVec2 p_max(p_min.x + draw_w, p_min.y + h);
      const ScoreTierStyle tier = resolveScoreTierStyle(match_pct);
      dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.bg),
                        2.0f);
      dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.border),
                  2.0f);

      const float y1 = std::floor(p_min.y + 4.0f);
      const float y2 = std::floor(y1 + sz1.y + kLineGap);
      {
        Typography::ScopedFont f1(Typography::Role::Small,
                                  Typography::Weight::Bold);
        dl->AddText(ImVec2(std::floor(p_min.x + 6.0f), y1),
                    ImGui::ColorConvertFloat4ToU32(tier.fg), line1.data(),
                    r1.out);
      }
      {
        Typography::ScopedFont f2(Typography::Role::Small);
        dl->AddText(ImVec2(std::floor(p_min.x + 6.0f), y2),
                    ImGui::ColorConvertFloat4ToU32(SC::TextDim()), line2.data(),
                    r2.out);
      }
    } else {
      const double clamped =
          std::clamp(static_cast<double>(match.score) * 100.0, 0.0, 100.0);
      const int pct =
          std::clamp(static_cast<int>(std::lround(clamped)), 0, 100);
      std::array<char, 48> buf{};
      const auto res = std::format_to_n(buf.data(), buf.size() - 1u,
                                        "Similarity: {:.1f}%", clamped);
      *res.out = '\0';

      Typography::ScopedFont small_bold(Typography::Role::Small,
                                        Typography::Weight::Bold);
      const ImVec2 tsz = ImGui::CalcTextSize(buf.data(), res.out);
      const float min_w = std::ceil(tsz.x + 14.0f);
      const float draw_w =
          std::ceil(std::max(ImGui::GetContentRegionAvail().x, min_w));
      const float h = std::ceil(tsz.y + 6.0f);
      const ImVec2 pos = ImGui::GetCursorScreenPos();
      ImGui::Dummy(ImVec2(min_w, h));
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const ImVec2 p_min(std::floor(pos.x), std::floor(pos.y));
      const ImVec2 p_max(p_min.x + draw_w, p_min.y + h);
      const ScoreTierStyle tier = resolveScoreTierStyle(pct);
      dl->AddRectFilled(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.bg),
                        2.0f);
      dl->AddRect(p_min, p_max, ImGui::ColorConvertFloat4ToU32(tier.border),
                  2.0f);
      dl->AddText(ImVec2(std::floor(p_min.x + 6.0f),
                         std::floor(p_min.y + (h - tsz.y) * 0.5f)),
                  ImGui::ColorConvertFloat4ToU32(tier.fg), buf.data(), res.out);
    }
  }
  ImGui::EndTooltip();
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
      if (match->has_breakdown) {
        const int match_pct = toRoundedPercent(match->match_score);
        std::array<char, 80> l1{};
        *std::format_to_n(l1.data(), l1.size() - 1u,
                          "Match: {}% | Shape: {}% | Color: {}%", match_pct,
                          toRoundedPercent(match->shape_score),
                          toRoundedPercent(match->color_score))
             .out = '\0';
        std::array<char, 64> l2{};
        *std::format_to_n(
             l2.data(), l2.size() - 1u, "Class: {} ({:.2f}x)",
             resolveMatchClassLabel(ctx, *match),
             std::clamp(static_cast<double>(match->affinity_multiplier), 0.0,
                        9.99))
             .out = '\0';
        {
          Typography::ScopedFont f1(Typography::Role::Small,
                                    Typography::Weight::Bold);
          ImGui::TextColored(resolveScoreTierStyle(match_pct).fg, "%s",
                             l1.data());
        }
        {
          Typography::ScopedFont f2(Typography::Role::Small);
          ImGui::TextColored(SC::TextDim(), "%s", l2.data());
        }
      } else {
        const double clamped =
            std::clamp(static_cast<double>(match->score) * 100.0, 0.0, 100.0);
        const int pct =
            std::clamp(static_cast<int>(std::lround(clamped)), 0, 100);
        std::array<char, 48> sbuf{};
        *std::format_to_n(sbuf.data(), sbuf.size() - 1u, "Similarity: {:.1f}%",
                          clamped)
             .out = '\0';
        Typography::ScopedFont small_font(Typography::Role::Small);
        ImGui::TextColored(resolveScoreTierStyle(pct).fg, "%s", sbuf.data());
      }
    }
  }
  ImGui::EndTooltip();
}

} // namespace MapEditor::UI::Dialogs
