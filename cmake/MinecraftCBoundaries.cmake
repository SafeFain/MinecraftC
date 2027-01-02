# Production targets may only depend on targets from earlier layers.
set(module_layers_0 minecraftc_sdk minecraftc_json minecraftc_engine_policy
    minecraftc_engine_link_options minecraftc_assets minecraftc_platform minecraftc_named_modules)
set(module_layers_1 minecraftc_log minecraftc_image_decoder minecraftc_model_animation
    minecraftc_content_registry minecraftc_plugin_runtime minecraftc_atlas_bindings)
set(module_layers_2 minecraftc_core minecraftc_threading minecraftc_animation_graph
    minecraftc_gltf minecraftc_terrain minecraftc_world_data)
set(module_layers_3 minecraftc_gameplay_rules minecraftc_world_base minecraftc_world_storage minecraftc_platform_sdl minecraftc_session_ticks)
set(module_layers_4 minecraftc_world_core minecraftc_simulation_common)
set(module_layers_5 minecraftc_world_runtime)
set(module_layers_6 minecraftc_simulation minecraftc_heaven minecraftc_network
    minecraftc_text minecraftc_render_data)
set(module_layers_7 minecraftc_plugins minecraftc_scene minecraftc_render_vulkan minecraftc_session_lan)
set(module_layers_8 minecraftc_ui)
set(module_layers_9 minecraftc_app_session)
set(module_layers_10 ${MINECRAFTC_APP_TARGET})

set(module_manifest "")
foreach(layer RANGE 0 10)
    foreach(target IN LISTS module_layers_${layer})
        set(module_layer_${target} ${layer})
    endforeach()
endforeach()
get_property(production_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(target IN LISTS production_targets)
    foreach(property IN ITEMS SOURCES LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_property(module_${property} TARGET ${target} PROPERTY ${property})
    endforeach()
    get_property(module_sets TARGET ${target} PROPERTY CXX_MODULE_SETS)
    foreach(module_set IN LISTS module_sets)
        get_property(module_files TARGET ${target} PROPERTY CXX_MODULE_SET_${module_set})
        list(APPEND module_SOURCES ${module_files})
    endforeach()
    string(APPEND module_manifest
        "${target}\t${module_layer_${target}}\t${module_SOURCES}\t${module_LINK_LIBRARIES};${module_INTERFACE_LINK_LIBRARIES}\n")
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/minecraftc-modules.tsv" "${module_manifest}")

# Paths are repository-relative. A trailing slash permits a directory tree.
# Keep tests explicit even when they are disabled in this configuration.
set(header_manifest "")
function(minecraftc_header_boundary header owner)
    string(APPEND header_manifest "${header}\t${owner}\t${ARGN}\n")
    set(header_manifest "${header_manifest}" PARENT_SCOPE)
endfunction()

minecraftc_header_boundary(src/platform/native/WindowsUrl.h minecraftc_platform_sdl
    src/platform/native/WindowsUrl.cpp src/platform/sdl/SdlWindow.cpp)
minecraftc_header_boundary(src/app/DimensionManager.h minecraftc_app_session
    src/app/DimensionManager.cpp src/app/GameSession.h src/app/HostLodScheduler.cpp
    src/app/SessionPersistence.cpp tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/InventoryController.h minecraftc_app_session
    src/app/InventoryController.cpp src/app/GameSession.h src/app/LanPlayerRuntime.h
    src/app/SessionPersistence.cpp tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/LanChatService.h minecraftc_app_session
    src/app/LanChatService.cpp src/app/GameSession.h src/app/LanPlayerRuntime.h tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/CommandExecutor.h minecraftc_app_session
    src/app/CommandExecutor.cpp src/app/GameSession.h tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/SessionPresentation.h minecraftc_app_session
    src/app/SessionPresentation.cpp src/app/GameSession.h tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/HostLodScheduler.h minecraftc_app_session
    src/app/HostLodScheduler.cpp src/app/GameSession.h tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/SessionPersistence.h minecraftc_app_session
    src/app/SessionPersistence.cpp src/app/GameSession.h tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/GuestRegistry.h minecraftc_app_session
    src/app/GuestRegistry.cpp src/app/CommandExecutor.cpp src/app/LanChatService.cpp
    src/app/GameSession.h src/app/HostReplication.cpp
    src/app/HostLodScheduler.cpp src/app/SessionPersistence.cpp tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/HostReplication.h minecraftc_app_session
    src/app/HostReplication.cpp src/app/GameSession.h tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/WorldEffectProcessor.h minecraftc_app_session
    src/app/WorldEffectProcessor.cpp src/app/DimensionStepper.cpp src/app/SessionPersistence.cpp
    tests/SessionHostTests.h)
minecraftc_header_boundary(src/app/DimensionStepper.h minecraftc_app_session
    src/app/DimensionStepper.cpp src/app/GameSession.h)
minecraftc_header_boundary(src/app/ReplicaStream.h minecraftc_session_lan
    src/app/ReplicaStream.cpp src/app/GameSession.h tests/ReplicaStreamTests.cpp)
minecraftc_header_boundary(src/app/HostEventQueue.h minecraftc_session_lan
    src/app/HostEventQueue.cpp src/app/GameSession.h tests/HostEventQueueTests.cpp)
minecraftc_header_boundary(src/app/CheckpointPublisher.h minecraftc_session_ticks
    src/app/CheckpointPublisher.cpp src/app/SessionPersistence.h tests/SessionTickTests.cpp)
minecraftc_header_boundary(src/app/HostTickScheduler.h minecraftc_session_ticks
    src/app/HostTickScheduler.cpp src/app/GameSession.h tests/SessionTickTests.cpp)
minecraftc_header_boundary(src/app/LocalTickInput.h minecraftc_session_ticks
    src/app/LocalTickInput.cpp src/app/GameSession.h tests/SessionTickTests.cpp)
minecraftc_header_boundary(src/renderer/UIRenderBackend.h minecraftc_render_data
    src/ui/
    src/renderer/backend/vulkan/)
minecraftc_header_boundary(src/renderer/backend/vulkan/VulkanUIRenderer.h minecraftc_render_vulkan
    src/app/Application.cpp
    src/renderer/backend/vulkan/
    tests/NaturalTextureVulkanSmoke.h
    tests/VulkanLanSmoke.cpp
    tests/VulkanUiSmoke.cpp)
minecraftc_header_boundary(src/plugins/ContentMutation.h minecraftc_content_registry
    src/plugins/BuiltinPlugins.cpp
    src/plugins/ContentRegistry.cpp
    src/plugins/OfficialHeavenContent.h
    src/plugins/PluginCapabilities.cpp
    src/plugins/PluginExtensions.cpp
    src/plugins/PluginManager.cpp
    src/plugins/PluginRecipes.cpp
    src/plugins/PluginRenderData.cpp
    src/plugins/official_heaven/HeavenDefinitions.cpp
    src/plugins/official_heaven/HeavenProvider.h
    tests/BlockShapesIntegration.h
    tests/DimensionIntegration.h
    tests/DimensionMusicTests.cpp
    tests/EntityModelRegistryTests.cpp
    tests/GenerationPolicyV2Integration.h
    tests/HeavenContentFixture.h
    tests/HeavenPolicyV2Reference.h
    tests/HeavenRemainingP0Integration.h
    tests/HeldToolVulkanSmoke.cpp
    tests/LocalizationTests.cpp
    tests/NetherGenerationIntegration.h
    tests/NetherSessionIntegration.h
    tests/PluginExtensionIntegration.h
    tests/PluginLanIntegration.h
    tests/PluginSessionIntegration.h
    tests/PluginTests.cpp
    tests/VulkanUiSmoke.cpp
    tests/WorldStorageTests.cpp
    tests/WorldCatalogTests.cpp
    tests/WorldgenV2Integration.h)
minecraftc_header_boundary(src/plugins/AtlasPublication.h minecraftc_atlas_bindings
    src/plugins/AtlasBindings.cpp
    src/plugins/PluginManager.cpp
    src/renderer/BlockAtlasData.cpp
    tests/AssetDefinitionTests.cpp)
minecraftc_header_boundary(src/game/BlockLoot.h minecraftc_world_data
    src/game/Item.cpp src/game/SurvivalRules.cpp src/world/)
minecraftc_header_boundary(src/world/BlockMutationService.h minecraftc_world_core src/world/)
minecraftc_header_boundary(src/world/BlockUpdateSystem.h minecraftc_world_core src/world/)
minecraftc_header_boundary(src/world/PistonSystem.h minecraftc_world_core src/world/)
minecraftc_header_boundary(src/world/RedstoneSystem.h minecraftc_world_core src/world/)
minecraftc_header_boundary(src/world/LodInternal.h minecraftc_world_runtime src/world/)
minecraftc_header_boundary(src/world/WorldOperations.h minecraftc_world_runtime src/world/WorldRuntime.h)
minecraftc_header_boundary(src/world/World.h minecraftc_world_core src/world/ tests/)
minecraftc_header_boundary(src/world/WorldPresentation.h minecraftc_world_runtime src/world/WorldRuntime.h
    src/app/GameScenePresenter.cpp src/app/Application.cpp)
minecraftc_header_boundary(src/world/WorldStreaming.h minecraftc_world_runtime src/world/WorldRuntime.h)
minecraftc_header_boundary(src/world/WorldRuntime.h minecraftc_world_runtime
    src/world/ tests/
    src/app/CommandExecutor.cpp
    src/app/DimensionManager.cpp
    src/app/DimensionSimulation.cpp
    src/app/DimensionStepper.cpp
    src/app/GameSession.cpp
    src/app/GameSessionClient.cpp
    src/app/GameSessionCommands.cpp
    src/app/GameSessionDimension.cpp
    src/app/GameSessionInventory.cpp
    src/app/GameSessionLan.cpp
    src/app/GameSessionLanLod.cpp
    src/app/GameSessionLanSleep.cpp
    src/app/GameSessionLoading.cpp
    src/app/GameSessionNether.cpp
    src/app/GameSessionPlayer.cpp
    src/app/GameSessionPlugins.cpp
    src/app/GameSessionSurvival.cpp
    src/app/GameSessionUpdate.cpp
    src/app/GuestRegistry.cpp
    src/app/HostLodScheduler.cpp
    src/app/HostReplication.cpp
    src/app/InventoryController.cpp
    src/app/SessionPersistence.cpp
    src/app/SessionPresentation.cpp
    src/app/WorldEffectProcessor.cpp)
minecraftc_header_boundary(src/world/BlockTextureDefinitions.h minecraftc_gameplay_rules
    src/world/BlockTextures.cpp
    src/renderer/BlockAtlasData.cpp)
minecraftc_header_boundary(src/renderer/StartupAnimation.h minecraftc_render_vulkan
    src/renderer/backend/vulkan/
    src/app/Application.cpp
    tests/StartupTests.cpp)
minecraftc_header_boundary(src/renderer/backend/vulkan/VulkanStartup.h minecraftc_render_vulkan
    src/renderer/backend/vulkan/VulkanFrame.cpp
    tests/StartupTests.cpp)
minecraftc_header_boundary(src/renderer/backend/vulkan/VulkanGlass.h minecraftc_render_vulkan
    src/renderer/backend/vulkan/)
minecraftc_header_boundary(src/renderer/backend/vulkan/VulkanRendererInternal.h minecraftc_render_vulkan
    src/renderer/backend/vulkan/)
minecraftc_header_boundary(src/renderer/backend/vulkan/VulkanChunkGeometry.h minecraftc_render_vulkan
    src/renderer/backend/vulkan/
    tests/VulkanIndexRebaseTests.cpp)
minecraftc_header_boundary(src/renderer/GameRenderer.h minecraftc_render_data
    src/app/
    src/entity/
    src/player/
    src/renderer/
    src/ui/
    tests/ApplicationFlowTests.cpp
    tests/EntityAiTestRenderer.h)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/minecraftc-module-headers.tsv" "${header_manifest}")
