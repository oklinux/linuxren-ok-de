cmake_minimum_required(VERSION 3.16)
project(okde_qtwebkit LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_library(X11_LIB X11 REQUIRED)
find_package(Qt5 REQUIRED COMPONENTS Core Gui Widgets WebKitWidgets)

add_library(okde_qtwebkit SHARED qtwebkit_plugin.cpp)
target_include_directories(okde_qtwebkit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_link_libraries(okde_qtwebkit PRIVATE
    Qt5::Core Qt5::Gui Qt5::Widgets Qt5::WebKitWidgets pthread ${X11_LIB})
set_target_properties(okde_qtwebkit PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "ok-de-engine-qtwebkit"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    INSTALL_RPATH "$ORIGIN"
)
target_compile_options(okde_qtwebkit PRIVATE -Wall -Wextra)
