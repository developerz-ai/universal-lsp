#include "engine/update/verify.hpp"

#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <monocypher-ed25519.h>
#include <monocypher.h>

#include <algorithm>
#include <vector>

namespace ulsp::update {
namespace {

constexpr std::string_view kReleaseKey =
#include "release_key.inc"
    ;

core::IntegrityError refused(const std::string& seam, const std::string& problem) {
    return core::IntegrityError(
        seam, problem,
        "do not install these bytes; retry later, and report it if it persists — a release "
        "that fails verification is either corrupt or not ours");
}

core::ConfigError bad_key(const std::string& problem) {
    return core::ConfigError("update::parse_minisign_key", problem,
                             "use the public key file `minisign -G` wrote");
}

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        lines.push_back(line);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    }
    return lines;
}

/// Strict base64 into exactly `size` bytes.
bool decode_exact(std::string_view text, std::uint8_t* out, std::size_t size) {
    std::vector<unsigned char> buffer(text.size());
    std::size_t written = 0;
    const int rc =
        mbedtls_base64_decode(buffer.data(), buffer.size(), &written,
                              reinterpret_cast<const unsigned char*>(text.data()), text.size());
    if (rc != 0 || written != size) {
        return false;
    }
    std::copy_n(buffer.begin(), size, out);
    return true;
}

std::string hex(const std::uint8_t* bytes, std::size_t size) {
    static constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (std::size_t i = 0; i < size; ++i) {
        out += digits[bytes[i] >> 4U];
        out += digits[bytes[i] & 0xFU];
    }
    return out;
}

bool is_hex64(std::string_view s) noexcept {
    return s.size() == 64 && std::ranges::all_of(s, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

} // namespace

std::string sha256_hex(std::string_view bytes) {
    std::array<unsigned char, 32> digest{};
    if (mbedtls_sha256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(),
                       digest.data(), 0) != 0) {
        throw core::InvariantError("update::sha256_hex", "mbedtls_sha256 failed",
                                   "the vendored mbedTLS build is broken; rebuild it");
    }
    return hex(digest.data(), digest.size());
}

core::Result<std::map<std::string, std::string, std::less<>>> parse_sums(std::string_view text) {
    std::map<std::string, std::string, std::less<>> sums;
    int number = 0;
    for (const std::string_view line : lines_of(text)) {
        ++number;
        if (line.empty()) {
            continue;
        }
        const bool shaped = line.size() > 66 && is_hex64(line.substr(0, 64)) && line[64] == ' ' &&
                            (line[65] == ' ' || line[65] == '*');
        if (!shaped) {
            return core::fail(refused("update::parse_sums", "SHA256SUMS line " +
                                                                std::to_string(number) +
                                                                " is not `<sha256>  <name>`"));
        }
        const std::string name(line.substr(66));
        if (!sums.emplace(name, std::string(line.substr(0, 64))).second) {
            return core::fail(
                refused("update::parse_sums", "SHA256SUMS lists '" + name + "' twice"));
        }
    }
    return sums;
}

core::Result<std::monostate> check_sum(const std::map<std::string, std::string, std::less<>>& sums,
                                       std::string_view name, std::string_view bytes) {
    const auto it = sums.find(name);
    if (it == sums.end()) {
        return core::fail(refused("update::check_sum",
                                  "'" + std::string(name) + "' is not listed in SHA256SUMS"));
    }
    const std::string actual = sha256_hex(bytes);
    if (actual != it->second) {
        return core::fail(refused("update::check_sum", "'" + std::string(name) + "' has sha256 " +
                                                           actual + ", SHA256SUMS says " +
                                                           it->second));
    }
    return std::monostate{};
}

core::Result<MinisignKey> parse_minisign_key(std::string_view text) {
    std::string_view encoded;
    for (const std::string_view line : lines_of(text)) {
        if (!line.empty() && !line.starts_with("untrusted comment:")) {
            encoded = line;
            break;
        }
    }
    std::array<std::uint8_t, 42> raw{};
    if (!decode_exact(encoded, raw.data(), raw.size())) {
        return core::fail(bad_key("the key is not 42 bytes of base64"));
    }
    if (raw[0] != 'E' || raw[1] != 'd') {
        return core::fail(bad_key("the key's algorithm is not Ed25519 ('Ed')"));
    }
    MinisignKey key;
    std::copy_n(raw.begin() + 2, 8, key.id.begin());
    std::copy_n(raw.begin() + 10, 32, key.public_key.begin());
    return key;
}

core::Result<std::string> verify_minisign(const MinisignKey& key, std::string_view signature_file,
                                          std::string_view message) {
    const std::string seam = "update::verify_minisign";
    const std::vector<std::string_view> lines = lines_of(signature_file);
    if (lines.size() < 4 || !lines[0].starts_with("untrusted comment:") ||
        !lines[2].starts_with("trusted comment: ")) {
        return core::fail(refused(seam, "the signature file is not minisign's four-line format"));
    }
    std::array<std::uint8_t, 74> signature{};
    std::array<std::uint8_t, 64> global{};
    if (!decode_exact(lines[1], signature.data(), signature.size()) ||
        !decode_exact(lines[3], global.data(), global.size())) {
        return core::fail(
            refused(seam, "the signature lines are not valid base64 of the right size"));
    }
    if (signature[0] == 'E' && signature[1] == 'd') {
        return core::fail(refused(seam, "legacy unhashed ('Ed') signatures are not accepted; "
                                        "the release must be signed prehashed ('ED')"));
    }
    if (signature[0] != 'E' || signature[1] != 'D') {
        return core::fail(refused(seam, "unknown signature algorithm"));
    }
    if (!std::equal(key.id.begin(), key.id.end(), signature.begin() + 2)) {
        return core::fail(refused(seam, "signed by key " + hex(signature.data() + 2, 8) +
                                            ", this binary trusts key " + hex(key.id.data(), 8)));
    }
    std::array<std::uint8_t, 64> digest{};
    crypto_blake2b(digest.data(), digest.size(),
                   reinterpret_cast<const std::uint8_t*>(message.data()), message.size());
    const std::uint8_t* sig = signature.data() + 10;
    if (crypto_ed25519_check(sig, key.public_key.data(), digest.data(), digest.size()) != 0) {
        return core::fail(refused(seam, "the signature does not match the signed file"));
    }
    const std::string_view comment = lines[2].substr(std::string_view("trusted comment: ").size());
    std::vector<std::uint8_t> covered(sig, sig + 64);
    const auto* text = reinterpret_cast<const std::uint8_t*>(comment.data());
    covered.insert(covered.end(), text, text + comment.size());
    if (crypto_ed25519_check(global.data(), key.public_key.data(), covered.data(),
                             covered.size()) != 0) {
        return core::fail(refused(seam, "the trusted comment's signature does not match"));
    }
    return std::string(comment);
}

const MinisignKey& release_key() {
    static const MinisignKey key = parse_minisign_key(kReleaseKey).value();
    return key;
}

} // namespace ulsp::update
