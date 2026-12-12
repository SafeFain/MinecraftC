cmake_minimum_required(VERSION 3.28)
project(MinecraftCNativeDemo LANGUAGES CXX)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(MINECRAFTC_SDK "${CMAKE_CURRENT_LIST_DIR}/../../../sdk" CACHE PATH "MinecraftC SDK directory")
add_library(native_demo MODULE plugin.cpp)
target_include_directories(native_demo PRIVATE "${MINECRAFTC_SDK}")
target_compile_features(native_demo PRIVATE cxx_std_20)
set_target_properties(native_demo PROPERTIES PREFIX "")
if(ANDROID)
    set(package "${CMAKE_CURRENT_BINARY_DIR}/package")
    file(MAKE_DIRECTORY "${package}/android/arm64-v8a")
    configure_file(mod.json "${package}/mod.json" COPYONLY)
    add_custom_target(native_demo_zip ALL
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:native_demo>" android/arm64-v8a/libnative_demo.so
        COMMAND "${CMAKE_COMMAND}" -E tar cf ../native_demo.zip --format=zip mod.json android
        WORKING_DIRECTORY "${package}" DEPENDS native_demo VERBATIM)
elseif(APPLE)
    set_target_properties(native_demo PROPERTIES SUFFIX ".dylib")
endif()
