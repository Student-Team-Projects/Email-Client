#include "storage/mail_database.hpp"

#include <format>
#include <system_error>

#include "storage/migrations.hpp"

namespace ec::storage {

std::filesystem::path mail_database_file(const Paths& paths) {
    return paths.data_dir / "mail.db";
}

Result<Database> open_mail_database(const Paths& paths) {
    if (auto r = paths.ensure_exist(); !r) return std::unexpected(r.error());
    const auto file = mail_database_file(paths);

    auto db = Database::open(file);
    if (!db) return db;

    // Database::open creates the file with 0600; this fixes a file that
    // existed before with other permissions
    std::error_code error;
    std::filesystem::permissions(
        file, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, error);
    if (error) {
        return fail(ErrorKind::Storage, std::format("cannot set permissions of {}: {}",
                                                    file.string(), error.message()));
    }

    if (auto r = migrate(*db); !r) return std::unexpected(r.error());
    return db;
}

}  // namespace ec::storage
