// Little-endian, length-prefixed binary encoding for the engine cache's
// sections. The reader is bounds-checked on every read: a truncated or
// garbled section is a `CacheRejected` naming the section and offset, never
// a read past the end.
#ifndef ULSP_ENGINE_CACHE_BYTE_CODEC_HPP
#define ULSP_ENGINE_CACHE_BYTE_CODEC_HPP

#include "engine/core/error.hpp"

#include <bit>
#include <cstdint>
#include <cstring>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ulsp::cache {

static_assert(std::endian::native == std::endian::little,
              "the cache is written little-endian by memcpy; add byte swapping for this target");

/// A cache file this binary will not use: corrupt, truncated, from another
/// format or root. Always recoverable — the index is rebuilt from source.
class CacheRejected : public core::IoError {
public:
    CacheRejected(std::string seam, std::string problem,
                  std::source_location where = std::source_location::current())
        : core::IoError(std::move(seam), std::move(problem),
                        "nothing to do: the index is discarded and rebuilt from source", where) {}
};

class ByteWriter {
public:
    /// What str() writes beside the text, at most: the varint of a length under 4 GiB.
    static constexpr std::size_t longest_length = 5;

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void pod(const T& value) {
        const auto at = out_.size();
        out_.resize(at + sizeof(T));
        std::memcpy(out_.data() + at, &value, sizeof(T));
    }

    void u8(std::uint8_t v) { pod(v); }

    void u32(std::uint32_t v) { pod(v); }

    void u64(std::uint64_t v) { pod(v); }

    /// Its length as a varint, then the bytes.
    void str(std::string_view s) {
        varint(s.size());
        out_.append(s);
    }

    /// Bytes a reader took from another section (ByteReader::since).
    void copy(std::string_view encoded) { out_.append(encoded); }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void pods(const std::vector<T>& values) {
        u32(static_cast<std::uint32_t>(values.size()));
        const auto at = out_.size();
        out_.resize(at + values.size() * sizeof(T));
        if (!values.empty()) {
            std::memcpy(out_.data() + at, values.data(), values.size() * sizeof(T));
        }
    }

    /// LEB128: 7 bits per byte, low first; small values take one byte.
    void varint(std::uint64_t v) {
        while (v >= 0x80U) {
            out_.push_back(static_cast<char>((v & 0x7fU) | 0x80U));
            v >>= 7U;
        }
        out_.push_back(static_cast<char>(v));
    }

    /// Room for `bytes` in all: a section of megabytes that grows is copied again and again.
    void reserve(std::size_t bytes) { out_.reserve(bytes); }

    std::string take() { return std::move(out_); }

    std::size_t size() const noexcept { return out_.size(); }

private:
    std::string out_;
};

class ByteReader {
public:
    ByteReader(std::string_view bytes, std::string section)
        : bytes_(bytes), section_(std::move(section)) {}

    template <class T>
        requires std::is_trivially_copyable_v<T>
    T pod() {
        need(sizeof(T));
        T value;
        std::memcpy(&value, bytes_.data() + at_, sizeof(T));
        at_ += sizeof(T);
        return value;
    }

    std::uint8_t u8() { return pod<std::uint8_t>(); }

    std::uint32_t u32() { return pod<std::uint32_t>(); }

    std::uint64_t u64() { return pod<std::uint64_t>(); }

    std::string_view str() {
        const auto n = varint();
        need(n);
        const auto out = bytes_.substr(at_, n);
        at_ += n;
        return out;
    }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    std::vector<T> pods() {
        const std::uint32_t n = u32();
        need(std::uint64_t{n} * sizeof(T));
        std::vector<T> out(n);
        if (n != 0) {
            std::memcpy(out.data(), bytes_.data() + at_, n * sizeof(T));
        }
        at_ += n * sizeof(T);
        return out;
    }

    /// Passes over the next `n` bytes when all of them are zero.
    bool skip_zeros(std::size_t n) {
        const auto next = bytes_.substr(at_, n);
        if (next.size() != n || next.find_first_not_of('\0') != std::string_view::npos) {
            return false;
        }
        at_ += n;
        return true;
    }

    /// LEB128 (ByteWriter::varint). Rejects a value over 64 bits or an
    /// overlong encoding, so one value has exactly one encoding.
    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (unsigned shift = 0;; shift += 7U) {
            need(1);
            const auto byte = static_cast<std::uint8_t>(bytes_[at_++]);
            if (shift == 63U && byte > 1U) {
                fail("varint over 64 bits");
            }
            v |= std::uint64_t{byte & 0x7fU} << shift;
            if ((byte & 0x80U) == 0) {
                if (byte == 0 && shift != 0) {
                    fail("overlong varint");
                }
                return v;
            }
        }
    }

    void skip(std::size_t n) {
        need(n);
        at_ += n;
    }

    /// Passes over the next `n` varints without reading them: the last byte of each is the one
    /// whose high bit is clear.
    void skip_varints(std::size_t n) {
        constexpr std::uint64_t high = 0x8080808080808080ULL;
        while (n >= sizeof(std::uint64_t) && bytes_.size() - at_ >= sizeof(std::uint64_t)) {
            std::uint64_t word = 0;
            std::memcpy(&word, bytes_.data() + at_, sizeof(word));
            n -= static_cast<std::size_t>(std::popcount(~word & high));
            at_ += sizeof(word);
        }
        for (; n != 0; ++at_) {
            need(1);
            n -= (static_cast<std::uint8_t>(bytes_[at_]) & 0x80U) == 0 ? 1U : 0U;
        }
    }

    /// Where the reader is, and what it read since it was at `from`.
    std::size_t at() const noexcept { return at_; }

    std::string_view since(std::size_t from) const { return bytes_.substr(from, at_ - from); }

    /// A count that must fit in what is left, `min_bytes` per element.
    std::uint32_t count(std::size_t min_bytes) {
        const std::uint32_t n = u32();
        need(std::uint64_t{n} * min_bytes);
        return n;
    }

    /// count(), written as a varint (ByteWriter::varint).
    std::uint32_t varcount(std::size_t min_bytes) {
        const auto n = varint();
        if (n > 0xffffffffULL) {
            fail("count " + std::to_string(n) + " does not fit 32 bits");
        }
        need(n * min_bytes);
        return static_cast<std::uint32_t>(n);
    }

    bool done() const noexcept { return at_ == bytes_.size(); }

    /// The section must be fully consumed: trailing bytes mean a format mix-up.
    void expect_done() const {
        if (!done()) {
            fail(std::to_string(bytes_.size() - at_) + " trailing bytes");
        }
    }

    [[noreturn]] void fail(const std::string& problem) const {
        throw CacheRejected("cache::ByteReader", "section " + section_ + " at byte " +
                                                     std::to_string(at_) + ": " + problem);
    }

private:
    void need(std::uint64_t n) const {
        if (n > bytes_.size() - at_) {
            fail("needs " + std::to_string(n) + " bytes, " + std::to_string(bytes_.size() - at_) +
                 " left (truncated)");
        }
    }

    std::string_view bytes_;
    std::string section_;
    std::size_t at_ = 0;
};

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_BYTE_CODEC_HPP
