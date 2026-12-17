#include "net/certificate_verifier.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace cert = vmime::security::cert;
using ec::net::RootCaVerifier;
using ec::net::trim_to_trusted_root;
using ec::net::X509Ptr;

// See tests/net/certs/README.md: the same shape as what imap.gmail.com sends
X509Ptr load(const std::string& name) {
    std::ifstream file(std::string(EC_SOURCE_DIR) + "/tests/net/certs/" + name,
                       std::ios::binary);
    std::stringstream pem;
    pem << file.rdbuf();
    const std::string data = pem.str();
    auto certificate = cert::X509Certificate::import(
        reinterpret_cast<const vmime::byte_t*>(data.data()), data.size());
    if (!certificate) ADD_FAILURE() << "cannot read " << name;
    return certificate;
}

vmime::shared_ptr<cert::certificateChain> chain_of(const std::vector<X509Ptr>& certificates) {
    return vmime::make_shared<cert::certificateChain>(
        std::vector<vmime::shared_ptr<cert::certificate>>(certificates.begin(),
                                                           certificates.end()));
}

class CertificateVerifierTest : public ::testing::Test {
protected:
    X509Ptr leaf = load("leaf.pem");
    X509Ptr intermediate = load("intermediate.pem");
    X509Ptr cross_signed_root = load("root-a-cross-signed.pem");
    X509Ptr root = load("root-a.pem");
    X509Ptr unrelated_root = load("unrelated-root.pem");

    // What the server sends: leaf, intermediate, root A signed by an untrusted old root
    vmime::shared_ptr<cert::certificateChain> long_chain =
        chain_of({leaf, intermediate, cross_signed_root});

    vmime::shared_ptr<RootCaVerifier> verifier_trusting(const X509Ptr& ca) {
        auto verifier = vmime::make_shared<RootCaVerifier>();
        verifier->set_root_cas({unrelated_root, ca});
        return verifier;
    }
};

TEST_F(CertificateVerifierTest, VmimeAloneRejectsAChainEndingInACrossSignedRoot) {
    if (!ec::net::vmime_checks_only_the_last_certificate) {
        GTEST_SKIP() << "this VMime builds the certification path itself";
    }
    cert::defaultCertificateVerifier vmime_verifier;
    vmime_verifier.setX509RootCAs({unrelated_root, root});
    EXPECT_THROW(vmime_verifier.verify(long_chain, "mail.test"),
                 cert::certificateNotTrustedException);
}

TEST_F(CertificateVerifierTest, AcceptsAChainEndingInACrossSignedRoot) {
    auto verifier = verifier_trusting(root);
    EXPECT_NO_THROW(verifier->verify(long_chain, "mail.test"));
}

TEST_F(CertificateVerifierTest, AcceptsTheShortChain) {
    auto verifier = verifier_trusting(root);
    EXPECT_NO_THROW(verifier->verify(chain_of({leaf, intermediate}), "mail.test"));
}

TEST_F(CertificateVerifierTest, RejectsAChainNoTrustedRootSigned) {
    RootCaVerifier verifier;
    verifier.set_root_cas({unrelated_root});
    EXPECT_THROW(verifier.verify(long_chain, "mail.test"), cert::certificateNotTrustedException);
}

TEST_F(CertificateVerifierTest, StillChecksTheHostName) {
    auto verifier = verifier_trusting(root);
    EXPECT_THROW(verifier->verify(long_chain, "other.test"), cert::serverIdentityException);
}

TEST_F(CertificateVerifierTest, TrimsAfterTheFirstCertificateATrustedRootSigned) {
    if (!ec::net::vmime_checks_only_the_last_certificate) {
        GTEST_SKIP() << "this VMime builds the certification path itself";
    }
    const auto trimmed = trim_to_trusted_root(long_chain, {unrelated_root, root});
    ASSERT_EQ(trimmed->getCount(), 2u);
    EXPECT_EQ(trimmed->getAt(1), intermediate);
}

TEST_F(CertificateVerifierTest, KeepsTheChainWhenNoTrustedRootSignedAny) {
    EXPECT_EQ(trim_to_trusted_root(long_chain, {unrelated_root}), long_chain);
}

}  // namespace
