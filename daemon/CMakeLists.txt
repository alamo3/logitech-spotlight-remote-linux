cmake_minimum_required(VERSION 3.20)
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/../VERSION" SPOTLIGHT_VERSION LIMIT_COUNT 1)
project(spotlightd VERSION ${SPOTLIGHT_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
add_compile_options(-Wall -Wextra -Wpedantic)

include(GNUInstallDirs)

# Everything except main(): no I/O dependencies beyond the kernel headers.
add_library(spotlight_core STATIC
  src/hidpp.cpp
  src/spotlight.cpp
  src/discovery.cpp
  src/uinput.cpp
  src/mapper.cpp
  src/config.cpp
  src/ipc.cpp)
target_include_directories(spotlight_core PUBLIC src)

add_executable(spotlightd src/main.cpp)
target_link_libraries(spotlightd PRIVATE spotlight_core)
target_compile_definitions(spotlightd PRIVATE SPOTLIGHTD_VERSION="${PROJECT_VERSION}")

install(TARGETS spotlightd RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
configure_file(spotlightd.service.in spotlightd.service @ONLY)
# share/systemd/user is on the user-unit search path for ~/.local, /usr/local and /usr
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/spotlightd.service
        DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user)

enable_testing()
add_executable(replay_test tests/replay_test.cpp)
target_link_libraries(replay_test PRIVATE spotlight_core)
target_compile_definitions(replay_test PRIVATE
  CAPTURE_LOG="${CMAKE_CURRENT_SOURCE_DIR}/../docs/captures/divert.log"
  HOLD_LOG="${CMAKE_CURRENT_SOURCE_DIR}/../docs/captures/hold-next-back.log")
add_test(NAME replay COMMAND replay_test)
