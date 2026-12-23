#include "AutoborderFootprintOps.h"

#include "Brushes/Core/IBrush.h"
#include "Utils/HashUtils.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <queue>
#include <utility>

namespace MapEditor::Services::Autoborder {
namespace {

constexpr float kTwoPi = 6.28318530717958647692f;
constexpr int64_t kMaxGridSpan = 512;
constexpr std::array<std::pair<int32_t, int32_t>, 4> kCardinal4{{{0, -1}, {-1, 0}, {1, 0}, {0, 1}}};

[[nodiscard]] uint32_t hashGridCell(int64_t cx, int64_t cy, int32_t z, uint32_t seed) noexcept {
  uint32_t h = Utils::kFnvOffsetBasis ^ seed;
  Utils::mixSeed(h, static_cast<uint32_t>(cx) * 0x9E3779B1u);
  Utils::mixSeed(h, static_cast<uint32_t>(cy) * 0x85EBCA77u);
  Utils::mixSeed(h, static_cast<uint32_t>(z) * 0xC2B2AE3Du);
  h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
  return h;
}
[[nodiscard]] float hashToUnitFloat(uint32_t h) noexcept { return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x01000000u); }
[[nodiscard]] float smoothStep(float t) noexcept { return t * t * (3.0f - 2.0f * t); }
[[nodiscard]] float sampleValueNoise2DFloat(float wx, float wy, int32_t z, uint32_t seed, float cellSize) noexcept {
  const float inv = 1.0f / std::max(1.0f, cellSize), fx = wx * inv, fy = wy * inv;
  const int64_t gx = static_cast<int64_t>(std::floor(fx)), gy = static_cast<int64_t>(std::floor(fy));
  const float ux = smoothStep(fx - static_cast<float>(gx)), uy = smoothStep(fy - static_cast<float>(gy));
  const float v00 = hashToUnitFloat(hashGridCell(gx, gy, z, seed));
  const float v10 = hashToUnitFloat(hashGridCell(gx + 1, gy, z, seed));
  const float v01 = hashToUnitFloat(hashGridCell(gx, gy + 1, z, seed));
  const float v11 = hashToUnitFloat(hashGridCell(gx + 1, gy + 1, z, seed));
  const float top = v00 + (v10 - v00) * ux;
  return top + ((v01 + (v11 - v01) * ux) - top) * uy;
}
[[nodiscard]] float sampleRidgedNoise(float wx, float wy, int32_t z, uint32_t seed, float cellSize) noexcept {
  return 1.0f - 2.0f * std::abs(sampleValueNoise2DFloat(wx, wy, z, seed, cellSize) - 0.5f);
}

struct FlatMask {
  int32_t minX = 0, minY = 0;
  size_t w = 0, h = 0;
  int16_t z = 0;
  std::vector<uint8_t> data;
  [[nodiscard]] bool inBounds(int64_t x, int64_t y) const noexcept {
    return x >= minX && y >= minY && x < static_cast<int64_t>(minX) + static_cast<int64_t>(w) &&
           y < static_cast<int64_t>(minY) + static_cast<int64_t>(h);
  }
  [[nodiscard]] size_t idx(int32_t x, int32_t y) const noexcept {
    return static_cast<size_t>(static_cast<int64_t>(y) - minY) * w + static_cast<size_t>(static_cast<int64_t>(x) - minX);
  }
  [[nodiscard]] bool getXY(int64_t x, int64_t y) const noexcept {
    return inBounds(x, y) && data[idx(static_cast<int32_t>(x), static_cast<int32_t>(y))] != 0u;
  }
  [[nodiscard]] bool getCell(size_t cx, size_t cy) const noexcept { return cx < w && cy < h && data[cy * w + cx] != 0u; }
  [[nodiscard]] int countCardinal(size_t cx, size_t cy) const noexcept {
    return (cy > 0 && data[(cy - 1) * w + cx] != 0u) + (cy + 1 < h && data[(cy + 1) * w + cx] != 0u) +
           (cx > 0 && data[cy * w + (cx - 1)] != 0u) + (cx + 1 < w && data[cy * w + (cx + 1)] != 0u);
  }
};

void fillEnclosedHoles(FlatMask &active, const FlatMask &input) {
  if (active.w == 0 || active.h == 0 || active.w > static_cast<size_t>(kMaxGridSpan) || active.h > static_cast<size_t>(kMaxGridSpan)) return;
  const size_t gw = active.w + 2, gh = active.h + 2;
  std::vector<uint8_t> vis(gw * gh, 0u);
  for (size_t y = 0; y < active.h; ++y)
    for (size_t x = 0; x < active.w; ++x)
      if (active.data[y * active.w + x] != 0u) vis[(y + 1) * gw + (x + 1)] = 1u;
  std::queue<std::pair<size_t, size_t>> q;
  vis[0] = 2u; q.emplace(size_t{0}, size_t{0});
  while (!q.empty()) {
    const auto [gx, gy] = q.front(); q.pop();
    for (const auto &[dx, dy] : kCardinal4) {
      const int64_t nx = static_cast<int64_t>(gx) + dx, ny = static_cast<int64_t>(gy) + dy;
      if (nx < 0 || ny < 0 || static_cast<size_t>(nx) >= gw || static_cast<size_t>(ny) >= gh) continue;
      if (uint8_t &c = vis[static_cast<size_t>(ny) * gw + static_cast<size_t>(nx)]; c == 0u) {
        c = 2u; q.emplace(static_cast<size_t>(nx), static_cast<size_t>(ny));
      }
    }
  }
  for (size_t y = 0; y < active.h; ++y)
    for (size_t x = 0; x < active.w; ++x)
      if (vis[(y + 1) * gw + (x + 1)] == 0u && input.data[y * active.w + x] != 0u) active.data[y * active.w + x] = 1u;
}

void keepConnectedComponent(FlatMask &active, const Domain::Position &center) {
  const size_t total = active.w * active.h;
  if (total == 0) return;
  auto bfs = [&](size_t sx, size_t sy, std::vector<uint8_t> &vis, std::vector<size_t> &comp) {
    comp.clear();
    std::queue<std::pair<size_t, size_t>> q;
    const size_t start = sy * active.w + sx;
    vis[start] = 1u; comp.push_back(start); q.emplace(sx, sy);
    while (!q.empty()) {
      const auto [cx, cy] = q.front(); q.pop();
      for (const auto &[dx, dy] : kCardinal4) {
        const int64_t nx = static_cast<int64_t>(cx) + dx, ny = static_cast<int64_t>(cy) + dy;
        if (nx < 0 || ny < 0 || static_cast<size_t>(nx) >= active.w || static_cast<size_t>(ny) >= active.h) continue;
        const size_t nIdx = static_cast<size_t>(ny) * active.w + static_cast<size_t>(nx);
        if (active.data[nIdx] != 0u && vis[nIdx] == 0u) {
          vis[nIdx] = 1u; comp.push_back(nIdx); q.emplace(static_cast<size_t>(nx), static_cast<size_t>(ny));
        }
      }
    }
  };
  if (active.getXY(center.x, center.y)) {
    std::vector<uint8_t> vis(total, 0u), out(total, 0u);
    std::vector<size_t> comp;
    bfs(static_cast<size_t>(static_cast<int64_t>(center.x) - active.minX),
        static_cast<size_t>(static_cast<int64_t>(center.y) - active.minY), vis, comp);
    for (size_t i : comp) out[i] = 1u;
    active.data.swap(out);
    return;
  }
  std::vector<uint8_t> vis(total, 0u), bestOut(total, 0u);
  std::vector<size_t> comp, bestComp;
  for (size_t y = 0; y < active.h; ++y)
    for (size_t x = 0; x < active.w; ++x)
      if (const size_t i = y * active.w + x; active.data[i] != 0u && vis[i] == 0u) {
        bfs(x, y, vis, comp);
        if (comp.size() > bestComp.size()) bestComp = comp;
      }
  for (size_t i : bestComp) bestOut[i] = 1u;
  active.data.swap(bestOut);
}

[[nodiscard]] bool has2x2(const FlatMask &m, size_t ax, size_t ay) noexcept {
  return ax + 1 < m.w && ay + 1 < m.h && m.getCell(ax, ay) && m.getCell(ax + 1, ay) &&
         m.getCell(ax, ay + 1) && m.getCell(ax + 1, ay + 1);
}

[[nodiscard]] std::vector<uint8_t> open2x2(const FlatMask &m) {
  std::vector<uint8_t> out(m.w * m.h, 0u);
  for (size_t y = 0; y < m.h; ++y)
    for (size_t x = 0; x < m.w; ++x)
      if (m.data[y * m.w + x] != 0u &&
          (has2x2(m, x, y) || (x > 0 && has2x2(m, x - 1, y)) ||
           (y > 0 && has2x2(m, x, y - 1)) || (x > 0 && y > 0 && has2x2(m, x - 1, y - 1))))
        out[y * m.w + x] = 1u;
  return out;
}

void insertBest2x2Center(FlatMask &target, const FlatMask &input, const std::vector<uint8_t> &pref,
                          const Domain::Position &center, const std::vector<float> *scores) {
  if (!input.inBounds(center.x, center.y)) return;
  const size_t cx = static_cast<size_t>(static_cast<int64_t>(center.x) - input.minX);
  const size_t cy = static_cast<size_t>(static_cast<int64_t>(center.y) - input.minY);
  bool found = false;
  int bestPref = -1;
  float bestScore = -std::numeric_limits<float>::infinity();
  size_t bestAx = 0, bestAy = 0;
  for (int oy = -1; oy <= 0; ++oy)
    for (int ox = -1; ox <= 0; ++ox) {
      const int64_t ax64 = static_cast<int64_t>(cx) + ox, ay64 = static_cast<int64_t>(cy) + oy;
      if (ax64 < 0 || ay64 < 0) continue;
      const size_t ax = static_cast<size_t>(ax64), ay = static_cast<size_t>(ay64);
      if (!has2x2(input, ax, ay)) continue;
      int pCount = 0; float sSum = 0.0f;
      for (size_t dy = 0; dy <= 1; ++dy)
        for (size_t dx = 0; dx <= 1; ++dx) {
          const size_t bi = (ay + dy) * input.w + (ax + dx);
          if (pref[bi] != 0u) ++pCount;
          if (scores) sSum += (*scores)[bi];
        }
      if (!found || pCount > bestPref || (pCount == bestPref && sSum > bestScore)) {
        found = true; bestPref = pCount; bestScore = sSum; bestAx = ax; bestAy = ay;
      }
    }
  if (!found) return;
  for (size_t dy = 0; dy <= 1; ++dy)
    for (size_t dx = 0; dx <= 1; ++dx)
      target.data[(bestAy + dy) * target.w + (bestAx + dx)] = 1u;
}

void cleanupMorphology2x2(FlatMask &active, const FlatMask &input, const Domain::Position &center,
                           size_t maxAllowed, const std::vector<float> *scores) {
  auto countActive = [](const std::vector<uint8_t> &d) noexcept {
    size_t c = 0; for (uint8_t v : d) c += (v != 0u ? 1u : 0u); return c;
  };
  const std::vector<uint8_t> pref = active.data;
  FlatMask opened = active;
  opened.data = open2x2(active);
  if (!opened.getXY(center.x, center.y)) insertBest2x2Center(opened, input, pref, center, scores);
  if (!opened.getXY(center.x, center.y)) return;
  keepConnectedComponent(opened, center);
  size_t curCount = countActive(opened.data);
  bool closedAny = false;
  std::vector<size_t> cands;
  while (curCount < maxAllowed) {
    cands.clear();
    for (size_t y = 0; y < opened.h; ++y)
      for (size_t x = 0; x < opened.w; ++x)
        if (const size_t i = y * opened.w + x; input.data[i] != 0u && opened.data[i] == 0u && opened.countCardinal(x, y) >= 3)
          cands.push_back(i);
    if (cands.empty()) break;
    for (size_t i : cands) { if (curCount >= maxAllowed) break; opened.data[i] = 1u; ++curCount; closedAny = true; }
  }
  if (closedAny) {
    FlatMask reopened = opened;
    reopened.data = open2x2(opened);
    if (!reopened.getXY(center.x, center.y)) insertBest2x2Center(reopened, input, opened.data, center, scores);
    if (reopened.getXY(center.x, center.y)) { keepConnectedComponent(reopened, center); opened = std::move(reopened); }
  }
  active = std::move(opened);
}

void applyAnchorGridFeathering(FlatMask &active, const FlatMask &input, const Domain::Position &centerTile,
                               size_t inputCount, int64_t maxSpan, uint32_t seed, float clampedStrength,
                               int clampedScale) {
  const size_t aw = input.w > 1 ? input.w - 1 : 0, ah = input.h > 1 ? input.h - 1 : 0;
  const size_t aTotal = aw * ah;
  std::vector<uint8_t> aValid(aTotal, 0u), aActive(aTotal, 0u), aComp(aTotal, 0u);
  std::vector<float> aScore(aTotal, -std::numeric_limits<float>::infinity());
  size_t validCount = 0;
  for (size_t ay = 0; ay < ah; ++ay)
    for (size_t ax = 0; ax < aw; ++ax)
      if (has2x2(input, ax, ay)) { aValid[ay * aw + ax] = 1u; ++validCount; }
  if (validCount == 0) { active.data = input.data; keepConnectedComponent(active, centerTile); return; }

  const float acx = 0.5f * static_cast<float>(aw - 1), acy = 0.5f * static_cast<float>(ah - 1);
  const float arx = std::max(acx, 0.5f), ary = std::max(acy, 0.5f);
  const int64_t tcx = static_cast<int64_t>(centerTile.x) - input.minX;
  const int64_t tcy = static_cast<int64_t>(centerTile.y) - input.minY;
  size_t cax = 0, cay = 0; bool foundContain = false;
  float bestDist = std::numeric_limits<float>::infinity();
  for (size_t ay = 0; ay < ah; ++ay)
    for (size_t ax = 0; ax < aw; ++ax) {
      if (aValid[ay * aw + ax] == 0u) continue;
      const bool contains = (tcx == static_cast<int64_t>(ax) || tcx == static_cast<int64_t>(ax) + 1) &&
                            (tcy == static_cast<int64_t>(ay) || tcy == static_cast<int64_t>(ay) + 1);
      const float dx = static_cast<float>(ax) - acx, dy = static_cast<float>(ay) - acy, d = dx * dx + dy * dy;
      if ((contains && !foundContain) || (contains == foundContain && d < bestDist)) {
        foundContain = contains; bestDist = d; cax = ax; cay = ay;
      }
    }

  const size_t wIdx = static_cast<size_t>(clampedScale - 1);
  static constexpr std::array<float, 4> kWaveMult{0.14f, 0.24f, 0.38f, 0.56f};
  static constexpr std::array<float, 4> kMinCell{1.0f, 1.6f, 2.2f, 3.0f};
  static constexpr std::array<float, 4> kFineW{0.78f, 0.52f, 0.28f, 0.12f};
  static constexpr std::array<float, 4> kLobeAmp{0.18f, 0.34f, 0.50f, 0.68f};
  static constexpr std::array<float, 4> kNoiseAmp{0.78f, 0.68f, 0.58f, 0.48f};
  const float baseCell = std::max(kMinCell[wIdx], static_cast<float>(maxSpan) * kWaveMult[wIdx]);
  const float fineCell = std::max(1.0f, baseCell * 0.45f), warpAmp = baseCell * (0.45f + 0.35f * clampedStrength);
  const float wFine = kFineW[wIdx], wBroad = 1.0f - wFine, normW = std::hypot(wBroad, wFine);
  const float ang0 = hashToUnitFloat(hashGridCell(0, 0, 0, seed ^ 0x13579BDFu)) * kTwoPi;
  const float ca = std::cos(ang0), sa = std::sin(ang0), stretch = 1.0f + 0.40f * clampedStrength;
  const float p2 = hashToUnitFloat(hashGridCell(1, 0, 0, seed ^ 0x5A6B7C8Du)) * kTwoPi;
  const float p3 = hashToUnitFloat(hashGridCell(0, 1, 0, seed ^ 0x9E8D7C6Bu)) * kTwoPi;
  const float p4 = hashToUnitFloat(hashGridCell(1, 1, 0, seed ^ 0x2468ACE1u)) * kTwoPi;
  const float maxAnchorR = std::hypot(1.0f, 1.0f) * stretch, shapeBlend = std::min(1.0f, clampedStrength * 2.5f);
  const float baseR = maxAnchorR + ((0.88f - 0.30f * clampedStrength) - maxAnchorR) * shapeBlend;

  for (size_t ay = 0; ay < ah; ++ay)
    for (size_t ax = 0; ax < aw; ++ax) {
      const size_t ai = ay * aw + ax;
      if (aValid[ai] == 0u) continue;
      const float lx0 = static_cast<float>(ax) - acx;
      const float ly0 = static_cast<float>(ay) - acy;
      const float nx = lx0 / arx, ny = ly0 / ary;
      const float r = std::hypot(nx * ca + ny * sa, (-nx * sa + ny * ca) * stretch);
      const float lx = lx0 + (sampleValueNoise2DFloat(lx0, ly0, 0, seed ^ 0x3C6EF372u, baseCell) - 0.5f) * warpAmp;
      const float ly = ly0 + (sampleValueNoise2DFloat(lx0, ly0, 0, seed ^ 0xBB67AE85u, baseCell) - 0.5f) * warpAmp;
      const float n1 = (sampleValueNoise2DFloat(lx, ly, 0, seed ^ 0x1F2E3D4Cu, baseCell) - 0.5f) * 2.0f;
      const float n2 = (sampleValueNoise2DFloat(lx, ly, 0, seed ^ 0x9E3779B9u, fineCell) - 0.5f) * 2.0f;
      const float nComb = (wBroad * n1 + wFine * n2) / normW, ang = std::atan2(ny, nx);
      const float lobe = 0.45f * std::cos(2.0f * ang + p2) + 0.35f * std::cos(3.0f * ang + p3) + 0.20f * std::cos(4.0f * ang + p4);
      aScore[ai] = std::max(0.18f, baseR + (kNoiseAmp[wIdx] * nComb + kLobeAmp[wIdx] * lobe) * clampedStrength) - r;
      if (aScore[ai] >= 0.0f) aActive[ai] = 1u;
    }

  const size_t cIdx = cay * aw + cax;
  aActive[cIdx] = 1u; aComp[cIdx] = 1u;
  std::queue<std::pair<size_t, size_t>> q;
  q.emplace(cax, cay);
  size_t compCount = 1;
  while (!q.empty()) {
    const auto [ax, ay] = q.front(); q.pop();
    for (const auto &[dx, dy] : kCardinal4) {
      const int64_t nx = static_cast<int64_t>(ax) + dx, ny = static_cast<int64_t>(ay) + dy;
      if (nx < 0 || ny < 0 || static_cast<size_t>(nx) >= aw || static_cast<size_t>(ny) >= ah) continue;
      if (const size_t ni = static_cast<size_t>(ny) * aw + static_cast<size_t>(nx); aActive[ni] != 0u && aComp[ni] == 0u) {
        aComp[ni] = 1u; ++compCount; q.emplace(static_cast<size_t>(nx), static_cast<size_t>(ny));
      }
    }
  }
  const size_t minAnchors = std::min(validCount, std::max<size_t>(2u, static_cast<size_t>(
      std::lround(static_cast<double>(validCount) * (0.28 - 0.12 * clampedStrength)))));
  if (compCount < minAnchors) {
    std::vector<uint8_t> inFrontier(aTotal, 0u);
    std::vector<size_t> frontier;
    auto pushNeighbors = [&](size_t ai) {
      const size_t ax = ai % aw, ay = ai / aw;
      for (const auto &[dx, dy] : kCardinal4) {
        const int64_t nx = static_cast<int64_t>(ax) + dx, ny = static_cast<int64_t>(ay) + dy;
        if (nx < 0 || ny < 0 || static_cast<size_t>(nx) >= aw || static_cast<size_t>(ny) >= ah) continue;
        const size_t ni = static_cast<size_t>(ny) * aw + static_cast<size_t>(nx);
        if (aValid[ni] != 0u && aComp[ni] == 0u && inFrontier[ni] == 0u) {
          inFrontier[ni] = 1u; frontier.push_back(ni);
        }
      }
    };
    for (size_t i = 0; i < aTotal; ++i) if (aComp[i] != 0u) pushNeighbors(i);
    while (compCount < minAnchors && !frontier.empty()) {
      size_t bestPos = 0;
      for (size_t k = 1; k < frontier.size(); ++k) {
        const size_t ci = frontier[k], bi = frontier[bestPos];
        if (aScore[ci] > aScore[bi] || (aScore[ci] == aScore[bi] && ci < bi)) bestPos = k;
      }
      const size_t bestAi = frontier[bestPos];
      frontier[bestPos] = frontier.back(); frontier.pop_back();
      aComp[bestAi] = 1u; ++compCount; pushNeighbors(bestAi);
    }
  }
  for (size_t ay = 0; ay < ah; ++ay)
    for (size_t ax = 0; ax < aw; ++ax)
      if (aComp[ay * aw + ax] != 0u)
        for (size_t dy = 0; dy <= 1; ++dy)
          for (size_t dx = 0; dx <= 1; ++dx)
            active.data[(ay + dy) * active.w + (ax + dx)] = 1u;
  fillEnclosedHoles(active, input);
  if (std::min(input.w, input.h) >= 3u) cleanupMorphology2x2(active, input, centerTile, inputCount, nullptr);
}

} // namespace

uint32_t computeWorldStableFeatureSeed(const Brushes::IBrush *brush, uint32_t intentSeed) noexcept {
  if (intentSeed != 0u) return intentSeed;
  uint32_t seed = Utils::kFnvOffsetBasis;
  if (brush) { Utils::mixSeed(seed, brush->getName()); Utils::mixSeed(seed, static_cast<uint32_t>(brush->getType())); }
  return seed;
}

std::vector<Domain::Position>
applyOrganicFeathering(std::span<const Domain::Position> positions, uint32_t seed, float strength, int scale) {
  if (positions.size() <= 1 || !std::isfinite(strength) || strength <= 0.001f)
    return std::vector<Domain::Position>(positions.begin(), positions.end());
  const float clampedStrength = std::clamp(strength, 0.0f, 1.0f);
  const int clampedScale = std::clamp(scale, 1, 4);

  int32_t minX = positions.front().x, maxX = minX, minY = positions.front().y, maxY = minY;
  const int16_t z = positions.front().z;
  for (const auto &p : positions) {
    if (p.z != z) continue;
    minX = std::min(minX, p.x); maxX = std::max(maxX, p.x);
    minY = std::min(minY, p.y); maxY = std::max(maxY, p.y);
  }
  const int64_t spanX = static_cast<int64_t>(maxX) - static_cast<int64_t>(minX) + 1;
  const int64_t spanY = static_cast<int64_t>(maxY) - static_cast<int64_t>(minY) + 1;
  if (spanX <= 0 || spanY <= 0 || spanX > kMaxGridSpan || spanY > kMaxGridSpan)
    return std::vector<Domain::Position>(positions.begin(), positions.end());

  FlatMask input{minX, minY, static_cast<size_t>(spanX), static_cast<size_t>(spanY), z,
                 std::vector<uint8_t>(static_cast<size_t>(spanX * spanY), 0u)};
  size_t inputCount = 0; double sumLx = 0.0, sumLy = 0.0;
  for (const auto &p : positions) {
    if (p.z != z) continue;
    const int64_t lxInt = static_cast<int64_t>(p.x) - minX;
    const int64_t lyInt = static_cast<int64_t>(p.y) - minY;
    const size_t i = static_cast<size_t>(lyInt) * input.w + static_cast<size_t>(lxInt);
    if (input.data[i] == 0u) {
      input.data[i] = 1u; ++inputCount;
      sumLx += static_cast<double>(lxInt); sumLy += static_cast<double>(lyInt);
    }
  }
  if (inputCount <= 1) return std::vector<Domain::Position>(positions.begin(), positions.end());

  const int64_t maxSpan = std::max(spanX, spanY);
  const double lcx = sumLx / static_cast<double>(inputCount), lcy = sumLy / static_cast<double>(inputCount);
  const double rx = std::max(0.5 * static_cast<double>(spanX - 1), 0.5);
  const double ry = std::max(0.5 * static_cast<double>(spanY - 1), 0.5);
  Domain::Position centerTile = positions.front();
  double bestCenterDistSq = std::numeric_limits<double>::max();
  for (size_t y = 0; y < input.h; ++y)
    for (size_t x = 0; x < input.w; ++x)
      if (input.data[y * input.w + x] != 0u) {
        const double dx = static_cast<double>(x) - lcx, dy = static_cast<double>(y) - lcy;
        if (const double dSq = dx * dx + dy * dy; dSq < bestCenterDistSq) {
          bestCenterDistSq = dSq;
          centerTile = {minX + static_cast<int32_t>(x), minY + static_cast<int32_t>(y), z};
        }
      }

  FlatMask active{minX, minY, input.w, input.h, z, std::vector<uint8_t>(input.w * input.h, 0u)};
  if (maxSpan <= 4) {
    const float theta0 = hashToUnitFloat(hashGridCell(0, 0, 0, seed ^ 0x13579BDFu)) * kTwoPi;
    const float theta1 = hashToUnitFloat(hashGridCell(0, 0, 0, seed ^ 0x2468ACE1u)) * kTwoPi;
    const float smallCell = static_cast<float>(std::min(clampedScale, 2));
    std::vector<float> scores(input.w * input.h, -std::numeric_limits<float>::infinity());
    for (size_t y = 0; y < input.h; ++y)
      for (size_t x = 0; x < input.w; ++x)
        if (const size_t i = y * input.w + x; input.data[i] != 0u) {
          const float lx = static_cast<float>(static_cast<double>(x) - lcx);
          const float ly = static_cast<float>(static_cast<double>(y) - lcy);
          const float nx = lx / static_cast<float>(rx);
          const float ny = ly / static_cast<float>(ry);
          const float r = 0.65f * std::hypot(nx, ny) + 0.35f * std::max(std::abs(nx), std::abs(ny));
          const float ang = std::atan2(ny, nx);
          const float dirWave = 0.45f * std::cos(ang - theta0) + 0.30f * std::cos(2.0f * ang - theta1);
          const float jitter = (sampleRidgedNoise(lx, ly, 0, seed ^ 0xA53C9E11u, smallCell) - 0.5f) * 1.15f;
          scores[i] = 1.0f - 0.72f * r + (dirWave + jitter) * (0.55f + 0.65f * clampedStrength);
        }
    const size_t minKeep = std::min<size_t>(inputCount, size_t{2});
    const long rounded = std::lround(static_cast<double>(inputCount) * (1.0 - 0.55 * static_cast<double>(clampedStrength)));
    size_t targetCount = std::clamp<size_t>(rounded > 0 ? static_cast<size_t>(rounded) : size_t{0}, minKeep, inputCount);
    if (inputCount >= 4 && clampedStrength >= 0.35f && targetCount >= inputCount) targetCount = inputCount - 1;
    std::vector<uint8_t> inFrontier(input.w * input.h, 0u);
    std::vector<size_t> frontier;
    size_t activeCount = 0;
    auto addIdx = [&](size_t i) {
      active.data[i] = 1u; ++activeCount; inFrontier[i] = 2u;
      const size_t x = i % active.w, y = i / active.w;
      for (const auto &[dx, dy] : kCardinal4) {
        const int64_t nx = static_cast<int64_t>(x) + dx, ny = static_cast<int64_t>(y) + dy;
        if (nx < 0 || ny < 0 || static_cast<size_t>(nx) >= active.w || static_cast<size_t>(ny) >= active.h) continue;
        if (const size_t ni = static_cast<size_t>(ny) * active.w + static_cast<size_t>(nx); input.data[ni] != 0u && inFrontier[ni] == 0u) {
          inFrontier[ni] = 1u; frontier.push_back(ni);
        }
      }
    };
    addIdx(active.idx(centerTile.x, centerTile.y));
    while (activeCount < targetCount && !frontier.empty()) {
      size_t bestPos = 0;
      for (size_t k = 1; k < frontier.size(); ++k)
        if (const size_t ci = frontier[k], bi = frontier[bestPos]; scores[ci] > scores[bi] || (scores[ci] == scores[bi] && ci < bi)) bestPos = k;
      const size_t chosen = frontier[bestPos];
      frontier[bestPos] = frontier.back(); frontier.pop_back();
      addIdx(chosen);
    }
    if (std::min(spanX, spanY) >= 3)
      cleanupMorphology2x2(active, input, centerTile, (inputCount >= 4 && clampedStrength >= 0.35f) ? (inputCount - 1) : inputCount, &scores);
  } else {
    applyAnchorGridFeathering(active, input, centerTile, inputCount, maxSpan, seed, clampedStrength, clampedScale);
  }
  fillEnclosedHoles(active, input);

  std::vector<Domain::Position> result;
  result.reserve(inputCount);
  std::vector<uint8_t> emitted(active.w * active.h, 0u);
  for (const auto &p : positions) {
    if (p.z != z) continue;
    if (const size_t i = active.idx(p.x, p.y); active.data[i] != 0u && emitted[i] == 0u) {
      emitted[i] = 1u; result.push_back(p);
    }
  }
  return result;
}

} // namespace MapEditor::Services::Autoborder
