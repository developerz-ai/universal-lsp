// Builds release artifacts in-process for the update tests: a ustar archive, a
// gzip stream (stored deflate blocks — valid gzip, no compressor needed), and
// minisign signatures from a fixed test key (never the release key).
#ifndef ULSP_TESTS_ENGINE_UPDATE_RELEASE_BUILDER_HPP
#define ULSP_TESTS_ENGINE_UPDATE_RELEASE_BUILDER_HPP

#include "engine/update/install_location.hpp"
#include "engine/update/verify.hpp"

#include <mbedtls/base64.h>
#include <monocypher-ed25519.h>
#include <monocypher.h>
#include <tinf.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::test {

/// A program that answers `--version`, unlike `stub` (release_stub.cpp) byte for byte.
inline std::string starting_program([[maybe_unused]] const std::string& stub) {
#if defined(_WIN32)
    return stub + "1.0.1"; // what follows the image is not read
#else
    return "#!/bin/sh\necho 1.0.1\n";
#endif
}

inline void put_octal(std::string& block, std::size_t offset, std::size_t width,
                      std::size_t value) {
    std::string digits(width - 1, '0');
    for (std::size_t i = width - 1; i-- > 0 && value != 0; value >>= 3U) {
        digits[i] = static_cast<char>('0' + (value & 7U));
    }
    block.replace(offset, width - 1, digits);
}

/// One ustar header + data per file, then the two zero blocks.
inline std::string tar_of(const std::vector<std::pair<std::string, std::string>>& files,
                          char type = '0') {
    std::string out;
    for (const auto& [name, data] : files) {
        std::string header(512, '\0');
        header.replace(0, name.size(), name);
        put_octal(header, 100, 8, 0755);
        put_octal(header, 108, 8, 0);
        put_octal(header, 116, 8, 0);
        put_octal(header, 124, 12, data.size());
        put_octal(header, 136, 12, 0);
        header[156] = type;
        header.replace(257, 6, std::string("ustar\0", 6));
        header.replace(263, 2, "00");
        header.replace(148, 8, "        ");
        std::size_t sum = 0;
        for (const char c : header) {
            sum += static_cast<unsigned char>(c);
        }
        put_octal(header, 148, 7, sum);
        out += header + data + std::string((512 - data.size() % 512) % 512, '\0');
    }
    return out + std::string(1024, '\0');
}

inline void put_le32(std::string& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>((value >> (8 * i)) & 0xFFU);
    }
}

/// A gzip member of stored (uncompressed) deflate blocks.
inline std::string gzip_stored(std::string_view data) {
    std::string out("\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff", 10);
    std::size_t at = 0;
    do {
        const std::size_t size = std::min<std::size_t>(data.size() - at, 65535);
        const bool last = at + size == data.size();
        out += static_cast<char>(last ? 1 : 0);
        out += static_cast<char>(size & 0xFFU);
        out += static_cast<char>(size >> 8U);
        out += static_cast<char>(~size & 0xFFU);
        out += static_cast<char>((~size >> 8U) & 0xFFU);
        out.append(data.substr(at, size));
        at += size;
    } while (at < data.size());
    put_le32(out, tinf_crc32(data.data(), static_cast<unsigned>(data.size())));
    put_le32(out, static_cast<std::uint32_t>(data.size()));
    return out;
}

inline std::string base64(const std::uint8_t* bytes, std::size_t size) {
    std::string out(size * 2 + 8, '\0');
    std::size_t written = 0;
    mbedtls_base64_encode(reinterpret_cast<unsigned char*>(out.data()), out.size(), &written, bytes,
                          size);
    out.resize(written);
    return out;
}

/// `ulsp-<this target>.tar.gz`, and what is in it: `binary` as the release's one program.
inline std::string archive_name() {
    return "ulsp-" + std::string(update::release_target()) + ".tar.gz";
}

inline std::string archive_of(const std::string& binary) {
    return gzip_stored(tar_of({{"ulsp-" + std::string(update::release_target()) + "/" +
                                    std::string(update::executable_name()),
                                binary}}));
}

/// A minisign key pair from a fixed seed.
class TestSigner {
public:
    explicit TestSigner(std::uint8_t seed_byte = 7) {
        std::array<std::uint8_t, 32> seed{};
        seed.fill(seed_byte);
        crypto_ed25519_key_pair(secret_.data(), key_.public_key.data(), seed.data());
        key_.id.fill(static_cast<std::uint8_t>(seed_byte + 1));
    }

    const update::MinisignKey& key() const { return key_; }

    /// The public key file `minisign -G` would write.
    std::string public_file() const {
        std::array<std::uint8_t, 42> raw{'E', 'd'};
        std::copy(key_.id.begin(), key_.id.end(), raw.begin() + 2);
        std::copy(key_.public_key.begin(), key_.public_key.end(), raw.begin() + 10);
        return "untrusted comment: test key\n" + base64(raw.data(), raw.size()) + "\n";
    }

    /// A prehashed (`ED`) signature file over `message`.
    std::string sign(std::string_view message, std::string_view comment = "test") const {
        std::array<std::uint8_t, 64> digest{};
        crypto_blake2b(digest.data(), digest.size(),
                       reinterpret_cast<const std::uint8_t*>(message.data()), message.size());
        std::array<std::uint8_t, 74> sig{'E', 'D'};
        std::copy(key_.id.begin(), key_.id.end(), sig.begin() + 2);
        crypto_ed25519_sign(sig.data() + 10, secret_.data(), digest.data(), digest.size());
        std::vector<std::uint8_t> covered(sig.begin() + 10, sig.end());
        covered.insert(covered.end(), comment.begin(), comment.end());
        std::array<std::uint8_t, 64> global{};
        crypto_ed25519_sign(global.data(), secret_.data(), covered.data(), covered.size());
        return "untrusted comment: signature\n" + base64(sig.data(), sig.size()) +
               "\ntrusted comment: " + std::string(comment) + "\n" +
               base64(global.data(), global.size()) + "\n";
    }

private:
    std::array<std::uint8_t, 64> secret_{};
    update::MinisignKey key_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_UPDATE_RELEASE_BUILDER_HPP
