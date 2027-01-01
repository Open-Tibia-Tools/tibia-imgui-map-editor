#include "Tests/TestEntry.h"
#include "Application/AppStateManager.h"
#include "Application/Coordination/OperationCoordinator.h"
#include "Application/MapOperationHandler.h"
#include "Application/MapTabManager.h"
#include "Brushes/BrushRegistry.h"
#include "Controllers/StartupController.h"
#include "Domain/ChunkedMap.h"
#include "Domain/ClientVersion.h"
#include "Domain/ClientVersionTypes.h"
#include "IO/Otbm/OtbmWriter.h"
#include "IO/OtfiReader.h"
#include "IO/Protobuf/CatalogContentCodec.h"
#include "Application/ClientDataWorkerLoader.h"
#include "Services/ClientDataService.h"
#include "Presentation/Dialogs/ClientConfigurationController.h"
#include "Services/AsyncClientDetector.h"
#include "Services/ClientAssetDetector.h"
#include "Services/ClientConfig/ClientReadinessEvaluator.h"
#include "Services/ClientVersionPersistence.h"
#include "Services/ClientVersionRegistry.h"
#include "Services/ConfigService.h"
#include "Services/RecentLocationsService.h"
#include "Services/TilesetService.h"
#include "Services/ViewSettings.h"
#include "Tests/ClientConfigRemediationCoreTests.h"
#include "Tests/ClientConfigRemediationFixtures.h"
#include "UI/DTOs/RecentMapEntry.h"
#include "UI/Dialogs/Startup/AvailableClientsPanel.h"
#include "UI/Dialogs/Startup/StartupDialog.h"
#include "UI/Dialogs/Startup/StartupUiHelpers.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace MapEditor::Domain;
using namespace MapEditor::IO;
using namespace MapEditor::Presentation;
using namespace MapEditor::Services;
using namespace MapEditor::Services::ClientConfig;
using namespace MapEditor::UI;
using MapEditor::AppStateManager;
using MapEditor::AppLogic::MapOperationHandler;
using MapEditor::AppLogic::MapTabManager;
using MapEditor::AppLogic::StartupController;
using MapEditor::Brushes::BrushRegistry;
using namespace RemediationTestFixtures;

void testOtfiAndAssetDetector(const fs::path& tmp) {
    // 1. OtfiReader parse & load
    const std::string otfiText =
        "DatSpr\n"
        "  extended: true\n"
        "  transparency: false\n"
        "  frame-durations: true\n"
        "  frame-groups: true\n"
        "  metadata-file: CustomClient.dat\n"
        "  sprites-file: CustomClient.spr\n"
        "  sprite-size: 32\n"
        "  sprite-data-size: 4096\n";
    const auto parsed = OtfiReader::parse(otfiText);
    require(parsed.has_value() && parsed->extended == true && parsed->transparency == false &&
                parsed->frame_durations == true && parsed->frame_groups == true &&
                parsed->metadata_file == "CustomClient.dat" && parsed->sprites_file == "CustomClient.spr" &&
                parsed->sprite_size == 32u && parsed->sprite_data_size == 4096u,
            "OtfiReader::parse field mismatch");
    require(!OtfiReader::parse("not an otfi file").has_value(), "Invalid OTFI must return nullopt");
    require(OtfiReader::resolveSiblingPath(tmp / "foo.dat") == tmp / "foo.otfi",
            "resolveSiblingPath mismatch");

    // 2. Arbitrary *.dat/*.spr discovery + OTFI loading + 2-pass allowEmptyFrameGroups + 48-sample SPR
    const fs::path customDir = tmp / "custom_ot_dir";
    writeTextFile(customDir / "CustomClient.otfi", otfiText);
    writeGen6Dat(customDir / "CustomClient.dat", 0x11223344u, 1u, /*empty_outfit_frame_groups=*/true);
    writeMultiSpriteSpr(customDir / "CustomClient.spr", 0x55667788u, 64u, /*extended=*/true, /*with_alpha=*/false);
    writeMinimalOtb(customDir / "items.otb", 3u, 57u);
    writeTextFile(customDir / "items.xml", "<items><item id=\"100\" name=\"grass\"/></items>");

    const auto detCustom = ClientAssetDetector::detectDetailed(customDir, "", "", {});
    require(detCustom.detected_source == ItemDataSource::DAT && !detCustom.is_encrypted_enc3 &&
                detCustom.fatal_error.empty(),
            "Custom OTFI + arbitrary *.dat/*.spr detection failed");
    require(detCustom.otfi_file_name == "CustomClient.otfi" &&
                detCustom.base.metadata_file_name == "CustomClient.dat" &&
                detCustom.base.sprites_file_name == "CustomClient.spr",
            "Arbitrary DAT/SPR/OTFI filename discovery mismatch");
    require(detCustom.base.dat_format == DatFormat::Format1057 && detCustom.base.frame_groups == true &&
                detCustom.base.extended == true && detCustom.base.transparency == false &&
                detCustom.sprite_count == 64u,
            "2-pass allowEmptyFrameGroups or 48-sample opaque SPR probe failed");
    require(detCustom.items_db_origin == AssetSourceOrigin::ClientFolder &&
                detCustom.items_xml_origin == AssetSourceOrigin::None &&
                !detCustom.items_xml_path.has_value(),
            "ClientFolder items.otb / bundled-only items.xml provenance mismatch");

    // 48-sample alpha SPR probe check
    const fs::path alphaDir = tmp / "alpha_64_dir";
    writeGen6Dat(alphaDir / "MyGame.dat", 0x11223345u, 1u, false);
    writeMultiSpriteSpr(alphaDir / "MyGame.spr", 0x55667789u, 64u, true, true);
    const auto detAlpha = ClientAssetDetector::detectDetailed(alphaDir, "", "", {});
    require(detAlpha.base.transparency == true && detAlpha.sprite_count == 64u,
            "48-sample alpha SPR probe must detect transparency=true");

    // 3. ENC3 magic rejection
    const fs::path enc3Dir = tmp / "enc3_dir";
    ByteWriter enc3;
    enc3.u32(kEnc3Magic);
    enc3.u32(0u);
    enc3.writeFile(enc3Dir / "Tibia.dat");
    enc3.writeFile(enc3Dir / "Tibia.spr");
    const auto detEnc3 = ClientAssetDetector::detectDetailed(enc3Dir, "", "", {});
    require(detEnc3.is_encrypted_enc3 && !detEnc3.fatal_error.empty(),
            "ENC3 magic must set is_encrypted_enc3 and fatal_error");

    // 4. catalog_cand .json-only fix: passing .dat/.spr must stay Legacy DAT
    const auto detNotJson = ClientAssetDetector::detectDetailed(alphaDir, "MyGame.dat", "MyGame.spr", {});
    require(detNotJson.detected_source == ItemDataSource::DAT,
            "Non-.json sprites/metadata must stay Legacy DAT");

    // 5. Template hints on fresh install (0 saved clients) + BundledData provenance (OTB & SRV)
#ifdef REMEDIATION_TESTS_SOURCE_DIR
    const auto templates = ClientVersionPersistence::loadTemplatesFromToml(
        fs::path(REMEDIATION_TESTS_SOURCE_DIR) / "clients_templates.toml");
    const auto freshHints = ClientAssetDetector::buildHintSnapshot({}, templates);
    require(freshHints.size() == templates.size(), "Fresh-install hint snapshot size mismatch");

    const fs::path bundledRoot = tmp / "bundled_probe";
    writeMinimalOtb(bundledRoot / "860" / "items.otb", 3u, 20u);
    writeTextFile(bundledRoot / "860" / "items.xml", "<items/>");
    writeMinimalOtb(bundledRoot / "760" / "items.otb", 1u, 3u);
    writeTextFile(bundledRoot / "760" / "items.srv", "# srv");

    const fs::path fresh860 = tmp / "fresh_860";
    writeGen5NonExtendedDat(fresh860 / "Tibia.dat", 0x4C2C7993u);
    writeMultiSpriteSpr(fresh860 / "Tibia.spr", 0x4C220594u, 4u, false, false);
    writeTextFile(fresh860 / "items.xml", "<items/>");
    const auto det860 = ClientAssetDetector::detectDetailed(fresh860, "", "", freshHints, bundledRoot);
    require(det860.matched_version == 860u && det860.matched_template_name == "8.60" &&
                det860.matched_data_directory == "860",
            "Template hints on fresh install failed to match 8.60");
    require(det860.items_db_origin == AssetSourceOrigin::BundledData &&
                det860.items_xml_origin == AssetSourceOrigin::BundledData &&
                det860.items_xml_path == (bundledRoot / "860" / "items.xml").lexically_normal().make_preferred().string(),
            "BundledData OTB/XML provenance mismatch");

    ClientVersion savedSrv(1, 770, "7.7-srv", 0);
    savedSrv.setDataSource(ItemDataSource::SRV);
    savedSrv.setDatSignature(0x439D5A33u);
    savedSrv.setSprSignature(0x439852BEu);
    savedSrv.setDataDirectory("760");
    const auto srvHints = ClientAssetDetector::buildHintSnapshot({{1u, savedSrv}}, templates);
    const fs::path freshSrv = tmp / "fresh_srv";
    writeGen5NonExtendedDat(freshSrv / "Tibia.dat", 0x439D5A33u);
    writeMultiSpriteSpr(freshSrv / "Tibia.spr", 0x439852BEu, 4u, false, false);
    const auto detSrv = ClientAssetDetector::detectDetailed(freshSrv, "", "", srvHints, bundledRoot);
    require(detSrv.matched_source == ItemDataSource::SRV &&
                detSrv.items_db_origin == AssetSourceOrigin::BundledData &&
                detSrv.items_db_path.has_value() && detSrv.items_db_path->ends_with("items.srv"),
            "SRV hint must prefer bundled items.srv over items.otb");
#endif
}

void testAsyncDetectorAndDryRun(const fs::path& tmp) {
    const fs::path legacyDir = tmp / "dry_legacy";
    const fs::path protoDir = tmp / "dry_proto";
    const fs::path dataRoot = tmp / "dry_data";
    writeGen6Dat(legacyDir / "Tibia.dat", 0xAABBCCDDu, 1u, false);
    writeMultiSpriteSpr(legacyDir / "Tibia.spr", 0x11223344u, 4u, true, true);
    writeMinimalOtb(legacyDir / "items.otb", 3u, 57u);
    writeTextFile(legacyDir / "items.xml", "<items><item id=\"100\" name=\"grass\"/></items>");
    writeTextFile(dataRoot / "1098" / "materials.xml", "<materials/>");
    writeSyntheticProtobufFolder(protoDir);
    writeTextFile(dataRoot / "1330" / "materials.xml", "<materials/>");

    // AsyncClientDetector submit -> process() + superseding + clean shutdown
    {
        AsyncClientDetector asyncDet;
        const uint64_t req1 = asyncDet.submit(legacyDir, {}, "", "", dataRoot, 11u);
        const uint64_t req2 = asyncDet.submit(protoDir, {}, "", "", dataRoot, 22u);
        require(req2 > req1, "Request IDs must be strictly monotonic");

        std::optional<AsyncDetectionCompleted> got;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!got.has_value() && std::chrono::steady_clock::now() < deadline) {
            got = asyncDet.process();
            if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        require(got.has_value() && got->request_id == req2 && got->target_client_index == 22u &&
                    got->result.detected_source == ItemDataSource::Protobuf,
                "AsyncClientDetector must return latest request_id and drop superseded req1");
        asyncDet.shutdown();
        require(!asyncDet.isBusy(), "shutdown() must leave detector idle");
    }
}

void testClientConfigControllerDraftsLocksAndReload(const fs::path& tmp) {
    ClientVersionRegistry reg;
    reg.setClientsFilePath(tmp / "ctrl_clients.toml");
    ClientVersion c1(1, 1098, "Active 10.98", 57);
    c1.setClientPath(tmp / "c1_folder");
    c1.setDefault(true);
    ClientVersion c2(2, 860, "Secondary 8.60", 20);
    require(reg.addClient(c1) && reg.addClient(c2), "addClient failed");

    uint32_t reloadRequestedFor = 0;
    ClientConfigurationController ctrl;
    ctrl.init(&reg, nullptr, [&](uint32_t idx) { reloadRequestedFor = idx; });
    ctrl.open(1u, &c1);
    IClientConfigEditorModel& model = ctrl;

    // Active client protection: cannot delete or rename locked active client
    require(model.status().isClientLockedActive(1u) && !model.status().isClientLockedActive(2u),
            "Active lock mismatch");
    require(!model.deleteClient(1u), "deleteClient must reject active loaded client");
    model.setTextField(ClientConfigTextField::Name, "Attempted Rename", true);
    require(model.getDraft(1u)->client.getName() == "Active 10.98",
            "Active loaded client rename must be blocked");

    // Isolated draft edits do not mutate live registry, and discardChanges restores clean state
    model.selectClient(2u);
    model.setTextField(ClientConfigTextField::Name, "Draft Edited", true);
    require(model.deleteClient(2u), "Deleting non-active client in draft should succeed");
    require(reg.getVersionsMap().size() == 2u && reg.getVersion(2u)->getName() == "Secondary 8.60",
            "Live registry must remain completely untouched before saveAll()");
    model.discardChanges();
    require(!model.status().has_dirty && model.status().total_draft_count == 2u &&
                model.getDraft(2u)->client.getName() == "Secondary 8.60",
            "discardChanges must restore drafts from registry");

    // Inline addClient() creates version == 0 draft, rejected by saveAll() validation
    const uint32_t badIdx = model.addClient();
    require(model.status().selected_index == badIdx &&
                model.getDraft(badIdx)->client.getVersion() == 0u &&
                model.getDraft(badIdx)->readiness.status == ClientReadinessStatus::NeedsSetup,
            "Inline addClient() must create and select a NeedsSetup draft with version == 0");
    require(!model.saveAll() && !model.validationError().empty(),
            "saveAll validation must reject version == 0");
    require(model.deleteClient(badIdx), "Cleanup of zero-version draft failed");

    // Signature validation lives on read-only status() and gates saveAll()
    model.selectClient(2u);
    require(model.status().dat_sig_valid && model.status().spr_sig_valid,
            "Signatures should start valid");
    model.setTextField(ClientConfigTextField::DatSignature, "123456789", true);
    require(!model.status().dat_sig_valid && model.formState().dat_signature == "123456789",
            "9-digit DAT signature must mark status().dat_sig_valid false");
    require(!model.saveAll() && !model.validationError().empty(),
            "Invalid DAT signature must block saveAll()");
    model.setTextField(ClientConfigTextField::DatSignature, "4C2C7993", true);
    model.setTextField(ClientConfigTextField::SprSignature, "4C220594", true);
    require(model.status().dat_sig_valid && model.status().spr_sig_valid &&
                model.getDraft(2u)->client.getDatSignature() == 0x4C2C7993u &&
                model.getDraft(2u)->client.getSprSignature() == 0x4C220594u,
            "Valid hex signatures must clear status invalid flags and update draft");
    model.discardChanges();

    // External items.otb preserves clientPath, and runtime change sets reload_required
    model.selectClient(1u);
    require(!model.status().reload_required, "Reload should not be required before runtime change");
    model.setTextField(ClientConfigTextField::ItemsDbPath,
                       formatNativePath(tmp / "external" / "items.otb"), true);
    require(model.getDraft(1u)->client.getClientPath() == tmp / "c1_folder",
            "External items.otb must not wipe clientPath");
    require(model.saveAll(), "saveAll failed: " + model.validationError());
    require(model.status().reload_required, "Changing active client itemsDb must set reload_required");
    model.requestReloadActiveClient();
    require(reloadRequestedFor == 1u, "requestReloadActiveClient did not invoke callback for index 1");
}

void testPerDraftHexSignatureValidation(const fs::path& tmp) {
    ClientVersionRegistry reg;
    reg.setClientsFilePath(tmp / "sig_validation_clients.toml");
    ClientVersion c1(1, 1098, "Client 10.98", 57);
    c1.setDefault(true);
    ClientVersion c2(2, 860, "Client 8.60", 20);
    require(reg.addClient(c1) && reg.addClient(c2), "addClient failed");

    ClientConfigurationController ctrl;
    ctrl.init(&reg, nullptr);
    ctrl.open();
    IClientConfigEditorModel& model = ctrl;

    // Enter invalid 9-digit DAT signature on Client 2
    model.selectClient(2u);
    require(model.status().dat_sig_valid && model.status().spr_sig_valid,
            "Client 2 signatures should start valid");
    model.setTextField(ClientConfigTextField::DatSignature, "123456789", true);
    require(!model.status().dat_sig_valid && model.status().has_dirty &&
                model.formState().dat_signature == "123456789",
            "Invalid 9-digit DAT signature must invalidate Client 2 draft and preserve text");

    // Switching to Client 1 must NOT reset Client 2's invalid state or allow saveAll() bypass
    model.selectClient(1u);
    require(model.status().dat_sig_valid && model.status().spr_sig_valid,
            "Client 1's own signatures must still report valid");
    require(!model.saveAll() && !model.validationError().empty() &&
                model.validationError().find("Client 8.60") != std::string::npos,
            "saveAll() must reject save when another (unselected) draft has an invalid DAT signature");

    // Switching back to Client 2 must restore the invalid flag and raw invalid input text
    model.selectClient(2u);
    require(!model.status().dat_sig_valid && model.formState().dat_signature == "123456789",
            "Switching back to Client 2 must retain dat_sig_valid == false and invalid text");

    // Same cross-client invariant for SPR signature while fixing DAT signature
    model.setTextField(ClientConfigTextField::DatSignature, "4C2C7993", true);
    model.setTextField(ClientConfigTextField::SprSignature, "ABCDEF123", true);
    require(model.status().dat_sig_valid && !model.status().spr_sig_valid &&
                model.formState().spr_signature == "ABCDEF123",
            "Invalid 9-digit SPR signature must invalidate Client 2 draft and preserve text");

    model.selectClient(1u);
    require(!model.saveAll() && !model.validationError().empty() &&
                model.validationError().find("Client 8.60") != std::string::npos,
            "saveAll() must reject save when another draft has an invalid SPR signature");

    model.selectClient(2u);
    require(model.status().dat_sig_valid && !model.status().spr_sig_valid &&
                model.formState().spr_signature == "ABCDEF123",
            "Switching back to Client 2 must retain spr_sig_valid == false and invalid text");

    // Fixing SPR signature clears invalid state and allows saveAll() to succeed
    model.setTextField(ClientConfigTextField::SprSignature, "4C220594", true);
    require(model.status().dat_sig_valid && model.status().spr_sig_valid &&
                model.saveAll(),
            "saveAll() must succeed after fixing invalid signature: " + model.validationError());
    require(reg.getVersion(2u)->getDatSignature() == 0x4C2C7993u &&
                reg.getVersion(2u)->getSprSignature() == 0x4C220594u,
            "Committed registry must contain updated Client 2 DAT/SPR signatures");
}

void testInlineAddAndCompanionOrigins(const fs::path& tmp) {
    const fs::path client860 = tmp / "inline_860_client";
    writeGen5NonExtendedDat(client860 / "Tibia.dat", 0x4C2C7993u);
    writeMultiSpriteSpr(client860 / "Tibia.spr", 0x4C220594u, 4u, false, false);
    writeMinimalOtb(client860 / "items.otb", 3u, 20u);
    writeTextFile(client860 / "items.xml", "<items/>");

    ClientVersionRegistry reg;
    reg.setClientsFilePath(tmp / "inline_origin_clients.toml");
    ConfigService dummyCfg;
    require(reg.loadDefaults(dummyCfg), "loadDefaults failed");

    ClientConfigurationController ctrl;
    ctrl.init(&reg, nullptr);
    ctrl.open();
    IClientConfigEditorModel& model = ctrl;

    // 1. Inline addClient() + applyClientFolderAndDetect() auto-fills profile name & fields
    const uint32_t idx = model.addClient();
    model.applyClientFolderAndDetect(client860);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (model.status().isDetectingClient(idx) && std::chrono::steady_clock::now() < deadline) {
        ctrl.processAsync();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ctrl.processAsync();
    require(!model.status().isDetectingClient(idx), "Inline applyClientFolderAndDetect timed out");

    const auto* d = model.getDraft(idx);
    require(d != nullptr && d->client.getName() == "Tibia 8.60" && d->client.getVersion() == 860u &&
                d->client.getDataSource() == ItemDataSource::OTB && d->client.getDataDirectory() == "860" &&
                d->client.getMetadataFile() == "Tibia.dat" && d->client.getSpritesFile() == "Tibia.spr" &&
                d->readiness.status == ClientReadinessStatus::Ready,
            "Inline folder detection failed to auto-fill profile name and fields");

    // 2. items.otb stays ClientFolder (Auto) and items.xml stays BundledData across sync & saveAll()
    auto checkAutoOtbAndBundledXml = [&](const char* stage) {
        const auto* cur = model.getDraft(idx);
        const auto& form = model.formState();
        require(cur != nullptr && cur->items_db_origin == AssetSourceOrigin::ClientFolder &&
                    cur->readiness.items_db_origin == AssetSourceOrigin::ClientFolder &&
                    form.items_db == cur->readiness.resolved_items_db_path &&
                    form.items_db == formatNativePath(client860 / "items.otb"),
                std::string(stage) + ": auto-detected items.otb must preserve ClientFolder (Auto) and full path");
        require(cur->client.getCustomItemsXmlPath().empty() && cur->items_xml_origin == AssetSourceOrigin::None &&
                    cur->readiness.has_items_xml && cur->readiness.items_xml_origin == AssetSourceOrigin::BundledData &&
                    !cur->readiness.resolved_items_xml_path.empty() &&
                    form.items_xml == cur->readiness.resolved_items_xml_path,
                std::string(stage) + ": items.xml must remain BundledData with empty override and full path");
    };
    checkAutoOtbAndBundledXml("post-detect");
    model.selectClient(0u);
    model.selectClient(idx);
    checkAutoOtbAndBundledXml("post-reselect");
    require(model.saveAll(), "saveAll failed: " + model.validationError());
    checkAutoOtbAndBundledXml("post-saveAll");
    ctrl.open();
    checkAutoOtbAndBundledXml("post-reopen");

    // 2b. Verify sealed IClientConfigEditorModel value-passing commands + unbounded std::string formState()
    {
        const auto st = model.status();
        require(st.is_open && st.selected_index == idx && !st.has_dirty,
                "IClientConfigEditorModel::status() mismatch after reopen");
        const std::string longDesc(320u, 'x');
        model.setTextField(ClientConfigTextField::Description, longDesc, true);
        model.setIntField(ClientConfigIntField::OtbVersion, -5);
        model.setIntField(ClientConfigIntField::OtbMajor, 4);
        model.setDatFormat(DatFormat::Format1057);
        model.setBoolField(ClientConfigBoolField::Extended, true);
        require(model.getDraft(idx)->client.getDescription() == longDesc &&
                    model.formState().description == longDesc &&
                    model.getDraft(idx)->client.getOtbVersion() == 0u &&
                    model.formState().otb_id == 0 &&
                    model.getDraft(idx)->client.getOtbMajor() == 4u &&
                    model.formState().otb_major == 4 &&
                    model.getDraft(idx)->client.getDatFormat() == DatFormat::Format1057 &&
                    model.formState().dat_format == DatFormat::Format1057 &&
                    model.getDraft(idx)->client.supportsExtendedSprites() &&
                    model.formState().extended,
                "Sealed IClientConfigEditorModel value-passing commands failed");
        model.discardChanges();
        require(!model.status().has_dirty, "discardChanges through narrow model failed");
    }

    // 3. items.xml turns UserOverride ONLY on manual edit and clearing reverts to BundledData
    const fs::path extXml = tmp / "override_assets" / "custom_items.xml";
    writeTextFile(extXml, "<items/>");
    model.setTextField(ClientConfigTextField::ItemsXmlPath, formatNativePath(extXml), true);
    d = model.getDraft(idx);
    require(d->items_xml_origin == AssetSourceOrigin::UserOverride &&
                d->readiness.items_xml_origin == AssetSourceOrigin::UserOverride &&
                d->client.getCustomItemsXmlPath() == extXml,
            "Manual items.xml override must set UserOverride origin");
    model.setTextField(ClientConfigTextField::ItemsXmlPath, "", true);
    checkAutoOtbAndBundledXml("post-xml-reset");

    // 4. Manual items.otb override sets UserOverride; clearing reverts to ClientFolder then BundledData
    const fs::path extOtb = tmp / "override_assets" / "custom_items.otb";
    writeMinimalOtb(extOtb, 3u, 20u);
    model.setTextField(ClientConfigTextField::ItemsDbPath, formatNativePath(extOtb), true);
    d = model.getDraft(idx);
    require(d->items_db_origin == AssetSourceOrigin::UserOverride &&
                d->readiness.items_db_origin == AssetSourceOrigin::UserOverride,
            "Manual items.otb override must set UserOverride origin");
    model.setTextField(ClientConfigTextField::ItemsDbPath, "", true);
    checkAutoOtbAndBundledXml("post-otb-reset-local");

    std::error_code ec;
    fs::remove(client860 / "items.otb", ec);
    model.setTextField(ClientConfigTextField::ItemsDbPath, formatNativePath(extOtb), true);
    model.setTextField(ClientConfigTextField::ItemsDbPath, "", true);
    d = model.getDraft(idx);
    require(d->client.getCustomItemsDbPath().empty() && d->items_db_origin == AssetSourceOrigin::None &&
                d->readiness.has_items_db && d->readiness.items_db_origin == AssetSourceOrigin::BundledData &&
                !d->readiness.resolved_items_db_path.empty() &&
                model.formState().items_db == d->readiness.resolved_items_db_path,
            "Resetting items.otb override without local items.otb must fall back to BundledData");
}

void testStartupV5ZeroAutoMatchAndCachedRows(const fs::path& tmp) {
    const fs::path protoDir = tmp / "v5_proto";
    writeSyntheticProtobufFolder(protoDir);

    ChunkedMap map;
    map.createNew(256, 256, 1525, static_cast<uint32_t>(OtbmVersion::V5), 0u, 0u, "OTBM V5 items 0.0");
    const fs::path v5MapPath = tmp / "v5_zero_items.otbm";
    require(OtbmWriter::write(v5MapPath, map, OtbmVersion::V5).success, "Failed to write V5 0.0 map");

    ConfigService config;
    config.setConfigPath(tmp / "startup_v5_cfg.toml");
    ClientVersionRegistry reg;
    ClientVersion legacy(1, 1098, "Legacy 10.98", 57);
    legacy.setOtbMajor(3);
    legacy.setDataSource(ItemDataSource::OTB);
    legacy.setDefault(true);

    ClientVersion proto(2, 1525, "Protobuf 15.25", 4);
    proto.setOtbMajor(4);
    proto.setDataSource(ItemDataSource::Protobuf);
    proto.setMapVersionsSupported({2, 3, 4});
    proto.setClientPath(protoDir);
    proto.setMetadataFile("assets/appearances-1525.dat");
    proto.setSpritesFile("assets/catalog-content.json");
    require(reg.addClient(legacy) && reg.addClient(proto), "addClient failed");

    const SelectedMapInfo peeked = StartupController::peekSelectedMapInfo(v5MapPath, reg);
    require(peeked.valid && peeked.items_major_version == 0u && peeked.items_minor_version == 0u &&
                peeked.client_version == 1525u,
            "OTBM V5 (items 0.0) must auto-match Protobuf 1525 client");

    RecentLocationsService recent;
    ViewSettings view;
    MapTabManager tabs;
    BrushRegistry brushes;
    TilesetService tilesets(brushes);
    AppStateManager state;
    MapEditor::AppLogic::OperationCoordinator op_coord;
    MapOperationHandler mapOps(config, reg, recent, tabs, brushes, tilesets, op_coord);
    StartupDialog dialog;
    dialog.initialize(&reg, &config);
    StartupController startup(dialog, mapOps, config, reg, recent, state);

    // Prove AvailableClientsPanel cached presentation does zero live FS I/O after cache capture
    const ClientRowCache frozenRow =
        AvailableClientsPanel::buildRowCache(proto, reg.getDefaultVersion());
    require(frozenRow.index == 2u && frozenRow.files_valid && frozenRow.configured,
            "AvailableClientsPanel::buildRowCache mismatch");
    std::error_code ec;
    fs::remove_all(protoDir, ec);
    const auto pres = AvailableClientsPanel::buildRowPresentation(frozenRow, &peeked);
    require(pres.files_valid && pres.configured && pres.badge_kind == ClientBadgeKind::Match,
            "Cached ClientRowCache presentation must not perform live FS calls");

    // Re-create protoDir and verify full StartupController auto-match on OTBM V5 0.0 click
    writeSyntheticProtobufFolder(protoDir);
    startup.refreshCaches();
    const std::vector<RecentMapEntry> entries{{v5MapPath, "v5_zero_items.otbm", "2026-12-19 00:00", 0, true}};
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    auto frame = [&]() { ImGui::NewFrame(); dialog.render(entries, startup.getMatchedClientIndex()); ImGui::Render(); };
    frame();
    io.AddMousePosEvent(160.0f, 152.0f);
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    require(dialog.hasResult(), "Expected SelectRecentMap result from click");
    startup.update();
    require(startup.getMatchedClientIndex() == 2u && dialog.canLoadNow(),
            "StartupController must auto-select Protobuf client 2 for OTBM V5 (items 0.0)");
    const ClientInfo& ci = dialog.getClientInfo();
    require(ci.config_type == "PROTO" && ci.supported_otbm_versions == "5, 4, 3" && ci.otbm_matches,
            "evaluateClientCompatibility must populate config_type, supported_otbm_versions, and otbm_matches");
    ImGui::DestroyContext(ctx);
}

void testStartupUiHelpers() {
    require(formatSupportedOtbmVersions({1u, 3u, 2u, 4u, 3u}, 0u) == "5, 4, 3, 2",
            "formatSupportedOtbmVersions must convert to 1..5, dedup, and sort descending");
    require(formatSupportedOtbmVersions({}, 2u) == "3",
            "formatSupportedOtbmVersions empty list must use fallback");
    SelectedMapInfo mapInfo;
    ClientInfo clientInfo;
    require(!computeStartupCompatibility(mapInfo, clientInfo).compare,
            "Compatibility must be neutral when map or client is invalid");
    mapInfo.valid = true;
    mapInfo.otbm_version = 4u;
    mapInfo.items_major_version = 0u;
    mapInfo.items_minor_version = 0u;
    clientInfo.version = 1525u;
    clientInfo.config_type = "PROTO";
    clientInfo.otbm_matches = true;
    clientInfo.signatures_match = true;
    clientInfo.items_major_version = 4u;
    clientInfo.items_minor_version = 4u;
    const auto protoCompat = computeStartupCompatibility(mapInfo, clientInfo);
    require(protoCompat.compare && protoCompat.otbm_match && protoCompat.major_match && protoCompat.minor_match,
            "OTBM V5 Protobuf items 0.0 must match compatible Protobuf client");
    mapInfo.is_sec = true;
    require(!computeStartupCompatibility(mapInfo, clientInfo).compare,
            "SEC maps must not highlight OTBM/items version mismatch");
}

void testExternalDataDirAndExplicitFailClosed(const fs::path& tmp) {
    // 1) Absolute external .../data/1098 must NOT be stripped to "1098"
    const fs::path extDataDir = tmp / "MyServer" / "data" / "1098";
    fs::create_directories(extDataDir);
    ClientVersion extCv;
    extCv.setDataSource(ItemDataSource::Protobuf);
    extCv.setDataDirectory(MapEditor::Utils::fromUtf8Path(extDataDir));
    require(MapEditor::Utils::toUtf8Path(extCv.getDataDirectory()) == extDataDir,
            "ClientVersion::setDataDirectory must preserve absolute external .../data/<ver> path");
    require(extCv.resolveDataPath(tmp / "bundled") == extDataDir,
            "resolveDataPath must return existing absolute external data dir");

    // Missing absolute external Protobuf data dir must NOT fall back to bundled 1525-CrystalServer
    const fs::path bundled = tmp / "bundled_proto";
    fs::create_directories(bundled / "1525-CrystalServer");
    const fs::path missingExt = tmp / "DeletedServer" / "data" / "custom";
    extCv.setDataDirectory(MapEditor::Utils::fromUtf8Path(missingExt));
    require(extCv.resolveDataPath(bundled).empty(),
            "Missing absolute external dataDirectory must fail closed without bundled fallback");

    // 2) Missing explicit custom.dat / custom_items_db / custom_items_xml fail closed
    const fs::path clientDir = tmp / "explicit_client";
    fs::create_directories(clientDir);
    writeTextFile(clientDir / "tibia.dat", "d");
    writeTextFile(clientDir / "Tibia.spr", "s");
    writeTextFile(bundled / "items.otb", "o");
    ClientVersion cv;
    cv.setDataSource(ItemDataSource::OTB);
    cv.setClientPath(clientDir);
    cv.setMetadataFile("Tibia.dat");
    cv.setSpritesFile("Tibia.spr");
    require(MapEditor::Utils::equalsIgnoreCaseAscii(
                MapEditor::Utils::fromUtf8Path(cv.getResolvedDatPath().filename()),
                "tibia.dat"),
            "Configured Tibia.dat must match tibia.dat case-insensitively");
    std::filesystem::path resolvedMeta;
    std::string loadErr;
    cv.setMetadataFile("custom_missing.dat");
    require(cv.getResolvedDatPath().empty() && !cv.validateFiles(bundled) &&
                !MapEditor::AppLogic::ClientDataWorkerLoader::validateClientFiles(
                    1u, cv, ItemDataSource::OTB, bundled, resolvedMeta, loadErr),
            "Missing explicit custom_missing.dat must fail closed in validateFiles and ClientDataWorkerLoader");
    cv.setMetadataFile("Tibia.dat");
    cv.setCustomItemsDbPath("missing_custom.otb");
    require(!cv.validateFiles(bundled) &&
                !MapEditor::AppLogic::ClientDataWorkerLoader::validateClientFiles(
                    1u, cv, ItemDataSource::OTB, bundled, resolvedMeta, loadErr),
            "Missing explicit custom_items_db_path must fail closed instead of using bundled items.otb");
    cv.setCustomItemsDbPath({});
    cv.setCustomItemsXmlPath("missing_custom_items.xml");
    require(!cv.validateFiles(bundled) &&
                !MapEditor::AppLogic::ClientDataWorkerLoader::validateClientFiles(
                    1u, cv, ItemDataSource::OTB, bundled, resolvedMeta, loadErr),
            "Missing explicit custom_items_xml_path must fail closed");
    writeTextFile(clientDir / "rel_items.xml", "<items/>");
    cv.setCustomItemsXmlPath("rel_items.xml");
    require(cv.getResolvedCustomItemsXmlPath() ==
                (clientDir / "rel_items.xml").lexically_normal() &&
                cv.validateFiles(bundled) &&
                MapEditor::Services::ClientConfig::ClientReadinessEvaluator::
                    validateClientFilesForLoad(cv, bundled),
            "Relative custom_items_xml_path must resolve against client_path consistently");

    // 3) CatalogContentCodec rejects ../ sheet/appearances traversal, invalid range,
    //    and missing external absolute catalog path (never rewriting to client_path/filename)
    MapEditor::IO::CatalogContentDocument badDoc;
    badDoc.entries.push_back(MapEditor::IO::CatalogRawEntry{
        .kind = MapEditor::IO::CatalogEntryKind::Sprite,
        .typeString = "sprite",
        .file = "../../outside.bmp.lzma",
        .sprite = MapEditor::IO::CatalogSpriteSheetEntry{
            .file = "../../outside.bmp.lzma",
            .spriteType = 0u,
            .firstSpriteId = 1u,
            .lastSpriteId = 1u,
        },
    });
    std::vector<std::string> warnings;
    std::string err;
    require(!badDoc.validate(warnings, err),
            "CatalogContentDocument::validate must reject '../' sprite sheet traversal");

    const fs::path badProtoDir = tmp / "bad_proto_client" / "assets";
    fs::create_directories(badProtoDir);
    writeTextFile(badProtoDir / "appearances.dat", "a");
    writeTextFile(badProtoDir / "catalog-content.json",
                  R"([{"type":"appearances","file":"appearances.dat"},{"type":"sprite","file":"../evil.bmp.lzma","spritetype":0,"firstspriteid":1,"lastspriteid":1}])");
    ClientVersion badProtoCv;
    badProtoCv.setDataSource(ItemDataSource::Protobuf);
    badProtoCv.setClientPath(badProtoDir.parent_path());
    require(!MapEditor::IO::CatalogContentCodec::validateClientProtobufFiles(badProtoCv, &err) &&
                !MapEditor::Services::ClientConfig::ClientReadinessEvaluator::
                    validateClientFilesForLoad(badProtoCv, bundled, &err),
            "validateClientProtobufFiles and ClientReadinessEvaluator must reject unsafe sprite sheet traversal");
    writeTextFile(badProtoDir / "catalog-content.json",
                  R"([{"type":"appearances","file":"../outside_app.dat"}])");
    require(!MapEditor::IO::CatalogContentCodec::validateClientProtobufFiles(badProtoCv, &err),
            "validateClientProtobufFiles must reject '../' appearances traversal");
    MapEditor::Services::ClientConfig::ClientConfigDraft badDraft;
    badDraft.client = badProtoCv;
    badDraft.client.setVersion(1525u);
    MapEditor::Services::ClientConfig::ClientReadinessEvaluator::
        refreshDraftReadiness(badDraft, bundled);
    require(badDraft.readiness.status ==
                MapEditor::Services::ClientConfig::ClientReadinessStatus::MissingFiles &&
                !badDraft.readiness.has_sprites &&
                std::find(badDraft.readiness.missing_files.begin(),
                          badDraft.readiness.missing_files.end(),
                          "catalog-content.json (invalid)") !=
                    badDraft.readiness.missing_files.end(),
            "refreshDraftReadiness must mark unsafe catalog-content.json as MissingFiles instead of Ready");

    const fs::path protoDir = tmp / "custom_proto_client" / "assets";
    fs::create_directories(protoDir);
    writeTextFile(protoDir / "catalog-content.json",
                  R"([{"type":"appearances","file":"my_objects.dat"}])");
    writeTextFile(protoDir / "my_objects.dat", "a");
    const fs::path otherProtoDir = tmp / "other_proto_client" / "assets";
    fs::create_directories(otherProtoDir);
    writeTextFile(otherProtoDir / "catalog-content.json",
                  R"([{"type":"appearances","file":"appearances.dat"}])");
    writeTextFile(otherProtoDir / "appearances.dat", "a");
    ClientVersion protoCv;
    protoCv.setDataSource(ItemDataSource::Protobuf);
    protoCv.setClientPath(protoDir.parent_path());
    require(MapEditor::IO::CatalogContentCodec::validateClientProtobufFiles(protoCv, &err),
            "CatalogContentCodec::validateClientProtobufFiles must accept custom appearances filename");
    // Out-of-base absolute sprites_file must NOT be silently redirected to client_path/assets/catalog-content.json
    // (for both same-path and distinct client_path_override).
    const fs::path missingExtCat = tmp / "missing_ext_dir" / "catalog-content.json";
    protoCv.setSpritesFile(MapEditor::Utils::fromUtf8Path(missingExtCat));
    require(!MapEditor::IO::CatalogContentCodec::validateClientProtobufFiles(
                protoCv, &err, protoCv.getClientPath()) &&
                !MapEditor::IO::CatalogContentCodec::validateClientProtobufFiles(
                    protoCv, &err, otherProtoDir.parent_path()) &&
                !MapEditor::AppLogic::ClientDataWorkerLoader::validateClientFiles(
                    1u, protoCv, ItemDataSource::Protobuf, bundled, resolvedMeta, loadErr),
            "Missing explicit out-of-base absolute catalog-content.json must fail closed without redirecting to client_path/assets/");
    protoCv.setSpritesFile({});
    protoCv.setCustomItemsXmlPath("missing_proto_items.xml");
    require(!MapEditor::Services::ClientConfig::ClientReadinessEvaluator::
                validateClientFilesForLoad(protoCv, bundled, &err),
            "Startup/Load readiness must reject Protobuf client with missing custom_items_xml_path");

    // 4) AvailableClientsPanel & computeStartupCompatibility recognize Canary V3 (3.62) & V4 (4.4)
    ClientRowCache protoRow;
    protoRow.data_source = ItemDataSource::Protobuf;
    SelectedMapInfo canaryV3;
    canaryV3.valid = true;
    canaryV3.otbm_version = 2u;
    canaryV3.items_major_version = 3u;
    canaryV3.items_minor_version = 62u;
    require(AvailableClientsPanel::doesClientMatchMap(protoRow, &canaryV3),
            "AvailableClientsPanel must match Protobuf client on Canary V3 (3.62)");
    ClientInfo protoCi;
    protoCi.version = 1525u;
    protoCi.config_type = "PROTO";
    protoCi.otbm_matches = true;
    protoCi.signatures_match = true;
    const auto v3Compat = computeStartupCompatibility(canaryV3, protoCi);
    require(v3Compat.major_match && v3Compat.minor_match,
            "computeStartupCompatibility must accept Canary V3 (3.62) for Protobuf client");
    ClientInfo otbCi = protoCi;
    otbCi.config_type = "OTB";
    require(!computeStartupCompatibility(canaryV3, otbCi).major_match,
            "computeStartupCompatibility must NOT apply Protobuf compatibility to OTB clients");
    SelectedMapInfo canaryV4 = canaryV3;
    canaryV4.otbm_version = 3u;
    canaryV4.items_major_version = 4u;
    canaryV4.items_minor_version = 4u;
    require(AvailableClientsPanel::doesClientMatchMap(protoRow, &canaryV4),
            "AvailableClientsPanel must match Protobuf client on Canary V4 (4.4)");
    const auto v4Compat = computeStartupCompatibility(canaryV4, protoCi);
    require(v4Compat.major_match && v4Compat.minor_match,
            "computeStartupCompatibility must accept Canary V4 (4.4) for Protobuf client");
}

} // namespace

TME_TEST_MAIN(ClientConfigRemediationTests) {
    try {
        TempDirGuard tmp("tme-client-config-remediation-tests");
        RemediationCoreTests::testAtomicFileWrites(tmp.path);
        RemediationCoreTests::testStoragePaths(tmp.path);
        RemediationCoreTests::testConfigServiceTomlRoundTrip(tmp.path);
        RemediationCoreTests::testAppSettingsAndTypography(tmp.path);
        RemediationCoreTests::testClientVersionPersistenceToml(tmp.path);
        RemediationCoreTests::testDomainClientVersion(tmp.path);
        testOtfiAndAssetDetector(tmp.path);
        testAsyncDetectorAndDryRun(tmp.path);
        testClientConfigControllerDraftsLocksAndReload(tmp.path);
        testPerDraftHexSignatureValidation(tmp.path);
        testInlineAddAndCompanionOrigins(tmp.path);
        testStartupV5ZeroAutoMatchAndCachedRows(tmp.path);
        testStartupUiHelpers();
        testExternalDataDirAndExplicitFailClosed(tmp.path);
        std::cout << "ClientConfigRemediationTests PASSED\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ClientConfigRemediationTests FAILED: " << e.what() << "\n";
        return 1;
    }
}
