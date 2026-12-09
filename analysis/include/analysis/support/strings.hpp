// Interned strings and the flat-map hashing every analysis table uses.
// XXH3 (engine/core/hash) is the one hash family in the engine; ankerl's
// flat maps take it as an avalanching hash, so they skip their own mixing.
#ifndef ULSP_ANALYSIS_SUPPORT_STRINGS_HPP
#define ULSP_ANALYSIS_SUPPORT_STRINGS_HPP

#include "engine/core/hash.hpp"

#include <ankerl/unordered_dense.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis {

/// An interned string's id: stable for the pool's lifetime.
using Sid = std::uint32_t;

struct XxHash {
    using is_transparent = void;
    using is_avalanching = void;

    std::uint64_t operator()(std::string_view s) const noexcept { return core::hash64(s); }
};

/// Integer-keyed flat containers (ankerl's own mixer).
template <class T>
using FlatSet = ankerl::unordered_dense::set<T>;
template <class K, class V>
using FlatMap = ankerl::unordered_dense::map<K, V>;
/// String-keyed: XXH3, transparent lookup by string_view.
template <class V>
using StringMap = ankerl::unordered_dense::map<std::string, V, XxHash, std::equal_to<>>;

class StringPool {
public:
    StringPool() = default;
    StringPool(const StringPool&) = delete;
    StringPool& operator=(const StringPool&) = delete;
    StringPool(StringPool&&) = delete;
    StringPool& operator=(StringPool&&) = delete;
    ~StringPool() = default;

    Sid intern(std::string_view s);
    std::optional<Sid> find(std::string_view s) const;
    /// Throws InvariantError for an id this pool never issued.
    std::string_view str(Sid id) const;

    std::size_t size() const noexcept { return strings_.size(); }

private:
    using Strings = std::vector<std::string_view>;

    struct Hash : XxHash {
        using XxHash::operator();
        const Strings* strings;

        std::uint64_t operator()(Sid id) const noexcept {
            return XxHash::operator()((*strings)[id]);
        }
    };

    struct Equal {
        using is_transparent = void;
        const Strings* strings;

        bool operator()(Sid a, Sid b) const noexcept { return a == b; }

        bool operator()(Sid a, std::string_view b) const noexcept { return (*strings)[a] == b; }

        bool operator()(std::string_view a, Sid b) const noexcept { return (*this)(b, a); }
    };

    // Slabs never move their bytes. The index stores IDs and consults the
    // descriptors for heterogeneous lookup instead of storing another view per ID.
    std::vector<std::unique_ptr<char[]>> slabs_;
    char* next_ = nullptr;
    std::size_t remaining_ = 0;
    std::size_t slab_size_ = 512;
    Strings strings_;
    ankerl::unordered_dense::set<Sid, Hash, Equal> ids_{0, Hash{{}, &strings_}, Equal{&strings_}};
};

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SUPPORT_STRINGS_HPP
