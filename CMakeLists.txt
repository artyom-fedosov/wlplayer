cmake_minimum_required(VERSION 4.5)

project(player LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(PkgConfig REQUIRED)
# Conan's package folders change when a dependency is rebuilt (e.g. a new
# patch): query pkg-config at every configure instead of keeping its cached
# results (stale library paths), and configure again after each
# `conan install`, which rewrites the toolchain file.
foreach(_prefix GST WAYLAND LIBDECOR CURL CAIRO)
    unset(__pkg_config_checked_${_prefix} CACHE)
endforeach()
if(CMAKE_TOOLCHAIN_FILE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_TOOLCHAIN_FILE}")
endif()
pkg_check_modules(GST REQUIRED IMPORTED_TARGET
    gstreamer-1.0 gstreamer-base-1.0 gstreamer-audio-1.0 gstreamer-video-1.0 gstreamer-wayland-1.0)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client wayland-cursor)
# Drawing the on-screen controls (src/controls.cpp).
# Conan's cairo is static, so add pixman, its Requires.private dependency.
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo pixman-1)
# libdecor owns the xdg-shell toplevel and draws client-side decorations
# when the compositor (e.g. GNOME) does not provide server-side ones.
pkg_check_modules(LIBDECOR REQUIRED IMPORTED_TARGET libdecor-0)
# HTTP range requests for YouTube streams (src/httpsrc.cpp).
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)

add_executable(player src/main.cpp src/controls.cpp src/gst.cpp src/httpsrc.cpp src/wayland.cpp)
target_sources(player PRIVATE
    FILE_SET CXX_MODULES FILES
        src/wayland.cppm
        src/gst.cppm
        src/location.cppm
        src/media.cppm
        src/httpsrc.cppm
        src/controls.cppm)
target_link_libraries(player PRIVATE PkgConfig::GST PkgConfig::WAYLAND PkgConfig::LIBDECOR PkgConfig::CURL PkgConfig::CAIRO)
target_compile_definitions(player PRIVATE GST_USE_UNSTABLE_API)
target_compile_options(player PRIVATE -Wall -Wextra)

