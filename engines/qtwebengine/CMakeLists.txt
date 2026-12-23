cmake_minimum_required(VERSION 3.16)
project(okde_qtwebengine LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(QT_MAJOR "6" CACHE STRING "Qt major version (5 or 6)")

if(QT_MAJOR EQUAL 6)
    find_library(X11_LIB X11 REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets WebChannel WebEngineWidgets)
    set(QT_LIBS Qt6::Core Qt6::Gui Qt6::Widgets Qt6::WebChannel Qt6::WebEngineWidgets)
    set(OUT_NAME "ok-de-engine-qtwebengine6")
elseif(QT_MAJOR EQUAL 5)
    find_package(Qt5 REQUIRED COMPONENTS Core Gui Widgets WebChannel WebEngineWidgets)
    set(QT_LIBS Qt5::Core Qt5::Gui Qt5::Widgets Qt5::WebChannel Qt5::WebEngineWidgets)
    set(OUT_NAME "ok-de-engine-qtwebengine5")
else()
    message(FATAL_ERROR "QT_MAJOR must be 5 or 6")
endif()

add_library(okde_qtwebengine SHARED qtwebengine_plugin.cpp)
target_include_directories(okde_qtwebengine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_link_libraries(okde_qtwebengine PRIVATE ${QT_LIBS} dl pthread ${X11_LIB})
set_target_properties(okde_qtwebengine PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "${OUT_NAME}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    INSTALL_RPATH "$ORIGIN"
)
target_compile_options(okde_qtwebengine PRIVATE -Wall -Wextra)