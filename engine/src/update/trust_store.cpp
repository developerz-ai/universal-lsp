#include "update/trust_store.hpp"

#include <array>
#include <cstdlib>
#include <string>
#include <string_view>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(_WIN32) // a separate block: wincrypt.h needs windows.h first
#include <wincrypt.h>
#endif

namespace ulsp::update {
namespace {

core::IoError no_roots(const std::string& problem) {
    return core::IoError("update::trust_store", problem,
                         "install the OS CA certificates (e.g. the ca-certificates package), or "
                         "point SSL_CERT_FILE at a PEM bundle");
}

/// mbedTLS returns the number of certificates it could not parse (≥ 0) or a
/// negative error. A bundle with some exotic entries still counts if any parsed.
bool parse_file(mbedtls_x509_crt& chain, const std::string& path) {
    const int rc = mbedtls_x509_crt_parse_file(&chain, path.c_str());
    return rc >= 0 && chain.raw.len != 0;
}

} // namespace

#if defined(_WIN32)
core::Result<std::monostate> load_system_roots(mbedtls_x509_crt& chain) {
    if (const char* file = std::getenv("SSL_CERT_FILE"); file != nullptr && *file != '\0') {
        if (!parse_file(chain, file)) {
            return core::fail(
                no_roots(std::string("SSL_CERT_FILE=") + file + " holds no PEM certificate"));
        }
        return std::monostate{};
    }
    HCERTSTORE store = ::CertOpenSystemStoreW(0, L"ROOT");
    if (store == nullptr) {
        return core::fail(no_roots("cannot open the Windows ROOT certificate store"));
    }
    int loaded = 0;
    for (PCCERT_CONTEXT cert = ::CertEnumCertificatesInStore(store, nullptr); cert != nullptr;
         cert = ::CertEnumCertificatesInStore(store, cert)) {
        if (mbedtls_x509_crt_parse_der(&chain, cert->pbCertEncoded, cert->cbCertEncoded) == 0) {
            ++loaded;
        }
    }
    ::CertCloseStore(store, 0);
    if (loaded == 0) {
        return core::fail(no_roots("the Windows ROOT store holds no usable certificate"));
    }
    return std::monostate{};
}
#else
core::Result<std::monostate> load_system_roots(mbedtls_x509_crt& chain) {
    if (const char* file = std::getenv("SSL_CERT_FILE"); file != nullptr && *file != '\0') {
        if (!parse_file(chain, file)) {
            return core::fail(
                no_roots(std::string("SSL_CERT_FILE=") + file + " holds no PEM certificate"));
        }
        return std::monostate{};
    }
    // Debian/Ubuntu/Alpine/Arch, Fedora/RHEL, openSUSE, older RHEL, macOS and the BSDs.
    static constexpr std::array<std::string_view, 5> bundles{
        "/etc/ssl/certs/ca-certificates.crt", "/etc/pki/tls/certs/ca-bundle.crt",
        "/etc/ssl/ca-bundle.pem", "/etc/pki/tls/cacert.pem", "/etc/ssl/cert.pem"};
    for (const std::string_view path : bundles) {
        if (parse_file(chain, std::string(path))) {
            return std::monostate{};
        }
    }
    return core::fail(no_roots("no CA bundle found at any of the usual paths "
                               "(/etc/ssl/certs/ca-certificates.crt, /etc/ssl/cert.pem, ...)"));
}
#endif

} // namespace ulsp::update
