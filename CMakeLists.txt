cmake_minimum_required(VERSION 3.22)

# The version is the git tag; the AUR release workflow picks it from PR labels
project(email_client
  LANGUAGES CXX
)

find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBSECRET REQUIRED IMPORTED_TARGET libsecret-1)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(BUILD_SHARED_LIBS ON)

# == PACKAGE VERSIONS ==
set(PKGVER_JSON v3.12.0)
set(PKGVER_LIBXML2 v2.15.0)
set(PKGVER_SQLITE3 v3.50.2)
set(PKGVER_VMIME 2cfa8185f9c11fc38a56e90a8bd048759b45585c)
set(PKGVER_TVISION 85aaeca0999c8b53006c556ccda063f143d259ca)

option(BUILD_TESTS "Build the unit tests (fetches GoogleTest)" OFF)

option(EXTERNAL_VMIME "If OFF, then build VMime and link to it for development" OFF)
option(EXTERNAL_SQLITE "If OFF, then build SQLite3 and link to it for development" OFF)
option(EXTERNAL_LIBXML2 "If OFF, then build LibXml2 and link to it for development" OFF)

option(EC_WERROR "Treat warnings in our own targets as errors (on in CI)" OFF)
set(SANITIZE "" CACHE STRING
  "Comma-separated sanitizers for our code and tests, e.g. address,undefined")

set(_deferred_link_libraries ";")
function(deferred_link_libraries)
  set(_deferred_link_libraries "${_deferred_link_libraries};${ARGN}" PARENT_SCOPE)
endfunction(deferred_link_libraries)

set(_deferred_link_directories ";")
function(deferred_link_directories)
  set(_deferred_link_directories "${_deferred_link_directories};${ARGN}" PARENT_SCOPE)
endfunction(deferred_link_directories)

set(_deferred_include_directories ";")
function(deferred_include_directories)
  set(_deferred_include_directories "${_deferred_include_directories};${ARGN}" PARENT_SCOPE)
endfunction(deferred_include_directories)

# == FETCH LIBRARIES =================================================
include(FetchContent)
include(ExternalProject)

set(FETCHCONTENT_UPDATES_DISCONNECTED ON)
set(FETCHCONTENT_QUIET OFF)

# TVISION
FetchContent_Declare(tvision
  GIT_REPOSITORY https://github.com/magiblot/tvision.git
  GIT_TAG        ${PKGVER_TVISION}
  GIT_PROGRESS   TRUE
# ^ no GIT_SHALLOW: a shallow clone only has the branch tip, so a pinned commit can't be checked out
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(tvision)
deferred_link_libraries(
  PRIVATE tvision
)

# JSON
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/${PKGVER_JSON}/json.tar.xz
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(nlohmann_json)
deferred_link_libraries(
  nlohmann_json::nlohmann_json
)

# libxml2
FetchContent_Declare(libxml2
  URL https://github.com/GNOME/libxml2/archive/refs/tags/${PKGVER_LIBXML2}.tar.gz
  EXCLUDE_FROM_ALL
)
if (NOT EXTERNAL_LIBXML2)
  # libxml2's own tests are not built, so keep them out of ctest
  set(LIBXML2_WITH_TESTS OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(libxml2)
else()
  find_package(libxml2 REQUIRED)
endif()
deferred_link_libraries(
  LibXml2::LibXml2
)

# sqlite3
FetchContent_Declare(sqlite3
  GIT_REPOSITORY https://github.com/sjinks/sqlite3-cmake.git
  GIT_TAG ${PKGVER_SQLITE3}
  GIT_PROGRESS TRUE
  GIT_SHALLOW TRUE
  EXCLUDE_FROM_ALL
)
if (NOT EXTERNAL_SQLITE)
  FetchContent_MakeAvailable(sqlite3)
else()
  find_package(SQLite3 REQUIRED)
endif()
deferred_link_libraries(
  PRIVATE SQLite::SQLite3
)

# NOTE: VMime is a library long-overdue for an update to it's build infrastructure
# FetchContent misbehaved, littered our source directory and failed to build.
# TLDR: It really wants to be installed globally, but that's annoying for us so
#   we don't let it. Instead we use the ExternalProject cannon to make it work.

if(NOT EXTERNAL_VMIME)
  set(VMIME_INSTALL_DIR ${CMAKE_BINARY_DIR}/_deps/external-vmime)
  ExternalProject_Add(vmime
  GIT_REPOSITORY https://github.com/kisli/vmime.git
  GIT_TAG ${PKGVER_VMIME}
  GIT_PROGRESS TRUE
  PREFIX ${VMIME_INSTALL_DIR}
  CMAKE_ARGS -DCMAKE_INSTALL_PREFIX=${VMIME_INSTALL_DIR}
    -DCMAKE_BUILD_TYPE=Release
    -DVMIME_HAVE_MESSAGING_PROTO_SENDMAIL=OFF
# ^ above requires the sendmail util. we don't need it for now, so let's minimize deps while we can.
    -DVMIME_HAVE_SASL_SUPPORT=OFF
# ^ above requires the gsasl library; same as above, disabled until required.
    -DVMIME_BUILD_SAMPLES=OFF
# ^ above requires gtk, this is giant bloat we don't need.
    -DVMIME_BUILD_DOCUMENTATION=OFF
# ^ this also fails due to some doxygen issues, but it's not a big deal.
    -DVMIME_BUILD_STATIC_LIBRARY=OFF
    -DVMIME_BUILD_SHARED_LIBRARY=ON
# ^ NOTE: As much as I'd like to link statically, I gave up after fighting w/ the archaic VMime CMake for ~6 hours, 
#       we just live with the fact that vmime must be linked dynamically
  )
  deferred_include_directories(${VMIME_INSTALL_DIR}/include)
  deferred_link_directories(${VMIME_INSTALL_DIR}/lib)
  deferred_link_libraries(
    -lvmime
  )
else()
  find_package(vmime REQUIRED)
  deferred_include_directories(${vmime_INCLUDE_DIRS})
  deferred_link_libraries(
    -lvmime ${VMIME_LIBRARIES}
  )
endif()


# VMime as a target for the new modules (the old code uses the deferred
# variables above). SYSTEM: warnings in VMime's headers are not ours, and
# would fail -DEC_WERROR=ON builds.
add_library(ec_vmime INTERFACE)
if(NOT EXTERNAL_VMIME)
  target_include_directories(ec_vmime SYSTEM INTERFACE ${VMIME_INSTALL_DIR}/include)
  target_link_directories(ec_vmime INTERFACE ${VMIME_INSTALL_DIR}/lib)
  target_link_libraries(ec_vmime INTERFACE -lvmime)
else()
  target_include_directories(ec_vmime SYSTEM INTERFACE ${vmime_INCLUDE_DIRS})
  target_link_libraries(ec_vmime INTERFACE -lvmime ${VMIME_LIBRARIES})
endif()

# == END FETCH LIBRARIES ===============================================

# Sanitizers apply to everything defined below (our code and GoogleTest), not to
# the fetched libraries above, so their own bugs do not fail our tests
if(SANITIZE)
  add_compile_options(-fsanitize=${SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer)
  add_link_options(-fsanitize=${SANITIZE})
endif()

# Warnings for the new modules and the tests; the old code is not held to them
add_library(ec_warnings INTERFACE)
target_compile_options(ec_warnings INTERFACE
  -Wall -Wextra -Wpedantic
  $<$<BOOL:${EC_WERROR}>:-Werror>
)

# New modules, each its own library. Dependencies only go down
# (core -> storage/mime/net -> sync -> service -> frontend), and a module
# links only what it may use, so a dependency going the wrong way fails to
# compile or link instead of creeping in.
add_subdirectory(src/core)
add_subdirectory(src/logging)
add_subdirectory(src/storage)
add_subdirectory(src/net)
add_subdirectory(src/sync)
add_subdirectory(src/service)

# All sources except main.cpp go into a static library, so the tests can link
# against the same code as the email_client executable
add_library(email_client_core STATIC
  src/app.cpp
)
message("libs ${_deferred_link_libraries}")
message("libdirs ${_deferred_link_directories}")
message("incdirs ${_deferred_include_directories}")

if(NOT EXTERNAL_VMIME)
  # VMime is an ExternalProject, so CMake doesn't know our sources need its headers
  # and library; without this, parallel builds compile them before VMime is installed
  add_dependencies(email_client_core vmime)
endif()

# Include headers and subdirectories
target_include_directories(email_client_core PUBLIC src)
target_include_directories(email_client_core PUBLIC ${_deferred_include_directories})

add_subdirectory(src/backend)
add_subdirectory(src/frontend)

# Dependencies are PUBLIC, so everything linking email_client_core (the executable
# and the tests) gets their headers and libraries too
list(REMOVE_ITEM _deferred_link_libraries PRIVATE)
target_link_libraries(email_client_core PUBLIC ${_deferred_link_libraries} ec_core ec_logging ec_service PkgConfig::LIBSECRET)
target_link_directories(email_client_core PUBLIC ${_deferred_link_directories})

# Define the email_client executable
add_executable(email_client
  src/main.cpp
)
target_link_libraries(email_client PRIVATE email_client_core)

if(BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
