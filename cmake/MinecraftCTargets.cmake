add_library(minecraftc_sdk INTERFACE)
target_include_directories(minecraftc_sdk INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

# Explicit source-package roots only; never compile code discovered in user mods.
set(MINECRAFTC_CONTENT_PACKAGES "" CACHE STRING "Semicolon-separated built-in content package source roots")
include("${CMAKE_CURRENT_SOURCE_DIR}/sdk/cmake/ContentPackage.cmake")
foreach(package_root IN LISTS MINECRAFTC_CONTENT_PACKAGES)
    string(SHA256 package_target "${package_root}")
    string(SUBSTRING "${package_target}" 0 12 package_target)
    minecraftc_add_content_package(content_${package_target} ROOT "${package_root}" MODE BUILTIN)
endforeach()
get_property(content_declarations GLOBAL PROPERTY MINECRAFTC_CONTENT_DECLARATIONS)
get_property(content_entries GLOBAL PROPERTY MINECRAFTC_CONTENT_ENTRIES)
get_property(content_libraries GLOBAL PROPERTY MINECRAFTC_CONTENT_LIBRARIES)
get_property(content_roots GLOBAL PROPERTY MINECRAFTC_CONTENT_ROOTS)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ContentPackages.inc" CONTENT
    "${content_declarations}\ninline void appendContentPackages(std::vector<Plugins::BuiltinPluginDescriptor>& entries) {\n(void)entries;\n${content_entries}}\n")
set_property(SOURCE src/plugins/BuiltinPlugins.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    MINECRAFTC_CONTENT_PACKAGES_HEADER=\"${CMAKE_CURRENT_BINARY_DIR}/ContentPackages.inc\")

# Restrict the first-party engine's compile options to its source-owning targets.
add_library(minecraftc_engine_policy INTERFACE)
target_compile_features(minecraftc_engine_policy INTERFACE cxx_std_20)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(minecraftc_engine_policy INTERFACE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(minecraftc_engine_policy INTERFACE /W4 /permissive- /utf-8)
endif()

add_library(minecraftc_assets STATIC
    src/core/AssetStore.cpp
    src/platform/sdl/SdlAssetStore.cpp)
target_include_directories(minecraftc_assets PUBLIC src)
target_link_libraries(minecraftc_assets PRIVATE ${MINECRAFTC_SDL_TARGET})

# Header-only JSON is shared by persistence, network and plugin validation.
add_library(minecraftc_json INTERFACE)
target_include_directories(minecraftc_json INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/external")

set(MINECRAFTC_SDL_BACKEND_SOURCES
    src/platform/native/WindowsUrl.cpp
    src/platform/native/WindowsUrl.h
    src/platform/sdl/SdlAudioSystem.cpp
    src/platform/sdl/SdlClipboard.cpp
    src/platform/sdl/SdlGamepadManager.cpp
    src/platform/sdl/SdlWindow.cpp)
set(MINECRAFTC_VULKAN_BACKEND_SOURCES
    src/renderer/backend/vulkan/VulkanDiagnostics.cpp
    src/renderer/backend/vulkan/VulkanHelpers.cpp
    src/renderer/backend/vulkan/VulkanModelBackend.cpp
    src/renderer/backend/vulkan/VulkanGlass.cpp
    src/renderer/backend/vulkan/VulkanGlass.h
    src/renderer/backend/vulkan/VulkanPipelineFactory.cpp
    src/renderer/backend/vulkan/VulkanPluginBackend.cpp
    src/renderer/backend/vulkan/VulkanRenderer.cpp
    src/renderer/backend/vulkan/VulkanDevice.cpp
    src/renderer/backend/vulkan/VulkanFrame.cpp
    src/renderer/backend/vulkan/VulkanFramePreparation.cpp
    src/renderer/backend/vulkan/VulkanGpuResources.cpp
    src/renderer/backend/vulkan/VulkanChunkGeometry.h
    src/renderer/backend/vulkan/VulkanPostProcess.cpp
    src/renderer/backend/vulkan/VulkanScenePass.cpp
    src/renderer/backend/vulkan/VulkanVoxelGI.cpp
    src/renderer/backend/vulkan/VulkanResources.cpp
    src/renderer/backend/vulkan/VulkanUIRenderer.cpp
    src/renderer/backend/vulkan/VulkanUIRenderer.h
    src/renderer/StartupAnimation.h
    src/renderer/backend/vulkan/VulkanStartup.h
    src/renderer/backend/vulkan/VulkanRendererInternal.h
    src/renderer/backend/vulkan/VmaImplementation.cpp)
add_library(minecraftc_platform STATIC
    src/platform/native/NativePlatform.cpp
    src/platform/native/NativeFileOps.cpp
    src/platform/native/NativeDynamicLibrary.cpp
    src/platform/native/NativeAndroidPlugins.cpp
    src/platform/native/NativeNetworkSocket.cpp
    src/platform/native/NativeLanDiscovery.cpp
    src/platform/native/NativeLanDiscoveryBonjour.cpp
    src/platform/native/NativeLanDiscoveryAndroid.cpp
    src/platform/native/NativeCrashHandler.cpp
    src/platform/sdl/SdlPlatformPaths.cpp)
option(MINECRAFTC_ANDROID_NATIVE_PLUGINS "Allow imported Android native plugins" ON)
if(ANDROID AND MINECRAFTC_ANDROID_NATIVE_PLUGINS)
    target_compile_definitions(minecraftc_platform PRIVATE MC_ANDROID_NATIVE_PLUGINS=1)
endif()
target_include_directories(minecraftc_platform PUBLIC src)
target_include_directories(minecraftc_platform SYSTEM PRIVATE external/mdns)
target_link_libraries(minecraftc_platform PRIVATE ${CMAKE_DL_LIBS})
target_compile_definitions(minecraftc_platform PRIVATE
    MINECRAFTC_INSTALL_DATADIR="${CMAKE_INSTALL_DATADIR}")
target_link_libraries(minecraftc_platform PRIVATE ${MINECRAFTC_SDL_TARGET})
# Apple provides Bonjour/DNS-SD through the implicitly linked libSystem;
# macOS and iOS SDKs do not provide a separate libdns_sd to link.
if(WIN32)
    target_link_libraries(minecraftc_platform PUBLIC shell32 ole32 ws2_32 iphlpapi)
endif()

# The application and tests link the same implementations. Preserve Release
# IPO and optional Debug sanitizer instrumentation for the extracted sources.
include(CheckIPOSupported)
check_ipo_supported(RESULT MINECRAFTC_IPO_SUPPORTED OUTPUT MINECRAFTC_IPO_ERROR)
find_package(Threads REQUIRED)

add_library(minecraftc_engine_link_options INTERFACE)
if(MINECRAFTC_IPO_SUPPORTED AND NOT MSVC)
    # Consumers can link IPO objects without compiling all of their sources
    # with IPO. Match the options from CMake's compiler module.
    target_link_options(minecraftc_engine_link_options INTERFACE
        "$<$<CONFIG:Release>:${CMAKE_CXX_COMPILE_OPTIONS_IPO};${CMAKE_CXX_LINK_OPTIONS_IPO}>")
endif()
if(MINECRAFTC_ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_link_options(minecraftc_engine_link_options INTERFACE
        $<$<CONFIG:Debug>:-fsanitize=address,undefined>)
endif()

function(minecraftc_add_engine_library target)
    add_library(${target} STATIC ${ARGN})
    target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(${target}
        PRIVATE minecraftc_engine_policy
        PUBLIC minecraftc_engine_link_options)
    if(MINECRAFTC_IPO_SUPPORTED)
        set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    endif()
    if(MINECRAFTC_ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE
            "$<$<CONFIG:Debug>:-fsanitize=address,undefined;-g;-O0>")
    endif()
    if(IOS)
        set_property(TARGET ${target} PROPERTY XCODE_ATTRIBUTE_SKIP_INSTALL YES)
    endif()
endfunction()

minecraftc_add_engine_library(minecraftc_log
    src/debug/Log.cpp)
minecraftc_add_engine_library(minecraftc_core
    src/core/PlayerSkin.cpp
    src/core/SkinLibrary.cpp
    src/core/Input.cpp
    src/core/InputCodes.cpp
    src/core/TextEditBuffer.cpp
    src/core/Utf8.cpp)
minecraftc_add_engine_library(minecraftc_threading
    src/threading/ThreadPool.cpp)
minecraftc_add_engine_library(minecraftc_image_decoder
    src/renderer/StbImageImpl.cpp)
minecraftc_add_engine_library(minecraftc_model_animation
    src/model/ModelAnimation.cpp)
minecraftc_add_engine_library(minecraftc_animation_graph
    src/model/AnimationGraph.cpp
    src/model/AnimationMixer.cpp)
minecraftc_enable_module_imports(minecraftc_animation_graph src/model/AnimationGraph.cpp)
minecraftc_add_engine_library(minecraftc_gltf
    src/model/GltfLoader.cpp)
minecraftc_enable_module_imports(minecraftc_gltf src/model/GltfLoader.cpp)
minecraftc_add_engine_library(minecraftc_content_registry
    src/plugins/ContentRegistry.cpp
    src/plugins/ContentMutation.h)
minecraftc_add_engine_library(minecraftc_plugin_runtime
    src/plugins/RuntimeFault.cpp)
minecraftc_add_engine_library(minecraftc_atlas_bindings
    src/plugins/AtlasBindings.cpp
    src/plugins/AtlasPublication.h)
target_link_libraries(minecraftc_content_registry PUBLIC minecraftc_sdk glm::glm)
target_link_libraries(minecraftc_plugin_runtime PUBLIC minecraftc_sdk)
target_link_libraries(minecraftc_log PRIVATE minecraftc_platform)
target_link_libraries(minecraftc_core PRIVATE minecraftc_log minecraftc_image_decoder minecraftc_json minecraftc_platform)
target_link_libraries(minecraftc_threading PRIVATE minecraftc_log Threads::Threads)
target_include_directories(minecraftc_image_decoder PUBLIC external/stb)
target_link_libraries(minecraftc_model_animation PUBLIC glm::glm)
target_link_libraries(minecraftc_animation_graph
    PUBLIC minecraftc_model_animation
    PRIVATE minecraftc_assets minecraftc_json)
target_include_directories(minecraftc_gltf PRIVATE external/cgltf)
target_link_libraries(minecraftc_gltf
    PUBLIC minecraftc_model_animation
    PRIVATE minecraftc_assets minecraftc_image_decoder)

include(cmake/WorldSources.cmake)
set(MINECRAFTC_TERRAIN_SOURCES
    ${MINECRAFTC_WORLD_TERRAIN})
minecraftc_add_engine_library(minecraftc_terrain ${MINECRAFTC_TERRAIN_SOURCES})
target_include_directories(minecraftc_terrain SYSTEM PUBLIC external/FastNoiseLite)
target_link_libraries(minecraftc_terrain PUBLIC glm::glm)

minecraftc_add_engine_library(minecraftc_world_data
    src/game/BlockLoot.h
    src/game/InventoryInteraction.cpp
    src/game/InventoryModel.cpp
    src/game/InventoryTransaction.cpp
    src/game/Item.cpp
    src/game/NetherProgression.cpp
    src/game/SurvivalRules.cpp
    src/world/Block.cpp
    src/world/BlockEntityLogic.cpp)
target_link_libraries(minecraftc_world_data
    PUBLIC minecraftc_sdk glm::glm PRIVATE minecraftc_content_registry)
minecraftc_add_engine_library(minecraftc_gameplay_rules
    src/world/BlockTextures.cpp
    src/world/BlockTextureDefinitions.h)
target_link_libraries(minecraftc_gameplay_rules
    PUBLIC minecraftc_world_data
    PRIVATE minecraftc_assets minecraftc_atlas_bindings minecraftc_content_registry)

# Both simulation configurations reuse these sources, which are independent
# of the Heaven-only World and WorldGenerator query declarations.
set(MINECRAFTC_SIMULATION_COMMON_SOURCES
    src/entity/EntityPresentation.cpp
    src/entity/EntityReplication.cpp
    src/entity/GroundNavigation.cpp
    src/game/FishingSystem.cpp
    src/game/SurvivalSession.cpp
    src/game/SurvivalStats.cpp
    src/game/VillagerTrade.cpp
    src/game/WorldCatalog.cpp)
set(MINECRAFTC_ACTOR_SOURCES
    src/entity/EntityBehavior.cpp
    src/entity/EntityExtensions.cpp
    src/entity/EntityManager.cpp
    src/entity/EntityNavigation.cpp
    src/entity/EntityVillageAi.cpp
    src/player/Player.cpp)

function(minecraftc_link_simulation_dependencies target)
    target_link_libraries(${target}
        PUBLIC minecraftc_terrain minecraftc_sdk glm::glm
        PRIVATE minecraftc_assets minecraftc_atlas_bindings minecraftc_content_registry
                minecraftc_json minecraftc_log minecraftc_platform
                minecraftc_plugin_runtime minecraftc_threading)
endfunction()
# Share the normal world implementation with the standalone configuration.
# Neither the base nor core targets may acquire the concrete file store.
minecraftc_add_engine_library(minecraftc_world_base
    ${MINECRAFTC_WORLD_SIMULATION_COMMON}
    src/game/SurvivalBlockLogic.cpp
    src/game/Weather.cpp)
minecraftc_enable_module_imports(minecraftc_world_base
    src/world/NetherGenerator.cpp
    src/world/NetherStructures.cpp
    src/world/WorldPersistence.cpp)
target_link_libraries(minecraftc_world_base
    PUBLIC minecraftc_terrain minecraftc_world_data
    PRIVATE minecraftc_content_registry minecraftc_json)

minecraftc_add_engine_library(minecraftc_world_storage src/game/SaveStore.cpp)
minecraftc_enable_module_imports(minecraftc_world_storage src/game/SaveStore.cpp)
target_link_libraries(minecraftc_world_storage
    PUBLIC minecraftc_world_data
    PRIVATE minecraftc_content_registry minecraftc_json minecraftc_platform)

minecraftc_add_engine_library(minecraftc_world_core
    ${MINECRAFTC_WORLD_SIMULATION_WORLD}
    src/world/BlockMutationService.h
    src/world/BlockUpdateSystem.h
    src/world/PistonSystem.h
    src/world/RedstoneSystem.h
    src/world/World.h)
minecraftc_enable_module_imports(minecraftc_world_core src/world/World.cpp)
target_link_libraries(minecraftc_world_core
    PUBLIC minecraftc_world_base
    PRIVATE minecraftc_content_registry minecraftc_json)
minecraftc_add_engine_library(minecraftc_world_runtime
    ${MINECRAFTC_WORLD_RUNTIME}
    src/world/WorldOperations.h
    src/world/WorldRuntime.h
    src/world/WorldStreaming.h
    src/world/WorldPresentation.h)
minecraftc_enable_module_imports(minecraftc_world_runtime src/world/ChunkStreamer.cpp)
target_link_libraries(minecraftc_world_runtime
    PUBLIC minecraftc_world_core minecraftc_gameplay_rules
    PRIVATE minecraftc_content_registry minecraftc_json minecraftc_log
            minecraftc_platform minecraftc_threading)

minecraftc_add_engine_library(minecraftc_simulation_common ${MINECRAFTC_SIMULATION_COMMON_SOURCES})
minecraftc_enable_module_imports(minecraftc_simulation_common src/game/WorldCatalog.cpp)
minecraftc_link_simulation_dependencies(minecraftc_simulation_common)
target_link_libraries(minecraftc_simulation_common PUBLIC minecraftc_world_base minecraftc_world_storage minecraftc_gameplay_rules)
minecraftc_add_engine_library(minecraftc_simulation ${MINECRAFTC_ACTOR_SOURCES})
minecraftc_link_simulation_dependencies(minecraftc_simulation)
target_link_libraries(minecraftc_simulation PUBLIC minecraftc_simulation_common minecraftc_world_runtime)

set(MINECRAFTC_HEAVEN_SOURCES
    src/plugins/official_heaven/HeavenAmbient.cpp
    src/plugins/official_heaven/HeavenDefinitions.cpp
    src/plugins/official_heaven/HeavenEnvironment.cpp
    src/plugins/official_heaven/HeavenGenerator.cpp
    src/plugins/official_heaven/HeavenProvider.cpp)
minecraftc_add_engine_library(minecraftc_heaven ${MINECRAFTC_HEAVEN_SOURCES})
target_link_libraries(minecraftc_heaven PRIVATE
    minecraftc_content_registry minecraftc_json minecraftc_simulation_common)

set(MINECRAFTC_PLUGIN_SOURCES
    src/plugins/BuiltinPlugins.cpp
    src/plugins/PluginCapabilities.cpp
    src/plugins/PluginCapabilityData.cpp
    src/plugins/PluginExtensions.cpp
    src/plugins/PluginManager.cpp
    src/plugins/PluginRecipes.cpp
    src/plugins/PluginRenderData.cpp)
minecraftc_add_engine_library(minecraftc_plugins ${MINECRAFTC_PLUGIN_SOURCES})
target_link_libraries(minecraftc_plugins
    PUBLIC minecraftc_sdk glm::glm
    PRIVATE minecraftc_assets minecraftc_atlas_bindings minecraftc_content_registry
            minecraftc_gltf minecraftc_heaven minecraftc_image_decoder minecraftc_json
            minecraftc_log minecraftc_platform minecraftc_plugin_runtime
            minecraftc_simulation_common ${content_libraries})

set(MINECRAFTC_NETWORK_SOURCES
    src/network/ChunkProtocol.cpp
    src/network/Connection.cpp
    src/network/EntityProtocol.cpp
    src/network/GameplayProtocol.cpp
    src/network/PlayerProfile.cpp
    src/network/Protocol.cpp
    src/network/SkinProtocol.cpp
    src/network/Session.cpp
    src/network/StateProtocol.cpp)
minecraftc_add_engine_library(minecraftc_network ${MINECRAFTC_NETWORK_SOURCES})
target_link_libraries(minecraftc_network
    PUBLIC minecraftc_sdk glm::glm
    PRIVATE minecraftc_core minecraftc_content_registry minecraftc_json minecraftc_log
            minecraftc_platform minecraftc_simulation_common)

set(MINECRAFTC_TEXT_SOURCES
    src/game/ArabicShaper.cpp
    src/game/Language.cpp
    src/game/Localization.cpp
    src/ui/StbTruetypeImpl.cpp)
minecraftc_add_engine_library(minecraftc_text ${MINECRAFTC_TEXT_SOURCES})
minecraftc_enable_module_imports(minecraftc_text src/game/Localization.cpp)
target_include_directories(minecraftc_text PRIVATE external/stb)
target_link_libraries(minecraftc_text
    PUBLIC minecraftc_sdk glm::glm
    PRIVATE minecraftc_assets minecraftc_content_registry minecraftc_core
            minecraftc_json minecraftc_simulation_common)

set(MINECRAFTC_RENDER_DATA_SOURCES
    src/entity/EntityModelRegistry.cpp
    src/model/ModelRenderer.cpp
    src/player/PlayerRenderer.cpp
    src/renderer/BlockAtlasData.cpp
    src/renderer/Camera.cpp
    src/renderer/CameraEffects.cpp
    src/renderer/CloudRenderData.cpp
    src/renderer/Frustum.cpp
    src/renderer/GameRenderer.h
    src/renderer/HeldItemMesh.cpp
    src/renderer/HeldItemRenderer.cpp
    src/renderer/HeldToolModel.cpp
    src/renderer/RenderDevice.cpp
    src/renderer/TexturedCubeScene.cpp
    src/renderer/UIRenderBackend.h)
minecraftc_add_engine_library(minecraftc_render_data ${MINECRAFTC_RENDER_DATA_SOURCES})
minecraftc_enable_module_imports(minecraftc_render_data
    src/renderer/BlockAtlasData.cpp
    src/renderer/TexturedCubeScene.cpp)
target_link_libraries(minecraftc_render_data
    PUBLIC minecraftc_sdk glm::glm
    PRIVATE minecraftc_core minecraftc_animation_graph minecraftc_assets minecraftc_atlas_bindings
            minecraftc_content_registry minecraftc_gltf minecraftc_image_decoder
            minecraftc_json minecraftc_log minecraftc_simulation_common)

list(APPEND MINECRAFTC_SDL_BACKEND_SOURCES
    src/platform/native/IosSkinPicker.mm src/platform/sdl/SdlSkinPicker.cpp)
if(IOS)
    enable_language(OBJCXX)
    set_source_files_properties(src/platform/sdl/SdlSkinPicker.cpp PROPERTIES HEADER_FILE_ONLY TRUE)
else()
    set_source_files_properties(src/platform/native/IosSkinPicker.mm PROPERTIES HEADER_FILE_ONLY TRUE)
endif()
add_library(minecraftc_platform_sdl STATIC ${MINECRAFTC_SDL_BACKEND_SOURCES})
if(IOS)
    set_target_properties(minecraftc_platform_sdl PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
    set_source_files_properties(src/platform/native/IosSkinPicker.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(minecraftc_platform_sdl PRIVATE "-framework UIKit" "-framework UniformTypeIdentifiers")
endif()
if(WIN32 AND MSVC)
    target_compile_definitions(minecraftc_platform_sdl PRIVATE MINECRAFTC_WINDOWS_URI_LAUNCHER)
    target_link_libraries(minecraftc_platform_sdl PRIVATE windowsapp)
endif()
minecraftc_enable_module_imports(minecraftc_platform_sdl
    src/platform/sdl/SdlAudioSystem.cpp
    src/platform/sdl/SdlGamepadManager.cpp)
target_link_libraries(minecraftc_platform_sdl PRIVATE
    minecraftc_assets minecraftc_content_registry minecraftc_core minecraftc_log minecraftc_sdk)
target_include_directories(minecraftc_platform_sdl PRIVATE src)
target_compile_definitions(minecraftc_platform_sdl PRIVATE
    MINECRAFTC_VERSION_STRING="${MINECRAFTC_VERSION_DISPLAY}")
target_link_libraries(minecraftc_platform_sdl PRIVATE
    ${MINECRAFTC_SDL_TARGET} glm::glm)
target_link_libraries(minecraftc_platform_sdl PRIVATE
    ${MINECRAFTC_VULKAN_TARGET})
add_library(minecraftc_render_vulkan STATIC
    ${MINECRAFTC_VULKAN_BACKEND_SOURCES})
target_link_libraries(minecraftc_render_vulkan PRIVATE
    minecraftc_assets minecraftc_atlas_bindings minecraftc_content_registry
    minecraftc_core minecraftc_image_decoder minecraftc_log minecraftc_model_animation
    minecraftc_plugin_runtime minecraftc_render_data minecraftc_sdk minecraftc_text)
target_include_directories(minecraftc_render_vulkan PRIVATE src)
minecraftc_enable_module_imports(minecraftc_render_vulkan
    src/renderer/backend/vulkan/VulkanHelpers.cpp)
target_include_directories(minecraftc_render_vulkan SYSTEM PRIVATE
    external/VulkanMemoryAllocator/include external/stb)
target_compile_definitions(minecraftc_render_vulkan PRIVATE
    MINECRAFTC_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    MINECRAFTC_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    MINECRAFTC_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    VMA_VULKAN_VERSION=1000000)
target_link_libraries(minecraftc_render_vulkan PRIVATE
    glm::glm ${MINECRAFTC_VULKAN_TARGET})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(minecraftc_render_vulkan PRIVATE
        -Wall -Wextra -Wpedantic)
endif()

set(MINECRAFTC_UI_SOURCES
    src/app/ApplicationInputController.cpp
    src/game/ClientSettings.cpp
    src/ui/ContainerScreen.cpp
    src/ui/Hotbar.cpp
    src/ui/Inventory.cpp
    src/ui/LanMenu.cpp
    src/ui/Menu.cpp
    src/ui/PluginMenu.cpp
    src/ui/SkinMenu.cpp
    src/ui/SettingsMenu.cpp
    src/ui/SurvivalInventory.cpp
    src/ui/TouchControls.cpp
    src/ui/UIRenderer.cpp
    src/ui/VillagerTradeScreen.cpp)
minecraftc_add_engine_library(minecraftc_ui ${MINECRAFTC_UI_SOURCES})
target_compile_definitions(minecraftc_ui PRIVATE
    MINECRAFTC_VERSION_STRING="${MINECRAFTC_VERSION_DISPLAY}")
minecraftc_enable_module_imports(minecraftc_ui
    src/app/ApplicationInputController.cpp
    src/ui/ContainerScreen.cpp
    src/ui/LanMenu.cpp
    src/ui/Menu.cpp
    src/ui/SurvivalInventory.cpp)
target_link_libraries(minecraftc_ui
    PUBLIC minecraftc_sdk minecraftc_text glm::glm
    PRIVATE minecraftc_assets minecraftc_content_registry minecraftc_core minecraftc_json
            minecraftc_network minecraftc_platform minecraftc_plugins
            minecraftc_simulation_common)

set(MINECRAFTC_SCENE_SOURCES
    src/entity/EntityPresenter.cpp
    src/player/PlayerVisual.cpp
    src/renderer/ChunkRenderScene.cpp
    src/renderer/ParticleSystem.cpp)
function(minecraftc_add_scene target simulation)
    minecraftc_add_engine_library(${target} ${MINECRAFTC_SCENE_SOURCES})
    target_link_libraries(${target}
        PUBLIC ${simulation} minecraftc_render_data
        PRIVATE minecraftc_content_registry minecraftc_log
                minecraftc_plugin_runtime minecraftc_atlas_bindings)
endfunction()
minecraftc_add_scene(minecraftc_scene minecraftc_simulation)

minecraftc_add_engine_library(minecraftc_session_ticks
    src/app/CheckpointPublisher.cpp
    src/app/CheckpointPublisher.h
    src/app/HostTickScheduler.cpp
    src/app/HostTickScheduler.h
    src/app/LocalTickInput.cpp
    src/app/LocalTickInput.h)
target_link_libraries(minecraftc_session_ticks PUBLIC minecraftc_core glm::glm PRIVATE Threads::Threads)

minecraftc_add_engine_library(minecraftc_session_lan
    src/app/HostEventQueue.cpp
    src/app/HostEventQueue.h
    src/app/ReplicaStream.cpp
    src/app/ReplicaStream.h)
target_link_libraries(minecraftc_session_lan PUBLIC minecraftc_network)

set(MINECRAFTC_SESSION_SOURCES
    src/app/ApplicationInputRouter.cpp
    src/app/DimensionSimulation.cpp
    src/app/DimensionStepper.cpp
    src/app/DimensionStepper.h
    src/app/LanChatService.cpp
    src/app/LanChatService.h
    src/app/CommandExecutor.cpp
    src/app/CommandExecutor.h
    src/app/SessionPresentation.cpp
    src/app/SessionPresentation.h
    src/app/HostLodScheduler.cpp
    src/app/HostLodScheduler.h
    src/app/InventoryController.cpp
    src/app/InventoryController.h
    src/app/DimensionManager.cpp
    src/app/DimensionManager.h
    src/app/SessionPersistence.cpp
    src/app/SessionPersistence.h
    src/app/GuestRegistry.cpp
    src/app/GuestRegistry.h
    src/app/HostReplication.cpp
    src/app/HostReplication.h
    src/app/WorldEffectProcessor.cpp
    src/app/WorldEffectProcessor.h
    src/app/GameFlowController.cpp
    src/app/GameScenePresenter.cpp
    src/app/GameSession.cpp
    src/app/GameSessionClient.cpp
    src/app/GameSessionCommands.cpp
    src/app/GameSessionDimension.cpp
    src/app/GameSessionInventory.cpp
    src/app/GameSessionLan.cpp
    src/app/GameSessionLanEvents.cpp
    src/app/GameSessionLanLod.cpp
    src/app/GameSessionLanSleep.cpp
    src/app/GameSessionLoading.cpp
    src/app/GameSessionNether.cpp
    src/app/GameSessionPersistence.cpp
    src/app/GameSessionPlayer.cpp
    src/app/GameSessionPlugins.cpp
    src/app/GameSessionSurvival.cpp
    src/app/GameSessionUpdate.cpp
    src/app/GameUiController.cpp)
function(minecraftc_add_session target scene)
    minecraftc_add_engine_library(${target} ${MINECRAFTC_SESSION_SOURCES})
    target_compile_definitions(${target} PRIVATE
        MINECRAFTC_VERSION_STRING="${MINECRAFTC_VERSION_DISPLAY}")
    minecraftc_enable_module_imports(${target}
        src/app/GameFlowController.cpp
        src/app/GameScenePresenter.cpp
        src/app/GameUiController.cpp)
    target_link_libraries(${target}
        PUBLIC ${scene} minecraftc_network minecraftc_ui minecraftc_session_ticks minecraftc_session_lan
        PRIVATE minecraftc_assets minecraftc_content_registry minecraftc_core minecraftc_json
                minecraftc_log minecraftc_plugin_runtime minecraftc_threading)
endfunction()
minecraftc_add_session(minecraftc_app_session minecraftc_scene)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(minecraftc_platform PRIVATE -Wall -Wextra -Wpedantic)
elseif(MSVC)
    target_compile_options(minecraftc_platform PRIVATE /W4 /permissive- /utf-8)
endif()
