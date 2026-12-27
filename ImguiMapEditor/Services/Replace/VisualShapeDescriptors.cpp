#include "Services/Replace/VisualShapeDescriptors.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace MapEditor::Services::Replace {
namespace {

constexpr uint8_t kAlphaOpaqueThreshold = 10u;
constexpr size_t kStackPixelLimit = 4096u; // Up to 64x64 zero-heap
constexpr double kPi = 3.14159265358979323846;

struct PixelLab {
    float L = 0.0f;
    float A = 0.0f;
    float B = 0.0f;
    uint8_t opaque = 0u;
    uint8_t contour = 0u;
    uint8_t dark_ink = 0u;
};

const std::array<float, 256>& srgbToLinearLut() noexcept {
    static const std::array<float, 256> kLut = []() {
        std::array<float, 256> t{};
        for (size_t i = 0u; i < 256u; ++i) {
            const float c = static_cast<float>(i) / 255.0f;
            t[i] = (c <= 0.04045f) ? (c / 12.92f)
                                   : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return kLut;
}

inline void rgbToOklabFast(uint8_t r8, uint8_t g8, uint8_t b8,
                           const std::array<float, 256>& lut,
                           float& out_L, float& out_A, float& out_B) noexcept {
    const float r = lut[r8], g = lut[g8], b = lut[b8];
    const float l = std::cbrtf(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = std::cbrtf(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float s = std::cbrtf(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    out_L = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
    out_A = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
    out_B = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;
}

inline void unpackRows32(
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& mask,
    std::array<uint32_t, 32>& rows) noexcept {
    for (size_t k = 0u; k < 16u; ++k) {
        const uint64_t word = mask[k];
        rows[k * 2u] = static_cast<uint32_t>(word & 0xFFFF'FFFFu);
        rows[k * 2u + 1u] = static_cast<uint32_t>(word >> 32u);
    }
}

[[nodiscard]] inline uint16_t computeContourAndDilate(
    const std::array<uint32_t, 32>& rows,
    std::array<uint32_t, 32>& contour,
    std::array<uint32_t, 32>& dilated) noexcept {
    std::array<uint32_t, 32> horiz{};
    uint16_t contour_ones = 0u;
    for (size_t y = 0u; y < 32u; ++y) {
        const uint32_t cur = rows[y];
        const uint32_t up = (y > 0u) ? rows[y - 1u] : 0u;
        const uint32_t dn = (y < 31u) ? rows[y + 1u] : 0u;
        const uint32_t eroded = cur & up & dn & (cur << 1u) & (cur >> 1u);
        const uint32_t c = cur & ~eroded;
        contour[y] = c;
        contour_ones = static_cast<uint16_t>(contour_ones + std::popcount(c));
        horiz[y] = c | (c << 1u) | (c >> 1u);
    }
    for (size_t y = 0u; y < 32u; ++y) {
        dilated[y] = horiz[y] | (y > 0u ? horiz[y - 1u] : 0u) | (y < 31u ? horiz[y + 1u] : 0u);
    }
    return contour_ones;
}

[[nodiscard]] inline double computeMccFromCounts(double total_bits, double ones_a,
                                                 double ones_b, double tp) noexcept {
    if (ones_a <= 0.0 && ones_b <= 0.0) return 1.0;
    if (ones_a <= 0.0 || ones_b <= 0.0) return 0.0;
    if (ones_a >= total_bits && ones_b >= total_bits) return 1.0;
    if (ones_a >= total_bits || ones_b >= total_bits) {
        return std::clamp(2.0 * (std::min(ones_a, ones_b) / total_bits) - 1.0, 0.0, 1.0);
    }
    const double num = total_bits * tp - ones_a * ones_b;
    if (num <= 0.0) return 0.0;
    const double denom = std::sqrt(ones_a * (total_bits - ones_a) *
                                   ones_b * (total_bits - ones_b));
    return (denom > 0.0) ? std::clamp(num / denom, 0.0, 1.0) : 0.0;
}

void buildTightMaskBoxCoverage(
    const PixelLab* px, int w, int h, int min_x, int min_y, int bw, int bh,
    std::array<uint64_t, Domain::Replace::kTightMask16Words>& out_tight) noexcept {
    out_tight.fill(0u);
    const int side_i = std::max(bw, bh);
    if (side_i <= 0) return;
    const float side = static_cast<float>(side_i);
    const float ox = static_cast<float>(min_x) - 0.5f * (side - static_cast<float>(bw));
    const float oy = static_cast<float>(min_y) - 0.5f * (side - static_cast<float>(bh));
    const float step = side / 16.0f;
    const float thresh_area = 0.25f * step * step;

    for (int gy = 0; gy < 16; ++gy) {
        const float fy0 = oy + static_cast<float>(gy) * step;
        const float fy1 = oy + static_cast<float>(gy + 1) * step;
        const int iy0 = std::clamp(static_cast<int>(std::floor(fy0)), 0, h);
        const int iy1 = std::clamp(static_cast<int>(std::ceil(fy1)), 0, h);
        for (int gx = 0; gx < 16; ++gx) {
            const float fx0 = ox + static_cast<float>(gx) * step;
            const float fx1 = ox + static_cast<float>(gx + 1) * step;
            const int ix0 = std::clamp(static_cast<int>(std::floor(fx0)), 0, w);
            const int ix1 = std::clamp(static_cast<int>(std::ceil(fx1)), 0, w);

            float covered = 0.0f;
            for (int py = iy0; py < iy1; ++py) {
                const float oy_len =
                    std::min(static_cast<float>(py + 1), fy1) - std::max(static_cast<float>(py), fy0);
                if (oy_len <= 0.0f) continue;
                const size_t row = static_cast<size_t>(py) * static_cast<size_t>(w);
                for (int px_i = ix0; px_i < ix1; ++px_i) {
                    if (!px[row + static_cast<size_t>(px_i)].opaque) continue;
                    const float ox_len = std::min(static_cast<float>(px_i + 1), fx1) -
                                         std::max(static_cast<float>(px_i), fx0);
                    if (ox_len > 0.0f) covered += ox_len * oy_len;
                }
            }
            if (covered >= thresh_area) {
                const size_t bit = static_cast<size_t>(gy) * 16u + static_cast<size_t>(gx);
                out_tight[bit >> 6u] |= (uint64_t{1} << (bit & 63u));
            }
        }
    }
}

[[nodiscard]] int8_t computeInteriorSymmetry(const PixelLab* px, int w, int h,
                                             int min_x, int max_x,
                                             int min_y, int max_y) noexcept {
    const auto vGradL = [&](int x, int y) noexcept -> float {
        const size_t cur = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
        const bool up = (y > 0) && px[cur - static_cast<size_t>(w)].opaque != 0u;
        const bool dn = (y + 1 < h) && px[cur + static_cast<size_t>(w)].opaque != 0u;
        if (up && dn) return px[cur + static_cast<size_t>(w)].L - px[cur - static_cast<size_t>(w)].L;
        if (dn) return 2.0f * (px[cur + static_cast<size_t>(w)].L - px[cur].L);
        if (up) return 2.0f * (px[cur].L - px[cur - static_cast<size_t>(w)].L);
        return 0.0f;
    };

    double dot = 0.0, norm_sum = 0.0;
    uint32_t pairs = 0u;
    for (int y = min_y; y <= max_y; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = min_x; x <= max_x; ++x) {
            const int mx = min_x + max_x - x;
            if (x >= mx) break;
            const PixelLab& p1 = px[row + static_cast<size_t>(x)];
            const PixelLab& p2 = px[row + static_cast<size_t>(mx)];
            if (!p1.opaque || !p2.opaque) continue;
            const double a1 = p1.A, b1 = p1.B, g1 = vGradL(x, y);
            const double a2 = p2.A, b2 = p2.B, g2 = vGradL(mx, y);
            dot += a1 * a2 + b1 * b2 + g1 * g2;
            norm_sum += a1 * a1 + a2 * a2 + b1 * b1 + b2 * b2 + g1 * g1 + g2 * g2;
            ++pairs;
        }
    }
    if (pairs == 0u) return 0;
    if (norm_sum <= 1e-8) return 100;
    const double sym = std::clamp((2.0 * dot) / norm_sum, -1.0, 1.0);
    return static_cast<int8_t>(std::clamp(std::lround(sym * 100.0), -100L, 100L));
}

[[nodiscard]] uint8_t quantizeNibble(uint32_t count, int length) noexcept {
    if (length <= 0) return 0u;
    const double frac = static_cast<double>(count) / static_cast<double>(length);
    return static_cast<uint8_t>(std::clamp(std::lround(frac * 15.0), 0L, 15L));
}

} // namespace

void extractTightMaskAndShapeDescriptors(
    std::span<const uint8_t> rgba, int width, int height,
    std::array<uint64_t, Domain::Replace::kTightMask16Words>& out_tight_16x16,
    Domain::Replace::VisualShapeDescriptors& out_desc) noexcept {
    out_tight_16x16.fill(0u);
    out_desc = Domain::Replace::VisualShapeDescriptors{};
    if (width <= 0 || height <= 0) return;
    const size_t pixel_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (rgba.size() < pixel_count * 4u) return;

    std::array<PixelLab, kStackPixelLimit> stack_buf{};
    std::vector<PixelLab> heap_buf;
    PixelLab* px = stack_buf.data();
    if (pixel_count > kStackPixelLimit) {
        heap_buf.resize(pixel_count);
        px = heap_buf.data();
    }

    const auto& lut = srgbToLinearLut();
    int min_x = width, min_y = height, max_x = -1, max_y = -1;
    uint32_t fg_area = 0u;
    double sum_x = 0.0, sum_y = 0.0;

    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = 0; x < width; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            const size_t off = idx * 4u;
            if (rgba[off + 3u] <= kAlphaOpaqueThreshold) { px[idx] = PixelLab{}; continue; }
            px[idx].opaque = 1u;
            px[idx].contour = 0u;
            px[idx].dark_ink = 0u;
            rgbToOklabFast(rgba[off], rgba[off + 1u], rgba[off + 2u],
                           lut, px[idx].L, px[idx].A, px[idx].B);
            min_x = std::min(min_x, x); max_x = std::max(max_x, x);
            min_y = std::min(min_y, y); max_y = std::max(max_y, y);
            sum_x += static_cast<double>(x); sum_y += static_cast<double>(y);
            ++fg_area;
        }
    }
    if (fg_area == 0u || max_x < min_x || max_y < min_y) return;

    const int bw = max_x - min_x + 1;
    const int bh = max_y - min_y + 1;
    out_desc.bbox_x0 = static_cast<uint8_t>(std::clamp(
        std::lround((static_cast<double>(min_x) * 32.0) / static_cast<double>(width)), 0L, 32L));
    out_desc.bbox_y0 = static_cast<uint8_t>(std::clamp(
        std::lround((static_cast<double>(min_y) * 32.0) / static_cast<double>(height)), 0L, 32L));
    out_desc.bbox_w = static_cast<uint8_t>(std::clamp(
        std::lround((static_cast<double>(bw) * 32.0) / static_cast<double>(width)), 1L, 32L));
    out_desc.bbox_h = static_cast<uint8_t>(std::clamp(
        std::lround((static_cast<double>(bh) * 32.0) / static_cast<double>(height)), 1L, 32L));
    const double bbox_area = static_cast<double>(bw) * static_cast<double>(bh);
    out_desc.bbox_fill = static_cast<uint8_t>(std::clamp(
        std::lround((255.0 * static_cast<double>(fg_area)) / bbox_area), 0L, 255L));

    buildTightMaskBoxCoverage(px, width, height, min_x, min_y, bw, bh, out_tight_16x16);

    uint32_t mirror_tp = 0u;
    for (int y = min_y; y <= max_y; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = min_x; x <= max_x; ++x) {
            if (px[row + static_cast<size_t>(x)].opaque &&
                px[row + static_cast<size_t>(min_x + max_x - x)].opaque) {
                ++mirror_tp;
            }
        }
    }
    if (static_cast<double>(fg_area) >= bbox_area) {
        out_desc.sym_mcc = 100;
    } else {
        const double n = static_cast<double>(fg_area);
        const double denom = n * (bbox_area - n);
        const double phi = denom > 0.0
            ? std::clamp((bbox_area * static_cast<double>(mirror_tp) - n * n) / denom, -1.0, 1.0)
            : 0.0;
        out_desc.sym_mcc = static_cast<int8_t>(std::clamp(std::lround(phi * 100.0), -100L, 100L));
    }

    out_desc.interior_sym =
        computeInteriorSymmetry(px, width, height, min_x, max_x, min_y, max_y);

    float interior_L_sum = 0.0f, all_L_sum = 0.0f;
    uint32_t interior_count = 0u, contour_count = 0u;
    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = 0; x < width; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (!px[idx].opaque) continue;
            all_L_sum += px[idx].L;
            const bool is_contour = (x == 0 || x == width - 1 || y == 0 || y == height - 1) ||
                                    !px[idx - 1u].opaque || !px[idx + 1u].opaque ||
                                    !px[idx - static_cast<size_t>(width)].opaque ||
                                    !px[idx + static_cast<size_t>(width)].opaque;
            if (is_contour) { px[idx].contour = 1u; ++contour_count; }
            else { interior_L_sum += px[idx].L; ++interior_count; }
        }
    }

    const float mean_int_L = interior_count > 0u
        ? (interior_L_sum / static_cast<float>(interior_count))
        : (all_L_sum / static_cast<float>(fg_area));

    uint32_t dark_ink_count = 0u;
    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = 0; x < width; ++x) {
            const size_t idx = row + static_cast<size_t>(x);
            if (!px[idx].contour || px[idx].L >= 0.28f) continue;
            float max_int_L = -1.0f;
            bool has_int_nbr = false;
            for (int dy = -1; dy <= 1; ++dy) {
                const int ny = y + dy;
                if (ny < 0 || ny >= height) continue;
                const size_t nrow = static_cast<size_t>(ny) * static_cast<size_t>(width);
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int nx = x + dx;
                    if (nx < 0 || nx >= width) continue;
                    const PixelLab& nbr = px[nrow + static_cast<size_t>(nx)];
                    if (nbr.opaque && !nbr.contour) {
                        has_int_nbr = true;
                        max_int_L = std::max(max_int_L, nbr.L);
                    }
                }
            }
            if ((has_int_nbr && (px[idx].L + 0.08f < max_int_L)) ||
                (px[idx].L < 0.15f && mean_int_L > 0.30f)) {
                px[idx].dark_ink = 1u;
                ++dark_ink_count;
            }
        }
    }

    out_desc.dark_outline_ratio = contour_count > 0u
        ? static_cast<uint8_t>(std::clamp(
              std::lround((255.0 * static_cast<double>(dark_ink_count)) /
                          static_cast<double>(contour_count)), 0L, 255L))
        : uint8_t{0u};

    uint32_t seam_n = 0u, seam_s = 0u, seam_e = 0u, seam_w = 0u;
    const size_t last_row = static_cast<size_t>(height - 1) * static_cast<size_t>(width);
    for (int x = 0; x < width; ++x) {
        if (px[static_cast<size_t>(x)].opaque && !px[static_cast<size_t>(x)].dark_ink) ++seam_n;
        if (px[last_row + static_cast<size_t>(x)].opaque &&
            !px[last_row + static_cast<size_t>(x)].dark_ink) ++seam_s;
    }
    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        if (px[row].opaque && !px[row].dark_ink) ++seam_w;
        if (px[row + static_cast<size_t>(width - 1)].opaque &&
            !px[row + static_cast<size_t>(width - 1)].dark_ink) ++seam_e;
    }
    out_desc.seamless_edge_nsew = static_cast<uint16_t>(
        static_cast<uint16_t>(quantizeNibble(seam_n, width)) |
        static_cast<uint16_t>(quantizeNibble(seam_s, width) << 4u) |
        static_cast<uint16_t>(quantizeNibble(seam_e, height) << 8u) |
        static_cast<uint16_t>(quantizeNibble(seam_w, height) << 12u));

    const double cx = sum_x / static_cast<double>(fg_area);
    const double cy = sum_y / static_cast<double>(fg_area);
    double mu20 = 0.0, mu02 = 0.0, mu11 = 0.0;
    for (int y = min_y; y <= max_y; ++y) {
        const double dy = static_cast<double>(y) - cy;
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = min_x; x <= max_x; ++x) {
            if (!px[row + static_cast<size_t>(x)].opaque) continue;
            const double dx = static_cast<double>(x) - cx;
            mu20 += dx * dx; mu02 += dy * dy; mu11 += dx * dy;
        }
    }
    const double trace = mu20 + mu02, diff = mu20 - mu02;
    const double disc = std::sqrt(diff * diff + 4.0 * mu11 * mu11);
    const double l1 = 0.5 * (trace + disc), l2 = std::max(0.0, 0.5 * (trace - disc));
    const double elong = (l1 > 1e-6) ? std::clamp(1.0 - std::sqrt(l2 / l1), 0.0, 1.0) : 0.0;
    out_desc.elongation = static_cast<uint8_t>(std::clamp(std::lround(elong * 255.0), 0L, 255L));
    if (elong >= 0.05) {
        double deg = 0.5 * std::atan2(2.0 * mu11, diff) * (180.0 / kPi);
        if (deg < 0.0) deg += 180.0;
        if (deg >= 180.0) deg -= 180.0;
        out_desc.orientation_bin = static_cast<uint8_t>(
            std::clamp(static_cast<long>(std::floor(deg)), 0L, 179L));
    }
}

uint64_t calculateTightForegroundDHash(std::span<const uint8_t> rgba,
                                       int width, int height) noexcept {
    if (width <= 0 || height <= 0 ||
        rgba.size() < static_cast<size_t>(width) * static_cast<size_t>(height) * 4u) {
        return 0u;
    }
    int min_x = width, min_y = height, max_x = -1, max_y = -1;
    double global_sum = 0.0;
    uint32_t global_cnt = 0u;
    for (int y = 0; y < height; ++y) {
        const size_t row = static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = 0; x < width; ++x) {
            const size_t off = (row + static_cast<size_t>(x)) * 4u;
            if (rgba[off + 3u] <= kAlphaOpaqueThreshold) continue;
            min_x = std::min(min_x, x); max_x = std::max(max_x, x);
            min_y = std::min(min_y, y); max_y = std::max(max_y, y);
            global_sum += 0.299 * rgba[off] + 0.587 * rgba[off + 1u] + 0.114 * rgba[off + 2u];
            ++global_cnt;
        }
    }
    if (global_cnt == 0u || max_x < min_x || max_y < min_y) return 0u;

    const double global_mean = global_sum / static_cast<double>(global_cnt);
    const int bw = max_x - min_x + 1, bh = max_y - min_y + 1;
    const float cell_w = static_cast<float>(bw) / 9.0f;
    const float cell_h = static_cast<float>(bh) / 8.0f;
    std::array<double, 72> gray_9x8{};
    std::array<uint8_t, 72> has_fg{};

    for (int y = 0; y < 8; ++y) {
        const int sy0 = min_y + std::clamp(static_cast<int>(static_cast<float>(y) * cell_h), 0, bh - 1);
        const int sy1 = min_y + std::clamp(
            std::max(sy0 - min_y + 1, static_cast<int>(static_cast<float>(y + 1) * cell_h)),
            sy0 - min_y + 1, bh);
        for (int x = 0; x < 9; ++x) {
            const int sx0 = min_x + std::clamp(static_cast<int>(static_cast<float>(x) * cell_w), 0, bw - 1);
            const int sx1 = min_x + std::clamp(
                std::max(sx0 - min_x + 1, static_cast<int>(static_cast<float>(x + 1) * cell_w)),
                sx0 - min_x + 1, bw);
            double sum = 0.0;
            uint32_t cnt = 0u;
            for (int py = sy0; py < sy1; ++py) {
                const size_t row = static_cast<size_t>(py) * static_cast<size_t>(width);
                for (int px_i = sx0; px_i < sx1; ++px_i) {
                    const size_t off = (row + static_cast<size_t>(px_i)) * 4u;
                    if (rgba[off + 3u] <= kAlphaOpaqueThreshold) continue;
                    sum += 0.299 * rgba[off] + 0.587 * rgba[off + 1u] + 0.114 * rgba[off + 2u];
                    ++cnt;
                }
            }
            const size_t idx = static_cast<size_t>(y) * 9u + static_cast<size_t>(x);
            if (cnt > 0u) { gray_9x8[idx] = sum / static_cast<double>(cnt); has_fg[idx] = 1u; }
        }
    }

    for (int y = 0; y < 8; ++y) {
        const size_t rbase = static_cast<size_t>(y) * 9u;
        for (int x = 0; x < 9; ++x) {
            if (has_fg[rbase + static_cast<size_t>(x)]) continue;
            double fill = global_mean;
            for (int d = 1; d < 9; ++d) {
                if (x - d >= 0 && has_fg[rbase + static_cast<size_t>(x - d)]) {
                    fill = gray_9x8[rbase + static_cast<size_t>(x - d)]; break;
                }
                if (x + d < 9 && has_fg[rbase + static_cast<size_t>(x + d)]) {
                    fill = gray_9x8[rbase + static_cast<size_t>(x + d)]; break;
                }
            }
            gray_9x8[rbase + static_cast<size_t>(x)] = fill;
        }
    }

    uint64_t hash = 0u;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const size_t base = static_cast<size_t>(y) * 9u + static_cast<size_t>(x);
            if (gray_9x8[base] > gray_9x8[base + 1u] + 1e-6) {
                hash |= (uint64_t{1} << (static_cast<size_t>(y) * 8u + static_cast<size_t>(x)));
            }
        }
    }
    return hash;
}

float maxSeamlessEdgeFraction(uint16_t seamless_edge_nsew) noexcept {
    const uint8_t mx = std::max({
        static_cast<uint8_t>(seamless_edge_nsew & 0xFu),
        static_cast<uint8_t>((seamless_edge_nsew >> 4u) & 0xFu),
        static_cast<uint8_t>((seamless_edge_nsew >> 8u) & 0xFu),
        static_cast<uint8_t>((seamless_edge_nsew >> 12u) & 0xFu),
    });
    return static_cast<float>(mx) / 15.0f;
}

CanonicalContour32 precomputeCanonicalContour(
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& canonical_mask_32x32,
    const std::array<uint64_t, Domain::Replace::kTightMask16Words>& tight_mask_16x16,
    const Domain::Replace::VisualShapeDescriptors& shape_desc) noexcept {
    CanonicalContour32 out;
    unpackRows32(canonical_mask_32x32, out.mask_rows);
    for (const uint64_t word : canonical_mask_32x32) {
        out.mask_ones = static_cast<uint16_t>(out.mask_ones + std::popcount(word));
    }
    out.contour_ones =
        computeContourAndDilate(out.mask_rows, out.contour_rows, out.dilated_contour_rows);
    for (const uint64_t word : tight_mask_16x16) {
        out.tight_ones = static_cast<uint16_t>(out.tight_ones + std::popcount(word));
    }
    out.seamless_edge_max = maxSeamlessEdgeFraction(shape_desc.seamless_edge_nsew);
    return out;
}

double computeCanonicalMcc32(
    const CanonicalContour32& src,
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& tgt_mask) noexcept {
    uint32_t tgt_ones = 0u, tp = 0u;
    for (size_t k = 0u; k < 16u; ++k) {
        const uint64_t sw = static_cast<uint64_t>(src.mask_rows[k * 2u]) |
                            (static_cast<uint64_t>(src.mask_rows[k * 2u + 1u]) << 32u);
        const uint64_t tw = tgt_mask[k];
        tgt_ones += static_cast<uint32_t>(std::popcount(tw));
        tp += static_cast<uint32_t>(std::popcount(sw & tw));
    }
    return computeMccFromCounts(1024.0, src.mask_ones, tgt_ones, tp);
}

double computeTightMcc16(
    const std::array<uint64_t, Domain::Replace::kTightMask16Words>& src_tight,
    uint16_t src_ones,
    const std::array<uint64_t, Domain::Replace::kTightMask16Words>& tgt_tight) noexcept {
    uint32_t tgt_ones = 0u, tp = 0u;
    for (size_t k = 0u; k < Domain::Replace::kTightMask16Words; ++k) {
        tgt_ones += static_cast<uint32_t>(std::popcount(tgt_tight[k]));
        tp += static_cast<uint32_t>(std::popcount(src_tight[k] & tgt_tight[k]));
    }
    return computeMccFromCounts(256.0, src_ones, tgt_ones, tp);
}

double computeContourDice32Calibrated(
    const CanonicalContour32& src,
    const std::array<uint64_t, Domain::Replace::kCanonicalMaskWords>& tgt_mask) noexcept {
    std::array<uint32_t, 32> tgt_rows{}, tgt_contour{}, tgt_dilated{};
    unpackRows32(tgt_mask, tgt_rows);
    const uint16_t tgt_ones = computeContourAndDilate(tgt_rows, tgt_contour, tgt_dilated);
    const uint32_t total = static_cast<uint32_t>(src.contour_ones) + static_cast<uint32_t>(tgt_ones);
    if (total == 0u) return 0.0;

    uint32_t hit_src = 0u, hit_tgt = 0u;
    for (size_t y = 0u; y < 32u; ++y) {
        hit_src += static_cast<uint32_t>(std::popcount(src.contour_rows[y] & tgt_dilated[y]));
        hit_tgt += static_cast<uint32_t>(std::popcount(tgt_contour[y] & src.dilated_contour_rows[y]));
    }
    const double raw = static_cast<double>(hit_src + hit_tgt) / static_cast<double>(total);
    return std::clamp((raw - 0.15) / 0.85, 0.0, 1.0);
}

double computeShapeDescriptorCompatibility(
    const Domain::Replace::VisualShapeDescriptors& src,
    const Domain::Replace::VisualShapeDescriptors& tgt) noexcept {
    const double sym_diff =
        std::abs(static_cast<double>(src.sym_mcc) - static_cast<double>(tgt.sym_mcc)) / 100.0;
    const double int_diff =
        std::abs(static_cast<double>(src.interior_sym) - static_cast<double>(tgt.interior_sym)) / 100.0;
    const double gate_sym = std::clamp(1.0 - 0.38 * sym_diff - 0.10 * int_diff, 0.50, 1.0);

    const double out_diff =
        std::abs(static_cast<double>(src.dark_outline_ratio) -
                 static_cast<double>(tgt.dark_outline_ratio)) / 255.0;
    auto edgeDiff = [&](unsigned shift) noexcept -> double {
        const int a = static_cast<int>((src.seamless_edge_nsew >> shift) & 0xFu);
        const int b = static_cast<int>((tgt.seamless_edge_nsew >> shift) & 0xFu);
        return static_cast<double>(std::abs(a - b));
    };
    const double seam_diff = (edgeDiff(0u) + edgeDiff(4u) + edgeDiff(8u) + edgeDiff(12u)) / 60.0;
    const double gate_edge = std::clamp(1.0 - 0.28 * out_diff - 0.32 * seam_diff, 0.55, 1.0);

    const double bfill_diff =
        std::abs(static_cast<double>(src.bbox_fill) - static_cast<double>(tgt.bbox_fill)) / 255.0;
    const double elong_a = static_cast<double>(src.elongation) / 255.0;
    const double elong_b = static_cast<double>(tgt.elongation) / 255.0;
    const double elong_diff = std::abs(elong_a - elong_b);
    const double ang_w = std::clamp((std::min(elong_a, elong_b) - 0.25) / 0.35, 0.0, 1.0);
    const int ang_raw = std::abs(static_cast<int>(src.orientation_bin) -
                                 static_cast<int>(tgt.orientation_bin));
    const double ang_diff = static_cast<double>(std::min(ang_raw, 180 - ang_raw)) / 90.0;
    const double gate_geom = std::clamp(
        1.0 - 0.35 * bfill_diff - 0.25 * elong_diff - 0.20 * ang_w * ang_diff, 0.60, 1.0);

    return std::clamp(gate_sym * gate_edge * gate_geom, 0.35, 1.0);
}

} // namespace MapEditor::Services::Replace
