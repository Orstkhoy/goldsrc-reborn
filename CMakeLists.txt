cmake_minimum_required(VERSION 3.25)

project(goldsrc_reborn
    VERSION 0.1.0
    DESCRIPTION "Modern C++20 GoldSrc-compatible engine built on Vulkan for Android and Desktop"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ------------------------------------------------------------------------------
# Build Options
# ------------------------------------------------------------------------------
option(GSR_ENABLE_VULKAN "Enable Vulkan 1.3 RHI backend (Android/Windows/Linux)" ON)
option(GSR_BUILD_DESKTOP "Build desktop launcher executable" ON)
option(GSR_BUILD_TESTS "Build automated unit tests" ON)

if(ANDROID)
    set(GSR_BUILD_DESKTOP OFF CACHE BOOL "" FORCE)
    set(GSR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
endif()

# ------------------------------------------------------------------------------
# Compiler Warnings Helper
# ------------------------------------------------------------------------------
function(gsr_apply_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /Zc:__cplusplus)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# ------------------------------------------------------------------------------
# Vulkan SDK Detection
# ------------------------------------------------------------------------------
set(GSR_HAS_VULKAN_SDK OFF)
if(GSR_ENABLE_VULKAN)
    if(ANDROID)
        find_library(GSR_ANDROID_VULKAN_LIB vulkan)
        if(GSR_ANDROID_VULKAN_LIB)
            set(GSR_HAS_VULKAN_SDK ON)
        endif()
    else()
        find_package(Vulkan QUIET)
        if(Vulkan_FOUND)
            set(GSR_HAS_VULKAN_SDK ON)
        endif()
    endif()
endif()

message(STATUS "GoldSrc Reborn Configuration:")
message(STATUS "  Vulkan backend requested : ${GSR_ENABLE_VULKAN} (SDK found: ${GSR_HAS_VULKAN_SDK})")
message(STATUS "  Target platform          : ${CMAKE_SYSTEM_NAME}")

# ------------------------------------------------------------------------------
# Engine Core Library
# ------------------------------------------------------------------------------
add_library(gsr_core STATIC
    engine/core/src/log.cpp
    engine/core/src/vfs.cpp
    engine/core/src/job_system.cpp
)
target_include_directories(gsr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/core/include
)
gsr_apply_warnings(gsr_core)

find_package(Threads REQUIRED)
target_link_libraries(gsr_core PUBLIC Threads::Threads)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log)
    target_link_libraries(gsr_core PUBLIC ${ANDROID_LOG_LIB})
endif()

# ------------------------------------------------------------------------------
# GoldSrc Asset Format Parsers
# ------------------------------------------------------------------------------
add_library(gsr_formats STATIC
    engine/formats/src/bsp30.cpp
    engine/formats/src/wad3.cpp
)
target_include_directories(gsr_formats PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/formats/include
)
target_link_libraries(gsr_formats PUBLIC gsr_core)
gsr_apply_warnings(gsr_formats)

# ------------------------------------------------------------------------------
# GoldSrc C-ABI Compatibility Layer (Header-Only Boundary)
# ------------------------------------------------------------------------------
add_library(gsr_compat INTERFACE)
target_include_directories(gsr_compat INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/compat/include
)

# ------------------------------------------------------------------------------
# Thin Modern RHI (Vulkan 1.3 + Headless Null Backend)
# ------------------------------------------------------------------------------
add_library(gsr_rhi STATIC
    engine/rhi/src/rhi_factory.cpp
    engine/rhi/src/null/null_device.cpp
    engine/rhi/src/vulkan/vk_device.cpp
)
target_include_directories(gsr_rhi PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/rhi/include
)
target_include_directories(gsr_rhi PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/rhi/src
)
target_link_libraries(gsr_rhi PUBLIC gsr_core)
gsr_apply_warnings(gsr_rhi)

if(GSR_HAS_VULKAN_SDK)
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_VULKAN=1)
    if(ANDROID)
        target_compile_definitions(gsr_rhi PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
        target_link_libraries(gsr_rhi PUBLIC ${GSR_ANDROID_VULKAN_LIB})
    else()
        target_link_libraries(gsr_rhi PUBLIC Vulkan::Vulkan)
    endif()
else()
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_VULKAN=0)
endif()

# ------------------------------------------------------------------------------
# Engine Runtime Orchestrator
# ------------------------------------------------------------------------------
add_library(gsr_runtime STATIC
    engine/runtime/src/engine.cpp
)
target_include_directories(gsr_runtime PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/runtime/include
)
target_link_libraries(gsr_runtime PUBLIC gsr_core gsr_rhi gsr_formats gsr_compat)
gsr_apply_warnings(gsr_runtime)

# ------------------------------------------------------------------------------
# Desktop Launcher
# ------------------------------------------------------------------------------
if(GSR_BUILD_DESKTOP)
    add_executable(goldsrc_reborn
        platform/desktop/main.cpp
    )
    target_link_libraries(goldsrc_reborn PRIVATE gsr_runtime)
    gsr_apply_warnings(goldsrc_reborn)
endif()

# ------------------------------------------------------------------------------
# Android Shared Library Target
# ------------------------------------------------------------------------------
if(ANDROID)
    add_library(goldsrc_reborn_android SHARED
        platform/android/app/src/main/cpp/android_main.cpp
    )
    find_library(ANDROID_LIB android)
    target_link_libraries(goldsrc_reborn_android PRIVATE gsr_runtime ${ANDROID_LIB})
    gsr_apply_warnings(goldsrc_reborn_android)
endif()

# ------------------------------------------------------------------------------
# Automated Tests
# ------------------------------------------------------------------------------
if(GSR_BUILD_TESTS)
    enable_testing()
    add_executable(gsr_core_tests
        tests/core_tests.cpp
    )
    target_link_libraries(gsr_core_tests PRIVATE gsr_runtime)
    gsr_apply_warnings(gsr_core_tests)
    add_test(NAME gsr_core_tests COMMAND gsr_core_tests)
endif()
