# CMakeLists.txt
#
# Build instructions for the vscpl2drv-variable driver: Linux (also the
# Raspberry Pi, 32-bit and 64-bit), Windows and macOS.
#
# Copyright (c) 2000-2026 Åke Hedman and contributors, the VSCP Project
#
# SPDX-License-Identifier: MIT
#
# This file is distributed under the MIT license.
# See LICENSE for the complete license text.
#

cmake_minimum_required(VERSION 3.16)

# Parse the version from src/version.h first
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/version.h" VERSION_H_CONTENT)

foreach(COMPONENT MAJOR MINOR PATCH)
  string(REGEX MATCH "#define[ \t]+VSCPL2DRV_VARIABLE_${COMPONENT}_VERSION[ \t]+([0-9]+)" VERSION_MATCH "${VERSION_H_CONTENT}")
  if(NOT VERSION_MATCH)
    message(FATAL_ERROR "Missing or invalid VSCPL2DRV_VARIABLE_${COMPONENT}_VERSION in src/version.h")
  endif()
  set(VERSION_${COMPONENT} "${CMAKE_MATCH_1}")
endforeach()

set(PROJECT_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")

project(vscpl2drv-variable VERSION ${PROJECT_VERSION} LANGUAGES CXX C)
set(PACKAGE_AUTHOR "Ake Hedman, the VSCP Project")

message(STATUS "Project version: ${PROJECT_VERSION}")

file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/cmake")
configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.h.in"
  "${CMAKE_CURRENT_BINARY_DIR}/version_generated.h"
  @ONLY
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# readdir/stat on 32-bit systems (armhf) with large inode numbers
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_compile_definitions(_FILE_OFFSET_BITS=64)
endif()

if(MSVC)
  # spdlog/fmt need UTF-8 source
  add_compile_options(/utf-8)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
# Visual Studio puts files in Release/ unless told otherwise
foreach(CONFIG_TYPE Debug Release RelWithDebInfo MinSizeRel)
  string(TOUPPER ${CONFIG_TYPE} CONFIG_UPPER)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${PROJECT_BINARY_DIR}")
  set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${PROJECT_BINARY_DIR}")
  set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${PROJECT_BINARY_DIR}")
endforeach()

option(BUILD_TESTING "Build the tests" ON)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# On Linux the files go where a Debian package puts them (/usr/share/...),
# unless another prefix is given
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "/usr" CACHE PATH "Install prefix" FORCE)
endif()

include(GNUInstallDirs)

# Where the VSCP daemon looks for Level II drivers (Linux)
set(VSCP_LEVEL2_DRV_DIR /var/lib/vscp/drivers/level2)

# Man page (Linux and macOS, needs pandoc)
if(NOT WIN32)
  add_subdirectory(man)
endif()

#   ===========================  Dependencies  ===========================
#
# Only the VSCP headers (the event structure, classes, types and error codes)
# are used: no VSCP source file is compiled in. Mongoose (with its own TLS)
# is compiled into the driver, so it needs no OpenSSL, expat or pthreads
# library on any system.

include(FetchContent)

set(VSCP_FETCH_CONTENT_OPTIONS)
if(NOT CMAKE_VERSION VERSION_LESS "3.18")
  list(APPEND VSCP_FETCH_CONTENT_OPTIONS SOURCE_SUBDIR "__vscp_sources_only__")
endif()
if(NOT CMAKE_VERSION VERSION_LESS "3.24")
  list(APPEND VSCP_FETCH_CONTENT_OPTIONS DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
endif()

FetchContent_Declare(
  vscp
  # A pinned source tarball: no git history or submodules are fetched.
  # curl -sL https://codeload.github.com/grodansparadis/vscp/tar.gz/<commit> | sha256sum
  URL https://codeload.github.com/grodansparadis/vscp/tar.gz/b77097bc44cb4b210497d453f82ad177edae2f62
  URL_HASH SHA256=c01641ab0b1507a8631e4251d1d88369169508de71dc08311d5e6dd86d3d7b02
  ${VSCP_FETCH_CONTENT_OPTIONS}
)
if(CMAKE_VERSION VERSION_LESS "3.18")
  FetchContent_GetProperties(vscp)
  if(NOT vscp_POPULATED)
    FetchContent_Populate(vscp)
  endif()
else()
  FetchContent_MakeAvailable(vscp)
endif()

FetchContent_Declare(
  spdlog
  GIT_REPOSITORY https://github.com/gabime/spdlog.git
  GIT_TAG v1.17.0
)
FetchContent_MakeAvailable(spdlog)

FetchContent_Declare(
  nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG v3.12.0
)
FetchContent_MakeAvailable(nlohmann_json)

# Mongoose for the optional websocket interface, with its own TLS (no OpenSSL)
FetchContent_Declare(
  mongoose
  GIT_REPOSITORY https://github.com/cesanta/mongoose.git
  GIT_TAG 91b87a6bd8568f101680d4fc0db3d8773f74eb6c # 7.24
)
FetchContent_GetProperties(mongoose)
if(NOT mongoose_POPULATED)
  FetchContent_Populate(mongoose)
endif()

add_library(mongoose-static STATIC ${mongoose_SOURCE_DIR}/mongoose.c)
target_include_directories(mongoose-static PUBLIC ${mongoose_SOURCE_DIR})
target_compile_definitions(mongoose-static PUBLIC MG_TLS=MG_TLS_BUILTIN MG_ENABLE_LOG=1)
set_target_properties(mongoose-static PROPERTIES C_VISIBILITY_PRESET hidden)
if(WIN32)
  target_link_libraries(mongoose-static PUBLIC ws2_32)
endif()

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

#   ===========================  The driver  ===========================

# The parts that are tested on their own
add_library(variable-core STATIC
  ./src/measurement.cpp
  ./src/vartype.cpp
  ./src/varstore.cpp
  ./src/wsapi.cpp
  ./src/users.cpp
  ./src/report.cpp
)
target_include_directories(variable-core PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${vscp_SOURCE_DIR}/src/vscp/common
)
# Mongoose for MD5 and address parsing (users)
target_link_libraries(variable-core PUBLIC nlohmann_json::nlohmann_json mongoose-static)
set_target_properties(variable-core PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)

add_library(${PROJECT_NAME} SHARED
  ./src/vscpl2drv-variable.cpp
  ./src/variable.cpp
  ./src/wsserver.cpp
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
  PROJECT_VERSION_MAJOR=${VERSION_MAJOR}
  PROJECT_VERSION_MINOR=${VERSION_MINOR}
  PROJECT_VERSION_PATCH=${VERSION_PATCH}
)

target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_BINARY_DIR}
  ${vscp_SOURCE_DIR}/src/vscp/common
)

# Only the driver API (VSCPOpen, VSCPRead, ...) is exported
set_target_properties(${PROJECT_NAME} PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)

target_link_libraries(${PROJECT_NAME} PRIVATE
  variable-core
  mongoose-static
  spdlog::spdlog_header_only
  nlohmann_json::nlohmann_json
  Threads::Threads
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Keep the driver's own copies of spdlog/fmt symbols private
  target_link_options(${PROJECT_NAME} PRIVATE -Wl,--exclude-libs,ALL)
endif()

#   ===========================  Tests  ===========================
#
# test-varstore checks the variables, the register space, aggregates,
# persistence and the websocket commands. test-variable loads the driver
# through the Level II driver API and talks to it as a node: registers,
# the protocol events, reports and the websocket.

if(BUILD_TESTING)
  enable_testing()
  add_executable(test-varstore ./tests/test_varstore.cpp)
  target_link_libraries(test-varstore PRIVATE variable-core)
  add_test(NAME test-varstore COMMAND test-varstore)

  add_executable(test-variable ./tests/test-variable.cpp)
  target_link_libraries(test-variable PRIVATE variable-core mongoose-static Threads::Threads ${CMAKE_DL_LIBS})
  add_dependencies(test-variable ${PROJECT_NAME})
  add_test(NAME test-variable COMMAND test-variable $<TARGET_FILE:${PROJECT_NAME}>)
  set_tests_properties(test-varstore test-variable PROPERTIES TIMEOUT 180)
endif()

#   ===========================  Install  ===========================

if(WIN32)
  install(TARGETS ${PROJECT_NAME}
          RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
          LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR})
  install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/README.md DESTINATION .)
  install(FILES ${CMAKE_SOURCE_DIR}/resources/windows/variable.json
          DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/vscpl2drv-variable/")
elseif(APPLE)
  install(TARGETS ${PROJECT_NAME} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  install(FILES ${CMAKE_SOURCE_DIR}/LICENSE ${CMAKE_SOURCE_DIR}/README.md
          DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/vscpl2drv-variable/")
  install(FILES ${CMAKE_SOURCE_DIR}/resources/macos/variable.json
          DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/vscpl2drv-variable/")
else()
  install(TARGETS ${PROJECT_NAME} LIBRARY DESTINATION ${VSCP_LEVEL2_DRV_DIR})
  install(FILES ${CMAKE_SOURCE_DIR}/resources/linux/variable.json
          DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/vscpl2drv-variable/")
endif()

#   ===========================  cpack  ===========================

set(CPACK_PACKAGE_NAME ${PROJECT_NAME})
set(CPACK_PACKAGE_DESCRIPTION "VSCP Level II driver that keeps measurements in variables")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "VSCP Level II driver that keeps measurements in variables, serves them as the registers of a Level II node and over a websocket, and reports them as events")
set(CPACK_PACKAGE_VENDOR "the VSCP Project")
set(CPACK_PACKAGE_CONTACT "akhe@vscp.org")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_VERSION_MAJOR "${VERSION_MAJOR}")
set(CPACK_PACKAGE_VERSION_MINOR "${VERSION_MINOR}")
set(CPACK_PACKAGE_VERSION_PATCH "${VERSION_PATCH}")
set(CPACK_PACKAGE_FILE_NAME "${PROJECT_NAME}_${PROJECT_VERSION}")
set(CPACK_SOURCE_PACKAGE_FILE_NAME "${PROJECT_NAME}_${PROJECT_VERSION}")

if(WIN32)
  set(CPACK_GENERATOR "ZIP")
elseif(APPLE)
  set(CPACK_GENERATOR "TGZ")
else()
  set(CPACK_GENERATOR "DEB;TGZ")
  set(CPACK_SET_DESTDIR ON)
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  if(CMAKE_CROSSCOMPILING)
    # dpkg-shlibdeps can not read the libraries of another architecture, and
    # a cross-built package would then have no Depends at all. The Raspberry
    # Pi builds (Debian bookworm, GCC 12) need these; the CI checks the glibc
    # version against the library. -DCPACK_DEBIAN_PACKAGE_DEPENDS=... overrides.
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
    if(NOT CPACK_DEBIAN_PACKAGE_DEPENDS)
      set(CPACK_DEBIAN_PACKAGE_DEPENDS "libc6 (>= 2.34), libgcc-s1 (>= 3.0), libstdc++6 (>= 12)")
    endif()
  else()
    set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  endif()
  set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
  set(CPACK_DEBIAN_PACKAGE_SECTION "net")
endif()

include(CPack)
