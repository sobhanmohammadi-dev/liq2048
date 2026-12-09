cmake_minimum_required(VERSION 3.21)

project(Liq2048
        VERSION 2.0.0
        LANGUAGES C CXX
        DESCRIPTION "Physics-based blob merging puzzle in C++17 and SDL2"
        HOMEPAGE_URL "https://github.com/sobhanmohammadi-dev/Liq2048"
)

# Determinism across platforms: never fuse a*b+c into one rounding step. Apple clang and Android/iOS (ARM) fuse by default,
# x86 builds do not, so the same replay would otherwise drift apart between devices.
if(MSVC)
    add_compile_options(/fp:precise)
else()
    add_compile_options(-ffp-contract=off)
endif()


# ---------------------------------------------------------------------------
# Hardening: make memory-safety bugs harder to turn into a compromise of the user's device.
# Stack canaries, fortified libc calls, position-independent code, read-only relocations, non-executable stack
# (and the Windows equivalents: /GS, control-flow guard, ASLR, DEP). None of it changes behaviour.
# ---------------------------------------------------------------------------

if(NOT EMSCRIPTEN)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if(MSVC)
        add_compile_options(/GS /guard:cf)
        add_link_options(/DYNAMICBASE /NXCOMPAT /guard:cf)
    else()
        add_compile_options(-fstack-protector-strong -Wformat -Wformat-security)
        if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
            add_compile_options(-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR ANDROID)
            add_link_options(-Wl,-z,relro,-z,now -Wl,-z,noexecstack)
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
# C++ configuration
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------

option(LIQ_FETCH_DEPS "Download and build SDL2 and SDL2_ttf from source" OFF)
option(LIQ_BUILD_TESTS "Build the unit tests" ON)
option(LIQ_BUILD_TOOLS "Build developer tools" OFF)
option(LIQ_LTO "Enable link-time optimisation in Release builds" ON)
option(LIQ_STRIP "Strip symbols from the Release executable" ON)
option(LIQ_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------

if(ANDROID OR IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(LIQ_FETCH_DEPS ON CACHE BOOL "" FORCE)
endif()

if(LIQ_FETCH_DEPS)

    include(FetchContent)

    if(ANDROID)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
        set(BUILD_SHARED_LIBS ON CACHE BOOL "" FORCE)
    else()
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
        set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    endif()

    set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(SDL2TTF_INSTALL OFF CACHE BOOL "" FORCE)
    set(SDL2TTF_VENDORED ON CACHE BOOL "" FORCE)

    FetchContent_Declare(
            SDL2
            GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
            GIT_TAG release-2.30.9
            GIT_SHALLOW TRUE
    )

    FetchContent_Declare(
            SDL2_ttf
            GIT_REPOSITORY https://github.com/libsdl-org/SDL_ttf.git
            GIT_TAG release-2.22.0
            GIT_SHALLOW TRUE
            GIT_SUBMODULES external/freetype
    )

    FetchContent_MakeAvailable(SDL2 SDL2_ttf)

else()

    find_package(SDL2 CONFIG REQUIRED)
    find_package(SDL2_ttf CONFIG REQUIRED)

endif()

# ---------------------------------------------------------------------------
# SDL2 target selection
# ---------------------------------------------------------------------------

if(TARGET SDL2::SDL2)
    set(LIQ_SDL_TARGET SDL2::SDL2)
elseif(TARGET SDL2::SDL2-static)
    set(LIQ_SDL_TARGET SDL2::SDL2-static)
elseif(TARGET SDL2)
    set(LIQ_SDL_TARGET SDL2)
elseif(TARGET SDL2-static)
    set(LIQ_SDL_TARGET SDL2-static)
else()
    message(FATAL_ERROR
            "No compatible SDL2 target found. "
            "Expected SDL2::SDL2 or SDL2::SDL2-static."
    )
endif()

# ---------------------------------------------------------------------------
# SDL2_ttf target selection
# ---------------------------------------------------------------------------

if(TARGET SDL2_ttf::SDL2_ttf)
    set(LIQ_SDL_TTF_TARGET SDL2_ttf::SDL2_ttf)
elseif(TARGET SDL2_ttf::SDL2_ttf-static)
    set(LIQ_SDL_TTF_TARGET SDL2_ttf::SDL2_ttf-static)
elseif(TARGET SDL2_ttf)
    set(LIQ_SDL_TTF_TARGET SDL2_ttf)
elseif(TARGET SDL2::ttf)
    set(LIQ_SDL_TTF_TARGET SDL2::ttf)
else()
    message(FATAL_ERROR "No compatible SDL2_ttf target found.")
endif()

message(STATUS "Liq2048 SDL2 target: ${LIQ_SDL_TARGET}")
message(STATUS "Liq2048 SDL2_ttf target: ${LIQ_SDL_TTF_TARGET}")

# ---------------------------------------------------------------------------
# stb_vorbis
# ---------------------------------------------------------------------------

add_library(stb_vorbis STATIC
        third_party/stb_vorbis/stb_vorbis.c
)

target_include_directories(stb_vorbis
        PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb_vorbis"
)

if(NOT MSVC)
    target_compile_options(stb_vorbis PRIVATE -w)
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID)
    target_link_libraries(stb_vorbis PUBLIC m)
endif()

# ---------------------------------------------------------------------------
# Library modules
# ---------------------------------------------------------------------------

set(LIQ_MODULES base net i18n gfx audio save game battle shell)

function(liq_module name)
    cmake_parse_arguments(M "" "" "DIRS;DEPS" ${ARGN})
    set(srcs "")
    foreach(d ${M_DIRS})
        file(GLOB_RECURSE found CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${d}/*.cpp")
        list(APPEND srcs ${found})
    endforeach()
    list(FILTER srcs EXCLUDE REGEX ".*/src/main\\.cpp$")
    add_library(liq_${name} STATIC ${srcs})
    target_include_directories(liq_${name} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(liq_${name} PUBLIC ${M_DEPS})
    target_compile_definitions(liq_${name} PUBLIC LIQ_VERSION="${PROJECT_VERSION}")
endfunction()

liq_module(base   DIRS core          DEPS ${LIQ_SDL_TARGET})
liq_module(net    DIRS net           DEPS liq_base)
liq_module(i18n   DIRS i18n          DEPS liq_base)
liq_module(gfx    DIRS gfx           DEPS liq_base ${LIQ_SDL_TTF_TARGET})
liq_module(audio  DIRS audio        DEPS liq_base stb_vorbis)
liq_module(save   DIRS save         DEPS liq_base)
liq_module(game   DIRS game         DEPS liq_base liq_i18n liq_save)
liq_module(battle DIRS battle       DEPS liq_base liq_net liq_game liq_save)
liq_module(shell  DIRS app ui scenes DEPS liq_gfx liq_audio liq_i18n liq_game liq_battle liq_save liq_base)

# Android Release optimization
if(ANDROID)
    foreach(m ${LIQ_MODULES})
        target_compile_options(liq_${m} PRIVATE
                $<$<CONFIG:Release>:-O2>
                $<$<CONFIG:Release>:-fvisibility=hidden>
                $<$<CONFIG:Release>:-fvisibility-inlines-hidden>
        )
    endforeach()

    target_compile_options(stb_vorbis PRIVATE
            $<$<CONFIG:Release>:-O2>
            $<$<CONFIG:Release>:-fvisibility=hidden>
    )
endif()

if(WIN32)
    target_link_libraries(liq_net PUBLIC ws2_32)
endif()

add_library(liq_core INTERFACE)
foreach(m ${LIQ_MODULES})
    target_link_libraries(liq_core INTERFACE liq_${m})
endforeach()

# Compiler warnings
foreach(m ${LIQ_MODULES})
    if(MSVC)
        target_compile_options(liq_${m} PRIVATE /W4 /utf-8 /wd4244 /wd4267)
        target_compile_definitions(liq_${m} PRIVATE _CRT_SECURE_NO_WARNINGS)
        if(LIQ_WARNINGS_AS_ERRORS)
            target_compile_options(liq_${m} PRIVATE /WX)
        endif()
    else()
        target_compile_options(liq_${m} PRIVATE -Wall -Wextra -Wno-unused-parameter)
        if(LIQ_WARNINGS_AS_ERRORS)
            target_compile_options(liq_${m} PRIVATE -Werror)
        endif()
    endif()
endforeach()

# Dead-code elimination and LTO
if(NOT MSVC)
    foreach(m ${LIQ_MODULES})
        target_compile_options(liq_${m} PRIVATE -ffunction-sections -fdata-sections)
    endforeach()
    if(APPLE)
        set(LIQ_GC_LINK_FLAG -Wl,-dead_strip)
    else()
        set(LIQ_GC_LINK_FLAG -Wl,--gc-sections)
    endif()
endif()

if(LIQ_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT LIQ_IPO_OK OUTPUT LIQ_IPO_MSG LANGUAGES CXX)
    if(LIQ_IPO_OK)
        foreach(m ${LIQ_MODULES})
            set_property(TARGET liq_${m} PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
        endforeach()
        set(LIQ_USE_LTO ON)
    else()
        message(STATUS "LTO unavailable: ${LIQ_IPO_MSG}")
    endif()
endif()

# ---------------------------------------------------------------------------
# Main executable
# ---------------------------------------------------------------------------


# ---------------------------------------------------------------------------

if(ANDROID)

    add_library(liq2048 SHARED
            src/main.cpp
    )

    set_target_properties(liq2048 PROPERTIES
            OUTPUT_NAME "main"
    )

else()

    add_executable(liq2048
            src/main.cpp
    )

endif()

# Android Release optimization for main target
if(ANDROID)
    target_compile_options(liq2048 PRIVATE
            $<$<CONFIG:Release>:-O2>
            $<$<CONFIG:Release>:-fvisibility=hidden>
    )
endif()

target_link_libraries(liq2048
        PRIVATE
        liq_core
)

if(LIQ_USE_LTO)
    set_property(
            TARGET liq2048
            PROPERTY INTERPROCEDURAL_OPTIMIZATION ON
    )
endif()

if(LIQ_GC_LINK_FLAG)
    target_link_options(liq2048 PRIVATE
            ${LIQ_GC_LINK_FLAG}
    )
endif()

if(
        LIQ_STRIP
        AND CMAKE_BUILD_TYPE STREQUAL "Release"
        AND NOT MSVC
        AND NOT APPLE
        AND NOT ANDROID
)
    target_link_options(liq2048 PRIVATE -s)
endif()

if(TARGET SDL2::SDL2main)
    target_link_libraries(liq2048 PRIVATE SDL2::SDL2main)
endif()

# ---------------------------------------------------------------------------
# Windows configuration
# ---------------------------------------------------------------------------

if(WIN32)
    set_target_properties(liq2048 PROPERTIES
            WIN32_EXECUTABLE ON
    )
endif()

# ---------------------------------------------------------------------------
# iOS application bundle
# ---------------------------------------------------------------------------

if(IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")

    file(
            GLOB_RECURSE LIQ_IOS_ASSETS
            CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/*"
    )

    list(
            FILTER LIQ_IOS_ASSETS
            EXCLUDE REGEX "\\.gitkeep$"
    )

    foreach(f IN LISTS LIQ_IOS_ASSETS)

        file(
                RELATIVE_PATH rel
                "${CMAKE_CURRENT_SOURCE_DIR}"
                "${f}"
        )

        get_filename_component(dir "${rel}" DIRECTORY)

        set_source_files_properties("${f}" PROPERTIES
                MACOSX_PACKAGE_LOCATION "${dir}"
        )

    endforeach()

    set(LIQ_ICONS
            "${CMAKE_CURRENT_SOURCE_DIR}/ios/Assets.xcassets"
    )

    set_source_files_properties("${LIQ_ICONS}" PROPERTIES
            MACOSX_PACKAGE_LOCATION Resources
    )

    target_sources(liq2048 PRIVATE
            ${LIQ_IOS_ASSETS}
            ${LIQ_ICONS}
    )

    set_target_properties(liq2048 PROPERTIES

            MACOSX_BUNDLE ON
            OUTPUT_NAME "Liq2048"

            MACOSX_BUNDLE_INFO_PLIST
            "${CMAKE_CURRENT_SOURCE_DIR}/ios/Info.plist.in"

            MACOSX_BUNDLE_GUI_IDENTIFIER
            "dev.sobhanmohammadi.liq2048"

            MACOSX_BUNDLE_SHORT_VERSION_STRING
            "${PROJECT_VERSION}"

            MACOSX_BUNDLE_BUNDLE_VERSION
            "${PROJECT_VERSION}"

            XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER
            "dev.sobhanmohammadi.liq2048"

            XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"

            XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME
            "AppIcon"

            XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
            XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO"
            XCODE_ATTRIBUTE_ENABLE_BITCODE "NO"

    )

endif()

# ---------------------------------------------------------------------------
# Developer tools
# ---------------------------------------------------------------------------

if(LIQ_BUILD_TOOLS AND NOT ANDROID AND NOT IOS)

    add_executable(liq_audiogen
            tools/audiogen/main.cpp
            tools/audiogen/Synth.cpp
    )

    add_executable(liq_bench
            tools/bench/main.cpp
    )

    target_link_libraries(liq_bench
            PRIVATE
            liq_core
    )

    add_executable(liq_puzzlegen
            tools/puzzlegen/main.cpp
    )

    target_link_libraries(liq_puzzlegen
            PRIVATE
            liq_core
    )

endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

if(LIQ_BUILD_TESTS)

    enable_testing()

    add_executable(liq_tests
            tests/test_main.cpp
    )

    target_link_libraries(liq_tests
            PRIVATE
            liq_core
    )

    if(LIQ_USE_LTO)
        set_property(
                TARGET liq_tests
                PROPERTY INTERPROCEDURAL_OPTIMIZATION ON
        )
    endif()

    add_test(
            NAME liq_tests
            COMMAND liq_tests
    )

    set_tests_properties(liq_tests PROPERTIES
            WORKING_DIRECTORY "$<TARGET_FILE_DIR:liq_tests>"
    )

endif()

# ---------------------------------------------------------------------------
# Desktop assets
#
# IMPORTANT:
# These commands must appear AFTER liq_tests is created.
# ---------------------------------------------------------------------------

if(NOT ANDROID AND NOT IOS)

    # Copy game assets beside the main executable.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets")

        add_custom_command(
                TARGET liq2048
                POST_BUILD

                COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                "$<TARGET_FILE_DIR:liq2048>/assets"

                COMMENT "Copying game assets to liq2048..."
        )

    endif()

    # Copy fonts beside the main executable.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/fonts")

        add_custom_command(
                TARGET liq2048
                POST_BUILD

                COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/fonts"
                "$<TARGET_FILE_DIR:liq2048>/fonts"

                COMMENT "Copying fonts to liq2048..."
        )

    endif()

    # Copy assets beside the test executable.
    if(LIQ_BUILD_TESTS)

        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets")

            add_custom_command(
                    TARGET liq_tests
                    POST_BUILD

                    COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                    "$<TARGET_FILE_DIR:liq_tests>/assets"

                    COMMENT "Copying assets to liq_tests..."
            )

        endif()

        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/fonts")

            add_custom_command(
                    TARGET liq_tests
                    POST_BUILD

                    COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${CMAKE_CURRENT_SOURCE_DIR}/fonts"
                    "$<TARGET_FILE_DIR:liq_tests>/fonts"

                    COMMENT "Copying fonts to liq_tests..."
            )

        endif()

    endif()

endif()

# ---------------------------------------------------------------------------
# Install and packaging
# ---------------------------------------------------------------------------

if(
        NOT ANDROID
        AND NOT IOS
        AND CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR
)

    install(
            TARGETS liq2048
            RUNTIME DESTINATION .
    )

    install(
            DIRECTORY assets
            DESTINATION .
            PATTERN ".gitkeep" EXCLUDE
    )

    install(
            FILES
            README.md
            LICENSE
            CHANGELOG.md
            DESTINATION .
    )

    set(CPACK_PACKAGE_NAME "Liq2048")
    set(CPACK_PACKAGE_VENDOR "Sobhan Mohammadi")
    set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")

    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
            "${PROJECT_DESCRIPTION}"
    )

    set(CPACK_RESOURCE_FILE_LICENSE
            "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
    )

    set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
    set(CPACK_GENERATOR "ZIP;TGZ")

    include(CPack)

endif()
