#include "net/certificate_verifier.hpp"

namespace ec::net {

namespace cert = vmime::security::cert;

namespace {

// A template, so that the call to verify() is only compiled with a VMime
// that has it
template <class Certificate>
bool signed_by(const vmime::shared_ptr<Certificate>& certificate,
               const vmime::shared_ptr<Certificate>& issuer) {
    if constexpr (can_check_signatures<Certificate>) {
        return certificate->verify(issuer);
    } else {
        return false;
    }
}

}  // namespace

ChainPtr trim_to_trusted_root(const ChainPtr& chain, const std::vector<X509Ptr>& root_cas) {
    if (!chain || !vmime_checks_only_the_last_certificate) return chain;
    std::vector<vmime::shared_ptr<cert::certificate>> kept;
    for (size_t i = 0; i < chain->getCount(); ++i) {
        auto certificate = vmime::dynamicCast<cert::X509Certificate>(chain->getAt(i));
        if (!certificate) return chain;  // not X.509: leave it to VMime
        kept.push_back(certificate);
        for (const auto& root : root_cas) {
            if (signed_by(certificate, root)) {
                if (kept.size() == chain->getCount()) return chain;
                return vmime::make_shared<cert::certificateChain>(kept);
            }
        }
    }
    return chain;
}

void RootCaVerifier::set_root_cas(const std::vector<X509Ptr>& cas) {
    root_cas_ = cas;
    setX509RootCAs(cas);
}

void RootCaVerifier::verify(const ChainPtr& chain, const vmime::string& hostname) {
    defaultCertificateVerifier::verify(trim_to_trusted_root(chain, root_cas_), hostname);
}

}  // namespace ec::net
