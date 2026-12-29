#pragma once

#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "IO/ISpriteSource.h"
#include "Services/Replace/VisualSimilarityService.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MapEditor::VisualSimilarityTestSupport {

inline void require(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error(msg);
    }
}

inline void indexViaBackground(
    Services::Replace::VisualSimilarityService& svc,
    const Services::Replace::VisualSimilarityContext& ctx) {
    if (!svc.startBackgroundIndexing(ctx)) {
        require(svc.isIndexed(ctx),
                "startBackgroundIndexing returned false without completing index");
        return;
    }
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool done = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (svc.pollBackgroundIndexing()) {
            done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(done && svc.isIndexed(ctx),
            "Background visual indexing did not complete in time");
}

class MockSpriteSource final : public IO::ISpriteSource {
public:
    struct SharedState {
        std::unordered_map<uint32_t, IO::DecodedSprite> sprites;
        std::atomic<size_t> cached_calls{0u};
        std::atomic<size_t> uncached_calls{0u};
        std::atomic<size_t> thread_local_readers{0u};
        uint64_t fingerprint = 0xA1B2C3D4E5F60708ULL;
        uint32_t max_id = 0u;
        std::chrono::microseconds decode_delay{0};
    };

    explicit MockSpriteSource(std::shared_ptr<SharedState> state = nullptr)
        : state_(state ? std::move(state) : std::make_shared<SharedState>()) {}

    SharedState& state() noexcept { return *state_; }

    void setSprite(uint32_t id, IO::DecodedSprite sprite) {
        state_->sprites[id] = std::move(sprite);
        state_->max_id = std::max(state_->max_id, id);
    }

    uint32_t getSpriteCount() const override { return state_->max_id; }
    uint32_t getSignature() const override { return 0x12345678u; }
    bool isTransparent() const override { return true; }
    uint64_t getContentFingerprint() const noexcept override { return state_->fingerprint; }

    std::pair<uint16_t, uint16_t> getSpriteDimensions(uint32_t id) const override {
        const auto it = state_->sprites.find(id);
        return it == state_->sprites.end()
                   ? std::pair<uint16_t, uint16_t>{32u, 32u}
                   : std::pair<uint16_t, uint16_t>{it->second.width, it->second.height};
    }

    std::optional<IO::DecodedSprite> loadDecodedSprite(uint32_t id) override {
        state_->cached_calls.fetch_add(1u, std::memory_order_relaxed);
        return fetch(id);
    }

    std::optional<IO::DecodedSprite> loadDecodedSpriteUncached(uint32_t id) override {
        state_->uncached_calls.fetch_add(1u, std::memory_order_relaxed);
        return fetch(id);
    }

    std::unique_ptr<IO::ISpriteSource> createThreadLocalReader() const override {
        state_->thread_local_readers.fetch_add(1u, std::memory_order_relaxed);
        return std::make_unique<MockSpriteSource>(state_);
    }

private:
    std::optional<IO::DecodedSprite> fetch(uint32_t id) const {
        if (state_->decode_delay.count() > 0) {
            std::this_thread::sleep_for(state_->decode_delay);
        }
        const auto it = state_->sprites.find(id);
        return it == state_->sprites.end()
                   ? std::nullopt
                   : std::optional<IO::DecodedSprite>(it->second);
    }

    std::shared_ptr<SharedState> state_;
};

[[nodiscard]] inline IO::DecodedSprite makeSprite(
    uint16_t w,
    uint16_t h,
    const std::function<std::array<uint8_t, 4>(int, int)>& fn) {
    IO::DecodedSprite s{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4u, 0u)};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto px = fn(x, y);
            const size_t off = (static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4u;
            for (size_t c = 0u; c < 4u; ++c) {
                s.rgba_data[off + c] = px[c];
            }
        }
    }
    return s;
}

[[nodiscard]] inline IO::DecodedSprite makeSolidSprite(
    uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255u) {
    return makeSprite(32u, 32u, [=](int, int) {
        return std::array<uint8_t, 4>{r, g, b, a};
    });
}

[[nodiscard]] inline IO::DecodedSprite makeMaskedSprite(
    uint16_t w,
    uint16_t h,
    std::array<uint8_t, 4> fg,
    const std::function<bool(int, int)>& pred) {
    return makeSprite(w, h, [=](int x, int y) {
        return pred(x, y) ? fg : std::array<uint8_t, 4>{0u, 0u, 0u, 0u};
    });
}

// Outlined symmetric armor silhouette (neck cutout, wide shoulders, tapered waist).
[[nodiscard]] inline IO::DecodedSprite makeArmorSprite(
    std::array<uint8_t, 3> fill_rgb, int x_margin = 4) {
    auto inBody = [x_margin](int x, int y) {
        if (y < 3 || y > 28 || x < x_margin || x > 31 - x_margin) return false;
        if (y < 7 && x >= 13 && x <= 18) return false;
        if (y >= 16 && (x < x_margin + 3 || x > 28 - x_margin)) return false;
        return true;
    };
    return makeSprite(32u, 32u, [=](int x, int y) -> std::array<uint8_t, 4> {
        if (!inBody(x, y)) return {0u, 0u, 0u, 0u};
        const bool edge = !inBody(x - 1, y) || !inBody(x + 1, y) ||
                          !inBody(x, y - 1) || !inBody(x, y + 1);
        if (edge) return {10u, 10u, 12u, 255u};
        return {fill_rgb[0], fill_rgb[1], fill_rgb[2], 255u};
    });
}

// Asymmetric 2.5D isometric mossy boulder / rock (slanted corners, no dark ink outline).
[[nodiscard]] inline IO::DecodedSprite makeBoulderSprite(std::array<uint8_t, 3> rgb) {
    return makeSprite(32u, 32u, [=](int x, int y) -> std::array<uint8_t, 4> {
        const bool upper_right = (x >= 14 && x <= 29 && y >= 5 && y <= 24);
        const bool lower_left = (x >= 3 && x <= 21 && y >= 16 && y <= 30);
        if (!(upper_right || lower_left)) return {0u, 0u, 0u, 0u};
        const int n = ((x * 13 + y * 7) % 19) - 9;
        return {static_cast<uint8_t>(std::clamp<int>(rgb[0] + n, 0, 255)),
                static_cast<uint8_t>(std::clamp<int>(rgb[1] + n, 0, 255)),
                static_cast<uint8_t>(std::clamp<int>(rgb[2] + n, 0, 255)), 255u};
    });
}

// Hollow ground stair rim (e.g. #475): open-left ']' or open-right '[' (~46% fill).
[[nodiscard]] inline IO::DecodedSprite makeHollowRimSprite(
    std::array<uint8_t, 3> rgb, bool open_left = true) {
    return makeSprite(32u, 32u, [=](int x, int y) -> std::array<uint8_t, 4> {
        const bool top = (y < 5);
        const bool bottom = (y >= 27);
        const bool side = open_left ? (x >= 25) : (x < 7);
        if (!(top || bottom || side)) return {0u, 0u, 0u, 0u};
        const int n = ((x * 7 + y * 11) % 13) - 6;
        return {static_cast<uint8_t>(std::clamp<int>(rgb[0] + n, 0, 255)),
                static_cast<uint8_t>(std::clamp<int>(rgb[1] + n, 0, 255)),
                static_cast<uint8_t>(std::clamp<int>(rgb[2] + n, 0, 255)), 255u};
    });
}

[[nodiscard]] inline Domain::ItemType makeItem(
    uint16_t id, uint32_t sprite_id, uint8_t w = 1u, uint8_t h = 1u) {
    Domain::ItemType item;
    item.server_id = item.client_id = id;
    item.width = w;
    item.height = h;
    item.sprite_ids.assign(static_cast<size_t>(w) * h, sprite_id);
    return item;
}

[[nodiscard]] inline Domain::ItemType makeGroundItem(
    uint16_t id, uint32_t sprite_id, std::string name,
    Domain::ItemFlag flags = Domain::ItemFlag::None) {
    auto it = makeItem(id, sprite_id);
    it.group = Domain::ItemGroup::Ground;
    it.name = std::move(name);
    it.flags = flags;
    return it;
}

[[nodiscard]] inline Domain::ItemType makePropItem(
    uint16_t id, uint32_t sprite_id, std::string name,
    Domain::ItemFlag flags = Domain::ItemFlag::Unpassable, int8_t top_order = 0) {
    auto it = makeItem(id, sprite_id);
    it.name = std::move(name);
    it.flags = flags;
    it.always_on_top_order = top_order;
    return it;
}

[[nodiscard]] inline Domain::ItemType makeContainerItem(
    uint16_t id, uint32_t sprite_id, std::string name, Domain::ItemFlag flags) {
    auto it = makeItem(id, sprite_id);
    it.name = std::move(name);
    it.group = Domain::ItemGroup::Container;
    it.item_type = Domain::ItemTypeEnum::Container;
    it.flags = flags;
    return it;
}

[[nodiscard]] inline size_t rankOf(
    const std::vector<Domain::Replace::SimilarItemMatch>& matches, uint16_t id) {
    for (size_t i = 0u; i < matches.size(); ++i) {
        if (matches[i].item_id == id) return i;
    }
    return matches.size();
}

[[nodiscard]] inline bool containsId(
    const std::vector<Domain::Replace::SimilarItemMatch>& matches, uint16_t id) {
    return std::any_of(matches.begin(), matches.end(),
                       [id](const auto& m) { return m.item_id == id; });
}

[[nodiscard]] inline float scoreForId(
    const std::vector<Domain::Replace::SimilarItemMatch>& matches, uint16_t id) {
    for (const auto& m : matches) {
        if (m.item_id == id) return m.score;
    }
    return -1.0f;
}

[[nodiscard]] inline const Domain::Replace::SimilarItemMatch* findMatch(
    const std::vector<Domain::Replace::SimilarItemMatch>& matches, uint16_t id) {
    for (const auto& m : matches) {
        if (m.item_id == id) return &m;
    }
    return nullptr;
}

} // namespace MapEditor::VisualSimilarityTestSupport
