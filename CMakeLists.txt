cmake_minimum_required(VERSION 3.24)

project(PRISM
    VERSION 1.0.0
    DESCRIPTION "Native C++20 desktop application that converts videos into detailed, coloured ASCII art"
    LANGUAGES C CXX
)

# ------------------------------------------------------------------------------
# Global C++20 & Build Options
# ------------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(PRISM_BUILD_TESTS "Build PRISM unit test suite" ON)
option(PRISM_BUILD_BENCHMARKS "Build PRISM performance benchmark suite" ON)
option(PRISM_AUTO_FETCH_FFMPEG "Automatically download prebuilt FFmpeg dev archive on Windows if not found" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Enable multi-config Debug/Release support cleanly for single-config generators too
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Choose the type of build (Debug Release RelWithDebInfo MinSizeRel)." FORCE)
endif()

# ------------------------------------------------------------------------------
# Compiler Warnings Helper
# ------------------------------------------------------------------------------
function(prism_apply_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
        target_compile_definitions(${target_name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target_name} PRIVATE -Wall -Wextra -Wpedantic)
        if(WIN32)
            target_compile_definitions(${target_name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
    endif()
endfunction()

function(prism_apply_exe_link_options target_name)
    if(MINGW)
        target_link_options(${target_name} PRIVATE
            -static-libgcc
            -static-libstdc++
        )
        target_link_libraries(${target_name} PRIVATE
            -Wl,-Bstatic -lstdc++ -lwinpthread -Wl,-Bdynamic
        )
    endif()
endfunction()

# ------------------------------------------------------------------------------
# Dependencies (FetchContent with find_package override support for vcpkg/system)
# ------------------------------------------------------------------------------
include(FetchContent)

find_package(OpenGL REQUIRED)

# 1. GLFW
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
    FIND_PACKAGE_ARGS NAMES glfw3
)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(glfw)

# 2. GLAD (OpenGL 4.6 Core)
FetchContent_Declare(
    glad
    GIT_REPOSITORY https://github.com/Dav1dde/glad.git
    GIT_TAG        v2.0.8
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  cmake
)
FetchContent_MakeAvailable(glad)
if(NOT TARGET glad_gl_core_46)
    glad_add_library(glad_gl_core_46 STATIC API gl:core=4.6)
endif()

# 3. Dear ImGui (docking branch)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.8-docking
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(imgui)

add_library(prism_imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
)
target_include_directories(prism_imgui PUBLIC
    "${imgui_SOURCE_DIR}"
    "${imgui_SOURCE_DIR}/backends"
)
target_link_libraries(prism_imgui PUBLIC glfw OpenGL::GL)

# 4. nlohmann/json
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
    FIND_PACKAGE_ARGS NAMES nlohmann_json
)
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

# 5. FFmpeg (prefer user-provided FFMPEG_ROOT / vcpkg / system; auto-fetch on Windows if missing)
find_package(FFmpeg QUIET COMPONENTS avformat avcodec avutil swscale swresample)
if(NOT FFmpeg_FOUND AND WIN32 AND PRISM_AUTO_FETCH_FFMPEG)
    message(STATUS "FFmpeg not found locally; fetching pinned FFmpeg 8.1.4 Win64 GPL shared dev archive...")
    FetchContent_Declare(
        ffmpeg
        URL https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/autobuild-2026-12-07-13-42/ffmpeg-n8.1.4-4-g49be4137df-win64-gpl-shared-8.1.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(ffmpeg)
    find_package(FFmpeg REQUIRED COMPONENTS avformat avcodec avutil swscale swresample)
elseif(NOT FFmpeg_FOUND)
    find_package(FFmpeg REQUIRED COMPONENTS avformat avcodec avutil swscale swresample)
endif()

# ------------------------------------------------------------------------------
# Modular PRISM Libraries
# ------------------------------------------------------------------------------

# utils/
add_library(prism_utils STATIC
    utils/Log.cpp
    utils/Paths.cpp
)
target_include_directories(prism_utils PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(WIN32)
    target_link_libraries(prism_utils PUBLIC psapi)
endif()
prism_apply_warnings(prism_utils)

# core/
add_library(prism_core STATIC
    core/Config.cpp
)
target_include_directories(prism_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism_core PUBLIC prism_utils nlohmann_json::nlohmann_json)
prism_apply_warnings(prism_core)

# effects/
add_library(prism_effects STATIC
    effects/ColorGradeEffect.cpp
    effects/EffectChain.cpp
    effects/StylizedEffect.cpp
)
target_include_directories(prism_effects PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism_effects PUBLIC prism_core prism_utils)
prism_apply_warnings(prism_effects)

# export/
add_library(prism_export STATIC
    export/AsciiExporter.cpp
    export/ExportManager.cpp
    export/MediaEncoder.cpp
)
target_include_directories(prism_export PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism_export PUBLIC prism_core prism_utils prism_video prism_rendering FFmpeg::FFmpeg)
prism_apply_warnings(prism_export)

# video/
add_library(prism_video STATIC
    video/AsyncVideoPlayer.cpp
    video/VideoDecoder.cpp
)
target_include_directories(prism_video PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism_video PUBLIC prism_core prism_utils FFmpeg::FFmpeg)
prism_apply_warnings(prism_video)

# rendering/ (strictly independent of UI and GLFW)
add_library(prism_rendering STATIC
    rendering/AsciiRenderer.cpp
    rendering/Framebuffer.cpp
    rendering/GlyphAtlas.cpp
    rendering/Renderer.cpp
    rendering/Shader.cpp
    rendering/Texture2D.cpp
)
target_include_directories(prism_rendering PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism_rendering PUBLIC prism_core prism_utils glad_gl_core_46 OpenGL::GL)
if(WIN32)
    target_link_libraries(prism_rendering PRIVATE gdi32)
elseif(UNIX AND NOT APPLE)
    find_package(Freetype QUIET)
    if(Freetype_FOUND)
        target_link_libraries(prism_rendering PRIVATE Freetype::Freetype)
        target_compile_definitions(prism_rendering PRIVATE PRISM_HAS_FREETYPE=1)
    endif()
endif()
prism_apply_warnings(prism_rendering)

# ui/ (strictly independent of rendering/)
add_library(prism_ui STATIC
    ui/ImGuiLayer.cpp
    ui/MainWindow.cpp
)
target_include_directories(prism_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism_ui PUBLIC prism_core prism_utils prism_imgui glfw)
if(WIN32)
    target_link_libraries(prism_ui PRIVATE comdlg32 ole32 uuid)
endif()
prism_apply_warnings(prism_ui)

# ------------------------------------------------------------------------------
# Main Desktop Executable: app/
# ------------------------------------------------------------------------------
if(MINGW AND CMAKE_RC_COMPILER)
    set(PRISM_RC_OBJ "${CMAKE_CURRENT_BINARY_DIR}/prism_res.obj")
    add_custom_command(
        OUTPUT "${PRISM_RC_OBJ}"
        COMMAND "${CMAKE_RC_COMPILER}" -O coff -i "app/prism.rc" -o "${PRISM_RC_OBJ}"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app/prism.rc" "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/prism.ico"
        COMMENT "Compiling Windows icon and version resource"
    )
    add_executable(prism
        app/main.cpp
        app/Application.cpp
        app/Window.cpp
        "${PRISM_RC_OBJ}"
    )
elseif(WIN32)
    add_executable(prism
        app/main.cpp
        app/Application.cpp
        app/Window.cpp
        app/prism.rc
    )
    set_source_files_properties(app/prism.rc PROPERTIES
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}"
    )
else()
    add_executable(prism
        app/main.cpp
        app/Application.cpp
        app/Window.cpp
    )
endif()
target_include_directories(prism PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(prism PRIVATE
    prism_core
    prism_utils
    prism_effects
    prism_export
    prism_video
    prism_rendering
    prism_ui
    glad_gl_core_46
    glfw
)
if(WIN32)
    target_link_libraries(prism PRIVATE dwmapi)
endif()
prism_apply_warnings(prism)
prism_apply_exe_link_options(prism)

set_target_properties(prism PROPERTIES
    OUTPUT_NAME "prism"
    WIN32_EXECUTABLE $<BOOL:$<CONFIG:Release>>
)
if(MSVC)
    target_link_options(prism PRIVATE $<$<CONFIG:Release>:/ENTRY:mainCRTStartup>)
endif()

# Copy runtime assets & FFmpeg DLLs alongside target binary
function(prism_bundle_runtime target_name)
    if(NOT TARGET prism_sync_assets_shared)
        add_custom_target(prism_sync_assets_shared ALL
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                "$<TARGET_FILE_DIR:${target_name}>/assets"
            COMMENT "Syncing PRISM assets to $<TARGET_FILE_DIR:${target_name}>/assets"
        )
    endif()
    add_dependencies(${target_name} prism_sync_assets_shared)

    if(WIN32 AND FFmpeg_RUNTIME_DLLS)
        add_custom_command(TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${FFmpeg_RUNTIME_DLLS}
                "$<TARGET_FILE_DIR:${target_name}>"
            COMMENT "Copying FFmpeg runtime DLLs to $<TARGET_FILE_DIR:${target_name}>"
        )
    endif()
endfunction()

prism_bundle_runtime(prism)

# ------------------------------------------------------------------------------
# Install & Portable Windows Release Packaging (CPack ZIP)
# ------------------------------------------------------------------------------
install(TARGETS prism RUNTIME DESTINATION ".")
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets" DESTINATION ".")
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_LICENSES.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/README.md"
    DESTINATION "."
)
if(WIN32 AND FFmpeg_RUNTIME_DLLS)
    install(FILES ${FFmpeg_RUNTIME_DLLS} DESTINATION ".")
endif()

set(CPACK_PACKAGE_NAME "PRISM")
set(CPACK_PACKAGE_VENDOR "PRISM Contributors")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "PRISM - Local Video to ASCII Studio")
set(CPACK_GENERATOR "ZIP")
set(CPACK_PACKAGE_FILE_NAME "PRISM-${PROJECT_VERSION}-win64-portable")
include(CPack)

# ------------------------------------------------------------------------------
# Automated Tests: tests/
# ------------------------------------------------------------------------------
if(PRISM_BUILD_TESTS)
    include(CTest)
    # Allow older third-party CMakeLists (e.g. doctest v2.4.11) on CMake 4.x
    if(NOT DEFINED CMAKE_POLICY_VERSION_MINIMUM)
        set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
    endif()
    FetchContent_Declare(
        doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.4.11
        GIT_SHALLOW    TRUE
        FIND_PACKAGE_ARGS NAMES doctest
    )
    set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(doctest)

    add_executable(prism_tests
        tests/PrismFoundationTests.cpp
    )
    target_include_directories(prism_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(prism_tests PRIVATE
        prism_core
        prism_utils
        prism_effects
        prism_export
        prism_video
        prism_rendering
        glad_gl_core_46
        glfw
        doctest::doctest
    )
    prism_apply_warnings(prism_tests)
    prism_apply_exe_link_options(prism_tests)
    prism_bundle_runtime(prism_tests)

    add_test(NAME prism_foundation_tests COMMAND prism_tests)
endif()

if(PRISM_BUILD_BENCHMARKS)
    add_executable(prism_bench
        benchmarks/PrismBenchmark.cpp
    )
    target_include_directories(prism_bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(prism_bench PRIVATE
        prism_core
        prism_utils
        prism_effects
        prism_export
        prism_video
        prism_rendering
        glad_gl_core_46
        glfw
        FFmpeg::FFmpeg
    )
    prism_apply_warnings(prism_bench)
    prism_apply_exe_link_options(prism_bench)
    prism_bundle_runtime(prism_bench)
endif()
