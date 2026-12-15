cmake_minimum_required(VERSION 3.24)

project(resowolution_dlss LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "resowolution_dlss only supports 64-bit targets")
endif()

if(NOT WIN32)
    message(FATAL_ERROR "resowolution_dlss only supports Windows")
endif()
set(RWN_DLSS_PLATFORM windows-x64)

set(RWN_DLSS_SDK_DIR "${CMAKE_CURRENT_LIST_DIR}/build/sdk/dlss" CACHE PATH "NVIDIA DLSS SDK checkout")
get_filename_component(RWN_DLSS_SDK_DIR "${RWN_DLSS_SDK_DIR}" ABSOLUTE)

include(cmake/FetchDlss.cmake)
include(cmake/FetchPluginHeader.cmake)

add_library(resowolution_dlss SHARED src/dlss_plugin.cpp)

target_include_directories(resowolution_dlss PRIVATE "${RWN_PLUGIN_INCLUDE_DIR}")
target_include_directories(resowolution_dlss SYSTEM PRIVATE
    "${RWN_DLSS_SDK_DIR}/include"
    "${RWN_DLSS_VULKAN_INCLUDE_DIR}"
)

target_compile_definitions(resowolution_dlss PRIVATE RWN_PLUGIN_BUILD VK_NO_PROTOTYPES)

target_compile_definitions(resowolution_dlss PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(resowolution_dlss PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(resowolution_dlss PRIVATE "${RWN_DLSS_SDK_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_s.lib")

set(RWN_DLSS_STAGE_DIR "${CMAKE_BINARY_DIR}/natives/${RWN_DLSS_PLATFORM}")
add_custom_command(TARGET resowolution_dlss POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${RWN_DLSS_STAGE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:resowolution_dlss>" "${RWN_DLSS_STAGE_DIR}/"
    VERBATIM
)
