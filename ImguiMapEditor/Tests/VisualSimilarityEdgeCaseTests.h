#pragma once

/**
 * @file VisualSimilarityEdgeCaseTests.h
 * @brief Regression test verifying VisualSimilarityService invalidates cached
 *        entries when distinct ItemDefinitionStore or ISpriteSource instances
 *        share the exact same numeric catalog_epoch / brush_epoch.
 */

#include "Domain/ItemDefinitionStore.h"
#include "Services/Replace/VisualSimilarityService.h"
#include "Tests/VisualSimilarityTestHelpers.h"

#include <iostream>
#include <memory>

namespace MapEditor::Tests::VisualSimilarityEdgeCases {

inline void testDistinctStoresAndSpriteSourcesWithSameEpochDoNotServeStaleEntries() {
    using namespace Services::Replace;
    using namespace VisualSimilarityTestSupport;

    auto sprites_a = std::make_shared<MockSpriteSource>();
    sprites_a->setSprite(1u, makeSolidSprite(40u, 180u, 45u));
    sprites_a->setSprite(2u, makeSolidSprite(50u, 190u, 55u));
    sprites_a->setSprite(3u, makeSolidSprite(220u, 40u, 35u));
    sprites_a->setSprite(4u, makeSolidSprite(230u, 50u, 45u));

    Domain::ItemDefinitionStore store_a;
    store_a.setItems({makeGroundItem(101u, 1u, "green grass a"),
                      makeGroundItem(102u, 2u, "green grass b")});

    Domain::ItemDefinitionStore store_b;
    store_b.setItems({makeGroundItem(201u, 3u, "red lava a"),
                      makeGroundItem(202u, 4u, "red lava b")});

    // Both contexts share the EXACT same catalog_epoch=1 and brush_epoch=1!
    const VisualSimilarityContext ctx_a{.item_store = &store_a,
                                        .sprite_source = sprites_a,
                                        .catalog_epoch = 1u,
                                        .brush_epoch = 1u,
                                        .enable_disk_cache = false};
    const VisualSimilarityContext ctx_b{.item_store = &store_b,
                                        .sprite_source = sprites_a,
                                        .catalog_epoch = 1u,
                                        .brush_epoch = 1u,
                                        .enable_disk_cache = false};

    VisualSimilarityService svc;
    indexViaBackground(svc, ctx_a);
    require(svc.isIndexed(ctx_a) &&
                containsId(svc.findSimilar(ctx_a, {.item_id = 101u}), 102u),
            "store_a must index and match item 102");

    // Distinct store_b with identical epoch MUST NOT be considered indexed and
    // MUST NOT serve stale entries from store_a!
    require(!svc.isIndexed(ctx_b),
            "Distinct ItemDefinitionStore with same epoch must NOT report isIndexed");
    require(svc.findSimilar(ctx_b, {.item_id = 101u}).empty() &&
                svc.findSimilar(ctx_b, {.item_id = 201u}).empty(),
            "Querying distinct ItemDefinitionStore with same epoch must NOT serve stale entries");

    indexViaBackground(svc, ctx_b);
    const auto res_b = svc.findSimilar(ctx_b, {.item_id = 201u});
    require(svc.isIndexed(ctx_b) && !svc.isIndexed(ctx_a) &&
                containsId(res_b, 202u) && !containsId(res_b, 102u),
            "Indexing store_b must replace store_a cleanly without stale matches");

    // Distinct sprite_source instance sharing same store_b & same epoch must also invalidate.
    auto sprites_b = std::make_shared<MockSpriteSource>();
    sprites_b->setSprite(3u, makeSolidSprite(30u, 70u, 220u));
    sprites_b->setSprite(4u, makeSolidSprite(35u, 80u, 230u));
    const VisualSimilarityContext ctx_sprites_b{.item_store = &store_b,
                                                .sprite_source = sprites_b,
                                                .catalog_epoch = 1u,
                                                .brush_epoch = 1u,
                                                .enable_disk_cache = false};
    require(!svc.isIndexed(ctx_sprites_b) &&
                svc.findSimilar(ctx_sprites_b, {.item_id = 201u}).empty(),
            "Distinct ISpriteSource with same store & epoch must invalidate stale index");

    std::cout << "[PASS] Edge Case 5: Distinct ItemDefinitionStore/ISpriteSource with same epoch never serve stale entries\n";
}

} // namespace MapEditor::Tests::VisualSimilarityEdgeCases
