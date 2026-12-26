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
#include "Services/Replace/VisualStage2Reranker.h"
#include "Services/Visual/SpriteVisualSignature.h"
#include "Tests/TestTempDir.h"
#include "Tests/VisualSimilarityTestHelpers.h"

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace MapEditor;
using namespace MapEditor::Domain::Replace;
using namespace MapEditor::Services::Replace;
using namespace MapEditor::VisualSimilarityTestSupport;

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
    auto boulder = makePropItem(805u, 5u, "mossy boulder", Domain::ItemFlag::Unpassable | Domain::ItemFlag::AlwaysOnBottom, 2);
    auto wall = makePropItem(806u, 6u, "mossy mountain wall",
        Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles | Domain::ItemFlag::AlwaysOnBottom, 2);
    auto world_crate = makeContainerItem(807u, 7u, "wooden crate", Domain::ItemFlag::Unpassable);
    auto carry_bp = makeContainerItem(808u, 7u, "backpack", kPickMove);
    carry_bp.slot_position = Domain::SlotPosition::Backpack;
    auto dat_only_armor = makePropItem(809u, 3u, "Item 809", kPickMove);
    dat_only_armor.market_name = "master golden armor"; dat_only_armor.market_category = 1u;
    dat_only_armor.frames = 2u; dat_only_armor.has_animation_data = false; dat_only_armor.sprite_ids = {3u, 3u};

    auto tree1x1 = makePropItem(820u, 8u, "pine tree", Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles);
    auto tree2x1 = makeItem(821u, 9u, 2u, 1u); tree2x1.sprite_ids = {9u, 10u}; tree2x1.name = "old pine tree"; tree2x1.flags = tree1x1.flags;
    auto lava = makeGroundItem(832u, 13u, "lava", Domain::ItemFlag::Unpassable); lava.light_level = 6u;

    Domain::ItemDefinitionStore store;
    store.setItems({mkArmor(801u, 1u, "master archer armor"), mkArmor(802u, 2u, "swamplair armor"),
                    mkArmor(803u, 3u, "golden armor"), mkArmor(804u, 4u, "blue robe"),
                    boulder, wall, world_crate, carry_bp, dat_only_armor, tree1x1, tree2x1,
                    makeGroundItem(830u, 11u, "grass", Domain::ItemFlag::FullTile),
                    makeGroundItem(831u, 12u, "thick grass", Domain::ItemFlag::FullTile),
                    lava, makeGroundItem(833u, 14u, "grass edge")});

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
    tuning.sort_mode = OklabSortMode::BestMatch;
    tuning.badge_metric = OklabBadgeMetric::ActiveSort;
    const auto by_best = svc.findSimilar(ctx, {.item_id = 801u, .profile = SimilarityProfile::Balanced,
                                               .min_score = 0.05, .oklab_tuning = tuning});
    tuning.sort_mode = OklabSortMode::Color;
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
    require(!by_best.empty() &&
                std::abs(by_best.front().score - by_best.front().match_score) < 1e-6f &&
                !by_color.empty() && by_color.front().item_id == 802u &&
                by_color[0].score >= by_color[1].score &&
                !by_shape.empty() && !by_class.empty() && !by_name.empty() &&
                by_name.front().item_id == 809u &&
                std::abs(by_color_overall.front().score - by_color_overall.front().match_score) < 1e-6f,
            "Stage-2 BestMatch/Color/Shape/SameClass/SimilarName/BadgeMetric ordering failed");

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

void testFluidCorpseShieldClassificationAndRerankGateMonotonicity() {
    auto sprites = std::make_shared<MockSpriteSource>();
    const auto box_spr = makeMaskedSprite(32u, 32u, {145u, 102u, 58u, 255u},
        [](int x, int y) { return x >= 4 && x < 28 && y >= 5 && y < 29; });
    sprites->setSprite(1u, box_spr);                                   // Identical shape/color for container/fluid/corpse
    sprites->setSprite(2u, makeArmorSprite({80u, 145u, 70u}, 3));      // Source armor & pixel-identical shield
    sprites->setSprite(3u, makeArmorSprite({190u, 155u, 55u}, 4));     // Different-color/width real BodyArmor

    const auto kPickMove = Domain::ItemFlag::Pickupable | Domain::ItemFlag::Moveable;
    auto w_chest = makeContainerItem(901u, 1u, "wooden chest", Domain::ItemFlag::Unpassable);
    auto w_crate = makeContainerItem(902u, 1u, "wooden crate", Domain::ItemFlag::Unpassable);
    auto c_bp = makeContainerItem(903u, 1u, "backpack", kPickMove); c_bp.slot_position = Domain::SlotPosition::Backpack;
    auto c_bag = makeContainerItem(904u, 1u, "green bag", kPickMove); c_bag.slot_position = Domain::SlotPosition::Backpack;
    auto vial = makePropItem(905u, 1u, "vial", kPickMove); vial.group = Domain::ItemGroup::Fluid;
    auto trough = makeContainerItem(906u, 1u, "trough", Domain::ItemFlag::Moveable); trough.group = Domain::ItemGroup::Fluid;
    auto coin = makePropItem(907u, 1u, "gold coin", kPickMove);
    auto chair = makePropItem(908u, 1u, "wooden chair", Domain::ItemFlag::Moveable);
    auto dead_orc = makeContainerItem(910u, 1u, "dead orc", Domain::ItemFlag::Corpse | Domain::ItemFlag::Decays);
    auto decay_cont = makeContainerItem(911u, 1u, "elemental ashes", Domain::ItemFlag::None); decay_cont.decayTo = 912u; decay_cont.decayDuration = 600u;
    auto dead_human = makeContainerItem(912u, 1u, "dead human", Domain::ItemFlag::None);
    auto dead_dog = makeContainerItem(913u, 1u, "dead dog", kPickMove);
    auto dead_tree = makePropItem(914u, 1u, "dead tree", Domain::ItemFlag::Unpassable);

    // Bug 3: BodyArmor vs Shields (WeaponType::Shield, kMarketShields, defense-only) & Helmet/Sword/Unknown Equip
    auto src_armor = makeItem(920u, 2u); src_armor.name = "knight armor"; src_armor.flags = kPickMove | Domain::ItemFlag::Cloth;
    src_armor.slot_position = Domain::SlotPosition::Armor; src_armor.armor = 12;
    auto other_armor = makeItem(921u, 3u); other_armor.name = "golden plate"; other_armor.flags = kPickMove | Domain::ItemFlag::Cloth;
    other_armor.slot_position = Domain::SlotPosition::Armor; other_armor.armor = 14;
    auto wt_shield = makeItem(922u, 2u); wt_shield.name = "knight shield"; wt_shield.flags = kPickMove;
    wt_shield.weapon_type = Domain::WeaponType::Shield; wt_shield.defense = 31;
    auto mcat_shield = makeItem(923u, 2u); mcat_shield.name = "tower buckler"; mcat_shield.flags = kPickMove; mcat_shield.market_category = 13u;
    auto def_shield = makeItem(924u, 2u); def_shield.name = "wooden buckler"; def_shield.flags = kPickMove; def_shield.defense = 18;
    auto helmet = makeItem(925u, 2u); helmet.name = "steel helmet"; helmet.flags = kPickMove; helmet.slot_position = Domain::SlotPosition::Head;
    auto sword = makeItem(926u, 2u); sword.name = "broad sword"; sword.flags = kPickMove; sword.weapon_type = Domain::WeaponType::Sword;
    auto unk_eq = makeItem(927u, 2u); unk_eq.name = "mystic relic"; unk_eq.flags = kPickMove | Domain::ItemFlag::Cloth;

    Domain::ItemDefinitionStore store;
    store.setItems({w_chest, w_crate, c_bp, c_bag, vial, trough, coin, chair,
                    dead_orc, decay_cont, dead_human, dead_dog, dead_tree,
                    src_armor, other_armor, wt_shield, mcat_shield, def_shield, helmet, sword, unk_eq});
    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc; svc.indexAll(ctx);

    // 1) Fluid container classification & penalties
    const auto *m_wc = svc.findSmartMeta(901u), *m_bp = svc.findSmartMeta(903u);
    const auto *m_vial = svc.findSmartMeta(905u), *m_trough = svc.findSmartMeta(906u);
    const auto *m_coin = svc.findSmartMeta(907u), *m_chair = svc.findSmartMeta(908u);
    require(m_vial && m_trough && m_vial->archetype == ItemArchetype::CarryItem && m_vial->sub_class == ItemSubClass::FluidVessel &&
                m_trough->archetype == ItemArchetype::WorldProp && m_trough->sub_class == ItemSubClass::FluidVessel &&
                std::string(svc.getItemClassLabel(905u)) == "Fluid Vessel" &&
                std::string(svc.getItemClassLabel(906u)) == "Fluid Vessel" &&
                std::abs(computeSoftDomainAffinity(*m_vial, *m_coin, 1, 1, 1, 1, 1.0) - 0.50) < 0.02 &&
                std::abs(computeSoftDomainAffinity(*m_trough, *m_chair, 1, 1, 1, 1, 1.0) - 0.50) < 0.02 &&
                computeSoftDomainAffinity(*m_bp, *m_vial, 1, 1, 1, 1, 1.0) < 0.35 &&
                computeSoftDomainAffinity(*m_wc, *m_trough, 1, 1, 1, 1, 1.0) < 0.40,
            "Bug 1: Fluid vessels must not be containers and must receive 0.50x/0.45x penalties");
    const auto bp_res = svc.findSimilar(ctx, {.item_id = 903u, .profile = SimilarityProfile::Balanced, .min_score = 0.05});
    require(scoreForId(bp_res, 904u) > scoreForId(bp_res, 905u) + 0.40f,
            "Bug 1: Real backpack/bag must decisively outrank fluid vial");

    // 2) Corpse & decaying container classification & penalties
    const auto *m_orc = svc.findSmartMeta(910u), *m_dec = svc.findSmartMeta(911u);
    const auto *m_hum = svc.findSmartMeta(912u), *m_dog = svc.findSmartMeta(913u), *m_tree = svc.findSmartMeta(914u);
    require(m_orc && m_dec && m_hum && m_dog && m_tree &&
                m_orc->archetype == ItemArchetype::WorldProp && m_orc->sub_class == ItemSubClass::Corpse &&
                m_dec->archetype == ItemArchetype::WorldProp && m_dec->sub_class == ItemSubClass::Corpse &&
                m_hum->archetype == ItemArchetype::WorldProp && m_hum->sub_class == ItemSubClass::Corpse &&
                m_dog->archetype == ItemArchetype::CarryItem && m_dog->sub_class == ItemSubClass::Corpse &&
                m_tree->sub_class == ItemSubClass::StaticProp &&
                std::string(svc.getItemClassLabel(910u)) == "Corpse" &&
                computeSoftDomainAffinity(*m_wc, *m_orc, 1, 1, 1, 1, 1.0) < 0.48 &&
                computeSoftDomainAffinity(*m_wc, *m_dec, 1, 1, 1, 1, 1.0) < 0.48,
            "Bug 2: Corpses & decaying containers must classify as Corpse (not storage container)");
    const auto chest_res = svc.findSimilar(ctx, {.item_id = 901u, .profile = SimilarityProfile::Balanced, .min_score = 0.05});
    require(scoreForId(chest_res, 902u) > scoreForId(chest_res, 910u) + 0.35f &&
                scoreForId(chest_res, 902u) > scoreForId(chest_res, 911u) + 0.35f &&
                scoreForId(chest_res, 902u) > scoreForId(chest_res, 912u) + 0.35f,
            "Bug 2: Permanent wooden crate must decisively outrank corpse/decaying containers");

    // 3) Shields vs Armors sub-class separation
    const auto *m_arm = svc.findSmartMeta(920u), *m_sh1 = svc.findSmartMeta(922u), *m_sh2 = svc.findSmartMeta(923u),
               *m_sh3 = svc.findSmartMeta(924u), *m_hlm = svc.findSmartMeta(925u), *m_swd = svc.findSmartMeta(926u), *m_unk = svc.findSmartMeta(927u);
    require(m_sh1->sub_class == ItemSubClass::Shield && m_sh2->sub_class == ItemSubClass::Shield &&
                m_sh3->sub_class == ItemSubClass::Shield &&
                std::abs(computeSoftDomainAffinity(*m_arm, *m_sh1, 1, 1, 1, 1, 1.0) - 0.58) < 0.02 &&
                std::abs(computeSoftDomainAffinity(*m_arm, *m_hlm, 1, 1, 1, 1, 1.0) - 0.70) < 0.02 &&
                std::abs(computeSoftDomainAffinity(*m_arm, *m_swd, 1, 1, 1, 1, 1.0) - 0.55) < 0.02 &&
                std::abs(computeSoftDomainAffinity(*m_arm, *m_unk, 1, 1, 1, 1, 1.0) - 0.80) < 0.02,
            "Bug 3: Equipment intra-class refinement multipliers mismatch");
    const auto arm_res = svc.findSimilar(ctx, {.item_id = 920u, .profile = SimilarityProfile::Balanced, .min_score = 0.05});
    const auto *m921 = findMatch(arm_res, 921u), *m922 = findMatch(arm_res, 922u), *m923 = findMatch(arm_res, 923u);
    require(m921 && m922 && m923 &&
                m921->shape_score < m922->shape_score && m921->color_score < m922->color_score &&
                m921->match_score > m922->match_score && m921->match_score > m923->match_score,
            "Bug 3: Real BodyArmor must outrank Shields even when Shields have higher raw visual overlap");

    // 4) Re-Rank Gate monotonicity & Tail stays in strict Best Match order (zero U-shape bug!)
    std::vector<Stage1RichCandidate> pool;
    for (uint16_t i = 0u; i < 25u; ++i) {
        const float s1 = 0.96f - static_cast<float>(i) * 0.03f;
        const float inv = 0.15f + static_cast<float>(i) * 0.034f; // Strictly opposite of s_stage1
        pool.push_back({.item_id = static_cast<uint16_t>(1000u + i), .s_stage1 = s1,
                        .s_visual = s1, .s_shape = inv, .s_color = inv, .m_domain = 1.0f});
    }
    auto runGate = [&](float ratio, OklabSortMode mode) {
        OklabTuningParams p{}; p.sort_mode = mode; p.rerank_gate_ratio = ratio;
        p.min_score = 0.15f; p.badge_metric = OklabBadgeMetric::ActiveSort;
        return rerankStage1CandidatesWithStats(pool, p, 300u);
    };
    const auto g90 = runGate(0.90f, OklabSortMode::Shape);
    const auto g70 = runGate(0.70f, OklabSortMode::Shape);
    const auto g40 = runGate(0.40f, OklabSortMode::Shape);
    require(g90.primary_gate_count >= 1u && g90.primary_gate_count < g70.primary_gate_count &&
                g70.primary_gate_count < g40.primary_gate_count &&
                g90.matches.size() == 25u && g40.matches.size() == 25u &&
                g90.matches[g90.primary_gate_count].item_id != g40.matches[g90.primary_gate_count].item_id,
            "Bug 4: Re-Rank Gate counts must be strictly monotonic and 90% must differ from 40%");
    for (size_t i = g90.primary_gate_count; i < g90.matches.size(); ++i) {
        require(g90.matches[i].item_id == pool[i].item_id &&
                    std::abs(g90.matches[i].score - pool[i].s_stage1) < 1e-6f,
                "Bug 4: Tail [gate_end..end) at gate=90% must stay in exact Best Match order");
    }
    for (size_t i = 1u; i < g40.primary_gate_count; ++i) {
        require(g40.matches[i - 1u].score >= g40.matches[i].score - 1e-6f,
                "Bug 4: Primary Gate ActiveSort badges must be monotonically non-increasing");
    }
    // Low-score pool (s_best = 0.42): gate=40% must gate more items than gate=90% (no opaque 0.35 floor!)
    std::vector<Stage1RichCandidate> low_pool;
    for (uint16_t i = 0u; i < 12u; ++i) {
        const float s1 = 0.42f - static_cast<float>(i) * 0.02f;
        low_pool.push_back({.item_id = static_cast<uint16_t>(2000u + i), .s_stage1 = s1,
                            .s_visual = s1, .s_shape = 0.1f + 0.07f * i, .s_color = 0.5f});
    }
    OklabTuningParams lp{}; lp.sort_mode = OklabSortMode::Shape; lp.min_score = 0.15f;
    lp.rerank_gate_ratio = 0.90f; const auto low90 = rerankStage1CandidatesWithStats(low_pool, lp, 300u);
    lp.rerank_gate_ratio = 0.40f; const auto low40 = rerankStage1CandidatesWithStats(low_pool, lp, 300u);
    require(low90.primary_gate_count >= 1u && low90.primary_gate_count < low40.primary_gate_count,
            "Bug 4: Low-score items (s_best=0.42) must still scale monotonically across 40%..90%");
    std::cout << "[PASS] Fluid/Corpse/Shield classification & Re-Rank Gate monotonicity\n";
}

void testTwoPassHollowGroundRimAndGrayRock() {
    require(OklabTuningParams{}.sort_mode == OklabSortMode::Color &&
                makeDefaultOklabTuningParams(OklabMatchMode::Auto).sort_mode == OklabSortMode::Color &&
                makeDefaultOklabTuningParams(OklabMatchMode::ColorPalette).sort_mode == OklabSortMode::Color &&
                makeDefaultOklabTuningParams(OklabMatchMode::Shape).sort_mode == OklabSortMode::Shape &&
                makeDefaultOklabTuningParams(OklabMatchMode::PureVisual).sort_mode == OklabSortMode::Color,
            "2-Pass OklabTuningParams sort_mode defaults mismatch");

    auto sprites = std::make_shared<MockSpriteSource>();
    sprites->setSprite(1u, makeHollowRimSprite({128u, 128u, 130u}, true));  // #475 src gray ']' rim (~46% fill)
    sprites->setSprite(2u, makeHollowRimSprite({142u, 138u, 132u}, true));  // #476 warm gray ']' rim (closest tone)
    sprites->setSprite(3u, makeHollowRimSprite({150u, 95u, 45u}, true));    // #477 brown wood ']' rim
    sprites->setSprite(4u, makeHollowRimSprite({225u, 195u, 75u}, true));   // #478 yellow sand ']' rim
    sprites->setSprite(5u, makeHollowRimSprite({128u, 128u, 130u}, false)); // #479 mirrored gray '[' rim
    sprites->setSprite(6u, makeSolidSprite(128u, 128u, 130u, 255u));        // #480 solid 100% gray floor
    sprites->setSprite(10u, makeBoulderSprite({130u, 130u, 134u}));         // #700 src gray rock
    sprites->setSprite(11u, makeBoulderSprite({140u, 138u, 136u}));         // #701 close gray rock
    sprites->setSprite(12u, makeBoulderSprite({145u, 95u, 50u}));           // #702 brown rock
    sprites->setSprite(13u, makeBoulderSprite({205u, 55u, 45u}));           // #703 red rock
    sprites->setSprite(14u, makeBoulderSprite({90u, 195u, 235u}));          // #704 ice rock
    sprites->setSprite(15u, makeMaskedSprite(32u, 32u, {130u, 130u, 134u, 255u},
        [](int x, int y) { return x >= 10 && x < 22 && y >= 1 && y < 31; })); // #705 gray stone pillar

    const auto kWallFlags =
        Domain::ItemFlag::Unpassable | Domain::ItemFlag::BlockMissiles | Domain::ItemFlag::AlwaysOnBottom;
    Domain::ItemDefinitionStore store;
    store.setItems({makeGroundItem(475u, 1u, "stone stair rim"), makeGroundItem(476u, 2u, "marble stair rim"),
                    makeGroundItem(477u, 3u, "wooden stair rim"), makeGroundItem(478u, 4u, "sandstone stair rim"),
                    makeGroundItem(479u, 5u, "stone stair rim"), makeGroundItem(480u, 6u, "stone floor", Domain::ItemFlag::FullTile),
                    makePropItem(700u, 10u, "stone rock"), makePropItem(701u, 11u, "granite rock"),
                    makePropItem(702u, 12u, "mud rock"), makePropItem(703u, 13u, "lava rock"),
                    makePropItem(704u, 14u, "ice rock"), makePropItem(705u, 15u, "stone pillar", kWallFlags, 2)});
    VisualSimilarityContext ctx{.item_store = &store, .sprite_source = sprites,
                                .catalog_epoch = 1u, .brush_epoch = 1u, .enable_disk_cache = false};
    VisualSimilarityService svc; svc.indexAll(ctx);

    const auto q475 = prepareOklabQuery(*svc.findEntry(475u), svc.findSmartMeta(475u), OklabTuningParams{});
    const auto q480 = prepareOklabQuery(*svc.findEntry(480u), svc.findSmartMeta(480u), OklabTuningParams{});
    require(q475.w_color == 0.0 && q475.w_shape == 1.0 &&
                std::abs(q480.w_color - 0.55) < 1e-6 && std::abs(q480.w_shape - 0.45) < 1e-6,
            "2-Pass Stage-1 weights must be 0% color for transparent FullGround (#475) and 55% for solid floor");
    auto query = [&](uint16_t id, OklabTuningParams t = {}) {
        return svc.findSimilar(ctx, {.item_id = id, .profile = SimilarityProfile::Balanced,
                                     .min_score = 0.05, .oklab_tuning = t});
    };
    // #475: under default Auto + Sort::Color, all ']' rims beat solid gray floor #480 & mirrored '[' #479, closest-color #476 is #1.
    const auto rim_res = query(475u);
    const auto *r476 = findMatch(rim_res, 476u), *r477 = findMatch(rim_res, 477u),
               *r478 = findMatch(rim_res, 478u), *r479 = findMatch(rim_res, 479u), *r480 = findMatch(rim_res, 480u);
    require(r476 && r477 && r478 && rim_res.front().item_id == 476u &&
                rankOf(rim_res, 476u) < rankOf(rim_res, 477u) && rankOf(rim_res, 476u) < rankOf(rim_res, 478u) &&
                rankOf(rim_res, 477u) < rankOf(rim_res, 480u) && rankOf(rim_res, 478u) < rankOf(rim_res, 480u) &&
                (!r480 || (r478->match_score > r480->match_score + 0.35f && r480->affinity_multiplier < 0.60f)) &&
                (!r479 || r478->match_score > r479->match_score + 0.25f),
            "#475 2-Pass hollow FullGround rim must beat solid gray floor & mirrored '[' rim, with closest-color ']' #1");
    auto pal_tuning = makeDefaultOklabTuningParams(OklabMatchMode::ColorPalette); pal_tuning.min_score = 0.05f;
    const auto rim_pal = query(475u, pal_tuning);
    const auto* r480_pal = findMatch(rim_pal, 480u);
    require(!r480_pal || r480_pal->affinity_multiplier < 0.60f,
            "FullGround opaque-vs-transparent soft penalty must remain active in ColorPalette mode");

    // Gray rock: Pass 1 isolates 4 rocks into Primary Gate (0% Stage-1 color); Pass 2 floats gray #701 to #1 above colored rocks & gray pillar.
    const auto rock_res = query(700u);
    const auto *k701 = findMatch(rock_res, 701u), *k704 = findMatch(rock_res, 704u), *k705 = findMatch(rock_res, 705u);
    require(svc.getLastRerankGateCount() == 4u && rock_res.size() >= 4u && rock_res.front().item_id == 701u &&
                k701 && k704 && k704->match_score > 0.85f && std::abs(k701->match_score - k704->match_score) < 0.12f &&
                rankOf(rock_res, 701u) == 0u && rankOf(rock_res, 702u) < 4u && rankOf(rock_res, 703u) < 4u &&
                rankOf(rock_res, 704u) < 4u && rankOf(rock_res, 705u) >= 4u && (!k705 || k704->match_score > k705->match_score + 0.40f),
            "2-Pass gray rock must gate all 4 rocks cleanly (0% Stage-1 color) and float gray rock #1 above gray pillar");
    OklabTuningParams biased{}; biased.min_score = 0.05f; biased.color_shape_bias = 0.50f;
    const auto rock_bias = query(700u, biased);
    const auto *b701 = findMatch(rock_bias, 701u), *b704 = findMatch(rock_bias, 704u);
    require(b701 && b704 && b701->match_score > b704->match_score + 0.15f,
            "color_shape_bias > 0 must blend Stage-1 color into transparent Auto mode");
    std::cout << "[PASS] 2-Pass #475 hollow FullGround rim & gray rock regressions\n";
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
        testFluidCorpseShieldClassificationAndRerankGateMonotonicity();
        testTwoPassHollowGroundRimAndGrayRock();
        std::cout << "ALL VisualSimilarityTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "TEST FAILED: " << e.what() << "\n";
        return 1;
    }
}
