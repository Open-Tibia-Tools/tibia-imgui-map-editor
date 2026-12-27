#pragma once

/**
 * @file ReplaceCrossClientRuleTests.h
 * @brief End-to-end ReplaceController tests for cross-client client_id rule
 *        persistence (OTB <-> Protobuf/no-OTB, multi-SID OTB disambiguation,
 *        unresolved warning toasts, sibling preservation, legacy v1 load) and
 *        selection-free ReplaceController::open(sid, false).
 */

#include "Controllers/ReplaceController.h"
#include "Core/INotificationSink.h"
#include "Domain/ItemDefinitionStore.h"
#include "Domain/Replace/ReplaceTypes.h"
#include "Tests/ReplaceTestFixtures.h"
#include "Tests/TestTempDir.h"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace MapEditor::Tests::ReplaceCrossClient {

namespace Detail {

using ReplaceFixtures::FakeSession;
using ReplaceFixtures::makeClientItemDef;
using ReplaceFixtures::RecordingNotificationSink;
using ReplaceFixtures::requireCheck;
using ReplaceFixtures::setControllerRules;

inline void testCrossClientPersistenceDisambiguationAndSiblings() {
  TestHarness::ScopedTempDir tmp("tme_replace_cross_client");
  const auto rules_path = tmp.path / "replace_rules.toml";

  Domain::ItemDefinitionStore otb_store;
  otb_store.setItems({
      makeClientItemDef(1296, 1783), // primary OTB SID for CID 1783
      makeClientItemDef(1297, 1783), // second OTB SID sharing CID 1783
      makeClientItemDef(12454, 11498),
      makeClientItemDef(15000, 33333), // exists only in OTB client
  });

  Domain::ItemDefinitionStore proto_store;
  proto_store.setItems({
      makeClientItemDef(1783, 1783),
      makeClientItemDef(11498, 11498),
      // SID 1296 in proto is a different item with CID 1296
      makeClientItemDef(1296, 1296),
  });

  FakeSession otb_session(64, 64);
  FakeSession proto_session(64, 64);
  RecordingNotificationSink sink;

  Controllers::ReplaceController ctrl(
      [&](Controllers::SessionID id) -> Controllers::ReplaceSessionBinding {
        if (id == 1u) {
          return otb_session.bind(&otb_store, nullptr, nullptr, /*has_otb=*/true);
        }
        if (id == 2u) {
          return proto_session.bind(&proto_store, nullptr, nullptr, /*has_otb=*/false);
        }
        return {};
      },
      &sink, rules_path, tmp.path / "cache", false);

  // 1. Open without selection (selection_only = false) -> Viewport scope
  ctrl.open(2u, /*selection_only=*/false);
  requireCheck(ctrl.isWindowOpen(2u) &&
                   ctrl.findSessionState(2u)->scope ==
                       Domain::Replace::ReplaceScope::Viewport,
               "open(sid, false) with zero selection must open in Viewport scope");

  // 2. OTB saves rule using disambiguated SID 1297 (CID 1783) -> SID 12454 (CID 11498)
  ctrl.open(1u, false);
  setControllerRules(
      ctrl, 1u,
      {Domain::Replace::RuleGroup{.sources = {1297u}, .targets = {{12454u, 100}}}});
  requireCheck(ctrl.saveRuleSetAs(1u, "OtbPack").ok,
               "saveRuleSetAs OtbPack failed");

  // Verify persisted refs keep both client_id and OTB server_id 1297
  const auto *otb_saved = ctrl.findRuleSet("OtbPack");
  requireCheck(otb_saved != nullptr && otb_saved->rules.size() == 1u &&
                   otb_saved->rules[0].sources ==
                       std::vector<Domain::Replace::PersistedItemRef>{{1783u, 1297u}} &&
                   otb_saved->rules[0].targets ==
                       std::vector<Domain::Replace::PersistedTarget>{{{11498u, 12454u}, 100}},
               "OtbPack persisted refs mismatch");

  // 3. Protobuf (no-OTB) loads OtbPack -> resolves CID 1783 -> 1783, CID 11498 -> 11498
  sink.clear();
  requireCheck(ctrl.loadRuleSet(2u, "OtbPack"), "loadRuleSet OtbPack in proto failed");
  const auto &proto_rules = ctrl.findSessionState(2u)->rule_model.getRules();
  requireCheck(proto_rules.size() == 1u &&
                   proto_rules[0].sources == std::vector<uint16_t>{1783u} &&
                   proto_rules[0].targets ==
                       std::vector<Domain::Replace::ReplacementTarget>{{11498u, 100}} &&
                   sink.toasts.empty(),
               "OTB -> Protobuf load must resolve active IDs cleanly with no warning");

  // 4. Protobuf saves ProtoPack -> server_id omitted; sibling OtbPack untouched!
  requireCheck(ctrl.saveRuleSetAs(2u, "ProtoPack").ok,
               "saveRuleSetAs ProtoPack failed");
  const auto *proto_saved = ctrl.findRuleSet("ProtoPack");
  requireCheck(proto_saved != nullptr &&
                   proto_saved->rules[0].sources ==
                       std::vector<Domain::Replace::PersistedItemRef>{{1783u, 0u}} &&
                   proto_saved->rules[0].targets ==
                       std::vector<Domain::Replace::PersistedTarget>{{{11498u, 0u}, 100}},
               "ProtoPack must omit server_id (server_id == 0)");
  requireCheck(ctrl.findRuleSet("OtbPack")->rules[0].sources[0] ==
                   Domain::Replace::PersistedItemRef{1783u, 1297u},
               "Saving ProtoPack under no-OTB must NOT alter sibling OtbPack");

  // 5. OTB loads ProtoPack (no server_id) -> maps CID 1783 -> primary SID 1296
  requireCheck(ctrl.loadRuleSet(1u, "ProtoPack"),
               "loadRuleSet ProtoPack in OTB failed");
  const auto &otb_from_proto = ctrl.findSessionState(1u)->rule_model.getRules();
  requireCheck(otb_from_proto.size() == 1u &&
                   otb_from_proto[0].sources == std::vector<uint16_t>{1296u} &&
                   otb_from_proto[0].targets ==
                       std::vector<Domain::Replace::ReplacementTarget>{{12454u, 100}},
               "Protobuf -> OTB load must resolve via client_id");

  // 6. OTB reloads OtbPack -> preserves exact disambiguated SID 1297!
  requireCheck(ctrl.loadRuleSet(1u, "OtbPack"),
               "reload OtbPack in OTB failed");
  requireCheck(ctrl.findSessionState(1u)->rule_model.getRules()[0].sources ==
                   std::vector<uint16_t>{1297u},
               "Reloading OtbPack under OTB must preserve disambiguated SID 1297");

  // 7. Unresolved item triggers warning toast and skips missing item cleanly
  setControllerRules(ctrl, 1u,
                     {Domain::Replace::RuleGroup{
                         .sources = {1296u},
                         .targets = {{12454u, 60}, {15000u, 40}},
                     }});
  requireCheck(ctrl.saveRuleSetAs(1u, "PartialPack").ok,
               "saveRuleSetAs PartialPack failed");
  sink.clear();
  requireCheck(ctrl.loadRuleSet(2u, "PartialPack"),
               "loadRuleSet PartialPack in proto failed");
  const auto &partial = ctrl.findSessionState(2u)->rule_model.getRules();
  requireCheck(partial.size() == 1u &&
                   partial[0].sources == std::vector<uint16_t>{1783u} &&
                   partial[0].targets ==
                       std::vector<Domain::Replace::ReplacementTarget>{{11498u, 60}} &&
                   sink.has(Core::NotificationLevel::Warning,
                            "Loaded 'PartialPack' (skipped 1 item(s) not found in current client)."),
               "Unresolved item must skip cleanly with warning toast");

  std::cout << "[PASS] Cross-client client_id persistence, disambiguation, siblings & open(sid, false)\n";
}

inline void testLegacyV1TomlLoadedThroughController() {
  TestHarness::ScopedTempDir tmp("tme_replace_legacy_v1_ctrl");
  const auto rules_path = tmp.path / "replace_rules.toml";
  {
    std::ofstream out(rules_path, std::ios::binary);
    requireCheck(out.is_open(), "failed to write legacy v1 file");
    out << "schema_version = 1\n"
        << "chance_scale = 1\n\n"
        << "[[rule_sets]]\n"
        << "name = \"OldV1\"\n\n"
        << "[[rule_sets.rules]]\n"
        << "sources = [1296]\n"
        << "action = \"replace\"\n"
        << "remove = false\n"
        << "targets = [\n"
        << "  { id = 12454, probability = 100 }\n"
        << "]\n";
  }

  Domain::ItemDefinitionStore otb_store;
  otb_store.setItems({makeClientItemDef(1296, 1783), makeClientItemDef(12454, 11498)});
  Domain::ItemDefinitionStore proto_store;
  proto_store.setItems({makeClientItemDef(1783, 1783), makeClientItemDef(11498, 11498)});

  FakeSession otb_s(64, 64), proto_s(64, 64);
  RecordingNotificationSink sink;
  Controllers::ReplaceController ctrl(
      [&](Controllers::SessionID id) -> Controllers::ReplaceSessionBinding {
        return id == 1u ? otb_s.bind(&otb_store, nullptr, nullptr, true)
                        : proto_s.bind(&proto_store, nullptr, nullptr, false);
      },
      &sink, rules_path, tmp.path / "cache", false);

  requireCheck(ctrl.loadRuleSet(1u, "OldV1"), "OTB load of legacy v1 failed");
  const auto &r_otb = ctrl.findSessionState(1u)->rule_model.getRules();
  requireCheck(r_otb.size() == 1u &&
                   r_otb[0].sources == std::vector<uint16_t>{1296u} &&
                   r_otb[0].targets ==
                       std::vector<Domain::Replace::ReplacementTarget>{{12454u, 100}} &&
                   sink.toasts.empty(),
               "OTB must load legacy v1 server_id rule cleanly");

  sink.clear();
  requireCheck(ctrl.loadRuleSet(2u, "OldV1"), "Proto load of legacy v1 failed");
  requireCheck(ctrl.findSessionState(2u)->rule_model.getRules().empty() &&
                   sink.has(Core::NotificationLevel::Warning,
                            "skipped 2 item(s) not found in current client"),
               "Proto must skip unresolved legacy v1 SIDs and warn cleanly");

  std::cout << "[PASS] Legacy v1 TOML backward compatibility through ReplaceController\n";
}

} // namespace Detail

inline void runAll() {
  Detail::testCrossClientPersistenceDisambiguationAndSiblings();
  Detail::testLegacyV1TomlLoadedThroughController();
}

} // namespace MapEditor::Tests::ReplaceCrossClient
