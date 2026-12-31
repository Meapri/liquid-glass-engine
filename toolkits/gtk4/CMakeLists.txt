cmake_minimum_required(VERSION 3.25)
project(lumen-gtk4-glass LANGUAGES C CXX)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_compile_options(-Wall -Wextra)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk4>=4.12 gtk4-wayland)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
pkg_get_variable(SCANNER wayland-scanner wayland_scanner)

function(protocol name xml) # NAME-{client,server}-protocol.h and NAME.c
  add_custom_command(OUTPUT ${name}-client-protocol.h ${name}-server-protocol.h ${name}.c
    COMMAND ${SCANNER} client-header ${xml} ${name}-client-protocol.h
    COMMAND ${SCANNER} server-header ${xml} ${name}-server-protocol.h
    COMMAND ${SCANNER} private-code ${xml} ${name}.c
    DEPENDS ${xml} VERBATIM)
  add_library(${name} OBJECT ${CMAKE_CURRENT_BINARY_DIR}/${name}.c ${CMAKE_CURRENT_BINARY_DIR}/${name}-client-protocol.h)
  target_include_directories(${name} INTERFACE ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
protocol(lumen-glass-v1 ${CMAKE_CURRENT_SOURCE_DIR}/../../protocol/lumen-glass-v1.xml)

# Both lie in the same directory. Only the first one is a GIO module, see src/loader.c.
add_library(lumen-gtk4-glass MODULE src/loader.c)
target_link_options(lumen-gtk4-glass PRIVATE -Wl,--no-undefined -Wl,--as-needed)

add_library(core MODULE src/bridge.cpp src/client.cpp)
set_target_properties(core PROPERTIES PREFIX "" OUTPUT_NAME lumen-gtk4-glass-core)
target_include_directories(core PRIVATE src ../../qt-bridge/src)
target_link_libraries(core PRIVATE lumen-glass-v1 PkgConfig::GTK PkgConfig::WAYLAND)
target_link_options(core PRIVATE -Wl,--no-undefined -Wl,--as-needed)

set(MODULES "$ENV{HOME}/.local/lib/gio/modules" CACHE PATH "Directory to list in GIO_EXTRA_MODULES")
install(TARGETS lumen-gtk4-glass core LIBRARY DESTINATION ${MODULES})

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
