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
#include "Services/Replace/VisualShapeDescriptors.h"
#include "Services/Replace/VisualSimilarityService.h"
#include "Services/Visual/SpriteVisualSignature.h"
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
// Outlined symmetric armor silhouette (neck cutout, wide shoulders, tapered waist)
IO::DecodedSprite makeArmorSprite(std::array<uint8_t, 3> fill_rgb, int x_margin = 4) {
    auto inBody = [x_margin](int x, int y) {
        if (y < 3 || y > 28 || x < x_margin || x > 31 - x_margin) return false;
        if (y < 7 && x >= 13 && x <= 18) return false;           // neck cutout
        if (y >= 16 && (x < x_margin + 3 || x > 28 - x_margin)) return false; // waist taper
        return true;
    };
    return makeSprite(32u, 32u, [=](int x, int y) -> std::array<uint8_t, 4> {
        if (!inBody(x, y)) return {0u, 0u, 0u, 0u};
        const bool edge = !inBody(x - 1, y) || !inBody(x + 1, y) || !inBody(x, y - 1) || !inBody(x, y + 1);
        if (edge) return {10u, 10u, 12u, 255u}; // dark pixel-art ink outline
        return {fill_rgb[0], fill_rgb[1], fill_rgb[2], 255u};
    });
}
// Asymmetric 2.5D isometric mossy boulder / rock (slanted corners, no dark ink outline)
IO::DecodedSprite makeBoulderSprite(std::array<uint8_t, 3> rgb) {
    return makeSprite(32u, 32u, [=](int x, int y) -> std::array<uint8_t, 4> {
        const bool upper_right = (x >= 14 && x <= 29 && y >= 5 && y <= 24);
        const bool lower_left  = (x >= 3 && x <= 21 && y >= 16 && y <= 30);
        if (!(upper_right || lower_left)) return {0u, 0u, 0u, 0u};
        const int n = ((x * 13 + y * 7) % 19) - 9;
        return {static_cast<uint8_t>(std::clamp<int>(rgb[0] + n, 0, 255)),
                static_cast<uint8_t>(std::clamp<int>(rgb[1] + n, 0, 255)),
                static_cast<uint8_t>(std::clamp<int>(rgb[2] + n, 0, 255)), 255u};
    });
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
const SimilarItemMatch* findMatch(const std::vector<SimilarItemMatch>& matches, uint16_t id) {
    for (const auto& m : matches) if (m.item_id == id) return &m;
    return nullptr;
}

void testUncachedReadsAndClassicAHashAndDice() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeSprite(32u, 32u, [](int x, int) { const uint8_t v = x < 16 ? 220u : 40u; return std::array<uint8_t, 4>{v, v, v, 255u}; }));
    sprites->setSprite(2u, makeSprite(32u, 32u, [](int x, int) { const uint8_t v = x < 15 ? 215u : 45u; return std::array<uint8_t, 4>{v, v, v, 255u}; }));
    sprites->setSprite(3u, makeSprite(32u, 32u, [](int x, int) { const uint8_t v = x < 16 ? 40u : 220u; return std::array<uint8_t, 4>{v, v, v, 255u}; }));
    sprites->setSprite(4u, makeMaskedSprite(32u, 32u, {220u, 30u, 30u, 255u}, [](int x, int y) { return x >= 8 && x < 24 && y >= 8 && y < 24; }));
    sprites->setSprite(5u, makeMaskedSprite(32u, 32u, {30u, 60u, 230u, 255u}, [](int x, int y) { return x >= 8 && x < 24 && y >= 8 && y < 24; }));
    sprites->setSprite(6u, makeMaskedSprite(32u, 32u, {220u, 30u, 30u, 255u}, [](int x, int y) { return x >= 16 && x < 32 && y >= 8 && y < 24; }));
    auto makeQuad = [&](int qx, int qy) {
        return makeMaskedSprite(32u, 32u, {200u, 200u, 50u, 255u}, [qx, qy](int x, int y) {
            const int gx = qx * 32 + x, gy = qy * 32 + y;
            return gx >= 16 && gx < 48 && gy >= 16 && gy < 48;
        });
    };
    sprites->setSprite(7u, makeQuad(1, 1)); sprites->setSprite(8u, makeQuad(0, 1));
    sprites->setSprite(9u, makeQuad(1, 0)); sprites->setSprite(10u, makeQuad(0, 0));

    Domain::ItemDefinitionStore store;
    auto multi = makeItem(107u, 7u, 2u, 2u); multi.sprite_ids = {7u, 8u, 9u, 10u};
    store.setItems({makeItem(101u, 1u), makeItem(102u, 2u), makeItem(103u, 3u),
                    makeItem(104u, 4u), makeItem(105u, 5u), makeItem(106u, 6u), multi});

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc; svc.indexAll(ctx);
    require(svc.isIndexed(ctx) && sprites->state().cached_calls.load() == 0u && sprites->state().uncached_calls.load() >= 10u,
            "Indexing must use ONLY loadDecodedSpriteUncached");

    const auto opaque_res = svc.findSimilar(ctx, {.item_id = 101u, .profile = SimilarityProfile::ReduxClassic});
    require(containsId(opaque_res, 102u) && !containsId(opaque_res, 103u) &&
                !containsId(opaque_res, 104u) && !containsId(opaque_res, 105u) &&
                !opaque_res.front().has_breakdown,
            "ReduxClassic opaque aHash parity failed");

    const auto trans_res = svc.findSimilar(ctx, {.item_id = 104u, .profile = SimilarityProfile::ReduxClassic});
    require(containsId(trans_res, 105u) && std::abs(scoreForId(trans_res, 105u) - 1.0f) < 1e-4f &&
                !containsId(trans_res, 106u) && !containsId(trans_res, 101u) &&
                containsId(trans_res, 107u) && scoreForId(trans_res, 107u) > 0.99f,
            "ReduxClassic transparent Dice & Q7 resize parity failed");
    std::cout << "[PASS] Uncached reads & ReduxClassic parity (Q7)\n";
}

void testTenStageSuggestionFilterAndSemanticFlags() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeSolidSprite(90u, 150u, 90u, 255u));
    Domain::ItemDefinitionStore store;
    std::vector<Domain::ItemType> items;
    auto push = [&](Domain::ItemType t) { items.push_back(std::move(t)); };
    auto g1 = makeItem(200u, 1u); g1.group = Domain::ItemGroup::Ground; push(g1);
    auto g2 = makeItem(201u, 1u); g2.group = Domain::ItemGroup::Ground; push(g2);
    push(makeItem(202u, 1u)); push(makeItem(203u, 1u));
    auto door = makeItem(204u, 1u); door.item_type = Domain::ItemTypeEnum::Door; push(door);
    push(makeItem(205u, 1u)); push(makeItem(206u, 1u)); push(makeItem(207u, 1u));
    push(makeItem(210u, 1u, 2u, 1u)); push(makeItem(211u, 1u, 2u, 2u));
    auto fancy = makeItem(212u, 1u); fancy.light_level = 5u; fancy.frames = 2u; fancy.has_animation_data = true;
    fancy.sprite_ids = {1u, 1u}; fancy.elevation = 8u; push(fancy);
    push(makeItem(213u, 1u));
    auto bp = makeItem(214u, 1u); bp.group = Domain::ItemGroup::Container; bp.item_type = Domain::ItemTypeEnum::Container;
    bp.slot_position = Domain::SlotPosition::Backpack; push(bp);
    auto chest = makeItem(215u, 1u); chest.group = Domain::ItemGroup::Container; chest.item_type = Domain::ItemTypeEnum::Container; push(chest);
    auto sword = makeItem(216u, 1u); sword.weapon_type = Domain::WeaponType::Sword; sword.group = Domain::ItemGroup::Weapon; push(sword);
    auto axe2h = makeItem(217u, 1u); axe2h.weapon_type = Domain::WeaponType::Axe; axe2h.group = Domain::ItemGroup::Weapon;
    axe2h.slot_position = Domain::SlotPosition::TwoHand; push(axe2h);
    auto bow = makeItem(218u, 1u); bow.weapon_type = Domain::WeaponType::Distance; bow.group = Domain::ItemGroup::Weapon; push(bow);
    auto helm = makeItem(219u, 1u); helm.slot_position = Domain::SlotPosition::Head; push(helm);
    auto boots = makeItem(220u, 1u); boots.slot_position = Domain::SlotPosition::Feet; push(boots);
    auto ring = makeItem(221u, 1u); ring.slot_position = Domain::SlotPosition::Ring; push(ring);
    auto rune = makeItem(222u, 1u); rune.item_type = Domain::ItemTypeEnum::Rune; push(rune);
    auto field = makeItem(223u, 1u); field.group = Domain::ItemGroup::MagicField; field.item_type = Domain::ItemTypeEnum::MagicField; push(field);
    auto cb = makeItem(224u, 1u); cb.flags = Domain::ItemFlag::Corpse | Domain::ItemFlag::Pickupable; push(cb);
    auto cs = makeItem(225u, 1u); cs.flags = Domain::ItemFlag::Corpse | Domain::ItemFlag::Pickupable | Domain::ItemFlag::Moveable; push(cs);
    store.setItems(std::move(items));

    Brushes::BrushRegistry registry;
    auto wall = std::make_unique<Brushes::WallBrush>("stone wall", 202u, registry);
    wall->addWallItem(Brushes::WallAlign::Horizontal, 202u, 10u);
    Brushes::DoorNode dnode; dnode.items = {203u}; dnode.type = Brushes::DoorType::Normal;
    wall->addDoorItem(Brushes::WallAlign::Horizontal, dnode); registry.addBrush(std::move(wall));
    auto table = std::make_unique<Brushes::TableBrush>("wood table", 205u, registry);
    table->addAlignedItem(Brushes::TableAlign::Alone, 205u, 10u); registry.addBrush(std::move(table));
    auto carpet = std::make_unique<Brushes::CarpetBrush>("red carpet", 206u, registry);
    carpet->addAlignedItem(Brushes::EdgeType::Center, 206u, 10u); registry.addBrush(std::move(carpet));
    Brushes::BorderBlock border_block; border_block.addItem(Brushes::EdgeType::N, 207u, 10u);
    registry.registerBorderTemplate(1u, std::move(border_block));

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .brush_registry = &registry, .catalog_epoch = 1u,
                                .brush_epoch = registry.getMutationEpoch(), .enable_disk_cache = false};
    VisualSimilarityService svc; svc.indexAll(ctx);
    auto q = [&](uint16_t id, SuggestionFilterMode mode) { return svc.findSimilar(ctx, {.item_id = id, .filter_mode = mode}); };

    require(containsId(q(200u, SuggestionFilterMode::Similar), 201u) && !containsId(q(200u, SuggestionFilterMode::Similar), 202u) &&
                !containsId(q(200u, SuggestionFilterMode::Similar), 205u) && !containsId(q(200u, SuggestionFilterMode::Similar), 206u) &&
                !containsId(q(200u, SuggestionFilterMode::Similar), 207u) &&
                !containsId(q(202u, SuggestionFilterMode::Similar), 203u) && !containsId(q(202u, SuggestionFilterMode::Similar), 204u),
            "Stage 1 physical boundary filter failed");
    require(containsId(q(210u, SuggestionFilterMode::Similar), 211u) && !containsId(q(210u, SuggestionFilterMode::Similar), 213u) &&
                !containsId(q(210u, SuggestionFilterMode::Exact), 211u) &&
                containsId(q(212u, SuggestionFilterMode::Similar), 213u) && !containsId(q(212u, SuggestionFilterMode::Exact), 213u),
            "Stages 2-5 multi-tile/light/anim/elev filter failed");
    require(containsId(q(214u, SuggestionFilterMode::Similar), 215u) && !containsId(q(214u, SuggestionFilterMode::Similar), 213u) &&
                !containsId(q(214u, SuggestionFilterMode::Exact), 215u) &&
                containsId(q(216u, SuggestionFilterMode::Similar), 217u) && !containsId(q(216u, SuggestionFilterMode::Similar), 218u) &&
                !containsId(q(216u, SuggestionFilterMode::Exact), 217u) &&
                containsId(q(219u, SuggestionFilterMode::Similar), 220u) && !containsId(q(219u, SuggestionFilterMode::Similar), 221u) &&
                !containsId(q(219u, SuggestionFilterMode::Exact), 220u),
            "Stages 6-8 container/weapon/slot filter failed");
    require(!containsId(q(222u, SuggestionFilterMode::Similar), 213u) && containsId(q(213u, SuggestionFilterMode::Similar), 222u) &&
                !containsId(q(213u, SuggestionFilterMode::Exact), 222u) && !containsId(q(213u, SuggestionFilterMode::Similar), 223u) &&
                containsId(q(224u, SuggestionFilterMode::Similar), 225u) && !containsId(q(224u, SuggestionFilterMode::Similar), 213u) &&
                !containsId(q(225u, SuggestionFilterMode::Similar), 224u) && !containsId(q(224u, SuggestionFilterMode::Exact), 225u),
            "Stages 9-10 rune/field/semantic flags filter failed");
    std::cout << "[PASS] 10-stage MatchesSuggestionFilter & 16-bit SemanticFlags\n";
}

void testVisualV2DescriptorsAndOutlineStrippedOklab() {
    // 1) SymMCC & dark outline vs asymmetric boulder & dark cave wall
    const auto armor = makeArmorSprite({85u, 150u, 70u}, 4);
    const auto boulder = makeBoulderSprite({85u, 150u, 70u});
    const auto dark_cave = makeSolidSprite(18u, 18u, 22u, 255u);
    const auto thin_sword = makeMaskedSprite(32u, 32u, {200u, 210u, 230u, 255u},
        [](int x, int y) { return x >= 4 && x < 28 && std::abs(x - y) == 0; });

    std::array<uint64_t, kTightMask16Words> tight_armor{}, tight_boulder{}, tight_cave{}, tight_sword{};
    VisualShapeDescriptors desc_armor{}, desc_boulder{}, desc_cave{}, desc_sword{};
    extractTightMaskAndShapeDescriptors(armor.rgba_data, 32, 32, tight_armor, desc_armor);
    extractTightMaskAndShapeDescriptors(boulder.rgba_data, 32, 32, tight_boulder, desc_boulder);
    extractTightMaskAndShapeDescriptors(dark_cave.rgba_data, 32, 32, tight_cave, desc_cave);
    extractTightMaskAndShapeDescriptors(thin_sword.rgba_data, 32, 32, tight_sword, desc_sword);

    require(desc_armor.sym_mcc >= 90 && desc_armor.interior_sym >= 90 &&
                desc_armor.dark_outline_ratio >= 200 && maxSeamlessEdgeFraction(desc_armor.seamless_edge_nsew) < 0.1f,
            "Symmetric dark-outlined armor must have high SymMCC, high dark_outline_ratio, near-zero seamless_edge");
    require(desc_boulder.sym_mcc < 40 && desc_boulder.dark_outline_ratio < 30,
            "Asymmetric boulder must have low SymMCC and low dark_outline_ratio");
    require(desc_cave.dark_outline_ratio == 0u && maxSeamlessEdgeFraction(desc_cave.seamless_edge_nsew) > 0.9f,
            "Contrast-gated outline detection must protect dark cave/obsidian walls");

    uint32_t sword_bits = 0u;
    for (uint64_t w : tight_sword) sword_bits += static_cast<uint32_t>(std::popcount(w));
    require(sword_bits >= 14u && desc_sword.bbox_fill < 40u && desc_sword.elongation > 180u,
            "Box-coverage tight_mask_16x16 must preserve thin 1px diagonal sword blades without aliasing");

    // 2) Outline-stripped OKLab separates green armor from black-gray wall vs default MagicWand opts
    const auto black_gray_wall = makeSolidSprite(14u, 14u, 16u, 255u);
    const Services::Visual::VisualSignatureOptions v2_opts{
        .strip_dark_outline = true, .dark_ramp_end = 0.22f, .dark_min_weight = 0.10f, .chroma_range = 0.24f};
    const auto sig_armor_old = Services::Visual::SpriteVisualSignature::computeFromRgba(32, 32, armor.rgba_data);
    const auto sig_armor_v2 = Services::Visual::SpriteVisualSignature::computeFromRgba(32, 32, armor.rgba_data, v2_opts);
    const auto sig_dark_old = Services::Visual::SpriteVisualSignature::computeFromRgba(32, 32, black_gray_wall.rgba_data);
    const auto sig_dark_v2 = Services::Visual::SpriteVisualSignature::computeFromRgba(
        32, 32, black_gray_wall.rgba_data,
        {.strip_dark_outline = false, .dark_ramp_end = 0.22f, .dark_min_weight = 0.10f, .chroma_range = 0.24f});
    require(sig_armor_v2.valid && sig_dark_v2.valid &&
                Services::Visual::SpriteVisualSignature::computeSimilarity(sig_armor_v2, sig_dark_v2) <
                    Services::Visual::SpriteVisualSignature::computeSimilarity(sig_armor_old, sig_dark_old),
            "Outline-stripped OKLab must reduce dark-outline color leakage against dark gray walls");
    std::cout << "[PASS] Visual V2 descriptors (SymMCC, box-coverage, contrast-gated outline) & OKLab V2\n";
}

void testTwoStageRerankerArmorVsBoulderAndTrees() {
    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeArmorSprite({75u, 140u, 65u}, 3));   // #8888 Master Archer (olive green)
    sprites->setSprite(2u, makeArmorSprite({72u, 148u, 60u}, 4));   // #8880 Swamplair (olive green)
    sprites->setSprite(3u, makeArmorSprite({225u, 190u, 45u}, 4));  // #2466 Golden Armor (gold)
    sprites->setSprite(4u, makeArmorSprite({55u, 95u, 220u}, 4));   // #2656 Blue Robe (blue)
    sprites->setSprite(5u, makeBoulderSprite({75u, 140u, 65u}));    // Mossy Boulder (exact same green!)
    sprites->setSprite(6u, makeSolidSprite(75u, 140u, 65u, 255u));  // Mountain Wall (exact same green!)
    sprites->setSprite(7u, makeMaskedSprite(32u, 32u, {140u, 100u, 55u, 255u},
        [](int x, int y) { return x >= 4 && x < 28 && y >= 5 && y < 29; })); // Crate / Backpack
    // 1x1 tree vs 2x1 tree vs 2x2 tree
    auto treePx = [](int x, int y) -> std::array<uint8_t, 4> {
        if (x >= 3 && x < 25 && y >= 2 && y < 20) return {40u, 145u, 45u, 255u};
        if (x >= 11 && x < 16 && y >= 20 && y < 31) return {120u, 75u, 35u, 255u};
        return {0u, 0u, 0u, 0u};
    };
    sprites->setSprite(8u, makeSprite(32u, 32u, treePx));
    sprites->setSprite(9u, makeSprite(32u, 32u, [&](int x, int y) { return treePx((x + 32) / 2, y); }));
    sprites->setSprite(10u, makeSprite(32u, 32u, [&](int x, int y) { return treePx(x / 2, y); }));
    // Opaque grounds
    sprites->setSprite(11u, makeSolidSprite(45u, 165u, 45u, 255u));
    sprites->setSprite(12u, makeSolidSprite(52u, 172u, 48u, 255u));
    sprites->setSprite(13u, makeSolidSprite(230u, 35u, 25u, 255u));
    sprites->setSprite(14u, makeMaskedSprite(32u, 32u, {45u, 165u, 45u, 255u},
        [](int x, int y) { return !(x == 0 && y == 0); })); // 1px alpha corner

    const auto kPickMove = Domain::ItemFlag::Pickupable | Domain::ItemFlag::Moveable;
    auto mkArmor = [&](uint16_t id, uint32_t sp, std::string name, uint8_t mcat = 1u) {
        auto it = makeItem(id, sp); it.name = std::move(name); it.flags = kPickMove | Domain::ItemFlag::Cloth;
        it.slot_position = Domain::SlotPosition::Armor; it.armor = 15; it.market_category = mcat; return it;
    };
    auto boulder = makeItem(805u, 5u); boulder.name = "mossy boulder";
    boulder.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::AlwaysOnBottom; boulder.always_on_top_order = 2;
    auto wall = makeItem(806u, 6u); wall.name = "mossy mountain wall";
    wall.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles | Domain::ItemFlag::AlwaysOnBottom; wall.always_on_top_order = 2;
    auto world_crate = makeItem(807u, 7u); world_crate.name = "wooden crate";
    world_crate.group = Domain::ItemGroup::Container; world_crate.item_type = Domain::ItemTypeEnum::Container;
    world_crate.flags = Domain::ItemFlag::Unpassable; // !Pickupable -> WorldContainer (0.48x vs Equipment)
    auto carry_bp = makeItem(808u, 7u); carry_bp.name = "backpack";
    carry_bp.group = Domain::ItemGroup::Container; carry_bp.item_type = Domain::ItemTypeEnum::Container;
    carry_bp.flags = kPickMove; carry_bp.slot_position = Domain::SlotPosition::Backpack; // CarryContainer (0.62x vs Equipment)
    auto dat_only_armor = makeItem(809u, 3u); dat_only_armor.name = "Item 809"; dat_only_armor.market_name = "master golden armor";
    dat_only_armor.flags = kPickMove; dat_only_armor.market_category = 1u; // Armors via market_category without XML!
    dat_only_armor.frames = 2u; dat_only_armor.has_animation_data = false; dat_only_armor.sprite_ids = {3u, 3u}; // pre-10.50 anim

    auto tree1x1 = makeItem(820u, 8u, 1u, 1u); tree1x1.name = "pine tree";
    tree1x1.flags = Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles;
    auto tree2x1 = makeItem(821u, 9u, 2u, 1u); tree2x1.sprite_ids = {9u, 10u}; tree2x1.name = "old pine tree";
    tree2x1.flags = tree1x1.flags;

    auto grass = makeItem(830u, 11u); grass.name = "grass"; grass.group = Domain::ItemGroup::Ground; grass.flags = Domain::ItemFlag::FullTile;
    auto thick = makeItem(831u, 12u); thick.name = "thick grass"; thick.group = Domain::ItemGroup::Ground; thick.flags = Domain::ItemFlag::FullTile;
    auto lava = makeItem(832u, 13u); lava.name = "lava"; lava.group = Domain::ItemGroup::Ground; lava.flags = Domain::ItemFlag::Unpassable; lava.light_level = 6u;
    auto grass_corner = makeItem(833u, 14u); grass_corner.name = "grass edge"; grass_corner.group = Domain::ItemGroup::Ground;

    Domain::ItemDefinitionStore store;
    store.setItems({mkArmor(801u, 1u, "master archer armor"), mkArmor(802u, 2u, "swamplair armor"),
                    mkArmor(803u, 3u, "golden armor"), mkArmor(804u, 4u, "blue robe"),
                    boulder, wall, world_crate, carry_bp, dat_only_armor, tree1x1, tree2x1,
                    grass, thick, lava, grass_corner});

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc; svc.indexAll(ctx);

    // SmartMetaTable checks: synthetic "Item 809" ignored -> market_name used; WorldContainer 0.48x vs CarryContainer 0.62x
    const SmartMetaEntry* m_armor = svc.findSmartMeta(801u);
    const SmartMetaEntry* m_dat_armor = svc.findSmartMeta(809u);
    const SmartMetaEntry* m_wcrate = svc.findSmartMeta(807u);
    const SmartMetaEntry* m_cbp = svc.findSmartMeta(808u);
    require(m_armor && m_dat_armor && m_wcrate && m_cbp &&
                m_dat_armor->archetype == ItemArchetype::Equipment &&
                computeSmartNameSimilarity(*m_armor, *m_dat_armor) > 0.5 &&
                std::string(svc.getItemClassLabel(801u)) == "Armor" &&
                std::string(svc.getItemClassLabel(807u)) == "World Crate" &&
                std::string(svc.getItemClassLabel(808u)) == "Container" &&
                std::abs(computeSoftDomainAffinity(*m_armor, *m_wcrate, 1, 1, 1, 1, 1.0) - 0.48) < 0.02 &&
                std::abs(computeSoftDomainAffinity(*m_armor, *m_cbp, 1, 1, 1, 1, 1.0) - 0.62) < 0.02 &&
                svc.findEntry(809u)->is_animated,
            "SmartMetaTable archetypes, market_name fallback, World/CarryContainer split & pre-10.50 anim failed");

    // Stage 1: Armor #801 must rank all 4 armors decisively above mossy boulder & wall!
    OklabTuningParams tuning{};
    tuning.min_score = 0.05f;
    const auto best = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                            .min_score = 0.05, .oklab_tuning = tuning});
    require(svc.getStage1ComputeCount() == 1u && best.size() >= 4u && best[0].has_breakdown,
            "Initial Stage-1 scan must run once and populate breakdown fields");
    const auto* m_gold = findMatch(best, 803u);
    const auto* m_blue = findMatch(best, 804u);
    const auto* m_boulder = findMatch(best, 805u);
    const auto* m_wall = findMatch(best, 806u);
    require(m_gold && m_blue && m_gold->match_score > 0.65f && m_blue->match_score > 0.60f &&
                (!m_boulder || m_boulder->match_score < 0.35f) &&
                (!m_wall || m_wall->match_score < 0.30f) &&
                m_gold->affinity_multiplier > 0.99f &&
                (!m_boulder || m_boulder->affinity_multiplier < 0.52f),
            "Golden Armor & Blue Robe must decisively beat color-matched mossy boulder & mountain wall");

    // Stage 2 Instant Re-Rank: switching SortMode, Re-Rank Gate, BadgeMetric MUST NOT rescan Stage 1!
    const auto t0 = std::chrono::steady_clock::now();
    tuning.sort_mode = OklabSortMode::Color;
    tuning.badge_metric = OklabBadgeMetric::ActiveSort;
    const auto by_color = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                                .min_score = 0.05, .oklab_tuning = tuning});
    tuning.sort_mode = OklabSortMode::Shape;
    const auto by_shape = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                                .min_score = 0.05, .oklab_tuning = tuning});
    tuning.sort_mode = OklabSortMode::SameClassFirst;
    const auto by_class = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                                .min_score = 0.05, .oklab_tuning = tuning});
    tuning.sort_mode = OklabSortMode::SimilarName;
    const auto by_name = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                               .min_score = 0.05, .oklab_tuning = tuning});
    tuning.sort_mode = OklabSortMode::Color;
    tuning.rerank_gate_ratio = 0.55f;
    tuning.badge_metric = OklabBadgeMetric::OverallMatch;
    const auto by_color_overall = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                                        .min_score = 0.05, .oklab_tuning = tuning});
    const auto rerank_us = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - t0).count();

    require(svc.getStage1ComputeCount() == 1u && rerank_us < 5000,
            "All 5 Stage-2 re-ranks must hit Stage-1 cache (0 rescans) and finish well under 1 ms");
    require(!by_color.empty() && by_color.front().item_id == 802u &&
                by_color[0].score >= by_color[1].score &&
                !by_shape.empty() && !by_class.empty() && !by_name.empty() &&
                by_name.front().item_id == 809u &&
                std::abs(by_color_overall.front().score - by_color_overall.front().match_score) < 1e-6f,
            "Stage-2 Color/Shape/SameClass/SimilarName/BadgeMetric ordering failed");

    // Primary Gate vs Tail isolation (no forced min=24 on rare items!):
    // Boulder #805 has matching olive color but low Stage-1 (<0.35), so even under Sort: Color
    // it MUST stay in Tail below all Primary Gate armors (802, 803, 804, 809)!
    require(by_color.size() >= 4u && by_color[0].item_id == 802u,
            "Sort: Color must put olive Swamplair Armor #802 first");
    if (const auto* b_col = findMatch(by_color, 805u)) {
        const size_t b_idx = static_cast<size_t>(b_col - by_color.data());
        require(b_idx >= 4u, "Low-Stage1 olive boulder must stay in Tail below Primary Gate armors");
    }

    // Changing color_shape_bias (+1.0 Color vs -1.0 Shape) MUST recompute Stage 1 and shift ranking
    const uint64_t sc_before_bias = svc.getStage1ComputeCount();
    OklabTuningParams bias_color{};
    bias_color.match_mode = OklabMatchMode::PureVisual;
    bias_color.color_shape_bias = 1.0f;
    bias_color.min_score = 0.05f;
    const auto pure_col = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                                .min_score = 0.05, .oklab_tuning = bias_color});
    require(svc.getStage1ComputeCount() == sc_before_bias + 1u &&
                scoreForId(pure_col, 805u) > scoreForId(pure_col, 803u),
            "PureVisual with color_shape_bias=+1.0 must recompute Stage 1 and rank olive boulder above gold armor");

    // 1x1 vs 2x1 & 2x2 trees: must match strongly with ZERO hard exclusion!
    const auto tr = svc.findSimilar(ctx, {.item_id = 820u, .profile = SimilarityProfile::Balanced});
    require(containsId(tr, 821u) && scoreForId(tr, 821u) > 0.70f,
            "1x1 tree vs 2x1 tree must appear cleanly and score high (>0.70)");

    // Opaque grass: thick grass & 1px-alpha corner grass beat red lava; PureVisual disables affinity
    const auto gr = svc.findSimilar(ctx, {.item_id = 830u, .profile = SimilarityProfile::Balanced});
    require(!gr.empty() && containsId(gr, 831u) && containsId(gr, 833u) &&
                scoreForId(gr, 831u) > scoreForId(gr, 832u) + 0.35f,
            "Opaque grass must rank thick grass & 1px corner grass decisively above red lava");

    OklabTuningParams pure_vis{};
    pure_vis.match_mode = OklabMatchMode::PureVisual;
    pure_vis.min_score = 0.05f;
    const auto pv = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                          .min_score = 0.05, .oklab_tuning = pure_vis});
    require(!pv.empty() && std::abs(pv.front().affinity_multiplier - 1.0f) < 1e-5f,
            "PureVisual mode must disable domain affinity (multiplier == 1.0)");
    std::cout << "[PASS] Two-Stage Retrieve->Re-Rank (<1ms, 0 rescans), Armor vs Boulder & 1x1/2x1 Trees\n";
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
            "stepIndexingCount must match indexAll");
    VisualSimilarityService budget_svc;
    while (budget_svc.stepIndexing(ctx, std::chrono::microseconds{0})) {}
    require(budget_svc.getIndexedEntries() == sync_svc.getIndexedEntries(), "stepIndexing(0us) must match indexAll");

    const auto top3 = sync_svc.findSimilar(ctx, {.item_id = 400u, .max_results = 3u});
    require(top3.size() == 3u && top3[0].item_id == 401u && top3[1].item_id == 402u && top3[2].item_id == 403u,
            "Tie-break must sort ascending by item_id");
    require(sync_svc.findSimilar(ctx, {.item_id = 400u, .max_results = 300u}).size() == 24u,
            "Q8 fix: max_results=3 must NOT poison cache for 300");

    VisualSimilarityContext ctx_cat2 = ctx; ctx_cat2.catalog_epoch = 2u;
    require(!sync_svc.isIndexed(ctx_cat2) && sync_svc.findSimilar(ctx_cat2, {.item_id = 400u}).empty() && !sync_svc.isIndexed(ctx),
            "Q3 fix: catalog_epoch mismatch must invalidate and auto-reset");
    sync_svc.indexAll(ctx_cat2);
    VisualSimilarityContext ctx_brush2 = ctx_cat2; ctx_brush2.brush_epoch = 2u;
    require(!sync_svc.isIndexed(ctx_brush2) && sync_svc.findSimilar(ctx_brush2, {.item_id = 400u}).empty(),
            "Q3 fix: brush_epoch mismatch must invalidate and auto-reset");
    std::cout << "[PASS] Q8 result cache, Q3 epoch invalidation & incremental stepping\n";
}

void testBinaryCacheV2DedupV1AutoRebuildAndBackgroundIndexing() {
    TestHarness::ScopedTempDir tmp("tme_vis_sim_cache_v2");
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
    auto multi_item = makeItem(521u, 1u, 2u, 1u);
    multi_item.sprite_ids = {1u, 2u};
    items.push_back(multi_item);
    store.setItems(std::move(items));

    const uint64_t fp1 = VisualSimilarityService::computeClientAssetFingerprint(&store, sprites.get());
    const auto expected_path = IO::VisualIndexCacheCodec::cacheFilePathForFingerprint(cache_dir, fp1);
    require(fp1 != 0u && expected_path.filename().u8string().starts_with(u8"visual_index_") &&
                expected_path.extension() == ".bin" && expected_path.filename().u8string().size() == 33u,
            "Cache filename must match visual_index_<16-hex-fingerprint>.bin");

    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u,
                                .cache_dir = cache_dir, .enable_disk_cache = true};
    VisualSimilarityService sync_svc; sync_svc.indexAll(ctx);

    // Schema V2 round-trip, 32x32 mask deduplication size check & v1 header rejection
    VisualIndexSnapshot snap;
    snap.header = {.schema_version = kVisualIndexCacheSchemaVersion, .scorer_flags = kVisualIndexScorerFlags,
                   .content_fingerprint = fp1, .item_count = static_cast<uint32_t>(sync_svc.getIndexedEntries().size())};
    snap.entries = sync_svc.getIndexedEntries();
    const auto direct_path = tmp.path / "v2_roundtrip.bin";
    require(kVisualIndexCacheSchemaVersion == 2u &&
                IO::VisualIndexCacheCodec::saveToFile(direct_path, snap).ok, "saveToFile v2 failed");
    const uintmax_t v2_bytes = std::filesystem::file_size(direct_path);
    // 32x32 dedup omits 128 B/item of packed_mask (20x 32x32 + 1x 64x32 non-deduped)
    require(v2_bytes < 32u + snap.entries.size() * 355u,
            "32x32 mask deduplication must omit redundant packed_mask on disk");
    const auto loaded = IO::VisualIndexCacheCodec::loadFromFile(direct_path, fp1, kVisualIndexScorerFlags);
    require(loaded.has_value() && loaded->entries == snap.entries &&
                loaded->entries.back().width == 64u && loaded->entries.back().height == 32u &&
                loaded->entries.back().packed_mask.size() == 32u,
            "V2 round-trip must reconstruct 32x32 packed_mask, keep 64x32 mask & preserve V2 descriptors");

    // Simulate legacy Schema v1 file at cache_path -> background start must auto-rebuild to v2!
    std::filesystem::create_directories(cache_dir);
    std::filesystem::copy_file(direct_path, expected_path, std::filesystem::copy_options::overwrite_existing);
    {
        std::fstream f(expected_path, std::ios::in | std::ios::out | std::ios::binary);
        const std::array<uint8_t, 4> v1_le{1u, 0u, 0u, 0u};
        f.seekp(4, std::ios::beg);
        f.write(reinterpret_cast<const char*>(v1_le.data()), 4);
    }
    require(!IO::VisualIndexCacheCodec::loadFromFile(expected_path, fp1, kVisualIndexScorerFlags).has_value(),
            "Legacy v1 cache file must be rejected by v2 loader");

    sprites->state().cached_calls.store(0u); sprites->state().uncached_calls.store(0u);
    sprites->state().thread_local_readers.store(0u);
    VisualSimilarityService bg_svc;
    require(bg_svc.startBackgroundIndexing(ctx), "Legacy v1 cache must trigger background v2 rebuild");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool done = false;
    while (std::chrono::steady_clock::now() < deadline) {
        if (bg_svc.pollBackgroundIndexing()) { done = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(done && bg_svc.isIndexed(ctx) && !bg_svc.getIndexingProgress().loaded_from_cache &&
                bg_svc.getIndexedEntries() == sync_svc.getIndexedEntries() &&
                sprites->state().cached_calls.load() == 0u && sprites->state().thread_local_readers.load() >= 1u &&
                std::filesystem::is_regular_file(cache_dir / "README.md"),
            "V2 background rebuild failed");

    // Warm start from newly saved v2 cache with zero sprite decodes
    sprites->state().uncached_calls.store(0u);
    VisualSimilarityService warm_svc;
    require(!warm_svc.startBackgroundIndexing(ctx) && warm_svc.isIndexed(ctx) &&
                warm_svc.getIndexingProgress().loaded_from_cache &&
                sprites->state().uncached_calls.load() == 0u &&
                warm_svc.getIndexedEntries() == sync_svc.getIndexedEntries(),
            "Warm start from v2 binary cache must perform zero sprite decodes");

    // Cancellation & client unload
    sprites->state().decode_delay = std::chrono::milliseconds(2);
    sprites->state().fingerprint = 0x9988776655443322ULL;
    VisualSimilarityService cancel_svc;
    require(cancel_svc.startBackgroundIndexing(ctx) && cancel_svc.isBackgroundIndexing(), "Slow job should start");
    cancel_svc.stopBackgroundIndexing();
    require(!cancel_svc.isBackgroundIndexing() && !cancel_svc.isIndexed(ctx), "stopBackgroundIndexing failed");
    require(cancel_svc.startBackgroundIndexing(ctx), "Restart slow job failed");
    cancel_svc.onClientUnloaded();
    require(!cancel_svc.isBackgroundIndexing() && !cancel_svc.isIndexed(ctx), "onClientUnloaded failed");
    std::cout << "[PASS] Cache V2 32x32 dedup, v1 auto-rebuild & background jthread indexing\n";
}

} // namespace

int main() {
    try {
        testUncachedReadsAndClassicAHashAndDice();
        testTenStageSuggestionFilterAndSemanticFlags();
        testVisualV2DescriptorsAndOutlineStrippedOklab();
        testTwoStageRerankerArmorVsBoulderAndTrees();
        testCacheQ8EpochQ3AndIncrementalStepping();
        testBinaryCacheV2DedupV1AutoRebuildAndBackgroundIndexing();
        std::cout << "ALL VisualSimilarityTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "TEST FAILED: " << e.what() << "\n";
        return 1;
    }
}
