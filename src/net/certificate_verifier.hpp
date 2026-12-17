#pragma once

// Checks server certificates against the trusted root CAs. Includes VMime;
// used by the net module and by the old backend (src/backend/certificate.h).

#include <concepts>
#include <vector>
#include <vmime/vmime.hpp>

namespace ec::net {

using X509Ptr = vmime::shared_ptr<vmime::security::cert::X509Certificate>;
using ChainPtr = vmime::shared_ptr<vmime::security::cert::certificateChain>;

// Older VMime's defaultCertificateVerifier only accepts a chain if the *last*
// certificate the server sends was signed by a trusted root. Servers often
// send one certificate more: their root again, cross-signed by an older root
// (imap.gmail.com ends with GTS Root R1 signed by GlobalSign Root CA). Once the
// old root is gone from the system bundle, VMime rejects a server that OpenSSL
// and browsers accept. This verifier cuts the chain after the first
// certificate a trusted root signed, then lets VMime check it as before
// (who issued what, dates, host name).
//
// VMime fixed this itself in commit f15e5489 (December 2026): the TLS library
// now builds the certification path, and X509Certificate::verify is gone. The
// AUR package builds against VMime's latest master, the bundled build against
// PKGVER_VMIME, so both must compile: with a VMime that has no verify() this
// verifier changes nothing. It can go once PKGVER_VMIME includes that commit.
template <class Certificate>
constexpr bool can_check_signatures =
    requires(const Certificate& certificate, const vmime::shared_ptr<Certificate>& issuer) {
        { certificate.verify(issuer) } -> std::convertible_to<bool>;
    };
inline constexpr bool vmime_checks_only_the_last_certificate =
    can_check_signatures<vmime::security::cert::X509Certificate>;

class RootCaVerifier : public vmime::security::cert::defaultCertificateVerifier {
public:
    void set_root_cas(const std::vector<X509Ptr>& cas);

    void verify(const ChainPtr& chain, const vmime::string& hostname) override;

private:
    std::vector<X509Ptr> root_cas_;
};

// The start of `chain` up to and including the first certificate signed by
// one of `root_cas`; the whole chain if there is none (VMime then rejects it),
// and always with a VMime that checks the whole path itself.
ChainPtr trim_to_trusted_root(const ChainPtr& chain, const std::vector<X509Ptr>& root_cas);

}  // namespace ec::net
