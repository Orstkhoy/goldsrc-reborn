cmake_minimum_required(VERSION 3.22)

project(goldsrc_reborn
    VERSION 0.11.7
    DESCRIPTION "Modern C++20 GoldSrc-compatible engine built on Vulkan for Android and Desktop"
    LANGUAGES CXX C
)
if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(FetchContent)

# ------------------------------------------------------------------------------
# Build Options
# ------------------------------------------------------------------------------
if(APPLE AND NOT DEFINED GSR_ENABLE_VULKAN)
    set(GSR_ENABLE_VULKAN OFF CACHE BOOL "Enable Vulkan RHI backend (Android/Windows/Linux)")
endif()
option(GSR_ENABLE_VULKAN "Enable Vulkan RHI backend (Android/Windows/Linux)" ON)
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
        target_compile_options(${target_name} PRIVATE
            -Wall -Wextra -Wpedantic
            $<$<CONFIG:Release>:-fno-math-errno>
            $<$<CONFIG:Release>:-fno-trapping-math>
        )
    endif()
endfunction()

# ------------------------------------------------------------------------------
# Platform Windowing Detection (Linux X11 optional)
# ------------------------------------------------------------------------------
set(GSR_HAS_X11 OFF)
if(UNIX AND NOT APPLE AND NOT ANDROID)
    find_package(X11 QUIET)
    if(X11_FOUND)
        set(GSR_HAS_X11 ON)
    endif()
endif()

# ------------------------------------------------------------------------------
# Vulkan Headers + volk Dynamic Loader (Zero LunarG SDK Required!)
# ------------------------------------------------------------------------------
set(GSR_HAS_VULKAN_SDK OFF)
if(GSR_ENABLE_VULKAN)
    FetchContent_Declare(
        vulkan_headers
        GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
        GIT_TAG        v1.3.296
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(vulkan_headers)

    set(VOLK_PULL_IN_VULKAN OFF CACHE BOOL "" FORCE)
    if(WIN32)
        set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_WIN32_KHR CACHE STRING "" FORCE)
    elseif(ANDROID)
        set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_ANDROID_KHR CACHE STRING "" FORCE)
    elseif(GSR_HAS_X11)
        set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_XLIB_KHR CACHE STRING "" FORCE)
    endif()

    FetchContent_Declare(
        volk
        GIT_REPOSITORY https://github.com/zeux/volk.git
        GIT_TAG        vulkan-sdk-1.3.296.0
        GIT_SHALLOW    TRUE
    )
    FetchContent_MakeAvailable(volk)
    target_link_libraries(volk PUBLIC Vulkan::Headers)
    if(GSR_HAS_X11)
        target_include_directories(volk PRIVATE ${X11_INCLUDE_DIR})
    endif()
    set(GSR_HAS_VULKAN_SDK ON)
endif()

# ------------------------------------------------------------------------------
# Shader Compilation Pipeline (GLSL -> SPIR-V -> Embedded C++20 Headers)
# ------------------------------------------------------------------------------
find_program(GSR_GLSLANG_VALIDATOR
    NAMES glslangValidator glslang
    NO_CMAKE_FIND_ROOT_PATH
)
find_program(GSR_GLSLC
    NAMES glslc
    NO_CMAKE_FIND_ROOT_PATH
)

set(GSR_SHADER_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders")
file(MAKE_DIRECTORY "${GSR_SHADER_GEN_DIR}")

set(GSR_HAS_COMPILED_SHADERS OFF)
set(GSR_HAS_VK_RT_SHADERS OFF)
set(GSR_HAS_DXIL_SHADERS OFF)
set(GSR_SHADER_HEADERS "")
set(GSR_DXIL_SHADER_HEADERS "")

function(gsr_compile_shader SHADER_SRC VAR_NAME OUT_HEADER_NAME)
    set(SPV_OUT "${GSR_SHADER_GEN_DIR}/${OUT_HEADER_NAME}.spv")
    set(HPP_OUT "${GSR_SHADER_GEN_DIR}/${OUT_HEADER_NAME}.hpp")

    if(GSR_GLSLANG_VALIDATOR)
        add_custom_command(
            OUTPUT "${SPV_OUT}"
            COMMAND "${GSR_GLSLANG_VALIDATOR}" -V --target-env vulkan1.0 "${SHADER_SRC}" -o "${SPV_OUT}"
            DEPENDS "${SHADER_SRC}"
            COMMENT "Compiling GLSL shader -> SPIR-V 1.0 (${OUT_HEADER_NAME})"
            VERBATIM
        )
    elseif(GSR_GLSLC)
        add_custom_command(
            OUTPUT "${SPV_OUT}"
            COMMAND "${GSR_GLSLC}" --target-env=vulkan1.0 -O "${SHADER_SRC}" -o "${SPV_OUT}"
            DEPENDS "${SHADER_SRC}"
            COMMENT "Compiling GLSL shader -> SPIR-V 1.0 (${OUT_HEADER_NAME})"
            VERBATIM
        )
    endif()

    add_custom_command(
        OUTPUT "${HPP_OUT}"
        COMMAND "${CMAKE_COMMAND}"
            "-DINPUT_SPV=${SPV_OUT}"
            "-DOUTPUT_HPP=${HPP_OUT}"
            "-DVAR_NAME=${VAR_NAME}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSpv.cmake"
        DEPENDS "${SPV_OUT}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSpv.cmake"
        COMMENT "Embedding SPIR-V into C++ header (${OUT_HEADER_NAME}.hpp)"
        VERBATIM
    )

    set(GSR_SHADER_HEADERS ${GSR_SHADER_HEADERS} "${HPP_OUT}" PARENT_SCOPE)
endfunction()

function(gsr_compile_vk_rt_shader SHADER_SRC VAR_NAME OUT_HEADER_NAME)
    set(SPV_OUT "${GSR_SHADER_GEN_DIR}/${OUT_HEADER_NAME}.spv")
    set(HPP_OUT "${GSR_SHADER_GEN_DIR}/${OUT_HEADER_NAME}.hpp")

    if(GSR_GLSLANG_VALIDATOR)
        add_custom_command(
            OUTPUT "${SPV_OUT}"
            COMMAND "${GSR_GLSLANG_VALIDATOR}" -V --target-env vulkan1.2 "${SHADER_SRC}" -o "${SPV_OUT}"
            DEPENDS "${SHADER_SRC}"
            COMMENT "Compiling GLSL RT shader -> SPIR-V 1.4 / Vulkan 1.2 (${OUT_HEADER_NAME})"
            VERBATIM
        )
    elseif(GSR_GLSLC)
        add_custom_command(
            OUTPUT "${SPV_OUT}"
            COMMAND "${GSR_GLSLC}" --target-env=vulkan1.2 -O "${SHADER_SRC}" -o "${SPV_OUT}"
            DEPENDS "${SHADER_SRC}"
            COMMENT "Compiling GLSL RT shader -> SPIR-V 1.4 / Vulkan 1.2 (${OUT_HEADER_NAME})"
            VERBATIM
        )
    endif()

    add_custom_command(
        OUTPUT "${HPP_OUT}"
        COMMAND "${CMAKE_COMMAND}"
            "-DINPUT_SPV=${SPV_OUT}"
            "-DOUTPUT_HPP=${HPP_OUT}"
            "-DVAR_NAME=${VAR_NAME}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSpv.cmake"
        DEPENDS "${SPV_OUT}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedSpv.cmake"
        COMMENT "Embedding Vulkan 1.2 RT SPIR-V into C++ header (${OUT_HEADER_NAME}.hpp)"
        VERBATIM
    )

    set(GSR_SHADER_HEADERS ${GSR_SHADER_HEADERS} "${HPP_OUT}" PARENT_SCOPE)
endfunction()

if(GSR_GLSLANG_VALIDATOR OR GSR_GLSLC)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/bsp_world.vert"           kBspWorldVertSpv     bsp_world_vert_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/bsp_world.frag"           kBspWorldFragSpv     bsp_world_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/bsp_world_alphatest.frag" kBspAlphaTestFragSpv bsp_alphatest_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/bsp_translucent.frag"     kBspTransFragSpv     bsp_trans_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/skybox.vert"     kSkyboxVertSpv    skybox_vert_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/skybox.frag"     kSkyboxFragSpv    skybox_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/sprite.vert"     kSpriteVertSpv    sprite_vert_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/world/sprite.frag"     kSpriteFragSpv    sprite_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui/hud_2d.vert"                  kHud2dVertSpv              hud_2d_vert_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/ui/hud_2d.frag"                  kHud2dFragSpv              hud_2d_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_gbuffer_world.frag"        kRtGbufferWorldFragSpv     rt_gbuffer_world_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_gbuffer_alphatest.frag"    kRtGbufferAlphaTestFragSpv rt_gbuffer_alphatest_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_gbuffer_trans.frag"        kRtGbufferTransFragSpv     rt_gbuffer_trans_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_gbuffer_skybox.frag"       kRtGbufferSkyboxFragSpv    rt_gbuffer_skybox_frag_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_gbuffer_finalize.vert"     kRtGbufferFinalizeVertSpv  rt_gbuffer_finalize_vert_spv)
    gsr_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_gbuffer_finalize.frag"     kRtGbufferFinalizeFragSpv  rt_gbuffer_finalize_frag_spv)
    gsr_compile_vk_rt_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_canary.comp"          kRtCanaryCompSpv         rt_canary_comp_spv)
    gsr_compile_vk_rt_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_lighting.comp"        kRtLightingCompSpv       rt_lighting_comp_spv)
    gsr_compile_vk_rt_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_svgf_temporal.comp"   kRtSvgfTemporalCompSpv   rt_svgf_temporal_comp_spv)
    gsr_compile_vk_rt_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_svgf_atrous.comp"     kRtSvgfAtrousCompSpv     rt_svgf_atrous_comp_spv)
    gsr_compile_vk_rt_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_composite_debug.comp" kRtCompositeDebugCompSpv rt_composite_debug_comp_spv)
    add_custom_target(gsr_shaders DEPENDS ${GSR_SHADER_HEADERS})
    set(GSR_HAS_COMPILED_SHADERS ON)
    set(GSR_HAS_VK_RT_SHADERS ON)
else()
    if(GSR_ENABLE_VULKAN)
        message(FATAL_ERROR "GSR_ENABLE_VULKAN=ON requires glslangValidator or glslc to compile SPIR-V shaders.")
    else()
        message(WARNING "No GLSL->SPIR-V compiler (glslangValidator or glslc) found. Graphics pipeline shaders will be disabled.")
    endif()
endif()

# DirectX Shader Compiler (DXC) offline SM 6.5 DXIL pipeline (Windows DX12 RayQuery RT)
set(GSR_DXC "" CACHE FILEPATH "Path to DirectX Shader Compiler (dxc.exe) for SM 6.5 DXR/RayQuery shaders")
if(WIN32)
    if(NOT GSR_DXC)
        find_program(GSR_DXC_FOUND NAMES dxc NO_CMAKE_FIND_ROOT_PATH)
        if(GSR_DXC_FOUND)
            set(GSR_DXC "${GSR_DXC_FOUND}" CACHE FILEPATH "Path to DirectX Shader Compiler (dxc.exe)" FORCE)
        else()
            set(_gsr_winkit_dxc_candidates "")
            if(DEFINED ENV{WindowsSdkDir} AND EXISTS "$ENV{WindowsSdkDir}/bin")
                file(GLOB _gsr_env_dxc "$ENV{WindowsSdkDir}/bin/*/x64/dxc.exe")
                list(APPEND _gsr_winkit_dxc_candidates ${_gsr_env_dxc})
            endif()
            file(GLOB _gsr_pf_dxc "C:/Program Files (x86)/Windows Kits/10/bin/*/x64/dxc.exe")
            list(APPEND _gsr_winkit_dxc_candidates ${_gsr_pf_dxc})
            if(_gsr_winkit_dxc_candidates)
                list(SORT _gsr_winkit_dxc_candidates COMPARE NATURAL ORDER DESCENDING)
                list(GET _gsr_winkit_dxc_candidates 0 _gsr_latest_dxc)
                set(GSR_DXC "${_gsr_latest_dxc}" CACHE FILEPATH "Path to DirectX Shader Compiler (dxc.exe)" FORCE)
            endif()
        endif()
    endif()

    function(gsr_compile_dxil_shader SHADER_SRC ENTRY_POINT TARGET_PROFILE VAR_NAME OUT_HEADER_NAME)
        set(DXIL_OUT "${GSR_SHADER_GEN_DIR}/${OUT_HEADER_NAME}.dxil")
        set(HPP_OUT "${GSR_SHADER_GEN_DIR}/${OUT_HEADER_NAME}.hpp")

        add_custom_command(
            OUTPUT "${DXIL_OUT}"
            COMMAND "${GSR_DXC}" -T "${TARGET_PROFILE}" -E "${ENTRY_POINT}" -O3 -WX "${SHADER_SRC}" -Fo "${DXIL_OUT}"
            DEPENDS "${SHADER_SRC}"
            COMMENT "Compiling HLSL ${TARGET_PROFILE} -> DXIL (${OUT_HEADER_NAME})"
            VERBATIM
        )
        add_custom_command(
            OUTPUT "${HPP_OUT}"
            COMMAND "${CMAKE_COMMAND}"
                "-DINPUT_DXIL=${DXIL_OUT}"
                "-DOUTPUT_HPP=${HPP_OUT}"
                "-DVAR_NAME=${VAR_NAME}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedDxil.cmake"
            DEPENDS "${DXIL_OUT}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedDxil.cmake"
            COMMENT "Embedding DXIL into C++ header (${OUT_HEADER_NAME}.hpp)"
            VERBATIM
        )
        set(GSR_DXIL_SHADER_HEADERS ${GSR_DXIL_SHADER_HEADERS} "${HPP_OUT}" PARENT_SCOPE)
    endfunction()

    if(GSR_DXC AND EXISTS "${GSR_DXC}")
        gsr_compile_dxil_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_canary.hlsl"          main cs_6_5 kRtCanaryDxil         rt_canary_dxil)
        gsr_compile_dxil_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_lighting.hlsl"        main cs_6_5 kRtLightingDxil       rt_lighting_dxil)
        gsr_compile_dxil_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_svgf_temporal.hlsl"   main cs_6_5 kRtSvgfTemporalDxil   rt_svgf_temporal_dxil)
        gsr_compile_dxil_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_svgf_atrous.hlsl"     main cs_6_5 kRtSvgfAtrousDxil     rt_svgf_atrous_dxil)
        gsr_compile_dxil_shader("${CMAKE_CURRENT_SOURCE_DIR}/shaders/rt/rt_composite_debug.hlsl" main cs_6_5 kRtCompositeDebugDxil rt_composite_debug_dxil)
        add_custom_target(gsr_dxil_shaders DEPENDS ${GSR_DXIL_SHADER_HEADERS})
        set(GSR_HAS_DXIL_SHADERS ON)
    else()
        message(FATAL_ERROR "Windows DirectX 12 SM 6.5 RayQuery build requires Windows SDK dxc.exe (set GSR_DXC or install Windows 10/11 SDK).")
    endif()
endif()

message(STATUS "GoldSrc Reborn Configuration:")
message(STATUS "  Vulkan backend           : ${GSR_HAS_VULKAN_SDK} (via Vulkan-Headers + volk)")
message(STATUS "  Compiled SPIR-V shaders  : ${GSR_HAS_COMPILED_SHADERS} (Vulkan 1.2 RT: ${GSR_HAS_VK_RT_SHADERS})")
message(STATUS "  Compiled DXIL RT shaders : ${GSR_HAS_DXIL_SHADERS} (DXC: ${GSR_DXC})")
message(STATUS "  Linux X11 windowing      : ${GSR_HAS_X11}")
message(STATUS "  Target platform          : ${CMAKE_SYSTEM_NAME}")

# ------------------------------------------------------------------------------
# Engine Core Library
# ------------------------------------------------------------------------------
add_library(gsr_core STATIC
    engine/core/src/log.cpp
    engine/core/src/vfs.cpp
    engine/core/src/zip_archive.cpp
    engine/core/src/job_system.cpp
    engine/core/src/cvar.cpp
)
target_include_directories(gsr_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/core/include
)
target_compile_definitions(gsr_core PUBLIC
    GSR_VERSION_STRING="${PROJECT_VERSION}"
    GSR_VERSION_LABEL="v${PROJECT_VERSION}"
)
gsr_apply_warnings(gsr_core)

find_package(Threads REQUIRED)
target_link_libraries(gsr_core PUBLIC Threads::Threads)

if(ANDROID)
    find_library(ANDROID_LOG_LIB log)
    target_link_libraries(gsr_core PUBLIC ${ANDROID_LOG_LIB})
endif()

# ------------------------------------------------------------------------------
# GoldSrc Asset Format Parsers (BSP30, WAD3, MDL10, TGA, Open-Source Test Map)
# ------------------------------------------------------------------------------
add_library(gsr_formats STATIC
    engine/formats/src/bsp30.cpp
    engine/formats/src/bsp30_parse.cpp
    engine/formats/src/bsp30_decals.cpp
    engine/formats/src/bsp30_lighting.cpp
    engine/formats/src/bsp30_pvs.cpp
    engine/formats/src/wad3.cpp
    engine/formats/src/mdl10.cpp
    engine/formats/src/mdl10_anim.cpp
    engine/formats/src/spr.cpp
    engine/formats/src/tga.cpp
    engine/formats/src/goldsrc_aux.cpp
    engine/formats/src/vgui_resources.cpp
    engine/formats/src/rt_scene_extract.cpp
    engine/formats/src/test_map_gen.cpp
)
target_include_directories(gsr_formats PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/formats/include
)
target_link_libraries(gsr_formats PUBLIC gsr_core)
gsr_apply_warnings(gsr_formats)

# ------------------------------------------------------------------------------
# GoldSrc Physics & BSP Hull Collision (pm_shared)
# ------------------------------------------------------------------------------
add_library(gsr_physics STATIC
    engine/physics/src/bsp_collision.cpp
    engine/physics/src/player_move.cpp
    engine/physics/src/sv_physics.cpp
)
target_include_directories(gsr_physics PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/physics/include
)
target_link_libraries(gsr_physics PUBLIC gsr_core gsr_formats)
gsr_apply_warnings(gsr_physics)

# ------------------------------------------------------------------------------
# Low-Latency 3D Spatial Audio Engine (WAV + cue loops, AAudio / WaveOut / ALSA)
# ------------------------------------------------------------------------------
add_library(gsr_audio STATIC
    engine/audio/src/wav.cpp
    engine/audio/src/audio_dsp.cpp
    engine/audio/src/mp3_decode.cpp
    engine/audio/src/audio_engine.cpp
    engine/audio/src/audio_capture_desktop.cpp
)
target_include_directories(gsr_audio PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/audio/include
)
target_link_libraries(gsr_audio PUBLIC gsr_core)
if(ANDROID)
    find_library(ANDROID_AAUDIO_LIB aaudio)
    find_library(ANDROID_MEDIANDK_LIB mediandk)
    target_link_libraries(gsr_audio PRIVATE ${ANDROID_AAUDIO_LIB} ${ANDROID_MEDIANDK_LIB})
elseif(WIN32)
    target_link_libraries(gsr_audio PRIVATE winmm msacm32)
elseif(APPLE)
    target_link_libraries(gsr_audio PRIVATE "-framework AudioToolbox" "-framework CoreFoundation")
elseif(UNIX AND NOT APPLE)
    target_link_libraries(gsr_audio PRIVATE ${CMAKE_DL_LIBS})
endif()
gsr_apply_warnings(gsr_audio)

# ------------------------------------------------------------------------------
# Shared AI Core (NavGraph, Perception, Human Motor, Utility AI, Squad Blackboard)
# ------------------------------------------------------------------------------
add_library(gsr_ai STATIC
    engine/ai/src/personality.cpp
    engine/ai/src/nav_graph.cpp
    engine/ai/src/nav_graph_query.cpp
    engine/ai/src/perception.cpp
    engine/ai/src/human_motor.cpp
    engine/ai/src/utility_ai.cpp
    engine/ai/src/squad_blackboard.cpp
    engine/ai/src/ai_agent.cpp
    engine/ai/src/cs_tactical_adapter.cpp
    engine/ai/src/dm_arena_adapter.cpp
)
target_include_directories(gsr_ai PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/ai/include
)
target_link_libraries(gsr_ai PUBLIC gsr_core gsr_formats gsr_physics)
gsr_apply_warnings(gsr_ai)

# ------------------------------------------------------------------------------
# Interactive GoldSrc World Entity Simulation (Doors, Buttons, Triggers, Lightstyles)
# ------------------------------------------------------------------------------
add_library(gsr_world STATIC
    engine/world/src/world_simulation.cpp
    engine/world/src/world_sim_interaction.cpp
    engine/world/src/world_sim_npcs.cpp
    engine/world/src/world_sim_state.cpp
    engine/world/src/world_sim_restore.cpp
    engine/world/src/world_sim_load.cpp
    engine/world/src/world_sim_load_brushes.cpp
    engine/world/src/world_sim_doors.cpp
    engine/world/src/world_sim_trains.cpp
    engine/world/src/world_sim_bosses.cpp
    engine/world/src/world_sim_brains.cpp
    engine/world/src/world_sim_places.cpp
    engine/world/src/world_sim_soldiers.cpp
    engine/world/src/world_sim_monsters.cpp
    engine/world/src/world_sim_pushables.cpp
    engine/world/src/world_sim_scripts.cpp
    engine/world/src/world_sim_paths.cpp
    engine/world/src/world_sim_water.cpp
    engine/world/src/world_sim_zones.cpp
    engine/world/src/world_sim_flyers.cpp
    engine/world/src/world_sim_effects.cpp
    engine/world/src/world_sim_transitions.cpp
    engine/world/src/world_sim_triggers.cpp
    engine/world/src/world_sim_vehicles.cpp
    engine/world/src/world_sim_story.cpp
    engine/world/src/world_sim_scenery.cpp
    engine/world/src/weapons.cpp
    engine/world/src/cs_spread.cpp
    engine/world/src/mod_weapons.cpp
    engine/world/src/mod_weapons_cstrike.cpp
    engine/world/src/mod_weapons_discover.cpp
    engine/world/src/weapon_anim.cpp
    engine/world/src/cs_match.cpp
    engine/world/src/cs_match_nav.cpp
    engine/world/src/cs_match_dm.cpp
    engine/world/src/hl1_dm_bot_weapons.cpp
    engine/world/src/cs_match_objectives.cpp
    engine/world/src/cs_match_bots.cpp
    engine/world/src/cs_match_bot_senses.cpp
    engine/world/src/cs_match_bot_engage.cpp
    engine/world/src/cs_match_bot_decisions.cpp
    engine/world/src/cs_match_bot_ballistics.cpp
    engine/world/src/cs_match_bot_combat.cpp
    engine/world/src/cs_match_tactical.cpp
    engine/world/src/cs_match_bot_locomotion.cpp
    engine/world/src/cs_match_bot_physics.cpp
    engine/world/src/cs_match_bot_puppeteer.cpp
)
target_include_directories(gsr_world PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/world/include
)
target_link_libraries(gsr_world PUBLIC gsr_core gsr_formats gsr_physics gsr_ai)
gsr_apply_warnings(gsr_world)

# ------------------------------------------------------------------------------
# Networking & Multiplayer (UDP Sockets, NetChannel, Listen/Dedicated Server, Client)
# ------------------------------------------------------------------------------
add_library(gsr_net STATIC
    engine/net/src/udp_socket.cpp
    engine/net/src/netchan.cpp
    engine/net/src/relay_server.cpp
    engine/net/src/server.cpp
    engine/net/src/server_gameplay.cpp
    engine/net/src/server_cs_rules.cpp
    engine/net/src/server_projectiles.cpp
    engine/net/src/client.cpp
    engine/net/src/client_transfer_relay.cpp
    engine/net/src/server_list_store.cpp
)
target_include_directories(gsr_net PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/net/include
)
target_link_libraries(gsr_net PUBLIC gsr_core gsr_formats gsr_physics gsr_world)
if(WIN32)
    target_link_libraries(gsr_net PRIVATE ws2_32 bcrypt)
endif()
gsr_apply_warnings(gsr_net)

# ------------------------------------------------------------------------------
# GoldSrc C-ABI Compatibility Bridge (hl.dll / client.dll / libhl.so / libclient.so)
# ------------------------------------------------------------------------------
add_library(gsr_compat STATIC
    engine/compat/src/server_bridge.cpp
    engine/compat/src/client_bridge.cpp
)
target_include_directories(gsr_compat PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/compat/include
)
target_link_libraries(gsr_compat PUBLIC gsr_core)
if(UNIX AND NOT APPLE)
    target_link_libraries(gsr_compat PRIVATE ${CMAKE_DL_LIBS})
endif()
gsr_apply_warnings(gsr_compat)

# ------------------------------------------------------------------------------
# 2D Orthographic HUD, Bitmap Font & GoldSrc hud.txt Renderer
# ------------------------------------------------------------------------------
add_library(gsr_ui STATIC
    engine/ui/src/ui_font.cpp
    engine/ui/src/ui_widgets.cpp
    engine/ui/src/hud_renderer.cpp
    engine/ui/src/hud_goldsrc.cpp
    engine/ui/src/hud_hl1_weapons.cpp
    engine/ui/src/hud_menus.cpp
    engine/ui/src/multiplayer_dialogs.cpp
    engine/ui/src/vgui_options_menus.cpp
    engine/ui/src/rt_options_model.cpp
)
target_include_directories(gsr_ui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/ui/include
)
target_link_libraries(gsr_ui PUBLIC gsr_core gsr_formats gsr_net)
gsr_apply_warnings(gsr_ui)

# ------------------------------------------------------------------------------
# Thin Modern RHI (Vulkan 1.1+ via volk + Headless Null Backend)
# ------------------------------------------------------------------------------
set(GSR_RHI_SOURCES
    engine/rhi/src/rhi_factory.cpp
    engine/rhi/src/upscalers/streamline_adapter.cpp
    engine/rhi/src/upscalers/fidelityfx_adapter.cpp
    engine/rhi/src/upscalers/upscaler_registry.cpp
    engine/rhi/src/null/null_device.cpp
    engine/rhi/src/vulkan/vk_device.cpp
    engine/rhi/src/vulkan/vk_scene_uploads.cpp
    engine/rhi/src/vulkan/vk_resources.cpp
    engine/rhi/src/vulkan/vk_pipelines.cpp
    engine/rhi/src/vulkan/vk_frame_record.cpp
    engine/rhi/src/vulkan/vk_rt_accel.cpp
    engine/rhi/src/vulkan/vk_rt_buffers.cpp
    engine/rhi/src/vulkan/vk_rt_gbuffer.cpp
    engine/rhi/src/vulkan/vk_rt_gbuffer_pass.cpp
    engine/rhi/src/vulkan/vk_rt_pipelines.cpp
    engine/rhi/src/dx12/dx12_device.cpp
    engine/rhi/src/dx12/dx12_pipelines.cpp
    engine/rhi/src/dx12/dx12_resources.cpp
    engine/rhi/src/dx12/dx12_frame_record.cpp
    engine/rhi/src/dx12/dx12_rt_accel.cpp
    engine/rhi/src/dx12/dx12_rt_gbuffer.cpp
)
if(APPLE)
    list(APPEND GSR_RHI_SOURCES
        engine/rhi/src/metal/metal_device.mm
        engine/rhi/src/metal/metal_pipelines.mm
        engine/rhi/src/metal/metal_frame_record.mm
        engine/rhi/src/metal/metal_rt_context.mm
    )
else()
    list(APPEND GSR_RHI_SOURCES engine/rhi/src/metal/metal_stub.cpp)
endif()
add_library(gsr_rhi STATIC ${GSR_RHI_SOURCES})
target_include_directories(gsr_rhi PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/rhi/include
)
target_include_directories(gsr_rhi PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/rhi/src
    ${GSR_SHADER_GEN_DIR}
)
target_link_libraries(gsr_rhi PUBLIC gsr_core)
gsr_apply_warnings(gsr_rhi)

if(GSR_HAS_COMPILED_SHADERS)
    add_dependencies(gsr_rhi gsr_shaders)
    target_compile_definitions(gsr_rhi PRIVATE GSR_HAS_SHADERS=1)
else()
    target_compile_definitions(gsr_rhi PRIVATE GSR_HAS_SHADERS=0)
endif()
if(GSR_HAS_VK_RT_SHADERS)
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_VK_RT_SHADERS=1)
else()
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_VK_RT_SHADERS=0)
endif()
if(GSR_HAS_DXIL_SHADERS)
    add_dependencies(gsr_rhi gsr_dxil_shaders)
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_DXIL_SHADERS=1)
else()
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_DXIL_SHADERS=0)
endif()

if(GSR_HAS_VULKAN_SDK)
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_VULKAN=1)
    target_link_libraries(gsr_rhi PRIVATE volk Vulkan::Headers)
    if(WIN32)
        target_compile_definitions(gsr_rhi PRIVATE VK_USE_PLATFORM_WIN32_KHR=1 NOMINMAX WIN32_LEAN_AND_MEAN)
    elseif(ANDROID)
        target_compile_definitions(gsr_rhi PRIVATE VK_USE_PLATFORM_ANDROID_KHR=1)
    elseif(GSR_HAS_X11)
        target_compile_definitions(gsr_rhi PRIVATE VK_USE_PLATFORM_XLIB_KHR=1 GSR_HAS_X11=1)
        target_link_libraries(gsr_rhi PRIVATE ${X11_LIBRARIES})
        target_include_directories(gsr_rhi PRIVATE ${X11_INCLUDE_DIR})
    endif()
else()
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_VULKAN=0)
endif()

if(WIN32)
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_DX12=1)
    target_link_libraries(gsr_rhi PRIVATE d3d12 dxgi d3dcompiler version)
else()
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_DX12=0)
endif()

if(APPLE)
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_METAL=1)
    set_source_files_properties(
        engine/rhi/src/metal/metal_device.mm
        engine/rhi/src/metal/metal_pipelines.mm
        engine/rhi/src/metal/metal_frame_record.mm
        engine/rhi/src/metal/metal_rt_context.mm
        PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
    )
    target_link_libraries(gsr_rhi PRIVATE "-framework Metal" "-framework QuartzCore" "-framework Cocoa" "-framework Foundation")
else()
    target_compile_definitions(gsr_rhi PUBLIC GSR_HAS_METAL=0)
endif()

# ------------------------------------------------------------------------------
# Engine Runtime Orchestrator
# ------------------------------------------------------------------------------
add_library(gsr_runtime STATIC
    engine/runtime/src/engine.cpp
    engine/runtime/src/engine_commands.cpp
    engine/runtime/src/engine_cs_commands.cpp
    engine/runtime/src/engine_cs_rounds.cpp
    engine/runtime/src/engine_guest_rules.cpp
    engine/runtime/src/engine_keybinds.cpp
    engine/runtime/src/engine_world_load.cpp
    engine/runtime/src/engine_world_assets.cpp
    engine/runtime/src/engine_lighting_fx.cpp
    engine/runtime/src/engine_story.cpp
    engine/runtime/src/engine_audio_ui.cpp
    engine/runtime/src/engine_combat.cpp
    engine/runtime/src/engine_combat_damage.cpp
    engine/runtime/src/engine_ballistics.cpp
    engine/runtime/src/engine_net_diag.cpp
    engine/runtime/src/engine_other_players.cpp
    engine/runtime/src/engine_remote_mdl_cache.cpp
    engine/runtime/src/engine_remote_models.cpp
    engine/runtime/src/engine_npc_fx.cpp
    engine/runtime/src/npc_animation.cpp
    engine/runtime/src/engine_frame.cpp
    engine/runtime/src/engine_render.cpp
    engine/runtime/src/engine_rt_scene.cpp
    engine/runtime/src/engine_ai_studio.cpp
    engine/runtime/src/engine_bot_debug.cpp
    engine/runtime/src/engine_vgui_menus.cpp
    engine/runtime/src/engine_viewmodel.cpp
    engine/runtime/src/dialog_controller.cpp
    engine/runtime/src/engine_mp_features.cpp
)
target_include_directories(gsr_runtime PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/runtime/include
)
target_link_libraries(gsr_runtime PUBLIC gsr_core gsr_rhi gsr_formats gsr_physics gsr_audio gsr_world gsr_net gsr_ui gsr_compat)
gsr_apply_warnings(gsr_runtime)

# ------------------------------------------------------------------------------
# Desktop Launcher (Win32 / Linux X11 + Headless CLI) & Test Map Exporter
# ------------------------------------------------------------------------------
if(GSR_BUILD_DESKTOP)
    add_executable(gsr_export_testmap
        tools/export_testmap.cpp
    )
    target_link_libraries(gsr_export_testmap PRIVATE gsr_formats)
    gsr_apply_warnings(gsr_export_testmap)

    add_executable(gsr_relay
        tools/gsr_relay.cpp
    )
    target_link_libraries(gsr_relay PRIVATE gsr_net)
    gsr_apply_warnings(gsr_relay)

    # Plays the engine for goldsrc-gym through shared memory
    add_library(gsr_qa_session STATIC tools/qa_worker/qa_session.cpp)
    target_include_directories(gsr_qa_session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/tools/qa_worker)
    target_link_libraries(gsr_qa_session PUBLIC gsr_runtime)
    gsr_apply_warnings(gsr_qa_session)
    add_executable(gsr_qa_worker tools/qa_worker/main.cpp)
    target_link_libraries(gsr_qa_worker PRIVATE gsr_qa_session)
    if(UNIX AND NOT APPLE)
        target_link_libraries(gsr_qa_worker PRIVATE rt)
    endif()
    gsr_apply_warnings(gsr_qa_worker)

    if(APPLE)
        add_executable(goldsrc_reborn
            platform/desktop/main_macos.mm
            platform/desktop/macos_menu.mm
        )
        set_source_files_properties(
            platform/desktop/main_macos.mm
            platform/desktop/macos_menu.mm
            PROPERTIES COMPILE_OPTIONS "-fobjc-arc"
        )
        target_link_libraries(goldsrc_reborn PRIVATE gsr_runtime "-framework Cocoa" "-framework QuartzCore" "-framework Metal" "-framework Foundation")
    else()
        set(GSR_DESKTOP_HOST_SOURCES
            platform/desktop/main.cpp
            platform/desktop/desktop_menu.cpp
            platform/desktop/desktop_menu_actions.cpp
            platform/desktop/platform_win32.cpp
            platform/desktop/platform_x11.cpp
            platform/desktop/play_recorder.cpp
            platform/desktop/replay_playback.cpp
        )
        add_executable(goldsrc_reborn
            ${GSR_DESKTOP_HOST_SOURCES}
        )
        target_link_libraries(goldsrc_reborn PRIVATE gsr_runtime)
    endif()
    gsr_apply_warnings(goldsrc_reborn)
    if(WIN32)
        target_compile_definitions(goldsrc_reborn PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(goldsrc_reborn PRIVATE user32 gdi32 shell32 ole32)
    elseif(GSR_HAS_X11)
        target_compile_definitions(goldsrc_reborn PRIVATE GSR_HAS_X11=1)
        target_link_libraries(goldsrc_reborn PRIVATE ${X11_LIBRARIES})
        target_include_directories(goldsrc_reborn PRIVATE ${X11_INCLUDE_DIR})
    endif()

    if(APPLE)
        add_library(gsr_engine_ffi SHARED
            engine/runtime/src/engine_ffi.cpp
        )
    else()
        add_library(gsr_engine_ffi SHARED
            engine/runtime/src/engine_ffi.cpp
            ${GSR_DESKTOP_HOST_SOURCES}
        )
        target_compile_definitions(gsr_engine_ffi PRIVATE GSR_FFI_LIBRARY=1)
    endif()
    target_compile_definitions(gsr_engine_ffi PRIVATE GSR_FFI_EXPORTS=1)
    target_link_libraries(gsr_engine_ffi PRIVATE gsr_runtime)
    gsr_apply_warnings(gsr_engine_ffi)
    if(WIN32)
        target_compile_definitions(gsr_engine_ffi PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(gsr_engine_ffi PRIVATE user32 gdi32 shell32 ole32)
    elseif(GSR_HAS_X11)
        target_compile_definitions(gsr_engine_ffi PRIVATE GSR_HAS_X11=1)
        target_link_libraries(gsr_engine_ffi PRIVATE ${X11_LIBRARIES})
        target_include_directories(gsr_engine_ffi PRIVATE ${X11_INCLUDE_DIR})
    endif()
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

    # Clean-room synthetic GoldSrc server + client shared library for C-ABI bridge verification
    add_library(gsr_test_game SHARED
        tests/test_game_dll.cpp
    )
    target_include_directories(gsr_test_game PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/engine/compat/include
    )
    gsr_apply_warnings(gsr_test_game)

    add_executable(gsr_core_tests
        tests/test_main.cpp
        tests/test_core_formats.cpp
        tests/test_core_formats_contracts.cpp
        tests/test_fastdl.cpp
        tests/test_world_physics.cpp
        tests/test_world_physics_campaign.cpp
        tests/test_blocked_doors.cpp
        tests/test_campaign_bosses.cpp
        tests/test_campaign_monsters.cpp
        tests/test_campaign_scripts.cpp
        tests/test_campaign_paths.cpp
        tests/test_campaign_flyers.cpp
        tests/test_campaign_effects.cpp
        tests/test_campaign_transitions.cpp
        tests/test_crates.cpp
        tests/test_campaign_triggers.cpp
        tests/test_campaign_movers.cpp
        tests/test_campaign_hazards.cpp
        tests/test_campaign_trains.cpp
        tests/test_tram_ride.cpp
        tests/test_original_movement.cpp
        tests/test_campaign_turrets.cpp
        tests/test_campaign_characters.cpp
        tests/test_campaign_places.cpp
        tests/test_campaign_story.cpp
        tests/test_campaign_titles.cpp
        tests/test_map_decals.cpp
        tests/test_campaign_scenery.cpp
        tests/test_campaign_delays.cpp
        tests/test_campaign_items.cpp
        tests/test_weapon_anim.cpp
        tests/test_weapon_spread.cpp
        tests/test_multiplayer_ui.cpp
        tests/test_multiplayer_ui_regressions.cpp
        tests/test_net_hardening.cpp
        tests/test_join_server.cpp
        tests/test_jump_pads.cpp
        tests/test_other_players.cpp
        tests/test_cs_rounds.cpp
        tests/test_saved_games.cpp
        tests/test_npc_animation.cpp
        tests/test_soldiers.cpp
        tests/test_npc_brain.cpp
        tests/test_water_and_belts.cpp
        tests/test_guest_rules.cpp
        tests/test_console_key.cpp
        tests/test_ai_bots.cpp
        tests/test_bot_senses.cpp
        tests/test_ai_bots_tactical.cpp
        tests/test_ai_bots_physics.cpp
        tests/test_cs_tactical.cpp
        tests/test_vehicles_and_gunplay.cpp
        tests/test_renderer_lighting.cpp
        tests/test_audio_and_console.cpp
        tests/test_rt_foundation.cpp
        tests/test_hl1_dm_track4.cpp
        tests/test_hud_vgui.cpp
        tests/test_gameplay_ai_ui.cpp
        tests/test_desktop_menu.cpp
    )
    target_link_libraries(gsr_core_tests PRIVATE gsr_runtime)
    if(GSR_BUILD_DESKTOP AND NOT APPLE)
        # Drive the real Windows/Linux in-game menu controller headlessly
        target_sources(gsr_core_tests PRIVATE
            platform/desktop/desktop_menu.cpp
            platform/desktop/desktop_menu_actions.cpp
        )
        target_include_directories(gsr_core_tests PRIVATE platform/desktop)
        target_compile_definitions(gsr_core_tests PRIVATE GSR_TEST_DESKTOP_MENU=1)
        if(WIN32)
            target_compile_definitions(gsr_core_tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
            target_link_libraries(gsr_core_tests PRIVATE user32 shell32)
        elseif(GSR_HAS_X11)
            target_compile_definitions(gsr_core_tests PRIVATE GSR_HAS_X11=1)
        endif()
    endif()
    if(GSR_BUILD_DESKTOP)
        target_link_libraries(gsr_core_tests PRIVATE gsr_engine_ffi)
        target_compile_definitions(gsr_core_tests PRIVATE GSR_HAS_ENGINE_FFI=1)
    endif()
    add_dependencies(gsr_core_tests gsr_test_game)
    target_compile_definitions(gsr_core_tests PRIVATE
        GSR_TEST_GAME_LIB_PATH="$<TARGET_FILE:gsr_test_game>"
    )
    gsr_apply_warnings(gsr_core_tests)
    if(GSR_BUILD_DESKTOP)
        add_executable(gsr_qa_tests tests/test_qa_session.cpp platform/desktop/play_recorder.cpp platform/desktop/replay_playback.cpp)
        target_include_directories(gsr_qa_tests PRIVATE platform/desktop)
        target_link_libraries(gsr_qa_tests PRIVATE gsr_qa_session)
        gsr_apply_warnings(gsr_qa_tests)
        add_test(NAME gsr_tests_qa_session COMMAND gsr_qa_tests)
    endif()
    add_test(NAME gsr_tests_core_formats   COMMAND gsr_core_tests --suite=core_formats)
    add_test(NAME gsr_tests_world_physics  COMMAND gsr_core_tests --suite=world_physics)
    add_test(NAME gsr_tests_multiplayer_ui COMMAND gsr_core_tests --suite=multiplayer_ui)
    add_test(NAME gsr_tests_ai_bots        COMMAND gsr_core_tests --suite=ai_bots)
endif()
