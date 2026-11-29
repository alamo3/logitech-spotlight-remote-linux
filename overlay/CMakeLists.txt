cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../VERSION" SPOTLIGHT_VERSION LIMIT_COUNT 1)
project(spotlight-overlay VERSION ${SPOTLIGHT_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra -Wpedantic)

include(GNUInstallDirs)
find_package(Qt6 REQUIRED COMPONENTS Gui Network DBus)
# Wayland overlay surfaces (KDE, wlroots, COSMIC). Without it only X11 works.
find_package(LayerShellQt QUIET)

add_executable(spotlight-overlay
  src/main.cpp
  src/controller.cpp
  src/daemon_client.cpp
  src/overlay_window.cpp
  src/screen_grabber.cpp
  src/settings.cpp)
target_link_libraries(spotlight-overlay PRIVATE Qt6::Gui Qt6::Network Qt6::DBus)
target_compile_definitions(spotlight-overlay PRIVATE OVERLAY_VERSION="${PROJECT_VERSION}")
if(LayerShellQt_FOUND)
  target_link_libraries(spotlight-overlay PRIVATE LayerShellQt::Interface)
  target_compile_definitions(spotlight-overlay PRIVATE HAVE_LAYER_SHELL)
  # Two calls are newer than LayerShellQt 6.0; both are optional refinements.
  include(CheckCXXSourceCompiles)
  set(CMAKE_REQUIRED_LIBRARIES LayerShellQt::Interface Qt6::Gui)
  check_cxx_source_compiles("#include <LayerShellQt/Window>
    int main() { static_cast<LayerShellQt::Window *>(nullptr)->setScreen(nullptr); }"
    LAYER_SHELL_HAS_SET_SCREEN)
  check_cxx_source_compiles("#include <LayerShellQt/Window>
    int main() { static_cast<LayerShellQt::Window *>(nullptr)->setActivateOnShow(false); }"
    LAYER_SHELL_HAS_ACTIVATE_ON_SHOW)
  unset(CMAKE_REQUIRED_LIBRARIES)
  foreach(feature LAYER_SHELL_HAS_SET_SCREEN LAYER_SHELL_HAS_ACTIVATE_ON_SHOW)
    if(${feature})
      target_compile_definitions(spotlight-overlay PRIVATE ${feature})
    endif()
  endforeach()
else()
  message(WARNING "LayerShellQt not found: building without Wayland support")
endif()

install(TARGETS spotlight-overlay RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# The desktop entry is what authorises the overlay to capture the screen
# through KWin (X-KDE-DBUS-Restricted-Interfaces); it is hidden from menus.
configure_file(spotlight-overlay.desktop.in spotlight-overlay.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/spotlight-overlay.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# share/systemd/user is on the user-unit search path for ~/.local, /usr/local and /usr
configure_file(spotlight-overlay.service.in spotlight-overlay.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/spotlight-overlay.service
        DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user)
