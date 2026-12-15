include_guard(GLOBAL)

set(RWN_DLSS_REPO "https://github.com/NVIDIA/DLSS.git")
set(RWN_DLSS_TAG "v310.9.16")
set(RWN_DLSS_COMMIT "9981c6350dc58c0ce21f024fd65e31e851c31689")

set(RWN_DLSS_VULKAN_HEADERS_REPO "https://github.com/KhronosGroup/Vulkan-Headers.git")
set(RWN_DLSS_VULKAN_HEADERS_TAG "vulkan-sdk-1.4.357.0")
set(RWN_DLSS_VULKAN_HEADERS_COMMIT "e3b1eec08173d6b825cd3ac88c885a63b621504a")

function(rwn_dlss_git DIR)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" ${ARGN}
        WORKING_DIRECTORY "${DIR}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "git ${ARGN} failed in ${DIR}:\n${error}")
    endif()
    set(RWN_DLSS_GIT_OUTPUT "${output}" PARENT_SCOPE)
endfunction()

function(rwn_dlss_fetch_sparse DIR REPO TAG COMMIT)
    if(EXISTS "${DIR}/.resowolution-${COMMIT}")
        return()
    endif()
    find_package(Git REQUIRED)
    message(STATUS "Fetching ${REPO} ${TAG} (${COMMIT})")
    file(REMOVE_RECURSE "${DIR}")
    file(MAKE_DIRECTORY "${DIR}")
    rwn_dlss_git("${DIR}" init --quiet)
    rwn_dlss_git("${DIR}" remote add origin "${REPO}")
    rwn_dlss_git("${DIR}" sparse-checkout set --no-cone ${ARGN})
    rwn_dlss_git("${DIR}" fetch --quiet --depth 1 --filter=blob:none origin "refs/tags/${TAG}")
    rwn_dlss_git("${DIR}" rev-parse "FETCH_HEAD^{commit}")
    if(NOT RWN_DLSS_GIT_OUTPUT STREQUAL COMMIT)
        message(FATAL_ERROR "${REPO} tag ${TAG} resolved to ${RWN_DLSS_GIT_OUTPUT}, expected ${COMMIT}")
    endif()
    rwn_dlss_git("${DIR}" -c advice.detachedHead=false checkout --quiet "${COMMIT}")
    file(TOUCH "${DIR}/.resowolution-${COMMIT}")
endfunction()

rwn_dlss_fetch_sparse("${RWN_DLSS_SDK_DIR}" "${RWN_DLSS_REPO}" "${RWN_DLSS_TAG}" "${RWN_DLSS_COMMIT}"
    "/include/"
    "/LICENSE.txt"
    "/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib"
    "/lib/Windows_x86_64/rel/nvngx_dlss.dll"
)

if(DEFINED ENV{VULKAN_SDK} AND EXISTS "$ENV{VULKAN_SDK}/Include/vulkan/vulkan.h")
    set(RWN_DLSS_VULKAN_INCLUDE_DIR "$ENV{VULKAN_SDK}/Include")
elseif(DEFINED ENV{VULKAN_SDK} AND EXISTS "$ENV{VULKAN_SDK}/include/vulkan/vulkan.h")
    set(RWN_DLSS_VULKAN_INCLUDE_DIR "$ENV{VULKAN_SDK}/include")
else()
    get_filename_component(RWN_DLSS_VULKAN_HEADERS_DIR "${RWN_DLSS_SDK_DIR}/../vulkan-headers" ABSOLUTE)
    rwn_dlss_fetch_sparse("${RWN_DLSS_VULKAN_HEADERS_DIR}" "${RWN_DLSS_VULKAN_HEADERS_REPO}" "${RWN_DLSS_VULKAN_HEADERS_TAG}" "${RWN_DLSS_VULKAN_HEADERS_COMMIT}"
        "/include/"
    )
    set(RWN_DLSS_VULKAN_INCLUDE_DIR "${RWN_DLSS_VULKAN_HEADERS_DIR}/include")
endif()
