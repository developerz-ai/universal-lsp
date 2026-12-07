// The OS's trusted root certificates, loaded into an mbedTLS chain. The binary
// carries no CA bundle of its own: a stale embedded bundle is a security bug
// that ships with every release.
#ifndef ULSP_ENGINE_SRC_UPDATE_TRUST_STORE_HPP
#define ULSP_ENGINE_SRC_UPDATE_TRUST_STORE_HPP

#include "engine/core/error.hpp"

#include <mbedtls/x509_crt.h>

#include <variant>

namespace ulsp::update {

/// `SSL_CERT_FILE` if set, else the first system PEM bundle that parses
/// (Linux distributions, macOS, the BSDs); on Windows the `ROOT` system store.
core::Result<std::monostate> load_system_roots(mbedtls_x509_crt& chain);

} // namespace ulsp::update

#endif // ULSP_ENGINE_SRC_UPDATE_TRUST_STORE_HPP
