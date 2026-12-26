#include "Brushes/BrushRegistry.h"
#include "Brushes/Data/BorderBlock.h"
#include "Brushes/Data/WallNode.h"
#include "Brushes/Types/CarpetBrush.h"
#include "Brushes/Types/TableBrush.h"
#include "Brushes/Types/WallBrush.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/ItemType.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "IO/ISpriteSource.h"
#include "IO/VisualIndexCacheCodec.h"
#include "Services/Replace/SemanticFlagTable.h"
#include "Services/Replace/SmartMetaTable.h"
#include "Services/Replace/VisualFeatureExtractor.h"
#include "Services/Replace/VisualSimilarityService.h"
#include "Tests/TestTempDir.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain::Replace;
using namespace MapEditor::Services::Replace;

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error(msg);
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
        return it == state_->sprites.end() ? std::pair<uint16_t, uint16_t>{32u, 32u}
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
        if (state_->decode_delay.count() > 0) std::this_thread::sleep_for(state_->decode_delay);
        const auto it = state_->sprites.find(id);
        return it == state_->sprites.end() ? std::nullopt : std::optional<IO::DecodedSprite>(it->second);
    }
    std::shared_ptr<SharedState> state_;
};

IO::DecodedSprite makeSprite(uint16_t w, uint16_t h, const std::function<std::array<uint8_t, 4>(int, int)>& fn) {
    IO::DecodedSprite s{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4u, 0u)};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto px = fn(x, y);
            const size_t off = (static_cast<size_t>(y) * w + static_cast<size_t>(x)) * 4u;
            for (size_t c = 0u; c < 4u; ++c) s.rgba_data[off + c] = px[c];
        }
    return s;
}
IO::DecodedSprite makeSolidSprite(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255u) {
    return makeSprite(32u, 32u, [=](int, int) { return std::array<uint8_t, 4>{r, g, b, a}; });
}
IO::DecodedSprite makeMaskedSprite(uint16_t w, uint16_t h, std::array<uint8_t, 4> fg, const std::function<bool(int, int)>& pred) {
    return makeSprite(w, h, [=](int x, int y) { return pred(x, y) ? fg : std::array<uint8_t, 4>{0u, 0u, 0u, 0u}; });
}
Domain::ItemType makeItem(uint16_t id, uint32_t sprite_id, uint8_t w = 1u, uint8_t h = 1u) {
    Domain::ItemType item; item.server_id = item.client_id = id; item.width = w; item.height = h;
    item.sprite_ids.assign(static_cast<size_t>(w) * h, sprite_id);
    return item;
}
bool containsId(const std::vector<SimilarItemMatch>& matches, uint16_t id) {
    return std::any_of(matches.begin(), matches.end(), [id](const SimilarItemMatch& m) { return m.item_id == id; });
}
float scoreForId(const std::vector<SimilarItemMatch>& matches, uint16_t id) {
    for (const auto& m : matches) if (m.item_id == id) return m.score;
    return -1.0f;
}

void testUncachedReadsAndClassicAHashAndDice() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeSprite(32u, 32u, [](int x, int) {
        const uint8_t v = x < 16 ? 220u : 40u;
        return std::array<uint8_t, 4>{v, v, v, 255u};
    }));
    sprites->setSprite(2u, makeSprite(32u, 32u, [](int x, int) {
        const uint8_t v = x < 15 ? 215u : 45u;
        return std::array<uint8_t, 4>{v, v, v, 255u};
    }));
    sprites->setSprite(3u, makeSprite(32u, 32u, [](int x, int) {
        const uint8_t v = x < 16 ? 40u : 220u;
        return std::array<uint8_t, 4>{v, v, v, 255u};
    }));
    sprites->setSprite(4u, makeMaskedSprite(32u, 32u, {220u, 30u, 30u, 255u},
        [](int x, int y) { return x >= 8 && x < 24 && y >= 8 && y < 24; }));
    sprites->setSprite(5u, makeMaskedSprite(32u, 32u, {30u, 60u, 230u, 255u},
        [](int x, int y) { return x >= 8 && x < 24 && y >= 8 && y < 24; }));
    sprites->setSprite(6u, makeMaskedSprite(32u, 32u, {220u, 30u, 30u, 255u},
        [](int x, int y) { return x >= 16 && x < 32 && y >= 8 && y < 24; }));
    // 64x64 2x2 item with scaled 2x centered box (Q7 resize regression).
    auto makeQuad = [&](int qx, int qy) {
        return makeMaskedSprite(32u, 32u, {200u, 200u, 50u, 255u}, [qx, qy](int x, int y) {
            const int gx = qx * 32 + x, gy = qy * 32 + y;
            return gx >= 16 && gx < 48 && gy >= 16 && gy < 48;
        });
    };
    sprites->setSprite(7u, makeQuad(1, 1));
    sprites->setSprite(8u, makeQuad(0, 1));
    sprites->setSprite(9u, makeQuad(1, 0));
    sprites->setSprite(10u, makeQuad(0, 0));

    Domain::ItemDefinitionStore store;
    auto multi = makeItem(107u, 7u, 2u, 2u);
    multi.sprite_ids = {7u, 8u, 9u, 10u};
    store.setItems({makeItem(101u, 1u), makeItem(102u, 2u), makeItem(103u, 3u),
                    makeItem(104u, 4u), makeItem(105u, 5u), makeItem(106u, 6u), multi});

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc;
    svc.indexAll(ctx);
    require(svc.isIndexed(ctx), "Service must be indexed after indexAll");
    require(sprites->state().cached_calls.load() == 0u &&
                sprites->state().uncached_calls.load() >= 10u,
            "Indexing must use ONLY loadDecodedSpriteUncached");

    const auto opaque_res = svc.findSimilar(ctx, {.item_id = 101u, .profile = SimilarityProfile::ReduxClassic});
    require(containsId(opaque_res, 102u) && !containsId(opaque_res, 103u),
            "Opaque aHash must match similar and reject inverted pattern");
    require(!containsId(opaque_res, 104u) && !containsId(opaque_res, 105u),
            "ReduxClassic must strictly partition opaque vs transparent");

    const auto trans_res = svc.findSimilar(ctx, {.item_id = 104u, .profile = SimilarityProfile::ReduxClassic});
    require(containsId(trans_res, 105u) && std::abs(scoreForId(trans_res, 105u) - 1.0f) < 1e-4f,
            "Identical transparent silhouette in different color must score 1.0");
    require(!containsId(trans_res, 106u) && !containsId(trans_res, 101u),
            "50% overlap and opaque items must be rejected");
    require(containsId(trans_res, 107u) && scoreForId(trans_res, 107u) > 0.99f,
            "Q7 fix: scaled 64x64 silhouette must match 32x32 after resize");
    std::cout << "[PASS] Uncached sprite reads, Classic aHash & Dice (Q7 fix)\n";
}

void testTenStageSuggestionFilterAndSemanticFlags() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeSolidSprite(90u, 150u, 90u, 255u));

    Domain::ItemDefinitionStore store;
    std::vector<Domain::ItemType> items;
    auto push = [&](Domain::ItemType t) { items.push_back(std::move(t)); };

    auto g1 = makeItem(200u, 1u); g1.group = Domain::ItemGroup::Ground; push(g1);
    auto g2 = makeItem(201u, 1u); g2.group = Domain::ItemGroup::Ground; push(g2);
    push(makeItem(202u, 1u)); // Wall
    push(makeItem(203u, 1u)); // Wall BrushDoor
    auto door = makeItem(204u, 1u); door.item_type = Domain::ItemTypeEnum::Door; push(door);
    push(makeItem(205u, 1u)); // Table
    push(makeItem(206u, 1u)); // Carpet
    push(makeItem(207u, 1u)); // Border
    push(makeItem(210u, 1u, 2u, 1u)); // 2x1
    push(makeItem(211u, 1u, 2u, 2u)); // 2x2

    auto fancy = makeItem(212u, 1u);
    fancy.light_level = 5u; fancy.frames = 2u; fancy.has_animation_data = true;
    fancy.sprite_ids = {1u, 1u}; fancy.elevation = 8u; push(fancy);
    push(makeItem(213u, 1u)); // Plain 1x1

    auto bp = makeItem(214u, 1u);
    bp.group = Domain::ItemGroup::Container; bp.item_type = Domain::ItemTypeEnum::Container;
    bp.slot_position = Domain::SlotPosition::Backpack; push(bp);
    auto chest = makeItem(215u, 1u);
    chest.group = Domain::ItemGroup::Container; chest.item_type = Domain::ItemTypeEnum::Container; push(chest);

    auto sword = makeItem(216u, 1u);
    sword.weapon_type = Domain::WeaponType::Sword; sword.group = Domain::ItemGroup::Weapon; push(sword);
    auto axe2h = makeItem(217u, 1u);
    axe2h.weapon_type = Domain::WeaponType::Axe; axe2h.group = Domain::ItemGroup::Weapon;
    axe2h.slot_position = Domain::SlotPosition::TwoHand; push(axe2h);
    auto bow = makeItem(218u, 1u);
    bow.weapon_type = Domain::WeaponType::Distance; bow.group = Domain::ItemGroup::Weapon; push(bow);

    auto helm = makeItem(219u, 1u); helm.slot_position = Domain::SlotPosition::Head; push(helm);
    auto boots = makeItem(220u, 1u); boots.slot_position = Domain::SlotPosition::Feet; push(boots);
    auto ring = makeItem(221u, 1u); ring.slot_position = Domain::SlotPosition::Ring; push(ring);

    auto rune = makeItem(222u, 1u); rune.item_type = Domain::ItemTypeEnum::Rune; push(rune);
    auto field = makeItem(223u, 1u);
    field.group = Domain::ItemGroup::MagicField; field.item_type = Domain::ItemTypeEnum::MagicField; push(field);

    auto corpse_base = makeItem(224u, 1u);
    corpse_base.flags = Domain::ItemFlag::Corpse | Domain::ItemFlag::Pickupable; push(corpse_base);
    auto corpse_super = makeItem(225u, 1u);
    corpse_super.flags = Domain::ItemFlag::Corpse | Domain::ItemFlag::Pickupable | Domain::ItemFlag::Moveable;
    push(corpse_super);

    store.setItems(std::move(items));

    Brushes::BrushRegistry registry;
    auto wall = std::make_unique<Brushes::WallBrush>("stone wall", 202u, registry);
    wall->addWallItem(Brushes::WallAlign::Horizontal, 202u, 10u);
    Brushes::DoorNode dnode; dnode.items = {203u}; dnode.type = Brushes::DoorType::Normal;
    wall->addDoorItem(Brushes::WallAlign::Horizontal, dnode);
    registry.addBrush(std::move(wall));

    auto table = std::make_unique<Brushes::TableBrush>("wood table", 205u, registry);
    table->addAlignedItem(Brushes::TableAlign::Alone, 205u, 10u);
    registry.addBrush(std::move(table));

    auto carpet = std::make_unique<Brushes::CarpetBrush>("red carpet", 206u, registry);
    carpet->addAlignedItem(Brushes::EdgeType::Center, 206u, 10u);
    registry.addBrush(std::move(carpet));

    Brushes::BorderBlock border_block;
    border_block.addItem(Brushes::EdgeType::N, 207u, 10u);
    registry.registerBorderTemplate(1u, std::move(border_block));

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .brush_registry = &registry, .catalog_epoch = 1u,
                                .brush_epoch = registry.getMutationEpoch(), .enable_disk_cache = false};
    VisualSimilarityService svc;
    svc.indexAll(ctx);

    auto query = [&](uint16_t id, SuggestionFilterMode mode) {
        return svc.findSimilar(ctx, {.item_id = id, .filter_mode = mode});
    };

    // Stage 1: Physical boundaries (ground, wall, door/brushDoor, table, carpet, border)
    const auto g_sim = query(200u, SuggestionFilterMode::Similar);
    require(containsId(g_sim, 201u) && !containsId(g_sim, 202u) && !containsId(g_sim, 205u) &&
                !containsId(g_sim, 206u) && !containsId(g_sim, 207u),
            "Stage 1: Ground matches only Ground");
    const auto w_sim = query(202u, SuggestionFilterMode::Similar);
    require(!containsId(w_sim, 203u) && !containsId(w_sim, 204u),
            "Stage 1: Wall rejects BrushDoor and XML Door");

    // Stage 2: Multi-tile
    require(containsId(query(210u, SuggestionFilterMode::Similar), 211u) &&
                !containsId(query(210u, SuggestionFilterMode::Similar), 213u) &&
                !containsId(query(210u, SuggestionFilterMode::Exact), 211u),
            "Stage 2: Multi-tile Similar vs Exact mismatch");

    // Stages 3-5: Light, Animation, Elevation
    require(containsId(query(212u, SuggestionFilterMode::Similar), 213u) &&
                !containsId(query(212u, SuggestionFilterMode::Exact), 213u),
            "Stages 3-5: Light/Animation/Elevation Exact-only check failed");

    // Stage 6: Containers & Backpack slot
    const auto bp_sim = query(214u, SuggestionFilterMode::Similar);
    require(containsId(bp_sim, 215u) && !containsId(bp_sim, 213u) &&
                !containsId(query(214u, SuggestionFilterMode::Exact), 215u),
            "Stage 6: Container/Backpack check failed");

    // Stage 7: Weapons
    const auto sw_sim = query(216u, SuggestionFilterMode::Similar);
    require(containsId(sw_sim, 217u) && !containsId(sw_sim, 218u) && !containsId(sw_sim, 213u) &&
                !containsId(query(216u, SuggestionFilterMode::Exact), 217u),
            "Stage 7: Weapon melee/ranged/two-hand check failed");

    // Stage 8: Equipment slots
    const auto helm_sim = query(219u, SuggestionFilterMode::Similar);
    require(containsId(helm_sim, 220u) && !containsId(helm_sim, 221u) &&
                !containsId(query(219u, SuggestionFilterMode::Exact), 220u),
            "Stage 8: Equipment slot armor/jewelry/exact check failed");

    // Stage 9: Runes & MagicFields
    require(!containsId(query(222u, SuggestionFilterMode::Similar), 213u) &&
                containsId(query(213u, SuggestionFilterMode::Similar), 222u) &&
                !containsId(query(213u, SuggestionFilterMode::Exact), 222u) &&
                !containsId(query(213u, SuggestionFilterMode::Similar), 223u),
            "Stage 9: Rune asymmetric & MagicField strict check failed");

    // Stage 10: 16-bit semantic flags (Corpse + Pickupable + Moveable superset vs equality)
    require(containsId(query(224u, SuggestionFilterMode::Similar), 225u) &&
                !containsId(query(224u, SuggestionFilterMode::Similar), 213u) &&
                !containsId(query(225u, SuggestionFilterMode::Similar), 224u) &&
                !containsId(query(224u, SuggestionFilterMode::Exact), 225u),
            "Stage 10: 16-bit semantic superset vs exact equality failed");
    std::cout << "[PASS] 10-stage MatchesSuggestionFilter & 16-bit SemanticFlags\n";
}

void testP08OklabHybridProfilesAndClassicParity() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeSolidSprite(45u, 165u, 45u, 255u));  // Green grass A
    sprites->setSprite(2u, makeSolidSprite(55u, 175u, 50u, 255u));  // Green grass B
    sprites->setSprite(3u, makeSolidSprite(230u, 35u, 25u, 255u));  // Red lava
    sprites->setSprite(4u, makeSolidSprite(130u, 130u, 130u, 255u)); // Opaque gray wall
    sprites->setSprite(5u, makeMaskedSprite(32u, 32u, {130u, 130u, 130u, 255u},
        [](int x, int y) { return !(x == 0 && y == 0); }));
    auto lShape = [](int x, int y) { return (x < 10 && y < 30) || (y >= 22 && x < 28); };
    sprites->setSprite(6u, makeMaskedSprite(32u, 32u, {210u, 40u, 40u, 255u}, lShape));
    sprites->setSprite(7u, makeMaskedSprite(32u, 32u, {40u, 210u, 220u, 255u}, lShape));
    sprites->setSprite(8u, makeMaskedSprite(32u, 32u, {210u, 40u, 40u, 255u},
        [](int x, int y) { return x >= 22 && x < 30 && y >= 2 && y < 10; }));

    Domain::ItemDefinitionStore store;
    store.setItems({makeItem(301u, 1u), makeItem(302u, 2u), makeItem(303u, 3u),
                    makeItem(304u, 4u), makeItem(305u, 5u), makeItem(306u, 6u),
                    makeItem(307u, 7u), makeItem(308u, 8u)});

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc;
    svc.indexAll(ctx);

    const auto bal_grass = svc.findSimilar(ctx, {.item_id = 301u, .profile = SimilarityProfile::Balanced, .min_score = 0.0});
    require(!bal_grass.empty() && bal_grass.front().item_id == 302u &&
                scoreForId(bal_grass, 302u) > 0.85f && scoreForId(bal_grass, 303u) < 0.55f &&
                scoreForId(bal_grass, 302u) > scoreForId(bal_grass, 303u) + 0.35f,
            "Balanced: green grass must outscore red lava decisively");

    const auto col_grass = svc.findSimilar(ctx, {.item_id = 301u, .profile = SimilarityProfile::ColorPalette, .min_score = 0.0});
    require(scoreForId(col_grass, 302u) > scoreForId(col_grass, 303u) + 0.5f,
            "ColorPalette: green grass must beat red lava by > 0.5");

    const auto classic_grass = svc.findSimilar(ctx, {.item_id = 301u, .profile = SimilarityProfile::ReduxClassic});
    require(containsId(classic_grass, 303u) && std::abs(scoreForId(classic_grass, 303u) - 1.0f) < 1e-4f,
            "ReduxClassic must preserve exact Redux opaque aHash score");

    require(!containsId(svc.findSimilar(ctx, {.item_id = 304u, .profile = SimilarityProfile::ReduxClassic}), 305u),
            "ReduxClassic must preserve strict isOpaque polarity split");
    const auto bal_wall = svc.findSimilar(ctx, {.item_id = 304u, .profile = SimilarityProfile::Balanced});
    require(containsId(bal_wall, 305u) && scoreForId(bal_wall, 305u) > 0.90f,
            "Balanced must smoothly match 1-pixel alpha corner with full wall");

    const auto shape_res = svc.findSimilar(ctx, {.item_id = 306u, .profile = SimilarityProfile::ShapeOnly, .min_score = 0.0});
    require(scoreForId(shape_res, 307u) > 0.90f && !containsId(shape_res, 308u),
            "ShapeOnly must prefer identical L-shape regardless of color and reject disjoint shape");

    // Live OklabTuningParams: custom color-heavy weights invert ranking on identical query tuple (cache hash check)
    OklabTuningParams color_only{};
    color_only.trans_silhouette_weight = 0.0f;
    color_only.trans_color_weight = 90.0f;
    color_only.trans_structure_weight = 5.0f;
    color_only.trans_attributes_weight = 5.0f;
    color_only.trans_name_weight = 0.0f;
    const auto custom_col = svc.findSimilar(ctx, {.item_id = 306u, .profile = SimilarityProfile::Balanced,
                                                  .min_score = kDefaultOklabMinScore, .oklab_tuning = color_only});
    require(!custom_col.empty() && custom_col.front().item_id == 308u &&
                scoreForId(custom_col, 308u) > scoreForId(custom_col, 307u),
            "Custom OklabTuningParams (color=90, sil=0) must rank red 308 above cyan 307");

    // min_score = 0.15 (kDefaultOklabMinScore) admits 0.15..0.55 matches while ReduxClassic keeps 0.55
    const auto low_thresh = svc.findSimilar(ctx, {.item_id = 301u, .profile = SimilarityProfile::Balanced,
                                                  .min_score = kDefaultOklabMinScore});
    require(containsId(low_thresh, 302u) && containsId(low_thresh, 303u) &&
                low_thresh.front().item_id == 302u && scoreForId(low_thresh, 303u) < 0.55f,
            "min_score=0.15 must include 0.15..0.55 matches ranked below strong matches");
    std::cout << "[PASS] P08 OKLab Hybrid profiles, tuning weights, 15% threshold & Classic parity\n";
}

void testOklabHybridSmartRankingRegressions() {
    auto sprites = std::make_shared<MockSpriteSource>();
    auto makeMulti1x2 = [&](uint32_t bot, uint32_t top,
                            const std::function<std::array<uint8_t, 4>(int, int)>& fn) {
        sprites->setSprite(bot, makeSprite(32u, 32u, [&](int x, int y) { return fn(x, y + 32); }));
        sprites->setSprite(top, makeSprite(32u, 32u, [&](int x, int y) { return fn(x, y); }));
    };
    auto setPillar = [&](uint32_t bot, uint32_t top, uint8_t r, uint8_t g, uint8_t b, int min_y) {
        makeMulti1x2(bot, top, [=](int x, int y) {
            if (x < 14 || x >= 26 || y < min_y || y >= 60) return std::array<uint8_t, 4>{0u, 0u, 0u, 0u};
            const uint8_t s = static_cast<uint8_t>((x - 14) * 2);
            return std::array<uint8_t, 4>{static_cast<uint8_t>(std::min<int>(255, r + s)),
                                          static_cast<uint8_t>(std::min<int>(255, g + s)),
                                          static_cast<uint8_t>(std::min<int>(255, b + s)), 255u};
        });
    };

    setPillar(1u, 2u, 122u, 122u, 126u, 4);
    setPillar(3u, 4u, 120u, 120u, 124u, 5);
    setPillar(5u, 6u, 120u, 120u, 124u, 5);
    setPillar(7u, 8u, 215u, 180u, 55u, 4);
    sprites->setSprite(9u, makeMaskedSprite(32u, 32u, {25u, 215u, 245u, 255u},
        [](int x, int y) { return x >= 14 && x < 26 && y >= 2 && y < 30; }));
    makeMulti1x2(10u, 11u, [](int x, int y) {
        const int dx = x - 10, dy = y - 50;
        return (dx * dx + dy * dy <= 100) ? std::array<uint8_t, 4>{130u, 130u, 134u, 255u}
                                          : std::array<uint8_t, 4>{0u, 0u, 0u, 0u};
    });
    sprites->setSprite(12u, makeSolidSprite(130u, 130u, 134u, 255u));
    sprites->setSprite(13u, makeMaskedSprite(32u, 32u, {185u, 195u, 210u, 255u},
        [](int x, int y) { return std::abs(x - y) <= 2 && x >= 4 && x < 28; }));
    sprites->setSprite(14u, makeMaskedSprite(32u, 32u, {150u, 105u, 60u, 255u},
        [](int x, int y) { return x >= 6 && x < 26 && y >= 6 && y < 26; }));
    sprites->setSprite(15u, makeSolidSprite(45u, 165u, 45u, 255u));
    sprites->setSprite(16u, makeSolidSprite(52u, 172u, 48u, 255u));
    sprites->setSprite(17u, makeSolidSprite(230u, 35u, 25u, 255u));
    sprites->setSprite(18u, makeMaskedSprite(32u, 32u, {130u, 130u, 134u, 255u},
        [](int x, int y) { return !(x == 0 && y == 0); }));
    auto treePx = [](int x, int y) -> std::array<uint8_t, 4> {
        if (x >= 2 && x < 22 && y >= 2 && y < 20) return {40u, 145u, 45u, 255u};
        if (x >= 9 && x < 14 && y >= 20 && y < 31) return {120u, 75u, 35u, 255u};
        return {0u, 0u, 0u, 0u};
    };
    sprites->setSprite(19u, makeSprite(32u, 32u, treePx));
    sprites->setSprite(20u, makeSprite(32u, 32u, [&](int x, int y) { return treePx((x + 32) / 2, y); }));
    sprites->setSprite(21u, makeSprite(32u, 32u, [&](int x, int y) { return treePx(x / 2, y); }));

    const auto kPickMove = Domain::ItemFlag::Pickupable | Domain::ItemFlag::Moveable;
    auto makePillar = [](uint16_t id, uint32_t bot, uint32_t top, std::string name) {
        auto it = makeItem(id, bot, 1u, 2u);
        it.sprite_ids = {bot, top}; it.name = std::move(name);
        it.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
        return it;
    };
    auto makeSword = [&](uint16_t id, std::string name, int16_t atk, bool weapon) {
        auto it = makeItem(id, 13u); it.name = std::move(name); it.flags = kPickMove;
        if (weapon) { it.group = Domain::ItemGroup::Weapon; it.weapon_type = Domain::WeaponType::Sword; it.attack = atk; }
        return it;
    };

    auto torch = makeItem(605u, 9u);
    torch.name = "crystal torch"; torch.light_level = 6u; torch.frames = 2u;
    torch.has_animation_data = true; torch.sprite_ids = {9u, 9u}; torch.flags = kPickMove;
    auto rock = makeItem(606u, 10u, 1u, 2u); rock.sprite_ids = {10u, 11u}; rock.name = "round rock";
    auto floor = makeItem(607u, 12u); floor.name = "stone floor"; floor.group = Domain::ItemGroup::Ground;

    auto box = makeItem(620u, 14u);
    box.name = "wooden box"; box.group = Domain::ItemGroup::Container;
    box.item_type = Domain::ItemTypeEnum::Container; box.volume = 10u; box.flags = kPickMove;
    auto crate = box; crate.server_id = crate.client_id = 621u; crate.name = "crate"; crate.volume = 8u;
    auto armor = makeItem(622u, 14u);
    armor.name = "chest armor"; armor.group = Domain::ItemGroup::Armor; armor.armor = 12;
    armor.slot_position = Domain::SlotPosition::Armor; armor.flags = kPickMove;

    auto grass = makeItem(630u, 15u); grass.name = "grass"; grass.group = Domain::ItemGroup::Ground; grass.speed = 150u; grass.flags = Domain::ItemFlag::FullTile;
    auto thick = makeItem(631u, 16u); thick.name = "thick grass"; thick.group = Domain::ItemGroup::Ground; thick.speed = 160u; thick.flags = Domain::ItemFlag::FullTile;
    auto lava = makeItem(632u, 17u); lava.name = "lava"; lava.group = Domain::ItemGroup::Ground; lava.light_level = 6u; lava.flags = Domain::ItemFlag::Unpassable;
    auto wall_full = makeItem(633u, 12u); wall_full.name = "stone wall";
    auto wall_corner = makeItem(634u, 18u); wall_corner.name = "stone wall";
    auto tree1x1 = makeItem(640u, 19u, 1u, 1u); tree1x1.name = "pine tree"; tree1x1.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
    auto tree2x1 = makeItem(641u, 20u, 2u, 1u); tree2x1.sprite_ids = {20u, 21u}; tree2x1.name = "old pine tree"; tree2x1.flags = tree1x1.flags;

    Domain::ItemDefinitionStore store;
    store.setItems({makePillar(601u, 1u, 2u, "stone pillar"), makePillar(602u, 3u, 4u, "cracked stone pillar"),
                    makePillar(603u, 5u, 6u, "marble pillar"), makePillar(604u, 7u, 8u, "wooden pillar"),
                    torch, rock, floor, makeSword(610u, "magic sword", 48, true), makeSword(611u, "fire sword", 35, true),
                    makeSword(612u, "bright blade", 36, true), makeSword(613u, "decorative emblem", 0, false),
                    box, crate, armor, grass, thick, lava, wall_full, wall_corner, tree1x1, tree2x1});

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc;
    svc.indexAll(ctx);

    const auto pil = svc.findSimilar(ctx, {.item_id = 601u, .profile = SimilarityProfile::Balanced});
    require(pil.size() == 4u && pil[0].item_id == 602u && pil[1].item_id == 603u &&
                pil[2].item_id == 604u && pil[3].item_id == 605u &&
                pil[0].score > pil[1].score && pil[1].score > pil[2].score &&
                pil[2].score > pil[3].score && !containsId(pil, 606u) && !containsId(pil, 607u),
            "Pillar: cracked stone > marble > wooden > crystal torch; rock (<0.55) & opaque floor (0.0) dropped");
    const auto pil_all = svc.findSimilar(ctx, {.item_id = 601u, .profile = SimilarityProfile::Balanced, .min_score = 0.0});
    require(scoreForId(pil_all, 606u) < 0.55f && !containsId(pil_all, 607u),
            "Pillar: rock blob must score < 0.55 and opaque floor must score 0.0");
    const auto tr = svc.findSimilar(ctx, {.item_id = 640u, .filter_mode = SuggestionFilterMode::None,
                                          .profile = SimilarityProfile::Balanced});
    require(containsId(tr, 641u) && scoreForId(tr, 641u) > 0.90f,
            "1x1 tree vs 2x1 tree must pass cleanly and score high under Smart (75% Shape)");
    const auto sw = svc.findSimilar(ctx, {.item_id = 610u, .profile = SimilarityProfile::Balanced});
    require(scoreForId(sw, 611u) > scoreForId(sw, 612u) && scoreForId(sw, 612u) > scoreForId(sw, 613u),
            "Sword: fire sword & bright blade must outrank same-shape non-weapon decoration");
    const auto cnt = svc.findSimilar(ctx, {.item_id = 620u, .profile = SimilarityProfile::Balanced});
    require(scoreForId(cnt, 621u) > scoreForId(cnt, 622u) + 0.03f,
            "Container: crate must outrank visually identical chest armor");
    const auto gr = svc.findSimilar(ctx, {.item_id = 630u, .profile = SimilarityProfile::Balanced});
    require(!gr.empty() && gr.front().item_id == 631u && !containsId(gr, 632u),
            "Opaque ground: green thick grass must rank #1 and exclude red lava");
    const auto wl = svc.findSimilar(ctx, {.item_id = 633u, .profile = SimilarityProfile::Balanced});
    require(containsId(wl, 634u) && scoreForId(wl, 634u) > 0.90f && !containsId(wl, 601u),
            "Quasi-opaque: 1-px alpha corner wall must match opaque wall and exclude transparent pillars");
    // OklabTuningParams: separate_opaque_classes=false, quasi_opaque_fill_ratio=1.0, attr_container_weight=0.0
    OklabTuningParams cross_cfg{};
    cross_cfg.separate_opaque_classes = false;
    const auto cross_pil = svc.findSimilar(ctx, {.item_id = 601u, .profile = SimilarityProfile::Balanced,
                                                 .min_score = kDefaultOklabMinScore, .oklab_tuning = cross_cfg});
    require(containsId(cross_pil, 607u), "separate_opaque_classes=false must allow transparent->opaque match");
    OklabTuningParams strict_fill{};
    strict_fill.quasi_opaque_fill_ratio = 1.0f;
    require(!containsId(svc.findSimilar(ctx, {.item_id = 633u, .profile = SimilarityProfile::Balanced,
                                              .min_score = kDefaultOklabMinScore, .oklab_tuning = strict_fill}),
                        634u),
            "quasi_opaque_fill_ratio=1.0 must separate 1-px alpha corner wall from 100% opaque wall");
    OklabTuningParams no_cont{};
    no_cont.attr_container_weight = 0.0f;
    const auto cnt_no_w = svc.findSimilar(ctx, {.item_id = 620u, .profile = SimilarityProfile::Balanced,
                                                .min_score = kDefaultOklabMinScore, .oklab_tuning = no_cont});
    require((scoreForId(cnt, 621u) - scoreForId(cnt, 622u)) >
                (scoreForId(cnt_no_w, 621u) - scoreForId(cnt_no_w, 622u)) + 0.005f,
            "attr_container_weight=0.0 must reduce container vs armor score separation");
    Domain::ItemDefinitionStore meta_store;
    auto ft_a = makeItem(700u, 1u); ft_a.flags = Domain::ItemFlag::FullTile;
    auto ft_b = makeItem(701u, 1u); ft_b.flags = Domain::ItemFlag::FullTile;
    auto ft_no = makeItem(702u, 1u);
    auto cont_a = makeItem(705u, 1u); cont_a.item_type = Domain::ItemTypeEnum::Container; cont_a.volume = 12u;
    meta_store.setItems({ft_a, ft_b, ft_no, makeItem(703u, 1u, 2u, 1u), makeItem(704u, 1u, 2u, 2u), cont_a});
    SemanticFlagTable flags_tbl; flags_tbl.ensureBuilt(&meta_store, nullptr, 1u, 1u);
    SmartMetaTable meta_tbl; meta_tbl.ensureBuilt(&meta_store, flags_tbl, nullptr, 1u, 1u);
    const auto* m_ft_a = meta_tbl.find(700u); const auto* m_ft_b = meta_tbl.find(701u);
    const auto* m_ft_no = meta_tbl.find(702u); const auto* m_2x1 = meta_tbl.find(703u);
    const auto* m_2x2 = meta_tbl.find(704u); const auto* m_cont = meta_tbl.find(705u);
    require(m_ft_a && m_ft_b && m_ft_no && m_2x1 && m_2x2 && m_cont &&
                std::abs(computeSmartAttributeSimilarity(*m_ft_a, *m_ft_b) - 1.0) < 1e-9 &&
                computeSmartAttributeSimilarity(*m_ft_a, *m_ft_no) < 0.90 &&
                computeSmartAttributeSimilarity(*m_2x1, *m_2x2) > computeSmartAttributeSimilarity(*m_ft_no, *m_2x1) &&
                computeSmartAttributeSimilarity(*m_ft_no, *m_2x1) > 0.85 &&
                computeSmartAttributeSimilarity(*m_cont, *m_ft_no) < 0.55 &&
                computeSmartAttributeSimilarity(*m_cont, *m_ft_no, no_cont) >
                    computeSmartAttributeSimilarity(*m_cont, *m_ft_no) + 0.25,
            "SmartMetaTable must respect FullTile, footprint, and attr_container_weight=0.0");
    std::cout << "[PASS] OKLab Hybrid smart-ranking & OklabTuningParams\n";
}

void testCacheQ8EpochQ3AndIncrementalStepping() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeSolidSprite(80u, 140u, 80u, 255u));

    Domain::ItemDefinitionStore store;
    std::vector<Domain::ItemType> items;
    for (uint16_t id = 400u; id < 425u; ++id) items.push_back(makeItem(id, 1u));
    store.setItems(std::move(items));
    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService sync_svc; sync_svc.indexAll(ctx);
    VisualSimilarityService step_svc;
    size_t steps = 0u;
    while (step_svc.stepIndexingCount(ctx, 4u)) { ++steps; require(!step_svc.isIndexed(ctx), "Not indexed while stepping"); }
    require(steps >= 5u && step_svc.isIndexed(ctx) && step_svc.getIndexedEntries() == sync_svc.getIndexedEntries(),
            "stepIndexingCount must produce exact same index as indexAll");
    VisualSimilarityService budget_svc;
    while (budget_svc.stepIndexing(ctx, std::chrono::microseconds{0})) {}
    require(budget_svc.getIndexedEntries() == sync_svc.getIndexedEntries(), "stepIndexing(0us) must match indexAll");

    const auto top3 = sync_svc.findSimilar(ctx, {.item_id = 400u, .max_results = 3u});
    require(top3.size() == 3u && top3[0].item_id == 401u && top3[1].item_id == 402u && top3[2].item_id == 403u,
            "Tie-break must sort ascending by item_id");
    const auto top300 = sync_svc.findSimilar(ctx, {.item_id = 400u, .max_results = 300u});
    require(top300.size() == 24u, "Q8 fix: max_results=3 must NOT poison cache for 300");

    VisualSimilarityContext ctx_cat2 = ctx;
    ctx_cat2.catalog_epoch = 2u;
    require(!sync_svc.isIndexed(ctx_cat2) &&
                sync_svc.findSimilar(ctx_cat2, {.item_id = 400u}).empty() &&
                !sync_svc.isIndexed(ctx),
            "Q3 fix: catalog_epoch mismatch must invalidate and auto-reset");

    sync_svc.indexAll(ctx_cat2);
    VisualSimilarityContext ctx_brush2 = ctx_cat2;
    ctx_brush2.brush_epoch = 2u;
    require(!sync_svc.isIndexed(ctx_brush2) &&
                sync_svc.findSimilar(ctx_brush2, {.item_id = 400u}).empty(),
            "Q3 fix: brush_epoch mismatch must invalidate and auto-reset");
    std::cout << "[PASS] Q8 result cache, Q3 epoch invalidation & incremental stepping\n";
}

void testP09BinaryCacheCodecAndBackgroundIndexing() {
    TestHarness::ScopedTempDir tmp("tme_vis_sim_cache");
    const auto cache_dir = tmp.path / "visual_similarity_cache";

    auto sprites = std::make_shared<MockSpriteSource>();
    for (uint32_t i = 1u; i <= 20u; ++i) {
        sprites->setSprite(i, makeSprite(32u, 32u, [i](int x, int y) {
            if ((i % 2u != 0u) && !(x >= 4 && x < 28 && y >= 4 && y < 28))
                return std::array<uint8_t, 4>{0u, 0u, 0u, 0u};
            return std::array<uint8_t, 4>{static_cast<uint8_t>((i * 19u) & 0xFFu),
                                          static_cast<uint8_t>((x * 7u + i * 11u) & 0xFFu),
                                          static_cast<uint8_t>((y * 5u + i * 13u) & 0xFFu), 255u};
        }));
    }

    Domain::ItemDefinitionStore store;
    std::vector<Domain::ItemType> items;
    for (uint16_t i = 1u; i <= 20u; ++i) items.push_back(makeItem(static_cast<uint16_t>(500u + i), i));
    store.setItems(std::move(items));

    const uint64_t fp1 = VisualSimilarityService::computeClientAssetFingerprint(&store, sprites.get());
    require(fp1 != 0u, "Asset fingerprint must be non-zero");

    const auto expected_path = IO::VisualIndexCacheCodec::cacheFilePathForFingerprint(cache_dir, fp1);
    require(expected_path.filename().u8string().starts_with(u8"visual_index_") &&
                expected_path.extension() == ".bin" &&
                expected_path.filename().u8string().size() == 33u,
            "Cache filename must match visual_index_<16-hex-fingerprint>.bin");

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u,
                                .cache_dir = cache_dir, .enable_disk_cache = true};
    VisualSimilarityService sync_svc;
    sync_svc.indexAll(ctx);

    // Direct codec round-trip + fingerprint/scorer mismatch + corrupt payload checksum
    VisualIndexSnapshot snap;
    snap.header = {.schema_version = kVisualIndexCacheSchemaVersion, .scorer_flags = kVisualIndexScorerFlags,
                   .content_fingerprint = fp1, .item_count = static_cast<uint32_t>(sync_svc.getIndexedEntries().size())};
    snap.entries = sync_svc.getIndexedEntries();
    const auto direct_path = tmp.path / "direct_roundtrip.bin";
    require(IO::VisualIndexCacheCodec::saveToFile(direct_path, snap).ok, "saveToFile failed");
    const auto loaded = IO::VisualIndexCacheCodec::loadFromFile(direct_path, fp1, kVisualIndexScorerFlags);
    require(loaded.has_value() && loaded->entries == snap.entries, "Binary round-trip mismatch");
    require(!IO::VisualIndexCacheCodec::loadFromFile(direct_path, fp1 ^ 1ULL, kVisualIndexScorerFlags).has_value() &&
                !IO::VisualIndexCacheCodec::loadFromFile(direct_path, fp1, kVisualIndexScorerFlags ^ 1u).has_value(),
            "Fingerprint/scorer mismatch must return nullopt");
    {
        std::fstream f(direct_path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekg(40, std::ios::beg); char b = 0; f.read(&b, 1); b ^= static_cast<char>(0xFF);
        f.seekp(40, std::ios::beg); f.write(&b, 1);
    }
    require(!IO::VisualIndexCacheCodec::loadFromFile(direct_path, fp1, kVisualIndexScorerFlags).has_value(),
            "Corrupt checksum must return nullopt");
    const auto readme_dir = tmp.path / "readme_test";
    require(IO::VisualIndexCacheCodec::ensureCacheReadme(readme_dir) &&
                std::filesystem::is_regular_file(readme_dir / "README.md"), "ensureCacheReadme failed");
    { std::ofstream out(readme_dir / "README.md", std::ios::trunc); out << "KEEP_ME"; }
    require(IO::VisualIndexCacheCodec::ensureCacheReadme(readme_dir), "ensureCacheReadme re-check failed");
    { std::ifstream in(readme_dir / "README.md"); std::string line; std::getline(in, line);
      require(line == "KEEP_ME", "ensureCacheReadme must preserve existing README.md"); }
    sprites->state().cached_calls.store(0u); sprites->state().uncached_calls.store(0u);
    sprites->state().thread_local_readers.store(0u);
    VisualSimilarityService bg_svc;
    require(bg_svc.startBackgroundIndexing(ctx), "Cold start must launch background workers");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool done = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (bg_svc.pollBackgroundIndexing()) { done = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(done && bg_svc.isIndexed(ctx) && !bg_svc.getIndexingProgress().loaded_from_cache &&
                bg_svc.getIndexedEntries() == sync_svc.getIndexedEntries() &&
                sprites->state().cached_calls.load() == 0u && sprites->state().thread_local_readers.load() >= 1u &&
                std::filesystem::is_regular_file(expected_path) &&
                std::filesystem::is_regular_file(cache_dir / "README.md"),
            "Cold background indexing, thread-local uncached reads, or cache write failed");

    // Warm start, flag mutation fingerprint check, corrupt cache recovery, asset hash change & cancellation
    sprites->state().uncached_calls.store(0u);
    VisualSimilarityService warm_svc;
    require(!warm_svc.startBackgroundIndexing(ctx) && warm_svc.isIndexed(ctx) &&
                warm_svc.getIndexingProgress().loaded_from_cache &&
                sprites->state().uncached_calls.load() == 0u &&
                warm_svc.getIndexedEntries() == sync_svc.getIndexedEntries(),
            "Warm start must load instantly from binary cache with zero decodes");
    {
        Domain::ItemDefinitionStore mutated_store;
        auto mutated_items = store.getItemTypes();
        mutated_items.front().flags = mutated_items.front().flags | Domain::ItemFlag::Unpassable;
        mutated_store.setItems(std::move(mutated_items));
        const uint64_t fp_flags = VisualSimilarityService::computeClientAssetFingerprint(&mutated_store, sprites.get());
        require(fp_flags != fp1 && fp_flags != 0u, "Mutating item flags must change content fingerprint");
    }
    {
        std::fstream corrupt(expected_path, std::ios::in | std::ios::out | std::ios::binary);
        corrupt.seekg(40, std::ios::beg); char b = 0; corrupt.read(&b, 1); b ^= static_cast<char>(0xAA);
        corrupt.seekp(40, std::ios::beg); corrupt.write(&b, 1);
    }
    VisualSimilarityService recover_svc;
    require(recover_svc.startBackgroundIndexing(ctx), "Corrupt on-disk cache must trigger background rebuild");
    while (!recover_svc.pollBackgroundIndexing()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    require(!recover_svc.getIndexingProgress().loaded_from_cache &&
                recover_svc.getIndexedEntries() == sync_svc.getIndexedEntries() &&
                IO::VisualIndexCacheCodec::loadFromFile(expected_path, fp1, kVisualIndexScorerFlags).has_value(),
            "Rebuild after corrupt cache must restore valid binary file");
    sprites->state().fingerprint = 0xDEADBEEF12345678ULL;
    const uint64_t fp2 = VisualSimilarityService::computeClientAssetFingerprint(&store, sprites.get());
    require(fp2 != fp1, "Changing sprite fingerprint must change asset hash");
    VisualSimilarityService rebuild_svc;
    require(rebuild_svc.startBackgroundIndexing(ctx), "Asset hash mismatch must rebuild");
    while (!rebuild_svc.pollBackgroundIndexing()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    require(!rebuild_svc.getIndexingProgress().loaded_from_cache &&
                std::filesystem::is_regular_file(IO::VisualIndexCacheCodec::cacheFilePathForFingerprint(cache_dir, fp2)),
            "Rebuild must save new fingerprint cache file");
    sprites->state().decode_delay = std::chrono::milliseconds(2);
    sprites->state().fingerprint = 0x9988776655443322ULL;
    VisualSimilarityService cancel_svc;
    require(cancel_svc.startBackgroundIndexing(ctx) && cancel_svc.isBackgroundIndexing(), "Slow job should launch background workers");
    cancel_svc.stopBackgroundIndexing();
    require(!cancel_svc.isBackgroundIndexing() && !cancel_svc.isIndexed(ctx), "stopBackgroundIndexing must stop and join cleanly");
    require(cancel_svc.startBackgroundIndexing(ctx), "Restart slow job failed");
    cancel_svc.onClientUnloaded();
    require(!cancel_svc.isBackgroundIndexing() && !cancel_svc.isIndexed(ctx), "onClientUnloaded must stop workers and clear index");
    std::cout << "[PASS] P09 Binary cache codec, hash keying & background jthread indexing\n";
}

} // namespace

int main() {
    try {
        testUncachedReadsAndClassicAHashAndDice();
        testTenStageSuggestionFilterAndSemanticFlags();
        testP08OklabHybridProfilesAndClassicParity();
        testOklabHybridSmartRankingRegressions();
        testCacheQ8EpochQ3AndIncrementalStepping();
        testP09BinaryCacheCodecAndBackgroundIndexing();
        std::cout << "ALL VisualSimilarityTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "TEST FAILED: " << e.what() << "\n";
        return 1;
    }
}
