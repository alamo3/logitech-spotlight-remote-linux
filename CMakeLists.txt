cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/VERSION" SPOTLIGHT_VERSION LIMIT_COUNT 1)
project(spotlight VERSION ${SPOTLIGHT_VERSION} LANGUAGES CXX)

# Builds both programs. Each directory is also a complete project on its own.
#   spotlightd         device daemon, no dependencies beyond the kernel headers
#   spotlight-overlay  on-screen highlight / magnifier / laser, needs Qt 6
#   spotlight-settings settings window, needs Qt 6 Widgets
option(BUILD_OVERLAY "Build the on-screen overlay (needs Qt 6)" ON)

# The udev rule only takes effect under a system prefix, so it is installed by
# default for /usr (packages) and left to a manual copy otherwise.
if(CMAKE_INSTALL_PREFIX STREQUAL "/usr")
  set(udev_default ON)
else()
  set(udev_default OFF)
endif()
option(INSTALL_UDEV_RULE "Install the udev rule to <prefix>/lib/udev/rules.d" ${udev_default})

enable_testing()
add_subdirectory(daemon)

if(BUILD_OVERLAY)
  find_package(Qt6 QUIET COMPONENTS Gui Network DBus)
  if(Qt6_FOUND)
    add_subdirectory(overlay)
    find_package(Qt6 QUIET COMPONENTS Widgets)
    if(Qt6Widgets_FOUND)
      add_subdirectory(settings)     # spotlight-settings, the settings window
    else()
      message(WARNING "Qt 6 Widgets not found: not building spotlight-settings")
    endif()
  else()
    message(WARNING "Qt 6 (Gui, Network, DBus) not found: building the daemon only")
  endif()
endif()

if(INSTALL_UDEV_RULE)
  # always lib, never lib64: that is where udev looks
  install(FILES udev/70-spotlight.rules DESTINATION lib/udev/rules.d)
endif()

# ---- packages: cpack -G DEB / cpack -G RPM -------------------------------
# Configure with -DCMAKE_INSTALL_PREFIX=/usr. Build on the OLDEST release to be
# supported: the binaries then run there and on everything newer, and each
# distribution's package manager supplies its own Qt.
set(SPOTLIGHT_PACKAGE_CONTACT
    "spotlightd maintainers (https://github.com/alamo3/logitech-spotlight-remote-linux)"
    CACHE STRING "Maintainer field of the packages")
set(SPOTLIGHT_PACKAGE_LICENSE "unspecified" CACHE STRING "License field of the packages")

set(CPACK_PACKAGE_NAME "spotlightd")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_CONTACT "${SPOTLIGHT_PACKAGE_CONTACT}")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/alamo3/logitech-spotlight-remote-linux")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Daemon and on-screen pointer for the Logitech Spotlight presentation remote")
set(CPACK_PACKAGE_DESCRIPTION
    "spotlightd handles the hold and double-click controls of the Logitech Spotlight remote (scroll, volume, keystrokes, vibration); spotlight-overlay draws the highlight, magnifier and laser pointer while the main button is held.")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_STRIP_FILES ON)

set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)          # library dependencies from the binaries
# the Wayland shell plugin is loaded at run time, so no library link reveals it
set(CPACK_DEBIAN_PACKAGE_DEPENDS "layer-shell-qt")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-wayland")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${CMAKE_CURRENT_SOURCE_DIR}/packaging/postinst")

set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_LICENSE "${SPOTLIGHT_PACKAGE_LICENSE}")
set(CPACK_RPM_PACKAGE_GROUP "Applications/System")
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/postinst")
# directories that belong to other packages
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/lib/udev /usr/lib/udev/rules.d /usr/share/applications
    /usr/share/systemd /usr/share/systemd/user)

include(CPack)
