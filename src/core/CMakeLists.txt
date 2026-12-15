# Types and utilities shared by every module. Only the standard library is
# allowed here (no VMime, Turbo Vision or SQLite), so it builds and is tested
# without them.
add_library(ec_core STATIC
    env.cpp
    error.cpp
    paths.cpp
)
target_include_directories(ec_core PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(ec_core PRIVATE ec_warnings)
