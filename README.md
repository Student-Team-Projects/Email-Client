# Terminal Email Client

An email client for terminal users. Currently, it supports sending emails via any IMAP/SMTP server and retrieving received emails from the server.

## Usage

Run the `email_client` and enter your required information to login to your
email account (login, password and IMAP/SMTP server addresses).

_If updating from v1.0 to v2.0, you may need to remove the configuration file at
`~/.config/email_client/config.json`_.

## Installation

### Arch

Email-Client
[is avaliable on the Arch User Repository](https://aur.archlinux.org/packages/email-client).

### Manual Build

```sh
cmake -S . -B build
cmake --build build --parallel "$(nproc)"
./build/email_client
```

The first build downloads and compiles the dependencies, which takes a few minutes.

If you have [`just`](https://just.systems) installed, you can also use the
`build`, `run`, `buildrun` and `clean` recipes from the provided `Justfile`;
`just buildrun` builds and starts the client in one command.

## Development

### Local test mail server

`dev/mail-server.sh` runs a local [GreenMail](https://greenmail-mail-test.github.io/greenmail/)
server in Docker (or Podman), so the client can be tested without a real email
account. It requires `docker` or `podman`, `openssl` and `curl`.

```sh
dev/mail-server.sh run    # start the server if needed and run ./build/email_client against it
dev/mail-server.sh send   # send a test mail from bob to alice
dev/mail-server.sh down   # stop the server
```

Run `dev/mail-server.sh` without arguments to see all commands. With `just`:
`just dev-run`, `just mail-send`, `just mail-up`, `just mail-down`.

| Account | Password | SMTP | IMAP |
|---|---|---|---|
| `alice@localhost` | `alice` | `smtps://localhost:3465` | `imaps://localhost:3993` |
| `bob@localhost` | `bob` | `smtps://localhost:3465` | `imaps://localhost:3993` |

- `run` uses a separate client config, cache and log in `dev/.state/`, with both
  accounts already added. Your real config is not touched.
- The server's certificate is issued by a dev CA generated in `dev/.certs/`.
  `run` passes it to the client via `SSL_CERT_FILE`, so nothing is added to the
  system trust store. Running `./build/email_client` directly uses only the
  system CAs and rejects the dev server.
- GreenMail keeps mail in memory only, so stopping the server clears all
  mailboxes.

### Tests

Unit tests use [GoogleTest](https://google.github.io/googletest/) (with GMock).
They are off by default, so a normal build does not download GoogleTest.

```sh
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build --parallel "$(nproc)"
ctest --test-dir build/tests --output-on-failure
```

Or `just test`. Extra arguments go to `ctest`, e.g. `just test -R HtmlParser`
runs only the tests whose name matches `HtmlParser`.

All sources except `src/main.cpp` are built into libraries, which both the
client and the tests link against. CI (GitHub Actions) builds the project and
runs the tests on every pull request and on every push to `main`: on Arch, on
Ubuntu, and on Ubuntu with sanitizers. CI builds with `-DEC_WERROR=ON`, so a
warning in the new modules or the tests fails it.

Tests are labelled for `ctest -L`: `unit` (self-contained, the default kind)
and `integration` (tests using real services such as the local mail server;
their suite names end with `IntegrationTest`). `ctest` without `-L` runs both.

#### Sanitizers

```sh
cmake -S . -B build-san -DBUILD_TESTS=ON -DSANITIZE=address,undefined
cmake --build build-san --parallel "$(nproc)"
ctest --test-dir build-san/tests --output-on-failure
```

Or `just test-san`. `SANITIZE` is passed to `-fsanitize=`, and applies to our
code and the tests, not to the fetched libraries.

Conventions (see `tests/backend/html_parser_test.cpp` for an example):

- Test files mirror `src/`: tests for `src/backend/html_parser.cpp` go in
  `tests/backend/html_parser_test.cpp`. Add new files to `tests/CMakeLists.txt`.
- Suite name: the tested class or file + `Test`, e.g. `HtmlParserTest`.
- Test name: what the code should do, e.g. `DecodeQuotedPrintableDecodesHexEscapes`.
- Use `EXPECT_*` by default. Use `ASSERT_*` only when the rest of the test
  makes no sense after a failure, e.g. before using an element of a vector
  whose size was just checked.
- Unit tests must not use the network or the user's config. Use
  `ec::test::TempDir` (`tests/support/temp_dir.hpp`) for files, and pass a
  fake `EnvLookup` (`tests/support/fake_env.hpp`) instead of reading the real
  environment.

### Logging

The client logs to `$XDG_STATE_HOME/email_client/email_client.log`
(`~/.local/state/email_client/email_client.log` by default), never to the
terminal. The level is set at runtime with `EMAIL_CLIENT_LOG`: `debug`, `info`,
`warn` (default), `error` or `off`.

```sh
EMAIL_CLIENT_LOG=debug ./build/email_client
tail -f ~/.local/state/email_client/email_client.log
```

In code: `ec::log::info("synced {} messages", count);` (`src/logging/log.hpp`,
`std::format` syntax). Never log passwords or message contents.

### Code structure and conventions

The backend is being rewritten into modules, each its own CMake library, with
dependencies going only downwards:
`core → storage / mime / net → sync → service → frontend`. A module links only
the modules (and third-party libraries) it may use, so a wrong-way dependency
does not build. So far:

| Library | Directory | Contents | Depends on |
|---|---|---|---|
| `ec_core` | `src/core/` | `Result`/`Error`, shared types, `Paths` | the standard library only |
| `ec_logging` | `src/logging/` | `ec::log` | `ec_core` |
| `ec_storage` | `src/storage/` | SQLite wrappers, schema migrations, `AccountStore`, `MailRepository` | `ec_core`, `ec_logging`, SQLite (private) |
| `ec_net` | `src/net/` | `ImapSession` (IMAP over TLS: folders, UIDs and flags, envelopes) | `ec_core`, `ec_logging`, VMime (private) |
| `ec_sync` | `src/sync/` | `MailSync`: incremental sync from `ImapSession` into `MailRepository` | `ec_core`, `ec_net`, `ec_storage`, `ec_logging` |
| `ec_service` | `src/service/` | `MailService`: the account in use, sync, cached folders, headers and bodies, one kept IMAP connection | `ec_core`, `ec_net`, `ec_storage`, `ec_sync`, `ec_logging` |

The old code (`src/backend/`, `src/app.cpp`, `src/frontend/`) is still in
`email_client_core` until it is replaced. The HTML parser
(`src/backend/html_parser.*`) is not replaced: it moves into the new
`mime` module. New code follows these conventions:

- C++23, everything in `namespace ec` (sub-namespaces per module, e.g. `ec::log`).
- Files `snake_case.hpp` / `snake_case.cpp`; types `PascalCase`; functions,
  variables and constants `snake_case`; enumerators `PascalCase`.
- The public API does not throw: failures are returned as `ec::Result<T>`
  (`std::expected<T, ec::Error>`, see `src/core/error.hpp`).
- Use `std::format` (not `std::print`: GCC 13 on Ubuntu 24.04 lacks it).
- Format new files with `clang-format` (`.clang-format`). Old files are not
  reformatted.
- Warnings are on (`-Wall -Wextra -Wpedantic`, via `ec_warnings`): link
  `ec_warnings` privately into every new target.

#### Storage

The accounts (without passwords: those are in the system keyring) and the
mail cache live in one SQLite database (readable only by its owner),
`$XDG_DATA_HOME/email_client/mail.db`, opened with
`ec::storage::open_mail_database`. The schema is versioned with
`PRAGMA user_version`: a change to it is a new entry in
`src/storage/migrations.cpp`, never an edit of a released one. A database
connection (`Database`) and the repositories using it belong to one thread;
each thread opens its own connection (the file is in WAL mode, so the UI can
read while a worker writes). Tests use `Database::open_in_memory()`.

#### Sync

`ec::sync::MailSync` fills the database from the server
(`src/sync/mail_sync.hpp`). Given an `ImapSession` (`ec::net::connect_imap`)
and a `MailRepository`, `sync_account` makes the folder list follow the
server's, and in each folder transfers only what changed since the last sync:
envelopes of new messages (newest first, in batches of `SyncOptions::batch_size`,
each its own transaction), UIDs of deleted ones and changed `\Seen` flags. A
changed UIDVALIDITY drops the folder's cache and fetches it again. Message
bodies are not fetched by the sync.

The app reaches all of this through `ec::service::MailService`
(`src/service/mail_service.hpp`): `src/app.cpp` gives it the account in use
(the password comes from the keyring and stays in memory), syncs on login,
and reads the folders and headers from the cache. A message body is
downloaded the first time it is opened, cached in the raw form (text and
HTML) and parsed for display by `HtmlParser` each time. The service keeps one
IMAP connection and opens it again if the server closed it.

`ImapSession` hides VMime, so the sync is unit-tested with a fake server
(`tests/sync/mail_sync_test.cpp`). The real one is covered by integration
tests against the dev server (`tests/net/imap_session_integration_test.cpp`):
start it with `dev/mail-server.sh up`, then run `ctest -L integration`;
without the server these tests are skipped.

### Releases and notifications

Releases are driven by labels on pull requests. When a PR labelled
`release:patch`, `release:minor` or `release:major` is merged into `main`,
`.github/workflows/aur-release.yml`, after the CI passes:

1. bumps the last version tag accordingly (e.g. `2.1.0` → `2.1.1` / `2.2.0` / `3.0.0`),
2. builds and installs the package from `aur/PKGBUILD` in an Arch container,
3. tags the merge commit with the new version,
4. pushes the updated `PKGBUILD` and `.SRCINFO` to the
   [AUR package](https://aur.archlinux.org/packages/email-client).

A PR without one of these labels only runs the CI. With several, the biggest
bump wins. The label can also be added after the merge: then re-run the
workflow run of the merge commit. Nothing has to be edited by hand; the
version lives only in the git tags.

The team's Discord channel gets a message for every PR merged into `main`
(`.github/workflows/discord-pr-merged.yml`) and one for every release: success
when the new version is on the AUR, an error when the CI or the release failed.

Repository secrets (Settings → Secrets and variables → Actions):

| Secret | Value |
|---|---|
| `AUR_SSH_PRIVATE_KEY` | Private SSH key whose public key is on the AUR account maintaining the package |
| `DISCORD_WEBHOOK` | Discord webhook URL of the channel; without it the messages are skipped |

## License

This project is licensed under the GNU GPL version 3 (or later). See the
[COPYING](./COPYING) file for more details.
