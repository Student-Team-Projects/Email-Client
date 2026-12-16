#pragma once

#include "core/error.hpp"
#include "core/paths.hpp"
#include "storage/sqlite.hpp"

namespace ec::storage {

// The client's database: data_dir/mail.db, holding the accounts and the mail cache
std::filesystem::path mail_database_file(const Paths& paths);

// Opens the client's database, creating the directories and the file if
// needed, makes it readable only by its owner (0600: it holds the user's mail) and
// brings the schema up to date. Each thread opens its own.
Result<Database> open_mail_database(const Paths& paths);

}  // namespace ec::storage
