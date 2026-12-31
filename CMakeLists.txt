cmake_minimum_required(VERSION 3.25)
# macOS: what players run (the runtime) is built for macOS 10.15, the oldest
# macOS a Vulkan 1.3 MoltenVK runs on; so runtime code avoids std::format,
# which Apple's libc++ only has from 13.3. The developer tools (qilin, the
# tests) need 13.3 and are built for it.
# iPadOS and iOS (-DCMAKE_SYSTEM_NAME=iOS, tools/player-kit/ios.cmake): iOS
# 16, the oldest the iOS kit is built for (docs/platforms.md, the iPad).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 16.0 CACHE STRING "oldest iOS the runtime runs on")
endif()
if(APPLE AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 10.15 CACHE STRING "oldest macOS the runtime runs on")
endif()
# The single source of the version number (see CHANGELOG.md for the scheme).
project(WiiFitQilinRecomp VERSION 0.4.0 LANGUAGES C CXX)

# ---- Language: C++23 everywhere (recompiler, runtime, generated code) ----
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++ modules anywhere: without this, Ninja builds scan every C++ source
# for them with clang-scan-deps, which zig's Clang (the Linux download's
# compiler, and a Windows PC's without LLVM) doesn't have.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Minimum compilers for the C++23 language and library features we use:
# GCC 14, Clang 19, Xcode 16 (AppleClang 16), Visual Studio 2022 17.10
# (std::expected, std::print, std::ranges, std::string::contains).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    message(FATAL_ERROR "GCC ${CMAKE_CXX_COMPILER_VERSION} is too old: C++23 <print> needs GCC 14 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 19)
    # Clang 18 lacks the C++20 concepts level libstdc++ requires for std::expected.
    message(FATAL_ERROR "Clang ${CMAKE_CXX_COMPILER_VERSION} is too old: needs Clang 19 or newer")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16)
    message(FATAL_ERROR "AppleClang ${CMAKE_CXX_COMPILER_VERSION} is too old: needs Xcode 16 or newer")
elseif(MSVC AND MSVC_VERSION LESS 1940)
    message(FATAL_ERROR "MSVC ${MSVC_VERSION} is too old: needs Visual Studio 2022 17.10 or newer")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "64-bit hosts only (see docs/roadmap-and-design-targets.md)")
endif()

option(QILIN_WERROR "Treat warnings in our own code as errors" OFF)
# Symbols for FIT_PROFILE's report on Windows (tools/analysis/profile_report.py): with MSVC,
# everything is compiled with /Zi and linked with /DEBUG, beside the executable's PDB. /OPT:REF
# and /OPT:ICF, which /DEBUG would turn off, are kept, so the code is the release build's. Off:
# the builds that are shipped have none.
option(QILIN_PROFILE_SYMBOLS "MSVC: a PDB for the profiler's report (/Zi, /DEBUG; the same code)" OFF)
if(MSVC AND QILIN_PROFILE_SYMBOLS)
    add_compile_options(/Zi)
    add_link_options(/DEBUG /OPT:REF /OPT:ICF)
endif()
# iPadOS and iOS: the game's runtime only (the iOS kit), for a device or the
# Simulator, as Toy Commander's. QILIN_IOS is defined for every compile: the
# host layer's iOS side (host/src/ios.cpp), the game's data from the app's
# Documents (fit/src/main.cpp).
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(QILIN_IOS ON)
    add_compile_definitions(QILIN_IOS=1)
else()
    set(QILIN_IOS OFF)
endif()
# Android (the NDK's toolchain file, arm64-v8a; tools/player-kit/android.cmake):
# the game's runtime only (the Android kit), as Mario Kart: Double Dash!!'s.
# QILIN_ANDROID is defined for every compile: the host layer's Android side
# (the app's files, the background), SDL_main and the touch controls (fit/src).
if(ANDROID)
    # x86_64 only for CI's self-test APK (android-apk.yml), which the emulator runs natively
    if(NOT CMAKE_ANDROID_ARCH_ABI MATCHES "^(arm64-v8a|x86_64)$")
        message(FATAL_ERROR "the experimental Android kit supports arm64-v8a (and x86_64, for CI's self-test) only")
    endif()
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_compile_definitions(QILIN_ANDROID=1)
endif()

# Floating point is bit-exact with the guest: the host compiler must not fuse
# a multiply and an add on its own (Broadway's fmadd family is fused, and is
# written as std::fma; nothing else is).
if(NOT MSVC)
    add_compile_options(-ffp-contract=off)
endif()

# Sanitizers (GCC and Clang): -DQILIN_SANITIZE=address,undefined builds everything with them,
# and the first report stops the program. The code lifted from the game is left out unless
# QILIN_SANITIZE_LIFTED is on (32 large files: several times the build time); the lifter's output
# is covered either way by the differential test, whose lifted code always gets them.
set(QILIN_SANITIZE "" CACHE STRING "Sanitizers to build with, e.g. address,undefined (GCC, Clang)")
option(QILIN_SANITIZE_LIFTED "With QILIN_SANITIZE: the game's lifted code too" OFF)
if(QILIN_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR "QILIN_SANITIZE is for GCC and Clang")
    endif()
    add_compile_options(-fsanitize=${QILIN_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${QILIN_SANITIZE})
endif()

# For this machine's own CPU (a build that runs only here, as
# tools/build-fit.sh makes): the Raspberry Pi 4's Cortex-A72, say,
# instead of the baseline ARMv8.0 or x86-64. Off by default (CI, downloads).
option(QILIN_NATIVE "Optimise for the CPU of the machine building (not portable)" OFF)
if(QILIN_NATIVE AND NOT MSVC)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        add_compile_options(-mcpu=native)
    else()
        add_compile_options(-march=native)
    endif()
elseif(QILIN_NATIVE AND MSVC)
    # MSVC has no "native": /arch:AVX2 (with FMA, for the Wii's fused
    # multiply-adds) when this machine runs it.
    try_run(qilin_avx2_runs qilin_avx2_compiles ${CMAKE_BINARY_DIR}/cpu_avx2 ${CMAKE_SOURCE_DIR}/cmake/cpu_avx2.cpp)
    if(qilin_avx2_compiles AND qilin_avx2_runs EQUAL 0)
        add_compile_options(/arch:AVX2)
        message(STATUS "QILIN_NATIVE: /arch:AVX2")
    else()
        message(STATUS "QILIN_NATIVE: this CPU has no AVX2 and FMA; the baseline instructions")
    endif()
endif()

# ---- Warnings for our own targets ----
add_library(qilin_warnings INTERFACE)
if(MSVC)
    target_compile_options(qilin_warnings INTERFACE /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor)
    # fopen/strerror etc. are standard C++; MSVC's "use the _s variants" advice is not.
    target_compile_definitions(qilin_warnings INTERFACE _CRT_SECURE_NO_WARNINGS)
    if(QILIN_WERROR)
        target_compile_options(qilin_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(qilin_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
    if(QILIN_WERROR)
        target_compile_options(qilin_warnings INTERFACE -Werror)
    endif()
endif()

# Developer tools on macOS: macOS 13.3 or later (std::format).
function(qilin_tool target)
    if(APPLE)
        target_compile_options(${target} PRIVATE -mmacosx-version-min=13.3)
        target_link_options(${target} PRIVATE -mmacosx-version-min=13.3)
    endif()
endfunction()

# ---- UTF-8 paths and command lines (runtime/include/qilin/path.hpp, command_line.hpp) ----
add_library(qilin_paths INTERFACE)
target_include_directories(qilin_paths INTERFACE runtime/include)
if(WIN32)
    target_link_libraries(qilin_paths INTERFACE shell32)  # CommandLineToArgvW: the UTF-16 command line
endif()

# ---- The DOL loader: runtime code too (no std::format) ----
add_library(qilin_dol STATIC recomp/src/dol.cpp recomp/src/sha256.cpp)
target_include_directories(qilin_dol PUBLIC recomp/src)
target_link_libraries(qilin_dol PUBLIC qilin_paths PRIVATE qilin_warnings)

# ---- Compressed disc images (compressed_disc.hpp): GCZ, WIA and RVZ, read in place ----
# The decompressors come from libchdr (BSD-3-Clause) v0.3.0, fetched and
# pinned as in Toy Commander, of which only the libraries it bundles are built:
# the LZMA SDK's decoder (public domain; LZMA, and LZMA2's chunks on top of
# it), miniz (Unlicense; zlib, for GCZ) and zstd's decompressor (taken under
# its BSD licence; RVZ). Its own CMake project is added by hand (SOURCE_SUBDIR
# points nowhere) so its test programs stay out of the build; its CHD library
# is never built (nothing links it). Runtime code: no std::format.
include(FetchContent)
include(cmake/fetch_file.cmake)
qilin_declare_archive(libchdr https://github.com/rtissera/libchdr/archive/93d8c239ff0d4e8d7722985992649fce12d2463b.tar.gz
    f38fb1b3e907c8927271a57ad6e3c02347eaa2d5803f910880b4b3c3021b3657
    SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(libchdr)
set(qilin_saved_shared ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(WITH_SYSTEM_ZLIB OFF CACHE BOOL "" FORCE)
set(WITH_SYSTEM_ZSTD OFF CACHE BOOL "" FORCE)
set(WITH_LZMA_ASM OFF CACHE BOOL "" FORCE)  # plain C: no assembler needed on any target
add_subdirectory(${libchdr_SOURCE_DIR} ${libchdr_BINARY_DIR} EXCLUDE_FROM_ALL SYSTEM)
set(BUILD_SHARED_LIBS ${qilin_saved_shared})
# bzip2 is a separate dependency for WIA and RVZ. Build the library only.
qilin_declare_archive(bzip2 https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz
    ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269
    SOURCE_SUBDIR no-cmake)
FetchContent_MakeAvailable(bzip2)
add_library(qilin_bzip2 STATIC
    ${bzip2_SOURCE_DIR}/blocksort.c ${bzip2_SOURCE_DIR}/huffman.c
    ${bzip2_SOURCE_DIR}/crctable.c ${bzip2_SOURCE_DIR}/randtable.c
    ${bzip2_SOURCE_DIR}/compress.c ${bzip2_SOURCE_DIR}/decompress.c
    ${bzip2_SOURCE_DIR}/bzlib.c)
target_include_directories(qilin_bzip2 SYSTEM PUBLIC ${bzip2_SOURCE_DIR})
# bzlib.h uses DLL function pointers on Windows unless BZ_EXPORT is defined.
target_compile_definitions(qilin_bzip2 PUBLIC
    $<$<PLATFORM_ID:Windows>:BZ_EXPORT;NOMINMAX>)
configure_file("${bzip2_SOURCE_DIR}/LICENSE" "${CMAKE_BINARY_DIR}/_deps/bzip2-LICENSE.txt" COPYONLY)
set(QILIN_DECOMPRESSORS chdr-lzma miniz zstd qilin_bzip2)
foreach(library IN LISTS QILIN_DECOMPRESSORS)
    set_target_properties(${library} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        target_compile_options(${library} PRIVATE /W0)  # third-party code: its warnings aren't ours
    else()
        target_compile_options(${library} PRIVATE -w)
    endif()
endforeach()
add_library(qilin_compressed STATIC recomp/src/compressed_disc.cpp)
target_include_directories(qilin_compressed PUBLIC recomp/src)
target_include_directories(qilin_compressed SYSTEM PRIVATE ${libchdr_SOURCE_DIR}/deps/lzma-25.01/include
                           ${libchdr_SOURCE_DIR}/deps/miniz-3.1.1 ${libchdr_SOURCE_DIR}/deps/zstd-1.5.7)
target_link_libraries(qilin_compressed PRIVATE ${QILIN_DECOMPRESSORS} qilin_warnings)
set_target_properties(qilin_compressed PROPERTIES POSITION_INDEPENDENT_CODE ON)
# zstd's licence text, which libchdr's copy of its code doesn't carry: for the
# downloads' LICENSES folder (libchdr's LICENSE.txt, the LZMA SDK's LICENSE and
# miniz's notice at the top of miniz.c are in ${libchdr_SOURCE_DIR}).
set(QILIN_ZSTD_LICENSE "${CMAKE_BINARY_DIR}/_deps/zstd-LICENSE.txt")
qilin_fetch_file(https://raw.githubusercontent.com/facebook/zstd/v1.5.7/LICENSE "${QILIN_ZSTD_LICENSE}"
                 7055266497633c9025b777c78eb7235af13922117480ed5c674677adc381c9d8)

# ---- Recompiler core ----
add_library(qilin_core STATIC
    recomp/src/dol_json.cpp
    recomp/src/decoder.cpp
    recomp/src/cfg.cpp
    recomp/src/lift.cpp
    recomp/src/idle.cpp
    recomp/src/identify.cpp
    recomp/src/extract.cpp
    recomp/src/sdk_match.cpp
)
target_include_directories(qilin_core PUBLIC recomp/src)
target_link_libraries(qilin_core PUBLIC qilin_dol qilin_compressed PRIVATE qilin_warnings)
qilin_tool(qilin_core)
# identify accepts a build other than the supported ones once it has a library plan of its own
# (data/<ID>_<revision>/plan.tsv): the plans' folders, as this qilin is built.
file(GLOB qilin_plan_files RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/data" CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/*/plan.tsv")
list(TRANSFORM qilin_plan_files REPLACE "/plan\\.tsv$" "")
list(SORT qilin_plan_files)
list(JOIN qilin_plan_files "," qilin_plans)
# Source builds use the same plan selection as the player kit.
set(qilin_plan_dir "${CMAKE_CURRENT_SOURCE_DIR}/data")
set(qilin_plan_dependencies)
foreach(plan_id IN LISTS qilin_plan_files)
    list(APPEND qilin_plan_dependencies "${qilin_plan_dir}/${plan_id}/plan.tsv")
endforeach()
set_property(SOURCE recomp/src/identify.cpp APPEND PROPERTY COMPILE_DEFINITIONS "QILIN_PLANS=\"${qilin_plans}\"")

add_executable(qilin recomp/src/main.cpp)
target_link_libraries(qilin PRIVATE qilin_core qilin_warnings)
qilin_tool(qilin)
target_compile_definitions(qilin PRIVATE QILIN_VERSION="${PROJECT_VERSION}")

# ---- Runtime (what players run: no std::format) ----
add_library(qilin_rt STATIC runtime/src/memory.cpp runtime/src/system.cpp runtime/src/report.cpp runtime/src/file.cpp
            runtime/src/fine_condition.cpp
            runtime/src/file_worker.cpp)
target_include_directories(qilin_rt PUBLIC runtime/include)
target_link_libraries(qilin_rt PUBLIC qilin_paths PRIVATE qilin_warnings)

enable_testing()

# glslang from its source, to regenerate the committed SPIR-V (tools/build_shaders.py finds it in a
# build folder's _deps, or takes --compiler): the game's build needs no shader compiler.
option(QILIN_SHADER_COMPILER "Build glslang, to regenerate the committed SPIR-V" OFF)
if(QILIN_SHADER_COMPILER)
    set(ENABLE_OPT OFF CACHE BOOL "" FORCE)
    set(ENABLE_HLSL OFF CACHE BOOL "" FORCE)
    set(GLSLANG_TESTS OFF CACHE BOOL "" FORCE)
    set(GLSLANG_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(ENABLE_GLSLANG_BINARIES ON CACHE BOOL "" FORCE)
    set(BUILD_EXTERNAL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(glslang GIT_REPOSITORY https://github.com/KhronosGroup/glslang GIT_TAG 15.1.0 GIT_SHALLOW ON
                         EXCLUDE_FROM_ALL)
    FetchContent_MakeAvailable(glslang)
    add_custom_target(qilin_shader_compiler DEPENDS glslang-standalone)
endif()

# The downloads' launcher (tools/player-kit/launcher, the same files in every
# QilinRecomp project, copied from Toy Commander's: ADOPTING.md there): its
# core and tests here, its program in the host section below (where SDL3 and
# Dear ImGui are known). Its build test runs the real build with stand-in
# children, and qilin's identify.
option(QILIN_REQUIRE_LAUNCHER_TESTS "Require the launcher's build test (CI): a native build, not a cross-compile" OFF)
if(QILIN_REQUIRE_LAUNCHER_TESTS AND CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "the launcher's build test needs a native build")
endif()
set(QILIN_LAUNCHER_QILIN qilin)
include(tools/player-kit/launcher/launcher.cmake)

# ---- The host platform: window, input and audio (SDL3), Vulkan ----
# Fetched at configure time, pinned, built statically: SDL3, the Vulkan headers
# and volk (which loads Vulkan at run time, so no SDK is needed to build or run).
option(QILIN_HOST "Build the host platform layer (window, Vulkan, input, audio)" ON)
if(QILIN_HOST)
    include(FetchContent)
    set(FETCHCONTENT_QUIET ON)
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL_X11_XTEST OFF CACHE BOOL "" FORCE)  # synthetic input: not needed
    if(QILIN_IOS)
        # Not used on iPadOS: OpenGL ES (no OpenGL anywhere), the camera, and
        # HIDAPI, whose Bluetooth controllers would need a Bluetooth
        # permission; controllers come through Apple's GameController.
        set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
        set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
        set(SDL_HIDAPI OFF CACHE BOOL "" FORCE)
    elseif(ANDROID)
        # Not used on Android: OpenGL ES (the game draws with Vulkan) and the camera.
        set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
        set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
    endif()
    FetchContent_Declare(SDL3 GIT_REPOSITORY https://github.com/libsdl-org/SDL GIT_TAG release-3.4.20 GIT_SHALLOW ON)
    FetchContent_Declare(VulkanHeaders GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers
                         GIT_TAG vulkan-sdk-1.4.363.0 GIT_SHALLOW ON)
    # volk is one C file: fetched without its own CMake project (SOURCE_SUBDIR points nowhere).
    FetchContent_Declare(volk GIT_REPOSITORY https://github.com/zeux/volk GIT_TAG vulkan-sdk-1.4.363.0 GIT_SHALLOW ON
                         SOURCE_SUBDIR no-cmake)
    FetchContent_MakeAvailable(SDL3 VulkanHeaders volk)
    include(cmake/wii-remote.cmake)
    include(cmake/wii-balance-board.cmake)
    target_include_directories(SDL3-static PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/host/include")
    # SDL's Wayland protocol headers, made from its own XML, before the
    # system's (as Toy Commander's): SDL adds them as a system folder, and
    # zig's compiler (the Linux download's) searches the system's
    # /usr/include first, whose older wayland-client-protocol.h (Ubuntu
    # 22.04's) lacks what SDL uses (WL_KEYBOARD_KEY_STATE_REPEATED). SDL
    # includes them in quotes, and -iquote folders come before every -I and
    # -isystem one. (An option, not an include folder: CMake would merge
    # that into SDL's system one.)
    if(TARGET SDL3-static AND EXISTS "${sdl3_BINARY_DIR}/wayland-generated-protocols" AND NOT MSVC)
        target_compile_options(SDL3-static BEFORE PRIVATE "-iquote${sdl3_BINARY_DIR}/wayland-generated-protocols")
    endif()
    add_library(qilin_volk STATIC ${volk_SOURCE_DIR}/volk.c)
    target_include_directories(qilin_volk PUBLIC ${volk_SOURCE_DIR})
    target_link_libraries(qilin_volk PUBLIC Vulkan::Headers ${CMAKE_DL_LIBS})
    target_compile_definitions(qilin_volk PUBLIC VK_NO_PROTOTYPES)
    if(QILIN_IOS)
        # MoltenVK is linked in statically (iOS has no dlopen for it), and
        # its library defines every Vulkan function under its own name: volk's
        # pointers of the same names go into namespace volk (VOLK_NAMESPACE,
        # which compiles volk.c as C++), and volk is given MoltenVK's
        # vkGetInstanceProcAddr (host/src/moltenvk.cpp). The window's
        # surface is a Metal layer's (VK_EXT_metal_surface).
        set_source_files_properties(${volk_SOURCE_DIR}/volk.c PROPERTIES LANGUAGE CXX)
        target_compile_definitions(qilin_volk PUBLIC VOLK_NAMESPACE VK_USE_PLATFORM_METAL_EXT)
    endif()

    # Dear ImGui (MIT) for the settings menu, as the other Qilin recomps draw
    # theirs: the same commit (v1.93.0), its core and its SDL3 and Vulkan
    # backends, fetched and pinned. Its Vulkan backend loads its functions
    # through volk (no prototypes).
    qilin_declare_archive(imgui https://github.com/ocornut/imgui/archive/c1aaac65e896a45f81f47a4d68f9959e0f86c859.tar.gz
        b3d8f99838bb3ff05e14185562345f85e00c032da4d8fc277608d7898d847114)
    FetchContent_MakeAvailable(imgui)
    add_library(qilin_imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp ${imgui_SOURCE_DIR}/imgui_draw.cpp ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
    target_include_directories(qilin_imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
    target_compile_definitions(qilin_imgui PUBLIC IMGUI_IMPL_VULKAN_NO_PROTOTYPES VK_NO_PROTOTYPES IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
    target_link_libraries(qilin_imgui PUBLIC SDL3::SDL3-static Vulkan::Headers)
    if(MSVC)
        target_compile_options(qilin_imgui PRIVATE /W0)  # third-party code: its warnings aren't ours
    else()
        target_compile_options(qilin_imgui PRIVATE -w)
    endif()

    # SMAA's tables and AMD FSR 1's constants (both MIT), pinned in host/shaders/post/third_party.txt
    # (fetched, never committed: as Billy Hatcher's and Mario Kart's).
    set(QILIN_POST_SOURCES ${CMAKE_BINARY_DIR}/_deps/qilin_post)
    file(STRINGS host/shaders/post/third_party.txt post_pins REGEX "^[0-9a-f]")
    foreach(pin IN LISTS post_pins)
        separate_arguments(pin)
        list(GET pin 0 pin_hash)
        list(GET pin 1 pin_path)
        list(GET pin 2 pin_url)
        qilin_fetch_file(${pin_url} "${QILIN_POST_SOURCES}/${pin_path}" ${pin_hash})
    endforeach()
    add_library(qilin_host STATIC host/src/vulkan.cpp host/src/display.cpp host/src/post.cpp host/src/fsr_constants.cpp
                host/src/audio.cpp host/src/thread_priority_desktop.cpp host/src/paths.cpp host/src/image.cpp host/src/png_read.cpp host/src/png_write.cpp host/src/capture.cpp host/src/cache_file.cpp host/src/quit_request.cpp host/src/screen_watch.cpp
                host/src/fsr3/fsr3_upscale.cpp host/src/fsr3/fsr3_fg.cpp host/src/fsr3/fsr3_inputs.cpp)
    # (host/src/fsr3: AMD FSR 3's upscaler, frame generation and inputs, which the renderer runs.)
    target_include_directories(qilin_host PUBLIC host/include host/src/fsr3 PRIVATE runtime/include ${QILIN_POST_SOURCES})  # (qilin/path.hpp)
    target_link_libraries(qilin_host PUBLIC qilin_volk PRIVATE SDL3::SDL3-static qilin_warnings)
    if(QILIN_IOS)
        target_sources(qilin_host PRIVATE host/src/ios.cpp host/src/moltenvk.cpp)
    endif()
    # The PNG reader and writer, against SDL's.
    add_executable(qilin_image_test host/tests/image_test.cpp)
    target_link_libraries(qilin_image_test PRIVATE qilin_host SDL3::SDL3-static qilin_warnings)
    qilin_tool(qilin_image_test)
    add_test(NAME qilin_image_test COMMAND qilin_image_test)
    set_tests_properties(qilin_image_test PROPERTIES TIMEOUT 60)
    # Vulkan structures are written {sType} with the rest zeroed: that's the idiom, not a mistake.
    # (On the sources, so it comes after -Wextra on the command line.)
    if(NOT MSVC)
        set_source_files_properties(host/src/vulkan.cpp host/src/display.cpp host/src/post.cpp host/src/audio.cpp host/src/paths.cpp
                                    host/src/ios.cpp host/tests/vktest.cpp host/src/fsr3/fsr3_upscale.cpp host/src/fsr3/fsr3_fg.cpp
                                    host/src/fsr3/fsr3_inputs.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
    endif()
    # AMD's own header, built for the CPU: its warnings aren't ours.
    set_source_files_properties(host/src/fsr_constants.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")

    # The Vulkan layer's own test: a device, an offscreen frame, read back. Skips
    # (exit 77) where there's no Vulkan 1.3 device, as on CI runners.
    add_executable(qilin_vktest host/tests/vktest.cpp)
    target_link_libraries(qilin_vktest PRIVATE qilin_host SDL3::SDL3-static qilin_warnings)
    add_test(NAME qilin_vktest COMMAND qilin_vktest)
    set_tests_properties(qilin_vktest PROPERTIES SKIP_RETURN_CODE 77)

    # The rules that need no device, window or controller.
    add_executable(qilin_host_rules_test host/tests/host_rules_test.cpp)
    target_link_libraries(qilin_host_rules_test PRIVATE qilin_host qilin_warnings)
    add_test(NAME qilin_host_rules_test COMMAND qilin_host_rules_test)
    # The menu's Back+Start shortcut: neither reaches the game on the way to the menu.
    add_executable(qilin_menu_shortcut_test host/tests/menu_shortcut_test.cpp)
    target_include_directories(qilin_menu_shortcut_test PRIVATE host/include)
    target_link_libraries(qilin_menu_shortcut_test PRIVATE qilin_warnings)
    add_test(NAME qilin_menu_shortcut_test COMMAND qilin_menu_shortcut_test)

    # The data folder from FIT_SAVE_DIR named in Japanese and with accents:
    # created where it says, and a file written and read back there.
    add_executable(qilin_paths_test host/tests/paths_test.cpp)
    target_link_libraries(qilin_paths_test PRIVATE qilin_host qilin_rt qilin_warnings)
    add_test(NAME qilin_paths_test COMMAND qilin_paths_test)
    # QILIN_SAVE_DIR, as the player kit's launcher passes the data folder (the game's own variable unset).
    add_test(NAME qilin_paths_launcher_test COMMAND qilin_paths_test launcher)
    # One so deep that a save's copy in it is past Windows' 260 characters.
    add_test(NAME qilin_paths_long_test COMMAND qilin_paths_test long)
    # v0.17.0's folder moved to the new place, or played from while the move fails.
    add_test(NAME qilin_paths_move_test COMMAND qilin_paths_test move)

    # One copy of the game to a data folder (paths.hpp's lock).
    add_executable(qilin_folder_lock_test host/tests/folder_lock_test.cpp)
    target_link_libraries(qilin_folder_lock_test PRIVATE qilin_host qilin_warnings)
    add_test(NAME qilin_folder_lock_test COMMAND qilin_folder_lock_test)

    # A controller reaches the game (SDL's virtual gamepad). Needs a window:
    # skips where there's no display, as on CI runners.
    add_executable(qilin_padtest host/tests/padtest.cpp)
    target_link_libraries(qilin_padtest PRIVATE qilin_host SDL3::SDL3-static qilin_warnings)
    add_test(NAME qilin_padtest COMMAND qilin_padtest)
    set_tests_properties(qilin_padtest PROPERTIES SKIP_RETURN_CODE 77)
    # What the system tells the app (background, foreground, memory short) reaches the game: a window never shown.
    add_test(NAME qilin_app_events_test COMMAND qilin_padtest --app-events)
    set_tests_properties(qilin_app_events_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
    # The game's renderer end to end, without the game: GX register writes through
    # the recorder and renderer, the frame read back (skipped without Vulkan 1.3).
    add_executable(fit_render_test fit/tests/render_test.cpp fit/src/recorder.cpp fit/src/hud.cpp fit/src/texture.cpp
                   fit/src/pack_names.cpp fit/src/renderer.cpp fit/src/interp.cpp fit/src/priority.cpp host/src/thread_priority.cpp)
    target_include_directories(fit_render_test PRIVATE fit/src)
    target_link_libraries(fit_render_test PRIVATE qilin_host qilin_rt qilin_warnings)
    qilin_tool(fit_render_test)
    if(NOT MSVC)  # Vulkan structures written {sType}, as in the host layer
        set_source_files_properties(fit/tests/render_test.cpp fit/src/renderer.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
    endif()
    add_test(NAME fit_render_test COMMAND fit_render_test)
    add_test(NAME fit_render_test_scaled_copy COMMAND fit_render_test --scaled-copy-test)
    set_tests_properties(fit_render_test_scaled_copy PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500)
    add_test(NAME fit_render_test_lost_device COMMAND fit_render_test --lost-device)
    set_tests_properties(fit_render_test_lost_device PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500)
    add_test(NAME fit_render_test_fsr3 COMMAND fit_render_test --fsr3-test)
    set_tests_properties(fit_render_test_fsr3 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
    # (25 minutes each: under ASan with lavapipe, CI's sanitizer job, they take many times a plain run.)
    set_tests_properties(fit_render_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500)
    # The same checks on each pixel shader path: the ubershader alone, and
    # every draw specialised to its shape (compiled as it's needed).
    add_test(NAME fit_render_test_ubershader COMMAND fit_render_test)
    set_tests_properties(fit_render_test_ubershader PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500 ENVIRONMENT "FIT_UBERSHADER=1")
    add_test(NAME fit_render_test_specialized COMMAND fit_render_test)
    set_tests_properties(fit_render_test_specialized PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500 ENVIRONMENT "FIT_SPECIALIZE_SYNC=1")
    # And with every vertex in the full layout (the compact one is the default).
    add_test(NAME fit_render_test_full_vertices COMMAND fit_render_test)
    set_tests_properties(fit_render_test_full_vertices PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500 ENVIRONMENT "FIT_FULL_VERTICES=1")
    # And with every renderer multisampled 4x (the menu's setting), as players may have it.
    add_test(NAME fit_render_test_msaa COMMAND fit_render_test)
    set_tests_properties(fit_render_test_msaa PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1500 ENVIRONMENT "FIT_MSAA=4")
    # What reads the depth and the constant alpha, as on a GPU without dual-source blending (many phones).
    add_test(NAME fit_no_dual_source_test COMMAND fit_render_test --no-dual-source-test)
    set_tests_properties(fit_no_dual_source_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 ENVIRONMENT "FIT_MSAA=4")
    # Their renderer keeps compiled pipelines in the data folder: a folder of each test's own, not the player's.
    foreach(t fit_render_test fit_render_test_scaled_copy fit_render_test_lost_device fit_render_test_fsr3
              fit_render_test_ubershader fit_render_test_specialized fit_render_test_full_vertices
              fit_render_test_msaa fit_no_dual_source_test)
        set_property(TEST ${t} APPEND PROPERTY ENVIRONMENT "FIT_SAVE_DIR=${CMAKE_CURRENT_BINARY_DIR}/test-data/${t}")
    endforeach()
    add_test(NAME fit_pack_test COMMAND fit_render_test --pack-test)  # (texture packs: names, PNG files, dumps, replacements; no GPU)
    set_tests_properties(fit_pack_test PROPERTIES TIMEOUT 300)  # (24 large PNG dumps and 200 1 MB textures: 80 s on a loaded machine)

    # More environment for the tests that open a Vulkan device (VAR=value;...): CI's LeakSanitizer
    # run preloads the driver, so the loader's dlclose at vkDestroyInstance doesn't unmap it before
    # the leak check, which then can't name (or suppress) what the driver keeps.
    set(QILIN_GRAPHICS_TEST_ENV "" CACHE STRING "Extra environment for the tests that draw (VAR=value;...)")
    if(QILIN_GRAPHICS_TEST_ENV)
        set_property(TEST qilin_vktest qilin_padtest fit_render_test fit_render_test_ubershader
                     fit_render_test_specialized fit_render_test_full_vertices fit_render_test_msaa fit_no_dual_source_test fit_render_test_scaled_copy fit_render_test_lost_device fit_render_test_fsr3 APPEND PROPERTY ENVIRONMENT ${QILIN_GRAPHICS_TEST_ENV})
    endif()

    # The downloads' launcher, `Play <game>` (Windows: .exe; macOS: the
    # app's program), which reads kit/game.txt (tools/player-kit/launcher).
    find_package(Threads REQUIRED)
    if(NOT ANDROID)  # (Android's is the app's own, tools/player-kit/android)
        qilin_launcher_program(IMGUI_DIR ${imgui_SOURCE_DIR} LIBRARIES qilin_imgui qilin_volk SDL3::SDL3-static Threads::Threads)
    endif()
    if(WIN32)
        # The launcher's icon for the game too, which the player's PC links
        # (the player kit's icon.o; QILIN_WINDOWS_RESOURCES is launcher.cmake's).
        if(QILIN_WINDOWS_RESOURCES)
            # (fit/res/game.rc: the icon and the games' manifest, UTF-8 and long paths)
            add_library(qilin_game_icon OBJECT fit/res/game.rc)
        elseif(QILIN_PLAYER_KIT)
            message(FATAL_ERROR "the player kit needs QILIN_WINDOWS_RESOURCES=ON (the game's icon and manifest)")
        endif()
    endif()
endif()

# The macOS download's CMake side (the universal kit): tools/player-kit/macos.cmake.
# The iOS kit (iPadOS and iOS, a device or the Simulator) is the Mac
# download's too, but built for iOS: tools/player-kit/ios.cmake. Android's
# kit is its own download: tools/player-kit/android.cmake.
if(ANDROID)
    include(tools/player-kit/android.cmake)
elseif(QILIN_IOS)
    include(tools/player-kit/ios.cmake)
elseif(APPLE)
    include(tools/player-kit/macos.cmake)
endif()

# ---- Tests (no game files needed) ----
add_executable(qilin_tests recomp/tests/tests.cpp)
target_link_libraries(qilin_tests PRIVATE qilin_core qilin_bzip2 qilin_rt qilin_warnings)
qilin_tool(qilin_tests)
add_test(NAME qilin_tests COMMAND qilin_tests)
# Damaged and made-up disc images, from a fixed seed (runtime/tests/fuzz.hpp); the time limit is for a
# reader that never ends.
add_executable(qilin_disc_fuzz_test recomp/tests/disc_fuzz_test.cpp)
target_include_directories(qilin_disc_fuzz_test PRIVATE runtime/tests recomp/src)
target_link_libraries(qilin_disc_fuzz_test PRIVATE qilin_core qilin_bzip2 qilin_warnings)
add_test(NAME qilin_disc_fuzz_test COMMAND qilin_disc_fuzz_test)
set_tests_properties(qilin_disc_fuzz_test PROPERTIES TIMEOUT 300)
# The SDK matcher (recomp/src/sdk_match.hpp): its shapes against the table the runtime has
# (fit/src/sdk_symbols.inc) and the descriptions' fit_sdk, and matching on a made-up program. No game files.
add_executable(qilin_sdk_match_test recomp/tests/sdk_match_test.cpp fit/games/RFNE01.cpp fit/games/RFPE01.cpp fit/games/RFNK01.cpp)
target_include_directories(qilin_sdk_match_test PRIVATE fit/src runtime/include)
target_link_libraries(qilin_sdk_match_test PRIVATE qilin_core qilin_warnings)
qilin_tool(qilin_sdk_match_test)
add_test(NAME qilin_sdk_match_test COMMAND qilin_sdk_match_test)
# Paired singles as vectors (cpu.hpp, ps::V) against the scalar single-mode helpers: the
# implementation this build uses, the plain pairs every other host gets, and on x86 the NEON
# one's logic over x86 stand-ins for its intrinsics.
add_executable(qilin_ps_test recomp/tests/ps_test.cpp)
target_link_libraries(qilin_ps_test PRIVATE qilin_rt qilin_warnings)
qilin_tool(qilin_ps_test)
add_test(NAME qilin_ps_test COMMAND qilin_ps_test)
add_executable(qilin_ps_test_pairs recomp/tests/ps_test.cpp)
target_compile_definitions(qilin_ps_test_pairs PRIVATE QILIN_PS_SCALAR)
target_link_libraries(qilin_ps_test_pairs PRIVATE qilin_rt qilin_warnings)
qilin_tool(qilin_ps_test_pairs)
add_test(NAME qilin_ps_test_pairs COMMAND qilin_ps_test_pairs)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    add_executable(qilin_ps_test_neon_shim recomp/tests/ps_test.cpp)
    target_compile_definitions(qilin_ps_test_neon_shim PRIVATE QILIN_PS_NEON_SHIM)
    target_link_libraries(qilin_ps_test_neon_shim PRIVATE qilin_rt qilin_warnings)
    qilin_tool(qilin_ps_test_neon_shim)
    add_test(NAME qilin_ps_test_neon_shim COMMAND qilin_ps_test_neon_shim)
endif()
# The real qilin on Unicode folder names (Japanese and accents: no ANSI code page holds both).
add_test(NAME qilin_command_line_test COMMAND qilin_tests --qilin $<TARGET_FILE:qilin>)
# The crash handler's report, from a host thread that says what it is: a bad access, and a stack
# overflow (which needs the handler's own stack). Judged by the report; not under the sanitizers,
# which take these faults themselves.
if(NOT QILIN_SANITIZE)
    add_executable(qilin_crash_report_test runtime/tests/crash_report_test.cpp)
    target_link_libraries(qilin_crash_report_test PRIVATE qilin_rt qilin_warnings)
    add_test(NAME qilin_crash_report_test_fault COMMAND qilin_crash_report_test fault)
    set_tests_properties(qilin_crash_report_test_fault PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "crashed: (an access violation|a segmentation fault|a bus error)[^\n]*\n  .not on a guest thread: on the test's thread[^\n]*\n  build: the test's build 1.2.3 \\((Windows|Linux|macOS) (x86-64|ARM64)\\)")
    # On Windows the report names the module the fault is in: the program, or a library of the system's.
    if(WIN32)
        add_test(NAME qilin_crash_report_test_module COMMAND qilin_crash_report_test fault)
        set_tests_properties(qilin_crash_report_test_module PROPERTIES TIMEOUT 60
            PASS_REGULAR_EXPRESSION "crashed: an access violation \\(writing address 0+\\) at qilin_crash_report_test.exe\\+0x[0-9A-F]+")
        add_test(NAME qilin_crash_report_test_library COMMAND qilin_crash_report_test library)
        set_tests_properties(qilin_crash_report_test_library PROPERTIES TIMEOUT 60
            PASS_REGULAR_EXPRESSION "crashed: an access violation \\(reading address 0+\\) at ntdll.dll\\+0x[0-9A-F]+")
    endif()
    add_test(NAME qilin_crash_report_test_overflow COMMAND qilin_crash_report_test overflow)
    set_tests_properties(qilin_crash_report_test_overflow PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "crashed: (a stack overflow|a segmentation fault|a bus error)[^\n]*\n  .not on a guest thread: on the test's thread")
    # abort() (a failed check, a pure virtual call): reported too, on Windows as well.
    add_test(NAME qilin_crash_report_test_abort COMMAND qilin_crash_report_test abort)
    set_tests_properties(qilin_crash_report_test_abort PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "crashed: an abort[^\n]*\n  .not on a guest thread: on the test's thread[^\n]*\n  build: the test's build 1.2.3")
    # A C++ exception nothing catches: with what it says, not a bare code.
    add_test(NAME qilin_crash_report_test_exception COMMAND qilin_crash_report_test exception)
    set_tests_properties(qilin_crash_report_test_exception PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "crashed: an exception nothing caught: what the test throws[^\n]*\n  .not on a guest thread: on the test's thread")
    # Memory refused for good: asked for again first, then said as what it is.
    add_test(NAME qilin_crash_report_test_memory COMMAND qilin_crash_report_test memory)
    set_tests_properties(qilin_crash_report_test_memory PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "crashed: an exception nothing caught: [^\n]*refused memory[^\n]*\n  .not on a guest thread: on the test's thread")
    # Two threads crashing at once: one report, not two mixed.
    add_test(NAME qilin_crash_report_test_both COMMAND qilin_crash_report_test both)
    set_tests_properties(qilin_crash_report_test_both PROPERTIES TIMEOUT 60
        PASS_REGULAR_EXPRESSION "crashed: " FAIL_REGULAR_EXPRESSION "crashed: .*crashed: ")
    # The log file stops at 64 MiB, but for a crash report after it.
    add_test(NAME qilin_crash_report_test_log COMMAND qilin_crash_report_test log)
    set_tests_properties(qilin_crash_report_test_log PROPERTIES TIMEOUT 120)
endif()
# The file worker (runtime/src/file_worker.cpp): settings and captures written off the presenting and
# game threads, in order, waited for at exit.
add_executable(qilin_file_worker_test runtime/tests/file_worker_test.cpp)
target_link_libraries(qilin_file_worker_test PRIVATE qilin_rt qilin_warnings)
add_test(NAME qilin_file_worker_test COMMAND qilin_file_worker_test)
# A condition variable whose timed waits sleep on Windows too (fine_condition.hpp).
add_executable(qilin_fine_condition_test runtime/tests/fine_condition_test.cpp)
target_link_libraries(qilin_fine_condition_test PRIVATE qilin_rt qilin_warnings)
add_test(NAME qilin_fine_condition_test COMMAND qilin_fine_condition_test)
set_tests_properties(qilin_fine_condition_test PROPERTIES TIMEOUT 60)
# A capture's files, the PNG and tar writers (capture.cpp), read back by an independent reading of
# each format (from Ridge Racer 7's and Mario Kart: Double Dash!!'s).
add_executable(qilin_capture_test host/tests/capture_test.cpp host/src/capture.cpp host/src/png_write.cpp)
target_include_directories(qilin_capture_test PRIVATE host/include)
target_link_libraries(qilin_capture_test PRIVATE qilin_warnings)
qilin_tool(qilin_capture_test)
add_test(NAME qilin_capture_test COMMAND qilin_capture_test)
add_executable(qilin_frame_times_test host/tests/frame_times_test.cpp)
target_include_directories(qilin_frame_times_test PRIVATE host/include)
target_link_libraries(qilin_frame_times_test PRIVATE qilin_warnings)
qilin_tool(qilin_frame_times_test)
add_test(NAME qilin_frame_times_test COMMAND qilin_frame_times_test)
add_executable(qilin_audio_transition_test host/tests/audio_transition_test.cpp)
target_include_directories(qilin_audio_transition_test PRIVATE host/include)
target_link_libraries(qilin_audio_transition_test PRIVATE qilin_warnings)
qilin_tool(qilin_audio_transition_test)
add_test(NAME qilin_audio_transition_test COMMAND qilin_audio_transition_test)
add_executable(qilin_audio_band_limit_test host/tests/audio_band_limit_test.cpp)
target_include_directories(qilin_audio_band_limit_test PRIVATE host/include)
target_link_libraries(qilin_audio_band_limit_test PRIVATE qilin_warnings)
qilin_tool(qilin_audio_band_limit_test)
add_test(NAME qilin_audio_band_limit_test COMMAND qilin_audio_band_limit_test)
# The pipeline cache's files: a unique temporary, synced, then put in place (from Punch-Out!!).
add_executable(qilin_cache_file_test host/tests/cache_file_test.cpp host/src/cache_file.cpp)
target_include_directories(qilin_cache_file_test PRIVATE host/include)
target_link_libraries(qilin_cache_file_test PRIVATE qilin_warnings)
qilin_tool(qilin_cache_file_test)
add_test(NAME qilin_cache_file_test COMMAND qilin_cache_file_test)

# The system font made for OSInitFont (rom_font.hpp): its header, widths and sheet.
add_executable(fit_rom_font_test fit/tests/rom_font_test.cpp fit/src/rom_font.cpp)
target_include_directories(fit_rom_font_test PRIVATE fit/src)
target_link_libraries(fit_rom_font_test PRIVATE qilin_warnings)
qilin_tool(fit_rom_font_test)
add_test(NAME fit_rom_font_test COMMAND fit_rom_font_test)

# The thread model (the game's scheduler and interrupt layer) with guest
# functions written in C++: no game files needed.
add_executable(fit_threads_test fit/tests/threads_test.cpp fit/src/threads.cpp fit/src/os.cpp fit/src/restart.cpp fit/src/priority.cpp host/src/thread_priority.cpp
               fit/src/rom_font.cpp)
target_include_directories(fit_threads_test PRIVATE fit/src host/include)  # (priority.cpp: phone_cores.hpp)
target_link_libraries(fit_threads_test PRIVATE fit_test_game qilin_rt qilin_warnings)
qilin_tool(fit_threads_test)
add_test(NAME fit_threads_test COMMAND fit_threads_test)
# The thread model's tests: 0.3 s on an idle computer, 107 s measured (2026-12-17, Wii Sports) while a
# parallel build (-j 32 on 16 cores) loaded every core: each guest thread switch waits for a host thread
# to be woken. 300 s leaves room for a slower runner.
set_tests_properties(fit_threads_test PROPERTIES TIMEOUT 300)
add_test(NAME fit_threads_test_shutdown COMMAND fit_threads_test)
set_tests_properties(fit_threads_test_shutdown PROPERTIES TIMEOUT 300 ENVIRONMENT THREADS_TEST_LEAVE=shutdown
                     PASS_REGULAR_EXPRESSION "the game chose to power off: closing")
add_test(NAME fit_threads_test_cancel_main COMMAND fit_threads_test)
set_tests_properties(fit_threads_test_cancel_main PROPERTIES TIMEOUT 300 ENVIRONMENT THREADS_TEST_LEAVE=cancel-main
                     PASS_REGULAR_EXPRESSION "the game chose to power off: closing")
add_test(NAME fit_threads_test_restart COMMAND fit_threads_test)
set_tests_properties(fit_threads_test_restart PROPERTIES TIMEOUT 300 ENVIRONMENT THREADS_TEST_LEAVE=restart
                     PASS_REGULAR_EXPRESSION "all passed after OSRestart started the program again" FAIL_REGULAR_EXPRESSION "FAIL")
# The same with the 2009 OS (Wii Fit Plus, as Wii Sports Resort), which replaces OSDisableScheduler too.
add_executable(fit_threads_test_plus fit/tests/threads_test.cpp fit/src/threads.cpp fit/src/os.cpp fit/src/restart.cpp
               fit/src/priority.cpp host/src/thread_priority.cpp fit/src/rom_font.cpp)
target_include_directories(fit_threads_test_plus PRIVATE fit/src host/include)  # (priority.cpp: phone_cores.hpp)
target_link_libraries(fit_threads_test_plus PRIVATE fit_test_game_plus qilin_rt qilin_warnings)
qilin_tool(fit_threads_test_plus)
add_test(NAME fit_threads_test_plus COMMAND fit_threads_test_plus)
set_tests_properties(fit_threads_test_plus PROPERTIES TIMEOUT 300)

# The guest's clock: pauses and host stops (sleep, a debugger) left out of the time base.
add_executable(fit_guest_clock_test fit/tests/guest_clock_test.cpp)
target_include_directories(fit_guest_clock_test PRIVATE fit/src)
target_link_libraries(fit_guest_clock_test PRIVATE qilin_warnings)
qilin_tool(fit_guest_clock_test)
add_test(NAME fit_guest_clock_test COMMAND fit_guest_clock_test)
set_tests_properties(fit_guest_clock_test PROPERTIES TIMEOUT 60)

# The settings file's reader and writer.
add_executable(fit_settings_test fit/tests/settings_test.cpp fit/src/settings.cpp)
target_include_directories(fit_settings_test PRIVATE fit/src host/include)
target_link_libraries(fit_settings_test PRIVATE fit_test_game qilin_rt qilin_warnings)
target_compile_definitions(fit_settings_test PRIVATE FIT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")  # recomplauncher.json's keys
qilin_tool(fit_settings_test)
add_test(NAME fit_settings_test COMMAND fit_settings_test)
# The settings menu in its languages: every text has its phrase (menu_text.hpp), and every page fits a
# computer's window and, drawn as a phone or tablet has it, theirs. No window and no graphics card.
if(TARGET qilin_host AND NOT QILIN_IOS AND NOT ANDROID)
    add_executable(fit_menu_text_test fit/tests/menu_text_test.cpp)
    target_include_directories(fit_menu_text_test PRIVATE fit/src)
    target_link_libraries(fit_menu_text_test PRIVATE qilin_imgui qilin_warnings)
    qilin_tool(fit_menu_text_test)
    add_test(NAME fit_menu_text_test COMMAND fit_menu_text_test ${CMAKE_SOURCE_DIR}/fit/src ${CMAKE_SOURCE_DIR}/host ${CMAKE_SOURCE_DIR}/runtime)
    foreach(test fit_menu_layout_test fit_menu_layout_phone_test)
        add_executable(${test} fit/tests/menu_layout_test.cpp fit/src/settings.cpp fit/src/save_history.cpp fit/src/save_import.cpp fit/src/mii_db.cpp fit/src/board.cpp)
        target_include_directories(${test} PRIVATE fit/src)
        target_link_libraries(${test} PRIVATE qilin_host qilin_imgui qilin_dol qilin_rt SDL3::SDL3-static qilin_warnings)
        qilin_tool(${test})
        add_test(NAME ${test} COMMAND ${test})
    endforeach()
    target_compile_definitions(fit_menu_layout_phone_test PRIVATE QILIN_MENU_HANDHELD=1)
    if(NOT MSVC)  # menu.cpp's Vulkan structures, {sType} with the rest zeroed
        set_source_files_properties(fit/tests/menu_layout_test.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
    endif()
endif()
# The app sent to the background: a save under way let finish, then the game parked.
add_executable(fit_background_test fit/tests/background_test.cpp)
target_include_directories(fit_background_test PRIVATE fit/src)
target_link_libraries(fit_background_test PRIVATE qilin_warnings)
qilin_tool(fit_background_test)
add_test(NAME fit_background_test COMMAND fit_background_test)

# The wider picture without the game (hud.cpp, enhance.cpp): frames recorded through the real
# recorder from GX register writes, unwidened and widened, their cameras and flat parts compared.
# (The recorder's texture packs read and write PNG files through the host layer.)
if(TARGET qilin_host)
    add_executable(fit_enhance_test fit/tests/enhance_test.cpp fit/src/recorder.cpp fit/src/hud.cpp
                   fit/src/enhance.cpp fit/src/texture.cpp fit/src/pack_names.cpp fit/src/priority.cpp host/src/thread_priority.cpp)
    target_include_directories(fit_enhance_test PRIVATE fit/src host/include)
    target_link_libraries(fit_enhance_test PRIVATE qilin_host qilin_rt qilin_warnings)
    qilin_tool(fit_enhance_test)
    add_test(NAME fit_enhance_test COMMAND fit_enhance_test)
endif()
# Pictures between frames without a window, GPU or game (interp.cpp): pairing and blending on
# frames made by hand, with the wider picture's placing (Mario Kart's mkdd_interp_test).
add_executable(fit_interp_test fit/tests/interp_test.cpp fit/src/interp.cpp fit/src/hud.cpp)
target_include_directories(fit_interp_test PRIVATE fit/src host/include runtime/include)
target_link_libraries(fit_interp_test PRIVATE qilin_warnings)
qilin_tool(fit_interp_test)
add_test(NAME fit_interp_test COMMAND fit_interp_test)

# The lifter's differential test: random encodings of every instruction in the
# slice, lifted at build time, run against an independent reference interpreter.
add_executable(qilin_difftest_gen recomp/tests/difftest/gen.cpp)
target_link_libraries(qilin_difftest_gen PRIVATE qilin_core qilin_warnings)
qilin_tool(qilin_difftest_gen)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/difftest_cases.cpp
    COMMAND qilin_difftest_gen ${CMAKE_CURRENT_BINARY_DIR}/difftest_cases.cpp 96
    DEPENDS qilin_difftest_gen
    COMMENT "Generating the lifter's differential test cases")
add_executable(qilin_difftest
    recomp/tests/difftest/run.cpp
    recomp/tests/difftest/ref.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/difftest_cases.cpp)
target_include_directories(qilin_difftest PRIVATE recomp/tests/difftest)
target_link_libraries(qilin_difftest PRIVATE qilin_core qilin_rt qilin_warnings)
qilin_tool(qilin_difftest)
# Generated code: the lifter's output isn't held to our warning set (unused labels, locals).
if(MSVC)
    set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/difftest_cases.cpp PROPERTIES COMPILE_OPTIONS "/w;/bigobj")
else()
    set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/difftest_cases.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()
add_test(NAME qilin_difftest COMMAND qilin_difftest)
# Small programs (calls, loops, branches, single mode across instructions) against the same
# reference: what the lifter does across instructions, which the test above can't see.
add_executable(qilin_seqtest_gen recomp/tests/difftest/seqgen.cpp)
target_include_directories(qilin_seqtest_gen PRIVATE recomp/tests/difftest runtime/include)
target_link_libraries(qilin_seqtest_gen PRIVATE qilin_core qilin_warnings)
qilin_tool(qilin_seqtest_gen)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/seqtest_cases.cpp
    COMMAND qilin_seqtest_gen ${CMAKE_CURRENT_BINARY_DIR}/seqtest_cases.cpp
    DEPENDS qilin_seqtest_gen
    COMMENT "Generating the lifter's sequence test cases")
add_executable(qilin_seqtest
    recomp/tests/difftest/seqrun.cpp
    recomp/tests/difftest/ref.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/seqtest_cases.cpp)
target_include_directories(qilin_seqtest PRIVATE recomp/tests/difftest)
target_link_libraries(qilin_seqtest PRIVATE qilin_core qilin_rt qilin_warnings)
qilin_tool(qilin_seqtest)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/seqtest_cases.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/w;/bigobj,-w>")
# Keep line numbers for generated cases without full GCC sanitizer debug data.
if(QILIN_SANITIZE AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/seqtest_cases.cpp APPEND PROPERTY COMPILE_OPTIONS -g1)
endif()
add_test(NAME qilin_seqtest COMMAND qilin_seqtest)

# The runtime's floating-point helpers against exact rational arithmetic
# (recomp/tests/fp/fp_check.py): rounding, the NI flush, round25, the single
# multiply-add's one rounding, conversions, quantisation, and fres/frsqrte
# (with exact results from Andrew Church's tests). Built with this compiler and run on this
# CPU, so each CI platform checks its own FPU's part in the results.
add_executable(qilin_fp_eval recomp/tests/fp/fp_eval.cpp)
target_link_libraries(qilin_fp_eval PRIVATE qilin_rt qilin_warnings)
qilin_tool(qilin_fp_eval)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    # The headers a kit gives the player's compiler: every one the lifted code reads, and no other.
    # The Android app's texts: every one has a phrase in each language (tools/player-kit/android, Say.java).
    add_test(NAME qilin_android_text_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_text_test.py)
    add_test(NAME qilin_kit_headers_test COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/tools/player-kit/check-kit-includes.py)
    add_test(NAME qilin_fp_check COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/recomp/tests/fp/fp_check.py
             $<TARGET_FILE:qilin_fp_eval> --cases 40000)
    # cmake/fetch_file.cmake against a server of the test's own: refused twice, then right; wrong; gone.
    add_test(NAME fit_fetch_file_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/fetch_file_test.py --cmake ${CMAKE_COMMAND})
    # FIT_PROFILE's report naming lifted functions without a PDB (a synthetic image).
    add_test(NAME fit_profile_report_test COMMAND Python3::Interpreter
             ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/profile_report_test.py)
endif()

# ---- The shared runtime: everything a game's program has but its lifted code ----
# Compiled once, as the static library fit_runtime: the RP runtime (fit/src) and
# every game's description (fit/games/<id>.cpp, game.hpp). Each game's program
# links it with its own lifted code and fit_game_<exe>, the one small file
# that says which game it is (fit/games/select.cpp, -DFIT_GAME=<name>).
set(fit_runtime_sources fit/src/save_history.cpp fit/src/save_import.cpp fit/src/mii_db.cpp fit/src/main.cpp fit/src/boot.cpp fit/src/os.cpp fit/src/nwc24.cpp fit/src/dvd.cpp fit/src/vi.cpp
    fit/src/threads.cpp fit/src/sc.cpp fit/src/remote_settings.cpp fit/src/pack_names.cpp fit/src/gpu.cpp fit/src/video.cpp fit/src/wpad.cpp fit/src/nand.cpp fit/src/hw.cpp fit/src/dsp.cpp
    fit/src/ax.cpp fit/src/recorder.cpp fit/src/hud.cpp fit/src/enhance.cpp fit/src/interp.cpp fit/src/mtxtag.cpp fit/src/phone.cpp fit/src/texture.cpp
    fit/src/renderer.cpp fit/src/settings.cpp fit/src/restart.cpp fit/src/profile.cpp fit/src/menu.cpp fit/src/mii_editor.cpp fit/src/priority.cpp host/src/thread_priority.cpp
    fit/src/motion.cpp fit/src/controls.cpp fit/src/rom_font.cpp fit/src/exec.cpp fit/src/board.cpp fit/src/sdk_fit.cpp)
if(ANDROID)
    list(APPEND fit_runtime_sources fit/src/android_touch.cpp)  # the app's touch controls and their JNI natives
endif()
# The games' descriptions (game.hpp): data only, in the runtime and in the tests.
set(fit_game_descriptions fit/games/RFNE01.cpp fit/games/RFPE01.cpp fit/games/RFNK01.cpp fit/games/all.cpp)
# The games: program name, the name of its description in fit::games, its
# disc ID, its title, how many files its lifted code is split into (by its
# size: Wii Fit Plus's main.dol is about half as large again as Wii Fit's), and the
# cache variable naming the player's main.dol.
set(fit_games wiifit wiifitplus)
set(fit_game_wiifit_args wii_fit RFNE01 "Wii Fit" 48 QILIN_FIT_DOL)
set(fit_game_wiifitplus_args wii_fit_plus RFPE01 "Wii Fit Plus" 64 QILIN_FIT_PLUS_DOL)
set(QILIN_FIT_DOL "" CACHE FILEPATH "Wii Fit (USA, RFNE01, revision 1) main.dol: builds the wiifit program")
set(QILIN_FIT_PLUS_DOL "" CACHE FILEPATH "Wii Fit Plus (USA, RFPE01) main.dol: builds the wiifitplus program")

# The tests' game: the descriptions, with Wii Fit's chosen (settings file names and the like),
# and Wii Fit Plus's for what differs with the 2009 SDK.
add_library(fit_test_game STATIC ${fit_game_descriptions} fit/games/select.cpp)
target_include_directories(fit_test_game PUBLIC fit/src)
target_compile_definitions(fit_test_game PRIVATE FIT_GAME=wii_fit)
target_link_libraries(fit_test_game PUBLIC qilin_rt PRIVATE qilin_warnings)
qilin_tool(fit_test_game)
add_library(fit_test_game_plus STATIC ${fit_game_descriptions} fit/games/select.cpp)
target_include_directories(fit_test_game_plus PUBLIC fit/src)
target_compile_definitions(fit_test_game_plus PRIVATE FIT_GAME=wii_fit_plus)
target_link_libraries(fit_test_game_plus PUBLIC qilin_rt PRIVATE qilin_warnings)
qilin_tool(fit_test_game_plus)

if(QILIN_HOST)
    add_library(fit_runtime STATIC ${fit_runtime_sources} ${fit_game_descriptions})
    target_include_directories(fit_runtime PUBLIC fit/src)
    target_link_libraries(fit_runtime PUBLIC qilin_rt qilin_dol qilin_host qilin_imgui SDL3::SDL3-static PRIVATE qilin_warnings)
    target_compile_definitions(fit_runtime PRIVATE FIT_VERSION="${PROJECT_VERSION}")
    if(WIN32)
        target_link_libraries(fit_runtime PUBLIC winmm)  # timeBeginPeriod (main.cpp)
    endif()
    if(MSVC)
        target_link_options(fit_runtime INTERFACE /STACK:16777216)  # lifted calls nest as deeply as the guest's
    endif()
    if(NOT MSVC)  # Vulkan structures written {sType}, as in the host layer
        set_source_files_properties(fit/src/renderer.cpp fit/src/menu.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
    endif()
    # The GPU's front end (gpu.cpp) on its own thread, fed GX's commands and registers: no game, no window.
    # (The selector is compiled in: fit_runtime calls game(), and GNU ld reads static libraries in order.)
    if(NOT QILIN_IOS)
        add_executable(fit_gpu_test fit/tests/gpu_test.cpp fit/games/select.cpp)
        target_include_directories(fit_gpu_test PRIVATE fit/src runtime/include)
        target_compile_definitions(fit_gpu_test PRIVATE FIT_GAME=wii_fit)
        target_link_libraries(fit_gpu_test PRIVATE fit_runtime qilin_warnings)
        add_test(NAME fit_gpu_test COMMAND fit_gpu_test)
        add_test(NAME fit_gpu_test_call_past_memory COMMAND fit_gpu_test --call-past-memory)
        set_tests_properties(fit_gpu_test_call_past_memory PROPERTIES TIMEOUT 60
            PASS_REGULAR_EXPRESSION "GX display list at 10000000 \\(1879048192 bytes\\) is outside MEM1 and MEM2")
        # The same with Wii Fit Plus's description (the 2009 SDK).
        add_executable(fit_gpu_test_plus fit/tests/gpu_test.cpp fit/games/select.cpp)
        target_include_directories(fit_gpu_test_plus PRIVATE fit/src runtime/include)
        target_compile_definitions(fit_gpu_test_plus PRIVATE FIT_GAME=wii_fit_plus)
        target_link_libraries(fit_gpu_test_plus PRIVATE fit_runtime qilin_warnings)
        add_test(NAME fit_gpu_test_plus COMMAND fit_gpu_test_plus)
        set_tests_properties(fit_gpu_test_plus PROPERTIES TIMEOUT 120)
        add_executable(fit_wpad_test fit/tests/wpad_test.cpp fit/games/select.cpp)
        target_compile_definitions(fit_wpad_test PRIVATE FIT_GAME=wii_fit_plus)
        target_link_libraries(fit_wpad_test PRIVATE fit_runtime qilin_warnings)
        add_test(NAME fit_wpad_test COMMAND fit_wpad_test)
        set_tests_properties(fit_wpad_test PROPERTIES TIMEOUT 60)
        # 0.1 s idle; it waits up to 30 s for the renderer thread (a bound on a hang, for a computer busy with builds).
        set_tests_properties(fit_gpu_test PROPERTIES TIMEOUT 120)
        # The texture cache's page watch, and each writer of guest memory against it (77: protection can't be used here).
        add_test(NAME fit_watch_test COMMAND fit_gpu_test --watch-test)
        set_tests_properties(fit_watch_test PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    endif()
endif()

# Windows: the games' manifest (UTF-8 for every narrow path and string, long paths, so a data
# folder deeper than 260 characters works): MSVC's linker takes the .manifest, MinGW links the
# resource (where there is a resource compiler: QILIN_WINDOWS_RESOURCES, launcher.cmake's).
function(fit_manifest target)
    if(MSVC)
        target_sources(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/fit/res/fit.manifest)
    elseif(WIN32 AND QILIN_WINDOWS_RESOURCES)
        target_sources(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/fit/res/game.rc)
    endif()
endfunction()
if(WIN32 AND (MSVC OR QILIN_WINDOWS_RESOURCES))  # the manifest at work: paths in any script, and long ones
    add_executable(fit_utf8_paths_test fit/tests/utf8_paths_test.cpp)
    target_link_libraries(fit_utf8_paths_test PRIVATE qilin_rt qilin_warnings)
    fit_manifest(fit_utf8_paths_test)
    add_test(NAME fit_utf8_paths_test COMMAND fit_utf8_paths_test)
    # A data folder past 260 characters: skipped where the system doesn't allow long paths.
    add_test(NAME fit_long_paths_test COMMAND fit_utf8_paths_test long)
    set_tests_properties(fit_long_paths_test PROPERTIES SKIP_RETURN_CODE 77)
endif()

# One game: its selector (fit_game_<exe>, always), and, given its main.dol and
# its library plan (data/<id>/plan.tsv), its program <exe>: qilin lift turns
# the main.dol into C++ at build time, into the build tree (generated/<exe>),
# never the source tree. Without a main.dol, <exe>_link_check links the
# runtime with the selector and empty tables (tools/player-kit/link_check.cpp),
# so every compiler checks that each game's program is complete.
#
function(fit_game exe description id title lift_files dol_variable)
    add_library(fit_game_${exe} STATIC fit/games/select.cpp)
    target_include_directories(fit_game_${exe} PRIVATE fit/src runtime/include)
    target_compile_definitions(fit_game_${exe} PRIVATE FIT_GAME=${description})
    target_link_libraries(fit_game_${exe} PRIVATE qilin_warnings)
    if(NOT QILIN_HOST)
        if(${dol_variable})
            message(FATAL_ERROR "${title} needs the host platform layer: configure with QILIN_HOST=ON")
        endif()
        return()
    endif()
    set(dol "${${dol_variable}}")
    if(NOT dol)
        if(NOT QILIN_IOS AND NOT ANDROID)
            # The selector is compiled into the program, not linked from fit_game_<exe>:
            # fit_runtime calls game(), and GNU ld reads static libraries in order.
            add_executable(${exe}_link_check tools/player-kit/link_check.cpp fit/games/select.cpp)
            fit_manifest(${exe}_link_check)
            target_include_directories(${exe}_link_check PRIVATE fit/src runtime/include)
            target_compile_definitions(${exe}_link_check PRIVATE FIT_GAME=${description})
            target_link_libraries(${exe}_link_check PRIVATE fit_runtime)
        endif()
        return()
    endif()
    if(QILIN_IOS)
        message(FATAL_ERROR "iOS builds make the iOS kit only: the game is linked by its Xcode project (tools/player-kit/ios)")
    endif()
    get_filename_component(sys_dir "${dol}" DIRECTORY)
    file(GLOB disc_headers CONFIGURE_DEPENDS "${sys_dir}/boot.bin" "${sys_dir}/../disc/header.bin")
    set(gen ${CMAKE_CURRENT_BINARY_DIR}/generated/${exe})
    set(gen_sources ${gen}/table.cpp ${gen}/replaced.cpp ${gen}/build_record.cpp)
    math(EXPR last "${lift_files} - 1")
    foreach(i RANGE ${last})
        string(LENGTH "${i}" len)
        if(len EQUAL 1)
            set(i "00${i}")
        elseif(len EQUAL 2)
            set(i "0${i}")
        endif()
        list(APPEND gen_sources ${gen}/lifted_${i}.cpp)
    endforeach()
    add_custom_command(
        OUTPUT ${gen}/functions.hpp ${gen_sources}
        COMMAND qilin lift ${dol} -o ${gen} --plans "${qilin_plan_dir}" --files ${lift_files} --game ${id}
        DEPENDS qilin ${dol} ${disc_headers} ${qilin_plan_dependencies}
        COMMENT "Lifting ${title}'s main.dol to C++"
        VERBATIM)
    add_executable(${exe} ${gen_sources} fit/games/select.cpp)
    fit_manifest(${exe})
    target_include_directories(${exe} PRIVATE ${gen} fit/src runtime/include)
    target_compile_definitions(${exe} PRIVATE FIT_GAME=${description})
    target_link_libraries(${exe} PRIVATE fit_runtime)
    # The lifter's output isn't held to our warning set (unused labels and locals).
    if(MSVC)
        set_source_files_properties(${gen_sources} PROPERTIES COMPILE_OPTIONS "/w;/bigobj")
        # MSBuild compiles one project's files one at a time without this: the lifted files take long
        # (cmake --build --parallel runs projects side by side, not one project's files).
        # Bounded: a lifted file's compiler takes up to about 1 GB, and unbounded /MP with several
        # builds at once ran a 32 GB PC out of memory (Mario Kart's and Simpsons' measurement).
        if(CMAKE_GENERATOR MATCHES "Visual Studio")
            target_compile_options(${exe} PRIVATE /MP${QILIN_MSVC_MP})
        endif()
    elseif(QILIN_SANITIZE AND NOT QILIN_SANITIZE_LIFTED)
        set_source_files_properties(${gen_sources} PROPERTIES COMPILE_OPTIONS "-w;-fno-sanitize=all;-g0")
    else()
        set_source_files_properties(${gen_sources} PROPERTIES COMPILE_OPTIONS "-w")
    endif()
    message(STATUS "${title}: ${exe} is built from ${dol}")
endfunction()
# At most 6, no more than the processor's threads, nor than the memory holds at 1 GB each beside about 3 GB
# for Windows and Visual Studio: with a fixed 6 a computer with 8 GB ran out before the game was built.
cmake_host_system_information(RESULT qilin_memory_mb QUERY TOTAL_PHYSICAL_MEMORY)
cmake_host_system_information(RESULT qilin_threads QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR qilin_mp "(${qilin_memory_mb} - 3000) / 1000")
foreach(most IN ITEMS 6 ${qilin_threads})
    if(qilin_mp GREATER most)
        set(qilin_mp ${most})
    endif()
endforeach()
if(qilin_mp LESS 1)
    set(qilin_mp 1)
endif()
set(QILIN_MSVC_MP ${qilin_mp} CACHE STRING "Files of a game MSVC compiles at once (/MP<n>)")
foreach(exe IN LISTS fit_games)
    fit_game(${exe} ${fit_game_${exe}_args})
    # With the player's main.dol: the SDK found by its shape there is the table's, exactly (qilin sdk).
    list(GET fit_game_${exe}_args 1 id)
    list(GET fit_game_${exe}_args 4 dol_variable)
    if(${dol_variable})
        add_test(NAME qilin_sdk_match_${exe} COMMAND qilin sdk ${${dol_variable}} --game ${id})
    endif()
endforeach()

# ---- The player kit: everything the games' programs need but the code lifted from main.dol ----
# For the downloads (tools/player-kit, kit.cmake), one for both games:
# the shared runtime and every library it links (the host layer, SDL3, Dear
# ImGui, volk) in one archive, wii_kit (kit/lib/libwii_kit.a), each game's
# selector as its own (kit/lib/lib<exe>.a), with qilin, the games' library
# plans and build-flags.txt: how the launcher compiles and links the code it
# lifts from the player's own main.dol.
option(QILIN_PLAYER_KIT "Build the player kit (tools/player-kit): the games' runtime as one archive, for the downloads" OFF)
# What the lifted code is compiled with, in build-flags.txt: as the game
# programs' (CMake's Release flags, and -ffp-contract=off from above).
set(QILIN_LIFTED_OPTIONS -ffp-contract=off)
if(QILIN_PLAYER_KIT)
    if(NOT QILIN_HOST OR NOT TARGET SDL3-static)
        message(FATAL_ERROR "the player kit needs the host layer with SDL3 built statically (QILIN_HOST=ON)")
    endif()
    include(tools/player-kit/kit.cmake)
    set(kit_ids)
    set(kit_selectors)
    foreach(exe IN LISTS fit_games)
        list(GET fit_game_${exe}_args 1 id)
        list(APPEND kit_ids ${id})
        list(APPEND kit_selectors fit_game_${exe})
    endforeach()
    qilin_player_kit(NAME wii GAMES ${fit_games} IDS ${kit_ids} GAME_LIBRARIES ${kit_selectors}
                     LIBRARIES fit_runtime qilin_rt qilin_dol qilin_host qilin_imgui qilin_volk SDL3-static)
endif()

add_executable(fit_save_history_test fit/tests/save_history_test.cpp fit/src/save_history.cpp)
target_include_directories(fit_save_history_test PRIVATE fit/src)
target_link_libraries(fit_save_history_test PRIVATE qilin_rt qilin_warnings)
qilin_tool(fit_save_history_test)
add_test(NAME fit_save_history_test COMMAND fit_save_history_test)
add_executable(fit_save_import_test fit/tests/save_import_test.cpp fit/src/save_import.cpp)
target_include_directories(fit_save_import_test PRIVATE fit/src)
target_link_libraries(fit_save_import_test PRIVATE qilin_rt qilin_warnings)
qilin_tool(fit_save_import_test)
add_test(NAME fit_save_import_test COMMAND fit_save_import_test)

# The GPU command stream's scan (the display lists copied as called): in pieces as a byte at a time.
add_executable(fit_command_scan_test fit/tests/command_scan_test.cpp)
target_include_directories(fit_command_scan_test PRIVATE fit/src)
target_link_libraries(fit_command_scan_test PRIVATE qilin_warnings)
qilin_tool(fit_command_scan_test)
add_test(NAME fit_command_scan_test COMMAND fit_command_scan_test)
set_tests_properties(fit_command_scan_test PROPERTIES TIMEOUT 60)

add_executable(fit_sdk_fit_test fit/tests/sdk_fit_test.cpp fit/src/sdk_fit.cpp)
target_include_directories(fit_sdk_fit_test PRIVATE fit/src host/include)
target_link_libraries(fit_sdk_fit_test PRIVATE fit_test_game qilin_rt qilin_warnings)
qilin_tool(fit_sdk_fit_test)
add_test(NAME fit_sdk_fit_test COMMAND fit_sdk_fit_test)
add_executable(fit_nand_test fit/tests/nand_test.cpp fit/src/nand.cpp fit/src/mii_db.cpp fit/src/save_history.cpp)
target_include_directories(fit_nand_test PRIVATE fit/src host/include)
target_link_libraries(fit_nand_test PRIVATE fit_test_game qilin_rt qilin_warnings)
qilin_tool(fit_nand_test)
add_test(NAME fit_nand_test COMMAND fit_nand_test)
add_executable(fit_nand_import_test fit/tests/nand_test.cpp fit/src/nand.cpp fit/src/mii_db.cpp fit/src/save_history.cpp)
target_include_directories(fit_nand_import_test PRIVATE fit/src host/include)
target_link_libraries(fit_nand_import_test PRIVATE fit_test_game_plus qilin_rt qilin_warnings)
qilin_tool(fit_nand_import_test)
add_test(NAME fit_nand_import_test COMMAND fit_nand_import_test)
add_test(NAME fit_nand_test_deep COMMAND fit_nand_test deep)  # its data folder very deep in others
add_test(NAME fit_nand_test_sleeping COMMAND fit_nand_test sleep)
add_test(NAME fit_nand_test_in_place COMMAND fit_nand_test)
set_tests_properties(fit_nand_test_in_place PROPERTIES ENVIRONMENT "FIT_SAVE_THREAD=0")

# The Wii Remote settings kept in wii-remote.txt, or read from a console's SYSCONF.
add_executable(fit_remote_settings_test fit/tests/remote_settings_test.cpp fit/src/remote_settings.cpp)
target_include_directories(fit_remote_settings_test PRIVATE fit/src)
target_link_libraries(fit_remote_settings_test PRIVATE qilin_warnings)
qilin_tool(fit_remote_settings_test)
add_test(NAME fit_remote_settings_test COMMAND fit_remote_settings_test)

# The names of texture packs made for Dolphin.
add_executable(fit_pack_names_test fit/tests/pack_names_test.cpp fit/src/pack_names.cpp)
target_include_directories(fit_pack_names_test PRIVATE fit/src host/include runtime/include)
target_link_libraries(fit_pack_names_test PRIVATE qilin_warnings)
qilin_tool(fit_pack_names_test)
add_test(NAME fit_pack_names_test COMMAND fit_pack_names_test)

# Which description a lifted build gets (fit/games/all.cpp, game.hpp's choose_game), and the regions.
add_executable(fit_game_choice_test fit/tests/game_choice_test.cpp)
target_include_directories(fit_game_choice_test PRIVATE fit/src)
target_link_libraries(fit_game_choice_test PRIVATE fit_test_game qilin_rt qilin_warnings)
qilin_tool(fit_game_choice_test)
add_test(NAME fit_game_choice_test COMMAND fit_game_choice_test)

# The Mii database: its build and CRC, the starter Miis against RFL's checks, edits, sharing between the games.
add_executable(fit_mii_test fit/tests/mii_test.cpp fit/src/mii_db.cpp fit/src/save_history.cpp)
target_include_directories(fit_mii_test PRIVATE fit/src host/include)
target_link_libraries(fit_mii_test PRIVATE qilin_rt qilin_warnings)
qilin_tool(fit_mii_test)
add_test(NAME fit_mii_test COMMAND fit_mii_test)

# The DSP's and AI's registers and the audio DMA's clock, without a microcode or a sound device.
add_executable(fit_audio_dma_test fit/tests/audio_dma_test.cpp fit/src/dsp.cpp)
target_include_directories(fit_audio_dma_test PRIVATE fit/src)
target_link_libraries(fit_audio_dma_test PRIVATE qilin_rt qilin_warnings)
qilin_tool(fit_audio_dma_test)
add_test(NAME fit_audio_dma_test COMMAND fit_audio_dma_test)

# The DSP's mailboxes, its ROM's loader and its control register (dsp.cpp), driven as the console's OS does.
add_executable(fit_dsp_control_test fit/tests/dsp_control_test.cpp fit/src/dsp.cpp)
target_include_directories(fit_dsp_control_test PRIVATE fit/src)
target_compile_definitions(fit_dsp_control_test PRIVATE DSP_TEST_GAME=fit)
target_link_libraries(fit_dsp_control_test PRIVATE qilin_rt qilin_warnings)
qilin_tool(fit_dsp_control_test)
add_test(NAME fit_dsp_control_test COMMAND fit_dsp_control_test)
# What must stop with a message that names it.
foreach(refused "name=12345678" "parameter=80F3D002" "place=00000123" "data=00000456" "program=62 bytes at 00100000")
    string(REGEX MATCH "^[a-z]+" what "${refused}")
    string(REGEX REPLACE "^[a-z]+=" "" message "${refused}")
    add_test(NAME fit_dsp_control_test_${what} COMMAND fit_dsp_control_test ${what})
    set_tests_properties(fit_dsp_control_test_${what} PROPERTIES PASS_REGULAR_EXPRESSION "${message}" FAIL_REGULAR_EXPRESSION "did not stop" TIMEOUT 60)
endforeach()

# The sound mixer (ax.cpp) on made-up sounds, with results worked out by hand. (The test has its own log(), fatal()
# and user_folder(): only the headers of qilin_rt and qilin_host.)
add_executable(fit_ax_test fit/tests/ax_test.cpp fit/src/ax.cpp)
target_include_directories(fit_ax_test PRIVATE fit/src runtime/include host/include)
target_link_libraries(fit_ax_test PRIVATE qilin_warnings)
qilin_tool(fit_ax_test)
add_test(NAME fit_ax_test COMMAND fit_ax_test)

# The Wii Remote's emulated sensors against KPAD's and KMPLS's math (motion.hpp).
add_executable(fit_motion_test fit/tests/motion_test.cpp fit/src/motion.cpp)
target_include_directories(fit_motion_test PRIVATE fit/src host/include)
target_link_libraries(fit_motion_test PRIVATE qilin_warnings)
qilin_tool(fit_motion_test)
add_test(NAME fit_motion_test COMMAND fit_motion_test)

# The Wii Balance Board: its memory's check, its sensors through Wii Fit's conversion, a real board's
# report (board.hpp).
add_executable(fit_board_test fit/tests/board_test.cpp fit/src/board.cpp)
target_include_directories(fit_board_test PRIVATE fit/src)
target_link_libraries(fit_board_test PRIVATE qilin_warnings)
qilin_tool(fit_board_test)
add_test(NAME fit_board_test COMMAND fit_board_test)
# The disc folder the game is given: taken as extracted, from its DATA partition or its sys folder;
# a disc image or an incomplete folder refused with what to do (fit/src/disc_folder.hpp).
add_executable(fit_disc_folder_test fit/tests/disc_folder_test.cpp)
target_include_directories(fit_disc_folder_test PRIVATE fit/src)
target_link_libraries(fit_disc_folder_test PRIVATE qilin_paths qilin_warnings)
qilin_tool(fit_disc_folder_test)
add_test(NAME fit_disc_folder_test COMMAND fit_disc_folder_test)

# Android's touch controls: the overlay's buttons, stick and lean pad as the player's controls and
# the simulated board's, and the Settings button, without Android (fit/src/android_touch.cpp, touch.hpp).
add_executable(fit_touch_test fit/tests/touch_test.cpp fit/src/android_touch.cpp)
target_include_directories(fit_touch_test PRIVATE fit/src host/include runtime/include)
target_link_libraries(fit_touch_test PRIVATE qilin_warnings)
qilin_tool(fit_touch_test)
add_test(NAME fit_touch_test COMMAND fit_touch_test)

# The strokes it draws through the games' own recognisers (Tennis, Boxing, Bowling, Charge!).
add_executable(fit_gesture_test fit/tests/gesture_test.cpp fit/src/motion.cpp)
target_include_directories(fit_gesture_test PRIVATE fit/src)
target_link_libraries(fit_gesture_test PRIVATE qilin_warnings)
qilin_tool(fit_gesture_test)
add_test(NAME fit_gesture_test COMMAND fit_gesture_test)

add_executable(qilin_analog_test host/tests/analog_test.cpp)
add_executable(qilin_wii_board_test host/tests/wii_board_test.cpp)
target_include_directories(qilin_wii_board_test PRIVATE host/include)
target_link_libraries(qilin_wii_board_test PRIVATE qilin_warnings)
add_test(NAME qilin_wii_board_test COMMAND qilin_wii_board_test)
add_executable(qilin_wii_ir_test host/tests/wii_ir_test.cpp)
target_include_directories(qilin_wii_ir_test PRIVATE host/include)
target_link_libraries(qilin_wii_ir_test PRIVATE qilin_warnings)
add_test(NAME qilin_wii_ir_test COMMAND qilin_wii_ir_test)
target_include_directories(qilin_analog_test PRIVATE host/include)
target_link_libraries(qilin_analog_test PRIVATE qilin_warnings)
qilin_tool(qilin_analog_test)
add_test(NAME qilin_analog_test COMMAND qilin_analog_test)
add_executable(qilin_pad_faces_test host/tests/pad_faces_test.cpp)
target_include_directories(qilin_pad_faces_test PRIVATE host/include)
target_link_libraries(qilin_pad_faces_test PRIVATE qilin_warnings)
qilin_tool(qilin_pad_faces_test)
add_test(NAME qilin_pad_faces_test COMMAND qilin_pad_faces_test)
if(QILIN_HOST)
    add_executable(qilin_audio_callback_test host/tests/audio_callback_test.cpp)
    target_link_libraries(qilin_audio_callback_test PRIVATE qilin_host SDL3::SDL3-static qilin_warnings)
    qilin_tool(qilin_audio_callback_test)
    add_test(NAME qilin_audio_callback_test COMMAND qilin_audio_callback_test)
    set_tests_properties(qilin_audio_callback_test PROPERTIES ENVIRONMENT "SDL_AUDIODRIVER=dummy;SDL_AUDIO_DEVICE_SAMPLE_FRAMES=128" TIMEOUT 90)
    # The sound on a device of 16 kHz: audio.cpp built once more, told so by the test (never heard).
    add_executable(qilin_low_rate_device_test host/tests/low_rate_device_test.cpp host/src/audio.cpp)
    target_compile_definitions(qilin_low_rate_device_test PRIVATE SDL_GetAudioDeviceFormat=low_rate_device_format)
    target_include_directories(qilin_low_rate_device_test PRIVATE runtime/include)
    target_link_libraries(qilin_low_rate_device_test PRIVATE qilin_host SDL3::SDL3-static qilin_warnings)
    qilin_tool(qilin_low_rate_device_test)
    add_test(NAME qilin_low_rate_device_test COMMAND qilin_low_rate_device_test)
    set_tests_properties(qilin_low_rate_device_test PROPERTIES TIMEOUT 60)
endif()

if(Python3_FOUND)
    add_test(NAME fit_timing_check_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/timing_check_test.py)
    # The Android setup's scripts (downloads, the SDK Manager's prompts, recovery), without downloading anything.
    add_test(NAME fit_android_builder_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_builder_test.py)
    # The Android app's table of the games against games.sh's and package-android.py's (they're kept by hand).
    add_test(NAME fit_android_games_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_games_test.py)
    # The Android app's launcher and game processes: Tap the game's own, touch passed along, the game's process ended.
    add_test(NAME fit_android_app_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_app_test.py)
    # The Android overlay's own pointer handling and layout, on a desktop Java where there is one.
    # GitHub's runners put an older Java first and name a 17 in JAVA_HOME_17_X64 (or _ARM64): FindJava looks at JAVA_HOME first.
    foreach(home "$ENV{JAVA_HOME_17_X64}" "$ENV{JAVA_HOME_17_ARM64}")
        if(home AND NOT DEFINED Java_JAVAC_EXECUTABLE)
            set(ENV{JAVA_HOME} "${home}")
        endif()
    endforeach()
    find_package(Java QUIET COMPONENTS Runtime Development)
    if(Java_VERSION VERSION_LESS 11)  # (the app's Java, List.of for one)
        set(Java_FOUND FALSE)
    endif()
    if(Java_FOUND)
        add_test(NAME fit_android_touch_layout_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/android_touch_test.py
                 --java ${Java_JAVA_EXECUTABLE} --javac ${Java_JAVAC_EXECUTABLE})
    endif()
endif()
if(Python3_FOUND AND UNIX)
    add_test(NAME fit_launcher_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/launcher_test.py)
endif()
find_program(QILIN_POWERSHELL NAMES pwsh powershell)
if(QILIN_POWERSHELL)
    add_test(NAME fit_powershell_syntax_test COMMAND ${QILIN_POWERSHELL} -NoProfile -ExecutionPolicy Bypass
             -File ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/powershell_syntax_test.ps1)
endif()
# Every shell script (fit.sh, the packaging and checks) parsed by sh and bash: bash once failed to
# parse a quote inside ${...} that sh took (Simpsons Road Rage's build script). fit.sh, the Linux
# and macOS players' build from source (no CI job runs it otherwise), also answers --help.
if(Python3_Interpreter_FOUND)
    add_test(NAME fit_shell_syntax_test COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/tests/shell_syntax_test.py)
    set_tests_properties(fit_shell_syntax_test PROPERTIES SKIP_RETURN_CODE 77)
endif()
find_program(QILIN_SH NAMES sh)
if(QILIN_SH)
    add_test(NAME fit_sh_help_test COMMAND ${QILIN_SH} -c "sh \"$1\" --help >/dev/null" sh
             ${CMAKE_CURRENT_SOURCE_DIR}/fit.sh)
    # The sh found's folder first on PATH: from a PowerShell, Git's sh, dirname and the rest
    # (Git\usr\bin) aren't on it, and the test failed with "sh: command not found".
    get_filename_component(QILIN_SH_DIR "${QILIN_SH}" DIRECTORY)
    set_tests_properties(fit_sh_help_test PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${QILIN_SH_DIR}")
endif()

# Bounded DOL loading, including an allocation-limited oversized-file regression.
# Not under the sanitizers: the test replaces the global operator new, which their runtimes
# define too (Clang's, linked whole, clash with it at the link).
if(NOT QILIN_SANITIZE)
    add_executable(qilin_dol_load_test recomp/tests/dol_load_test.cpp)
    target_link_libraries(qilin_dol_load_test PRIVATE qilin_dol qilin_warnings)
    if(COMMAND qilin_tool)
        qilin_tool(qilin_dol_load_test)
    endif()
    add_test(NAME qilin_dol_load_test COMMAND qilin_dol_load_test "${CMAKE_CURRENT_BINARY_DIR}/dol-load-check-$<CONFIG>")
endif()

# Malformed extracted-disc tables must stop before unsafe paths or directory walks.
add_executable(qilin_dvd_fst_test fit/tests/dvd_fst_test.cpp)
target_include_directories(qilin_dvd_fst_test PRIVATE fit/src runtime/include host/include)
target_link_libraries(qilin_dvd_fst_test PRIVATE qilin_warnings)
qilin_tool(qilin_dvd_fst_test)
add_test(NAME qilin_dvd_fst_test COMMAND qilin_dvd_fst_test "${CMAKE_CURRENT_BINARY_DIR}/dvd-fst-check-$<CONFIG>")

# The threads a picture waits for, ahead of the rest (thread_priority.hpp).
find_package(Threads REQUIRED)
add_executable(qilin_thread_priority_test host/tests/thread_priority_test.cpp host/src/thread_priority.cpp)
target_include_directories(qilin_thread_priority_test PRIVATE host/include)
target_link_libraries(qilin_thread_priority_test PRIVATE qilin_warnings Threads::Threads ${CMAKE_DL_LIBS})
add_test(NAME qilin_thread_priority_test COMMAND qilin_thread_priority_test)
add_test(NAME qilin_thread_priority_off_test COMMAND qilin_thread_priority_test off)
set_tests_properties(qilin_thread_priority_off_test PROPERTIES ENVIRONMENT "QILIN_PRIORITY=normal")
