cmake_minimum_required(VERSION 3.28)
include("${CMAKE_CURRENT_LIST_DIR}/project_version.cmake")

if("$ENV{GITHUB_REF}" MATCHES "^refs/tags/v" AND
   NOT "$ENV{GITHUB_REF_NAME}" STREQUAL "${MINECRAFTC_RELEASE_TAG}")
    message(FATAL_ERROR
        "Release tag '$ENV{GITHUB_REF_NAME}' must exactly match VERSION as '${MINECRAFTC_RELEASE_TAG}'")
endif()
# Compare the same version codes used by the mobile packages.
set(version_changed false)
if(DEFINED PREVIOUS_VERSION_FILE)
    function(read_previous_code)
        set(MINECRAFTC_VERSION_FILE "${PREVIOUS_VERSION_FILE}")
        include("${CMAKE_CURRENT_LIST_DIR}/project_version.cmake")
        set(previous_code "${MINECRAFTC_VERSION_CODE}" PARENT_SCOPE)
    endfunction()
    read_previous_code()
    if(MINECRAFTC_VERSION_CODE LESS previous_code)
        message(FATAL_ERROR "VERSION must not go backwards")
    elseif(MINECRAFTC_VERSION_CODE GREATER previous_code)
        set(version_changed true)
    endif()
endif()
if(REQUIRE_VERSION_BUMP AND NOT version_changed)
    message(FATAL_ERROR
        "PR builds require a base VERSION and a strictly higher version. "
        "Update VERSION against the latest main.")
endif()
if(NOT "$ENV{GITHUB_OUTPUT}" STREQUAL "")
    file(APPEND "$ENV{GITHUB_OUTPUT}"
        "changed=${version_changed}\nversion=${MINECRAFTC_VERSION}\nchannel=${MINECRAFTC_VERSION_CHANNEL}\nprerelease=${MINECRAFTC_VERSION_PRERELEASE}\nrelease_tag=${MINECRAFTC_RELEASE_TAG}\n")
endif()
if(NOT "$ENV{GITHUB_ENV}" STREQUAL "")
    file(APPEND "$ENV{GITHUB_ENV}"
        "MINECRAFTC_VERSION=${MINECRAFTC_VERSION}\nMINECRAFTC_VERSION_CORE=${MINECRAFTC_VERSION_CORE}\nMINECRAFTC_VERSION_DISPLAY=${MINECRAFTC_VERSION_DISPLAY}\nMINECRAFTC_VERSION_CODE=${MINECRAFTC_VERSION_CODE}\nRELEASE_DIR=MinecraftC-${MINECRAFTC_VERSION}\n")
endif()
