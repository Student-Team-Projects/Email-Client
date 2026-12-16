# Keeping the local mail cache in step with the server: from net (IMAP) into
# storage (SQLite)
add_library(ec_sync STATIC
    mail_sync.cpp
)
target_include_directories(ec_sync PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(ec_sync
    PUBLIC ec_core ec_net ec_storage
    PRIVATE ec_logging ec_warnings
)
