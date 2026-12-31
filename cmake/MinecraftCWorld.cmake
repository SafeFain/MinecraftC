# Deliberately configured before any client SDK discovery.
include(CTest)
include(cmake/WorldSources.cmake)
find_package(Threads REQUIRED)

add_library(minecraftc_world_data STATIC
    src/game/Item.cpp
    src/game/InventoryModel.cpp
    src/game/NetherProgression.cpp
    src/game/SurvivalRules.cpp
    src/world/Block.cpp
    src/plugins/ContentRegistry.cpp)
add_library(minecraftc_world_core STATIC
    ${MINECRAFTC_WORLD_TERRAIN}
    ${MINECRAFTC_WORLD_SIMULATION_COMMON}
    ${MINECRAFTC_WORLD_SIMULATION_WORLD}
    src/world/BlockEntityLogic.cpp
    src/game/SurvivalBlockLogic.cpp
    src/game/Weather.cpp)
add_library(minecraftc_world_files STATIC src/platform/native/NativeFileOps.cpp)
add_library(minecraftc_world_runtime STATIC
    ${MINECRAFTC_WORLD_RUNTIME}
    src/world/BlockTextures.cpp
    src/plugins/AtlasBindings.cpp
    src/debug/Log.cpp
    src/threading/ThreadPool.cpp)
add_library(minecraftc_world_storage STATIC src/game/SaveStore.cpp)
foreach(target minecraftc_world_runtime minecraftc_world_files minecraftc_world_core minecraftc_world_storage minecraftc_world_data)
    target_compile_definitions(${target} PRIVATE MINECRAFTC_WORLD_ONLY=1)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8 /bigobj /MP4)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()
target_include_directories(minecraftc_world_data PUBLIC src sdk external)
target_include_directories(minecraftc_world_data SYSTEM PUBLIC external/FastNoiseLite)
target_link_libraries(minecraftc_world_data PUBLIC glm::glm Threads::Threads)
target_link_libraries(minecraftc_world_core PUBLIC minecraftc_world_data)
target_link_libraries(minecraftc_world_files PUBLIC minecraftc_world_data)
target_link_libraries(minecraftc_world_runtime PUBLIC minecraftc_world_core PRIVATE minecraftc_world_files)
target_link_libraries(minecraftc_world_storage PUBLIC minecraftc_world_data PRIVATE minecraftc_world_files)

if(BUILD_TESTING)
    if(MSVC)
        add_compile_options(/utf-8)
    endif()
    add_executable(world_core_tests tests/WorldCoreTests.cpp)
    target_link_libraries(world_core_tests PRIVATE minecraftc_world_runtime)
    add_executable(world_simulation_tests tests/WorldSimulationTests.cpp)
    target_link_libraries(world_simulation_tests PRIVATE minecraftc_world_core)
    add_test(NAME independent_world_simulation COMMAND world_simulation_tests)
    add_test(NAME independent_world_core COMMAND world_core_tests)
    add_executable(world_runtime_storage_tests tests/WorldRuntimeStorageTests.cpp)
    target_link_libraries(world_runtime_storage_tests PRIVATE minecraftc_world_runtime minecraftc_world_storage)
    add_test(NAME independent_runtime_storage COMMAND world_runtime_storage_tests)
    add_executable(world_storage_tests tests/WorldStorageTests.cpp)
    target_link_libraries(world_storage_tests PRIVATE minecraftc_world_storage)
    add_test(NAME independent_world_storage COMMAND world_storage_tests)
    add_test(NAME independent_write_plugin COMMAND world_storage_tests write)
    add_test(NAME independent_read_plugin COMMAND world_storage_tests read)
    add_test(NAME independent_missing_plugin COMMAND world_storage_tests missing)
    set_tests_properties(independent_write_plugin PROPERTIES FIXTURES_SETUP world_files)
    set_tests_properties(independent_read_plugin independent_missing_plugin
        PROPERTIES FIXTURES_REQUIRED world_files)
endif()

# Check every project target, including the link probes. A transitive client
# dependency on a static archive can otherwise be invisible until final link.
get_property(world_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
set(world_sources "")
foreach(target IN LISTS world_targets)
    get_target_property(kind ${target} TYPE)
    if(NOT kind MATCHES "^(STATIC_LIBRARY|EXECUTABLE)$")
        continue()
    endif()
    foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
        get_target_property(deps ${target} ${property})
        if(deps)
            foreach(dep IN LISTS deps)
                if(target MATCHES "^(minecraftc_world_(core|data)|world_simulation_tests)$"
                   AND NOT dep MATCHES "^(glm::glm|Threads::Threads|minecraftc_world_data|minecraftc_world_core)$")
                    message(FATAL_ERROR "Unexpected simulation dependency ${target} -> ${dep}")
                endif()
                if(dep STREQUAL "$<LINK_ONLY:minecraftc_world_files>" AND
                   target MATCHES "^minecraftc_world_(runtime|storage)$")
                    continue()
                endif()
                if(NOT dep MATCHES "^(glm::glm|Threads::Threads|minecraftc_world_data|minecraftc_world_core|minecraftc_world_files|minecraftc_world_runtime|minecraftc_world_storage)$")
                    message(FATAL_ERROR "Unexpected world dependency ${target} -> ${dep}")
                endif()
            endforeach()
        endif()
    endforeach()
    get_target_property(sources ${target} SOURCES)
    if(target MATCHES "^(minecraftc_world_(core|data)|world_simulation_tests)$")
        list(APPEND simulation_sources ${sources})
    endif()
    list(APPEND world_sources ${sources})
endforeach()
if(BUILD_TESTING)
    find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        list(JOIN simulation_sources "\n" simulation_manifest)
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/simulation-sources.txt" "${simulation_manifest}")
        add_test(NAME independent_simulation_includes COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_world_includes.py"
            "${CMAKE_CURRENT_BINARY_DIR}/simulation-sources.txt" --simulation)
        add_test(NAME independent_rejected_includes COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/world_include_boundaries.py")
        list(JOIN world_sources "\n" world_manifest)
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/world-sources.txt" "${world_manifest}")
        add_test(NAME independent_world_includes COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/check_world_includes.py"
            "${CMAKE_CURRENT_BINARY_DIR}/world-sources.txt")
    endif()
endif()
