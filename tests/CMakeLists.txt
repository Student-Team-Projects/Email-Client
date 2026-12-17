set(PKGVER_GOOGLETEST v1.17.0)

# GoogleTest is only linked into the test binary, so build it statically
# (the top-level CMakeLists.txt turns BUILD_SHARED_LIBS on)
set(BUILD_SHARED_LIBS OFF)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)

FetchContent_Declare(googletest
  URL https://github.com/google/googletest/archive/refs/tags/${PKGVER_GOOGLETEST}.tar.gz
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

# One test binary for the whole project. Test files mirror src/,
# e.g. src/backend/html_parser.cpp is tested in tests/backend/html_parser_test.cpp
add_executable(email_client_tests
  backend/html_parser_test.cpp
  core/error_test.cpp
  core/paths_test.cpp
  logging/log_test.cpp
  net/certificate_verifier_test.cpp
  net/imap_session_integration_test.cpp
  service/mail_service_test.cpp
  storage/account_store_test.cpp
  storage/mail_database_test.cpp
  storage/mail_repository_test.cpp
  storage/migrations_test.cpp
  storage/sqlite_test.cpp
  sync/mail_sync_test.cpp
)
target_include_directories(email_client_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# For the integration tests, which find the dev mail server's CA in dev/.certs
target_compile_definitions(email_client_tests PRIVATE EC_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(email_client_tests PRIVATE
  email_client_core
  ec_core
  ec_logging
  ec_net
  ec_service
  ec_storage
  ec_sync
  ec_vmime
  ec_warnings
  GTest::gmock_main
)

# ctest labels: `ctest -L unit` runs the fast, self-contained tests,
# `ctest -L integration` the ones using real services (e.g. the local mail
# server). Integration test suites are named *IntegrationTest.
gtest_discover_tests(email_client_tests
  TEST_FILTER "-*IntegrationTest.*"
  PROPERTIES LABELS unit
)
gtest_discover_tests(email_client_tests
  TEST_FILTER "*IntegrationTest.*"
  PROPERTIES LABELS integration
)
