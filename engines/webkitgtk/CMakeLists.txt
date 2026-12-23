cmake_minimum_required(VERSION 3.16)
project(okde_webkitgtk LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0)
pkg_check_modules(WEBKIT QUIET IMPORTED_TARGET webkit2gtk-4.0)
if(NOT WEBKIT_FOUND)
    pkg_check_modules(WEBKIT REQUIRED IMPORTED_TARGET webkit2gtk-4.1)
endif()
pkg_check_modules(JSONC REQUIRED IMPORTED_TARGET json-c)
find_package(Threads REQUIRED)

add_library(okde_webkitgtk SHARED webkitgtk_plugin.c)
target_include_directories(okde_webkitgtk PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_link_libraries(okde_webkitgtk PRIVATE
    PkgConfig::GTK3 PkgConfig::WEBKIT PkgConfig::JSONC Threads::Threads)
set_target_properties(okde_webkitgtk PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "ok-de-engine-webkitgtk"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    INSTALL_RPATH "$ORIGIN"
)
target_compile_options(okde_webkitgtk PRIVATE -Wall -Wextra)