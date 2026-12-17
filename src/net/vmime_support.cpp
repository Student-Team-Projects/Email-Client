#include "net/vmime_support.hpp"

#include <array>
#include <format>
#include <fstream>
#include <string>
#include <vector>

#include "logging/log.hpp"
#include "net/certificate_verifier.hpp"

namespace ec::net::detail {

namespace {

namespace vex = vmime::exceptions;

// Same locations as src/backend/certificate.h and dev/mail-server.sh
constexpr std::array ca_bundle_paths = {
    "/etc/ssl/cert.pem",                   // Arch, Alpine
    "/etc/ssl/certs/ca-certificates.crt",  // Debian, Ubuntu
    "/etc/pki/tls/certs/ca-bundle.crt",    // Fedora, RHEL
    "/etc/ssl/ca-bundle.pem",              // openSUSE
};

Result<std::vector<vmime::shared_ptr<vmime::security::cert::X509Certificate>>> load_root_cas(
    const EnvLookup& env) {
    std::ifstream file;
    std::string used;
    // Same override as OpenSSL and curl; dev/mail-server.sh uses it to trust its dev CA
    if (auto override_path = env("SSL_CERT_FILE")) {
        file.open(*override_path, std::ios::binary);
        if (!file) return fail(ErrorKind::Tls, "cannot open SSL_CERT_FILE " + *override_path);
        used = *override_path;
    } else {
        for (const char* path : ca_bundle_paths) {
            file.open(path, std::ios::binary);
            if (file) {
                used = path;
                break;
            }
            file.clear();
        }
        if (!file) return fail(ErrorKind::Tls, "no CA certificate bundle found");
    }

    std::vector<vmime::shared_ptr<vmime::security::cert::X509Certificate>> cas;
    try {
        vmime::utility::inputStreamAdapter in(file);
        vmime::security::cert::X509Certificate::import(in, cas);
    } catch (const std::exception& e) {
        return fail(ErrorKind::Tls, std::format("cannot read CA certificates from {}: {}", used,
                                                e.what()));
    }
    if (cas.empty()) return fail(ErrorKind::Tls, "no CA certificates in " + used);
    log::debug("net: loaded {} CA certificates from {}", cas.size(), used);
    return cas;
}

}  // namespace

Error to_error(const std::exception& e, std::string_view doing) {
    const auto kind = [&] {
        if (dynamic_cast<const vex::authentication_error*>(&e) != nullptr ||
            dynamic_cast<const vex::authentication_exception*>(&e) != nullptr) {
            return ErrorKind::Auth;
        }
        if (dynamic_cast<const vmime::security::cert::certificateException*>(&e) != nullptr ||
            dynamic_cast<const vex::tls_exception*>(&e) != nullptr) {
            return ErrorKind::Tls;
        }
        if (dynamic_cast<const vex::folder_not_found*>(&e) != nullptr ||
            dynamic_cast<const vex::message_not_found*>(&e) != nullptr) {
            return ErrorKind::NotFound;
        }
        if (dynamic_cast<const vex::operation_cancelled*>(&e) != nullptr) {
            return ErrorKind::Cancelled;
        }
        if (dynamic_cast<const vex::malformed_url*>(&e) != nullptr) {
            return ErrorKind::InvalidInput;
        }
        if (dynamic_cast<const vex::invalid_response*>(&e) != nullptr) {
            return ErrorKind::Parse;
        }
        // Connection, socket, timeout and command errors: the server or the
        // network; trying again later may help
        return ErrorKind::Network;
    }();
    return Error{kind, std::format("{}: {}", doing, e.what())};
}

Result<> require_tls(const vmime::shared_ptr<vmime::net::service>& service, const EnvLookup& env) {
    auto cas = load_root_cas(env);
    if (!cas) return std::unexpected(cas.error());

    auto verifier = vmime::make_shared<RootCaVerifier>();
    // Root CAs may issue server certificates. (setX509TrustedCerts would only
    // accept a server whose own certificate is on the list.)
    verifier->set_root_cas(*cas);
    service->setCertificateVerifier(verifier);

    // imaps:// is TLS from the start; for imap:// this makes STARTTLS mandatory
    service->setProperty("connection.tls", true);
    service->setProperty("connection.tls.required", true);
    return {};
}

}  // namespace ec::net::detail
