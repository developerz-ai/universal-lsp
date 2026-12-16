// Flat little-endian bytes for analysis structures a cache persists (the
// search indexes): what save() appends and load() reads back. The reader is
// bounds-checked; anything malformed is an InvariantError naming the seam —
// the caller (a cache) discards the bytes and rebuilds.
#ifndef ULSP_ANALYSIS_SUPPORT_BYTES_HPP
#define ULSP_ANALYSIS_SUPPORT_BYTES_HPP

#include "engine/core/error.hpp"

#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace ulsp::analysis {

static_assert(std::endian::native == std::endian::little,
              "persisted analysis bytes are memcpy'd little-endian");

class BytesOut {
public:
    template <class T>
        requires std::is_trivially_copyable_v<T>
    void pod(const T& v) {
        out_.append(reinterpret_cast<const char*>(&v), sizeof(T));
    }

    /// A varint length, then the bytes.
    void str(std::string_view s) {
        varint(s.size());
        out_.append(s);
    }

    /// LEB128: 7 bits per byte, low first; small values take one byte.
    void varint(std::uint64_t v) {
        while (v >= 0x80U) {
            out_.push_back(static_cast<char>((v & 0x7fU) | 0x80U));
            v >>= 7U;
        }
        out_.push_back(static_cast<char>(v));
    }

    std::string take() { return std::move(out_); }

private:
    std::string out_;
};

class BytesIn {
public:
    BytesIn(std::string_view bytes, const char* seam) : bytes_(bytes), seam_(seam) {}

    template <class T>
        requires std::is_trivially_copyable_v<T>
    T pod() {
        need(sizeof(T));
        T v;
        std::memcpy(&v, bytes_.data() + at_, sizeof(T));
        at_ += sizeof(T);
        return v;
    }

    /// LEB128 (BytesOut::varint). Rejects an encoding over 64 bits.
    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            const auto byte = pod<std::uint8_t>();
            if (shift == 63 && byte > 1U) {
                fail("varint over 64 bits");
            }
            v |= std::uint64_t{byte & 0x7fU} << shift;
            if ((byte & 0x80U) == 0) {
                return v;
            }
        }
        fail("varint over 64 bits");
    }

    std::string_view str() {
        const auto n = varint();
        need(n);
        const auto s = bytes_.substr(at_, n);
        at_ += n;
        return s;
    }

    /// Every byte not read yet, for a caller that checks them itself and then
    /// skip()s those it took.
    std::string_view rest() const { return bytes_.substr(at_); }

    void skip(std::size_t n) {
        need(n);
        at_ += n;
    }

    std::size_t count(std::size_t min_bytes) {
        const auto n = varint();
        if (n > (bytes_.size() - at_) / min_bytes) {
            fail("count " + std::to_string(n) + " exceeds the remaining bytes");
        }
        return static_cast<std::size_t>(n);
    }

    void expect_done() const {
        if (at_ != bytes_.size()) {
            fail(std::to_string(bytes_.size() - at_) + " trailing bytes");
        }
    }

    [[noreturn]] void fail(const std::string& problem) const {
        throw core::InvariantError(seam_, "at byte " + std::to_string(at_) + ": " + problem,
                                   "discard the saved bytes and rebuild the index");
    }

private:
    void need(std::uint64_t n) const {
        if (n > bytes_.size() - at_) {
            fail("truncated (" + std::to_string(n) + " bytes wanted)");
        }
    }

    std::string_view bytes_;
    const char* seam_;
    std::size_t at_ = 0;
};

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SUPPORT_BYTES_HPP
