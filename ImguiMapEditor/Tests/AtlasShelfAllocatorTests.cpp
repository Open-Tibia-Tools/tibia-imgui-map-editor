#include "Rendering/Resources/AtlasShelfAllocator.h"
#include "Tests/TestEntry.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using MapEditor::Rendering::AtlasShelfAllocator;

void require(bool condition, const std::string &msg) {
  if (!condition) {
    throw std::runtime_error(msg);
  }
}

void testValidateDimensions() {
  struct DimCase {
    int w;
    int h;
    bool valid;
    int expected_slot_w;
    int expected_slot_h;
  };
  constexpr std::array<DimCase, 14> cases{{
      {32, 32, true, 1, 1},
      {32, 64, true, 1, 2},
      {64, 32, true, 2, 1},
      {64, 64, true, 2, 2},
      {128, 128, true, 4, 4},
      {384, 384, true, 12, 12},
      {0, 32, false, 0, 0},
      {32, 0, false, 0, 0},
      {-32, 32, false, 0, 0},
      {48, 32, false, 0, 0},
      {32, 48, false, 0, 0},
      {416, 32, false, 0, 0},
      {32, 416, false, 0, 0},
      {4096, 32, false, 0, 0},
  }};

  for (const auto &c : cases) {
    int sw = -1;
    int sh = -1;
    const bool ok = AtlasShelfAllocator::validateDimensions(c.w, c.h, sw, sh);
    require(ok == c.valid,
            "validateDimensions(" + std::to_string(c.w) + "," +
                std::to_string(c.h) + ") validity mismatch");
    if (c.valid) {
      require(sw == c.expected_slot_w && sh == c.expected_slot_h,
              "validateDimensions slot mismatch");
    }
  }
}

void testUniform1x1BumpAndLifoFreeList() {
  AtlasShelfAllocator alloc;
  alloc.reset(4);

  require(!alloc.tryAllocateExisting(1, 1).has_value(),
          "Empty allocator must not allocate 1x1 before addLayer");

  const auto layer0 = alloc.addLayer(AtlasShelfAllocator::LayerRole::Uniform1x1);
  require(layer0.has_value() && *layer0 == 0, "Expected layer 0 for Uniform1x1");
  require(alloc.layerCount() == 1, "layerCount should be 1");

  // Multi-cell allocation must NOT succeed in a Uniform1x1 layer
  require(!alloc.tryAllocateExisting(2, 2).has_value(),
          "Multi-cell must not use Uniform1x1 layer");
  require(!alloc.allocateInNewLayer(*layer0, 2, 2).has_value(),
          "allocateInNewLayer(Uniform1x1, 2x2) must fail");

  // First allocation uses allocateInNewLayer, subsequent use tryAllocateExisting
  auto p0 = alloc.allocateInNewLayer(*layer0, 1, 1);
  require(p0.has_value() && p0->layer == 0 && p0->slot_x == 0 && p0->slot_y == 0,
          "First 1x1 slot should be (0,0,0)");
  auto p1 = alloc.tryAllocateExisting(1, 1);
  require(p1.has_value() && p1->layer == 0 && p1->slot_x == 1 && p1->slot_y == 0,
          "Second 1x1 slot should be (0,1,0)");
  auto p2 = alloc.tryAllocateExisting(1, 1);
  require(p2.has_value() && p2->layer == 0 && p2->slot_x == 2 && p2->slot_y == 0,
          "Third 1x1 slot should be (0,2,0)");
  require(alloc.activeSprites() == 3, "activeSprites should be 3");

  // Free p1 and p2 -> LIFO reuse should hand back p2 then p1
  require(alloc.free(p1->layer, p1->slot_x, p1->slot_y, 1, 1), "Free p1 failed");
  require(!alloc.free(p1->layer, p1->slot_x, p1->slot_y, 1, 1),
          "Double free p1 must fail");
  require(alloc.free(p2->layer, p2->slot_x, p2->slot_y, 1, 1), "Free p2 failed");
  require(alloc.activeSprites() == 1, "activeSprites should be 1 after 2 frees");

  auto r1 = alloc.tryAllocateExisting(1, 1);
  require(r1.has_value() && r1->slot_x == p2->slot_x && r1->slot_y == p2->slot_y,
          "LIFO free-list should return p2 first");
  auto r2 = alloc.tryAllocateExisting(1, 1);
  require(r2.has_value() && r2->slot_x == p1->slot_x && r2->slot_y == p1->slot_y,
          "LIFO free-list should return p1 second");

  // Fill remaining slots in layer 0 (16384 - 3 = 16381 more)
  for (int i = 3; i < AtlasShelfAllocator::SLOTS_PER_LAYER; ++i) {
    auto p = alloc.tryAllocateExisting(1, 1);
    require(p.has_value() && p->layer == 0, "Expected bump fill in layer 0");
  }
  require(alloc.activeSprites() == AtlasShelfAllocator::SLOTS_PER_LAYER,
          "Layer 0 should hold 16384 active 1x1 sprites");
  require(!alloc.tryAllocateExisting(1, 1).has_value(),
          "Full layer 0 should return nullopt");

  // Add second Uniform1x1 layer and allocate
  const auto layer1 = alloc.addLayer(AtlasShelfAllocator::LayerRole::Uniform1x1);
  require(layer1.has_value() && *layer1 == 1, "Expected layer 1");
  auto p_l1 = alloc.allocateInNewLayer(*layer1, 1, 1);
  require(p_l1.has_value() && p_l1->layer == 1 && p_l1->slot_x == 0 &&
              p_l1->slot_y == 0,
          "First slot in layer 1 should be (1,0,0)");
}

void verifyNoOverlaps(const std::vector<AtlasShelfAllocator::Placement> &items) {
  std::map<int, std::vector<AtlasShelfAllocator::Placement>> by_layer;
  for (const auto &p : items) {
    require(p.slot_x >= 0 && p.slot_y >= 0 && p.slot_w > 0 && p.slot_h > 0,
            "Invalid placement bounds");
    require(p.slot_x + p.slot_w <= AtlasShelfAllocator::SLOTS_PER_ROW &&
                p.slot_y + p.slot_h <= AtlasShelfAllocator::SLOTS_PER_ROW,
            "Placement exceeds layer grid");
    auto &vec = by_layer[p.layer];
    for (const auto &other : vec) {
      const bool sep_x = (p.slot_x + p.slot_w <= other.slot_x) ||
                         (other.slot_x + other.slot_w <= p.slot_x);
      const bool sep_y = (p.slot_y + p.slot_h <= other.slot_y) ||
                         (other.slot_y + other.slot_h <= p.slot_y);
      require(sep_x || sep_y, "Overlapping shelf placements detected");
    }
    vec.push_back(p);
  }
}

void testMultiCellShelfPackingAndBitset() {
  AtlasShelfAllocator alloc;
  alloc.reset(8);

  const auto mc_layer0 =
      alloc.addLayer(AtlasShelfAllocator::LayerRole::MultiCellShelf);
  require(mc_layer0.has_value() && *mc_layer0 == 0,
          "Expected MultiCellShelf layer 0");

  // 1x1 must NOT allocate in MultiCellShelf via tryAllocateExisting or allocateInNewLayer
  require(!alloc.allocateInNewLayer(*mc_layer0, 1, 1).has_value(),
          "1x1 must not allocate in MultiCellShelf layer");

  std::vector<AtlasShelfAllocator::Placement> placed;
  auto allocateOrAddLayer = [&](int px_w, int px_h) {
    int sw = 0;
    int sh = 0;
    require(AtlasShelfAllocator::validateDimensions(px_w, px_h, sw, sh),
            "Unexpected invalid test dimensions");
    if (auto p = alloc.tryAllocateExisting(sw, sh)) {
      return *p;
    }
    auto nl = alloc.addLayer(AtlasShelfAllocator::LayerRole::MultiCellShelf);
    require(nl.has_value(), "Failed to add MultiCellShelf layer");
    auto p = alloc.allocateInNewLayer(*nl, sw, sh);
    require(p.has_value(), "allocateInNewLayer failed on fresh layer");
    return *p;
  };

  // Pack 32x64 (1x2), 64x32 (2x1), 64x64 (2x2), 128x128 (4x4), 384x384 (12x12)
  // Fill an entire 64x32 shelf (64 items across 128 slots) + 1 wrap to next shelf
  for (int i = 0; i < 65; ++i) {
    placed.push_back(allocateOrAddLayer(64, 32));
  }
  require(placed[0].layer == 0 && placed[0].slot_x == 0 && placed[0].slot_y == 0,
          "First 64x32 should start at (0,0)");
  require(placed[63].layer == 0 && placed[63].slot_x == 126 &&
              placed[63].slot_y == 0,
          "64th 64x32 should end first shelf at x=126");
  require(placed[64].layer == 0 && placed[64].slot_x == 0 &&
              placed[64].slot_y == 1,
          "65th 64x32 should wrap to shelf_y=1");

  // Mix in 32x64, 64x64, 128x128, 384x384
  for (int i = 0; i < 5; ++i) {
    placed.push_back(allocateOrAddLayer(32, 64));
    placed.push_back(allocateOrAddLayer(64, 64));
    placed.push_back(allocateOrAddLayer(128, 128));
    placed.push_back(allocateOrAddLayer(384, 384));
  }
  verifyNoOverlaps(placed);

  // Free the last 64x64 placement (index 82 at x=8, w=2; x=10 is unoccupied)
  const auto freed_64 = placed[82]; // 64x64 (slot_w=2, slot_h=2)
  require(freed_64.slot_w == 2 && freed_64.slot_h == 2,
          "Expected 64x64 placement at index 82");
  // Freeing a region extending into unoccupied cells must fail occupancy check
  require(!alloc.free(freed_64.layer, freed_64.slot_x, freed_64.slot_y, 3, 2),
          "Over-wide free extending into unoccupied cells must fail");
  require(alloc.free(freed_64.layer, freed_64.slot_x, freed_64.slot_y, 2, 2),
          "Full 64x64 free should succeed");
  require(!alloc.free(freed_64.layer, freed_64.slot_x, freed_64.slot_y, 2, 2),
          "Double free on 64x64 must fail");

  auto reused_64 = alloc.tryAllocateExisting(2, 2);
  require(reused_64.has_value() && reused_64->layer == freed_64.layer &&
              reused_64->slot_x == freed_64.slot_x &&
              reused_64->slot_y == freed_64.slot_y,
          "64x64 bucket free-list should reuse freed slot");

  // Invalid free coordinates must return false safely
  require(!alloc.free(-1, 0, 0, 2, 2), "Negative layer free must fail");
  require(!alloc.free(0, 127, 0, 2, 2), "Out-of-bounds free must fail");
  require(!alloc.free(0, 0, 0, 0, 2), "Zero slot_w free must fail");
  require(!alloc.free(0, 0, 0, 13, 1), "Over-max slot_w free must fail");
}

void testLayerExpansionLimits() {
  AtlasShelfAllocator alloc;
  alloc.reset(3);

  require(alloc.addLayer(AtlasShelfAllocator::LayerRole::Uniform1x1) == 0,
          "Layer 0 add failed");
  require(alloc.addLayer(AtlasShelfAllocator::LayerRole::MultiCellShelf) == 1,
          "Layer 1 add failed");
  require(alloc.addLayer(AtlasShelfAllocator::LayerRole::MultiCellShelf) == 2,
          "Layer 2 add failed");
  require(!alloc.addLayer(AtlasShelfAllocator::LayerRole::Uniform1x1).has_value(),
          "Layer 3 add must fail when max_layers == 3");
  require(alloc.layerCount() == 3, "layerCount should remain capped at 3");

  // Exhaust a single 1-layer MultiCellShelf with 384x384 (12x12) sprites:
  // 128 / 12 = 10 shelves of 10 sprites each = 100 sprites per layer.
  alloc.reset(1);
  auto l0 = alloc.addLayer(AtlasShelfAllocator::LayerRole::MultiCellShelf);
  require(l0.has_value() && *l0 == 0, "Expected layer 0");
  auto first = alloc.allocateInNewLayer(*l0, 12, 12);
  require(first.has_value(), "First 12x12 failed");
  int count = 1;
  while (auto p = alloc.tryAllocateExisting(12, 12)) {
    ++count;
    require(p->layer == 0, "All 12x12 must stay in layer 0");
  }
  require(count == 100,
          "Expected 100 (10x10) 384x384 sprites in one 4096x4096 layer, got " +
              std::to_string(count));
  require(!alloc.addLayer(AtlasShelfAllocator::LayerRole::MultiCellShelf)
               .has_value(),
          "Cannot exceed max_layers == 1");
}

} // namespace

TME_TEST_MAIN(AtlasShelfAllocatorTests) {
  try {
    testValidateDimensions();
    testUniform1x1BumpAndLifoFreeList();
    testMultiCellShelfPackingAndBitset();
    testLayerExpansionLimits();
    std::cout << "AtlasShelfAllocatorTests PASSED\n";
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "AtlasShelfAllocatorTests FAILED: " << e.what() << "\n";
    return 1;
  }
}
