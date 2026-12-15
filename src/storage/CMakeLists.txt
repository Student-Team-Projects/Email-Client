# The local database: SQLite wrappers, the schema and the repositories for
# accounts and the mail cache. Uses SQLite, but its headers do not include
# sqlite3.h, so SQLite is linked privately and does not leak to its users.
add_library(ec_storage STATIC
    account_store.cpp
    mail_database.cpp
    mail_repository.cpp
    migrations.cpp
    sqlite.cpp
)
target_include_directories(ec_storage PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(ec_storage
    PUBLIC ec_core
    PRIVATE ec_logging ec_warnings SQLite::SQLite3
)
