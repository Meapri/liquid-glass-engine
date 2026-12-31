cmake_minimum_required(VERSION 3.22)
project(lumen-qt6-glass LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra)

# Checked against the running Qt in bridge.cpp.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets GuiPrivate)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

set(ENGINE ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN})
# wl_protocol(KIND XML OUT) with KIND client-header, server-header or private-code
function(wl_protocol kind xml out)
  add_custom_command(OUTPUT ${GEN}/${out} COMMAND ${WAYLAND_SCANNER} ${kind} ${xml} ${GEN}/${out} DEPENDS ${xml} VERBATIM)
endfunction()
wl_protocol(client-header ${ENGINE}/protocol/lumen-glass-v1.xml lumen-glass-v1-client.h)
wl_protocol(private-code ${ENGINE}/protocol/lumen-glass-v1.xml lumen-glass-v1.c)

# The card encoding is the one of qt-bridge, so there is a single one in the engine.
add_library(glass OBJECT src/bridge.cpp src/bridge.hpp src/tracker.cpp src/tracker.hpp src/style.cpp src/style.hpp
  ${GEN}/lumen-glass-v1.c ${GEN}/lumen-glass-v1-client.h)
target_include_directories(glass PUBLIC src ${GEN} ${ENGINE}/qt-bridge/src)
target_link_libraries(glass PUBLIC Qt6::Widgets Qt6::GuiPrivate PkgConfig::WAYLAND_CLIENT ${CMAKE_DL_LIBS})

add_library(lumen-qt6-glass MODULE src/plugin.cpp src/lumen-glass.json)
target_link_libraries(lumen-qt6-glass PRIVATE glass)
target_link_options(lumen-qt6-glass PRIVATE -Wl,--no-undefined)
# build/plugins works as a QT_PLUGIN_PATH
set_target_properties(lumen-qt6-glass PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/plugins/styles)

# cmake --install build --prefix ~/.local   puts it where QT_PLUGIN_PATH=~/.local/lib/qt6/plugins finds it
install(TARGETS lumen-qt6-glass LIBRARY DESTINATION lib/qt6/plugins/styles)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
