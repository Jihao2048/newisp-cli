# 3.20 is the floor: it is what Ubuntu 22.04 ships and what the CMake versions
# bundled with recent Visual Studio and Homebrew provide. CMake 4.x refuses
# projects that ask for a policy version below 3.5, so this also keeps the build
# working on the newest toolchains.
cmake_minimum_required(VERSION 3.20)

project(newisp
    VERSION 1.1.2
    DESCRIPTION "STC MCU programmer (serial + USB HID), cross-platform CLI"
    # C is enabled for the vendored hidapi backends, which are plain C. The
    # rest of the project is C++, and nothing else is written in C.
    LANGUAGES C CXX)

# ---------------------------------------------------------------------------
#  Language level
# ---------------------------------------------------------------------------
# C++17 is the floor: the code uses std::string_view-free constructs but relies
# on inline variables, std::make_unique and if-init. Nothing here needs newer.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

# ---------------------------------------------------------------------------
#  Source encoding
# ---------------------------------------------------------------------------
# The log messages in this project are Chinese, and the source files are UTF-8.
# MSVC defaults to the system ANSI code page (936/GBK on a Chinese Windows),
# which mangles those string literals into "newline in constant" errors.
#
# Two things are done about it, because either alone is fragile:
#
#   * /utf-8 tells MSVC the source and the execution character set are both
#     UTF-8. This is the authoritative fix.
#   * Every file is saved with a UTF-8 BOM, which is what Visual Studio itself
#     writes and what GCC/Clang also accept. It keeps the files unambiguous
#     even when compiled by a tool that ignores the flag.

if(MSVC)
    add_compile_options(/utf-8 /W4 /permissive-)
    # /W4 is noisy about the C++ standard library on some MSVC versions; the
    # ported protocol code is C++17-clean, so keep the external headers quiet.
    add_compile_options(/external:W0)
else()
    add_compile_options(-Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
#  Options
# ---------------------------------------------------------------------------
# USB HID support is required, not optional. It is the only transport the 8051U
# family has, so a build without it would be a build that cannot program part of
# the catalogue -- and it would fail silently, at run time, on somebody's bench.
#
#   Windows      the backend talks to the system HID class driver through
#                hid.dll and SetupAPI, both of which ship with the operating
#                system, so nothing external is needed.
#   macOS/Linux  hidapi, which wraps IOKit and hidraw. Its source is vendored
#                under third_party/hidapi and compiled into the build, so there
#                is no hidapi package to install and the binary does not depend
#                on a system libhidapi. Only the system libraries hidapi itself
#                uses (libudev on Linux, IOKit/CoreFoundation on macOS) are
#                taken from the host; see third_party/hidapi/README.md.

option(NEWISP_BUILD_TESTS "Build the unit tests" OFF)

# The language this build speaks. Only that table is compiled in; the other
# language is not in the binary. English is the source language of the message
# table and Chinese is the project's primary audience, so both are first class:
#
#   cmake -DNEWISP_LANG=zh-CN   Chinese (default)
#   cmake -DNEWISP_LANG=en      English
#
# To ship both, configure twice into two build directories.
set(NEWISP_LANG "zh-CN" CACHE STRING "Output language: zh-CN or en")
set_property(CACHE NEWISP_LANG PROPERTY STRINGS "zh-CN" "en")

string(TOLOWER "${NEWISP_LANG}" NEWISP_LANG_LC)
if(NEWISP_LANG_LC STREQUAL "zh-cn" OR NEWISP_LANG_LC STREQUAL "zh")
    set(NEWISP_LANG_CODE_DEFINE NEWISP_LANG_CODE_CHINESE=1)
elseif(NEWISP_LANG_LC STREQUAL "en" OR NEWISP_LANG_LC MATCHES "^en[-_]")
    set(NEWISP_LANG_CODE_DEFINE NEWISP_LANG_CODE_ENGLISH=1)
else()
    message(FATAL_ERROR
        "NEWISP_LANG must be zh-CN or en, got '${NEWISP_LANG}'")
endif()
message(STATUS "Output language: ${NEWISP_LANG}")

if(NOT WIN32)
    # hidapi is vendored in third_party/hidapi, not taken from the system.
    #
    # Building against a system libhidapi ties the binary to the soname and
    # version of the machine that built it: a release binary produced on one
    # distribution refuses to start on another, and the user has to install
    # libhidapi-dev before the tool works at all. Compiling the backend in
    # removes both problems, and lets CI drop its apt step.
    #
    # The backends still need system libraries that every target provides:
    # libudev on Linux (normally shipped with systemd) and IOKit /
    # CoreFoundation on macOS, plus the kernel headers (linux/hidraw.h).
    if(APPLE)
        add_library(newisp_hidapi STATIC third_party/hidapi/mac/hid.c)
    else()
        add_library(newisp_hidapi STATIC third_party/hidapi/linux/hid.c)
    endif()

    target_include_directories(newisp_hidapi
        PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hidapi
    )
    # The linux backend includes "hidapi.h" beside it (relative to its own
    # upstream layout, that file sits in hidapi/), and mac/hid.c reaches into
    # ../src/core by relative path. Both work because the sources keep their
    # upstream directory structure; these are the directories that need to be
    # reachable for the quoted includes.
    target_include_directories(newisp_hidapi PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hidapi/hidapi
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/hidapi/mac
    )

    set_target_properties(newisp_hidapi PROPERTIES POSITION_INDEPENDENT_CODE ON)

    # Third-party code: do not inherit the project's -Wall -Wextra (/W4). The
    # compiler still gets its defaults; only the project's own warnings flags
    # are dropped, so an upstream release that trips -Wextra cannot turn this
    # build noisy.
    target_compile_options(newisp_hidapi PRIVATE
        $<$<C_COMPILER_ID:MSVC>:/W0>
        $<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>
    )

    if(NOT APPLE)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(UDEV QUIET libudev)
        endif()
        if(UDEV_FOUND)
            target_include_directories(newisp_hidapi PRIVATE ${UDEV_INCLUDE_DIRS})
            target_link_directories(newisp_hidapi PRIVATE ${UDEV_LIBRARY_DIRS})
            target_link_libraries(newisp_hidapi PRIVATE ${UDEV_LIBRARIES})
        else()
            target_link_libraries(newisp_hidapi PRIVATE udev)
        endif()
    endif()
endif()

# ---------------------------------------------------------------------------
#  Core library: chip tables, Intel HEX parsing, ISP protocols
# ---------------------------------------------------------------------------
# This target is pure C++ with no platform dependencies at all, which is what
# lets the same protocol code build on all three platforms.

add_library(newisp_core STATIC
    src/core/chip_table.cpp
    src/core/chip_logic.cpp
    src/core/hex_file.cpp
    src/core/i18n.cpp
)

target_include_directories(newisp_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)

# The message tables live next to the translations they belong to, not in the
# public header directory: text_en.inc is the reference table and src/i18n/
# holds one file per language. i18n.cpp includes them by relative path, so only
# the source directory has to be visible here.
set_property(SOURCE src/core/i18n.cpp APPEND PROPERTY
    OBJECT_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/include/newisp/text_en.inc
        ${CMAKE_CURRENT_SOURCE_DIR}/src/i18n/text_zh_cn.inc
)

target_compile_features(newisp_core PUBLIC cxx_std_17)

# Only the selected language's table is compiled. This is a PRIVATE definition
# because nothing outside i18n.cpp needs to know; public code asks Tr() for a
# string instead of branching on the language.
target_compile_definitions(newisp_core PRIVATE ${NEWISP_LANG_CODE_DEFINE})

# The protocol layer is header-only and pulls in <thread>; nothing else is
# needed on any of the three platforms.
find_package(Threads REQUIRED)
target_link_libraries(newisp_core PUBLIC Threads::Threads)

# ---------------------------------------------------------------------------
#  Transport library: serial port + USB HID device access
# ---------------------------------------------------------------------------
# Everything platform-specific is confined to this target.

add_library(newisp_transport STATIC
    src/transport/serial_channel.cpp
    src/transport/serial_enum.cpp
    src/transport/hid_channel.cpp
)

if(WIN32)
    target_sources(newisp_transport PRIVATE src/transport/serial_channel_win32.cpp)
else()
    target_sources(newisp_transport PRIVATE src/transport/serial_channel_posix.cpp)
endif()

target_link_libraries(newisp_transport PUBLIC newisp_core)

# USB HID is part of the product, not a switch; see the Options section. The
# definition is PUBLIC because newisp/hid_channel.h checks it.
target_compile_definitions(newisp_transport PUBLIC NEWISP_HAVE_HID=1)

# serial_channel_impl.h is a private header shared by the three transport
# translation units, so the directory has to be on the include path.
target_include_directories(newisp_transport PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/transport)

if(WIN32)
    # The Windows HID backend links against the system HID class driver.
    # hid.lib carries both the HidD_* class accessors and the HidP_* report
    # parser (HidP_GetCaps); setupapi covers device enumeration. Neither needs
    # to be shipped, so the Windows build has no external dependency.
    target_link_libraries(newisp_transport PRIVATE setupapi hid)
elseif(APPLE)
    # IOKit provides the serial device list on macOS.
    find_library(IOKIT_FRAMEWORK IOKit REQUIRED)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_link_libraries(newisp_transport PRIVATE
        ${IOKIT_FRAMEWORK} ${COREFOUNDATION_FRAMEWORK})
endif()

if(NOT WIN32)
    # The vendored hidapi backend. PUBLIC rather than PRIVATE so the include
    # directory reaches hid_channel.cpp, which includes <hidapi/hidapi.h>.
    target_link_libraries(newisp_transport PUBLIC newisp_hidapi)
endif()

# ---------------------------------------------------------------------------
#  CLI executable
# ---------------------------------------------------------------------------

add_executable(newisp
    src/cli/main.cpp
    src/cli/options.cpp
    src/cli/session.cpp
)

target_link_libraries(newisp PRIVATE newisp_transport)

# The version string is quoted here because the compile definition ends up in a
# command line: without the escaped quotes MSVC would see NEWISP_VERSION=1.0.0
# and reject it as an invalid numeric literal.
#
# It is defined on newisp_core rather than on the executable because i18n.cpp
# is where it is wrapped into a plain const char* (i18n::BuildVersion) for
# everyone else to use.
target_compile_definitions(newisp_core PRIVATE
    NEWISP_VERSION="${PROJECT_VERSION}")

if(WIN32)
    # Console subsystem: this is a command-line tool, so no WinMain.
    target_link_libraries(newisp PRIVATE setupapi hid)
endif()

install(TARGETS newisp RUNTIME DESTINATION bin)

# ---------------------------------------------------------------------------
#  Tests
# ---------------------------------------------------------------------------

if(NEWISP_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
