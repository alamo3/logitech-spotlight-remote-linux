cmake_minimum_required(VERSION 3.20)
project(spotlight VERSION 0.1.0 LANGUAGES CXX)

# Builds both programs. Each directory is also a complete project on its own.
#   spotlightd         device daemon, no dependencies beyond the kernel headers
#   spotlight-overlay  on-screen highlight / magnifier / laser, needs Qt 6
option(BUILD_OVERLAY "Build the on-screen overlay (needs Qt 6)" ON)

enable_testing()
add_subdirectory(daemon)

if(BUILD_OVERLAY)
  find_package(Qt6 QUIET COMPONENTS Gui Network DBus)
  if(Qt6_FOUND)
    add_subdirectory(overlay)
  else()
    message(WARNING "Qt 6 (Gui, Network, DBus) not found: building the daemon only")
  endif()
endif()
