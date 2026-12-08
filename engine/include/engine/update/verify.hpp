// What makes a downloaded release trustworthy (ADR 0016): a minisign signature
// over SHA256SUMS by the key compiled into this binary, then each asset's sha256
// against the signed list. TLS is not part of the argument.
#ifndef ULSP_ENGINE_UPDATE_VERIFY_HPP
#define ULSP_ENGINE_UPDATE_VERIFY_HPP

#include "engine/core/error.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace ulsp::update {

/// Lowercase hex sha256 of `bytes`.
std::string sha256_hex(std::string_view bytes);

/// `sha256sum` output: `<64 hex>  <name>` (or ` *<name>`), one per line.
/// A malformed line or a name listed twice is an error, never skipped.
core::Result<std::map<std::string, std::string, std::less<>>> parse_sums(std::string_view text);

/// Refuses unless `name` is listed in `sums` with exactly `bytes`' sha256.
core::Result<std::monostate> check_sum(const std::map<std::string, std::string, std::less<>>& sums,
                                       std::string_view name, std::string_view bytes);

struct MinisignKey {
    std::array<std::uint8_t, 8> id{};
    std::array<std::uint8_t, 32> public_key{};
};

/// A minisign public key file (`untrusted comment:` line, then base64), or the
/// bare base64 line alone.
core::Result<MinisignKey> parse_minisign_key(std::string_view text);

/// Verifies a minisign `.minisig` over `message` with `key`: the prehashed
/// (`ED`, BLAKE2b-512) signature and the global signature over the trusted
/// comment. Legacy unhashed (`Ed`) signatures are refused. Returns the trusted
/// comment.
core::Result<std::string> verify_minisign(const MinisignKey& key, std::string_view signature_file,
                                          std::string_view message);

/// The release signing key this binary was built with (packaging/minisign.pub).
const MinisignKey& release_key();

} // namespace ulsp::update

#endif // ULSP_ENGINE_UPDATE_VERIFY_HPP
