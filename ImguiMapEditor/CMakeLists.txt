cmake_minimum_required(VERSION 3.25)

if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
endif()

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

if((NOT DEFINED CMAKE_TOOLCHAIN_FILE OR CMAKE_TOOLCHAIN_FILE STREQUAL "") AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json")
    set(_tme_vcpkg_candidates
        "$ENV{VCPKG_ROOT}"
        "C:/vcpkg"
        "C:/src/vcpkg"
        "$ENV{USERPROFILE}/vcpkg"
        "$ENV{USERPROFILE}/source/repos/vcpkg"
    )
    foreach(_tme_vcpkg_root IN LISTS _tme_vcpkg_candidates)
        if(NOT "${_tme_vcpkg_root}" STREQUAL "")
            file(TO_CMAKE_PATH "${_tme_vcpkg_root}/scripts/buildsystems/vcpkg.cmake" _tme_vcpkg_toolchain)
            if(EXISTS "${_tme_vcpkg_toolchain}")
                set(CMAKE_TOOLCHAIN_FILE "${_tme_vcpkg_toolchain}" CACHE FILEPATH "Vcpkg toolchain file." FORCE)
                message(STATUS "Auto-detected vcpkg toolchain: ${CMAKE_TOOLCHAIN_FILE}")
                if(CMAKE_HOST_WIN32 AND (NOT DEFINED VCPKG_TARGET_TRIPLET OR VCPKG_TARGET_TRIPLET STREQUAL ""))
                    set(VCPKG_TARGET_TRIPLET "x64-windows" CACHE STRING "Vcpkg target triplet." FORCE)
                endif()
                break()
            endif()
        endif()
    endforeach()
    unset(_tme_vcpkg_candidates)
    unset(_tme_vcpkg_root)
    unset(_tme_vcpkg_toolchain)
endif()

project(TibiaMapEditor VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(TME_UNITY_BUILD "Enable unity build for faster compilation." OFF)
option(TME_ENABLE_IPO "Enable interprocedural optimization in optimized builds." ON)
option(TME_ENABLE_PCH "Enable precompiled headers for faster compilation." ON)
option(TME_ENABLE_ARCH_OPTIMIZATIONS "Enable host-specific CPU optimizations for local optimized builds." OFF)
option(TME_BUILD_IMGUI_DEMO "Compile Dear ImGui demo sources." OFF)
option(TME_BUILD_TESTS "Configure unit test targets." ON)
option(TME_BUILD_GPU_TESTS "Configure GPU-labeled test targets." ON)
option(TME_CONSOLIDATE_TESTS "Consolidate unit tests into layer/GPU multi-test runner executables." ON)
option(TME_BUILD_BENCHMARKS "Configure standalone benchmark targets." ON)
option(TME_EXCLUDE_TESTS_FROM_ALL "Exclude unit tests and benchmarks from default ALL / Build Solution." OFF)
option(TME_USE_LLD "Prefer lld-link on Windows when IPO is disabled." ON)
option(TME_ENABLE_ASAN "Enable AddressSanitizer instrumentation (MSVC / GCC / Clang)." OFF)

if(WIN32 AND TME_USE_LLD AND NOT TME_ENABLE_IPO AND NOT TME_ENABLE_ASAN)
    set(_tme_lld_hints)
    if(CMAKE_CXX_COMPILER)
        get_filename_component(_tme_cl_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        list(APPEND _tme_lld_hints
            "${_tme_cl_dir}"
            "${_tme_cl_dir}/../../../../Llvm/x64/bin"
            "${_tme_cl_dir}/../../../../../Llvm/x64/bin"
        )
    endif()
    if(DEFINED ENV{VCToolsInstallDir} AND NOT "$ENV{VCToolsInstallDir}" STREQUAL "")
        file(TO_CMAKE_PATH "$ENV{VCToolsInstallDir}/../../Llvm/x64/bin" _tme_vc_llvm)
        list(APPEND _tme_lld_hints "${_tme_vc_llvm}")
    endif()
    if(DEFINED ENV{VSINSTALLDIR} AND NOT "$ENV{VSINSTALLDIR}" STREQUAL "")
        file(TO_CMAKE_PATH "$ENV{VSINSTALLDIR}/VC/Tools/Llvm/x64/bin" _tme_vs_llvm)
        list(APPEND _tme_lld_hints "${_tme_vs_llvm}")
    endif()
    list(APPEND _tme_lld_hints "C:/Program Files/LLVM/bin")
    find_program(TME_LLD_LINK_EXECUTABLE NAMES lld-link lld-link.exe HINTS ${_tme_lld_hints})
    if(TME_LLD_LINK_EXECUTABLE)
        set(CMAKE_LINKER "${TME_LLD_LINK_EXECUTABLE}")
        message(STATUS "Using lld-link: ${TME_LLD_LINK_EXECUTABLE}")
    else()
        message(STATUS "lld-link not found; falling back to default linker.")
    endif()
    unset(_tme_lld_hints)
    unset(_tme_cl_dir)
    unset(_tme_vc_llvm)
    unset(_tme_vs_llvm)
endif()

if(TME_ENABLE_ASAN AND MSVC)
    foreach(_tme_flag_var IN ITEMS CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_DEBUG CMAKE_CXX_FLAGS_RELWITHDEBINFO)
        if(DEFINED ${_tme_flag_var})
            string(REGEX REPLACE "[/-]RTC[1suc]+" "" ${_tme_flag_var} "${${_tme_flag_var}}")
            string(REGEX REPLACE "[/-]ZI([^A-Za-z0-9_]|$)" "/Z7\\1" ${_tme_flag_var} "${${_tme_flag_var}}")
        endif()
    endforeach()
    unset(_tme_flag_var)

    if(NOT DEFINED CMAKE_MSVC_DEBUG_INFORMATION_FORMAT
       OR CMAKE_MSVC_DEBUG_INFORMATION_FORMAT STREQUAL ""
       OR CMAKE_MSVC_DEBUG_INFORMATION_FORMAT MATCHES "EditAndContinue")
        set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "Embedded")
    endif()

    if(WIN32 AND CMAKE_CXX_COMPILER)
        get_filename_component(_tme_asan_bin_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
        if(EXISTS "${_tme_asan_bin_dir}/clang_rt.asan_dynamic-x86_64.dll")
            set(TME_ASAN_RUNTIME_DLL_RELEASE "${_tme_asan_bin_dir}/clang_rt.asan_dynamic-x86_64.dll")
        endif()
        if(EXISTS "${_tme_asan_bin_dir}/clang_rt.asan_dbg_dynamic-x86_64.dll")
            set(TME_ASAN_RUNTIME_DLL_DEBUG "${_tme_asan_bin_dir}/clang_rt.asan_dbg_dynamic-x86_64.dll")
        endif()
        if(EXISTS "${_tme_asan_bin_dir}/llvm-symbolizer.exe")
            set(TME_ASAN_SYMBOLIZER "${_tme_asan_bin_dir}/llvm-symbolizer.exe")
        else()
            find_program(_tme_llvm_sym NAMES llvm-symbolizer llvm-symbolizer.exe NO_CACHE
                HINTS
                    "${_tme_asan_bin_dir}/../../../../Llvm/x64/bin"
                    "${_tme_asan_bin_dir}/../../../../../Llvm/x64/bin"
            )
            if(_tme_llvm_sym)
                set(TME_ASAN_SYMBOLIZER "${_tme_llvm_sym}")
            endif()
            unset(_tme_llvm_sym)
        endif()
        unset(_tme_asan_bin_dir)
    endif()
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# Find packages (works with both vcpkg and Conan)
find_package(SDL3 CONFIG REQUIRED)
find_package(Freetype REQUIRED)
find_package(glm CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(tomlplusplus CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)
find_package(lz4 CONFIG REQUIRED)
find_package(Boost REQUIRED)
find_package(fmt REQUIRED)
find_package(ZLIB REQUIRED)
find_package(LibLZMA REQUIRED)
find_package(Stb REQUIRED)
find_package(magic_enum CONFIG REQUIRED)

# Fetch ImGui with docking support
include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.93.1-docking
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(imgui)

set(IMGUI_DIR ${imgui_SOURCE_DIR})
set(IMGUI_SOURCES
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdlgpu3.cpp
    ${IMGUI_DIR}/misc/freetype/imgui_freetype.cpp
    ${IMGUI_DIR}/misc/cpp/imgui_stdlib.cpp
)

if(TME_BUILD_IMGUI_DEMO)
    list(APPEND IMGUI_SOURCES ${IMGUI_DIR}/imgui_demo.cpp)
endif()

set_source_files_properties(${IMGUI_SOURCES} PROPERTIES
    SKIP_PRECOMPILE_HEADERS ON
    SKIP_UNITY_BUILD_INCLUSION ON
)

set_source_files_properties(
    IO/Sec/SecTileParser.cpp
    IO/Sec/SecItemParser.cpp
    Utils/ImageFileLoader.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
)

# Collect source files
set(DOMAIN_SOURCES
    Domain/Item.cpp
    Domain/ItemFactory.cpp
    Domain/Tile.cpp
    Domain/TileItemStack.cpp
    Domain/TileExtraData.cpp
    Domain/FormatRules.cpp
    Domain/ClientVersion.cpp
    Domain/MapInstance.cpp
    Domain/Chunk.cpp
    Domain/ChunkedMap.cpp
    Domain/MapEntityRegistry.cpp
    Domain/MapZoneFacade.cpp
    Domain/HouseMetrics.cpp
    Domain/Zones/TileZoneStoreBase.cpp
    Domain/Zones/CanaryZoneStore.cpp
    Domain/Zones/TfsZoneStore.cpp
    Domain/Zones/ZoneToolRegistry.cpp
    Domain/CopyBuffer.cpp
    Domain/ItemDefinitionStore.cpp
    Domain/Spatial/ChunkTileMask.cpp
    Domain/Selection/SelectionBucket.cpp
    Domain/History/TileSnapshot.cpp
    Domain/History/TileSnapshotCodec.cpp
    Domain/History/HistoryEntry.cpp
    Domain/History/HistoryBuffer.cpp
    Domain/History/HistoryManager.cpp
)

set(RENDERING_SOURCES
    Rendering/Animation/CreatureAnimation.cpp
    Rendering/Animation/ItemAnimation.cpp
    Rendering/Core/Texture.cpp
    Rendering/Core/GpuDevice.cpp
    Rendering/Core/GpuStagingRing.cpp
    Rendering/Core/GpuFrameContext.cpp
    Rendering/Core/GpuShaderLoader.cpp
    Rendering/Core/GpuPipelineCache.cpp
    Rendering/Core/GpuRenderTarget.cpp
    Rendering/Core/GpuReadback.cpp
    Rendering/Core/GpuTexture.cpp
    Rendering/Core/SpriteUploadStager.cpp
    Rendering/Camera/ViewCamera.cpp
    Rendering/Map/MapRenderer.cpp
    Rendering/Core/RenderPipeline.cpp
    Rendering/Resources/AtlasShelfAllocator.cpp
    Rendering/Resources/TextureAtlas.cpp
    Rendering/Resources/AtlasManager.cpp
    Rendering/Resources/SpriteAtlasLUT.cpp
    Rendering/Sprites/CreatureSpriteService.cpp
    Rendering/Sprites/SpriteFrameCache.cpp
    Rendering/Sprites/UiSpriteAtlas.cpp
    Rendering/Sprites/UiSpriteAsyncCompositor.cpp
    Rendering/Sprites/UiSpriteFactory.cpp
    Rendering/Sprites/UiOutfitSpriteCompositor.cpp
    Rendering/Sprites/SpriteAlphaMaskCache.cpp
    Rendering/Sprites/SpriteVisualSignatureCache.cpp
    Rendering/Sprites/SpriteAsyncLoader.cpp
    Rendering/Sprites/SpriteLoadQueue.cpp
    Rendering/Sprites/SpriteManager.cpp
    Rendering/Backend/SpriteBatch.cpp
    Rendering/Backend/MultiDrawIndirectRenderer.cpp
    Rendering/Map/TileRenderer.cpp
    Rendering/Map/TileDiagonalRenderer.cpp
    Rendering/Tile/ChunkSpriteCache.cpp
    Rendering/Frame/RenderState.cpp
    Rendering/Passes/FloorFadeCompositor.cpp
    Rendering/Passes/IngameFloorFade.cpp
    Rendering/Passes/IngamePreviewRenderer.cpp
    Rendering/Passes/IngamePreviewTilePass.cpp
    Rendering/Passes/TeleportPreviewRenderer.cpp
    Rendering/Visibility/FloorVisibilityCalculator.cpp
    Rendering/Passes/WallOutlineRenderer.cpp
    Rendering/Passes/ShadeRenderer.cpp
    Rendering/Overlays/OverlaySpriteCache.cpp
    Rendering/Overlays/OverlayAtlasBatch.cpp
    Rendering/Overlays/SilhouetteMaskTexture.cpp
    Rendering/Overlays/SilhouetteOverlayRenderer.cpp
    Rendering/Overlays/TileMaskGpuBuffer.cpp
    Rendering/Overlays/TileMaskOverlayRenderer.cpp
    # ItemPreviewRenderer.cpp removed - now using unified PreviewRenderer
    Rendering/Light/LightGatherer.cpp
    Rendering/Light/LightTexture.cpp
    Rendering/Light/LightOverlay.cpp
    Rendering/Light/LightCache.cpp
    Rendering/Light/LightCompute.cpp
    Rendering/Light/LightUpdateScheduler.cpp
    Rendering/Light/LightManager.cpp
    Rendering/Light/PreviewLightMap.cpp
    Rendering/Minimap/MinimapPageCache.cpp
    Rendering/Minimap/MinimapOverviewCache.cpp
    Rendering/Minimap/MinimapRenderer.cpp
    Rendering/Visibility/ChunkVisibilityManager.cpp
    Rendering/Tile/SpriteGeometry.cpp
    Rendering/Tile/ItemRenderer.cpp
    Rendering/Tile/GroundRenderer.cpp
    Rendering/Tile/CreatureRenderer.cpp
    Rendering/Tile/PodiumRenderer.cpp
    Rendering/Tile/ChunkAnimationPatcher.cpp
    Rendering/Tile/ChunkRenderingStrategy.cpp
    Rendering/Passes/SpawnTintPass.cpp
    Rendering/Overlays/OverlayCollector.cpp
    Rendering/Passes/GhostFloorRenderer.cpp
    Rendering/Frame/RenderingManager.cpp
    Rendering/Frame/FrameDataCollector.cpp
    Rendering/Passes/TerrainPass.cpp
    Rendering/Passes/LightingPass.cpp
    Rendering/Selection/SmartSelectionStrategy.cpp
    Rendering/Selection/PixelPerfectSelectionStrategy.cpp
    Rendering/Selection/PixelPerfectHitTester.cpp
    Rendering/Selection/HoverContourOcclusion.cpp
    Rendering/Selection/SpriteContourBuilder.cpp
    Rendering/Selection/TilePartCollector.cpp
    Rendering/Selection/MagicWandTargetResolver.cpp
    Rendering/Selection/MagicWandVisualMatcher.cpp
    Rendering/Selection/MagicWandMatcher.cpp
    Rendering/Selection/MagicWandSelector.cpp
    Rendering/Selection/MagicWandPreviewContour.cpp
    Rendering/Selection/MagicWandUnifiedMask.cpp
    Rendering/Selection/UnifiedSilhouetteMask.cpp
    Rendering/Selection/SilhouetteMorphology.cpp
    Rendering/Selection/UnifiedSilhouetteRaster.cpp
    Rendering/Selection/TaggedPartsSilhouetteBuilder.cpp
    Rendering/Selection/SilhouetteTargetUtils.cpp
    Rendering/Selection/SelectionSilhouetteBuilder.cpp
    Rendering/Selection/PreviewSilhouetteBuilder.cpp
    Rendering/Selection/WysiwygPreviewSilhouetteBuilder.cpp
    Rendering/Selection/StrokeAlertTileOverrideProvider.cpp
    Rendering/Selection/ActiveStrokeSilhouetteBuilder.cpp
    Rendering/Selection/BucketRegionPreview.cpp
    Rendering/Selection/SearchTargetSilhouetteBuilder.cpp
)

set(IO_SOURCES
    IO/BinaryReader.cpp
    IO/NodeFileReader.cpp
    IO/MemoryNodeFileReader.cpp
    IO/NodeFileWriter.cpp
    IO/OtbReader.cpp
    IO/ScriptReader.cpp
    IO/SrvReader.cpp
    IO/SprReader.cpp
    IO/Otbm/OtbmReader.cpp
    IO/Otbm/OtbmFastReader.cpp
    IO/Otbm/OtbmFastTileParser.cpp
    IO/Otbm/OtbmFastItemParser.cpp
    IO/Otbm/OtbmFastOpaqueParser.cpp
    IO/Otbm/OtbmFastMetaParser.cpp
    IO/Otbm/OtbmWriter.cpp
    IO/Otbm/OtbmWriterItems.cpp
    IO/Otbm/OtbmTileAreaWriter.cpp
    IO/Otbm/OtbmItemAttrCodec.cpp
    IO/Otbm/OtbmWriterEntry.cpp
    IO/Otbm/OtbmIdConverter.cpp
    IO/Otbm/OtbmIdNodeRewriter.cpp
    IO/CreatureXmlReader.cpp
    IO/OtCreatureXmlReader.cpp
    IO/MountXmlReader.cpp
    IO/ItemXmlReader.cpp
    IO/SpawnXmlReader.cpp
    IO/SpawnXmlWriter.cpp
    IO/Spawns/SpawnCodecRegistry.cpp
    IO/Spawns/UnifiedTfsSpawnCodec.cpp
    IO/Spawns/SplitCanarySpawnCodec.cpp
    IO/HouseXmlReader.cpp
    IO/HouseXmlWriter.cpp
    IO/WaypointXmlWriter.cpp
    IO/WaypointXmlReader.cpp
    IO/ZonesXmlReader.cpp
    IO/ZonesXmlWriter.cpp
    IO/MapFormatDetector.cpp
    IO/Zones/ZoneCodecRegistry.cpp
    IO/Zones/CanaryZoneCodec.cpp
    IO/Zones/TfsZoneCodec.cpp
    IO/XmlUtils.cpp
    IO/MaterialIncludeResolver.cpp
    IO/AtomicFile.cpp
    IO/HotkeyTomlReader.cpp
    IO/MenuBarTomlReader.cpp
    IO/PreviewInteractionsTomlReader.cpp
    IO/ReplaceRulesTomlCodec.cpp
    IO/VisualIndexCacheCodec.cpp
    IO/OtfiReader.cpp
    IO/ClientAssetProbe.cpp
    IO/Readers/DatReaderBase.cpp
    IO/Readers/DatReaderV710.cpp
    IO/Readers/DatReaderV740.cpp
    IO/Readers/DatReaderV755.cpp
    IO/Readers/DatReaderV780.cpp
    IO/Readers/DatReaderV860.cpp
    IO/Readers/DatReaderV1010.cpp
    IO/Compression/GzipCodec.cpp
    IO/Compression/ParallelGzipWriter.cpp
    IO/Protobuf/CatalogContentCodec.cpp
    IO/Protobuf/CipBmpLzma.cpp
    IO/Protobuf/AppearancesCodec.cpp
    IO/Protobuf/AppearancesFlagsCodec.cpp
    IO/Protobuf/ProtobufSpriteStore.cpp
    IO/Protobuf/ProtobufToDatConverter.cpp
    IO/SecReader.cpp
    IO/Sec/SecTileParser.cpp
    IO/Sec/SecItemParser.cpp
)

set(CORE_FOUNDATION_SOURCES
    Core/KeyCodes.cpp
)

set(SERVICES_SOURCES
    Utils/PathUtf8.cpp
    Utils/ImageFileLoader.cpp
    Utils/HighlightPalette.cpp
    Services/StoragePaths.cpp
    Services/Visual/ItemSpriteRasterizer.cpp
    Services/Visual/SpriteUtils.cpp
    Services/Visual/SpriteVisualSignature.cpp
    Services/ConfigService.cpp
    Services/Feedback/FeedbackService.cpp
    Services/Feedback/LoadWarningsLog.cpp
    Services/BrushFootprintCalculator.cpp
    Services/BrushSettingsService.cpp
    Services/ClientVersionRegistry.cpp
    Services/ClientVersionPersistence.cpp
    Services/ClientConfig/ClientReadinessEvaluator.cpp
    Services/ClientConfig/ClientDraftStore.cpp
    Services/ClientConfig/ClientFormMapper.cpp
    Services/ClientSignatureDetector.cpp
    Services/ClientAssetDetector.cpp
    Services/AsyncClientDetector.cpp
    Services/ClientDataService.cpp
    Services/ClientCreatureRegistry.cpp
    Services/ClientProtobufLoader.cpp
    Services/CreatureImportService.cpp
    Services/ItemDefinitionResolver.cpp
    Services/ItemXmlOverrideApplier.cpp
    Services/RecentLocationsService.cpp
    Services/ViewSettings.cpp
    Services/LightingPolicy.cpp
    Services/GamePreview/PreviewInteractionCatalog.cpp
    Services/GamePreview/PreviewItemResolver.cpp
    Services/GamePreview/TileTraversalRules.cpp
    Services/GamePreview/TileRmbActions.cpp
    Services/GamePreview/PreviewPathfinder.cpp
    Services/GamePreview/PreviewPlayerSimulator.cpp
    Services/Autoborder/AutoborderEngine.cpp
    Services/Autoborder/AutoborderScratch.cpp
    Services/Autoborder/DualGridBorderPlanner.cpp
    Services/Autoborder/DualGridStampPatterns.cpp
    Services/Autoborder/AutoborderResolvers.cpp
    Services/Autoborder/AlignedAutoborderResolvers.cpp
    Services/Autoborder/StructureBarrierFilter.cpp
    Services/Autoborder/PlannedMutation.cpp
    Services/Autoborder/TileDiff.cpp
    Services/SecondaryClientData.cpp
    Services/AppSettings.cpp
    Services/TilesetService.cpp
    Services/HotkeyRegistry.cpp
    Services/Preview/PreviewService.cpp
    Services/Preview/RawBrushPreviewProvider.cpp
    Services/Preview/PastePreviewProvider.cpp
    Services/Preview/DragPreviewProvider.cpp
    Services/Preview/BrushPreviewFactory.cpp
    Services/Preview/AutoborderBrushPreviewProvider.cpp
    Services/Preview/AutoborderPreviewFootprintCache.cpp
    Services/Preview/AutoborderPreviewTileMaterializer.cpp
    Services/Preview/ActiveStrokeDiffTracker.cpp
    Services/Preview/PreviewOcclusionCollector.cpp
    Services/Preview/PreviewTileOverrideProvider.cpp
    Services/Preview/DoorBrushPreviewProvider.cpp
    Services/Preview/CreaturePreviewProvider.cpp
    Services/Preview/DoodadBrushPreviewProvider.cpp
    Services/Preview/SpawnPreviewProvider.cpp
    Services/Preview/ZoneBrushPreviewProvider.cpp
    Services/Preview/WallPushPullPreviewProvider.cpp
    Services/Map/MapBackupService.cpp
    Services/Map/MapSavingService.cpp
    Services/Map/MapSidecarLoader.cpp
    Services/Map/MapOtbmLoadService.cpp
    Services/Map/MapMergeEntities.cpp
    Services/Map/MapCleanupService.cpp
    Services/Map/MapParityRules.cpp
    Services/Map/MapParityFixer.cpp
    Services/Map/MapParityValidator.cpp
    Services/Map/MixedSpawnExtractor.cpp
    Services/Map/SpawnValidatorService.cpp
    Services/Map/SpawnValidatorTask.cpp
    Services/Map/MinimapExportService.cpp
    Services/Map/MinimapExportOtmm.cpp
    Services/ClipboardService.cpp
    Services/ClipboardPasteExecutor.cpp
    Services/MapMergeService.cpp
    Services/SettingsRegistry.cpp
    Services/TechnicalItemRegistry.cpp
    Services/Selection/SelectionService.cpp
    Services/Selection/SelectionEntityOps.cpp
    Services/Selection/SelectionActions.cpp
    Services/Selection/SelectionTransformActions.cpp
    Services/Selection/BulkSpawnOperations.cpp
    Services/Selection/PostBorderizeSelectionTracker.cpp
    Services/Selection/FloorScopeHelper.cpp
    Services/Selection/LassoSelectionProcessor.cpp
    Services/Map/MapEditingService.cpp
    Services/Map/ItemPropertyClearService.cpp
    Services/Map/GroundFloodFill.cpp
    Services/Map/GroundFloodFillPlanner.cpp
    Services/Map/GroundFloodFillTarget.cpp
    Services/Map/GroundFloodFillBorderOps.cpp
    Services/Map/Fill/FillStrategyRegistry.cpp
    Services/Map/Fill/GroundFillStrategy.cpp
    Services/Map/Fill/WallFillStrategy.cpp
    Services/Map/Fill/RoomOverlayFillStrategy.cpp
    Services/Map/Fill/SurfaceFillStrategies.cpp
    Services/Map/Fill/ScatterEraseFillStrategies.cpp
    Services/Map/Fill/BucketRegionCollector.cpp
    Services/Map/Fill/BucketRegionNonGround.cpp
    Services/Map/WallMaterialSwap.cpp
    Services/Map/WallPushPull.cpp
    Services/Map/MapBorderizeService.cpp
    # Phase 0: Lookup Table Services
    Services/Brushes/BorderLookupService.cpp
    Services/Brushes/WallLookupService.cpp
    Services/Brushes/TableLookupService.cpp
    Services/Brushes/CarpetLookupService.cpp
    Services/Zones/TileFlagClusters.cpp
    Services/Search/MissingGroundClassifier.cpp
    Services/Search/MapSearchScanner.cpp
    Services/Search/ItemCatalogService.cpp
    Services/Search/SearchResultLiveTracker.cpp
    Services/Search/SearchResultProjector.cpp
    # Properties System Rework
    Services/Properties/PositionParser.cpp
    Services/Properties/PropertyUniquenessIndex.cpp
    Services/Properties/PropertyTargetResolver.cpp
    Services/Properties/PropertyCapabilityResolver.cpp
    Services/Properties/PropertyValidator.cpp
    Services/Properties/PropertyPlanner.cpp
    Services/Properties/TileActionService.cpp
    Services/Properties/EntityBrushResolver.cpp
    Services/Properties/ContainerEditSession.cpp
    Services/Properties/PropertyApplier.cpp
    Services/Properties/MapPropertyService.cpp
    Services/Replace/RuleModel.cpp
    Services/Replace/RuleProbabilityMath.cpp
    Services/Replace/ReplaceRuleIdResolver.cpp
    Services/Replace/ReplaceRulesStore.cpp
    Services/Replace/MapItemCollector.cpp
    Services/Replace/ReplacePlanService.cpp
    Services/Replace/ReplacePlanCoordinator.cpp
    Services/Replace/ReplaceSessionState.cpp
    Services/Replace/ReplaceApplyService.cpp
    Services/Replace/ReplacePreviewTileMap.cpp
    Services/Replace/BrushAutoMatcher.cpp
    Services/Replace/BrushSourceRoleResolver.cpp
    Services/Replace/BrushWeightExtractor.cpp
    Services/Replace/SemanticFlagTable.cpp
    Services/Replace/SmartMetaTable.cpp
    Services/Replace/VisualShapeDescriptors.cpp
    Services/Replace/VisualStage2Reranker.cpp
    Services/Replace/VisualFeatureExtractor.cpp
    Services/Replace/VisualSimilarityService.cpp
)

set(UI_SOURCES
    UI/Dialogs/ClientConfiguration/ClientConfigurationDialog.cpp
    UI/Dialogs/ClientConfiguration/ClientListPanel.cpp
    UI/Dialogs/ClientConfiguration/ClientPropertyEditor.cpp
    UI/Dialogs/ClientConfiguration/ClientAssetPathsSection.cpp
    UI/Dialogs/BulkSpawnValueDialog.cpp
    UI/Dialogs/FeedbackModalHost.cpp
    UI/Dialogs/ProgressModal.cpp
    UI/Dialogs/EditHouseDialog.cpp
    UI/Dialogs/EditTownDialog.cpp
    UI/Dialogs/ExportMinimapDialog.cpp
    UI/Dialogs/Import/ImportMapDialog.cpp
    UI/Dialogs/Import/ImportMonstersDialog.cpp
    UI/Dialogs/Properties/MapPropertiesDialog.cpp
    UI/Dialogs/Startup/AvailableClientsPanel.cpp
    UI/Dialogs/Startup/ClientInfoPanel.cpp
    UI/Dialogs/Startup/RecentMapsPanel.cpp
    UI/Dialogs/Startup/SelectedMapPanel.cpp
    UI/Dialogs/Startup/StartupDialog.cpp
    UI/Dialogs/Startup/StartupUiHelpers.cpp
    UI/Dialogs/NewMapDialog.cpp
    UI/Dialogs/MapParityValidatorDialog.cpp
    UI/Dialogs/SetOutfitDialog.cpp
    UI/Dialogs/SpawnValidatorDialog.cpp
    UI/Dialogs/MapCompatibilityPopup.cpp
    UI/Dialogs/Search/FindItemDialog.cpp
    UI/Dialogs/Replace/ReplaceBrushSplitPane.cpp
    UI/Dialogs/Replace/ReplaceGridSelectionState.cpp
    UI/Dialogs/Replace/ReplaceGridSlotVisuals.cpp
    UI/Dialogs/Replace/ReplaceItemGridWidget.cpp
    UI/Dialogs/Replace/ReplaceSimilarityBadges.cpp
    UI/Dialogs/Replace/ReplaceLibraryPanel.cpp
    UI/Dialogs/Replace/RuleTelemetryBadges.cpp
    UI/Dialogs/Replace/RuleChanceEditor.cpp
    UI/Dialogs/Replace/RuleDropTargetHelper.cpp
    UI/Dialogs/Replace/RuleBuilderWidget.cpp
    UI/Dialogs/Replace/SmartSuggestionsPanel.cpp
    UI/Dialogs/Replace/OklabTuningDialog.cpp
    UI/Dialogs/Replace/SavedRulesPanel.cpp
    UI/Dialogs/Replace/ReplaceDialog.cpp
    UI/Dialogs/Replace/RuleNameDialog.cpp
    UI/Map/MapContextMenu.cpp
    UI/Map/MapContextBrushMenuSection.cpp
    UI/Map/MapPanel.cpp
    UI/Map/MapPanelInput.cpp
    UI/Map/MapPanelOverlayBuilder.cpp
    UI/Map/MapToolShortcutHandler.cpp
    UI/Map/Tools/CanvasToolRouter.cpp
    UI/Map/Tools/CanvasCursorPresenter.cpp
    UI/Map/MapSelectionGestureHandler.cpp
    UI/Map/MapViewCamera.cpp
    UI/Panels/NewMapPanel.cpp
    UI/Panels/MapPropertiesPanel.cpp
    UI/Panels/BrushSettingsPanel.cpp
    UI/Panels/BrushSettings/BrushMainToolsSectionView.cpp
    UI/Panels/BrushSettings/BrushSizeSectionView.cpp
    UI/Panels/BrushSettings/BrushOtherSectionView.cpp
    UI/Panels/BrushSettings/BrushExperimentalSectionView.cpp
    UI/Panels/Zones/ZonePanelRegistry.cpp
    UI/Panels/Zones/CanaryZonePanelView.cpp
    UI/Panels/Zones/TfsZonePanelView.cpp
    UI/Panels/SearchResultsPanel.cpp
    UI/Utils/IconTextureCache.cpp
    UI/Utils/MenuIconWidgets.cpp
    UI/Helpers/BrushToolOptionsModel.cpp
    UI/Helpers/BrushTooltipModel.cpp
    UI/Helpers/BrushTooltipGrids.cpp
    UI/Helpers/BrushTooltipCollector.cpp
    UI/Helpers/BrushTooltipLayout.cpp
    UI/Helpers/AllBrushesModel.cpp
    UI/Helpers/AllItemsModel.cpp
    UI/Helpers/AllItemsCatalogCache.cpp
    UI/Helpers/PaletteGridModel.cpp
    UI/Helpers/PaletteGridFilterRunner.cpp
    UI/Core/SlotChrome.cpp
    UI/Core/ThemeDark.cpp
    UI/Core/ThemeDocument.cpp
    UI/Core/ThemeLight.cpp
    UI/PreferencesDialog.cpp
    UI/Preferences/PreferencesAppearanceSection.cpp
    UI/Preferences/PreferencesBrushSection.cpp
    UI/Preferences/PreferencesEditorTab.cpp
    UI/Preferences/PreferencesHotkeysTab.cpp
    UI/Preferences/PreferencesSecondaryClientTab.cpp
    UI/Preferences/PreferencesSelectionSection.cpp
    UI/Ribbon/Panels/BrushesPanel.cpp
    UI/Ribbon/Panels/EditPanel.cpp
    UI/Ribbon/Panels/FilePanel.cpp
    UI/Ribbon/Panels/PalettesPanel.cpp
    UI/Ribbon/Panels/SelectionPanel.cpp
    UI/Ribbon/Panels/ThemePanel.cpp
    UI/Ribbon/Panels/ViewPanel.cpp
    UI/Ribbon/RibbonController.cpp
    # Properties System Rework
    UI/Dialogs/Properties/EntityPropertiesWindow.cpp
    UI/Dialogs/Properties/BrowseFieldDialog.cpp
    UI/Widgets/Properties/PropertyHeaderWidget.cpp
    UI/Widgets/Properties/TeleportPreviewWidget.cpp
    UI/Widgets/Properties/PropertyFormWidgets.cpp
    UI/Widgets/Properties/ContainerGridWidget.cpp
    UI/Widgets/Properties/CompactItemSummarySections.cpp
    UI/Widgets/Properties/ItemPropertySections.cpp
    UI/Widgets/Properties/CreatureSpawnSections.cpp
    UI/Widgets/Properties/SpawnCreaturesPanel.cpp
    UI/Widgets/Properties/TileStackVisuals.cpp
    UI/Widgets/Properties/TileStackContextMenu.cpp
    UI/Widgets/Properties/TileEntitiesSection.cpp
    UI/Widgets/Properties/TileStackView.cpp
    UI/Widgets/Outfit/OutfitPaletteRenderer.cpp
    UI/Widgets/Outfit/OutfitCatalogBrowser.cpp
    UI/Widgets/Outfit/OutfitPickerWidget.cpp
    UI/Widgets/MapFormatOptionsWidget.cpp
    UI/Widgets/PickModeBanner.cpp
    UI/Widgets/HighlightPreferencesSection.cpp
    UI/Widgets/HotkeyEditorModal.cpp
    UI/Widgets/PaletteSlotRenderer.cpp
    UI/Widgets/PaletteEntityCard.cpp
    UI/Widgets/EntityListToolbar.cpp
    UI/Widgets/PaletteToolbar.cpp
    UI/Widgets/PaletteTooltipCard.cpp
    UI/Widgets/PaletteTooltipPainter.cpp
    UI/Widgets/TileIndicatorPainter.cpp
    UI/Widgets/TilesetGridWidget.cpp
    UI/Widgets/TilesetGridCellRenderer.cpp
    UI/Widgets/Search/SearchSlotBadges.cpp
    UI/Widgets/Search/SearchResultCardRenderer.cpp
    UI/Widgets/Search/FindItemResultsView.cpp
    UI/Widgets/Search/SearchResultsContextMenus.cpp
    UI/Windows/BrowseTile/BrowseTileFrameChrome.cpp
    UI/Windows/BrowseTile/BrowseTileWindow.cpp
    UI/Windows/BrowseTile/TileEntityInspector.cpp
    UI/Windows/IngameBoxToolbarView.cpp
    UI/Windows/IngameBoxWindow.cpp
    UI/Windows/IngamePreviewHud.cpp
    UI/Windows/MinimapWindow.cpp
    UI/Windows/PaletteWindow.cpp
    UI/Windows/PaletteWindowRenderer.cpp
    UI/Windows/PaletteWindowManager.cpp
    UI/Windows/Palettes/AllItemsPaletteView.cpp
    UI/Windows/Palettes/AllBrushesPaletteView.cpp
    UI/Windows/Palettes/ZonePaletteView.cpp
    UI/Windows/Palettes/HousePaletteView.cpp
    UI/Windows/Palettes/WaypointPaletteView.cpp
    UI/Windows/Palettes/TownPaletteView.cpp
    UI/Windows/Palettes/HardcodedPaletteFactory.cpp
    UI/Utils/BrushIndicatorResolver.cpp
    UI/Utils/BrushPreviewResolver.cpp
    UI/Utils/PreviewUtils.cpp
    UI/Utils/UIUtils.cpp
)

set(PLATFORM_SOURCES
    Platform/SdlFileDialogService.cpp
    Platform/SdlPlatformPaths.cpp
    Platform/SdlSystemLauncher.cpp
    Platform/SdlWindow.cpp
    Platform/ImGuiBackend.cpp
)

set(APPLICATION_SOURCES
    Application/AppStateManager.cpp
    Application/CallbackMediator.cpp
    Application/ClientDataWorkerLoader.cpp
    Application/ClientVersionManager.cpp
    Application/DialogCallbackWiring.cpp
    Application/EditorSession.cpp
    Application/MapCallbackWiring.cpp
    Application/MapClientDataSynchronizer.cpp
    Application/MapLoadingService.cpp
    Application/NewMapFactory.cpp
    Application/ZoneSystemSetup.cpp
    Application/MapTabManager.cpp
    Application/MapOperationHandler.cpp
    Application/MapCompatibilityCoordinator.cpp
    Application/MapSaveCoordinator.cpp
    Application/MapConversionHandler.cpp
    Application/PersistenceManager.cpp
    Application/PlatformManager.cpp
    Application/PropertiesWiring.cpp
    Application/ReplaceMediator.cpp
    Application/ReplaceModalCoordinator.cpp
    Application/SearchMediator.cpp
    Application/SessionLifecycleManager.cpp
    Application/SessionWiringService.cpp
    Application/UiCallbackWiring.cpp
    Application/UIFactory.cpp
    Application/Coordination/CanvasModeCoordinator.cpp
    Application/Coordination/CloseFlowCoordinator.cpp
    Application/Coordination/MapBrushFeedbackCoordinator.cpp
    Application/Coordination/OperationCoordinator.cpp
    Application/Frame/RenderOrchestrator.cpp
)

set(CONTROLLER_SOURCES
    Controllers/HotkeyController.cpp
    Controllers/MapInputController.cpp
    Controllers/ReplaceController.cpp
    Controllers/SearchController.cpp
    Controllers/StartupController.cpp
    Controllers/WindowController.cpp
    Controllers/WorkspaceController.cpp
)

set(PRESENTATION_SOURCES
    Presentation/MenuBar.cpp
    Presentation/MenuBarActionRegistrar.cpp
    Presentation/MenuBarIcons.cpp
    Presentation/MainWindow.cpp
    Presentation/StatusBar.cpp
    Presentation/MapContextActionDispatcher.cpp
    Presentation/BackgroundRenderer.cpp
    Presentation/Overlays/OverlayRenderer.cpp
    Presentation/Overlays/SpawnLabelOverlay.cpp
    Presentation/Overlays/CreatureHudOverlay.cpp
    Presentation/Overlays/OutfitOverlay.cpp
    Presentation/Overlays/TooltipOverlay.cpp
    Presentation/Overlays/PreviewOverlay.cpp
    Presentation/Overlays/PreviewTileMaskRenderer.cpp
    Presentation/Overlays/PreviewOverlayAtlasRenderer.cpp
    Presentation/Overlays/PreviewOverlaySilhouetteRenderer.cpp
    Presentation/Overlays/PreviewOverlayTileRenderer.cpp
    Presentation/Overlays/PreviewRenderTraversal.cpp
    Presentation/Overlays/GridSpanEdgeUtils.cpp
    Presentation/Overlays/HighlightStyleResolver.cpp
    Presentation/Overlays/OuterAreaPerimeterRenderer.cpp
    Presentation/Overlays/CommittedSelectionOverlay.cpp
    Presentation/Overlays/DoorIndicatorOverlay.cpp
    Presentation/Overlays/GridOverlay.cpp
    Presentation/Overlays/HouseOverlay.cpp
    Presentation/Overlays/SelectionOverlay.cpp
    Presentation/Overlays/SelectionGestureOverlay.cpp
    Presentation/Overlays/MagicWandBucketOverlay.cpp
    Presentation/Overlays/SilhouetteImGuiBridge.cpp
    Presentation/Overlays/StatusOverlay.cpp
    Presentation/Overlays/TileFlagOverlay.cpp
    Presentation/Overlays/ZoneOverlay.cpp
    Presentation/Overlays/MissingGroundOverlay.cpp
    Presentation/Overlays/SearchTargetPulseOverlay.cpp
    Presentation/Overlays/TeleportPickOverlay.cpp
    Presentation/Overlays/OverlayManager.cpp
    Presentation/Dialogs/ImportMapController.cpp
    Presentation/Dialogs/ImportMonstersController.cpp
    Presentation/Dialogs/ExportMinimapController.cpp
    Presentation/Dialogs/CleanupController.cpp
    Presentation/Dialogs/SearchClearConfirmController.cpp
    Presentation/Dialogs/BulkSpawnDialogController.cpp
    Presentation/Dialogs/ClientConfigurationController.cpp
    Presentation/Dialogs/StartupDashboardService.cpp
    # Properties System Rework
    Presentation/Dialogs/ValidationWarningQueue.cpp
    Presentation/Dialogs/TeleportPickCoordinator.cpp
    Presentation/Dialogs/ContainerPickCoordinator.cpp
    Presentation/Dialogs/ContainerSessionActions.cpp
    Presentation/Dialogs/EntityPropertyEditModel.cpp
    Presentation/Dialogs/EntityPropertiesController.cpp
    Presentation/Dialogs/TileStackActionDispatcher.cpp
    Presentation/Dialogs/BrowseTileController.cpp
    Presentation/Dialogs/BrowseFieldController.cpp
    Presentation/Dialogs/MapPropertiesController.cpp
    Presentation/Dialogs/MapParityValidatorController.cpp
)

set(BRUSHES_SOURCES
    Brushes/BrushSystem.cpp
    Brushes/BrushRegistry.cpp
    Brushes/BorderMetadataStore.cpp
    Brushes/BrushController.cpp
    Brushes/BrushBucketController.cpp
    Brushes/BrushSelectionState.cpp
    Brushes/BrushStrokeSession.cpp
    Brushes/StrokeFootprintRasterizer.cpp
    Brushes/AutoborderFootprintOps.cpp
    Brushes/BrushTileExecutor.cpp
    Brushes/BrushTileResolver.cpp
    Brushes/BuiltinBrushSet.cpp
    Brushes/DoodadVariationController.cpp
    Brushes/GeometricDragStroke.cpp
    Brushes/OrganicBorderStroke.cpp
    Brushes/TileActionOps.cpp
    Brushes/TileBrushCandidateCollector.cpp
    Brushes/TileBrushMatchers.cpp
    Brushes/WallPushPullStroke.cpp
    Brushes/BrushDragShapes.cpp
    Brushes/BrushFloorBelowOps.cpp
    Brushes/WallHollowStroke.cpp
    Brushes/Behaviors/WeightedSelection.cpp
    Brushes/Helpers/AlignedBrushHelpers.cpp
    Brushes/Helpers/BrushCatalogHelpers.cpp
    Brushes/Types/RawBrush.cpp
    Brushes/Types/BrushUtils.cpp
    Brushes/Types/GroundBrush.cpp
    Brushes/Types/GroundRuleStore.cpp
    Brushes/Types/GroundBorderUpdater.cpp
    Brushes/Types/GroundBorderEnhancements.cpp
    Brushes/Types/GroundSpecificCaseMatcher.cpp
    Brushes/Types/DoodadBrush.cpp
    Brushes/Types/DoodadTileApplier.cpp
    Brushes/Types/DoodadPlacementPlanner.cpp
    Brushes/Types/DoodadRedoBorderPlanner.cpp
    Brushes/Types/WallBrush.cpp
    Brushes/Types/WallConnectivityRebuilder.cpp
    Brushes/Types/WallDoorHandler.cpp
    Brushes/Types/WallDecorationBrush.cpp
    Brushes/Types/TableBrush.cpp
    Brushes/Types/CarpetBrush.cpp
    Brushes/Types/BorderBrush.cpp
    Brushes/Types/DoorBrush.cpp
    Brushes/Types/CreatureBrush.cpp
    Brushes/Types/SpawnBrush.cpp
    Brushes/Types/FlagBrush.cpp
    Brushes/Types/EraserBrush.cpp
    Brushes/Types/HouseBrush.cpp
    Brushes/Types/HouseExitBrush.cpp
    Brushes/Types/OptionalBorderBrush.cpp
    Brushes/Types/WaypointBrush.cpp
    Brushes/Types/TownTempleBrush.cpp
    Brushes/Types/ZoneBrush.cpp
    # Phase 0: Enumerations
    Brushes/Enums/BrushEnums.cpp
    # Phase 0: Data Structures
    Brushes/Data/BorderBlock.cpp
    Brushes/Data/WallNode.cpp
    Brushes/Data/DoodadAlternative.cpp
    # Brush / Material / Palette / Tileset XML Loaders & Writers
    Brushes/Xml/BrushXmlReader.cpp
    Brushes/Xml/DoodadXmlHelper.cpp
    Brushes/Xml/MaterialsXmlReader.cpp
    Brushes/Xml/PaletteXmlReader.cpp
    Brushes/Xml/TilesetXmlReader.cpp
    Brushes/Xml/TilesetXmlWriter.cpp
)

set(ENGINE_SOURCES
    ${CORE_FOUNDATION_SOURCES}
    ${DOMAIN_SOURCES}
    ${IO_SOURCES}
    ${SERVICES_SOURCES}
    ${BRUSHES_SOURCES}
    ${RENDERING_SOURCES}
)

set(CORE_SOURCES
    ${PLATFORM_SOURCES}
    ${APPLICATION_SOURCES}
    ${CONTROLLER_SOURCES}
    ${PRESENTATION_SOURCES}
    ${UI_SOURCES}
    Application.cpp
    ${IMGUI_SOURCES}
)

function(apply_tme_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /utf-8 /W3 /we4715)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
            target_compile_options(${target_name} PRIVATE
                /external:anglebrackets /external:W0
                /we4172 /we4130 /we4700
                /w34238 /w34239 /w34840
            )
            if(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT STREQUAL "Embedded")
                # /Z7 embeds debug info in .obj files; no shared PDB lock (/FS) needed.
            elseif(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT MATCHES "^(ProgramDatabase|EditAndContinue)$")
                target_compile_options(${target_name} PRIVATE /FS)
            else()
                target_compile_options(${target_name} PRIVATE "$<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:/FS>")
            endif()
        elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
            target_compile_options(${target_name} PRIVATE -Wno-unused-command-line-argument)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(${target_name} PRIVATE
            -Wall -Wextra -Werror=return-type -Werror=string-compare
            -Wvla -Wpessimizing-move -Wredundant-move
        )
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_compile_options(${target_name} PRIVATE
                -Werror=return-local-addr -Werror=init-list-lifetime
            )
            if(CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 13.0)
                target_compile_options(${target_name} PRIVATE -Wdangling-reference -Wself-move)
            endif()
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
            target_compile_options(${target_name} PRIVATE
                -Werror=return-stack-address -Wdangling -Wdangling-gsl -Wself-move
            )
        endif()
    endif()

    if(TME_ENABLE_ASAN)
        if(MSVC)
            target_compile_options(${target_name} PRIVATE /fsanitize=address)
            # Match uninstrumented vcpkg C++ libraries to avoid LNK2038 mismatch errors
            # (trades intra-container std::string/std::vector annotation checks for vcpkg reuse).
            target_compile_definitions(${target_name} PRIVATE
                _DISABLE_STRING_ANNOTATION=1
                _DISABLE_VECTOR_ANNOTATION=1
            )
            target_link_options(${target_name} PRIVATE /INCREMENTAL:NO /DEBUG)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(${target_name} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
            target_link_options(${target_name} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endfunction()

# Pure engine static library (ImGui-free: Domain, IO, Services, Brushes, Rendering)
add_library(TibiaMapEditorEngine STATIC ${ENGINE_SOURCES})
set_target_properties(TibiaMapEditorEngine PROPERTIES
    UNITY_BUILD ${TME_UNITY_BUILD}
    FOLDER "Engine"
)
apply_tme_warnings(TibiaMapEditorEngine)

target_include_directories(TibiaMapEditorEngine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_include_directories(TibiaMapEditorEngine SYSTEM PUBLIC
    ${Stb_INCLUDE_DIR}
)

target_link_libraries(TibiaMapEditorEngine PUBLIC
    SDL3::SDL3
    glm::glm
    spdlog::spdlog
    nlohmann_json::nlohmann_json
    tomlplusplus::tomlplusplus
    pugixml::pugixml
    lz4::lz4
    Boost::boost
    fmt::fmt
    ZLIB::ZLIB
    LibLZMA::LibLZMA
    magic_enum::magic_enum
)

if(WIN32)
    target_compile_definitions(TibiaMapEditorEngine PUBLIC
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
endif()

# Shared UI/Application static library (Platform, Application, Controllers, Presentation, UI, ImGui)
add_library(TibiaMapEditorCore STATIC ${CORE_SOURCES})
set_target_properties(TibiaMapEditorCore PROPERTIES
    UNITY_BUILD ${TME_UNITY_BUILD}
    FOLDER "Engine"
)
apply_tme_warnings(TibiaMapEditorCore)

# Keep third-party ImGui translation units warning-free
if(MSVC)
    set_property(SOURCE ${IMGUI_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "/W0")
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    set_property(SOURCE ${IMGUI_SOURCES} APPEND PROPERTY COMPILE_OPTIONS "-w")
endif()

target_include_directories(TibiaMapEditorCore SYSTEM PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${CMAKE_CURRENT_SOURCE_DIR}/ext/fontawesome6
)

target_compile_definitions(TibiaMapEditorCore PUBLIC
    IMGUI_ENABLE_FREETYPE
)

target_link_libraries(TibiaMapEditorCore PUBLIC
    TibiaMapEditorEngine
    SDL3::SDL3
    Freetype::Freetype
)

# Main executable
add_executable(${PROJECT_NAME} main.cpp)
if(WIN32 AND MSVC)
    target_sources(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/TibiaMapEditor.manifest")
endif()
apply_tme_warnings(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PRIVATE TibiaMapEditorCore)
set_target_properties(${PROJECT_NAME} PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>")
set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT ${PROJECT_NAME})

# Place unit tests and benchmarks in a dedicated tests/ subdirectory next to the
# main executable so the build output root stays clean and TibiaMapEditor is easy to find.
get_property(_tme_is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_tme_is_multi_config)
    set(TME_TEST_RUNTIME_OUTPUT_DIR "${CMAKE_BINARY_DIR}/$<CONFIG>/tests")
else()
    set(TME_TEST_RUNTIME_OUTPUT_DIR "${CMAKE_BINARY_DIR}/tests")
endif()
unset(_tme_is_multi_config)

# Tests (registered with CTest)
if(TME_BUILD_TESTS)
enable_testing()

set(_tme_test_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${_tme_test_gen_dir}")

if(TME_BUILD_GPU_TESTS)
    add_library(TmeGpuTestContext OBJECT Tests/GpuTestContext.cpp)
    set_target_properties(TmeGpuTestContext PROPERTIES FOLDER "Tests")
    apply_tme_warnings(TmeGpuTestContext)
    target_link_libraries(TmeGpuTestContext PRIVATE TibiaMapEditorEngine)
    if(TME_EXCLUDE_TESTS_FROM_ALL)
        set_target_properties(TmeGpuTestContext PROPERTIES EXCLUDE_FROM_ALL TRUE EXCLUDE_FROM_DEFAULT_BUILD TRUE)
    endif()
endif()

define_property(GLOBAL PROPERTY TME_TEST_SOURCE_DIR_MACROS BRIEF_DOCS "Test source dir macros" FULL_DOCS "Deduplicated SOURCE_DIR_MACRO names")
define_property(GLOBAL PROPERTY TME_STANDALONE_TEST_TARGETS BRIEF_DOCS "Standalone test targets" FULL_DOCS "Standalone test targets for PCH REUSE_FROM")
foreach(_runner IN ITEMS TmeEngineTestsRunner TmeEngineGpuTestsRunner TmeCoreTestsRunner TmeCoreGpuTestsRunner)
    define_property(GLOBAL PROPERTY "TME_RUNNER_NAMES_${_runner}" BRIEF_DOCS "Runner test names" FULL_DOCS "Test names in ${_runner}")
    define_property(GLOBAL PROPERTY "TME_RUNNER_SOURCES_${_runner}" BRIEF_DOCS "Runner test sources" FULL_DOCS "Test sources in ${_runner}")
endforeach()

function(add_tme_test target_name source_file)
    cmake_parse_arguments(ARG "ENGINE_ONLY" "SOURCE_DIR_MACRO;SKIP_RETURN_CODE" "LABELS" ${ARGN})
    if(ARG_SOURCE_DIR_MACRO)
        get_property(_existing_macros GLOBAL PROPERTY TME_TEST_SOURCE_DIR_MACROS)
        if(NOT ARG_SOURCE_DIR_MACRO IN_LIST _existing_macros)
            set_property(GLOBAL APPEND PROPERTY TME_TEST_SOURCE_DIR_MACROS "${ARG_SOURCE_DIR_MACRO}")
        endif()
    endif()

    set(_is_gpu FALSE)
    if("gpu" IN_LIST ARG_LABELS)
        set(_is_gpu TRUE)
    endif()
    if(_is_gpu AND NOT TME_BUILD_GPU_TESTS)
        return()
    endif()

    if(TME_CONSOLIDATE_TESTS)
        if(ARG_ENGINE_ONLY AND _is_gpu)
            set(_runner TmeEngineGpuTestsRunner)
        elseif(ARG_ENGINE_ONLY)
            set(_runner TmeEngineTestsRunner)
        elseif(_is_gpu)
            set(_runner TmeCoreGpuTestsRunner)
        else()
            set(_runner TmeCoreTestsRunner)
        endif()
        set_property(GLOBAL APPEND PROPERTY "TME_RUNNER_NAMES_${_runner}" "${target_name}")
        set_property(GLOBAL APPEND PROPERTY "TME_RUNNER_SOURCES_${_runner}" "${source_file}")
        add_test(
            NAME ${target_name}
            COMMAND ${_runner} ${target_name}
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
        add_custom_target(${target_name} DEPENDS ${_runner})
        set_target_properties(${target_name} PROPERTIES FOLDER "Tests")
    else()
        if(TME_EXCLUDE_TESTS_FROM_ALL)
            add_executable(${target_name} EXCLUDE_FROM_ALL ${source_file})
        else()
            add_executable(${target_name} ${source_file})
        endif()
        if(WIN32 AND MSVC)
            target_sources(${target_name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/TibiaMapEditor.manifest")
        endif()
        if(_is_gpu)
            target_sources(${target_name} PRIVATE $<TARGET_OBJECTS:TmeGpuTestContext>)
        endif()
        apply_tme_warnings(${target_name})
        target_include_directories(${target_name} PRIVATE "${_tme_test_gen_dir}")
        target_compile_definitions(${target_name} PRIVATE TME_STANDALONE_TEST_EXE)
        if(ARG_ENGINE_ONLY)
            target_link_libraries(${target_name} PRIVATE TibiaMapEditorEngine)
            set(_pch_lib TibiaMapEditorEngine)
        else()
            target_link_libraries(${target_name} PRIVATE TibiaMapEditorCore)
            set(_pch_lib TibiaMapEditorCore)
        endif()
        set_property(GLOBAL APPEND PROPERTY TME_STANDALONE_TEST_TARGETS "${target_name}:${_pch_lib}")
        set_target_properties(${target_name} PROPERTIES
            FOLDER "Tests"
            RUNTIME_OUTPUT_DIRECTORY "${TME_TEST_RUNTIME_OUTPUT_DIR}"
            VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
        if(TME_EXCLUDE_TESTS_FROM_ALL)
            set_target_properties(${target_name} PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD TRUE)
        endif()
        add_test(
            NAME ${target_name}
            COMMAND ${target_name}
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
    endif()

    if(ARG_LABELS)
        set_tests_properties(${target_name} PROPERTIES LABELS "${ARG_LABELS}")
    endif()
    if(DEFINED ARG_SKIP_RETURN_CODE)
        set_tests_properties(${target_name} PROPERTIES SKIP_RETURN_CODE ${ARG_SKIP_RETURN_CODE})
    endif()
    set(_tme_test_env "TME_TEST_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}")
    if(TME_ENABLE_ASAN AND TME_ASAN_SYMBOLIZER)
        list(APPEND _tme_test_env "ASAN_SYMBOLIZER_PATH=${TME_ASAN_SYMBOLIZER}")
    endif()
    set_tests_properties(${target_name} PROPERTIES ENVIRONMENT "${_tme_test_env}")
endfunction()

add_tme_test(BrushSmoke Tests/BrushSmoke.cpp SOURCE_DIR_MACRO BRUSH_SMOKE_SOURCE_DIR LABELS brush)
add_tme_test(BrushCoreTests Tests/BrushCoreTests.cpp SOURCE_DIR_MACRO BRUSH_CORE_TESTS_SOURCE_DIR LABELS brush)
add_tme_test(KeyCodeAndHotkeyTomlTests Tests/KeyCodeAndHotkeyTomlTests.cpp SOURCE_DIR_MACRO KEYCODE_HOTKEY_TESTS_SOURCE_DIR LABELS core io services ui)
add_tme_test(FileDialogServiceTests Tests/FileDialogServiceTests.cpp LABELS core platform)
add_tme_test(PathUtf8AndSpecialCharsTests Tests/PathUtf8AndSpecialCharsTests.cpp LABELS core io services platform ui)
add_tme_test(FeedbackServiceTests Tests/FeedbackServiceTests.cpp LABELS core services ui)
add_tme_test(MapLoadErrorPropagationTests Tests/MapLoadErrorPropagationTests.cpp LABELS core services ui)
add_tme_test(MapLoadingServiceAsyncTests Tests/MapLoadingServiceAsyncTests.cpp LABELS core io services ui)
add_tme_test(CloseFlowCoordinatorTests Tests/CloseFlowCoordinatorTests.cpp LABELS core services ui)
add_tme_test(SafetyGuardsTests Tests/SafetyGuardsTests.cpp LABELS core io services ui)
add_tme_test(ImportMapTests Tests/ImportMapTests.cpp LABELS core io services ui)
add_tme_test(OperationCoordinatorTests Tests/OperationCoordinatorTests.cpp LABELS core services ui)
add_tme_test(TimeSlicedTasksTests Tests/TimeSlicedTasksTests.cpp LABELS core services ui)
add_tme_test(HistorySavePointTests Tests/HistorySavePointTests.cpp LABELS core services)
add_tme_test(OtbmWriterCancelTests Tests/OtbmWriterCancelTests.cpp ENGINE_ONLY LABELS core io services)
add_tme_test(MinimapExportTests Tests/MinimapExportTests.cpp ENGINE_ONLY LABELS core io services)
add_tme_test(ModalLayoutAndTooltipTests Tests/ModalLayoutAndTooltipTests.cpp LABELS core services ui)
add_tme_test(RealAppWiringE2ETests Tests/RealAppWiringE2ETests.cpp LABELS core services ui)
add_tme_test(HidpiFramebufferSizingTests Tests/HidpiFramebufferSizingTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(SdlGpuValidationAndLifecycleTests Tests/SdlGpuValidationAndLifecycleTests.cpp LABELS rendering gpu)
add_tme_test(ImGuiNearestSamplerTests Tests/ImGuiNearestSamplerTests.cpp LABELS rendering ui gpu)
add_tme_test(XmlLoadersFoundationTests Tests/XmlLoadersFoundationTests.cpp LABELS core io)
add_tme_test(BrushSettingsTests Tests/BrushSettingsTests.cpp SOURCE_DIR_MACRO BRUSH_SETTINGS_TESTS_SOURCE_DIR LABELS brush gpu)
add_tme_test(AutoborderSmoke Tests/AutoborderSmoke.cpp SOURCE_DIR_MACRO AUTOBORDER_SMOKE_SOURCE_DIR LABELS autoborder)
add_tme_test(DoodadPreviewSmoke Tests/DoodadPreviewSmoke.cpp SOURCE_DIR_MACRO DOODAD_SMOKE_SOURCE_DIR LABELS doodad)
add_tme_test(DoodadXmlSmoke Tests/DoodadXmlSmoke.cpp ENGINE_ONLY SOURCE_DIR_MACRO DOODAD_SMOKE_SOURCE_DIR LABELS doodad)
add_tme_test(DoodadPlanningSmoke Tests/DoodadPlanningSmoke.cpp ENGINE_ONLY SOURCE_DIR_MACRO DOODAD_SMOKE_SOURCE_DIR LABELS doodad)
add_tme_test(DoodadBorderSmoke Tests/DoodadBorderSmoke.cpp ENGINE_ONLY SOURCE_DIR_MACRO DOODAD_SMOKE_SOURCE_DIR LABELS doodad)
add_tme_test(DoodadContextSmoke Tests/DoodadContextSmoke.cpp SOURCE_DIR_MACRO DOODAD_SMOKE_SOURCE_DIR LABELS doodad)
add_tme_test(DoodadParityTests Tests/DoodadParityTests.cpp SOURCE_DIR_MACRO DOODAD_SMOKE_SOURCE_DIR LABELS doodad)
add_tme_test(CarpetSmoke Tests/CarpetSmoke.cpp SOURCE_DIR_MACRO CARPET_SMOKE_SOURCE_DIR LABELS brush)
add_tme_test(CarpetParityAndOwnershipTests Tests/CarpetParityAndOwnershipTests.cpp SOURCE_DIR_MACRO CARPET_PARITY_SOURCE_DIR LABELS brush)
add_tme_test(CarpetStackAndAltModeTests Tests/CarpetStackAndAltModeTests.cpp LABELS brush)
add_tme_test(CarpetStraightRunTests Tests/CarpetStraightRunTests.cpp ENGINE_ONLY SOURCE_DIR_MACRO CARPET_STRAIGHT_RUN_SOURCE_DIR LABELS brush)
add_tme_test(BorderBrushTests Tests/BorderBrushTests.cpp LABELS core brush autoborder)
add_tme_test(TableSmoke Tests/TableSmoke.cpp SOURCE_DIR_MACRO TABLE_SMOKE_SOURCE_DIR LABELS brush)
add_tme_test(TableParityAndAltReplaceTests Tests/TableParityAndAltReplaceTests.cpp LABELS brush)
add_tme_test(SurfaceBucketAlignedTests Tests/SurfaceBucketAlignedTests.cpp LABELS brush)
add_tme_test(SelectionAlignedUndoTests Tests/SelectionAlignedUndoTests.cpp LABELS core services selection)
add_tme_test(WallBrushSmoke Tests/WallBrushSmoke.cpp SOURCE_DIR_MACRO WALL_SMOKE_SOURCE_DIR LABELS brush)
add_tme_test(WallTriadParityTests Tests/WallTriadParityTests.cpp SOURCE_DIR_MACRO WALL_TRIAD_SOURCE_DIR LABELS brush)
add_tme_test(WallUxFeaturesTests Tests/WallUxFeaturesTests.cpp SOURCE_DIR_MACRO WALL_UX_SOURCE_DIR LABELS brush)
add_tme_test(WallPushPullTests Tests/WallPushPullTests.cpp LABELS brush)
add_tme_test(CanvasToolRouterTests Tests/CanvasToolRouterTests.cpp LABELS brush ui)
add_tme_test(CanvasModeCoordinatorTests Tests/CanvasModeCoordinatorTests.cpp LABELS brush ui)
add_tme_test(BucketGroundFillTests Tests/BucketGroundFillTests.cpp LABELS brush)
add_tme_test(BucketFillParityAndBorderTests Tests/BucketFillParityAndBorderTests.cpp LABELS brush)
add_tme_test(BucketSurfaceAndRoomFillTests Tests/BucketSurfaceAndRoomFillTests.cpp LABELS brush)
add_tme_test(BucketRegionCollectorTests Tests/BucketRegionCollectorTests.cpp LABELS brush selection)
add_tme_test(BucketRegionPreviewTests Tests/BucketRegionPreviewTests.cpp LABELS brush selection)
add_tme_test(ItemDatabaseResolverTest Tests/ItemDatabaseResolverTest.cpp ENGINE_ONLY LABELS items)
add_tme_test(ChunkedMapTests Tests/ChunkedMapTests.cpp ENGINE_ONLY LABELS core)
add_tme_test(ChunkTileMaskTests Tests/ChunkTileMaskTests.cpp ENGINE_ONLY LABELS core)
add_tme_test(ServerFormatRulesTests Tests/ServerFormatRulesTests.cpp ENGINE_ONLY SOURCE_DIR_MACRO SERVER_FORMAT_RULES_SOURCE_DIR LABELS core)
add_tme_test(ServerParityMatrixTests Tests/ServerParityMatrixTests.cpp LABELS core io services ui)
add_tme_test(VisualParityTests Tests/VisualParityTests.cpp LABELS core rendering)
add_tme_test(MapParityValidatorTests Tests/MapParityValidatorTests.cpp ENGINE_ONLY LABELS core services ui)
add_tme_test(MapParityValidatorUiTests Tests/MapParityValidatorUiTests.cpp LABELS core services ui)
add_tme_test(HistoryManagerTests Tests/HistoryManagerTests.cpp ENGINE_ONLY LABELS core)
add_tme_test(OtbmRoundTripTests Tests/OtbmRoundTripTests.cpp ENGINE_ONLY LABELS core io)
add_tme_test(OtbmV5GzipTests Tests/OtbmV5GzipTests.cpp ENGINE_ONLY LABELS core io)
add_tme_test(OtbmTilePlacementTests Tests/OtbmTilePlacementTests.cpp SOURCE_DIR_MACRO OTBM_TILE_PLACEMENT_TESTS_SOURCE_DIR LABELS core io)
add_tme_test(OtbmParityRegressionTests Tests/OtbmParityRegressionTests.cpp LABELS core io services)
add_tme_test(SelectionServiceTests Tests/SelectionServiceTests.cpp LABELS core)
add_tme_test(SpriteAlphaMaskCacheTests Tests/SpriteAlphaMaskCacheTests.cpp ENGINE_ONLY LABELS core rendering)
add_tme_test(PixelPerfectSelectionTests Tests/PixelPerfectSelectionTests.cpp ENGINE_ONLY LABELS core rendering selection)
add_tme_test(SelectionEditRoundTripTests Tests/SelectionEditRoundTripTests.cpp LABELS core services selection)
add_tme_test(BulkSpawnOperationsTests Tests/BulkSpawnOperationsTests.cpp LABELS core services selection ui)
add_tme_test(MagicWandTests Tests/MagicWandTests.cpp LABELS core services selection)
add_tme_test(MagicWandSilhouetteTests Tests/MagicWandSilhouetteTests.cpp ENGINE_ONLY LABELS core services selection)
add_tme_test(FillSilhouetteTests Tests/FillSilhouetteTests.cpp ENGINE_ONLY LABELS core brush selection)
add_tme_test(HighlightPaletteTests Tests/HighlightPaletteTests.cpp LABELS core services ui)
add_tme_test(OuterAreaPerimeterTests Tests/OuterAreaPerimeterTests.cpp LABELS core selection ui)
add_tme_test(SelectionSilhouetteBuilderTests Tests/SelectionSilhouetteBuilderTests.cpp LABELS core services selection)
add_tme_test(PreviewSilhouetteBuilderTests Tests/PreviewSilhouetteBuilderTests.cpp LABELS core brush services)
add_tme_test(WysiwygPreviewTests Tests/WysiwygPreviewTests.cpp LABELS core brush services rendering ui)
add_tme_test(WysiwygPreviewSilhouetteTests Tests/WysiwygPreviewSilhouetteTests.cpp ENGINE_ONLY LABELS core brush services selection)
add_tme_test(SameDiagWallSilhouetteTests Tests/SameDiagWallSilhouetteTests.cpp ENGINE_ONLY LABELS core brush services selection)
add_tme_test(CarpetSilhouetteMorphologyTests Tests/CarpetSilhouetteMorphologyTests.cpp ENGINE_ONLY LABELS core brush services selection)
add_tme_test(ModernErasePreviewTests Tests/ModernErasePreviewTests.cpp LABELS core brush services rendering ui)
add_tme_test(ActiveStrokeDiffTrackerTests Tests/ActiveStrokeDiffTrackerTests.cpp LABELS core brush services)
add_tme_test(ActiveStrokeSilhouetteTests Tests/ActiveStrokeSilhouetteTests.cpp LABELS core brush services selection)
add_tme_test(SilhouetteOverlayGlTests Tests/SilhouetteOverlayGlTests.cpp SOURCE_DIR_MACRO SILHOUETTE_GL_SOURCE_DIR LABELS rendering gpu)
add_tme_test(TileMaskOverlayTests Tests/TileMaskOverlayTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(MultiFloorSelectionTests Tests/MultiFloorSelectionTests.cpp ENGINE_ONLY LABELS core services selection)
add_tme_test(MagicWandVisualSimilarityTests Tests/MagicWandVisualSimilarityTests.cpp ENGINE_ONLY LABELS core services selection)
add_tme_test(DatReaderTests Tests/DatReaderTests.cpp ENGINE_ONLY LABELS core io)
add_tme_test(OtbReaderTests Tests/OtbReaderTests.cpp ENGINE_ONLY LABELS core io)
add_tme_test(ProtobufAssetsTests Tests/ProtobufAssetsTests.cpp ENGINE_ONLY LABELS core io)
add_tme_test(AtlasShelfAllocatorTests Tests/AtlasShelfAllocatorTests.cpp ENGINE_ONLY LABELS core rendering)
add_tme_test(LargeSpriteRenderTests Tests/LargeSpriteRenderTests.cpp ENGINE_ONLY LABELS core rendering gpu)
add_tme_test(LargeSpriteGlTests Tests/LargeSpriteGlTests.cpp ENGINE_ONLY SOURCE_DIR_MACRO LARGE_SPRITE_GL_SOURCE_DIR LABELS rendering gpu)
add_tme_test(ClientAssetDetectorTests Tests/ClientAssetDetectorTests.cpp SOURCE_DIR_MACRO CLIENT_DETECTOR_SOURCE_DIR LABELS core services)
add_tme_test(StartupClientConfigTests Tests/StartupClientConfigTests.cpp SOURCE_DIR_MACRO STARTUP_CONFIG_TESTS_SOURCE_DIR LABELS core ui)
add_tme_test(ClientIoAndStartupTests Tests/ClientIoAndStartupTests.cpp SOURCE_DIR_MACRO CLIENT_IO_STARTUP_TESTS_SOURCE_DIR LABELS core io services ui)
add_tme_test(ClientConfigRemediationTests Tests/ClientConfigRemediationTests.cpp SOURCE_DIR_MACRO REMEDIATION_TESTS_SOURCE_DIR LABELS core io services ui)
add_tme_test(RenderCacheParityTests Tests/RenderCacheParityTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(AnimationParityTests Tests/AnimationParityTests.cpp ENGINE_ONLY LABELS core io rendering)
add_tme_test(UiSpriteFactoryTests Tests/UiSpriteFactoryTests.cpp LABELS core io services rendering)
add_tme_test(AnimationRenderParityTests Tests/AnimationRenderParityTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(RenderCacheEdgeCaseTests Tests/RenderCacheEdgeCaseTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(LargeViewportLightStrokeTests Tests/LargeViewportLightStrokeTests.cpp LABELS rendering gpu)
add_tme_test(MinimapTests Tests/MinimapTests.cpp LABELS core io services rendering)
add_tme_test(MinimapGlTests Tests/MinimapGlTests.cpp SOURCE_DIR_MACRO MINIMAP_GL_SOURCE_DIR LABELS rendering gpu)
add_tme_test(LightingParityTests Tests/LightingParityTests.cpp ENGINE_ONLY LABELS core services rendering)
add_tme_test(GamePreviewSimulationTests Tests/GamePreviewSimulationTests.cpp ENGINE_ONLY LABELS core io services rendering)
add_tme_test(PreviewInteractionsTests Tests/PreviewInteractionsTests.cpp ENGINE_ONLY SOURCE_DIR_MACRO PREVIEW_INTERACTIONS_SOURCE_DIR LABELS core io services)
add_tme_test(IngamePreviewGlTests Tests/IngamePreviewGlTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(WallOcclusionGlTests Tests/WallOcclusionGlTests.cpp ENGINE_ONLY LABELS rendering gpu)
add_tme_test(MenuBarTomlTests Tests/MenuBarTomlTests.cpp SOURCE_DIR_MACRO MENUBAR_TESTS_SOURCE_DIR LABELS core io ui)
add_tme_test(PaletteGridModelTests Tests/PaletteGridModelTests.cpp LABELS core ui)
add_tme_test(SlotStyleTests Tests/SlotStyleTests.cpp LABELS core services ui)
add_tme_test(PaletteTooltipModelTests Tests/PaletteTooltipModelTests.cpp LABELS core ui)
add_tme_test(MapFormatAndZonesTests Tests/MapFormatAndZonesTests.cpp LABELS core io services ui)
add_tme_test(SidecarParityTests Tests/SidecarParityTests.cpp LABELS core io services)
add_tme_test(TileIndicatorTests Tests/TileIndicatorTests.cpp LABELS core services rendering)
add_tme_test(PaletteHardcodedTests Tests/PaletteHardcodedTests.cpp LABELS core ui)
add_tme_test(EntityPalettesAndBrushesTests Tests/EntityPalettesAndBrushesTests.cpp LABELS core brush ui)
add_tme_test(CreatureSpawnFlagTests Tests/CreatureSpawnFlagTests.cpp LABELS core brush io ui)
add_tme_test(NpcSpawnAndSplitParityTests Tests/NpcSpawnAndSplitParityTests.cpp LABELS core brush io services rendering ui)
add_tme_test(ServerParityWavesRegressionTests Tests/ServerParityWavesRegressionTests.cpp ENGINE_ONLY LABELS core brush io services)
add_tme_test(DataPacksXmlTests Tests/DataPacksXmlTests.cpp SOURCE_DIR_MACRO DATA_PACKS_TESTS_SOURCE_DIR LABELS core io)
add_tme_test(BrushStrokePolishTests Tests/BrushStrokePolishTests.cpp SOURCE_DIR_MACRO BRUSH_STROKE_POLISH_TESTS_SOURCE_DIR LABELS core brush services ui)
add_tme_test(TileIndicatorGpuParityTests Tests/TileIndicatorGpuParityTests.cpp ENGINE_ONLY SOURCE_DIR_MACRO TILE_INDICATOR_GPU_SOURCE_DIR LABELS rendering gpu)
add_tme_test(SpawnFloorOcclusionGlTests Tests/SpawnFloorOcclusionGlTests.cpp SOURCE_DIR_MACRO SPAWN_FLOOR_GL_SOURCE_DIR LABELS rendering gpu)
add_tme_test(TechnicalEraserNavTests Tests/TechnicalEraserNavTests.cpp LABELS core brush io services)
add_tme_test(TechnicalHouseParityTests Tests/TechnicalHouseParityTests.cpp LABELS core brush io services)
add_tme_test(TechnicalZoneSpawnTests Tests/TechnicalZoneSpawnTests.cpp LABELS core brush io services ui)
add_tme_test(GroundAutoborderFixesTests Tests/GroundAutoborderFixesTests.cpp LABELS core brush io services)
add_tme_test(AutoborderExperimentalTests Tests/AutoborderExperimentalTests.cpp LABELS core brush autoborder services)
add_tme_test(DualGridBorderArtTests Tests/DualGridBorderArtTests.cpp LABELS core brush autoborder services)
add_tme_test(DualGridExtendedTests Tests/DualGridExtendedTests.cpp LABELS core brush autoborder services)
add_tme_test(ImportMonstersTests Tests/ImportMonstersTests.cpp LABELS core io ui)
add_tme_test(CanaryNpcParityTests Tests/CanaryNpcParityTests.cpp SOURCE_DIR_MACRO CANARY_NPC_PARITY_SOURCE_DIR LABELS core io services ui)
add_tme_test(BrushTraitsAndTileActionsTests Tests/BrushTraitsAndTileActionsTests.cpp LABELS core brush services)
add_tme_test(SidecarAndInfraRegressionTests Tests/SidecarAndInfraRegressionTests.cpp LABELS core brush io services rendering)
add_tme_test(SearchServiceTests Tests/SearchServiceTests.cpp LABELS core services search)
add_tme_test(SearchEnhancementsTests Tests/SearchEnhancementsTests.cpp LABELS core services search)
add_tme_test(SearchInteractionTests Tests/SearchInteractionTests.cpp LABELS core services search)
add_tme_test(ReplaceRulesTomlTests Tests/ReplaceRulesTomlTests.cpp ENGINE_ONLY LABELS core io replace)
add_tme_test(ReplaceRuleModelTests Tests/ReplaceRuleModelTests.cpp ENGINE_ONLY LABELS core services replace)
add_tme_test(ReplaceEngineTests Tests/ReplaceEngineTests.cpp LABELS core services replace)
add_tme_test(BrushAutoMatcherTests Tests/BrushAutoMatcherTests.cpp ENGINE_ONLY LABELS brush services replace)
add_tme_test(VisualSimilarityTests Tests/VisualSimilarityTests.cpp ENGINE_ONLY LABELS services replace)
add_tme_test(ReplaceControllerTests Tests/ReplaceControllerTests.cpp LABELS services replace)
add_tme_test(CreatureHudLayoutTests Tests/CreatureHudLayoutTests.cpp LABELS core ui)

# Properties System Rework
add_tme_test(PropertiesDomainIoTests Tests/PropertiesDomainIoTests.cpp ENGINE_ONLY LABELS core io items)
add_tme_test(PropertiesServiceTests Tests/PropertiesServiceTests.cpp ENGINE_ONLY LABELS core services)
add_tme_test(PropertyValidationTests Tests/PropertyValidationTests.cpp ENGINE_ONLY LABELS core services)
add_tme_test(ContainerSessionTests Tests/ContainerSessionTests.cpp LABELS core services)
add_tme_test(TileActionServiceTests Tests/TileActionServiceTests.cpp ENGINE_ONLY LABELS core services)
add_tme_test(EntityBrushResolverTests Tests/EntityBrushResolverTests.cpp ENGINE_ONLY LABELS core brush services)
add_tme_test(PropertyCoordinatorsUiTests Tests/PropertyCoordinatorsUiTests.cpp LABELS core services ui)
add_tme_test(EntityPropertiesUiTests Tests/EntityPropertiesUiTests.cpp LABELS core services ui)
add_tme_test(ContainerPropertiesUiTests Tests/ContainerPropertiesUiTests.cpp LABELS core services ui)
add_tme_test(BrowseTileUiTests Tests/BrowseTileUiTests.cpp LABELS core services ui)
add_tme_test(BrowseTileInspectorUiTests Tests/BrowseTileInspectorUiTests.cpp LABELS core services ui)
add_tme_test(BrowseFieldUiTests Tests/BrowseFieldUiTests.cpp LABELS core services ui)
add_tme_test(PropertiesWidgetsUiTests Tests/PropertiesWidgetsUiTests.cpp LABELS core services ui)
add_tme_test(FormatWidgetsUiTests Tests/FormatWidgetsUiTests.cpp SOURCE_DIR_MACRO FORMAT_WIDGETS_UI_TESTS_SOURCE_DIR LABELS core services ui)
add_tme_test(MapPropertiesAndContextUiTests Tests/MapPropertiesAndContextUiTests.cpp LABELS core services ui)
add_tme_test(PropertyFuzzTests Tests/PropertyFuzzTests.cpp ENGINE_ONLY LABELS core services io)

# Opt-in local copyrighted client/map dataset checks (set TME_TESTY_DIR; exits 77 -> CTest Skipped when unset)
add_tme_test(LocalAssetsTests Tests/LocalAssetsTests.cpp LABELS local_assets SKIP_RETURN_CODE 77)
add_tme_test(LocalAssetsGpuTests Tests/LocalAssetsGpuTests.cpp LABELS rendering gpu local_assets SKIP_RETURN_CODE 77)

get_property(_tme_macros GLOBAL PROPERTY TME_TEST_SOURCE_DIR_MACROS)
set(_tme_macro_header "#pragma once\n\n")
foreach(_macro IN LISTS _tme_macros)
    string(APPEND _tme_macro_header "#ifndef ${_macro}\n#define ${_macro} ::MapEditor::TestEntry::resolveTestSourceDir()\n#endif\n")
endforeach()
file(CONFIGURE OUTPUT "${_tme_test_gen_dir}/TmeTestSourceDirs.h" CONTENT "${_tme_macro_header}" @ONLY)
unset(_tme_macros)
unset(_tme_macro_header)

if(TME_CONSOLIDATE_TESTS)
    foreach(_runner IN ITEMS TmeEngineTestsRunner TmeEngineGpuTestsRunner TmeCoreTestsRunner TmeCoreGpuTestsRunner)
        get_property(_names GLOBAL PROPERTY "TME_RUNNER_NAMES_${_runner}")
        get_property(_sources GLOBAL PROPERTY "TME_RUNNER_SOURCES_${_runner}")
        if(NOT _names)
            continue()
        endif()

        set(_runner_main "${_tme_test_gen_dir}/${_runner}Main.cpp")
        set(_main_code "#include <iostream>\n#include <string_view>\n\n")
        foreach(_name IN LISTS _names)
            string(APPEND _main_code "int tme_test_${_name}_main();\n")
        endforeach()
        string(APPEND _main_code "\nint main(int argc, char** argv) {\n")
        string(APPEND _main_code "    if (argc < 2) {\n")
        string(APPEND _main_code "        std::cerr << \"Usage: \" << (argc > 0 ? argv[0] : \"${_runner}\") << \" <test_name>\\n\";\n")
        string(APPEND _main_code "        return 2;\n")
        string(APPEND _main_code "    }\n")
        string(APPEND _main_code "    const std::string_view test_name(argv[1]);\n")
        foreach(_name IN LISTS _names)
            string(APPEND _main_code "    if (test_name == \"${_name}\") return tme_test_${_name}_main();\n")
        endforeach()
        string(APPEND _main_code "    std::cerr << \"Unknown test: \" << test_name << \"\\n\";\n")
        string(APPEND _main_code "    return 2;\n")
        string(APPEND _main_code "}\n")
        file(CONFIGURE OUTPUT "${_runner_main}" CONTENT "${_main_code}" @ONLY)
        set_source_files_properties("${_runner_main}" PROPERTIES
            SKIP_PRECOMPILE_HEADERS ON
            SKIP_UNITY_BUILD_INCLUSION ON
        )

        if(TME_EXCLUDE_TESTS_FROM_ALL)
            add_executable(${_runner} EXCLUDE_FROM_ALL "${_runner_main}" ${_sources})
        else()
            add_executable(${_runner} "${_runner_main}" ${_sources})
        endif()
        if(WIN32 AND MSVC)
            target_sources(${_runner} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/TibiaMapEditor.manifest")
        endif()
        if(_runner MATCHES "Gpu")
            target_sources(${_runner} PRIVATE $<TARGET_OBJECTS:TmeGpuTestContext>)
        endif()
        apply_tme_warnings(${_runner})
        target_include_directories(${_runner} PRIVATE "${_tme_test_gen_dir}")
        if(_runner MATCHES "^TmeEngine")
            target_link_libraries(${_runner} PRIVATE TibiaMapEditorEngine)
        else()
            target_link_libraries(${_runner} PRIVATE TibiaMapEditorCore)
        endif()
        set_target_properties(${_runner} PROPERTIES
            FOLDER "Tests"
            RUNTIME_OUTPUT_DIRECTORY "${TME_TEST_RUNTIME_OUTPUT_DIR}"
            VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        )
        if(TME_EXCLUDE_TESTS_FROM_ALL)
            set_target_properties(${_runner} PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD TRUE)
        endif()
    endforeach()
    unset(_names)
    unset(_sources)
    unset(_runner_main)
    unset(_main_code)
endif()
endif()

if(TME_BUILD_BENCHMARKS)
# Standalone performance benchmark (requires local client/map dataset, not registered in CTest)
if(TME_EXCLUDE_TESTS_FROM_ALL)
    add_executable(PerformanceBenchmark EXCLUDE_FROM_ALL Tests/PerformanceBenchmark.cpp Tests/PerformanceBenchmarkExtra.cpp)
    add_executable(VisualProofCapture EXCLUDE_FROM_ALL Tests/VisualProofCapture.cpp)
else()
    add_executable(PerformanceBenchmark Tests/PerformanceBenchmark.cpp Tests/PerformanceBenchmarkExtra.cpp)
    add_executable(VisualProofCapture Tests/VisualProofCapture.cpp)
endif()
apply_tme_warnings(PerformanceBenchmark)
apply_tme_warnings(VisualProofCapture)
target_link_libraries(PerformanceBenchmark PRIVATE TibiaMapEditorCore)
target_link_libraries(VisualProofCapture PRIVATE TibiaMapEditorCore)
set_target_properties(PerformanceBenchmark PROPERTIES
    FOLDER "Benchmarks"
    RUNTIME_OUTPUT_DIRECTORY "${TME_TEST_RUNTIME_OUTPUT_DIR}"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
)
set_target_properties(VisualProofCapture PROPERTIES
    FOLDER "Benchmarks"
    RUNTIME_OUTPUT_DIRECTORY "${TME_TEST_RUNTIME_OUTPUT_DIR}"
    VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
)
if(TME_EXCLUDE_TESTS_FROM_ALL)
    set_target_properties(PerformanceBenchmark PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD TRUE)
    set_target_properties(VisualProofCapture PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD TRUE)
endif()
if(WIN32)
    target_link_libraries(PerformanceBenchmark PRIVATE psapi dxgi)
    target_link_libraries(VisualProofCapture PRIVATE psapi dxgi)
endif()
endif()

if(TME_ENABLE_PCH)
    target_precompile_headers(TibiaMapEditorEngine PRIVATE
        <PchEngine.h>
    )
    target_precompile_headers(TibiaMapEditorCore PRIVATE
        <PchUi.h>
    )
    if(TARGET TmeGpuTestContext)
        target_precompile_headers(TmeGpuTestContext REUSE_FROM TibiaMapEditorEngine)
    endif()
    if(TARGET TmeEngineTestsRunner)
        target_precompile_headers(TmeEngineTestsRunner REUSE_FROM TibiaMapEditorEngine)
    endif()
    if(TARGET TmeEngineGpuTestsRunner)
        target_precompile_headers(TmeEngineGpuTestsRunner REUSE_FROM TibiaMapEditorEngine)
    endif()
    if(TARGET TmeCoreTestsRunner)
        target_precompile_headers(TmeCoreTestsRunner REUSE_FROM TibiaMapEditorCore)
    endif()
    if(TARGET TmeCoreGpuTestsRunner)
        target_precompile_headers(TmeCoreGpuTestsRunner REUSE_FROM TibiaMapEditorCore)
    endif()
    if(TME_BUILD_TESTS AND NOT TME_CONSOLIDATE_TESTS)
        get_property(_standalone_targets GLOBAL PROPERTY TME_STANDALONE_TEST_TARGETS)
        foreach(_entry IN LISTS _standalone_targets)
            string(REPLACE ":" ";" _pair "${_entry}")
            list(GET _pair 0 _st_target)
            list(GET _pair 1 _st_pch_lib)
            if(TARGET "${_st_target}")
                target_precompile_headers(${_st_target} REUSE_FROM ${_st_pch_lib})
            endif()
        endforeach()
        unset(_standalone_targets)
        unset(_pair)
        unset(_st_target)
        unset(_st_pch_lib)
    endif()
    if(TARGET PerformanceBenchmark)
        target_precompile_headers(PerformanceBenchmark REUSE_FROM TibiaMapEditorCore)
    endif()
    if(TARGET VisualProofCapture)
        target_precompile_headers(VisualProofCapture REUSE_FROM TibiaMapEditorCore)
    endif()
endif()

if(TME_ENABLE_IPO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT TME_IPO_SUPPORTED OUTPUT TME_IPO_ERROR)

    if(TME_IPO_SUPPORTED)
        set_target_properties(${PROJECT_NAME} PROPERTIES
            INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
            INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE
        )
    else()
        message(STATUS "IPO/LTO disabled for ${PROJECT_NAME}: ${TME_IPO_ERROR}")
    endif()
endif()

if(TME_ENABLE_ARCH_OPTIMIZATIONS)
    if(MSVC)
        target_compile_options(TibiaMapEditorEngine PRIVATE
            "$<$<CONFIG:Release>:/arch:AVX2>"
            "$<$<CONFIG:RelWithDebInfo>:/arch:AVX2>"
        )
        target_compile_options(TibiaMapEditorCore PRIVATE
            "$<$<CONFIG:Release>:/arch:AVX2>"
            "$<$<CONFIG:RelWithDebInfo>:/arch:AVX2>"
        )
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(TibiaMapEditorEngine PRIVATE
            "$<$<CONFIG:Release>:-march=native>"
            "$<$<CONFIG:RelWithDebInfo>:-march=native>"
        )
        target_compile_options(TibiaMapEditorCore PRIVATE
            "$<$<CONFIG:Release>:-march=native>"
            "$<$<CONFIG:RelWithDebInfo>:-march=native>"
        )
    else()
        message(STATUS "Host-specific architecture optimizations are not configured for compiler ${CMAKE_CXX_COMPILER_ID}.")
    endif()
endif()

# Sync runtime data, authoritative overrides (clients_templates.toml, shaders, fonts),
# and UI icon assets via fast Python mtime-preserving sync (detached from Engine/Core
# so C++ compilation starts immediately at t=0s).
set(TME_DATA_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../data")
if(NOT EXISTS "${TME_DATA_SOURCE}")
    message(WARNING "Data directory not found at ${TME_DATA_SOURCE} - version-specific data will not be copied to build output")
endif()

set(TME_ASSETS_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../assets")
if(NOT EXISTS "${TME_ASSETS_SOURCE}")
    message(WARNING "Assets directory not found at ${TME_ASSETS_SOURCE} - UI icon assets will not be copied to build output")
endif()

set(TME_ASSETS_STAMP "${CMAKE_CURRENT_BINARY_DIR}/tibia_assets.stamp")
add_custom_target(TibiaMapEditorAssets
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/sync_assets.py"
        --src-dir "${CMAKE_CURRENT_SOURCE_DIR}"
        --dst-dir "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
        --stamp "${TME_ASSETS_STAMP}"
    COMMENT "Syncing runtime data, shaders, fonts, and UI icon assets..."
)
set_target_properties(TibiaMapEditorAssets PROPERTIES FOLDER "Engine")

if(TME_ENABLE_ASAN AND WIN32 AND MSVC AND TME_ASAN_RUNTIME_DLL_RELEASE)
    set(_tme_asan_dll_expr "${TME_ASAN_RUNTIME_DLL_RELEASE}")
    if(TME_ASAN_RUNTIME_DLL_DEBUG)
        set(_tme_asan_dll_expr "$<IF:$<CONFIG:Debug>,${TME_ASAN_RUNTIME_DLL_DEBUG},${TME_ASAN_RUNTIME_DLL_RELEASE}>")
    endif()
    add_custom_command(TARGET TibiaMapEditorAssets POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${PROJECT_NAME}>" "${TME_TEST_RUNTIME_OUTPUT_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_tme_asan_dll_expr}" "$<TARGET_FILE_DIR:${PROJECT_NAME}>/"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_tme_asan_dll_expr}" "${TME_TEST_RUNTIME_OUTPUT_DIR}/"
        COMMENT "Staging MSVC AddressSanitizer runtime DLL..."
        VERBATIM
    )
    unset(_tme_asan_dll_expr)
endif()

add_dependencies(${PROJECT_NAME} TibiaMapEditorAssets)
foreach(_runner IN ITEMS TmeEngineTestsRunner TmeEngineGpuTestsRunner TmeCoreTestsRunner TmeCoreGpuTestsRunner)
    if(TARGET ${_runner})
        add_dependencies(${_runner} TibiaMapEditorAssets)
    endif()
endforeach()
if(TME_BUILD_TESTS AND NOT TME_CONSOLIDATE_TESTS)
    get_property(_standalone_targets GLOBAL PROPERTY TME_STANDALONE_TEST_TARGETS)
    foreach(_entry IN LISTS _standalone_targets)
        string(REPLACE ":" ";" _pair "${_entry}")
        list(GET _pair 0 _st_target)
        if(TARGET "${_st_target}")
            add_dependencies(${_st_target} TibiaMapEditorAssets)
        endif()
    endforeach()
    unset(_standalone_targets)
    unset(_pair)
    unset(_st_target)
endif()

# Installation
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
)

if(EXISTS "${TME_DATA_SOURCE}")
    install(DIRECTORY "${TME_DATA_SOURCE}/"
        DESTINATION bin/data
        PATTERN "clients_saved.*" EXCLUDE
        PATTERN "clients_templates.json" EXCLUDE
        PATTERN "hotkeys.json" EXCLUDE
    )
endif()

install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/clients_templates.toml"
    DESTINATION bin/data
)

install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/shaders/"
    DESTINATION bin/data/shaders
)

install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/ext/fontawesome6/fa-solid-900.ttf"
    DESTINATION bin/data/fonts
)

if(EXISTS "${TME_ASSETS_SOURCE}")
    install(DIRECTORY "${TME_ASSETS_SOURCE}/"
        DESTINATION bin/assets
    )
endif()

set(TME_RME_XML_DIR "" CACHE PATH "Optional path to external RME XML directory to include on install.")
if(TME_RME_XML_DIR AND EXISTS "${TME_RME_XML_DIR}")
    install(DIRECTORY "${TME_RME_XML_DIR}/"
        DESTINATION bin/data
        FILES_MATCHING PATTERN "*.xml"
    )
endif()


