find_package(Threads REQUIRED)

add_library(ec_logging STATIC
    log.cpp
    logging.cpp  # legacy logging::log, used by the old backend
)
target_include_directories(ec_logging PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(ec_logging
    PUBLIC ec_core Threads::Threads
    PRIVATE ec_warnings
)
