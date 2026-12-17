#include "net/certificate_verifier.hpp"

namespace ec::net {

namespace cert = vmime::security::cert;

ChainPtr trim_to_trusted_root(const ChainPtr& chain, const std::vector<X509Ptr>& root_cas) {
    if (!chain) return chain;
    std::vector<vmime::shared_ptr<cert::certificate>> kept;
    for (size_t i = 0; i < chain->getCount(); ++i) {
        auto certificate = vmime::dynamicCast<cert::X509Certificate>(chain->getAt(i));
        if (!certificate) return chain;  // not X.509: leave it to VMime
        kept.push_back(certificate);
        for (const auto& root : root_cas) {
            if (certificate->verify(root)) {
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
