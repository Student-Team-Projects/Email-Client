# The backend as the UI sees it: the account in use, syncing, and the cached
# folders, headers and bodies (fetched once, then served from the cache)
add_library(ec_service STATIC
    mail_service.cpp
)
target_include_directories(ec_service PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(ec_service
    PUBLIC ec_core ec_net ec_storage ec_sync
    PRIVATE ec_logging ec_warnings
)
