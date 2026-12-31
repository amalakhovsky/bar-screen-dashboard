cmake_minimum_required(VERSION 3.22)
project(bar-screen-dashboard VERSION 2.0.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

include(FetchContent)
include(GNUInstallDirs)
find_package(PkgConfig REQUIRED)
pkg_check_modules(DEPS REQUIRED IMPORTED_TARGET
  wayland-client wayland-egl egl opengl gio-unix-2.0 pangocairo gdk-pixbuf-2.0
  libpulse libpulse-mainloop-glib libcurl)
pkg_get_variable(WL_PROTOCOLS wayland-protocols pkgdatadir)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

# ---- libraries built from source, pinned
# projectM 4 (the Milkdrop engine) isn't packaged by most distributions yet; it is linked
# statically, so nothing else has to be installed.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)
set(ENABLE_PLAYLIST OFF)
set(ENABLE_INSTALL OFF)
set(ENABLE_SYSTEM_PROJECTM_EVAL OFF)
FetchContent_Declare(projectm
  GIT_REPOSITORY https://github.com/projectM-visualizer/projectm.git
  GIT_TAG v4.1.8 GIT_SHALLOW TRUE EXCLUDE_FROM_ALL)
FetchContent_Declare(json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.12.0 GIT_SHALLOW TRUE EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(projectm json)

# ---- Wayland protocols
set(PROTO_DIR ${CMAKE_CURRENT_BINARY_DIR}/protocols)
file(MAKE_DIRECTORY ${PROTO_DIR})
set(PROTO_SRC)
foreach(xml
    ${WL_PROTOCOLS}/stable/xdg-shell/xdg-shell.xml
    ${WL_PROTOCOLS}/stable/viewporter/viewporter.xml
    ${WL_PROTOCOLS}/staging/ext-idle-notify/ext-idle-notify-v1.xml
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-layer-shell-unstable-v1.xml
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/dpms.xml
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/fake-input.xml
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/kde-output-device-v2.xml
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/kde-output-management-v2.xml)
  get_filename_component(n ${xml} NAME_WE)
  add_custom_command(OUTPUT ${PROTO_DIR}/${n}.h ${PROTO_DIR}/${n}.c
    COMMAND ${WAYLAND_SCANNER} client-header ${xml} ${PROTO_DIR}/${n}.h
    COMMAND ${WAYLAND_SCANNER} private-code ${xml} ${PROTO_DIR}/${n}.c
    DEPENDS ${xml} VERBATIM)
  list(APPEND PROTO_SRC ${PROTO_DIR}/${n}.c ${PROTO_DIR}/${n}.h)
endforeach()

add_executable(bar-screen-dashboard
  src/main.cpp src/config.cpp src/window.cpp src/audio.cpp src/media.cpp src/feeds.cpp
  src/paint.cpp src/visualizer.cpp src/scene.cpp src/sleepclock.cpp ${PROTO_SRC})
target_include_directories(bar-screen-dashboard PRIVATE ${PROTO_DIR})
target_compile_options(bar-screen-dashboard PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers>)
target_link_libraries(bar-screen-dashboard PRIVATE PkgConfig::DEPS projectM nlohmann_json::nlohmann_json)

install(TARGETS bar-screen-dashboard RUNTIME DESTINATION .)
install(DIRECTORY data/ DESTINATION data)
