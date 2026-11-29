# spotlight-settings: graphical settings for spotlightd and spotlight-overlay.
# Built from the top-level project only: it reuses the daemon's configuration
# code (spotlight_core) and the overlay's settings class.
find_package(Qt6 REQUIRED COMPONENTS Widgets Network)
set(CMAKE_AUTOMOC ON)

add_executable(spotlight-settings
  src/main.cpp
  src/main_window.cpp
  src/daemon_link.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../overlay/src/settings.cpp)
target_include_directories(spotlight-settings PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../overlay/src)
target_link_libraries(spotlight-settings PRIVATE spotlight_core Qt6::Widgets Qt6::Network)
target_compile_definitions(spotlight-settings PRIVATE SETTINGS_VERSION="${PROJECT_VERSION}")

include(GNUInstallDirs)
install(TARGETS spotlight-settings RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
configure_file(spotlight-settings.desktop.in spotlight-settings.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/spotlight-settings.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
